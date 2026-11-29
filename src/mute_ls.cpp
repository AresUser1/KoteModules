// mute_ls.cpp — Мут собеседника в личных сообщениях (C++20 ABI 3).
// Порт плагина mute_ls v1.2 (@shit_plugins) для KoteLoader.
// Автоматически удаляет все входящие сообщения в ЛС от замьюченных пользователей
// с поддержкой таймера (30m, 2h, 1d, 1w или навсегда) и уведомлений собеседнику.
// Автор порта: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using json = nlohmann::json;

static constexpr const char* MOD_VERSION = "1.0.0";
static constexpr const char* DB_MUTED_KEY = "muted_users";

// Премиум эмодзи (стандартная палитра KoteLoader)
static constexpr long long EMO_MUTE    = 5471952986970267163LL; // 🔇
static constexpr long long EMO_CHECK   = 5776375003280838798LL; // ✅
static constexpr long long EMO_CROSS   = 5778527486270770928LL; // ❌
static constexpr long long EMO_CLOCK   = 5456591761558245861LL; // ⏳
static constexpr long long EMO_INFO    = 5386596911463541476LL; // ℹ️

struct MutedEntry {
    long long uid = 0;
    std::string name;
    long long until = 0; // unix sec; 0 = навсегда
    long long muted_at = 0;
    long long deleted_count = 0;
};

static std::mutex g_mtx;
static bool g_cache_loaded = false;
static std::map<long long, MutedEntry> g_muted;

// ── Утилиты настроек и строк ──────────────────────────────────────────────────

static std::string to_lower_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            ++i;
        } else if (i + 1 < s.size() && c == 0xD0) {
            unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
            if (c2 >= 0x90 && c2 <= 0x9F) {
                out.push_back(static_cast<char>(0xD0));
                out.push_back(static_cast<char>(c2 + 0x20));
            } else if (c2 >= 0xA0 && c2 <= 0xAF) {
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(c2 - 0x20));
            } else if (c2 == 0x81) { // Ё -> ё
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(0x91));
            } else {
                out.push_back(static_cast<char>(c));
                out.push_back(static_cast<char>(c2));
            }
            i += 2;
        } else {
            out.push_back(static_cast<char>(c));
            ++i;
        }
    }
    return out;
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (!api || !api->cfg_get) return def ? def : "";
    char buf[512];
    int n = api->cfg_get(ctx, key, buf, sizeof(buf));
    if (n < 0) return def ? def : "";
    return std::string(buf, static_cast<size_t>(n));
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    if (!api || !api->cfg_get) return def;
    char buf[64];
    int n = api->cfg_get(ctx, key, buf, sizeof(buf));
    if (n <= 0) return def;
    std::string v = to_lower_utf8(koto_utils::trim(std::string(buf, static_cast<size_t>(n))));
    if (v == "1" || v == "true" || v == "yes" || v == "on" || v == "да") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off" || v == "нет") return false;
    return def;
}

static std::string get_prefix(koto_ctx* ctx, const koto_api* api) {
    if (api && api->setting_get) {
        char buf[32];
        int n = api->setting_get(ctx, "prefix", buf, sizeof(buf));
        if (n > 0) return std::string(buf, static_cast<size_t>(n));
    }
    return ".";
}

static void respond(koto_ctx* ctx, const koto_api* api, int flags = 0) {
    if (api->is_outgoing && api->is_outgoing(ctx) && api->c_edit) {
        api->c_edit(ctx, flags);
    } else if (api->c_reply) {
        api->c_reply(ctx, flags);
    }
}

static bool is_private_chat(koto_ctx* ctx, const koto_api* api, long long cid) {
    if (api && api->chat_type) {
        int ct = api->chat_type(ctx);
        if (ct == KOTO_CHAT_PRIVATE) return true;
        if (ct == KOTO_CHAT_GROUP || ct == KOTO_CHAT_CHANNEL) return false;
    }
    return cid > 0;
}

