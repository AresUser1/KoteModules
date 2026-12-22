// chatcopy.cpp — ChatCopy v1.7.0 (порт ChatCopy.py by @SenkoGuardianModules для Kotogram / KoteLoader).
// Модуль для копирования чатов и каналов с поддержкой топиков (форумов), фото, видео, файлов (документов),
// диапазонов ID, фильтров, FloodWait-паузы, живой слежки (.ccwatch) и интерактивной панели (.ccpanel).
//
// Команды:
// • .chatcopy <src> <dest> [start_id:final_id] [-n] [-dmc] [--now] [--noflood] [-status] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text]
// • .ccwatch <src> <dest> [start_id|last] [-n] [-dmc] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text] | list | del <id|all>
// • .ccpanel — интерактивная панель управления (пауза/продолжить/стоп/слежка/кэш)
// • .cchelp — подробная справка по всем командам и флагам
// • .ccclear [topics|watch|all] — очистить кэш маппинга топиков или список слежки
// • .stopchatcopy (алиас .ccstop) — остановить активное копирование
// Автор оригинала: @SenkoGuardianModules | Порт C++ ABI 3: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "chatcopy";
constexpr const char* MODULE_VERSION = "1.7.1";

constexpr const char* DB_WATCHES     = "cc_watches_v1";
constexpr const char* DB_TOPIC_MAP   = "cc_topic_map_v1";

enum class FilterType { All, Media, PhotoVideo, Docs, Text };

static std::string filter_to_str(FilterType f) {
    switch (f) {
        case FilterType::Media:      return "media";
        case FilterType::PhotoVideo: return "photo_video";
        case FilterType::Docs:       return "docs";
        case FilterType::Text:       return "text";
        default:                     return "all";
    }
}

static FilterType filter_from_str(const std::string& s) {
    if (s == "media") return FilterType::Media;
    if (s == "photo_video") return FilterType::PhotoVideo;
    if (s == "docs") return FilterType::Docs;
    if (s == "text") return FilterType::Text;
    return FilterType::All;
}

static std::string filter_label(FilterType f, bool en) {
    switch (f) {
        case FilterType::Media:      return en ? "📎 Media only" : "📎 Только медиа";
        case FilterType::PhotoVideo: return en ? "📷 Photos & videos" : "📷 Фото и видео";
        case FilterType::Docs:       return en ? "💼 Documents" : "💼 Документы";
        case FilterType::Text:       return en ? "📝 Text only" : "📝 Только текст";
        default:                     return en ? "📄 All messages" : "📄 Все сообщения";
    }
}

enum class TaskStatus { Idle, Starting, Copying, FloodWait, Stopped, Finished };

struct CopyOptions {
    std::string src_raw;
    std::string dest_raw;
    long long src_id = 0;
    long long dest_id = 0;
    std::string src_title;
    std::string dest_title;
    int start_id = 1;
    int final_id = 0; // 0 = до конца
    bool drop_author = false;        // -n
    bool drop_media_captions = false;// -dmc
    bool noflood = false;            // --noflood
    bool status_only = false;        // -status
    int forced_dest_topic = 0;       // -theme123
    std::set<int> ignored_topics;    // --itopic 1
    FilterType filter = FilterType::All;
};

struct ActiveTask {
    bool running = false;
    bool paused = false;
    CopyOptions opts;
    int copied = 0;
    int scanned = 0;
    int last_id = 0;
    int floods = 0;
    int flood_total_sec = 0;
    int flood_wait_cur_sec = 0;
    long long started_at = 0;
    TaskStatus status = TaskStatus::Idle;
};

static std::string task_status_label(const ActiveTask& t, bool en) {
    if (t.paused) return en ? "⏸ Paused" : "⏸ На паузе";
    switch (t.status) {
        case TaskStatus::Starting:  return en ? "Starting..." : "Запуск...";
        case TaskStatus::Copying:   return en ? "Copying..." : "Копирование...";
        case TaskStatus::FloodWait: return "⏸ FloodWait " + std::to_string(t.flood_wait_cur_sec) + (en ? "s..." : "с...");
        case TaskStatus::Stopped:   return en ? "Stopped" : "Остановлено";
        case TaskStatus::Finished:  return en ? "Finished" : "Завершено";
        default:                    return en ? "Idle" : "Ожидание";
    }
}

struct WatchRule {
    long long src_id = 0;
    long long dest_id = 0;
    std::string src_title;
    std::string dest_title;
    bool drop_author = false;
    bool drop_media_captions = false;
    int forced_dest_topic = 0;
    std::set<int> ignored_topics;
    FilterType filter = FilterType::All;
    int copied = 0;
};

static std::atomic<bool> g_stop_flag{false};
static std::atomic<bool> g_pause_flag{false};
static std::mutex g_mtx;
static ActiveTask g_task;
static std::unordered_map<std::string, int> g_topic_map; // "src_cid:dest_cid:src_topic" -> dest_topic
static std::vector<WatchRule> g_watches;
static bool g_db_loaded = false;

// ── Утилиты ──────────────────────────────────────────────────────────────────

static std::string trim_str(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
}

static bool get_cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def, int lo, int hi, int& out) {
    out = def;
    if (!api || !api->cfg_get) return false;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return false;
    buf[n] = '\0';
    int v = std::atoi(buf);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    out = v;
    return true;
}

static std::string db_get_str(koto_ctx* ctx, const koto_api* api, const char* key) {
    if (!api || !api->db_get) return "";
    std::vector<char> buf(65536, 0);
    int n = api->db_get(ctx, key, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return "";
    return std::string(buf.data(), static_cast<size_t>(n));
}

static void load_db_once(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_db_loaded) return;
    g_db_loaded = true;

    std::string tm_raw = db_get_str(ctx, api, DB_TOPIC_MAP);
    if (!tm_raw.empty()) {
        auto j = json::parse(tm_raw, nullptr, false);
        if (j.is_object()) {
            for (auto& [k, v] : j.items()) {
                if (v.is_number_integer()) g_topic_map[k] = v.get<int>();
            }
        }
    }

    std::string w_raw = db_get_str(ctx, api, DB_WATCHES);
    if (!w_raw.empty()) {
        auto j = json::parse(w_raw, nullptr, false);
        if (j.is_array()) {
            for (const auto& it : j) {
                if (!it.is_object()) continue;
                WatchRule w;
                w.src_id = it.value("src_id", 0LL);
                w.dest_id = it.value("dest_id", 0LL);
                w.src_title = it.value("src_title", std::string{});
                w.dest_title = it.value("dest_title", std::string{});
                w.drop_author = it.value("drop_author", false);
                w.drop_media_captions = it.value("drop_media_captions", false);
                w.forced_dest_topic = it.value("forced_dest_topic", 0);
                w.filter = filter_from_str(it.value("filter", std::string("all")));
                w.copied = it.value("copied", 0);
                if (it.contains("ignored_topics") && it["ignored_topics"].is_array()) {
                    for (const auto& x : it["ignored_topics"]) {
                        if (x.is_number_integer()) w.ignored_topics.insert(x.get<int>());
                    }
                }
                if (w.src_id != 0 && w.dest_id != 0) g_watches.push_back(std::move(w));
            }
        }
    }
}

