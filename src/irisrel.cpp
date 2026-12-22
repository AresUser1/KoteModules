// irisrel.cpp — IrisRel v1.1.0: асинхронный авто-трекер и авто-выполнение бесплатных действий отношений (отн) в Iris.
// Работает через @iris_cm_bot с автоматическим переключением на запасной клон @iris_moon_bot при отсутствии ответа.
// Полностью асинхронный (на таймере хоста koto.timer.set.v1 + koto_module_on_timer) — не блокирует юзербот!
//
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122).
// Команды:
// • .irrel [list] — статус, список отслеживаемых отношений, таймеры и лог
// • .irrel add all (алиасы .irrel all, .irrel sync) — сам забирает ВСЕ твои отношения из «мои отн» в ЛС Ириса и запускает авто-отн!
// • .irrel add <@id | id | reply> [код_беседы] — добавить одного партнёра и запустить авто-отн
// • .irrel del <@id | id | reply | all> — удалить партнёра
// • .irrel chat <@id | id> <код_беседы | clear> — задать/убрать код беседы (формат «беседа {код} ...»)
// • .irrel now — проверить доступные действия прямо сейчас
// • .irrel on | off (алиас .stopirrel) — включить / остановить фоновый трекер
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <android/log.h>
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "irisrel";
constexpr const char* MODULE_VERSION = "1.2.3";
constexpr const char* TIMER_ID       = "irrel_tick";

constexpr const char* DB_KEY_TARGETS = "targets_v1";
constexpr const char* DB_KEY_ENABLED = "enabled";
constexpr const char* DB_KEY_AUTOSYNC = "auto_sync";

constexpr const char* DEF_PRIMARY_BOT  = "iris_cm_bot";
constexpr const char* DEF_FALLBACK_BOT = "iris_moon_bot";

enum class Phase {
    IDLE,
    SYNC_SEND,
    SYNC_WAIT,
    SEND_CHECK,
    WAIT_CHECK,
    SEND_ACTION,
    WAIT_ACTION
};

struct RelTarget {
    long long user_id = 0;
    std::string label;
    std::string chat_code;
    long long next_check_ts = 0;
    long long total_hp = 0;
    int actions_done = 0;
    std::string last_action;
    std::string last_status;
};

struct RelFSM {
    bool loaded = false;
    bool enabled = false;
    bool timer_armed = false;
    Phase phase = Phase::IDLE;

    size_t cur_idx = 0;
    bool using_fallback = false;
    std::string active_bot_user;
    long long active_bot_uid = 0;
    int pre_msg_id = 0;
    long long step_started_ts = 0;
    bool auto_sync = false;
    long long last_sync_ts = 0;
    std::string pending_action;

    // Для асинхронного .irrel add all / sync
    long long sync_notify_chat = 0;
    int sync_notify_msg_id = 0;
    long long main_uid = 0;
    int sync_added = 0;
    int sync_total_found = 0;
    int sync_pages = 0;
    int sync_list_msg_id = 0;

    std::vector<RelTarget> targets;
    std::vector<std::string> trace;
};

static std::mutex g_mtx;
static RelFSM g_fsm;

// ── Утилиты ──────────────────────────────────────────────────────────────────

static long long now_sec() {
    return static_cast<long long>(std::time(nullptr));
}

static std::string trim_str(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
}

static bool contains_str(const std::string& hay, const std::string& needle) {
    return !needle.empty() && hay.find(needle) != std::string::npos;
}

static bool contains_ci_ascii(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
    return it != hay.end();
}

static std::string html_escape_str(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else if (c == '\n' || c == '\r') out += ' ';
        else out += c;
    }
    return out;
}

static std::string to_lower_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            ++i;
        } else if (i + 1 < s.size() && (c == 0xD0 || c == 0xD1)) {
            unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
            // Кириллица А-П: D0 90..9F -> D0 B0..BF
            if (c == 0xD0 && c2 >= 0x90 && c2 <= 0x9F) {
                out.push_back(static_cast<char>(0xD0));
                out.push_back(static_cast<char>(c2 + 0x20));
            }
            // Кириллица Р-Я: D0 A0..AF -> D1 80..8F
            else if (c == 0xD0 && c2 >= 0xA0 && c2 <= 0xAF) {
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(c2 - 0x20));
            }
            // Буква Ё: D0 81 -> D1 91
            else if (c == 0xD0 && c2 == 0x81) {
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(0x91));
            } else {
                out.push_back(s[i]);
                out.push_back(s[i + 1]);
            }
            i += 2;
        } else {
            out.push_back(s[i]);
            ++i;
        }
    }
    return out;
}

static std::string format_duration_lang(long long sec, bool en) {
    if (sec <= 0) return en ? "now" : "сейчас";
    long long d = sec / 86400; sec %= 86400;
    long long h = sec / 3600;  sec %= 3600;
    long long m = sec / 60;    sec %= 60;
    std::ostringstream oss;
    if (d > 0) oss << d << (en ? "d " : "д ");
    if (h > 0) oss << h << (en ? "h " : "ч ");
    if (m > 0) oss << m << (en ? "m" : "м");
    if (d == 0 && h == 0 && m == 0) oss << sec << (en ? "s" : "с");
    return trim_str(oss.str());
}

static void add_trace_locked(const std::string& line) {
    std::time_t t = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&t, &tm_val);
    char tbuf[16] = {0};
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_val);
    g_fsm.trace.push_back(std::string(tbuf) + " " + line);
    if (g_fsm.trace.size() > 12) g_fsm.trace.erase(g_fsm.trace.begin());
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (!api || !api->cfg_get) return def;
    char buf[128] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    std::string v = trim_str(buf);
    if (!v.empty() && v[0] == '@') v = v.substr(1);
    return v.empty() ? std::string(def) : v;
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    if (!api || !api->cfg_get) return def;
    char buf[32] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    return buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y';
}

static int get_cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def, int lo, int hi) {
    if (!api || !api->cfg_get) return def;
    char buf[32] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    return std::clamp(std::atoi(buf), lo, hi);
}

// ── Персистентность в БД модуля ──────────────────────────────────────────────

static void save_state_locked(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_set) return;
    json arr = json::array();
    for (const auto& t : g_fsm.targets) {
        arr.push_back({
            {"uid", t.user_id},
            {"label", t.label},
            {"chat_code", t.chat_code},
            {"next_ts", t.next_check_ts},
            {"hp", t.total_hp},
            {"done", t.actions_done},
            {"last_act", t.last_action},
            {"last_st", t.last_status}
        });
    }
    std::string dump = arr.dump();
    api->db_set(ctx, DB_KEY_TARGETS, dump.c_str());
    api->db_set(ctx, DB_KEY_ENABLED, g_fsm.enabled ? "1" : "0");
    api->db_set(ctx, DB_KEY_AUTOSYNC, g_fsm.auto_sync ? "1" : "0");
}