static std::string fetch_display_name(koto_ctx* ctx, const koto_api* api, long long uid) {
    if (!api || uid <= 0) return "ID " + std::to_string(uid);
    char buf[256] = {};
    if (api->user_first_name) {
        int fn = api->user_first_name(ctx, uid, buf, sizeof(buf));
        std::string first = (fn > 0) ? koto_utils::trim(std::string(buf, static_cast<size_t>(fn))) : "";
        std::string last;
        if (api->user_last_name) {
            int ln = api->user_last_name(ctx, uid, buf, sizeof(buf));
            if (ln > 0) last = koto_utils::trim(std::string(buf, static_cast<size_t>(ln)));
        }
        if (!first.empty() && !last.empty()) return first + " " + last;
        if (!first.empty()) return first;
        if (!last.empty()) return last;
    }
    if (api->user_name) {
        int n = api->user_name(ctx, uid, buf, sizeof(buf));
        if (n > 0) {
            std::string s = koto_utils::trim(std::string(buf, static_cast<size_t>(n)));
            if (!s.empty()) return s;
        }
    }
    if (api->user_username) {
        int un = api->user_username(ctx, uid, buf, sizeof(buf));
        if (un > 0) {
            std::string u = koto_utils::trim(std::string(buf, static_cast<size_t>(un)));
            if (!u.empty()) return "@" + u;
        }
    }
    return "ID " + std::to_string(uid);
}

// ── Хранилище замьюченных пользователей ───────────────────────────────────────

static void load_cache_locked(koto_ctx* ctx, const koto_api* api) {
    if (g_cache_loaded) return;
    g_cache_loaded = true;
    g_muted.clear();
    if (!api || !api->db_get) return;
    std::vector<char> buf(65536);
    int n = api->db_get(ctx, DB_MUTED_KEY, buf.data(), static_cast<int>(buf.size()));
    if (n <= 0) return;
    try {
        json j = json::parse(std::string(buf.data(), static_cast<size_t>(n)));
        if (!j.is_object()) return;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_object()) continue;
            long long uid = it.value().value("id", 0LL);
            if (uid <= 0) {
                try { uid = std::stoll(it.key()); } catch (...) { continue; }
            }
            if (uid <= 0) continue;
            MutedEntry e;
            e.uid = uid;
            e.name = it.value().value("name", std::string("ID ") + std::to_string(uid));
            e.until = it.value().value("until", 0LL);
            e.muted_at = it.value().value("muted_at", 0LL);
            e.deleted_count = it.value().value("deleted", 0LL);
            g_muted[uid] = std::move(e);
        }
    } catch (...) {
        g_muted.clear();
    }
}

static void save_cache_locked(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_set) return;
    json j = json::object();
    for (const auto& [uid, e] : g_muted) {
        j[std::to_string(uid)] = {
            {"id", e.uid},
            {"name", e.name},
            {"until", e.until},
            {"muted_at", e.muted_at},
            {"deleted", e.deleted_count}
        };
    }
    std::string dump = j.dump();
    api->db_set(ctx, DB_MUTED_KEY, dump.c_str());
}