static void save_topic_map(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_set) return;
    json j = json::object();
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& [k, v] : g_topic_map) j[k] = v;
    }
    api->db_set(ctx, DB_TOPIC_MAP, j.dump().c_str());
}

static void save_watches(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_set) return;
    json arr = json::array();
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& w : g_watches) {
            json ign = json::array();
            for (int t : w.ignored_topics) ign.push_back(t);
            arr.push_back({
                {"src_id", w.src_id},
                {"dest_id", w.dest_id},
                {"src_title", w.src_title},
                {"dest_title", w.dest_title},
                {"drop_author", w.drop_author},
                {"drop_media_captions", w.drop_media_captions},
                {"forced_dest_topic", w.forced_dest_topic},
                {"ignored_topics", ign},
                {"filter", filter_to_str(w.filter)},
                {"copied", w.copied}
            });
        }
    }
    api->db_set(ctx, DB_WATCHES, arr.dump().c_str());
}

static void sleep_interruptible(int ms) {
    int left = ms;
    while (left > 0 && !g_stop_flag.load()) {
        int step = std::min(left, 200);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        left -= step;
    }
}

static int parse_flood_wait_sec(const std::string& err) {
    auto pos = err.find("FLOOD_WAIT_");
    if (pos == std::string::npos) pos = err.find("FLOOD_PREMIUM_WAIT_");
    if (pos == std::string::npos) return 0;
    while (pos < err.size() && !std::isdigit(static_cast<unsigned char>(err[pos]))) ++pos;
    int sec = 0;
    while (pos < err.size() && std::isdigit(static_cast<unsigned char>(err[pos]))) {
        sec = sec * 10 + (err[pos] - '0');
        ++pos;
    }
    return sec;
}

static std::string fmt_duration(long long sec, bool en) {
    if (sec < 0) sec = 0;
    long long h = sec / 3600;
    long long m = (sec % 3600) / 60;
    long long s = sec % 60;
    std::ostringstream oss;
    if (h > 0) oss << h << (en ? "h " : "ч ");
    if (m > 0 || h > 0) oss << m << (en ? "m " : "м ");
    oss << s << (en ? "s" : "с");
    return oss.str();
}

// ── Резолв чата (поддержка @user, -100..., me, here/., t.me/c/<id>/<topic>) ──

struct ResolvedChat {
    long long chat_id = 0;
    std::string title;
    int detected_topic = 0;
    int detected_msg = 0;
};

static ResolvedChat resolve_chat_spec(koto_ctx* ctx, const koto_api* api, const std::string& raw) {
    ResolvedChat rc;
    std::string s = trim_str(raw);
    if (s.empty()) return rc;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (s == "here" || s == ".") {
        rc.chat_id = api->chat_id ? api->chat_id(ctx) : 0;
        rc.title = (en ? "Current chat (" : "Текущий чат (") + std::to_string(rc.chat_id) + ")";
        return rc;
    }
    if (s == "me" || s == "self" || s == "saved") {
        rc.chat_id = api->get_me ? api->get_me(ctx) : 0;
        rc.title = en ? "Saved Messages" : "Избранное";
        return rc;
    }

    // Разбираем t.me/c/<bare>/<topic_or_msg>[/<msg>]
    auto pos_c = s.find("t.me/c/");
    if (pos_c != std::string::npos) {
        std::string tail = s.substr(pos_c + 7);
        std::vector<std::string> parts;
        std::stringstream ss(tail);
        std::string seg;
        while (std::getline(ss, seg, '/')) {
            if (!seg.empty()) parts.push_back(seg);
        }
        if (!parts.empty() && std::all_of(parts[0].begin(), parts[0].end(), [](unsigned char c) { return std::isdigit(c); })) {
            rc.chat_id = -1000000000000LL - std::atoll(parts[0].c_str());
            rc.title = (en ? "Chat " : "Чат ") + parts[0];
            if (parts.size() >= 3) {
                rc.detected_topic = std::atoi(parts[1].c_str());
                rc.detected_msg = std::atoi(parts[2].c_str());
            } else if (parts.size() == 2) {
                rc.detected_msg = std::atoi(parts[1].c_str());
            }
            // Подгрузим имя через telegram.peer.resolve.v1
            std::string r = koto::services::peer_resolve(ctx, api, std::to_string(rc.chat_id));
            auto j = json::parse(r, nullptr, false);
            if (j.is_object() && j.value("ok", false)) {
                std::string t = j.value("title", j.value("name", std::string{}));
                if (!t.empty()) rc.title = t;
            }
            return rc;
        }
    }

    // Обычный числовой ID
    bool is_num = (!s.empty() && (s[0] == '-' || std::isdigit(static_cast<unsigned char>(s[0]))) &&
                   std::all_of(s.begin() + 1, s.end(), [](unsigned char c) { return std::isdigit(c); }));
    if (is_num) {
        long long id = std::atoll(s.c_str());
        rc.chat_id = id;
        rc.title = s;
        std::string r = koto::services::peer_resolve(ctx, api, s);
        auto j = json::parse(r, nullptr, false);
        if (j.is_object() && j.value("ok", false)) {
            std::string t = j.value("title", j.value("name", std::string{}));
            if (!t.empty()) rc.title = t;
        }
        return rc;
    }

    // @username или t.me/username[/msg]
    std::string target = s;
    auto pos_t = target.find("t.me/");
    if (pos_t != std::string::npos) {
        std::string tail = target.substr(pos_t + 5);
        auto slash = tail.find('/');
        if (slash != std::string::npos) {
            std::string rest = tail.substr(slash + 1);
            rc.detected_msg = std::atoi(rest.c_str());
            target = "@" + tail.substr(0, slash);
        } else {
            target = "@" + tail;
        }
    } else if (!target.empty() && target[0] != '@') {
        target = "@" + target;
    }

    std::string r = koto::services::peer_resolve(ctx, api, target);
    auto j = json::parse(r, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        rc.chat_id = j.value("chat_id", 0LL);
        if (rc.chat_id == 0 && j.contains("peer") && j["peer"].is_object()) {
            long long pid = j["peer"].value("id", 0LL);
            std::string ptype = j["peer"].value("type", "");
            if (ptype == "channel") rc.chat_id = -1000000000000LL - pid;
            else if (ptype == "chat") rc.chat_id = -pid;
            else rc.chat_id = pid;
        }
        rc.title = j.value("title", j.value("name", target));
    }
    return rc;
}

