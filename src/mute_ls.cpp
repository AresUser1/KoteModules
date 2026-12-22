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

static constexpr const char* MOD_VERSION = "1.0.5";
static constexpr const char* DB_MUTED_KEY = "muted_users";
static constexpr const char* DB_REV_KEY   = "muted_rev";

// Премиум эмодзи (стандартная палитра KoteLoader)
static constexpr long long EMO_MUTE    = 5471952986970267163LL; // 🔇
static constexpr long long EMO_CHECK   = 5776375003280838798LL; // ✅
static constexpr long long EMO_CROSS   = 5778527486270770928LL; // ❌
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
static long long g_cached_rev = -1;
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

static bool is_en_lang(koto_ctx* ctx, const koto_api* api) {
    return koto_is_lang_en(ctx, api) != 0;
}

static void get_twin_roles(koto_ctx* ctx, const koto_api* api,
                           long long& out_main_uid, bool& out_on_twin,
                           std::vector<long long>* out_all_account_uids = nullptr) {
    out_main_uid = 0;
    out_on_twin = false;
    long long me = (api && api->get_me) ? api->get_me(ctx) : 0;
    if (!api || !api->get_twins_json) return;
    char tbuf[16384];
    int tlen = api->get_twins_json(ctx, tbuf, sizeof(tbuf));
    if (tlen <= 0) return;
    try {
        json arr = json::parse(std::string(tbuf, static_cast<size_t>(tlen)));
        if (!arr.is_array()) return;
        for (const auto& item : arr) {
            if (!item.is_object()) continue;
            long long uid = item.value("uid", 0LL);
            bool is_main = item.value("is_main", false);
            if (uid > 0 && out_all_account_uids) out_all_account_uids->push_back(uid);
            if (is_main && uid > 0) out_main_uid = uid;
            if (me > 0 && uid == me && !is_main) out_on_twin = true;
        }
    } catch (...) {}
}

static bool should_skip_twin_cmd(koto_ctx* ctx, const koto_api* api) {
    long long main_uid = 0;
    bool on_twin = false;
    get_twin_roles(ctx, api, main_uid, on_twin);
    if (!on_twin) return false;
    if (api && api->is_outgoing && api->is_outgoing(ctx)) return false;
    long long sid = (api && api->sender_id) ? api->sender_id(ctx) : 0;
    return main_uid > 0 && sid == main_uid;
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
    long long rev = (api && api->db_get_int) ? api->db_get_int(ctx, DB_REV_KEY, 0) : 0;
    if (g_cache_loaded && rev == g_cached_rev) return;
    g_cache_loaded = true;
    g_cached_rev = rev;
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
    long long prev_rev = (api->db_get_int) ? api->db_get_int(ctx, DB_REV_KEY, 0) : 0;
    long long new_rev = std::max(prev_rev, g_cached_rev) + 1;
    g_cached_rev = new_rev;
    if (api->db_set_int) api->db_set_int(ctx, DB_REV_KEY, new_rev);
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

static std::string strip_duration_filler_words(const std::string& raw) {
    std::istringstream iss(raw);
    std::string out;
    std::string tok;
    while (iss >> tok) {
        std::string low = to_lower_utf8(tok);
        if (low == "на" || low == "for" || low == "в" || low == "на.") continue;
        if (!out.empty()) out += ' ';
        out += tok;
    }
    return out;
}

static long long unit_multiplier(const std::string& u) {
    if (u == "s" || u == "sec" || u == "secs" || u == "second" || u == "seconds" ||
        u == "с" || u == "сек" || u == "секунд" || u == "секунда" || u == "секунду" || u == "секунды") return 1;
    if (u == "m" || u == "min" || u == "mins" || u == "minute" || u == "minutes" ||
        u == "м" || u == "мин" || u == "минут" || u == "минута" || u == "минуту" || u == "минуты") return 60;
    if (u == "h" || u == "hr" || u == "hrs" || u == "hour" || u == "hours" ||
        u == "ч" || u == "час" || u == "часа" || u == "часов") return 3600;
    if (u == "d" || u == "day" || u == "days" ||
        u == "д" || u == "дн" || u == "ден" || u == "день" || u == "дня" || u == "дней") return 86400;
    if (u == "w" || u == "wk" || u == "wks" || u == "week" || u == "weeks" ||
        u == "н" || u == "нед" || u == "неделя" || u == "недели" || u == "недель" || u == "неделю") return 604800;
    return 0;
}

static long long parse_duration_sec(const std::string& raw) {
    std::string s = to_lower_utf8(strip_duration_filler_words(koto_utils::trim(raw)));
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

        size_t ustart = i;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i])) &&
               !std::isdigit(static_cast<unsigned char>(s[i]))) {
            ++i;
        }
        std::string u = s.substr(ustart, i - ustart);
        while (!u.empty() && (u.back() == '.' || u.back() == ',')) u.pop_back();
        long long mult = unit_multiplier(u);
        if (mult <= 0) return -1;
        total += num * mult;
        found = true;
    }
    if (!found || total <= 0) return -1;
    if (total > 315360000LL) total = 315360000LL; // 10 лет
    return total;
}