static bool prune_expired_locked(koto_ctx* ctx, const koto_api* api, long long now_sec) {
    bool changed = false;
    for (auto it = g_muted.begin(); it != g_muted.end();) {
        if (it->second.until > 0 && it->second.until <= now_sec) {
            it = g_muted.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) save_cache_locked(ctx, api);
    return changed;
}

// ── Парсинг длительности ─────────────────────────────────────────────────────
// Возвращает:
//   > 0  : длительность в секундах
//   == 0 : явно указано «навсегда» (0 / forever / навсегда / perm)
//   < 0  : неверный формат

static long long parse_duration_sec(const std::string& raw) {
    std::string s = to_lower_utf8(koto_utils::trim(raw));
    if (s.empty()) return -1;
    if (s == "0" || s == "forever" || s == "perm" || s == "inf" ||
        s == "навсегда" || s == "вечно" || s == "перм") {
        return 0;
    }

    // Чистое число -> минуты (как в mute_ls.plugin)
    bool all_digits = true;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) { all_digits = false; break; }
    }
    if (all_digits) {
        long long mins = std::strtoll(s.c_str(), nullptr, 10);
        if (mins <= 0) return 0;
        if (mins > 5256000LL) mins = 5256000LL; // cap ~10 years
        return mins * 60LL;
    }

    long long total = 0;
    bool found = false;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) break;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return -1;
        long long num = 0;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
            num = num * 10 + (s[i] - '0');
            if (num > 100000000LL) num = 100000000LL;
            ++i;
        }
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) return -1;

        long long mult = 0;
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 's') { mult = 1; ++i; }
        else if (c == 'm') { mult = 60; ++i; }
        else if (c == 'h') { mult = 3600; ++i; }
        else if (c == 'd') { mult = 86400; ++i; }
        else if (c == 'w') { mult = 604800; ++i; }
        else if (c == 0xD0 || c == 0xD1) {
            if (i + 1 >= s.size()) return -1;
            unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
            // UTF-8 строчные кириллические: с(D1 81), м(D0 BC), ч(D1 87), д(D0 B4), н(D0 BD)
            if (c == 0xD1 && c2 == 0x81) { mult = 1; i += 2; }
            else if (c == 0xD0 && c2 == 0xBC) { mult = 60; i += 2; }
            else if (c == 0xD1 && c2 == 0x87) { mult = 3600; i += 2; }
            else if (c == 0xD0 && c2 == 0xB4) { mult = 86400; i += 2; }
            else if (c == 0xD0 && c2 == 0xBD) { mult = 604800; i += 2; }
            else return -1;
        } else {
            return -1;
        }
        total += num * mult;
        found = true;
    }
    if (!found || total <= 0) return -1;
    if (total > 315360000LL) total = 315360000LL; // 10 лет
    return total;
}

static std::string fmt_until(long long until_sec) {
    if (until_sec <= 0) return "навсегда";
    time_t t = static_cast<time_t>(until_sec);
    struct tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char out[64];
    std::snprintf(out, sizeof(out), "%02d.%02d %02d:%02d",
                  tm_buf.tm_mday, tm_buf.tm_mon + 1, tm_buf.tm_hour, tm_buf.tm_min);
    return out;
}

static std::string fmt_remaining(long long until_sec, long long now_sec) {
    if (until_sec <= 0) return "навсегда";
    long long rem = until_sec - now_sec;
    if (rem <= 0) return "истёк";
    long long d = rem / 86400; rem %= 86400;
    long long h = rem / 3600;  rem %= 3600;
    long long m = rem / 60;    rem %= 60;
    std::string out;
    if (d > 0) out += std::to_string(d) + "д ";
    if (h > 0) out += std::to_string(h) + "ч ";
    if (m > 0) out += std::to_string(m) + "м ";
    if (out.empty()) out = std::to_string(rem) + "с";
    else if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

static bool is_numeric_id(const std::string& tok, long long& out_id) {
    if (tok.empty()) return false;
    size_t i = (tok[0] == '+' || tok[0] == '-') ? 1 : 0;
    if (i >= tok.size()) return false;
    for (; i < tok.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(tok[i]))) return false;
    }
    long long v = std::strtoll(tok.c_str(), nullptr, 10);
    // Telegram user IDs обычно >= 100000; числа <= 99999 считаем длительностью (минутами), если не 6+ цифр
    if (v >= 100000LL) {
        out_id = v;
        return true;
    }
    return false;
}

static std::string extract_username_token(const std::string& tok) {
    std::string s = koto_utils::trim(tok);
    if (s.empty()) return "";
    static const char* PREFIXES[] = {
        "https://t.me/", "http://t.me/", "https://telegram.me/", "http://telegram.me/", "t.me/"
    };
    std::string low = to_lower_utf8(s);
    for (const char* p : PREFIXES) {
        size_t plen = std::strlen(p);
        if (low.rfind(p, 0) == 0) {
            std::string rest = s.substr(plen);
            auto slash = rest.find_first_of("/?");
            if (slash != std::string::npos) rest.resize(slash);
            if (!rest.empty() && rest[0] == '@') rest.erase(0, 1);
            return rest;
        }
    }
    if (s[0] == '@' && s.size() >= 5) return s.substr(1);
    return "";
}

