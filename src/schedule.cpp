// schedule.cpp — School/college schedule manager with SchoolTools JSON import (C++ ABI 3).
// Ported from @pixelazer_modules Schedule to KoteLoader C++ ABI 3.
// Commands: .sched, .today, .tomorrow, .week, .schedadd, .scheddel, .schededit,
//           .schedmove, .schedday, .schedtime, .schedimport, .schedclear

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* KV_KEY = "schedule_data_v1";

struct Lesson {
    std::string subject;
    std::string note;
    std::string room;
    std::string teacher;
    std::string custom_time;
};

struct DaySchedule {
    bool enabled = true;
    int start_min = -1; // -1 = inherit global
    int dur_min = -1;
    int break_min = -1;
    std::vector<Lesson> lessons;
};

struct ScheduleData {
    int start_min = 8 * 60 + 30; // 08:30
    int dur_min = 45;
    int break_min = 10;
    DaySchedule days[7]; // 0=Mon .. 6=Sun
};

static std::mutex g_mu;
static ScheduleData g_data;
static bool g_loaded = false;

static const char* DAY_RU[7] = {"Понедельник", "Вторник", "Среда", "Четверг", "Пятница", "Суббота", "Воскресенье"};
static const char* DAY_SHORT_RU[7] = {"Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"};
static const char* DAY_EN[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const char* DAY_SHORT_EN[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
static std::string to_lower_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back((c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : char(c));
            ++i;
        } else if (c == 0xD0 && i + 1 < n) {
            unsigned char d = static_cast<unsigned char>(s[i + 1]);
            if (d >= 0x90 && d <= 0x9F) {
                out.push_back(char(0xD0));
                out.push_back(char(d + 0x20));
            } else if (d >= 0xA0 && d <= 0xAF) {
                out.push_back(char(0xD1));
                out.push_back(char(d - 0x20));
            } else if (d == 0x81) {
                out.push_back(char(0xD1));
                out.push_back(char(0x91));
            } else {
                out.push_back(char(c));
                out.push_back(char(d));
            }
            i += 2;
        } else {
            out.push_back(char(c));
            ++i;
        }
    }
    return out;
}
static std::vector<std::string> split_ws_str(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : s) {
        if (c <= ' ') { if (!cur.empty()) { out.push_back(std::move(cur)); cur.clear(); } }
        else cur.push_back(char(c));
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}
static std::string get_tmp_dir() {
    const char* td = std::getenv("TMPDIR");
    if (td && td[0]) return std::string(td);
    return "/data/user/0/dev.kotogram.loader/cache";
}
static void reply_html(koto_ctx* ctx, const koto_api* api, const std::string& html) {
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (api->is_outgoing && api->is_outgoing(ctx) && mid > 0 && cid != 0) {
        Json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}};
        std::string r = koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return; } catch (...) {}
    } else if (cid != 0) {
        Json req = {{"chat_id", cid}, {"text", html}, {"parse_mode", "html"}};
        if (mid > 0) req["reply_to_msg_id"] = mid;
        std::string r = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return; } catch (...) {}
    }
    if (api->c_text) {
        api->c_text(ctx, html.c_str());
        if (api->is_outgoing && api->is_outgoing(ctx) && api->c_edit) api->c_edit(ctx, 0);
        else if (api->c_reply) api->c_reply(ctx, 0);
    }
}

static std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out.push_back(c);
    }
    return out;
}

static int parse_hhmm(const std::string& s) {
    size_t col = s.find(':');
    if (col == std::string::npos) return -1;
    try {
        int h = std::stoi(s.substr(0, col));
        int m = std::stoi(s.substr(col + 1));
        if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
        return h * 60 + m;
    } catch (...) { return -1; }
}

static std::string fmt_hhmm(int mins) {
    mins = ((mins % 1440) + 1440) % 1440;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins / 60, mins % 60);
    return buf;
}

static int today_wday() {
    std::time_t now = std::time(nullptr);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    return (lt.tm_wday + 6) % 7; // 0=Mon .. 6=Sun
}