static void ensure_loaded_locked(koto_ctx* ctx, const koto_api* api) {
    if (g_fsm.loaded) return;
    g_fsm.loaded = true;
    if (!api || !api->db_get) return;

    char ebuf[16] = {0};
    int en = api->db_get(ctx, DB_KEY_ENABLED, ebuf, sizeof(ebuf) - 1);
    if (en > 0) {
        ebuf[en] = '\0';
        g_fsm.enabled = (ebuf[0] == '1');
    }
    char abuf[16] = {0};
    int an = api->db_get(ctx, DB_KEY_AUTOSYNC, abuf, sizeof(abuf) - 1);
    if (an > 0) {
        abuf[an] = '\0';
        g_fsm.auto_sync = (abuf[0] == '1');
    }

    std::vector<char> buf(65536, 0);
    int n = api->db_get(ctx, DB_KEY_TARGETS, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return;
    auto arr = json::parse(std::string(buf.data(), static_cast<size_t>(n)), nullptr, false);
    if (!arr.is_array()) return;

    g_fsm.targets.clear();
    for (const auto& it : arr) {
        if (!it.is_object()) continue;
        RelTarget t;
        t.user_id = it.value("uid", 0LL);
        if (t.user_id <= 0) continue;
        t.label = it.value("label", "@" + std::to_string(t.user_id));
        t.chat_code = it.value("chat_code", std::string{});
        t.next_check_ts = it.value("next_ts", 0LL);
        t.total_hp = it.value("hp", 0LL);
        t.actions_done = it.value("done", 0);
        t.last_action = it.value("last_act", std::string{});
        t.last_status = it.value("last_st", std::string{});
        g_fsm.targets.push_back(std::move(t));
    }
}

// ── Таймер и Telegram Host Services ──────────────────────────────────────────

static void schedule_tick(koto_ctx* ctx, const koto_api* api, long long delay_ms) {
    if (delay_ms < 1000) delay_ms = 1000;
    if (delay_ms > 3600000LL) delay_ms = 3600000LL; // макс 1 час за один сон
    json req = {{"id", TIMER_ID}, {"interval_ms", static_cast<int>(delay_ms)}, {"repeat", false}};
    koto::services::call(ctx, api, "koto.timer.set.v1", req.dump());
    std::lock_guard<std::mutex> lk(g_mtx);
    g_fsm.timer_armed = true;
}

static void cancel_tick(koto_ctx* ctx, const koto_api* api) {
    koto::services::timer_cancel(ctx, api, TIMER_ID);
    std::lock_guard<std::mutex> lk(g_mtx);
    g_fsm.timer_armed = false;
}

static long long resolve_peer_uid(koto_ctx* ctx, const koto_api* api, const std::string& target, std::string* out_name = nullptr) {
    auto try_one = [&](const std::string& t) -> long long {
        json req = {{"target", t}};
        std::string raw = koto::services::call(ctx, api, "telegram.peer.resolve.v1", req.dump());
        auto j = json::parse(raw, nullptr, false);
        if (j.is_object() && j.value("ok", false)) {
            if (out_name) {
                std::string nm = j.value("title", j.value("name", j.value("first_name", std::string{})));
                if (!nm.empty()) *out_name = nm;
            }
            long long cid = j.value("id", j.value("chat_id", 0LL));
            if (cid > 0) return cid;
            if (j.contains("peer") && j["peer"].is_object()) {
                long long pid = j["peer"].value("id", 0LL);
                if (pid > 0) return pid;
            }
        }
        return 0;
    };
    long long uid = try_one(target);
    if (uid <= 0 && !target.empty() && target[0] != '@') uid = try_one("@" + target);
    return uid;
}

static bool send_dm_text(koto_ctx* ctx, const koto_api* api, long long bot_uid, const std::string& text) {
    json req = {{"chat_id", bot_uid}, {"text", text}, {"no_webpage", true}};
    std::string raw = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    return j.is_object() && j.value("ok", false);
}

static json get_dm_history(koto_ctx* ctx, const koto_api* api, long long bot_uid, int limit = 6) {
    json req = {{"peer", {{"type", "user"}, {"id", bot_uid}}}, {"limit", limit}, {"include_text", true}};
    std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("messages") && j["messages"].is_array()) {
        return j["messages"];
    }
    return json::array();
}

static json tl_invoke(koto_ctx* ctx, const koto_api* api, const std::string& method, const json& params) {
    json req = {{"method", method}, {"params", params}};
    std::string raw = koto::services::call(ctx, api, "telegram.tl.invoke.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    return j.is_object() ? j : json::object();
}

static json get_dm_raw_history(koto_ctx* ctx, const koto_api* api, long long bot_uid, int limit = 3) {
    json params = {
        {"peer", bot_uid}, {"offset_id", 0}, {"offset_date", 0}, {"add_offset", 0},
        {"limit", limit}, {"max_id", 0}, {"min_id", 0}, {"hash", 0}
    };
    auto res = tl_invoke(ctx, api, "messages.getHistory", params);
    if (!res.value("ok", false)) {
        std::string err = res.value("error", std::string{});
        if (limit > 1 && (err.find("too_large") != std::string::npos || err.find("invalid_host_response") != std::string::npos)) {
            return get_dm_raw_history(ctx, api, bot_uid, 1);
        }
        return json::array();
    }
    if (res.contains("result") && res["result"].is_object() &&
        res["result"].contains("messages") && res["result"]["messages"].is_array()) {
        return res["result"]["messages"];
    }
    return json::array();
}

static bool click_dm_callback(koto_ctx* ctx, const koto_api* api, long long bot_uid, int msg_id, const std::string& data_b64) {
    auto res = tl_invoke(ctx, api, "messages.getBotCallbackAnswer", {
        {"peer", bot_uid}, {"msg_id", msg_id}, {"data", data_b64}
    });
    return res.value("ok", false);
}

// Вырезает подстроку из UTF-8 по UTF-16 offset/length (как в Telegram entities)
static std::string utf16_slice(const std::string& s, int u16_off, int u16_len) {
    if (u16_off < 0 || u16_len <= 0) return "";
    int cur = 0;
    size_t b_start = std::string::npos, b_end = s.size();
    for (size_t i = 0; i < s.size(); ) {
        if (cur == u16_off && b_start == std::string::npos) b_start = i;
        if (cur >= u16_off + u16_len) { b_end = i; break; }
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t step = 1;
        int u16_units = 1;
        if (c < 0x80) { step = 1; u16_units = 1; }
        else if ((c & 0xE0) == 0xC0) { step = 2; u16_units = 1; }
        else if ((c & 0xF0) == 0xE0) { step = 3; u16_units = 1; }
        else if ((c & 0xF8) == 0xF0) { step = 4; u16_units = 2; }
        i = std::min(s.size(), i + step);
        cur += u16_units;
    }
    if (b_start == std::string::npos) return "";
    return s.substr(b_start, b_end - b_start);
}

struct FoundPartner {
    long long uid = 0;
    std::string label;
};

static long long extract_uid_from_url(const std::string& url) {
    // tg://user?id=123456 или https://t.me/@id123456
    for (const char* pat : {"user?id=", "t.me/@id", "t.me/id"}) {
        auto p = url.find(pat);
        if (p != std::string::npos) {
            p += std::strlen(pat);
            long long v = 0;
            bool any = false;
            while (p < url.size() && std::isdigit(static_cast<unsigned char>(url[p]))) {
                v = v * 10 + (url[p] - '0');
                any = true;
                ++p;
            }
            if (any && v > 0) return v;
        }
    }
    return 0;
}

static std::vector<FoundPartner> extract_partners_from_msg(
    koto_ctx* ctx, const koto_api* api, const json& msg, long long my_uid, long long bot_uid) {
    std::vector<FoundPartner> out;
    if (!msg.is_object()) return out;
    std::string text = msg.value("message", msg.value("text", std::string{}));

    auto add_unique = [&](long long uid, const std::string& lbl) {
        if (uid <= 0 || uid == my_uid || uid == bot_uid) return;
        for (const auto& p : out) if (p.uid == uid) return;
        FoundPartner fp;
        fp.uid = uid;
        fp.label = trim_str(lbl);
        if (fp.label.empty()) fp.label = "@" + std::to_string(uid);
        out.push_back(std::move(fp));
    };

    if (msg.contains("entities") && msg["entities"].is_array()) {
        for (const auto& ent : msg["entities"]) {
            if (!ent.is_object()) continue;
            std::string etype = ent.value("_", std::string{});
            int off = ent.value("offset", 0);
            int len = ent.value("length", 0);
            std::string slice = trim_str(utf16_slice(text, off, len));

            if (etype == "messageEntityMentionName" || etype == "inputMessageEntityMentionName") {
                long long uid = ent.value("user_id", 0LL);
                add_unique(uid, slice);
            } else if (etype == "messageEntityTextUrl") {
                std::string url = ent.value("url", std::string{});
                long long uid = extract_uid_from_url(url);
                if (uid > 0) {
                    add_unique(uid, slice);
                } else {
                    auto p = url.find("t.me/");
                    if (p != std::string::npos) {
                        std::string uname = url.substr(p + 5);
                        auto e = uname.find_first_of("/?# \t\r\n");
                        if (e != std::string::npos) uname = uname.substr(0, e);
                        if (!uname.empty() && uname[0] != '+' && uname != "joinchat") {
                            std::string nm;
                            long long ruid = resolve_peer_uid(ctx, api, "@" + uname, &nm);
                            add_unique(ruid, slice.empty() ? (nm.empty() ? ("@" + uname) : nm) : slice);
                        }
                    }
                }
            } else if (etype == "messageEntityMention" && !slice.empty() && slice[0] == '@') {
                std::string body = slice.substr(1);
                if (!body.empty() && std::all_of(body.begin(), body.end(), [](unsigned char c) { return std::isdigit(c); })) {
                    add_unique(std::atoll(body.c_str()), slice);
                } else if (!body.empty()) {
                    std::string nm;
                    long long ruid = resolve_peer_uid(ctx, api, slice, &nm);
                    add_unique(ruid, nm.empty() ? slice : nm);
                }
            }
        }
    }
    return out;
}

static std::string find_next_page_callback(const json& msg) {
    if (!msg.is_object() || !msg.contains("reply_markup") || !msg["reply_markup"].is_object()) return "";
    const auto& rm = msg["reply_markup"];
    if (!rm.contains("rows") || !rm["rows"].is_array()) return "";
    for (const auto& row : rm["rows"]) {
        if (!row.is_object() || !row.contains("buttons") || !row["buttons"].is_array()) continue;
        for (const auto& b : row["buttons"]) {
            if (!b.is_object()) continue;
            std::string txt = b.value("text", std::string{});
            std::string data;
            if (b.contains("type") && b["type"].is_object() && b["type"].contains("data") && b["type"]["data"].is_string()) {
                data = b["type"]["data"].get<std::string>();
            } else if (b.contains("data") && b["data"].is_string()) {
                data = b["data"].get<std::string>();
            }
            if (data.empty()) continue;
            if (contains_str(txt, "»") || contains_str(txt, "➡") || contains_str(txt, "▶") ||
                contains_str(txt, "Вперёд") || contains_str(txt, "Вперед") || contains_str(txt, "Далее") ||
                txt == ">") {
                return data;
            }
        }
    }
    return "";
}

static int latest_msg_id(const json& msgs) {
    int mx = 0;
    if (!msgs.is_array()) return 0;
    for (const auto& m : msgs) if (m.is_object()) mx = std::max(mx, m.value("id", 0));
    return mx;
}

static void notify_saved(koto_ctx* ctx, const koto_api* api, const std::string& html) {
    if (!get_cfg_bool(ctx, api, "notify_saved", false)) return;
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (me <= 0) return;
    json req = {{"chat_id", me}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
    koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
}

// ── Парсеры ответов Iris ─────────────────────────────────────────────────────

// Парсит длительность (поддерживает: "через 1 мес", "через 5 дней 8 ч", "осталось 2ч 15м", "через 46 минут", "через час").
// Строго требует ключевое слово ("через"/"осталось"/"подождите"/"ждать"), чтобы не парсить названия действий в «...» (например «секретом»)!
static long long parse_ru_duration_sec(const std::string& text) {
    std::string low = to_lower_utf8(text);
    std::string tail;
    for (const char* kw : {"через", "осталось", "подождите", "ждать"}) {
        auto pos = low.find(kw);
        if (pos != std::string::npos) {
            tail = low.substr(pos + std::strlen(kw));
            break;
        }
    }
    if (tail.empty()) return -1;

    // Обрезаем по "или" / переносу строки
    auto stop = tail.find('\n');
    if (stop != std::string::npos) tail = tail.substr(0, stop);
    stop = tail.find("или");
    if (stop != std::string::npos) tail = tail.substr(0, stop);

    std::istringstream iss(tail);
    std::string tok;
    long long total = 0;
    long long pending_num = -1;
    bool found_any = false;

    auto sw = [](const std::string& s, const char* pref) {
        return s.rfind(pref, 0) == 0;
    };

    auto unit_mult = [&](const std::string& w) -> long long {
        if (w == "г" || w == "лет" || sw(w, "год")) return 31536000LL;
        if (sw(w, "мес")) return 2592000LL;
        if (sw(w, "нед")) return 604800LL;
        if (w == "д" || sw(w, "дн") || sw(w, "ден") || sw(w, "сут")) return 86400LL;
        if (w == "ч" || sw(w, "час")) return 3600LL;
        if (w == "м" || sw(w, "мин")) return 60LL;
        if (w == "с" || w == "сек" || sw(w, "секунд")) return 1LL;
        return 0LL;
    };

    while (iss >> tok) {
        while (!tok.empty() && (tok.back() == ',' || tok.back() == '.' || tok.back() == ')' || tok.back() == '!' || tok.back() == ':')) tok.pop_back();
        if (tok.empty()) continue;

        // Поддержка слитного формата типа "8ч", "5д", "15м"
        size_t d_end = 0;
        while (d_end < tok.size() && std::isdigit(static_cast<unsigned char>(tok[d_end]))) ++d_end;
        if (d_end > 0 && d_end < tok.size()) {
            long long num = std::atoll(tok.substr(0, d_end).c_str());
            std::string unit = tok.substr(d_end);
            long long mult = unit_mult(unit);
            if (mult > 0) {
                total += num * mult;
                pending_num = -1;
                found_any = true;
                continue;
            }
        }

        bool is_num = (d_end == tok.size() && d_end > 0);
        if (is_num) {
            pending_num = std::atoll(tok.c_str());
            continue;
        }
        long long mult = unit_mult(tok);
        if (mult > 0) {
            long long val = (pending_num > 0) ? pending_num : 1;
            total += val * mult;
            pending_num = -1;
            found_any = true;
        } else if (tok == "и") {
            continue;
        } else if (found_any) {
            break;
        }
    }
    return found_any ? total : -1;
}

// Извлекает первое (самое выгодное) бесплатное действие с галочкой ✅ «Название»
static std::string parse_best_free_action(const std::string& text) {
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!contains_str(line, "✅")) continue;
        // Ищем в «...»
        auto q1 = line.find("«");
        if (q1 != std::string::npos) {
            size_t start = q1 + std::strlen("«");
            auto q2 = line.find("»", start);
            if (q2 != std::string::npos && q2 > start) {
                return trim_str(line.substr(start, q2 - start));
            }
        }
        // Запасной вариант в "..."
        auto d1 = line.find('"');
        if (d1 != std::string::npos) {
            auto d2 = line.find('"', d1 + 1);
            if (d2 != std::string::npos && d2 > d1 + 1) {
                return trim_str(line.substr(d1 + 1, d2 - d1 - 1));
            }
        }
    }
    return "";
}