static std::string fmt_until(long long until_sec, bool en = false) {
    if (until_sec <= 0) return en ? "forever" : "навсегда";
    time_t t = static_cast<time_t>(until_sec);
    struct tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char out[64];
    std::snprintf(out, sizeof(out), "%02d.%02d %02d:%02d",
                  tm_buf.tm_mday, tm_buf.tm_mon + 1, tm_buf.tm_hour, tm_buf.tm_min);
    return out;
}

static std::string fmt_remaining(long long until_sec, long long now_sec, bool en = false) {
    if (until_sec <= 0) return en ? "forever" : "навсегда";
    long long rem = until_sec - now_sec;
    if (rem <= 0) return en ? "expired" : "истёк";
    long long d = rem / 86400; rem %= 86400;
    long long h = rem / 3600;  rem %= 3600;
    long long m = rem / 60;    rem %= 60;
    std::string out;
    if (d > 0) out += std::to_string(d) + (en ? "d " : "д ");
    if (h > 0) out += std::to_string(h) + (en ? "h " : "ч ");
    if (m > 0) out += std::to_string(m) + (en ? "m " : "м ");
    if (out.empty()) out = std::to_string(rem) + (en ? "s" : "с");
    else if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

static std::string strip_tok_punct(std::string s) {
    s = koto_utils::trim(s);
    while (!s.empty() && (s.back() == ',' || s.back() == ';' || s.back() == ':' || s.back() == '>')) s.pop_back();
    while (!s.empty() && (s.front() == '<' || s.front() == ',')) s.erase(0, 1);
    return s;
}

static bool is_numeric_id(const std::string& tok_raw, long long& out_id) {
    std::string tok = strip_tok_punct(tok_raw);
    if (tok.empty()) return false;
    for (char c : tok) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    long long v = std::strtoll(tok.c_str(), nullptr, 10);
    // Telegram user IDs >= 100000; числа < 100000 считаем длительностью (минутами)
    if (v >= 100000LL) {
        out_id = v;
        return true;
    }
    return false;
}

static bool parse_tg_user_url(const std::string& url, long long& out_uid) {
    std::string low = to_lower_utf8(koto_utils::trim(url));
    static constexpr const char* PREFIX = "tg://user?id=";
    if (low.rfind(PREFIX, 0) != 0) return false;
    std::string rest = low.substr(std::strlen(PREFIX));
    size_t stop = rest.find_first_not_of("0123456789");
    if (stop != std::string::npos) rest.resize(stop);
    if (rest.empty()) return false;
    long long v = std::strtoll(rest.c_str(), nullptr, 10);
    if (v <= 0) return false;
    out_uid = v;
    return true;
}

static std::string extract_username_token(const std::string& tok_raw) {
    std::string s = strip_tok_punct(tok_raw);
    if (s.empty()) return "";
    static const char* PREFIXES[] = {
        "https://t.me/", "http://t.me/", "https://telegram.me/", "http://telegram.me/", "t.me/",
        "tg://resolve?domain="
    };
    std::string low = to_lower_utf8(s);
    for (const char* p : PREFIXES) {
        size_t plen = std::strlen(p);
        if (low.rfind(p, 0) == 0) {
            std::string rest = s.substr(plen);
            auto sep = rest.find_first_of("/?&");
            if (sep != std::string::npos) rest.resize(sep);
            if (!rest.empty() && rest[0] == '@') rest.erase(0, 1);
            if (rest.size() >= 4) return rest;
            return "";
        }
    }
    if (s[0] == '@' && s.size() >= 5) return s.substr(1);
    return "";
}

static bool is_bare_username_candidate(const std::string& tok_raw) {
    std::string s = strip_tok_punct(tok_raw);
    if (s.size() < 5 || s.size() > 32) return false;
    unsigned char f = static_cast<unsigned char>(s[0]);
    if (!((f >= 'a' && f <= 'z') || (f >= 'A' && f <= 'Z'))) return false;
    for (unsigned char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    std::string low = to_lower_utf8(s);
    if (low == "forever" || low == "perm" || low == "inf" || low == "all" || low == "for") return false;
    if (unit_multiplier(low) > 0) return false;
    return true;
}

static std::vector<size_t> build_utf16_to_byte_map(const std::string& s) {
    std::vector<size_t> map;
    map.reserve(s.size() + 1);
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t bytes = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : 4;
        if (i + bytes > s.size()) bytes = s.size() - i;
        map.push_back(i);
        if (bytes == 4) map.push_back(i);
        i += bytes;
    }
    map.push_back(s.size());
    return map;
}

struct TargetResolution {
    long long uid = 0;
    std::string hint;
    std::string dur_args;
    std::string error_text;
};

static TargetResolution resolve_command_target(koto_ctx* ctx, const koto_api* api,
                                               const std::string& args_raw, bool is_unmute_cmd = false,
                                               bool en = false) {
    TargetResolution res;
    long long cid = (api && api->chat_id) ? api->chat_id(ctx) : 0;
    long long self_id = (api && api->get_me) ? api->get_me(ctx) : 0;
    bool in_pm = is_private_chat(ctx, api, cid);

    std::string work_args = koto_utils::trim(args_raw);
    std::string full_msg = (api && api->msg_text && api->msg_text(ctx)) ? api->msg_text(ctx) : "";

    // 1. Проверяем inline text-mentions (tg://user?id=...) в аргументах команды
    if (!full_msg.empty() && api && api->msg_entity_count && api->msg_entity) {
        size_t args_pos = !work_args.empty() ? full_msg.find(work_args) : std::string::npos;
        size_t cmd_end = 0;
        if (args_pos != std::string::npos) {
            cmd_end = args_pos;
        } else {
            while (cmd_end < full_msg.size() && std::isspace(static_cast<unsigned char>(full_msg[cmd_end]))) ++cmd_end;
            while (cmd_end < full_msg.size() && !std::isspace(static_cast<unsigned char>(full_msg[cmd_end]))) ++cmd_end;
        }
        auto u16map = build_utf16_to_byte_map(full_msg);
        int cnt = api->msg_entity_count(ctx);
        std::string masked_full = full_msg;
        bool stripped_mention = false;
        for (int i = 0; i < cnt; ++i) {
            int etype = 0, eoff = 0, elen = 0;
            long long doc_id = 0;
            char ubuf[512] = {};
            if (api->msg_entity(ctx, i, &etype, &eoff, &elen, &doc_id, ubuf, sizeof(ubuf)) <= 0 &&
                etype == 0) {
                continue;
            }
            if (etype == KOTO_ENT_URL && eoff >= 0 && elen > 0) {
                long long ent_uid = 0;
                if (parse_tg_user_url(ubuf, ent_uid)) {
                    size_t b_start = (static_cast<size_t>(eoff) < u16map.size()) ? u16map[static_cast<size_t>(eoff)] : full_msg.size();
                    size_t u_end = static_cast<size_t>(eoff + elen);
                    size_t b_end = (u_end < u16map.size()) ? u16map[u_end] : full_msg.size();
                    if (b_start >= cmd_end && b_end > b_start) {
                        if (res.uid == 0) {
                            res.uid = ent_uid;
                            res.hint = koto_utils::trim(full_msg.substr(b_start, b_end - b_start));
                        }
                        for (size_t k = b_start; k < b_end; ++k) masked_full[k] = ' ';
                        stripped_mention = true;
                    }
                }
            }
        }
        if (stripped_mention) {
            work_args = (cmd_end < masked_full.size()) ? koto_utils::trim(masked_full.substr(cmd_end)) : "";
        }
    }

    // 2. Разбираем текстовые токены (ID / tg://user?id= / @user / t.me/user / bare username)
    std::istringstream iss(work_args);
    std::string tok;
    while (iss >> tok) {
        if (res.uid == 0) {
            std::string clean = strip_tok_punct(tok);
            long long uid = 0;
            if (is_numeric_id(clean, uid)) {
                res.uid = uid;
                res.hint = "ID " + std::to_string(uid);
                continue;
            }
            if (parse_tg_user_url(clean, uid)) {
                res.uid = uid;
                res.hint = "ID " + std::to_string(uid);
                continue;
            }
            std::string uname = extract_username_token(clean);
            if (!uname.empty()) {
                if (api && api->resolve) {
                    uid = api->resolve(ctx, uname.c_str());
                }
                if (uid > 0) {
                    res.uid = uid;
                    res.hint = "@" + uname;
                    continue;
                }
                res.error_text = (en ? "User not found: " : "Не удалось найти пользователя ") + clean;
                return res;
            }
            if (!(is_unmute_cmd && (to_lower_utf8(clean) == "all")) &&
                is_bare_username_candidate(clean) && api && api->resolve) {
                uid = api->resolve(ctx, clean.c_str());
                if (uid > 0) {
                    res.uid = uid;
                    res.hint = "@" + clean;
                    continue;
                }
            }
        }
        if (!res.dur_args.empty()) res.dur_args += ' ';
        res.dur_args += tok;
    }

    // 3. Reply / пересланное сообщение имеет приоритет над текущим ЛС
    //    (чтобы в Избранном или в чате с твином реплай на пересылку работал корректно)
    if (res.uid == 0) {
        long long ruid = (api && api->reply_sender_id) ? api->reply_sender_id(ctx) : 0;
        long long fwd_uid = 0;
        std::string fwd_name;
        bool has_reply = (ruid > 0) || (api && api->reply_msg_id && api->reply_msg_id(ctx) > 0);
        if (api && api->host_call_json) {
            char rbuf[4096] = {};
            int rlen = api->host_call_json(ctx, "koto.reply_meta.v1", "{}", rbuf, sizeof(rbuf));
            if (rlen > 0) {
                try {
                    json rm = json::parse(std::string(rbuf, static_cast<size_t>(rlen)));
                    if (rm.is_object()) {
                        if (rm.value("id", 0LL) > 0) has_reply = true;
                        if (ruid <= 0) ruid = rm.value("sender_id", 0LL);
                        if (rm.contains("fwd_from") && rm["fwd_from"].is_object()) {
                            const auto& fwd = rm["fwd_from"];
                            fwd_uid = fwd.value("from_id", 0LL);
                            fwd_name = fwd.value("from_name", std::string());
                        }
                    }
                } catch (...) {}
            }
        }
        if (has_reply) {
            long long main_uid = 0;
            bool on_twin = false;
            std::vector<long long> own_uids;
            get_twin_roles(ctx, api, main_uid, on_twin, &own_uids);
            auto is_own_acc = [&](long long u) {
                if (u <= 0) return false;
                if (u == self_id || (main_uid > 0 && u == main_uid)) return true;
                return std::find(own_uids.begin(), own_uids.end(), u) != own_uids.end();
            };
            bool prefer_fwd = (cid == self_id || is_own_acc(ruid) || is_own_acc(cid));
            if (fwd_uid > 0 && fwd_uid != self_id && prefer_fwd) {
                res.uid = fwd_uid;
                if (!fwd_name.empty()) res.hint = fwd_name;
            } else if ((cid == self_id || is_own_acc(ruid)) && fwd_uid <= 0 && !fwd_name.empty()) {
                res.error_text = en
                    ? ("Forwarded message from \"" + fwd_name + "\" has a hidden profile (forward privacy). Specify @username or ID.")
                    : ("У пересланного сообщения от «" + fwd_name + "» скрыт профиль (настройки приватности пересылки). Укажите @username или ID.");
                return res;
            } else if (ruid > 0 && !(ruid == self_id && in_pm && cid > 0 && cid != self_id)) {
                res.uid = ruid;
            } else if (fwd_uid > 0) {
                res.uid = fwd_uid;
                if (!fwd_name.empty()) res.hint = fwd_name;
            }
        }
    }

    // 4. Только если цель не задана явно и нет реплая — текущий собеседник в ЛС
    if (res.uid == 0 && in_pm && cid > 0 && cid != self_id) {
        res.uid = cid;
    }

    return res;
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
    if (should_skip_twin_cmd(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);
    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long self_id = api->get_me ? api->get_me(ctx) : 0;
    bool in_pm = is_private_chat(ctx, api, cid);

    TargetResolution tr = resolve_command_target(ctx, api, args, false, en);
    if (!tr.error_text.empty()) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, (" " + tr.error_text).c_str());
        respond(ctx, api);
        return;
    }

    long long target_uid = tr.uid;
    std::string target_hint = tr.hint;
    std::string dur_tok = strip_duration_filler_words(tr.dur_args);

    if (target_uid <= 0) {
        std::string pfx = get_prefix(ctx, api);
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, en
            ? " Specify a user (@username, ID, reply) or run in PM.\nExample: "
            : " Укажите пользователя (@username, ID, ответ на сообщение) или выполните команду в ЛС.\nПример: ");
        api->c_fmt(ctx, (pfx + "mutels 30m").c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? " or " : " или ");
        api->c_fmt(ctx, (pfx + "mutels @username 2h").c_str(), KOTO_ENT_CODE);
        respond(ctx, api);
        return;
    }

    if (self_id > 0 && target_uid == self_id) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, en ? " Cannot mute yourself." : " Нельзя замутить самого себя.");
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
            api->c_text(ctx, en ? " Invalid duration format. Examples: " : " Неверный формат времени. Примеры: ");
            api->c_fmt(ctx, "30m", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "2h", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "1d", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, "1w", KOTO_ENT_CODE);
            api->c_text(ctx, ", ");
            api->c_fmt(ctx, en ? "forever" : "навсегда", KOTO_ENT_CODE);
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
        send_peer_notice(ctx, api, target_uid, "notify_text", en ? "You are muted." : "Ты в муте.");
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
        api->c_text(ctx, (en
            ? (" muted in PM until " + fmt_until(until_sec, true) + " (" + fmt_remaining(until_sec, now_sec, true) + ").")
            : (" замучен в ЛС до " + fmt_until(until_sec, false) + " (" + fmt_remaining(until_sec, now_sec, false) + ").")).c_str());
    } else {
        api->c_text(ctx, en ? " muted in PM forever." : " замучен в ЛС навсегда.");
    }
    respond(ctx, api);
}