static int parse_day(const std::string& raw) {
    std::string s = to_lower_utf8(koto_utils::trim(raw));
    if (s == "today" || s == "сегодня") return today_wday();
    if (s == "tomorrow" || s == "завтра") return (today_wday() + 1) % 7;
    if (s == "mon" || s == "monday" || s == "пн" || s == "понедельник" || s == "1") return 0;
    if (s == "tue" || s == "tuesday" || s == "вт" || s == "вторник" || s == "2") return 1;
    if (s == "wed" || s == "wednesday" || s == "ср" || s == "среда" || s == "3") return 2;
    if (s == "thu" || s == "thursday" || s == "чт" || s == "четверг" || s == "4") return 3;
    if (s == "fri" || s == "friday" || s == "пт" || s == "пятница" || s == "5") return 4;
    if (s == "sat" || s == "saturday" || s == "сб" || s == "суббота" || s == "6") return 5;
    if (s == "sun" || s == "sunday" || s == "вс" || s == "воскресенье" || s == "7") return 6;
    return -1;
}

static void load_data(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_loaded) return;
    g_loaded = true;
    g_data.days[5].enabled = false;
    g_data.days[6].enabled = false;
    if (!api->db_get) return;
    std::vector<char> buf(65536, 0);
    int n = api->db_get(ctx, KV_KEY, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return;
    try {
        Json j = Json::parse(std::string(buf.data(), static_cast<size_t>(n)));
        g_data.start_min = j.value("start_min", 8 * 60 + 30);
        g_data.dur_min = j.value("dur_min", 45);
        g_data.break_min = j.value("break_min", 10);
        if (j.contains("days") && j["days"].is_array() && j["days"].size() == 7) {
            for (int d = 0; d < 7; ++d) {
                const auto& dj = j["days"][d];
                g_data.days[d].enabled = dj.value("enabled", d < 5);
                g_data.days[d].start_min = dj.value("start_min", -1);
                g_data.days[d].dur_min = dj.value("dur_min", -1);
                g_data.days[d].break_min = dj.value("break_min", -1);
                g_data.days[d].lessons.clear();
                if (dj.contains("lessons") && dj["lessons"].is_array()) {
                    for (const auto& lj : dj["lessons"]) {
                        Lesson l;
                        l.subject = lj.value("subject", "");
                        l.note = lj.value("note", "");
                        l.room = lj.value("room", "");
                        l.teacher = lj.value("teacher", "");
                        l.custom_time = lj.value("time", "");
                        if (!l.subject.empty()) g_data.days[d].lessons.push_back(std::move(l));
                    }
                }
            }
        }
    } catch (...) {}
}

static void save_data(koto_ctx* ctx, const koto_api* api) {
    if (!api->db_set) return;
    Json j;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        j["start_min"] = g_data.start_min;
        j["dur_min"] = g_data.dur_min;
        j["break_min"] = g_data.break_min;
        Json arr = Json::array();
        for (int d = 0; d < 7; ++d) {
            Json dj;
            dj["enabled"] = g_data.days[d].enabled;
            dj["start_min"] = g_data.days[d].start_min;
            dj["dur_min"] = g_data.days[d].dur_min;
            dj["break_min"] = g_data.days[d].break_min;
            Json larr = Json::array();
            for (const auto& l : g_data.days[d].lessons) {
                larr.push_back({
                    {"subject", l.subject}, {"note", l.note},
                    {"room", l.room}, {"teacher", l.teacher}, {"time", l.custom_time}
                });
            }
            dj["lessons"] = std::move(larr);
            arr.push_back(std::move(dj));
        }
        j["days"] = std::move(arr);
    }
    std::string dump = j.dump();
    api->db_set(ctx, KV_KEY, dump.c_str());
}