static long long resolve_target_user(koto_ctx* ctx, const koto_api* api,
                                     const std::string& tok, std::string& out_hint) {
    long long uid = 0;
    if (is_numeric_id(tok, uid)) {
        out_hint = "ID " + std::to_string(uid);
        return uid;
    }
    std::string uname = extract_username_token(tok);
    if (!uname.empty() && api && api->resolve) {
        uid = api->resolve(ctx, uname.c_str());
        if (uid > 0) {
            out_hint = "@" + uname;
            return uid;
        }
    }
    return 0;
}

static void send_peer_notice(koto_ctx* ctx, const koto_api* api, long long uid,
                             const char* cfg_key, const char* def_text) {
    if (!api || !api->c_send || uid <= 0) return;
    if (!get_cfg_bool(ctx, api, "notify_peer", false)) return;
    std::string text = koto_utils::trim(get_cfg_str(ctx, api, cfg_key, def_text));
    if (text.empty()) return;
    api->c_reset(ctx);
    api->c_text(ctx, text.c_str());
    api->c_send(ctx, uid, 0);
}

// ── Команды ───────────────────────────────────────────────────────────────────

static void cmd_mutels(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long self_id = api->get_me ? api->get_me(ctx) : 0;
    bool in_pm = is_private_chat(ctx, api, cid);

    std::istringstream iss(args);
    std::vector<std::string> toks;
    for (std::string t; iss >> t;) toks.push_back(t);

    long long target_uid = 0;
    std::string target_hint;
    std::string dur_tok;

    for (const auto& tok : toks) {
        if (target_uid == 0) {
            std::string hint;
            long long resolved = resolve_target_user(ctx, api, tok, hint);
            if (resolved > 0) {
                target_uid = resolved;
                target_hint = hint;
                continue;
            }
            if (!extract_username_token(tok).empty()) {
                api->c_reset(ctx);
                api->c_emoji(ctx, "❌", EMO_CROSS);
                api->c_text(ctx, (" Не удалось найти пользователя " + tok).c_str());
                respond(ctx, api);
                return;
            }
        }
        if (!dur_tok.empty()) dur_tok += " ";
        dur_tok += tok;
    }

    if (target_uid == 0) {
        if (in_pm && cid > 0) {
            target_uid = cid;
        } else if (api->reply_sender_id) {
            long long ruid = api->reply_sender_id(ctx);
            if (ruid > 0) target_uid = ruid;
        }
    }

    if (target_uid <= 0) {
        std::string pfx = get_prefix(ctx, api);
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, " Укажите пользователя или выполните команду в ЛС.\nПример: ");
        api->c_fmt(ctx, (pfx + "mutels 30m").c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, " или ");
        api->c_fmt(ctx, (pfx + "mutels @username 2h").c_str(), KOTO_ENT_CODE);
        respond(ctx, api);
        return;
    }

    if (self_id > 0 && target_uid == self_id) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, " Нельзя замутить самого себя.");
        respond(ctx, api);
        return;
    }

    long long now_sec = static_cast<long long>(std::time(nullptr));
    long long until_sec = 0;

    if (dur_tok.empty()) {
        std::string def_dur = koto_utils::trim(get_cfg_str(ctx, api, "default_duration", "1h"));
        if (!def_dur.empty()) {
            long long sec = parse_duration_sec(def_dur);
            if (sec > 0) until_sec = now_sec + sec;
        }
    } else {
        long long sec = parse_duration_sec(dur_tok);
        if (sec < 0) {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", EMO_CROSS);
            api->c_text(ctx, " Неверный формат времени. Примеры: ");
            api->c_fmt(ctx, "30m", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "2h", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "1d", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "1w", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "навсегда", KOTO_ENT_CODE);
            respond(ctx, api);
            return;
        }
        if (sec > 0) until_sec = now_sec + sec;
    }

    std::string disp_name = fetch_display_name(ctx, api, target_uid);
    if (disp_name.rfind("ID ", 0) == 0 && !target_hint.empty()) {
        disp_name = target_hint;
    }

    bool was_muted = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        load_cache_locked(ctx, api);
        prune_expired_locked(ctx, api, now_sec);
        auto it = g_muted.find(target_uid);
        if (it != g_muted.end()) {
            was_muted = true;
            it->second.name = disp_name;
            it->second.until = until_sec;
            it->second.muted_at = now_sec;
        } else {
            MutedEntry e;
            e.uid = target_uid;
            e.name = disp_name;
            e.until = until_sec;
            e.muted_at = now_sec;
            e.deleted_count = 0;
            g_muted[target_uid] = std::move(e);
        }
        save_cache_locked(ctx, api);
    }

    if (!was_muted) {
        send_peer_notice(ctx, api, target_uid, "notify_text", "Ты в муте.");
    }

    if (in_pm && cid == target_uid && get_cfg_bool(ctx, api, "silent_cmd", false) &&
        api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
        return;
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "🔇", EMO_MUTE);
    api->c_text(ctx, " ");
    api->c_fmt(ctx, disp_name.c_str(), KOTO_ENT_BOLD);
    if (until_sec > 0) {
        api->c_text(ctx, (" замучен в ЛС до " + fmt_until(until_sec) + " (" + fmt_remaining(until_sec, now_sec) + ").").c_str());
    } else {
        api->c_text(ctx, " замучен в ЛС навсегда.");
    }
    respond(ctx, api);
}