// ── Парсинг аргументов .chatcopy / .ccwatch ──────────────────────────────────

static bool parse_copy_args(koto_ctx* ctx, const koto_api* api, const std::string& raw, CopyOptions& opt) {
    std::istringstream iss(raw);
    std::vector<std::string> toks;
    std::string t;
    while (iss >> t) toks.push_back(t);

    std::vector<std::string> positional;
    for (size_t i = 0; i < toks.size(); ++i) {
        const std::string& a = toks[i];
        if (a == "-n" || a == "--noauth") {
            opt.drop_author = true;
        } else if (a == "-dmc" || a == "--nocapt") {
            opt.drop_media_captions = true;
        } else if (a == "--now") {
            // в Kotogram задача запускается сразу
        } else if (a == "--noflood") {
            opt.noflood = true;
        } else if (a == "-status" || a == "--status") {
            opt.status_only = true;
        } else if (a == "--media") {
            opt.filter = FilterType::Media;
        } else if (a == "--photo_video" || a == "--pv") {
            opt.filter = FilterType::PhotoVideo;
        } else if (a == "--docs" || a == "--files") {
            opt.filter = FilterType::Docs;
        } else if (a == "--text") {
            opt.filter = FilterType::Text;
        } else if (a == "--itopic" && i + 1 < toks.size()) {
            int tid = std::atoi(toks[++i].c_str());
            if (tid > 0) opt.ignored_topics.insert(tid);
        } else if (a.rfind("-theme", 0) == 0 && a.size() > 6) {
            opt.forced_dest_topic = std::atoi(a.substr(6).c_str());
        } else if (a == "-theme" && i + 1 < toks.size()) {
            opt.forced_dest_topic = std::atoi(toks[++i].c_str());
        } else {
            positional.push_back(a);
        }
    }

    if (opt.status_only) return true;
    if (positional.size() < 2) return false;

    opt.src_raw = positional[0];
    opt.dest_raw = positional[1];

    if (positional.size() >= 3) {
        const std::string& rng = positional[2];
        if (rng != "last") {
            auto col = rng.find(':');
            if (col != std::string::npos) {
                int s = std::atoi(rng.substr(0, col).c_str());
                int f = std::atoi(rng.substr(col + 1).c_str());
                if (s > 0) opt.start_id = s;
                if (f > 0) opt.final_id = f;
            } else {
                int s = std::atoi(rng.c_str());
                if (s > 0) opt.start_id = s;
            }
        }
    }

    auto rsrc = resolve_chat_spec(ctx, api, opt.src_raw);
    auto rdst = resolve_chat_spec(ctx, api, opt.dest_raw);
    if (rsrc.chat_id == 0 || rdst.chat_id == 0) return false;

    opt.src_id = rsrc.chat_id;
    opt.src_title = rsrc.title;
    opt.dest_id = rdst.chat_id;
    opt.dest_title = rdst.title;
    if (opt.start_id <= 1 && rsrc.detected_msg > 0) opt.start_id = rsrc.detected_msg;
    if (opt.forced_dest_topic == 0 && rdst.detected_topic > 0) opt.forced_dest_topic = rdst.detected_topic;
    return true;
}

// ── Фильтрация сообщений ─────────────────────────────────────────────────────

static bool msg_matches_filter(const json& m, FilterType f) {
    if (f == FilterType::All) return true;
    bool has_media = m.contains("media") && !m["media"].is_null() &&
                     !(m["media"].is_object() && m["media"].value("_", "") == "messageMediaEmpty") &&
                     !(m["media"].is_object() && m["media"].value("_", "") == "messageMediaWebPage");
    std::string mtype = (has_media && m["media"].is_object()) ? m["media"].value("_", "") : "";
    bool is_photo = (mtype == "messageMediaPhoto");
    bool is_doc = (mtype == "messageMediaDocument");
    bool is_video = false;
    if (is_doc && m["media"].contains("document") && m["media"]["document"].is_object()) {
        std::string mime = m["media"]["document"].value("mime_type", "");
        if (mime.rfind("video/", 0) == 0) is_video = true;
    }

    switch (f) {
        case FilterType::Media:      return has_media;
        case FilterType::PhotoVideo: return is_photo || is_video;
        case FilterType::Docs:       return is_doc && !is_video;
        case FilterType::Text:       return !has_media && !m.value("message", std::string{}).empty();
        default:                     return true;
    }
}

static int extract_msg_topic_id(const json& m) {
    if (!m.is_object() || !m.contains("reply_to") || !m["reply_to"].is_object()) return 0;
    const auto& rt = m["reply_to"];
    if (!rt.value("forum_topic", false)) return 0;
    int top = rt.value("reply_to_top_id", 0);
    if (top > 0) return top;
    return rt.value("reply_to_msg_id", 0);
}

// ── Маппинг топиков форума (авто-создание недостающих в целевом чате) ────────

static std::unordered_map<int, std::string> fetch_forum_topic_titles(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    std::unordered_map<int, std::string> out;
    json req = {{"chat_id", chat_id}, {"limit", 100}};
    std::string raw = koto::services::call(ctx, api, "telegram.forum.topics.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("topics") && j["topics"].is_array()) {
        for (const auto& t : j["topics"]) {
            if (!t.is_object()) continue;
            int id = t.value("id", 0);
            std::string title = t.value("title", std::string{});
            if (id > 0 && !title.empty()) out[id] = title;
        }
    }
    return out;
}

static int resolve_dest_topic(koto_ctx* ctx, const koto_api* api, long long src_cid, long long dest_cid,
                              int src_topic_id, const std::unordered_map<int, std::string>& src_titles) {
    if (src_topic_id <= 1) return 0; // General topic (1) или обычный чат
    std::string key = std::to_string(src_cid) + ":" + std::to_string(dest_cid) + ":" + std::to_string(src_topic_id);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_topic_map.find(key);
        if (it != g_topic_map.end()) return it->second;
    }

    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string title = (en ? "Topic #" : "Топик #") + std::to_string(src_topic_id);
    auto tit = src_titles.find(src_topic_id);
    if (tit != src_titles.end() && !tit->second.empty()) title = tit->second;

    json req = {{"chat_id", dest_cid}, {"title", title}};
    std::string raw = koto::services::call(ctx, api, "telegram.forum.create_topic.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    int new_tid = 0;
    if (j.is_object() && j.value("ok", false)) {
        new_tid = j.value("topic_id", j.value("id", 0));
    }
    if (new_tid > 0) {
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_topic_map[key] = new_tid;
        }
        save_topic_map(ctx, api);
    }
    return new_tid;
}