static std::string render_day(const ScheduleData& data, int d, bool en, bool compact = false) {
    const auto& day = data.days[d];
    std::string out = "📅 <b>" + std::string(en ? DAY_EN[d] : DAY_RU[d]) + "</b>";
    if (!day.enabled) {
        out += en ? " — <i>day off</i>\n" : " — <i>выходной</i>\n";
        return out;
    }
    if (day.lessons.empty()) {
        out += en ? " — <i>no lessons</i>\n" : " — <i>нет уроков</i>\n";
        return out;
    }
    out += "\n";
    int st = day.start_min >= 0 ? day.start_min : data.start_min;
    int dur = day.dur_min > 0 ? day.dur_min : data.dur_min;
    int brk = day.break_min >= 0 ? day.break_min : data.break_min;
    int cur = st;
    for (size_t i = 0; i < day.lessons.size(); ++i) {
        const auto& l = day.lessons[i];
        std::string tstr = !l.custom_time.empty()
            ? l.custom_time
            : (fmt_hhmm(cur) + "–" + fmt_hhmm(cur + dur));
        out += "<code>" + std::to_string(i + 1) + ".</code> <code>" + esc(tstr) + "</code> <b>" + esc(l.subject) + "</b>";
        if (!l.room.empty()) out += (en ? " [room " : " [каб. ") + esc(l.room) + "]";
        if (!l.teacher.empty() && !compact) out += " — " + esc(l.teacher);
        if (!l.note.empty()) out += " <i>(" + esc(l.note) + ")</i>";
        out += "\n";
        cur += dur + brk;
    }
    return out;
}

static void show_day(koto_ctx* ctx, const koto_api* api, int d) {
    load_data(ctx, api);
    ScheduleData snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_data; }
    bool en = koto_is_lang_en(ctx, api) != 0;
    reply_html(ctx, api, render_day(snap, d, en, false));
}

static void show_week(koto_ctx* ctx, const koto_api* api) {
    load_data(ctx, api);
    ScheduleData snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_data; }
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string out = en ? "📚 <b>Weekly Schedule</b>\n\n" : "📚 <b>Расписание на неделю</b>\n\n";
    for (int d = 0; d < 7; ++d) {
        if (!snap.days[d].enabled && snap.days[d].lessons.empty()) continue;
        out += render_day(snap, d, en, true) + "\n";
    }
    out += "⏱ <code>" + fmt_hhmm(snap.start_min) + "</code> | " +
           std::to_string(snap.dur_min) + (en ? "m / " : " мин / ") + std::to_string(snap.break_min) + (en ? "m" : " мин");
    reply_html(ctx, api, out);
}

static void cmd_sched(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? to_lower_utf8(koto_utils::trim(api->cmd_args(ctx))) : "";
    if (arg.empty() || arg == "today" || arg == "сегодня") { show_day(ctx, api, today_wday()); return; }
    if (arg == "tomorrow" || arg == "завтра") { show_day(ctx, api, (today_wday() + 1) % 7); return; }
    if (arg == "week" || arg == "неделя") { show_week(ctx, api); return; }
    int d = parse_day(arg);
    if (d >= 0) { show_day(ctx, api, d); return; }
    reply_html(ctx, api, en
        ? "❌ Usage: <code>.sched [today|tomorrow|week|mon..sun]</code>"
        : "❌ Использование: <code>.sched [today|tomorrow|week|mon..sun]</code>");
}

static void cmd_today(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    show_day(ctx, api, today_wday());
}

static void cmd_tomorrow(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    show_day(ctx, api, (today_wday() + 1) % 7);
}

static void cmd_week(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    show_week(ctx, api);
}

static void cmd_add(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    std::string raw = api->cmd_args ? koto_utils::trim(api->cmd_args(ctx)) : "";
    size_t sp = raw.find(' ');
    if (sp == std::string::npos) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.schedadd &lt;day&gt; &lt;subject&gt; [| note]</code>"
            : "❌ Использование: <code>.schedadd &lt;day&gt; &lt;subject&gt; [| note]</code>");
        return;
    }
    int d = parse_day(raw.substr(0, sp));
    if (d < 0) {
        reply_html(ctx, api, en
            ? "❌ Invalid day (mon..sun)."
            : "❌ Неверный день (mon..sun / пн..вс).");
        return;
    }
    std::string rest = koto_utils::trim(raw.substr(sp + 1));
    Lesson l;
    size_t bar = rest.find('|');
    if (bar != std::string::npos) {
        l.subject = koto_utils::trim(rest.substr(0, bar));
        l.note = koto_utils::trim(rest.substr(bar + 1));
    } else {
        l.subject = rest;
    }
    if (l.subject.empty()) {
        reply_html(ctx, api, en ? "❌ Specify the subject name." : "❌ Укажи название предмета.");
        return;
    }
    size_t num = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_data.days[d].enabled = true;
        g_data.days[d].lessons.push_back(l);
        num = g_data.days[d].lessons.size();
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? ("✅ Added lesson #" + std::to_string(num) + " for <b>" + std::string(DAY_SHORT_EN[d]) + "</b>: <b>" + esc(l.subject) + "</b>")
        : ("✅ Добавлен урок #" + std::to_string(num) + " на <b>" + std::string(DAY_SHORT_RU[d]) + "</b>: <b>" + esc(l.subject) + "</b>"));
}