// Находит минимальный таймер ожидания среди всех строк с "через"
static long long parse_min_cooldown_sec(const std::string& text) {
    std::istringstream iss(text);
    std::string line;
    long long best = LLONG_MAX;
    while (std::getline(iss, line)) {
        if (!contains_str(to_lower_utf8(line), "через")) continue;
        long long d = parse_ru_duration_sec(line);
        if (d > 0 && d < best) best = d;
    }
    return (best == LLONG_MAX) ? -1 : best;
}

// Парсит прирост HP: "выросла на 34 hp", "на 5,7k hp", "на 1 000 hp", "+3k hp"
static long long parse_hp_gain(const std::string& text) {
    std::string low = to_lower_utf8(text);
    auto pos = low.find("на ");
    while (pos != std::string::npos) {
        size_t p = pos + 3;
        while (p < low.size() && low[p] == ' ') ++p;
        if (p < low.size() && std::isdigit(static_cast<unsigned char>(low[p]))) {
            std::string num_s;
            while (p < low.size()) {
                unsigned char ch = static_cast<unsigned char>(low[p]);
                if (std::isdigit(ch)) { num_s.push_back(low[p]); ++p; }
                else if (low[p] == ',' || low[p] == '.') { num_s.push_back('.'); ++p; }
                else if (low[p] == ' ' && p + 1 < low.size() && std::isdigit(static_cast<unsigned char>(low[p + 1]))) { ++p; }
                else break;
            }
            double val = std::atof(num_s.c_str());
            if (p < low.size() && (low[p] == 'k' || (p + 1 < low.size() && static_cast<unsigned char>(low[p]) == 0xD0 && static_cast<unsigned char>(low[p + 1]) == 0xBA))) {
                val *= 1000.0;
                p += (low[p] == 'k') ? 1 : 2;
            } else if (p < low.size() && low[p] == 'm') {
                val *= 1000000.0;
                ++p;
            }
            while (p < low.size() && low[p] == ' ') ++p;
            if (p + 1 < low.size() && low[p] == 'h' && low[p + 1] == 'p') return static_cast<long long>(val + 0.5);
        }
        pos = low.find("на ", pos + 3);
    }
    return 0;
}

static bool is_actions_list_reply(const std::string& text) {
    return contains_str(text, "Доступные действия") ||
           (contains_str(text, "«") && (contains_str(text, "✅") || contains_str(text, "🕔")));
}

static bool is_action_success_reply(const std::string& text) {
    return contains_str(text, "Крепость отношений") ||
           contains_str(text, "Завершение действия") ||
           contains_str(text, "выросла на");
}

static std::string build_iris_cmd(const RelTarget& t, const std::string& body) {
    if (!t.chat_code.empty()) {
        return "беседа " + t.chat_code + " " + body + " @" + std::to_string(t.user_id);
    }
    return body + " @" + std::to_string(t.user_id);
}

// ── Асинхронный конечный автомат ─────────────────────────────────────────────