// ── Пересылка пачки сообщений с автоматической обработкой FloodWait ──────────

static bool forward_batch_with_retry(koto_ctx* ctx, const koto_api* api,
                                     long long from_cid, long long to_cid,
                                     const std::vector<int>& ids,
                                     bool drop_author, bool drop_captions,
                                     int dest_topic_id, int flood_buffer_sec,
                                     int& out_floods, int& out_flood_sec) {
    if (ids.empty()) return true;
    for (int attempt = 0; attempt < 5 && !g_stop_flag.load(); ++attempt) {
        json req = {
            {"from_chat_id", from_cid},
            {"to_chat_id", to_cid},
            {"ids", ids},
            {"drop_author", drop_author},
            {"drop_media_captions", drop_captions}
        };
        if (dest_topic_id > 0) req["top_msg_id"] = dest_topic_id;

        std::string raw = koto::services::call(ctx, api, "telegram.messages.forward.v1", req.dump());
        auto j = json::parse(raw, nullptr, false);
        if (j.is_object() && j.value("ok", false)) return true;

        std::string err = j.is_object() ? j.value("error", std::string{}) : raw;
        int fw = parse_flood_wait_sec(err);
        if (fw > 0) {
            int wait_s = fw + flood_buffer_sec;
            out_floods++;
            out_flood_sec += wait_s;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_task.floods = out_floods;
                g_task.flood_total_sec = out_flood_sec;
                g_task.flood_wait_cur_sec = wait_s;
                g_task.status = TaskStatus::FloodWait;
            }
            sleep_interruptible(wait_s * 1000);
            continue;
        }
        // Если вся пачка упала (например, удалённое/сервисное сообщение в пачке) — пробуем по одному
        if (ids.size() > 1) {
            bool any_ok = false;
            for (int single_id : ids) {
                if (g_stop_flag.load()) break;
                if (forward_batch_with_retry(ctx, api, from_cid, to_cid, {single_id},
                                             drop_author, drop_captions, dest_topic_id,
                                             flood_buffer_sec, out_floods, out_flood_sec)) {
                    any_ok = true;
                }
                sleep_interruptible(250);
            }
            return any_ok;
        }
        return false;
    }
    return false;
}

// ── Статус и панель управления ───────────────────────────────────────────────

static std::string build_panel_html(bool en) {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::ostringstream oss;
    oss << "📊 <b>ChatCopy v" << MODULE_VERSION << "</b>\n\n";
    if (g_task.running) {
        long long elapsed = static_cast<long long>(std::time(nullptr)) - g_task.started_at;
        double speed = (elapsed > 0) ? (g_task.copied * 60.0 / elapsed) : 0.0;
        oss << (en ? "🔄 <b>Active task:</b> " : "🔄 <b>Активная задача:</b> ") << g_task.opts.src_title << " → " << g_task.opts.dest_title << "\n";
        oss << (en ? "├ Status: <code>" : "├ Статус: <code>") << task_status_label(g_task, en) << "</code>\n";
        oss << (en ? "├ Copied: <code>" : "├ Скопировано: <code>") << g_task.copied << "</code> (ID: <code>" << g_task.last_id << "</code>)\n";
        oss << (en ? "├ Filter: " : "├ Фильтр: ") << filter_label(g_task.opts.filter, en) << "\n";
        oss << (en ? "├ Speed: <code>" : "├ Скорость: <code>") << static_cast<int>(speed)
            << (en ? " msg/min</code> | ⏱ " : " сообщ/мин</code> | ⏱ ") << fmt_duration(elapsed, en) << "\n";
        oss << (en ? "└ FloodWaits: <code>" : "└ FloodWait'ов: <code>") << g_task.floods
            << "</code> (~" << g_task.flood_total_sec << (en ? "s)\n\n" : "с)\n\n");
    } else {
        oss << (en ? "ℹ️ No active copy tasks.\n\n" : "ℹ️ Активных задач копирования нет.\n\n");
    }
    oss << (en ? "👀 <b>Watches (.ccwatch):</b> " : "👀 <b>Слежка (.ccwatch):</b> ") << g_watches.size() << "\n";
    oss << (en ? "🧵 <b>Cached topics:</b> " : "🧵 <b>Топиков в кэше:</b> ") << g_topic_map.size();
    return oss.str();
}

static void edit_html_msg(koto_ctx* ctx, const koto_api* api, long long cid, int mid, const std::string& html) {
    if (mid <= 0) return;
    json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
    koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
}

// ── Команда .chatcopy ────────────────────────────────────────────────────────