static void cmd_del(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    auto parts = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    if (parts.size() < 2) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.scheddel &lt;day&gt; &lt;number&gt;</code>"
            : "❌ Использование: <code>.scheddel &lt;day&gt; &lt;number&gt;</code>");
        return;
    }
    int d = parse_day(parts[0]);
    int idx = 0;
    try { idx = std::stoi(parts[1]); } catch (...) { idx = 0; }
    if (d < 0 || idx <= 0) {
        reply_html(ctx, api, en ? "❌ Invalid day or lesson number." : "❌ Неверный день или номер урока.");
        return;
    }
    std::string removed;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto& vec = g_data.days[d].lessons;
        if (static_cast<size_t>(idx) > vec.size()) {
            reply_html(ctx, api, en
                ? ("❌ Lesson #" + std::to_string(idx) + " does not exist.")
                : ("❌ Урока #" + std::to_string(idx) + " нет."));
            return;
        }
        removed = vec[idx - 1].subject;
        vec.erase(vec.begin() + (idx - 1));
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? ("🗑 Removed lesson #" + std::to_string(idx) + " (<b>" + esc(removed) + "</b>).")
        : ("🗑 Удалён урок #" + std::to_string(idx) + " (<b>" + esc(removed) + "</b>)."));
}

static void cmd_edit(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    std::string raw = api->cmd_args ? koto_utils::trim(api->cmd_args(ctx)) : "";
    auto parts = split_ws_str(raw);
    if (parts.size() < 4) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.schededit &lt;day&gt; &lt;num&gt; &lt;subject|note|room|teacher|time&gt; &lt;value&gt;</code>"
            : "❌ Использование: <code>.schededit &lt;day&gt; &lt;num&gt; &lt;subject|note|room|teacher|time&gt; &lt;value&gt;</code>");
        return;
    }
    int d = parse_day(parts[0]);
    int idx = 0;
    try { idx = std::stoi(parts[1]); } catch (...) { idx = 0; }
    std::string field = to_lower_ascii(parts[2]);
    std::string val;
    for (size_t i = 3; i < parts.size(); ++i) {
        if (i > 3) val += " ";
        val += parts[i];
    }
    if (val == "-") val.clear();
    if (d < 0 || idx <= 0) {
        reply_html(ctx, api, en ? "❌ Invalid day or lesson number." : "❌ Неверный день или номер.");
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto& vec = g_data.days[d].lessons;
        if (static_cast<size_t>(idx) > vec.size()) {
            reply_html(ctx, api, en ? "❌ Lesson not found." : "❌ Нет такого урока.");
            return;
        }
        auto& l = vec[idx - 1];
        if (field == "subject" || field == "name") l.subject = val;
        else if (field == "note") l.note = val;
        else if (field == "room" || field == "cab") l.room = val;
        else if (field == "teacher") l.teacher = val;
        else if (field == "time") l.custom_time = val;
        else {
            reply_html(ctx, api, en
                ? "❌ Field: <code>subject|note|room|teacher|time</code>"
                : "❌ Поле: <code>subject|note|room|teacher|time</code>");
            return;
        }
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? ("✅ Lesson #" + std::to_string(idx) + " updated.")
        : ("✅ Урок #" + std::to_string(idx) + " обновлён."));
}