static void cmd_unmutels(koto_ctx* ctx, const koto_api* api) {
    if (should_skip_twin_cmd(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);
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
            api->c_text(ctx, (en
                ? (" Unmuted everyone in PM (removed: " + std::to_string(count) + ").")
                : (" Размутил всех в ЛС (убрано: " + std::to_string(count) + ").")).c_str());
        } else {
            api->c_text(ctx, en ? " No users were muted in PM." : " В муте ЛС никого не было.");
        }
        respond(ctx, api);
        return;
    }

    TargetResolution tr = resolve_command_target(ctx, api, args, true, en);
    if (!tr.error_text.empty()) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, (" " + tr.error_text).c_str());
        respond(ctx, api);
        return;
    }
    long long target_uid = (!tr.dur_args.empty() && tr.hint.empty()) ? 0 : tr.uid;

    if (target_uid <= 0) {
        std::string pfx = get_prefix(ctx, api);
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, en
            ? " Specify a user (@username, ID, reply) or run in PM.\nExample: "
            : " Укажите пользователя (@username, ID, ответ) или выполните в ЛС.\nПример: ");
        api->c_fmt(ctx, (pfx + "unmutels @username").c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? " or " : " или ");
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
        api->c_text(ctx, en ? " This user is not muted in PM." : " Этот пользователь не в муте ЛС.");
        respond(ctx, api);
        return;
    }

    send_peer_notice(ctx, api, target_uid, "notify_unmute_text", en ? "You are no longer muted." : "Ты больше не в муте.");

    if (in_pm && cid == target_uid && get_cfg_bool(ctx, api, "silent_cmd", false) &&
        api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
        return;
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "✅", EMO_CHECK);
    api->c_text(ctx, " ");
    api->c_fmt(ctx, name.c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? " unmuted in PM." : " размучен в ЛС.");
    respond(ctx, api);
}