static void fsm_step(koto_ctx* ctx, const koto_api* api) {
    Phase cur_phase;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);
        bool is_sync = (g_fsm.phase == Phase::SYNC_SEND || g_fsm.phase == Phase::SYNC_WAIT);
        if (!is_sync && (!g_fsm.enabled || g_fsm.targets.empty())) {
            g_fsm.phase = Phase::IDLE;
            g_fsm.timer_armed = false;
            return;
        }
        cur_phase = g_fsm.phase;
    }

    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string primary_bot = get_cfg_str(ctx, api, "primary_bot", DEF_PRIMARY_BOT);
    std::string fallback_bot = get_cfg_str(ctx, api, "fallback_bot", DEF_FALLBACK_BOT);
    int bot_timeout = get_cfg_int(ctx, api, "bot_timeout_sec", 10, 5, 30);
    int safety_buf = get_cfg_int(ctx, api, "safety_buffer_sec", 45, 10, 300);

    long long next_delay_ms = 2000;

    if (cur_phase == Phase::SYNC_SEND) {
        bool use_fb = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            use_fb = g_fsm.using_fallback;
        }
        std::string bot_user = use_fb ? fallback_bot : primary_bot;
        long long bot_uid = resolve_peer_uid(ctx, api, "@" + bot_user);
        if (bot_uid <= 0) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                g_fsm.using_fallback = true;
                add_trace_locked(en ? ("sync: resolve @" + bot_user + " failed -> @" + fallback_bot)
                                    : ("синхр.: не найден @" + bot_user + " -> @" + fallback_bot));
                next_delay_ms = 1500;
            } else {
                add_trace_locked(en ? "sync: resolve failed" : "синхр.: ошибка поиска бота");
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        } else {
            int pre_id = latest_msg_id(get_dm_history(ctx, api, bot_uid, 4));
            bool sent = send_dm_text(ctx, api, bot_uid, "мои отн");
            std::lock_guard<std::mutex> lk(g_mtx);
            if (sent) {
                g_fsm.active_bot_user = bot_user;
                g_fsm.active_bot_uid = bot_uid;
                g_fsm.pre_msg_id = pre_id;
                g_fsm.sync_list_msg_id = 0;
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::SYNC_WAIT;
                add_trace_locked(en ? ("sync: requested list -> @" + bot_user)
                                    : ("синхр.: отправлено «мои отн» -> @" + bot_user));
                next_delay_ms = 2500;
            } else if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                g_fsm.using_fallback = true;
                next_delay_ms = 1500;
            } else {
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        }
    } else if (cur_phase == Phase::SYNC_WAIT) {
        long long bot_uid = 0, started_ts = 0, my_uid = 0;
        int pre_id = 0, list_mid = 0, pages = 0;
        bool use_fb = false;
        std::string bot_user;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            bot_uid = g_fsm.active_bot_uid;
            started_ts = g_fsm.step_started_ts;
            pre_id = g_fsm.pre_msg_id;
            list_mid = g_fsm.sync_list_msg_id;
            pages = g_fsm.sync_pages;
            my_uid = g_fsm.main_uid;
            use_fb = g_fsm.using_fallback;
            bot_user = g_fsm.active_bot_user;
        }

        auto raw_msgs = get_dm_raw_history(ctx, api, bot_uid, 3);
        json target_msg = json::object();
        int best_id = 0;
        for (const auto& m : raw_msgs) {
            if (!m.is_object() || m.value("out", false)) continue;
            int mid = m.value("id", 0);
            if (list_mid > 0) {
                if (mid == list_mid) { target_msg = m; best_id = mid; break; }
            } else if (mid > pre_id && mid > best_id) {
                best_id = mid;
                target_msg = m;
            }
        }

        if (best_id > 0 && !target_msg.empty()) {
            auto partners = extract_partners_from_msg(ctx, api, target_msg, my_uid, bot_uid);
            std::string next_cb = (pages < 5) ? find_next_page_callback(target_msg) : "";
            int newly_added = 0;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                for (const auto& fp : partners) {
                    g_fsm.sync_total_found++;
                    bool exists = false;
                    for (auto& t : g_fsm.targets) {
                        if (t.user_id == fp.uid) {
                            if (!fp.label.empty() && fp.label[0] != '@') t.label = fp.label;
                            // НЕ сбрасываем next_check_ts у уже существующих — их КД сохраняется!
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) {
                        RelTarget t;
                        t.user_id = fp.uid;
                        t.label = fp.label;
                        t.next_check_ts = 0;
                        t.last_status = en ? "waiting for check..." : "ожидает проверки...";
                        g_fsm.targets.push_back(std::move(t));
                        g_fsm.sync_added++;
                        newly_added++;
                    }
                }
            }

            if (!next_cb.empty() && !partners.empty()) {
                click_dm_callback(ctx, api, bot_uid, best_id, next_cb);
                std::lock_guard<std::mutex> lk(g_mtx);
                g_fsm.sync_list_msg_id = best_id;
                g_fsm.sync_pages++;
                g_fsm.step_started_ts = now_sec();
                next_delay_ms = 2500;
            } else {
                long long ncid = 0;
                int nmid = 0;
                std::string note;
                {
                    std::lock_guard<std::mutex> lk(g_mtx);
                    g_fsm.enabled = !g_fsm.targets.empty();
                    g_fsm.last_sync_ts = now_sec();
                    g_fsm.phase = Phase::IDLE;
                    save_state_locked(ctx, api);
                    ncid = g_fsm.sync_notify_chat;
                    nmid = g_fsm.sync_notify_msg_id;
                    g_fsm.sync_notify_chat = 0;
                    g_fsm.sync_notify_msg_id = 0;
                    add_trace_locked(en ? ("sync done: +" + std::to_string(g_fsm.sync_added) + " (total " + std::to_string(g_fsm.targets.size()) + ")")
                                        : ("синхр. готова: +" + std::to_string(g_fsm.sync_added) + " (всего " + std::to_string(g_fsm.targets.size()) + ")"));
                    if (ncid != 0) {
                        if (g_fsm.targets.empty()) {
                            note = en
                                ? ("⚠️ No relationships were found in the reply from @" + html_escape_str(bot_user) +
                                   " (or you have none).\nYou can add manually: <code>.irrel add @id</code>")
                                : ("⚠️ В ответе <b>«мои отн»</b> от @" + html_escape_str(bot_user) +
                                   " не удалось найти отношения (или их нет).\nМожно добавить вручную: <code>.irrel add @id</code>");
                        } else {
                            note = en
                                ? ("✅ <b>Relationship sync completed!</b> (@" + html_escape_str(bot_user) + ")\n"
                                   "➕ New: <b>" + std::to_string(g_fsm.sync_added) + "</b> | Total tracked: <b>" +
                                   std::to_string(g_fsm.targets.size()) + "</b>\n"
                                   "🚀 Background auto-actions (✅ free) started! Status: <code>.irrel</code>")
                                : ("✅ <b>Синхронизация «мои отн» завершена!</b> (@" + html_escape_str(bot_user) + ")\n"
                                   "➕ Новых: <b>" + std::to_string(g_fsm.sync_added) + "</b> | Всего отслеживается: <b>" +
                                   std::to_string(g_fsm.targets.size()) + "</b>\n"
                                   "🚀 Авто-выполнение бесплатных (✅) действий запущено в фоне! Статус: <code>.irrel</code>");
                        }
                    }
                }
                if (ncid != 0 && !note.empty()) {
                    if (nmid > 0) {
                        json req = {{"chat_id", ncid}, {"msg_id", nmid}, {"text", note}, {"parse_mode", "html"}, {"no_webpage", true}};
                        koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
                    } else {
                        json req = {{"chat_id", ncid}, {"text", note}, {"parse_mode", "html"}, {"no_webpage", true}};
                        koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
                    }
                }
                next_delay_ms = 1500;
            }
        } else if (now_sec() - started_ts >= bot_timeout) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                g_fsm.using_fallback = true;
                g_fsm.phase = Phase::SYNC_SEND;
                add_trace_locked(en ? ("sync: @" + bot_user + " silent -> @" + fallback_bot)
                                    : ("синхр.: @" + bot_user + " молчит -> @" + fallback_bot));
                next_delay_ms = 1500;
            } else {
                long long ncid = g_fsm.sync_notify_chat;
                int nmid = g_fsm.sync_notify_msg_id;
                g_fsm.sync_notify_chat = 0;
                g_fsm.sync_notify_msg_id = 0;
                g_fsm.phase = Phase::IDLE;
                add_trace_locked(en ? "sync: timeout" : "синхр.: таймаут");
                if (ncid != 0) {
                    std::string err_note = en
                        ? "⚠️ Iris bots did not reply to relationship list request. Try again later: <code>.irrel add all</code>"
                        : "⚠️ Боты Iris не ответили на «мои отн». Попробуй позже: <code>.irrel add all</code>";
                    json req = nmid > 0
                        ? json{{"chat_id", ncid}, {"msg_id", nmid}, {"text", err_note}, {"parse_mode", "html"}, {"no_webpage", true}}
                        : json{{"chat_id", ncid}, {"text", err_note}, {"parse_mode", "html"}, {"no_webpage", true}};
                    koto::services::call(ctx, api, nmid > 0 ? "telegram.messages.edit.v1" : "telegram.messages.send.v1", req.dump());
                }
                next_delay_ms = 2000;
            }
        } else {
            next_delay_ms = 2000;
        }
    } else if (cur_phase == Phase::IDLE) {
        long long now = now_sec();
        size_t due_idx = SIZE_MAX;
        long long soonest = LLONG_MAX;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            // Ищем ближайшего партнёра, чьё время КД уже истекло (next_check_ts <= now).
            // Пока не подошло время ближайшего — НИКОГО не дёргаем, просто спим!
            for (size_t i = 0; i < g_fsm.targets.size(); ++i) {
                if (g_fsm.targets[i].next_check_ts <= now) {
                    due_idx = i;
                    break;
                }
                if (g_fsm.targets[i].next_check_ts < soonest) {
                    soonest = g_fsm.targets[i].next_check_ts;
                }
            }
            if (due_idx != SIZE_MAX) {
                // Проснулись (пришло время ближайшего)! Если включён auto_sync и с прошлого «мои отн» прошло >= 5 мин,
                // сначала тихо проверяем «мои отн», чтобы подтянуть новые отношения (не сбрасывая КД старых!).
                if (g_fsm.auto_sync && (now - g_fsm.last_sync_ts) >= 300) {
                    g_fsm.sync_notify_chat = 0;
                    g_fsm.sync_notify_msg_id = 0;
                    g_fsm.sync_added = 0;
                    g_fsm.sync_total_found = 0;
                    g_fsm.sync_pages = 0;
                    g_fsm.sync_list_msg_id = 0;
                    g_fsm.using_fallback = false;
                    g_fsm.last_sync_ts = now;
                    g_fsm.phase = Phase::SYNC_SEND;
                    next_delay_ms = 1000;
                } else {
                    g_fsm.cur_idx = due_idx;
                    g_fsm.using_fallback = false;
                    g_fsm.phase = Phase::SEND_CHECK;
                    next_delay_ms = 1000;
                }
            } else {
                long long wait_s = std::max(5LL, soonest - now);
                next_delay_ms = wait_s * 1000LL;
            }
        }
    } else if (cur_phase == Phase::SEND_CHECK) {
        RelTarget tgt;
        bool use_fb = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_fsm.cur_idx >= g_fsm.targets.size()) {
                g_fsm.phase = Phase::IDLE;
                schedule_tick(ctx, api, 2000);
                return;
            }
            tgt = g_fsm.targets[g_fsm.cur_idx];
            use_fb = g_fsm.using_fallback;
        }

        std::string bot_user = use_fb ? fallback_bot : primary_bot;
        long long bot_uid = resolve_peer_uid(ctx, api, "@" + bot_user);
        if (bot_uid <= 0) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                g_fsm.using_fallback = true;
                add_trace_locked(en ? ("resolve @" + bot_user + " failed -> fallback @" + fallback_bot)
                                    : ("ошибка поиска @" + bot_user + " -> клон @" + fallback_bot));
                next_delay_ms = 1500;
            } else {
                g_fsm.targets[g_fsm.cur_idx].last_status = (en ? "resolve error @" : "ошибка поиска @") + bot_user;
                g_fsm.targets[g_fsm.cur_idx].next_check_ts = now_sec() + 180;
                add_trace_locked(en ? ("resolve failed @" + bot_user + ", retry 3m")
                                    : ("ошибка поиска @" + bot_user + ", повтор 3м"));
                save_state_locked(ctx, api);
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        } else {
            int pre_id = latest_msg_id(get_dm_history(ctx, api, bot_uid, 4));
            std::string cmd = build_iris_cmd(tgt, "отн действия");
            bool sent = send_dm_text(ctx, api, bot_uid, cmd);
            std::lock_guard<std::mutex> lk(g_mtx);
            if (sent) {
                g_fsm.active_bot_user = bot_user;
                g_fsm.active_bot_uid = bot_uid;
                g_fsm.pre_msg_id = pre_id;
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::WAIT_CHECK;
                next_delay_ms = 2500;
            } else {
                if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                    g_fsm.using_fallback = true;
                    add_trace_locked(en ? ("send @" + bot_user + " failed -> fallback")
                                        : ("ошибка отправки в @" + bot_user + " -> клон"));
                    next_delay_ms = 1500;
                } else {
                    g_fsm.targets[g_fsm.cur_idx].last_status = (en ? "send error to @" : "ошибка отправки в @") + bot_user;
                    g_fsm.targets[g_fsm.cur_idx].next_check_ts = now_sec() + 180;
                    save_state_locked(ctx, api);
                    g_fsm.phase = Phase::IDLE;
                    next_delay_ms = 2000;
                }
            }
        }
    } else if (cur_phase == Phase::WAIT_CHECK) {
        long long bot_uid = 0, started_ts = 0;
        int pre_id = 0;
        bool use_fb = false;
        std::string bot_user;
        size_t idx = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            bot_uid = g_fsm.active_bot_uid;
            started_ts = g_fsm.step_started_ts;
            pre_id = g_fsm.pre_msg_id;
            use_fb = g_fsm.using_fallback;
            bot_user = g_fsm.active_bot_user;
            idx = g_fsm.cur_idx;
        }

        auto hist = get_dm_history(ctx, api, bot_uid, 6);
        std::string reply_txt;
        int reply_id = 0;
        for (const auto& m : hist) {
            if (!m.is_object() || m.value("out", false)) continue;
            int mid = m.value("id", 0);
            if (mid <= pre_id) continue;
            if (mid > reply_id) {
                reply_id = mid;
                reply_txt = m.value("text", m.value("message", std::string{}));
            }
        }

        if (reply_id > 0 && !reply_txt.empty()) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (idx >= g_fsm.targets.size()) {
                g_fsm.phase = Phase::IDLE;
            } else if (is_actions_list_reply(reply_txt)) {
                std::string best_act = parse_best_free_action(reply_txt);
                if (!best_act.empty()) {
                    g_fsm.pending_action = best_act;
                    g_fsm.pre_msg_id = reply_id;
                    g_fsm.phase = Phase::SEND_ACTION;
                    add_trace_locked("@" + std::to_string(g_fsm.targets[idx].user_id) + (en ? ": found ✅ «" : ": найдено ✅ «") + best_act + "»");
                    next_delay_ms = 1800;
                } else {
                    long long min_cd = parse_min_cooldown_sec(reply_txt);
                    long long wait_s = (min_cd > 0) ? (min_cd + safety_buf) : 1800; // если бот не указал срок — ждём 30м, не спамим!
                    g_fsm.targets[idx].next_check_ts = now_sec() + wait_s;
                    g_fsm.targets[idx].last_status = (en ? "all on cooldown, waiting " : "все на КД, ждём ") + format_duration_lang(wait_s, en);
                    add_trace_locked("@" + std::to_string(g_fsm.targets[idx].user_id) + (en ? ": no ✅, sleep " : ": нет ✅, сон ") + format_duration_lang(wait_s, en));
                    save_state_locked(ctx, api);
                    g_fsm.phase = Phase::IDLE;
                    next_delay_ms = 2000;
                }
            } else {
                // Ирис ответил ошибкой или пояснением (например нет привязанной беседы / нет отн)
                std::string short_err = reply_txt;
                auto nl = short_err.find('\n');
                if (nl != std::string::npos) short_err = short_err.substr(0, nl);
                if (short_err.size() > 80) short_err = short_err.substr(0, 80) + "...";
                long long cd = parse_ru_duration_sec(reply_txt);
                long long wait_s = (cd > 0) ? (cd + safety_buf) : 600;
                g_fsm.targets[idx].next_check_ts = now_sec() + wait_s;
                g_fsm.targets[idx].last_status = short_err;
                add_trace_locked("@" + std::to_string(g_fsm.targets[idx].user_id) + ": " + short_err);
                save_state_locked(ctx, api);
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        } else if (now_sec() - started_ts >= bot_timeout) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (!use_fb && !fallback_bot.empty() && fallback_bot != primary_bot) {
                g_fsm.using_fallback = true;
                g_fsm.phase = Phase::SEND_CHECK;
                add_trace_locked(en ? ("@" + bot_user + " silent -> clone @" + fallback_bot)
                                    : ("@" + bot_user + " молчит -> клон @" + fallback_bot));
                next_delay_ms = 1500;
            } else {
                if (idx < g_fsm.targets.size()) {
                    g_fsm.targets[idx].last_status = en ? "bots did not reply (retry in 3m)" : "боты не ответили (повтор через 3м)";
                    g_fsm.targets[idx].next_check_ts = now_sec() + 180;
                    save_state_locked(ctx, api);
                }
                add_trace_locked(en ? "both bots silent -> retry in 3m" : "оба бота молчат -> повтор через 3м");
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        } else {
            next_delay_ms = 2000;
        }
    } else if (cur_phase == Phase::SEND_ACTION) {
        RelTarget tgt;
        long long bot_uid = 0;
        std::string act;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_fsm.cur_idx >= g_fsm.targets.size()) {
                g_fsm.phase = Phase::IDLE;
                schedule_tick(ctx, api, 2000);
                return;
            }
            tgt = g_fsm.targets[g_fsm.cur_idx];
            bot_uid = g_fsm.active_bot_uid;
            act = g_fsm.pending_action;
        }
        int pre_id = latest_msg_id(get_dm_history(ctx, api, bot_uid, 4));
        std::string cmd = build_iris_cmd(tgt, to_lower_utf8(act));
        bool sent = send_dm_text(ctx, api, bot_uid, cmd);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (sent) {
                g_fsm.pre_msg_id = pre_id;
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::WAIT_ACTION;
                next_delay_ms = 2500;
            } else {
                g_fsm.targets[g_fsm.cur_idx].last_status = en ? "failed to send action" : "ошибка отправки действия";
                g_fsm.targets[g_fsm.cur_idx].next_check_ts = now_sec() + 120;
                save_state_locked(ctx, api);
                g_fsm.phase = Phase::IDLE;
                next_delay_ms = 2000;
            }
        }
    } else if (cur_phase == Phase::WAIT_ACTION) {
        long long bot_uid = 0, started_ts = 0;
        int pre_id = 0;
        size_t idx = 0;
        std::string act, bot_user;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            bot_uid = g_fsm.active_bot_uid;
            started_ts = g_fsm.step_started_ts;
            pre_id = g_fsm.pre_msg_id;
            idx = g_fsm.cur_idx;
            act = g_fsm.pending_action;
            bot_user = g_fsm.active_bot_user;
        }

        auto hist = get_dm_history(ctx, api, bot_uid, 6);
        std::string reply_txt;
        int reply_id = 0;
        for (const auto& m : hist) {
            if (!m.is_object() || m.value("out", false)) continue;
            int mid = m.value("id", 0);
            if (mid <= pre_id) continue;
            if (mid > reply_id) {
                reply_id = mid;
                reply_txt = m.value("text", m.value("message", std::string{}));
            }
        }

        if (reply_id > 0 && !reply_txt.empty()) {
            std::string saved_note;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                if (idx < g_fsm.targets.size()) {
                    auto& t = g_fsm.targets[idx];
                    long long dur = parse_ru_duration_sec(reply_txt);
                    long long wait_s = (dur > 0) ? (dur + safety_buf) : 300;
                    if (is_action_success_reply(reply_txt)) {
                        long long hp = parse_hp_gain(reply_txt);
                        t.total_hp += hp;
                        t.actions_done++;
                        t.last_action = act;
                        t.next_check_ts = now_sec() + wait_s;
                        t.last_status = "✅ «" + act + "»" + (hp > 0 ? " (+" + std::to_string(hp) + " HP)" : "") +
                                        (en ? ", next in " : ", след. через ") + format_duration_lang(wait_s, en);
                        add_trace_locked("✅ @" + std::to_string(t.user_id) + " «" + act + "» +" + std::to_string(hp) +
                                         "HP -> " + format_duration_lang(wait_s, en));
                        saved_note = en
                            ? ("💝 <b>IrisRel</b> (@" + bot_user + ")\n"
                               "👤 Partner: <b>" + html_escape_str(t.label) + "</b> (<code>@" + std::to_string(t.user_id) + "</code>)\n"
                               "✅ Action: <b>" + html_escape_str(act) + "</b>" +
                               (hp > 0 ? " (+<b>" + std::to_string(hp) + " HP</b>)" : "") + "\n"
                               "⏳ Next check in: <b>" + format_duration_lang(wait_s, true) + "</b>")
                            : ("💝 <b>IrisRel</b> (@" + bot_user + ")\n"
                               "👤 Партнёр: <b>" + html_escape_str(t.label) + "</b> (<code>@" + std::to_string(t.user_id) + "</code>)\n"
                               "✅ Действие: <b>" + html_escape_str(act) + "</b>" +
                               (hp > 0 ? " (+<b>" + std::to_string(hp) + " HP</b>)" : "") + "\n"
                               "⏳ Следующая проверка с ним через: <b>" + format_duration_lang(wait_s, false) + "</b>");
                    } else {
                        std::string short_err = reply_txt;
                        auto nl = short_err.find('\n');
                        if (nl != std::string::npos) short_err = short_err.substr(0, nl);
                        if (short_err.size() > 80) short_err = short_err.substr(0, 80) + "...";
                        // КД ставим ТОЛЬКО этому партнёру (если время не указано — повтор через 5 минут)
                        t.next_check_ts = now_sec() + wait_s;
                        t.last_status = short_err;
                        add_trace_locked((dur > 0 ? "⏳ @" : "⚠️ @") + std::to_string(t.user_id) + " (" +
                                         format_duration_lang(wait_s, en) + "): " + short_err);
                    }
                    save_state_locked(ctx, api);
                }
                g_fsm.phase = Phase::IDLE;
            }
            if (!saved_note.empty()) notify_saved(ctx, api, saved_note);
            next_delay_ms = 2000;
        } else if (now_sec() - started_ts >= bot_timeout) {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (idx < g_fsm.targets.size()) {
                g_fsm.targets[idx].next_check_ts = now_sec() + 120;
                g_fsm.targets[idx].last_status = en ? "action reply timeout (retry in 2m)" : "таймаут ответа на действие (повтор 2м)";
                save_state_locked(ctx, api);
            }
            add_trace_locked(en ? "action timeout -> retry in 2m" : "таймаут действия -> повтор 2м");
            g_fsm.phase = Phase::IDLE;
            next_delay_ms = 2000;
        } else {
            next_delay_ms = 2000;
        }
    }

    schedule_tick(ctx, api, next_delay_ms);
}