static void cmd_move(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    auto parts = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    if (parts.size() < 3) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.schedmove &lt;day&gt; &lt;from&gt; &lt;to&gt;</code>"
            : "❌ Использование: <code>.schedmove &lt;day&gt; &lt;from&gt; &lt;to&gt;</code>");
        return;
    }
    int d = parse_day(parts[0]);
    int a = 0, b = 0;
    try { a = std::stoi(parts[1]); b = std::stoi(parts[2]); } catch (...) {}
    if (d < 0 || a <= 0 || b <= 0) {
        reply_html(ctx, api, en ? "❌ Invalid parameters." : "❌ Неверные параметры.");
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto& vec = g_data.days[d].lessons;
        if (static_cast<size_t>(a) > vec.size() || static_cast<size_t>(b) > vec.size()) {
            reply_html(ctx, api, en ? "❌ Lesson numbers out of range." : "❌ Номера вне диапазона.");
            return;
        }
        Lesson item = vec[a - 1];
        vec.erase(vec.begin() + (a - 1));
        vec.insert(vec.begin() + (b - 1), std::move(item));
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? ("✅ Lesson #" + std::to_string(a) + " moved to #" + std::to_string(b) + ".")
        : ("✅ Урок #" + std::to_string(a) + " перемещён на #" + std::to_string(b) + "."));
}

static void cmd_day(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    auto parts = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    if (parts.size() < 2) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.schedday &lt;day&gt; &lt;off|on|clear|start|dur|break&gt; [val]</code>"
            : "❌ Использование: <code>.schedday &lt;day&gt; &lt;off|on|clear|start|dur|break&gt; [val]</code>");
        return;
    }
    int d = parse_day(parts[0]);
    if (d < 0) {
        reply_html(ctx, api, en ? "❌ Invalid day." : "❌ Неверный день.");
        return;
    }
    std::string act = to_lower_ascii(parts[1]);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (act == "off") g_data.days[d].enabled = false;
        else if (act == "on") g_data.days[d].enabled = true;
        else if (act == "clear") g_data.days[d].lessons.clear();
        else if (act == "start" && parts.size() >= 3) {
            int m = parse_hhmm(parts[2]);
            if (m < 0) {
                reply_html(ctx, api, en ? "❌ Time format: HH:MM" : "❌ Формат времени: HH:MM");
                return;
            }
            g_data.days[d].start_min = m;
        } else if (act == "dur" && parts.size() >= 3) {
            try { g_data.days[d].dur_min = std::max(5, std::stoi(parts[2])); } catch (...) {
                reply_html(ctx, api, en ? "❌ Invalid duration." : "❌ Неверная длительность.");
                return;
            }
        } else if (act == "break" && parts.size() >= 3) {
            try { g_data.days[d].break_min = std::max(0, std::stoi(parts[2])); } catch (...) {
                reply_html(ctx, api, en ? "❌ Invalid break duration." : "❌ Неверная длительность перемены.");
                return;
            }
        } else {
            reply_html(ctx, api, en
                ? "❌ Actions: <code>off|on|clear|start HH:MM|dur MIN|break MIN</code>"
                : "❌ Действия: <code>off|on|clear|start HH:MM|dur MIN|break MIN</code>");
            return;
        }
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? ("✅ Settings for <b>" + std::string(DAY_EN[d]) + "</b> updated.")
        : ("✅ Настройки дня <b>" + std::string(DAY_RU[d]) + "</b> обновлены."));
}