static void cmd_mutelsstatus(koto_ctx* ctx, const koto_api* api) {
    if (should_skip_twin_cmd(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);
    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    long long now_sec = static_cast<long long>(std::time(nullptr));

    TargetResolution tr = resolve_command_target(ctx, api, args, false, en);
    if (!tr.error_text.empty()) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, (" " + tr.error_text).c_str());
        respond(ctx, api);
        return;
    }
    long long target_uid = (!tr.dur_args.empty() && tr.hint.empty()) ? 0 : tr.uid;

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
    api->c_text(ctx, en
        ? (enabled ? " · active\n" : " · disabled in .cfg\n")
        : (enabled ? " · активен\n" : " · выключен в .cfg\n"));

    if (target_uid > 0) {
        if (found) {
            api->c_text(ctx, en ? "User: " : "Пользователь: ");
            api->c_fmt(ctx, entry.name.c_str(), KOTO_ENT_BOLD);
            api->c_text(ctx, en ? "\nStatus: " : "\nСтатус: ");
            if (entry.until > 0) {
                api->c_text(ctx, (en
                    ? ("muted until " + fmt_until(entry.until, true) + " (" + fmt_remaining(entry.until, now_sec, true) + " left)")
                    : ("в муте до " + fmt_until(entry.until, false) + " (осталось " + fmt_remaining(entry.until, now_sec, false) + ")")).c_str());
            } else {
                api->c_text(ctx, en ? "muted forever" : "в муте навсегда");
            }
            if (entry.deleted_count > 0) {
                api->c_text(ctx, ((en ? "\nDeleted messages: " : "\nУдалено сообщений: ") + std::to_string(entry.deleted_count)).c_str());
            }
        } else {
            api->c_text(ctx, en ? "This user is not muted in PM." : "Этот пользователь не в муте ЛС.");
        }
    } else {
        api->c_text(ctx, ((en ? "Total muted in PM: " : "Всего в муте ЛС: ") + std::to_string(total_muted)).c_str());
    }
    respond(ctx, api);
}