static void cmd_chatcopy(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_db_once(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ KoteLoader v0.4.25+ (Host 122) is required."
                            : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw_args ? trim_str(raw_args) : "";

    CopyOptions opt;
    if (!parse_copy_args(ctx, api, args, opt)) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ Usage: .chatcopy <src> <dest> [start_id:final_id] [-n] [-dmc] [--noflood] [-status] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text]\nDetails: .cchelp"
            : "❌ Синтаксис: .chatcopy <src> <dest> [start_id:final_id] [-n] [-dmc] [--noflood] [-status] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text]\nПодробно: .cchelp");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (opt.status_only) {
        edit_html_msg(ctx, api, cid, mid, build_panel_html(en));
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (g_task.running) {
            api->c_reset(ctx);
            api->c_text(ctx, en
                ? "⚠️ A copy task is already running! Status: .ccpanel | Stop: .stopchatcopy"
                : "⚠️ Копирование уже идёт! Проверить: .ccpanel | Остановить: .stopchatcopy");
            api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
            return;
        }
        g_stop_flag.store(false);
        g_pause_flag.store(false);
        g_task = ActiveTask{};
        g_task.running = true;
        g_task.opts = opt;
        g_task.last_id = opt.start_id;
        g_task.started_at = static_cast<long long>(std::time(nullptr));
        g_task.status = TaskStatus::Starting;
    }

    int batch_size = 20, delay_sec = 2, flood_buf = 5;
    get_cfg_int(ctx, api, "batch_size", 20, 1, 100, batch_size);
    get_cfg_int(ctx, api, "delay_sec", 2, 0, 60, delay_sec);
    get_cfg_int(ctx, api, "flood_buffer", 5, 0, 120, flood_buf);
    if (opt.noflood) delay_sec = 0;

    edit_html_msg(ctx, api, cid, mid, build_panel_html(en));

    // Подгружаем названия топиков источника (если это форум и -theme не задан принудительно)
    std::unordered_map<int, std::string> src_topics;
    if (opt.forced_dest_topic == 0) {
        src_topics = fetch_forum_topic_titles(ctx, api, opt.src_id);
    }

    int cursor_id = std::max(1, opt.start_id);
    int copied_total = 0;
    int floods = 0, flood_sec = 0;
    long long last_ui_update = 0;

    while (!g_stop_flag.load()) {
        while (g_pause_flag.load() && !g_stop_flag.load()) {
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_task.paused = true;
            }
            sleep_interruptible(500);
        }
        if (g_stop_flag.load()) break;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_task.paused = false;
            g_task.status = TaskStatus::Copying;
        }

        // Читаем пачку сообщений от cursor_id вверх (oldest -> newest) через raw messages.getHistory
        json params = {
            {"peer", opt.src_id},
            {"offset_id", cursor_id},
            {"offset_date", 0},
            {"add_offset", -batch_size},
            {"limit", batch_size},
            {"max_id", opt.final_id > 0 ? (opt.final_id + 1) : 0},
            {"min_id", cursor_id - 1},
            {"hash", 0}
        };
        json tl_req = {{"method", "messages.getHistory"}, {"params", params}};
        std::string raw = koto::services::call(ctx, api, "telegram.tl.invoke.v1", tl_req.dump());
        auto res = json::parse(raw, nullptr, false);

        if (!res.is_object() || !res.value("ok", false)) {
            std::string err = res.is_object() ? res.value("error", std::string{}) : raw;
            int fw = parse_flood_wait_sec(err);
            if (fw > 0) {
                floods++;
                flood_sec += fw + flood_buf;
                sleep_interruptible((fw + flood_buf) * 1000);
                continue;
            }
            break;
        }

        json msgs = json::array();
        if (res.contains("result") && res["result"].is_object() &&
            res["result"].contains("messages") && res["result"]["messages"].is_array()) {
            msgs = res["result"]["messages"];
        }
        if (msgs.empty()) break;

        // Сортируем по возрастанию ID
        std::vector<json> sorted;
        sorted.reserve(msgs.size());
        for (const auto& m : msgs) {
            if (m.is_object() && m.value("id", 0) >= cursor_id) sorted.push_back(m);
        }
        std::sort(sorted.begin(), sorted.end(), [](const json& a, const json& b) {
            return a.value("id", 0) < b.value("id", 0);
        });
        if (sorted.empty()) break;

        int max_seen_id = cursor_id;
        // Группируем по целевому topic_id, чтобы сохранять порядок и пересылать пачками!
        int cur_dest_topic = -1;
        std::vector<int> batch_ids;

        auto flush_batch = [&]() {
            if (batch_ids.empty() || g_stop_flag.load()) return;
            if (forward_batch_with_retry(ctx, api, opt.src_id, opt.dest_id, batch_ids,
                                         opt.drop_author, opt.drop_media_captions,
                                         cur_dest_topic > 0 ? cur_dest_topic : 0,
                                         flood_buf, floods, flood_sec)) {
                copied_total += static_cast<int>(batch_ids.size());
            }
            batch_ids.clear();
            if (delay_sec > 0) sleep_interruptible(delay_sec * 1000);
        };

        for (const auto& m : sorted) {
            if (g_stop_flag.load()) break;
            int id = m.value("id", 0);
            if (id > max_seen_id) max_seen_id = id;
            if (opt.final_id > 0 && id > opt.final_id) continue;
            if (m.value("_", "") != "message") continue; // пропускаем сервисные сообщения

            int src_tid = extract_msg_topic_id(m);
            if (src_tid > 0 && opt.ignored_topics.count(src_tid)) continue;
            if (!msg_matches_filter(m, opt.filter)) continue;

            int dest_tid = (opt.forced_dest_topic > 0)
                ? opt.forced_dest_topic
                : resolve_dest_topic(ctx, api, opt.src_id, opt.dest_id, src_tid, src_topics);

            if (cur_dest_topic != -1 && dest_tid != cur_dest_topic) {
                flush_batch();
            }
            cur_dest_topic = dest_tid;
            batch_ids.push_back(id);
            if (static_cast<int>(batch_ids.size()) >= batch_size) {
                flush_batch();
            }
        }
        flush_batch();

        cursor_id = max_seen_id + 1;
        long long now = static_cast<long long>(std::time(nullptr));
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_task.copied = copied_total;
            g_task.last_id = max_seen_id;
            g_task.floods = floods;
            g_task.flood_total_sec = flood_sec;
        }
        if (now - last_ui_update >= 4) {
            last_ui_update = now;
            edit_html_msg(ctx, api, cid, mid, build_panel_html(en));
        }
        if (opt.final_id > 0 && cursor_id > opt.final_id) break;
    }

    long long duration = static_cast<long long>(std::time(nullptr)) - g_task.started_at;
    double avg_speed = (duration > 0) ? (copied_total * 60.0 / duration) : copied_total;
    bool stopped = g_stop_flag.load();
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_task.running = false;
        g_task.paused = false;
        g_task.copied = copied_total;
        g_task.status = stopped ? TaskStatus::Stopped : TaskStatus::Finished;
    }

    std::ostringstream done;
    done << (stopped
        ? (en ? "🛑 <b>ChatCopy stopped</b>\n\n" : "🛑 <b>ChatCopy остановлен</b>\n\n")
        : (en ? "✅ <b>ChatCopy: task completed</b>\n\n" : "✅ <b>ChatCopy: задача выполнена</b>\n\n"));
    done << "📥 " << opt.src_title << " → 📤 " << opt.dest_title << "\n";
    done << (en ? "📦 Copied: <b>" : "📦 Перенесено: <b>") << copied_total << (en ? "</b> msgs.\n" : "</b> сообщ.\n");
    done << (en ? "📎 Filter: " : "📎 Фильтр: ") << filter_label(opt.filter, en) << "\n";
    done << (en ? "👤 Drop author: " : "👤 Без автора: ") << (opt.drop_author ? (en ? "yes" : "да") : (en ? "no" : "нет"))
         << (en ? " | 💬 Drop captions: " : " | 💬 Без подписей: ") << (opt.drop_media_captions ? (en ? "yes" : "да") : (en ? "no" : "нет")) << "\n";
    done << (en ? "⏱ Duration: <b>" : "⏱ Длительность: <b>") << fmt_duration(duration, en)
         << "</b> (" << static_cast<int>(avg_speed) << (en ? "/min)" : "/мин)");
    if (floods > 0) done << (en ? "\n⏸ FloodWaits: " : "\n⏸ FloodWait'ов: ") << floods << " (~" << flood_sec << (en ? "s)" : "с)");
    edit_html_msg(ctx, api, cid, mid, done.str());
}