// ── UI статуса и парсинг аргументов ──────────────────────────────────────────

static std::string build_status_html_locked(koto_ctx* ctx, const koto_api* api) {
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string pbot = get_cfg_str(ctx, api, "primary_bot", DEF_PRIMARY_BOT);
    std::string fbot = get_cfg_str(ctx, api, "fallback_bot", DEF_FALLBACK_BOT);
    long long now = now_sec();

    std::ostringstream oss;
    oss << "💝 <b>IrisRel v" << MODULE_VERSION << "</b> — " << (en ? "auto relationships\n" : "авто-отношения\n");
    oss << (en ? "📌 Status: " : "📌 Статус: ")
        << (g_fsm.enabled ? (en ? "<b>🟢 Running in background</b>" : "<b>🟢 Работает в фоне</b>")
                          : (en ? "<b>🔴 Stopped</b>" : "<b>🔴 Остановлен</b>")) << "\n";
    oss << (en ? "🤖 Bots: @" : "🤖 Боты: @") << html_escape_str(pbot) << " → @" << html_escape_str(fbot)
        << (g_fsm.auto_sync ? (en ? " | 🔄 Auto-sync: ON" : " | 🔄 Авто-поиск новых: ВКЛ") : "") << "\n";
    long long soonest = LLONG_MAX;
    for (const auto& t : g_fsm.targets) {
        if (t.next_check_ts < soonest) soonest = t.next_check_ts;
    }
    if (!g_fsm.targets.empty() && soonest > now && soonest != LLONG_MAX) {
        oss << (en ? "⏳ Next check in: <b>" : "⏳ Ближайшая проверка через: <b>")
            << format_duration_lang(soonest - now, en) << "</b>\n";
    }
    oss << "\n";

    if (g_fsm.targets.empty()) {
        if (en) {
            oss << "<i>Relationship list is empty.</i>\n"
                << "Import ALL relationships from Iris: <code>.irrel add all</code>\n"
                << "Or add manually: <code>.irrel add @8173933680</code> (or by reply)";
        } else {
            oss << "<i>Список отношений пуст.</i>\n"
                << "Подтянуть ВСЕ отношения из «мои отн»: <code>.irrel add all</code>\n"
                << "Или добавить вручную: <code>.irrel add @8173933680</code> (или реплаем)";
        }
    } else {
        for (size_t i = 0; i < g_fsm.targets.size(); ++i) {
            const auto& t = g_fsm.targets[i];
            oss << (i + 1) << ". <b>" << html_escape_str(t.label) << "</b> (<code>@" << t.user_id << "</code>)";
            if (!t.chat_code.empty()) {
                oss << (en ? " [chat <code>" : " [беседа <code>") << html_escape_str(t.chat_code) << "</code>]";
            }
            oss << "\n";
            long long left = t.next_check_ts - now;
            oss << (en ? "   ⏳ Next: <b>" : "   ⏳ След.: <b>")
                << (left <= 0 ? (en ? "soon" : "скоро") : format_duration_lang(left, en)) << "</b>"
                << " | 🔅 +<b>" << t.total_hp << " HP</b> (" << t.actions_done << (en ? " actions)\n" : " действ.)\n");
            if (!t.last_status.empty()) {
                std::string st_disp = t.last_status;
                if (en && st_disp == "ожидает проверки...") st_disp = "waiting for check...";
                else if (!en && st_disp == "waiting for check...") st_disp = "ожидает проверки...";
                oss << "   💬 " << html_escape_str(st_disp) << "\n";
            }
        }
    }

    if (!g_fsm.trace.empty()) {
        oss << (en ? "\n📋 <b>Log:</b>\n<pre>" : "\n📋 <b>Лог:</b>\n<pre>");
        for (const auto& l : g_fsm.trace) oss << html_escape_str(l) << "\n";
        oss << "</pre>";
    }

    oss << "\n⚙️ <code>.irrel add/del/now/on/off/chat</code>";
    return oss.str();
}