static void cmd_unmutels(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    std::string low = to_lower_utf8(args);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    bool in_pm = is_private_chat(ctx, api, cid);
    long long now_sec = static_cast<long long>(std::time(nullptr));

    if (low == "all" || low == "все" || low == "всех") {
        size_t count = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            load_cache_locked(ctx, api);
            prune_expired_locked(ctx, api, now_sec);
            count = g_muted.size();
            g_muted.clear();
            save_cache_locked(ctx, api);
        }
        api->c_reset(ctx);
        api->c_emoji(ctx, "✅", EMO_CHECK);
        if (count > 0) {
            api->c_text(ctx, (" Размутил всех в ЛС (убрано: " + std::to_string(count) + ").").c_str());
        } else {
            api->c_text(ctx, " В муте ЛС никого не было.");
        }
        respond(ctx, api);
        return;
    }

    long long target_uid = 0;
    std::string hint;
    if (!args.empty()) {
        std::istringstream iss(args);
        std::string first;
        iss >> first;
        target_uid = resolve_target_user(ctx, api, first, hint);
    }
    if (target_uid == 0) {
        if (in_pm && cid > 0) {
            target_uid = cid;
        } else if (api->reply_sender_id) {
            long long ruid = api->reply_sender_id(ctx);
            if (ruid > 0) target_uid = ruid;
        }
    }

    if (target_uid <= 0) {
        std::string pfx = get_prefix(ctx, api);
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, " Укажите пользователя или выполните в ЛС.\nПример: ");
        api->c_fmt(ctx, (pfx + "unmutels @username").c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, " или ");
        api->c_fmt(ctx, (pfx + "unmutels all").c_str(), KOTO_ENT_CODE);
        respond(ctx, api);
        return;
    }

    bool removed = false;
    std::string name;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        load_cache_locked(ctx, api);
        prune_expired_locked(ctx, api, now_sec);
        auto it = g_muted.find(target_uid);
        if (it != g_muted.end()) {
            name = it->second.name;
            g_muted.erase(it);
            save_cache_locked(ctx, api);
            removed = true;
        }
    }

    if (!removed) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "ℹ️", EMO_INFO);
        api->c_text(ctx, " Этот пользователь не в муте ЛС.");
        respond(ctx, api);
        return;
    }

    send_peer_notice(ctx, api, target_uid, "notify_unmute_text", "Ты больше не в муте.");

    if (in_pm && cid == target_uid && get_cfg_bool(ctx, api, "silent_cmd", false) &&
        api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
        return;
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "✅", EMO_CHECK);
    api->c_text(ctx, " ");
    api->c_fmt(ctx, name.c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, " размучен в ЛС.");
    respond(ctx, api);
}