// ── Команда .ccwatch ─────────────────────────────────────────────────────────

static void cmd_ccwatch(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_db_once(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw_args ? trim_str(raw_args) : "";

    if (args.empty() || args == "list") {
        std::ostringstream oss;
        oss << (en ? "👀 <b>Active ChatCopy watches (.ccwatch)</b>\n\n"
                   : "👀 <b>Активные слежки ChatCopy (.ccwatch)</b>\n\n");
        std::lock_guard<std::mutex> lk(g_mtx);
        if (g_watches.empty()) {
            oss << (en
                ? "<i>List is empty. Add one:</i>\n<code>.ccwatch &lt;src&gt; &lt;dest&gt; [-n] [-dmc] [-theme123] [--media|--text]</code>"
                : "<i>Список пуст. Добавить:</i>\n<code>.ccwatch &lt;src&gt; &lt;dest&gt; [-n] [-dmc] [-theme123] [--media|--text]</code>");
        } else {
            for (size_t i = 0; i < g_watches.size(); ++i) {
                const auto& w = g_watches[i];
                oss << (i + 1) << ". <b>" << w.src_title << "</b> (<code>" << w.src_id << "</code>) → <b>"
                    << w.dest_title << "</b> | " << filter_label(w.filter, en)
                    << (en ? " | copied: " : " | скоп.: ") << w.copied << "\n";
            }
            oss << (en ? "\n🗑 Delete: <code>.ccwatch del &lt;src_id|all&gt;</code>"
                       : "\n🗑 Удалить: <code>.ccwatch del &lt;src_id|all&gt;</code>");
        }
        edit_html_msg(ctx, api, cid, mid, oss.str());
        return;
    }

    if (args.rfind("del ", 0) == 0 || args.rfind("rm ", 0) == 0) {
        std::string target = trim_str(args.substr(args.find(' ') + 1));
        int removed = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (target == "all" || target == "все") {
                removed = static_cast<int>(g_watches.size());
                g_watches.clear();
            } else {
                long long tid = std::atoll(target.c_str());
                auto it = std::remove_if(g_watches.begin(), g_watches.end(), [&](const WatchRule& w) {
                    return w.src_id == tid;
                });
                removed = static_cast<int>(std::distance(it, g_watches.end()));
                g_watches.erase(it, g_watches.end());
            }
        }
        save_watches(ctx, api);
        api->c_reset(ctx);
        std::string msg = removed > 0
            ? ((en ? "🗑 Removed watches: " : "🗑 Удалено слежек: ") + std::to_string(removed))
            : (en ? "❌ No watch found with that ID." : "❌ Слежка с таким ID не найдена.");
        api->c_text(ctx, msg.c_str());
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    CopyOptions opt;
    if (!parse_copy_args(ctx, api, args, opt)) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ Usage: .ccwatch <src> <dest> [-n] [-dmc] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text]"
            : "❌ Синтаксис: .ccwatch <src> <dest> [-n] [-dmc] [--itopic 1] [-theme123] [--media|--photo_video|--docs|--text]");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    WatchRule w;
    w.src_id = opt.src_id;
    w.dest_id = opt.dest_id;
    w.src_title = opt.src_title;
    w.dest_title = opt.dest_title;
    w.drop_author = opt.drop_author;
    w.drop_media_captions = opt.drop_media_captions;
    w.forced_dest_topic = opt.forced_dest_topic;
    w.ignored_topics = opt.ignored_topics;
    w.filter = opt.filter;

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_watches.erase(std::remove_if(g_watches.begin(), g_watches.end(), [&](const WatchRule& x) {
            return x.src_id == w.src_id && x.dest_id == w.dest_id;
        }), g_watches.end());
        g_watches.push_back(w);
    }
    save_watches(ctx, api);

    std::ostringstream oss;
    oss << (en ? "👀 <b>Watch activated</b>\n" : "👀 <b>Наблюдение активировано</b>\n");
    oss << "ID: <code>" << w.src_id << "</code>\n";
    oss << w.src_title << " → " << w.dest_title << "\n";
    oss << (en ? "👤 Drop author: " : "👤 Без автора: ") << (w.drop_author ? (en ? "yes" : "да") : (en ? "no" : "нет"))
        << (en ? " | 💬 Drop captions: " : " | 💬 Без подписей: ") << (w.drop_media_captions ? (en ? "yes" : "да") : (en ? "no" : "нет")) << "\n";
    oss << (en ? "📎 Filter: " : "📎 Фильтр: ") << filter_label(w.filter, en);
    if (w.forced_dest_topic > 0) oss << (en ? "\n🧵 Destination topic: <code>" : "\n🧵 Топик назначения: <code>") << w.forced_dest_topic << "</code>";
    edit_html_msg(ctx, api, cid, mid, oss.str());
}

// ── Интерактивная панель .ccpanel ────────────────────────────────────────────

static std::string build_panel_md(bool en) {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::ostringstream oss;
    oss << "📊 **ChatCopy v" << MODULE_VERSION << "**\n\n";
    if (g_task.running) {
        long long elapsed = static_cast<long long>(std::time(nullptr)) - g_task.started_at;
        double speed = (elapsed > 0) ? (g_task.copied * 60.0 / elapsed) : 0.0;
        oss << (en ? "🔄 **Active task:** " : "🔄 **Активная задача:** ") << g_task.opts.src_title << " → " << g_task.opts.dest_title << "\n";
        oss << (en ? "├ Status: `" : "├ Статус: `") << task_status_label(g_task, en) << "`\n";
        oss << (en ? "├ Copied: `" : "├ Скопировано: `") << g_task.copied << "` (ID: `" << g_task.last_id << "`)\n";
        oss << (en ? "├ Filter: " : "├ Фильтр: ") << filter_label(g_task.opts.filter, en) << "\n";
        oss << (en ? "├ Speed: `" : "├ Скорость: `") << static_cast<int>(speed)
            << (en ? " msg/min` | ⏱ " : " сообщ/мин` | ⏱ ") << fmt_duration(elapsed, en) << "\n";
        oss << (en ? "└ FloodWaits: `" : "└ FloodWait'ов: `") << g_task.floods
            << "` (~" << g_task.flood_total_sec << (en ? "s)\n\n" : "с)\n\n");
    } else {
        oss << (en ? "ℹ️ No active copy tasks.\n\n" : "ℹ️ Активных задач копирования нет.\n\n");
    }
    oss << (en ? "👀 **Watches (.ccwatch):** " : "👀 **Слежка (.ccwatch):** ") << g_watches.size() << "\n";
    oss << (en ? "🧵 **Cached topics:** " : "🧵 **Топиков в кэше:** ") << g_topic_map.size();
    return oss.str();
}