static void send_html_reply(koto_ctx* ctx, const koto_api* api, const std::string& html) {
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    if (api->is_outgoing && api->is_outgoing(ctx) && mid > 0) {
        json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
        koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
    } else {
        json req = {{"chat_id", cid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
        koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
    }
}

static long long parse_target_uid(koto_ctx* ctx, const koto_api* api, const std::string& tok, std::string* out_label) {
    if (!tok.empty()) {
        std::string s = tok;
        if (s[0] == '@') s = s.substr(1);
        if (!s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) {
            long long uid = std::atoll(s.c_str());
            if (uid > 0) {
                if (out_label) *out_label = "@" + std::to_string(uid);
                return uid;
            }
        }
        std::string nm;
        long long uid = resolve_peer_uid(ctx, api, tok, &nm);
        if (uid > 0) {
            if (out_label) *out_label = nm.empty() ? tok : nm;
            return uid;
        }
    }
    if (api->reply_sender_id) {
        long long ruid = api->reply_sender_id(ctx);
        if (ruid > 0) {
            if (out_label) {
                std::string nm;
                resolve_peer_uid(ctx, api, std::to_string(ruid), &nm);
                *out_label = nm.empty() ? ("@" + std::to_string(ruid)) : nm;
            }
            return ruid;
        }
    }
    return 0;
}

// ── Команды ──────────────────────────────────────────────────────────────────

static void cmd_irrel(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (!koto::services::available(ctx, api, 122)) {
        send_html_reply(ctx, api, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)."
                                     : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        return;
    }

    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw_args ? trim_str(raw_args) : "";
    std::istringstream iss(args);
    std::string sub;
    iss >> sub;
    std::string sub_low = to_lower_utf8(sub);

    bool need_arm_now = false;
    bool need_cancel = false;
    std::string reply_html;

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);

        if (sub_low.empty() || sub_low == "list" || sub_low == "stat" || sub_low == "status") {
            if (g_fsm.enabled && !g_fsm.timer_armed && !g_fsm.targets.empty()) {
                need_arm_now = true;
            }
            reply_html = build_status_html_locked(ctx, api);
        } else if (sub_low == "on" || sub_low == "start" || sub_low == "вкл") {
            g_fsm.enabled = true;
            g_fsm.phase = Phase::IDLE;
            save_state_locked(ctx, api);
            need_arm_now = !g_fsm.targets.empty();
            add_trace_locked(en ? "tracker ON" : "трекер ВКЛ");
            reply_html = build_status_html_locked(ctx, api);
        } else if (sub_low == "off" || sub_low == "stop" || sub_low == "выкл") {
            g_fsm.enabled = false;
            g_fsm.phase = Phase::IDLE;
            save_state_locked(ctx, api);
            need_cancel = true;
            add_trace_locked(en ? "tracker OFF" : "трекер ВЫКЛ");
            reply_html = en ? "⏹ <b>IrisRel stopped.</b>" : "⏹ <b>IrisRel остановлен.</b>";
        } else if (sub_low == "now" || sub_low == "check") {
            for (auto& t : g_fsm.targets) t.next_check_ts = 0;
            g_fsm.last_sync_ts = 0;
            g_fsm.enabled = true;
            g_fsm.phase = Phase::IDLE;
            save_state_locked(ctx, api);
            need_arm_now = !g_fsm.targets.empty();
            add_trace_locked(en ? "force check NOW" : "принудительная проверка");
            reply_html = en
                ? "⚡ <b>Immediate check started for all relationships...</b>\nView status: <code>.irrel</code>"
                : "⚡ <b>Запущена немедленная проверка всех отношений...</b>\nПосмотреть статус: <code>.irrel</code>";
        } else if (sub_low == "all" || sub_low == "sync" || sub_low == "все") {
            long long cid = api->chat_id ? api->chat_id(ctx) : 0;
            int mid = (api->is_outgoing && api->is_outgoing(ctx) && api->msg_id) ? static_cast<int>(api->msg_id(ctx)) : 0;
            g_fsm.main_uid = api->get_me ? api->get_me(ctx) : 0;
            g_fsm.auto_sync = true;
            g_fsm.sync_notify_chat = cid;
            g_fsm.sync_notify_msg_id = mid;
            g_fsm.sync_added = 0;
            g_fsm.sync_total_found = 0;
            g_fsm.sync_pages = 0;
            g_fsm.sync_list_msg_id = 0;
            g_fsm.using_fallback = false;
            g_fsm.phase = Phase::SYNC_SEND;
            save_state_locked(ctx, api);
            need_arm_now = true;
            reply_html = en
                ? "🔄 <b>Requesting your relationships list from Iris DM...</b>\nAll found relationships will be added automatically (existing cooldowns are preserved)."
                : "🔄 <b>Запрашиваю «мои отн» в ЛС Iris...</b>\nВсе найденные отношения добавятся автоматически (КД старых сохранится).";
        } else if (sub_low == "add") {
            std::string tok1, tok2;
            iss >> tok1 >> tok2;
            std::string tok1_low = to_lower_utf8(tok1);
            if (tok1_low == "all" || tok1_low == "все") {
                long long cid = api->chat_id ? api->chat_id(ctx) : 0;
                int mid = (api->is_outgoing && api->is_outgoing(ctx) && api->msg_id) ? static_cast<int>(api->msg_id(ctx)) : 0;
                g_fsm.main_uid = api->get_me ? api->get_me(ctx) : 0;
                g_fsm.auto_sync = true;
                g_fsm.sync_notify_chat = cid;
                g_fsm.sync_notify_msg_id = mid;
                g_fsm.sync_added = 0;
                g_fsm.sync_total_found = 0;
                g_fsm.sync_pages = 0;
                g_fsm.sync_list_msg_id = 0;
                g_fsm.using_fallback = false;
                g_fsm.phase = Phase::SYNC_SEND;
                save_state_locked(ctx, api);
                need_arm_now = true;
                reply_html = en
                    ? "🔄 <b>Requesting your relationships list from Iris DM...</b>\nAll found relationships will be added automatically (existing cooldowns are preserved)."
                    : "🔄 <b>Запрашиваю «мои отн» в ЛС Iris...</b>\nВсе найденные отношения добавятся автоматически (КД старых сохранится).";
            } else {
            // Unlock while resolving peer if needed
            g_mtx.unlock();
            std::string lbl;
            long long uid = parse_target_uid(ctx, api, tok1, &lbl);
            std::string code = tok2;
            // Если передали только код беседы при реплае (tok1 не резолвится, а реплай есть)
            if (uid <= 0 && !tok1.empty() && tok2.empty()) {
                uid = parse_target_uid(ctx, api, "", &lbl);
                if (uid > 0) code = tok1;
            }
            g_mtx.lock();

            if (uid <= 0) {
                reply_html = en
                    ? "❌ Specify an ID / @username, reply to a message, or use <code>.irrel add all</code> (imports all relationships from Iris)."
                    : "❌ Укажи ID / @username, ответь на сообщение или используй <code>.irrel add all</code> (подтянет все из «мои отн»).";
            } else {
                bool updated = false;
                for (auto& t : g_fsm.targets) {
                    if (t.user_id == uid) {
                        if (!lbl.empty()) t.label = lbl;
                        if (!code.empty()) t.chat_code = code;
                        t.next_check_ts = 0;
                        updated = true;
                        break;
                    }
                }
                if (!updated) {
                    RelTarget t;
                    t.user_id = uid;
                    t.label = lbl.empty() ? ("@" + std::to_string(uid)) : lbl;
                    t.chat_code = code;
                    t.next_check_ts = 0;
                    t.last_status = en ? "waiting for check..." : "ожидает проверки...";
                    g_fsm.targets.push_back(std::move(t));
                }
                g_fsm.enabled = true;
                g_fsm.phase = Phase::IDLE;
                save_state_locked(ctx, api);
                need_arm_now = true;
                add_trace_locked((updated ? (en ? "updated @" : "обновлён @") : (en ? "added @" : "добавлен @")) + std::to_string(uid));
                reply_html = en
                    ? ("✅ Partner <b>" + html_escape_str(lbl.empty() ? ("@" + std::to_string(uid)) : lbl) +
                       "</b> (<code>@" + std::to_string(uid) + "</code>) " +
                       (updated ? "updated" : "added") +
                       (code.empty() ? "" : " [chat <code>" + html_escape_str(code) + "</code>]") +
                       "!\n🚀 Check will start in 1 sec. Status: <code>.irrel</code>")
                    : ("✅ Партнёр <b>" + html_escape_str(lbl.empty() ? ("@" + std::to_string(uid)) : lbl) +
                       "</b> (<code>@" + std::to_string(uid) + "</code>) " +
                       (updated ? "обновлён" : "добавлен") +
                       (code.empty() ? "" : " [беседа <code>" + html_escape_str(code) + "</code>]") +
                       "!\n🚀 Проверка запустится через 1 сек. Статус: <code>.irrel</code>");
            }
            }
        } else if (sub_low == "del" || sub_low == "rm" || sub_low == "remove") {
            std::string tok;
            iss >> tok;
            if (to_lower_utf8(tok) == "all" || to_lower_utf8(tok) == "все") {
                g_fsm.targets.clear();
                g_fsm.enabled = false;
                g_fsm.phase = Phase::IDLE;
                save_state_locked(ctx, api);
                need_cancel = true;
                reply_html = en ? "🗑 All tracked relationships removed." : "🗑 Все отслеживаемые отношения удалены.";
            } else {
                g_mtx.unlock();
                long long uid = parse_target_uid(ctx, api, tok, nullptr);
                g_mtx.lock();
                if (uid <= 0) {
                    reply_html = en
                        ? "❌ Specify an ID / @username or reply to a message. To clear all: <code>.irrel del all</code>"
                        : "❌ Укажи ID / @username или ответь на сообщение. Для очистки всех: <code>.irrel del all</code>";
                } else {
                    auto old_sz = g_fsm.targets.size();
                    g_fsm.targets.erase(
                        std::remove_if(g_fsm.targets.begin(), g_fsm.targets.end(),
                                       [uid](const RelTarget& t) { return t.user_id == uid; }),
                        g_fsm.targets.end());
                    if (g_fsm.targets.size() < old_sz) {
                        if (g_fsm.targets.empty()) { g_fsm.enabled = false; need_cancel = true; }
                        g_fsm.phase = Phase::IDLE;
                        save_state_locked(ctx, api);
                        reply_html = en ? ("🗑 Partner <code>@" + std::to_string(uid) + "</code> removed.")
                                        : ("🗑 Партнёр <code>@" + std::to_string(uid) + "</code> удалён.");
                    } else {
                        reply_html = en ? ("⚠️ Partner <code>@" + std::to_string(uid) + "</code> not found in the list.")
                                        : ("⚠️ Партнёр <code>@" + std::to_string(uid) + "</code> не найден в списке.");
                    }
                }
            }
        } else if (sub_low == "chat" || sub_low == "code") {
            std::string tok1, tok2;
            iss >> tok1 >> tok2;
            g_mtx.unlock();
            long long uid = parse_target_uid(ctx, api, tok1, nullptr);
            std::string code = tok2;
            if (uid <= 0 && !tok1.empty() && tok2.empty()) {
                uid = parse_target_uid(ctx, api, "", nullptr);
                if (uid > 0) code = tok1;
            }
            g_mtx.lock();
            if (uid <= 0 || code.empty()) {
                reply_html = en
                    ? "❌ Usage: <code>.irrel chat @id CHAT_CODE</code> or <code>.irrel chat @id clear</code>"
                    : "❌ Формат: <code>.irrel chat @id КОД_БЕСЕДЫ</code> или <code>.irrel chat @id clear</code>";
            } else {
                bool found = false;
                for (auto& t : g_fsm.targets) {
                    if (t.user_id == uid) {
                        t.chat_code = (to_lower_utf8(code) == "clear" || code == "-") ? "" : code;
                        t.next_check_ts = 0;
                        found = true;
                        break;
                    }
                }
                if (found) {
                    save_state_locked(ctx, api);
                    if (g_fsm.enabled) need_arm_now = true;
                    reply_html = en ? ("✅ Chat code updated for <code>@" + std::to_string(uid) + "</code>.")
                                    : ("✅ Код беседы для <code>@" + std::to_string(uid) + "</code> обновлён.");
                } else {
                    reply_html = en ? ("⚠️ Partner <code>@" + std::to_string(uid) + "</code> not found. First run: <code>.irrel add @" + std::to_string(uid) + "</code>")
                                    : ("⚠️ Партнёр <code>@" + std::to_string(uid) + "</code> не найден. Сначала: <code>.irrel add @" + std::to_string(uid) + "</code>");
                }
            }
        } else {
            reply_html = en
                ? ("❓ Unknown subcommand.\n"
                   "• <code>.irrel</code> — status and list\n"
                   "• <code>.irrel add all</code> (or <code>.irrel all</code>) — import ALL relationships from Iris\n"
                   "• <code>.irrel add @id [chat_code]</code> — add a partner\n"
                   "• <code>.irrel del @id | all</code> — remove partner(s)\n"
                   "• <code>.irrel chat @id code | clear</code> — set/clear chat code\n"
                   "• <code>.irrel now</code> — check right now\n"
                   "• <code>.irrel on / off</code> — enable / disable")
                : ("❓ Неизвестная подкоманда.\n"
                   "• <code>.irrel</code> — статус и список\n"
                   "• <code>.irrel add all</code> (или <code>.irrel all</code>) — подтянуть ВСЕ отношения из «мои отн»\n"
                   "• <code>.irrel add @id [код_беседы]</code> — добавить одного\n"
                   "• <code>.irrel del @id | all</code> — удалить\n"
                   "• <code>.irrel chat @id код | clear</code> — код беседы\n"
                   "• <code>.irrel now</code> — проверить сейчас\n"
                   "• <code>.irrel on / off</code> — вкл / выкл");
        }
    }

    if (need_cancel) cancel_tick(ctx, api);
    else if (need_arm_now) schedule_tick(ctx, api, 1200);

    send_html_reply(ctx, api, reply_html);
}