static void cmd_mutelsstatus(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    bool in_pm = is_private_chat(ctx, api, cid);
    long long now_sec = static_cast<long long>(std::time(nullptr));

    long long target_uid = 0;
    std::string hint;
    if (!args.empty()) {
        std::istringstream iss(args);
        std::string first;
        iss >> first;
        target_uid = resolve_target_user(ctx, api, first, hint);
    } else if (in_pm && cid > 0) {
        target_uid = cid;
    } else if (api->reply_sender_id) {
        long long ruid = api->reply_sender_id(ctx);
        if (ruid > 0) target_uid = ruid;
    }

    bool enabled = get_cfg_bool(ctx, api, "enabled", true);
    bool found = false;
    MutedEntry entry;
    size_t total_muted = 0;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        load_cache_locked(ctx, api);
        prune_expired_locked(ctx, api, now_sec);
        total_muted = g_muted.size();
        if (target_uid > 0) {
            auto it = g_muted.find(target_uid);
            if (it != g_muted.end()) {
                found = true;
                entry = it->second;
            }
        }
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "🔇", EMO_MUTE);
    api->c_text(ctx, " ");
    api->c_fmt(ctx, "Mute LS", KOTO_ENT_BOLD);
    api->c_text(ctx, enabled ? " · активен\n" : " · выключен в .cfg\n");

    if (target_uid > 0) {
        if (found) {
            api->c_text(ctx, "Пользователь: ");
            api->c_fmt(ctx, entry.name.c_str(), KOTO_ENT_BOLD);
            api->c_text(ctx, "\nСтатус: ");
            if (entry.until > 0) {
                api->c_text(ctx, ("в муте до " + fmt_until(entry.until) + " (осталось " + fmt_remaining(entry.until, now_sec) + ")").c_str());
            } else {
                api->c_text(ctx, "в муте навсегда");
            }
            if (entry.deleted_count > 0) {
                api->c_text(ctx, ("\nУдалено сообщений: " + std::to_string(entry.deleted_count)).c_str());
            }
        } else {
            api->c_text(ctx, "Этот пользователь не в муте ЛС.");
        }
    } else {
        api->c_text(ctx, ("Всего в муте ЛС: " + std::to_string(total_muted)).c_str());
    }
    respond(ctx, api);
}

static void cmd_mutelslist(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    long long now_sec = static_cast<long long>(std::time(nullptr));
    std::vector<MutedEntry> list;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        load_cache_locked(ctx, api);
        prune_expired_locked(ctx, api, now_sec);
        list.reserve(g_muted.size());
        for (const auto& [uid, e] : g_muted) list.push_back(e);
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "🔇", EMO_MUTE);
    api->c_text(ctx, " ");
    api->c_fmt(ctx, "Замьюченные в ЛС", KOTO_ENT_BOLD);
    if (list.empty()) {
        std::string pfx = get_prefix(ctx, api);
        api->c_text(ctx, "\nСписок пуст. Используйте ");
        api->c_fmt(ctx, (pfx + "mutels [30m|2h|1d|навсегда]").c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, " в личном чате.");
        respond(ctx, api);
        return;
    }

    std::sort(list.begin(), list.end(), [](const MutedEntry& a, const MutedEntry& b) {
        return a.name < b.name;
    });

    api->c_text(ctx, (" (" + std::to_string(list.size()) + "):\n\n").c_str());
    for (const auto& e : list) {
        api->c_text(ctx, "• ");
        api->c_fmt(ctx, e.name.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, " (");
        api->c_fmt(ctx, std::to_string(e.uid).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, ") — ");
        if (e.until > 0) {
            api->c_text(ctx, ("до " + fmt_until(e.until) + " · " + fmt_remaining(e.until, now_sec)).c_str());
        } else {
            api->c_text(ctx, "навсегда");
        }
        if (e.deleted_count > 0) {
            api->c_text(ctx, (" · удалено " + std::to_string(e.deleted_count)).c_str());
        }
        api->c_text(ctx, "\n");
    }
    respond(ctx, api);
}