static void build_panel_buttons(koto_ctx* ctx, const koto_api* api, bool en) {
    bool running = false, paused = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        running = g_task.running;
        paused = g_task.paused;
    }
    if (running) {
        api->c_button(ctx, paused ? (en ? "▶️ Resume" : "▶️ Продолжить") : (en ? "⏸ Pause" : "⏸ Пауза"), paused ? "cc:resume" : "cc:pause", 1);
        api->c_button(ctx, en ? "🛑 Stop" : "🛑 Стоп", "cc:stop", 0);
    }
    api->c_button(ctx, en ? "👀 Watches" : "👀 Слежка", "cc:watch", 1);
    api->c_button(ctx, en ? "🗑 Clear topics" : "🗑 Сброс топиков", "cc:clear_topics", 0);
    api->c_button(ctx, en ? "🔄 Refresh" : "🔄 Обновить", "cc:refresh", 1);
}

static void cmd_ccpanel(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_db_once(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    api->c_reset(ctx);
    std::string md = build_panel_md(en);
    api->c_markdown(ctx, md.c_str());
    build_panel_buttons(ctx, api, en);
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_ccclear(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_db_once(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw_args ? trim_str(raw_args) : "topics";

    std::string msg;
    if (arg == "topics" || arg.empty()) {
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_topic_map.clear();
        }
        save_topic_map(ctx, api);
        msg = en ? "🗑 Topic mapping cache cleared." : "🗑 Кэш маппинга топиков очищен.";
    } else if (arg == "watch" || arg == "watches") {
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_watches.clear();
        }
        save_watches(ctx, api);
        msg = en ? "🗑 Watch list (.ccwatch) cleared." : "🗑 Список слежки (.ccwatch) очищен.";
    } else if (arg == "all" || arg == "все") {
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_topic_map.clear();
            g_watches.clear();
        }
        save_topic_map(ctx, api);
        save_watches(ctx, api);
        msg = en ? "🗑 Topic cache and watch list completely cleared." : "🗑 Кэш топиков и список слежки полностью очищены.";
    } else {
        msg = en ? "ℹ️ Usage: .ccclear topics | watch | all" : "ℹ️ Использование: .ccclear topics | watch | all";
    }

    api->c_reset(ctx);
    api->c_text(ctx, msg.c_str());
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_stopchatcopy(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    g_stop_flag.store(true);
    g_pause_flag.store(false);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "🛑 ChatCopy task stopped." : "🛑 Копирование ChatCopy остановлено.");
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_cchelp(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);

    std::string help = en
        ? std::string("📖 <b>ChatCopy v") + MODULE_VERSION + " Documentation</b>\n\n"
          "<b>1. History copying:</b>\n"
          "<code>.chatcopy &lt;src&gt; &lt;dest&gt; [start:end] [flags]</code>\n"
          "• <code>&lt;src&gt; / &lt;dest&gt;</code> — <code>@username</code>, <code>-100...</code>, <code>here</code>, <code>me</code>, or link <code>t.me/c/...</code>\n"
          "• <code>start:end</code> — message ID range (e.g. <code>100:500</code>)\n"
          "• <code>-n</code> — drop author\n"
          "• <code>-dmc</code> — drop media captions\n"
          "• <code>--noflood</code> — disable artificial delay\n"
          "• <code>-status</code> — show current task status\n"
          "• <code>--itopic 1</code> — ignore a specific forum topic\n"
          "• <code>-theme123</code> — forward everything into topic #123\n"
          "• Filters: <code>--media</code>, <code>--photo_video</code>, <code>--docs</code>, <code>--text</code>\n\n"
          "<b>2. Live watch:</b>\n"
          "<code>.ccwatch &lt;src&gt; &lt;dest&gt; [flags]</code> — auto-forward new messages\n"
          "<code>.ccwatch list</code> / <code>.ccwatch del &lt;id|all&gt;</code>\n\n"
          "<b>3. Controls:</b>\n"
          "<code>.ccpanel</code> — interactive control panel\n"
          "<code>.ccclear topics|watch|all</code> — clear topic cache / watch list\n"
          "<code>.stopchatcopy</code> — stop active copy task"
        : std::string("📖 <b>Документация ChatCopy v") + MODULE_VERSION + "</b>\n\n"
          "<b>1. Копирование истории:</b>\n"
          "<code>.chatcopy &lt;src&gt; &lt;dest&gt; [start:end] [флаги]</code>\n"
          "• <code>&lt;src&gt; / &lt;dest&gt;</code> — <code>@username</code>, <code>-100...</code>, <code>here</code>, <code>me</code> или ссылка <code>t.me/c/...</code>\n"
          "• <code>start:end</code> — диапазон ID сообщений (например <code>100:500</code>)\n"
          "• <code>-n</code> — без автора (drop author)\n"
          "• <code>-dmc</code> — без подписей медиа (drop media captions)\n"
          "• <code>--noflood</code> — без искусственной задержки\n"
          "• <code>-status</code> — показать статус текущей задачи\n"
          "• <code>--itopic 1</code> — игнорировать указанный топик форума\n"
          "• <code>-theme123</code> — пересылать всё в конкретный топик #123\n"
          "• Фильтры: <code>--media</code>, <code>--photo_video</code>, <code>--docs</code>, <code>--text</code>\n\n"
          "<b>2. Живая слежка:</b>\n"
          "<code>.ccwatch &lt;src&gt; &lt;dest&gt; [флаги]</code> — авто-пересылка новых сообщений\n"
          "<code>.ccwatch list</code> / <code>.ccwatch del &lt;id|all&gt;</code>\n\n"
          "<b>3. Управление:</b>\n"
          "<code>.ccpanel</code> — интерактивная панель управления\n"
          "<code>.ccclear topics|watch|all</code> — очистить кэш топиков/слежки\n"
          "<code>.stopchatcopy</code> — остановить активное копирование";

    edit_html_msg(ctx, api, cid, mid, help);
}