static void cmd_stopirrel(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    cancel_tick(ctx, api);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);
        g_fsm.enabled = false;
        g_fsm.phase = Phase::IDLE;
        save_state_locked(ctx, api);
        add_trace_locked(en ? "stopped by user" : "остановлен пользователем");
    }
    send_html_reply(ctx, api, en ? "⏹ <b>IrisRel stopped.</b>" : "⏹ <b>IrisRel остановлен.</b>");
}

static const koto_setting_field SETTINGS[] = {
    {"primary_bot", "[ru] Основной бот Iris без @ (по умолч. iris_cm_bot) [en] Primary Iris bot username without @ (default iris_cm_bot)", KOTO_FIELD_STR, DEF_PRIMARY_BOT, nullptr},
    {"fallback_bot", "[ru] Запасной клон Iris без @ (по умолч. iris_moon_bot) [en] Fallback Iris clone username without @ (default iris_moon_bot)", KOTO_FIELD_STR, DEF_FALLBACK_BOT, nullptr},
    {"bot_timeout_sec", "[ru] Таймаут ответа бота в сек перед переключением на клон (по умолч. 10) [en] Bot reply timeout in seconds before switching to fallback (default 10)", KOTO_FIELD_INT, "10", nullptr},
    {"safety_buffer_sec", "[ru] Запас к таймеру Iris в сек (по умолч. 45) [en] Safety buffer seconds added to Iris cooldown (default 45)", KOTO_FIELD_INT, "45", nullptr},
    {"notify_saved", "[ru] Отправлять отчёт о каждом выполненном действии в Избранное [en] Send action reports to Saved Messages", KOTO_FIELD_BOOL, "0", nullptr}
};