// ── Watcher входящих сообщений в ЛС ──────────────────────────────────────────

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!api) return 0;
    if (api->is_outgoing && api->is_outgoing(ctx)) return 0;
    if (!get_cfg_bool(ctx, api, "enabled", true)) return 0;

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (!is_private_chat(ctx, api, cid)) return 0;

    long long sid = api->sender_id ? api->sender_id(ctx) : 0;
    long long self_id = api->get_me ? api->get_me(ctx) : 0;
    if (self_id > 0 && (sid == self_id || cid == self_id)) return 0;

    long long target_uid = (cid > 0) ? cid : sid;
    if (target_uid <= 0) return 0;

    long long now_sec = static_cast<long long>(std::time(nullptr));
    bool is_muted = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        load_cache_locked(ctx, api);
        auto it = g_muted.find(target_uid);
        if (it == g_muted.end() && sid > 0 && sid != target_uid) {
            it = g_muted.find(sid);
        }
        if (it != g_muted.end()) {
            if (it->second.until > 0 && it->second.until <= now_sec) {
                g_muted.erase(it);
                save_cache_locked(ctx, api);
            } else {
                is_muted = true;
                it->second.deleted_count++;
                save_cache_locked(ctx, api);
            }
        }
    }

    if (!is_muted) return 0;

    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (mid > 0 && api->delete_message) {
        api->delete_message(ctx, cid, mid);
    }
    return 1;
}

// ── Декларация модуля ─────────────────────────────────────────────────────────

static const koto_command COMMANDS[] = {
    {
        "mutels",
        &cmd_mutels,
        KOTO_LEVEL_OWNER,
        "Замутить собеседника в ЛС (автоудаление всех входящих).",
        "[30m|2h|1d|1w|навсегда] [@user|id]"
    },
    {
        "unmutels",
        &cmd_unmutels,
        KOTO_LEVEL_OWNER,
        "Размутить собеседника в ЛС (или all для сброса всех).",
        "[@user|id|all]"
    },
    {
        "mutelsstatus",
        &cmd_mutelsstatus,
        KOTO_LEVEL_OWNER,
        "Статус мута в текущем ЛС или по пользователю.",
        "[@user|id]"
    },
    {
        "mutelslist",
        &cmd_mutelslist,
        KOTO_LEVEL_OWNER,
        "Список всех замьюченных в ЛС пользователей.",
        ""
    }
};

static const koto_setting_field SETTINGS[] = {
    {"enabled",            "Включить автоудаление в ЛС",                KOTO_FIELD_BOOL, "1",                    nullptr},
    {"default_duration",   "Длительность по умолчанию (пусто=навсегда)",KOTO_FIELD_STR,  "1h",                   nullptr},
    {"notify_peer",        "Уведомлять собеседника о муте / размуте",   KOTO_FIELD_BOOL, "0",                    nullptr},
    {"notify_text",        "Текст уведомления при муте",                KOTO_FIELD_STR,  "Ты в муте.",           nullptr},
    {"notify_unmute_text", "Текст уведомления при размуте",             KOTO_FIELD_STR,  "Ты больше не в муте.", nullptr},
    {"silent_cmd",         "Удалять команду .mutels/.unmutels в ЛС",    KOTO_FIELD_BOOL, "0",                    nullptr},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "mute_ls",
    "Мут собеседника в ЛС: автоматически удаляет все входящие сообщения от замьюченных пользователей с таймером и уведомлениями (by Kote).",
    MOD_VERSION,
    60,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_INCOMING,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/mute_ls.so"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