static void cmd_time(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    auto parts = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    if (parts.empty()) {
        ScheduleData snap;
        { std::lock_guard<std::mutex> lk(g_mu); snap = g_data; }
        reply_html(ctx, api, en
            ? ("⏱ <b>Bell settings:</b>\n• Start: <code>" + fmt_hhmm(snap.start_min) +
               "</code>\n• Lesson: <code>" + std::to_string(snap.dur_min) +
               " min</code>\n• Break: <code>" + std::to_string(snap.break_min) + " min</code>")
            : ("⏱ <b>Звонки:</b>\n• Начало: <code>" + fmt_hhmm(snap.start_min) +
               "</code>\n• Урок: <code>" + std::to_string(snap.dur_min) +
               " мин</code>\n• Перемена: <code>" + std::to_string(snap.break_min) + " мин</code>"));
        return;
    }
    for (size_t i = 0; i + 1 < parts.size(); i += 2) {
        std::string k = to_lower_ascii(parts[i]);
        std::lock_guard<std::mutex> lk(g_mu);
        if (k == "start") { int m = parse_hhmm(parts[i + 1]); if (m >= 0) g_data.start_min = m; }
        else if (k == "dur") { try { g_data.dur_min = std::max(5, std::stoi(parts[i + 1])); } catch (...) {} }
        else if (k == "break") { try { g_data.break_min = std::max(0, std::stoi(parts[i + 1])); } catch (...) {} }
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? "✅ Global bell settings saved."
        : "✅ Глобальные настройки звонков сохранены.");
}

static bool import_json_str(const std::string& raw, ScheduleData& out) {
    Json j = Json::parse(raw);
    ScheduleData next = out;
    if (j.contains("start") && j["start"].is_string()) {
        int m = parse_hhmm(j["start"].get<std::string>());
        if (m >= 0) next.start_min = m;
    }
    if (j.contains("dur") && j["dur"].is_number_integer()) next.dur_min = j["dur"].get<int>();
    if (j.contains("break") && j["break"].is_number_integer()) next.break_min = j["break"].get<int>();

    // Support both {"days": {"mon": [...], ...}} and {"schedule": {...}} and direct {"mon": [...]}
    const Json* days_obj = &j;
    if (j.contains("days") && j["days"].is_object()) days_obj = &j["days"];
    else if (j.contains("schedule") && j["schedule"].is_object()) days_obj = &j["schedule"];

    int imported_lessons = 0;
    for (auto it = days_obj->begin(); it != days_obj->end(); ++it) {
        int d = parse_day(it.key());
        if (d < 0) continue;
        next.days[d].lessons.clear();
        if (it.value().is_array()) {
            next.days[d].enabled = !it.value().empty();
            for (const auto& item : it.value()) {
                Lesson l;
                if (item.is_string()) {
                    l.subject = item.get<std::string>();
                } else if (item.is_object()) {
                    l.subject = item.value("subject", item.value("name", item.value("title", "")));
                    l.note = item.value("note", "");
                    l.room = item.value("room", item.value("cabinet", ""));
                    l.teacher = item.value("teacher", "");
                    l.custom_time = item.value("time", "");
                }
                if (!l.subject.empty()) {
                    next.days[d].lessons.push_back(std::move(l));
                    imported_lessons++;
                }
            }
        }
    }
    if (imported_lessons == 0) return false;
    out = std::move(next);
    return true;
}

static void cmd_import(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    std::string arg = api->cmd_args ? koto_utils::trim(api->cmd_args(ctx)) : "";
    std::string payload;

    if (arg.rfind("http://", 0) == 0 || arg.rfind("https://", 0) == 0) {
        Json req = {{"url", arg}, {"method", "GET"}, {"timeout_ms", 15000}};
        std::string rraw = koto::services::http_request(ctx, api, req.dump());
        try {
            Json rj = Json::parse(rraw);
            if (!rj.value("ok", false)) {
                reply_html(ctx, api, (en ? "❌ URL download error: <code>" : "❌ Ошибка загрузки URL: <code>") + esc(rj.value("error", "http_error")) + "</code>");
                return;
            }
            payload = rj.value("body", "");
        } catch (...) {
            reply_html(ctx, api, en ? "❌ HTTP response error." : "❌ Ошибка ответа HTTP.");
            return;
        }
    } else if (!arg.empty() && arg[0] == '{') {
        payload = arg;
    } else {
        long long rmid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
        if (rmid > 0) {
            const char* rtxt = api->reply_text ? api->reply_text(ctx) : nullptr;
            if (rtxt && rtxt[0] == '{') {
                payload = rtxt;
            } else {
                long long cid = api->chat_id ? api->chat_id(ctx) : 0;
                std::string tmp = get_tmp_dir() + "/sched_import.json";
                std::string dl = koto::services::media_download(ctx, api, cid, static_cast<int>(rmid), tmp);
                try {
                    Json dj = Json::parse(dl);
                    if (dj.value("ok", false)) {
                        std::string p = dj.value("path", tmp);
                        std::ifstream ifs(p);
                        std::ostringstream ss;
                        ss << ifs.rdbuf();
                        payload = ss.str();
                        std::remove(p.c_str());
                    }
                } catch (...) {}
            }
        }
    }

    if (payload.empty()) {
        reply_html(ctx, api, en
            ? "❌ Reply to a JSON file/text or provide a URL: <code>.schedimport https://...</code>"
            : "❌ Ответь на JSON-файл/текст или передай URL: <code>.schedimport https://...</code>");
        return;
    }
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        try { ok = import_json_str(payload, g_data); } catch (...) { ok = false; }
    }
    if (!ok) {
        reply_html(ctx, api, en ? "❌ Failed to parse schedule JSON." : "❌ Не удалось разобрать JSON расписания.");
        return;
    }
    save_data(ctx, api);
    reply_html(ctx, api, en
        ? "✅ Schedule imported successfully! View it with: <code>.week</code>"
        : "✅ Расписание успешно импортировано! Посмотреть: <code>.week</code>");
}