static const koto_command COMMANDS[] = {
    {"irrel",     &cmd_irrel,     KOTO_LEVEL_OWNER, "[ru] Авто-трекер и выполнение бесплатных действий отношений в Iris (асинхронно!) [en] Async Iris relationship auto-actions tracker", "[add|del|chat|now|on|off]"},
    {"irisrel",   &cmd_irrel,     KOTO_LEVEL_OWNER, "[ru] Алиас для .irrel [en] Alias for .irrel", "[add|del|chat|now|on|off]"},
    {"stopirrel", &cmd_stopirrel, KOTO_LEVEL_OWNER, "[ru] Остановить фоновый трекер IrisRel [en] Stop IrisRel background tracker", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] IrisRel — асинхронный авто-трекер отношений в Iris (@iris_cm_bot + запасной клон @iris_moon_bot). Подтягивает все отношения через .irrel add all («мои отн»), выполняет доступные бесплатные (✅) действия и ждёт их завершения по таймеру. [en] Async Iris relationship auto-actions tracker (@iris_cm_bot with @iris_moon_bot fallback) featuring auto-sync and cooldown timers.",
    MODULE_VERSION,
    122,
    KOTO_MOD_NO_TWIN,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr,
    0,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/irisrel.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}

extern "C" __attribute__((visibility("default"))) void koto_module_on_timer(
    koto_ctx* ctx, const koto_api* api, const char* timer_id) {
    if (!timer_id || std::strcmp(timer_id, TIMER_ID) != 0) return;
    fsm_step(ctx, api);
}