// ── Watcher (KOTO_WATCH_ALL): живая слежка .ccwatch ──────────────────────────

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    load_db_once(ctx, api);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    if (cid == 0 || mid <= 0) return 0;

    std::vector<WatchRule> matched;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& w : g_watches) {
            if (w.src_id == cid) matched.push_back(w);
        }
    }
    if (matched.empty()) return 0;

    // Получаем метаданные сообщения (topic_id)
    int src_topic = 0;
    {
        std::string meta_raw = koto::services::call(ctx, api, "koto.msg_meta.v1", "{}");
        auto mj = json::parse(meta_raw, nullptr, false);
        if (mj.is_object()) src_topic = mj.value("topic_id", 0);
    }

    for (const auto& w : matched) {
        if (src_topic > 0 && w.ignored_topics.count(src_topic)) continue;
        // Для текстового фильтра проверяем наличие текста
        if (w.filter == FilterType::Text) {
            const char* txt = api->msg_text ? api->msg_text(ctx) : nullptr;
            if (!txt || !txt[0]) continue;
        }
        int dest_tid = w.forced_dest_topic;
        if (dest_tid == 0 && src_topic > 1) {
            auto titles = fetch_forum_topic_titles(ctx, api, w.src_id);
            dest_tid = resolve_dest_topic(ctx, api, w.src_id, w.dest_id, src_topic, titles);
        }
        json req = {
            {"from_chat_id", w.src_id},
            {"to_chat_id", w.dest_id},
            {"ids", json::array({mid})},
            {"drop_author", w.drop_author},
            {"drop_media_captions", w.drop_media_captions}
        };
        if (dest_tid > 0) req["top_msg_id"] = dest_tid;
        std::string res_raw = koto::services::call(ctx, api, "telegram.messages.forward.v1", req.dump());
        auto rj = json::parse(res_raw, nullptr, false);
        if (rj.is_object() && rj.value("ok", false)) {
            std::lock_guard<std::mutex> lk(g_mtx);
            for (auto& x : g_watches) {
                if (x.src_id == w.src_id && x.dest_id == w.dest_id) x.copied++;
            }
        }
    }
    return 0;
}

static const koto_setting_field SETTINGS[] = {
    {
        "batch_size",
        "[ru] Размер пачки сообщений за один запрос (1–100, по умолч. 20) [en] Batch size per forward request (1-100, default 20)",
        KOTO_FIELD_INT,
        "20",
        nullptr
    },
    {
        "delay_sec",
        "[ru] Задержка между пачками в секундах (по умолч. 2) [en] Delay between batches in seconds (default 2)",
        KOTO_FIELD_INT,
        "2",
        nullptr
    },
    {
        "flood_buffer",
        "[ru] Дополнительные секунды к FloodWait (по умолч. 5) [en] Extra buffer seconds added to FloodWait (default 5)",
        KOTO_FIELD_INT,
        "5",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"chatcopy",     &cmd_chatcopy,     KOTO_LEVEL_OWNER, "[ru] Копирование чата/канала с поддержкой топиков, фильтров и диапазона ID [en] Copy chat/channel with forum topics, filters, and ID ranges", "<src> <dest> [start:end] [flags]"},
    {"ccwatch",      &cmd_ccwatch,      KOTO_LEVEL_OWNER, "[ru] Наблюдение за чатом с авто-пересылкой новых сообщений (list / del <id|all>) [en] Watch chat and auto-forward new messages (list / del <id|all>)", "<src> <dest> [flags]"},
    {"cchelp",       &cmd_cchelp,       KOTO_LEVEL_OWNER, "[ru] Подробная документация по модулю ChatCopy [en] Detailed ChatCopy documentation", nullptr},
    {"ccpanel",      &cmd_ccpanel,      KOTO_LEVEL_OWNER, "[ru] Интерактивная панель управления ChatCopy [en] Interactive ChatCopy control panel", nullptr},
    {"ccclear",      &cmd_ccclear,      KOTO_LEVEL_OWNER, "[ru] Очистить кэш маппинга топиков или список слежки (topics|watch|all) [en] Clear topic mapping cache or watch list (topics|watch|all)", "topics|watch|all"},
    {"stopchatcopy", &cmd_stopchatcopy, KOTO_LEVEL_OWNER, "[ru] Остановить активное копирование ChatCopy [en] Stop active ChatCopy task", nullptr},
    {"ccstop",       &cmd_stopchatcopy, KOTO_LEVEL_OWNER, "[ru] Алиас для .stopchatcopy [en] Alias for .stopchatcopy", nullptr}
};

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->cb_data) return;
    const char* raw = api->cb_data(ctx);
    if (!raw || !raw[0]) return;
    load_db_once(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string cb(raw);

    if (cb == "cc:pause") {
        g_pause_flag.store(true);
        if (api->cb_answer) api->cb_answer(ctx, en ? "⏸ Paused" : "⏸ Поставлено на паузу", 0);
    } else if (cb == "cc:resume") {
        g_pause_flag.store(false);
        if (api->cb_answer) api->cb_answer(ctx, en ? "▶️ Resumed" : "▶️ Продолжено", 0);
    } else if (cb == "cc:stop") {
        g_stop_flag.store(true);
        g_pause_flag.store(false);
        if (api->cb_answer) api->cb_answer(ctx, en ? "🛑 Stopped" : "🛑 Остановлено", 0);
    } else if (cb == "cc:clear_topics") {
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_topic_map.clear();
        }
        save_topic_map(ctx, api);
        if (api->cb_answer) api->cb_answer(ctx, en ? "🗑 Topic cache cleared" : "🗑 Кэш топиков очищен", 0);
    } else if (cb == "cc:watch") {
        std::ostringstream oss;
        oss << (en ? "👀 **ChatCopy Watches**\n\n" : "👀 **Слежка ChatCopy**\n\n");
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_watches.empty()) oss << (en ? "_No active watches._" : "_Нет активных слежек._");
            else {
                for (size_t i = 0; i < g_watches.size(); ++i) {
                    oss << (i + 1) << ". " << g_watches[i].src_title << " → " << g_watches[i].dest_title
                        << " (" << g_watches[i].copied << ")\n";
                }
            }
        }
        api->c_reset(ctx);
        api->c_markdown(ctx, oss.str().c_str());
        api->c_button(ctx, en ? "🔙 Back" : "🔙 Назад", "cc:refresh", 1);
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        return;
    } else if (cb == "cc:refresh") {
        if (api->cb_answer) api->cb_answer(ctx, en ? "🔄 Refreshed" : "🔄 Обновлено", 0);
    } else {
        return;
    }

    api->c_reset(ctx);
    std::string md = build_panel_md(en);
    api->c_markdown(ctx, md.c_str());
    build_panel_buttons(ctx, api, en);
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
}

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] ChatCopy (порт @SenkoGuardianModules) — копирование чатов/каналов с поддержкой топиков (форумов), фото, видео, документов, диапазонов ID, FloodWait, живой слежки (.ccwatch) и панели (.ccpanel). [en] ChatCopy (port of @SenkoGuardianModules) — chat/channel copier with forum topics, photo/video/document filters, ID ranges, FloodWait handling, live watch (.ccwatch), and control panel (.ccpanel).",
    MODULE_VERSION,
    122,
    KOTO_MOD_NO_TWIN,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_ALL,
    &on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/chatcopy.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