static void cmd_clear(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_data(ctx, api);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_data = ScheduleData{};
        g_data.days[5].enabled = false;
        g_data.days[6].enabled = false;
    }
    save_data(ctx, api);
    reply_html(ctx, api, en ? "🗑 Schedule cleared." : "🗑 Расписание очищено.");
}

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    static const koto_command CMDS[] = {
        {"sched", &cmd_sched, KOTO_LEVEL_TRUSTED, "[ru] Показать расписание. [en] Show schedule.", "[today|tomorrow|week|mon..sun]"},
        {"today", &cmd_today, KOTO_LEVEL_TRUSTED, "[ru] Расписание на сегодня. [en] Today's schedule.", nullptr},
        {"tomorrow", &cmd_tomorrow, KOTO_LEVEL_TRUSTED, "[ru] Расписание на завтра. [en] Tomorrow's schedule.", nullptr},
        {"week", &cmd_week, KOTO_LEVEL_TRUSTED, "[ru] Расписание на всю неделю. [en] Weekly schedule.", nullptr},
        {"schedadd", &cmd_add, KOTO_LEVEL_OWNER, "[ru] Добавить урок. [en] Add lesson.", "<day> <subject> [| note]"},
        {"scheddel", &cmd_del, KOTO_LEVEL_OWNER, "[ru] Удалить урок. [en] Remove lesson.", "<day> <number>"},
        {"schededit", &cmd_edit, KOTO_LEVEL_OWNER, "[ru] Изменить урок. [en] Edit lesson.", "<day> <num> <field> <value>"},
        {"schedmove", &cmd_move, KOTO_LEVEL_OWNER, "[ru] Переместить урок. [en] Move lesson.", "<day> <from> <to>"},
        {"schedday", &cmd_day, KOTO_LEVEL_OWNER, "[ru] Настроить день. [en] Configure day.", "<day> <off|on|clear|start|dur|break> [val]"},
        {"schedtime", &cmd_time, KOTO_LEVEL_OWNER, "[ru] Глобальные настройки звонков. [en] Global bell settings.", "[start HH:MM | dur MIN | break MIN]"},
        {"schedimport", &cmd_import, KOTO_LEVEL_OWNER, "[ru] Импорт SchoolTools JSON из ответа или URL. [en] Import SchoolTools JSON preset.", "[url]"},
        {"schedclear", &cmd_clear, KOTO_LEVEL_OWNER, "[ru] Очистить расписание. [en] Clear saved schedule.", nullptr},
    };
    static const koto_module MOD = {
        KOTO_MODULE_ABI, "schedule",
        "[ru] Расписание уроков/пар с настройкой звонков и импортом SchoolTools JSON (by @pixelazer_modules). [en] School/college schedule manager with bell settings and SchoolTools JSON import (by @pixelazer_modules).",
        "1.0.1", 121, 0,
        CMDS, 12,
        nullptr, 0, nullptr, nullptr, 0, nullptr
    };
    return &MOD;
}