static void cmd_mutelslist(koto_ctx* ctx, const koto_api* api) {
    if (should_skip_twin_cmd(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);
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
    api->c_fmt(ctx, en ? "Muted in PM" : "Замьюченные в ЛС", KOTO_ENT_BOLD);
    if (list.empty()) {
        std::string pfx = get_prefix(ctx, api);
        api->c_text(ctx, en ? "\nList is empty. Use " : "\nСписок пуст. Используйте ");
        api->c_fmt(ctx, (pfx + (en ? "mutels [30m|2h|1d|forever]" : "mutels [30m|2h|1d|навсегда]")).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? " in a private chat." : " в личном чате.");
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
            api->c_text(ctx, ((en ? "until " : "до ") + fmt_until(e.until, en) + " · " + fmt_remaining(e.until, now_sec, en)).c_str());
        } else {
            api->c_text(ctx, en ? "forever" : "навсегда");
        }
        if (e.deleted_count > 0) {
            api->c_text(ctx, ((en ? " · deleted " : " · удалено ") + std::to_string(e.deleted_count)).c_str());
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
        "[ru] Замутить собеседника в ЛС (автоудаление всех входящих). [en] Mute a user in PM (auto-deletes all incoming messages).",
        "[30m|2h|1d|1w|forever] [@user|id]"
    },
    {
        "unmutels",
        &cmd_unmutels,
        KOTO_LEVEL_OWNER,
        "[ru] Размутить собеседника в ЛС (или all для сброса всех). [en] Unmute a user in PM (or all to unmute everyone).",
        "[@user|id|all]"
    },
    {
        "mutelsstatus",
        &cmd_mutelsstatus,
        KOTO_LEVEL_OWNER,
        "[ru] Статус мута в текущем ЛС или по пользователю. [en] Show PM mute status for the current chat or a user.",
        "[@user|id]"
    },
    {
        "mutelslist",
        &cmd_mutelslist,
        KOTO_LEVEL_OWNER,
        "[ru] Список всех замьюченных в ЛС пользователей. [en] List all users muted in PM.",
        ""
    }
};

static const koto_setting_field SETTINGS[] = {
    {"enabled",            "[ru] Включить автоудаление в ЛС [en] Enable auto-deletion in PM",                                     KOTO_FIELD_BOOL, "1",                    nullptr},
    {"default_duration",   "[ru] Длительность по умолчанию (пусто — навсегда) [en] Default duration (empty = forever)",           KOTO_FIELD_STR,  "1h",                   nullptr},
    {"notify_peer",        "[ru] Уведомлять собеседника о муте / размуте [en] Notify user on mute / unmute",                      KOTO_FIELD_BOOL, "0",                    nullptr},
    {"notify_text",        "[ru] Текст уведомления при муте [en] Mute notification text",                                         KOTO_FIELD_STR,  "Ты в муте.",           nullptr},
    {"notify_unmute_text", "[ru] Текст уведомления при размуте [en] Unmute notification text",                                    KOTO_FIELD_STR,  "Ты больше не в муте.", nullptr},
    {"silent_cmd",         "[ru] Удалять команду .mutels/.unmutels в ЛС [en] Delete .mutels/.unmutels command in PM",             KOTO_FIELD_BOOL, "0",                    nullptr},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "mute_ls",
    "[ru] Мут собеседника в ЛС: автоматически удаляет все входящие сообщения от замьюченных пользователей с таймером и уведомлениями (by Kote). [en] PM mute: automatically deletes all incoming messages from muted users with timer and notifications (by Kote).",
    MOD_VERSION,
    60,
    KOTO_MOD_TWINS,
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
