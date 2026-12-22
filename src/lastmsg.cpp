// lastmsg.cpp — Модуль проверки давности последнего сообщения пользователей для Kotogram / KoteLoader (C++ ABI 3).
// Портирован из Python-модуля lastmsg.py (v1.0.0) с расширением:
// • Проверка давности последнего сообщения участников текущего чата (.lastmsg)
// • Поддержка целевого чата по ссылке / @username / chat_id (.lastmsg <ссылка/ID> [глубина])
//   — сканирует указанный чат, а прогресс и итог (текст или .txt) отправляет в чат, где запущена команда
// • Сортировка от активных к неактивным, фильтрация ботов и удалённых аккаунтов
// • Автоматическая выгрузка отчёта в .txt файл при длине >= 4000 символов
// • Остановка длительного сканирования командой .stoplastmsg
// Автор: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using json = nlohmann::json;

namespace {

static const char* MODULE_NAME    = "lastmsg";
static const char* MODULE_VERSION = "1.1.1";

static constexpr int DEFAULT_SCAN_LIMIT = 15000;
static constexpr int MIN_SCAN_LIMIT     = 200;
static constexpr int MAX_SCAN_LIMIT     = 200000;
static constexpr int INLINE_UTF16_LIMIT = 4000;

static std::atomic<bool> g_stop_scan{false};
static std::atomic<bool> g_scan_running{false};

// ── Вспомогательные функции строк и UTF-16 ──────────────────────────────────

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

static bool is_signed_int(const std::string& s) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (s.size() == 1) return false;
        i = 1;
    }
    for (; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}

static size_t utf16_length(const std::string& s) {
    size_t units = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t n = s.size();
    for (size_t i = 0; i < n; ) {
        unsigned char c = p[i];
        if (c < 0x80) {
            units += 1;
            i += 1;
        } else if ((c & 0xE0) == 0xC0) {
            units += 1;
            i += (i + 2 <= n) ? 2 : (n - i);
        } else if ((c & 0xF0) == 0xE0) {
            units += 1;
            i += (i + 3 <= n) ? 3 : (n - i);
        } else if ((c & 0xF8) == 0xF0) {
            units += 2; // суррогатная пара UTF-16
            i += (i + 4 <= n) ? 4 : (n - i);
        } else {
            units += 1;
            i += 1;
        }
    }
    return units;
}

static bool is_own_command(koto_ctx* ctx, const koto_api* api) {
    if (!api || !ctx) return false;
    if (api->is_outgoing && api->is_outgoing(ctx)) return true;
    long long me = api->get_me ? api->get_me(ctx) : 0;
    long long sid = api->sender_id ? api->sender_id(ctx) : 0;
    return (me != 0 && sid == me);
}

static void send_status(koto_ctx* ctx, const koto_api* api, bool is_mine, bool allow_reply_fallback = true) {
    if (is_mine) {
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    } else if (allow_reply_fallback) {
        api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
    }
}

// ── Форматирование длительности (1:1 с lastmsg.py) ──────────────────────────

static std::string format_duration_lastmsg(long long seconds, bool has_msg, bool en,
                                           bool reached_history_end, int scanned_messages) {
    if (!has_msg) {
        if (reached_history_end) {
            return en ? "No messages found" : "Сообщений не найдено";
        }
        if (en) {
            return "No messages found (in last " + std::to_string(scanned_messages) + " msgs)";
        }
        return "Сообщений не найдено (в последних " + std::to_string(scanned_messages) + " сообщ.)";
    }

    if (seconds < 0) seconds = 0;
    if (seconds < 60) {
        return en ? "Just now" : "Только что";
    }

    long long minutes = seconds / 60;
    long long hours   = minutes / 60; minutes %= 60;
    long long days    = hours / 24;   hours   %= 24;

    long long years   = days / 365;   days    %= 365;
    long long months  = days / 30;    days    %= 30;
    long long weeks   = days / 7;     days    %= 7;

    std::vector<std::string> parts;
    if (en) {
        if (years  > 0) parts.push_back(std::to_string(years)  + "y.");
        if (months > 0) parts.push_back(std::to_string(months) + "mo.");
        if (weeks  > 0) parts.push_back(std::to_string(weeks)  + "w.");
        if (days   > 0) parts.push_back(std::to_string(days)   + "d.");
        if (hours  > 0) parts.push_back(std::to_string(hours)  + "h.");
        if (minutes > 0) parts.push_back(std::to_string(minutes) + "m.");
    } else {
        if (years  > 0) parts.push_back(std::to_string(years)  + "г.");
        if (months > 0) parts.push_back(std::to_string(months) + "мес.");
        if (weeks  > 0) parts.push_back(std::to_string(weeks)  + "н.");
        if (days   > 0) parts.push_back(std::to_string(days)   + "д.");
        if (hours  > 0) parts.push_back(std::to_string(hours)  + "ч.");
        if (minutes > 0) parts.push_back(std::to_string(minutes) + "м.");
    }

    if (parts.empty()) {
        return en ? "Just now" : "Только что";
    }

    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += ' ';
        out += parts[i];
    }
    return out;
}

// ── Парсинг аргумента (ссылка / @username / chat_id / глубина) ──────────────

enum class TargetKind {
    CurrentChat,
    NumericId,
    PrivateChannelLink, // t.me/c/<bare_id>/...
    Username,           // @user or t.me/user
    InviteLink          // t.me/+... or t.me/joinchat/...
};

struct ParsedArgs {
    TargetKind kind = TargetKind::CurrentChat;
    long long numeric_id = 0;
    std::string username;
    int scan_limit = DEFAULT_SCAN_LIMIT;
    bool has_explicit_target = false;
};

static std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) out.push_back(tok);
    return out;
}

static bool parse_limit_token(const std::string& tok, int& out_limit) {
    std::string low = to_lower_ascii(tok);
    std::string num_str;
    if (low.rfind("limit=", 0) == 0) {
        num_str = low.substr(6);
    } else if (low.rfind("depth=", 0) == 0) {
        num_str = low.substr(6);
    } else if (is_signed_int(tok)) {
        num_str = tok;
    } else {
        return false;
    }
    if (!is_signed_int(num_str)) return false;
    try {
        long long v = std::stoll(num_str);
        if (v <= 0) return false;
        if (v < MIN_SCAN_LIMIT) v = MIN_SCAN_LIMIT;
        if (v > MAX_SCAN_LIMIT) v = MAX_SCAN_LIMIT;
        out_limit = static_cast<int>(v);
        return true;
    } catch (...) {
        return false;
    }
}

static ParsedArgs parse_lastmsg_args(const std::string& raw_args) {
    ParsedArgs res;
    auto tokens = split_ws(koto_utils::trim(raw_args));
    if (tokens.empty()) return res;

    // Если 1 токен вида limit=30000 / depth=30000 — это глубина для текущего чата
    {
        std::string low0 = to_lower_ascii(tokens[0]);
        if (low0.rfind("limit=", 0) == 0 || low0.rfind("depth=", 0) == 0) {
            parse_limit_token(tokens[0], res.scan_limit);
            return res;
        }
    }

    // Первый токен — целевой чат (ссылка / @username / chat_id)
    std::string target = tokens[0];
    res.has_explicit_target = true;

    // Необязательный второй токен — глубина сканирования истории
    if (tokens.size() >= 2) {
        parse_limit_token(tokens[1], res.scan_limit);
    }

    // Убираем обрамляющие скобки/кавычки/запятые
    while (!target.empty() && (target.front() == '<' || target.front() == '"' || target.front() == '\'')) {
        target.erase(target.begin());
    }
    while (!target.empty() && (target.back() == '>' || target.back() == '"' || target.back() == '\'' || target.back() == ',')) {
        target.pop_back();
    }

    // Проверяем числовой ID (до разбора URL)
    if (is_signed_int(target)) {
        try {
            res.kind = TargetKind::NumericId;
            res.numeric_id = std::stoll(target);
            return res;
        } catch (...) {}
    }

    // Разбор ссылок t.me / telegram.me / telegram.dog
    std::string work = target;
    std::string work_low = to_lower_ascii(work);
    const char* prefixes[] = {
        "https://t.me/", "http://t.me/", "t.me/",
        "https://telegram.me/", "http://telegram.me/", "telegram.me/",
        "https://telegram.dog/", "http://telegram.dog/", "telegram.dog/"
    };
    bool is_link = false;
    for (const char* pfx : prefixes) {
        size_t plen = std::strlen(pfx);
        if (work_low.rfind(pfx, 0) == 0) {
            work = work.substr(plen);
            is_link = true;
            break;
        }
    }

    // Отрезаем ?query и #fragment
    size_t qpos = work.find_first_of("?#");
    if (qpos != std::string::npos) work = work.substr(0, qpos);
    while (!work.empty() && work.back() == '/') work.pop_back();

    if (is_link) {
        std::string wlow = to_lower_ascii(work);
        if (!work.empty() && (work[0] == '+' || wlow.rfind("joinchat/", 0) == 0)) {
            res.kind = TargetKind::InviteLink;
            res.username = work;
            return res;
        }
        if (wlow.rfind("c/", 0) == 0) {
            std::string rest = work.substr(2);
            size_t slash = rest.find('/');
            std::string id_part = (slash == std::string::npos) ? rest : rest.substr(0, slash);
            if (is_signed_int(id_part)) {
                try {
                    long long bare = std::stoll(id_part);
                    if (bare > 0) {
                        res.kind = TargetKind::PrivateChannelLink;
                        res.numeric_id = -1000000000000LL - bare;
                        return res;
                    }
                } catch (...) {}
            }
        }
        size_t slash = work.find('/');
        if (slash != std::string::npos) work = work.substr(0, slash);
    }

    if (!work.empty() && work[0] == '@') work = work.substr(1);
    res.kind = TargetKind::Username;
    res.username = work;
    return res;
}

// ── Структуры участников и отчёта ───────────────────────────────────────────

struct ParticipantInfo {
    long long id = 0;
    std::string name;
    std::string username;
    bool is_bot = false;
    bool deleted = false;
};

struct ActivityResult {
    long long id = 0;
    std::string name;
    std::string username;
    std::string duration_str;
    long long sort_key = LLONG_MAX;
    bool has_msg = false;
};

// ── Вспомогательные чтения JSON от хоста ────────────────────────────────────

static long long bare_chat_id(long long cid) {
    if (cid <= -1000000000000LL) return -(cid + 1000000000000LL);
    if (cid < 0) return -cid;
    return cid;
}

static bool same_chat_id(long long a, long long b) {
    if (a == 0 || b == 0) return false;
    if (a == b) return true;
    return bare_chat_id(a) == bare_chat_id(b);
}

static json fetch_chat_full(koto_ctx* ctx, const koto_api* api, long long cid) {
    if (!api || !api->chat_full_json || cid == 0) return json::object();
    std::vector<char> buf(65536, 0);
    int len = api->chat_full_json(ctx, cid, buf.data(), static_cast<int>(buf.size()));
    if (len >= static_cast<int>(buf.size()) && len <= 1024 * 1024) {
        buf.resize(static_cast<size_t>(len) + 16, 0);
        len = api->chat_full_json(ctx, cid, buf.data(), static_cast<int>(buf.size()));
    }
    if (len <= 0) return json::object();
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(len)), nullptr, false);
    return j.is_object() ? j : json::object();
}

static json fetch_user_full(koto_ctx* ctx, const koto_api* api, long long uid) {
    if (!api || !api->user_full_json || uid <= 0) return json::object();
    std::vector<char> buf(4096, 0);
    int len = api->user_full_json(ctx, uid, buf.data(), static_cast<int>(buf.size()));
    if (len >= static_cast<int>(buf.size()) && len <= 65536) {
        buf.resize(static_cast<size_t>(len) + 16, 0);
        len = api->user_full_json(ctx, uid, buf.data(), static_cast<int>(buf.size()));
    }
    if (len <= 0) return json::object();
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(len)), nullptr, false);
    return j.is_object() ? j : json::object();
}

static void warm_archive_dialogs(koto_ctx* ctx, const koto_api* api) {
    if (!koto::services::available(ctx, api, 74)) return;
    koto::services::call(ctx, api, "telegram.dialogs.v1", "{\"limit\":200,\"folder_id\":1}");
}

static bool host_supports_messages_search(koto_ctx* ctx, const koto_api* api) {
    if (!koto::services::available(ctx, api, 121)) {
        if (!koto::services::available(ctx, api, 74)) return false;
        std::string caps_raw = koto::services::capabilities(ctx, api);
        auto caps = json::parse(caps_raw, nullptr, false);
        if (caps.is_object() && caps.contains("read") && caps["read"].is_array()) {
            for (const auto& item : caps["read"]) {
                if (item.is_string() && item.get<std::string>() == "telegram.messages.search.v1") {
                    return true;
                }
            }
        }
        return false;
    }
    return true;
}

static std::string fetch_history_page_json(koto_ctx* ctx, const koto_api* api,
                                           long long target_cid, bool is_current_chat,
                                           int offset_id, int limit, bool& used_service) {
    used_service = false;
    // Для текущего чата telegram.history.v1 с include_text=false гораздо компактнее и быстрее
    if (is_current_chat && koto::services::available(ctx, api, 74)) {
        json req = {
            {"peer", {{"type", target_cid <= -1000000000000LL ? "channel" : "chat"},
                      {"id", bare_chat_id(target_cid)}}},
            {"limit", limit},
            {"offset_id", offset_id},
            {"include_text", false}
        };
        std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
        auto parsed = json::parse(raw, nullptr, false);
        if (parsed.is_object() && parsed.value("ok", false) && parsed.contains("messages") && parsed["messages"].is_array()) {
            used_service = true;
            return parsed["messages"].dump();
        }
    }

    if (!api || !api->get_history_json) return "[]";
    std::vector<char> buf(262144, 0);
    int len = api->get_history_json(ctx, target_cid, offset_id, limit, 0,
                                    buf.data(), static_cast<int>(buf.size()) - 1);
    if (len >= static_cast<int>(buf.size()) - 1 && len <= 2 * 1024 * 1024) {
        buf.resize(static_cast<size_t>(len) + 64, 0);
        len = api->get_history_json(ctx, target_cid, offset_id, limit, 0,
                                    buf.data(), static_cast<int>(buf.size()) - 1);
    }
    if (len <= 0) return "[]";
    return std::string(buf.data(), static_cast<size_t>(len));
}

// ── Построение финального текста отчёта (1:1 с lastmsg.py) ──────────────────

static std::string build_report_text(const std::string& chat_title,
                                     const std::vector<ActivityResult>& results,
                                     bool en,
                                     bool stopped_early,
                                     bool from_history_fallback) {
    std::ostringstream ss;
    if (en) {
        ss << "📊 Activity report for chat: " << chat_title << "\n";
    } else {
        ss << "📊 Отчет активности для чата: " << chat_title << "\n";
    }
    if (stopped_early) {
        ss << (en ? "⚠️ Scan stopped early (.stoplastmsg) — partial results.\n"
                  : "⚠️ Сканирование остановлено (.stoplastmsg) — неполные данные.\n");
    }
    if (from_history_fallback) {
        ss << (en ? "⚠️ Member list is hidden — showing authors found in message history.\n"
                  : "⚠️ Список участников скрыт — показаны авторы из истории сообщений.\n");
    }
    ss << "========================================\n";

    for (size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        std::string uname = r.username.empty() ? (en ? "No Username" : "Без юзернейма") : ("@" + r.username);
        ss << "👤 " << r.name << " (" << uname << ") [ID: " << r.id << "]\n";
        if (en) {
            ss << "   ⏳ Inactive for: " << r.duration_str << "\n";
        } else {
            ss << "   ⏳ Отсутствовал: " << r.duration_str << "\n";
        }
        ss << "--------------------";
        if (i + 1 < results.size()) ss << "\n";
    }

    return ss.str();
}

// ── Команда .stoplastmsg ────────────────────────────────────────────────────

static void cmd_stoplastmsg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_utils::is_en(ctx, api);
    bool is_mine = is_own_command(ctx, api);

    api->c_reset(ctx);
    if (g_scan_running.load()) {
        g_stop_scan.store(true);
        api->c_text(ctx, "🛑 ");
        api->c_fmt(ctx, en ? "Stopping .lastmsg scan..." : "Останавливаю сканирование .lastmsg...", KOTO_ENT_BOLD);
    } else {
        api->c_text(ctx, en ? "ℹ️ No active .lastmsg scan is running." : "ℹ️ Активное сканирование .lastmsg не запущено.");
    }
    send_status(ctx, api, is_mine);
}

// ── Команда .lastmsg [ссылка/@username/chat_id] [лимит] ─────────────────────

static void cmd_lastmsg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;

    const bool en = koto_utils::is_en(ctx, api);
    const bool is_mine = is_own_command(ctx, api);
    const long long origin_cid = api->chat_id ? api->chat_id(ctx) : 0;
    const int origin_type = api->chat_type ? api->chat_type(ctx) : KOTO_CHAT_UNKNOWN;

    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    ParsedArgs pa = parse_lastmsg_args(raw_args ? raw_args : "");

    if (pa.kind == TargetKind::InviteLink) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ Private invite links (t.me/+...) cannot be scanned directly.\n💡 Pass chat ID (-100...), message link (t.me/c/...) or @username."
            : "❌ Приватные пригласительные ссылки (t.me/+...) нельзя просканировать напрямую.\n💡 Укажите ID чата (-100...), ссылку на сообщение (t.me/c/...) или @username.");
        send_status(ctx, api, is_mine);
        return;
    }

    long long target_cid = origin_cid;
    bool resolved_from_username = false;

    if (!pa.has_explicit_target) {
        // Без аргумента работает только в группах (как в lastmsg.py)
        bool is_private = (origin_type == KOTO_CHAT_PRIVATE) ||
                          (origin_type == KOTO_CHAT_UNKNOWN && origin_cid > 0);
        if (is_private || origin_cid == 0) {
            api->c_reset(ctx);
            api->c_text(ctx, en
                ? "❌ Works only in groups.\n💡 From PM, specify a chat link or ID: .lastmsg @chat or .lastmsg -100..."
                : "❌ Работает только в группах.\n💡 Из ЛС можно указать ссылку или ID чата: .lastmsg @chat или .lastmsg -100...");
            send_status(ctx, api, is_mine);
            return;
        }
    } else if (pa.kind == TargetKind::PrivateChannelLink || pa.kind == TargetKind::NumericId) {
        target_cid = pa.numeric_id;
    } else if (pa.kind == TargetKind::Username) {
        if (pa.username.empty() || !api->resolve) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "❌ Failed to parse chat link or username." : "❌ Не удалось распознать ссылку или юзернейм чата.");
            send_status(ctx, api, is_mine);
            return;
        }
        long long rid = api->resolve(ctx, pa.username.c_str());
        if (rid == 0) {
            api->c_reset(ctx);
            api->c_text(ctx, en
                ? ("❌ Chat @" + pa.username + " not found.").c_str()
                : ("❌ Чат @" + pa.username + " не найден.").c_str());
            send_status(ctx, api, is_mine);
            return;
        }
        target_cid = rid;
        resolved_from_username = true;
    }

    // Пытаемся получить информацию о целевом чате; для голых положительных ID пробуем -100... и -id
    auto resolve_chat_info = [&](long long& cid) -> json {
        auto is_valid_chat = [](const json& j) {
            return !j.empty() && (!j.value("title", "").empty() || j.value("is_group", false) || j.value("is_channel", false));
        };
        json j = fetch_chat_full(ctx, api, cid);
        if (is_valid_chat(j)) return j;
        if (pa.has_explicit_target && cid > 0 && !resolved_from_username) {
            long long as_chan = -1000000000000LL - cid;
            json j2 = fetch_chat_full(ctx, api, as_chan);
            if (is_valid_chat(j2)) {
                cid = as_chan;
                return j2;
            }
            long long as_grp = -cid;
            json j3 = fetch_chat_full(ctx, api, as_grp);
            if (is_valid_chat(j3)) {
                cid = as_grp;
                return j3;
            }
        }
        return j;
    };

    json chat_j = resolve_chat_info(target_cid);

    // Если чат в архиве — прогреем папку архива и перепроверим chat_full_json
    if (pa.has_explicit_target && (chat_j.empty() || chat_j.value("title", "").empty())) {
        warm_archive_dialogs(ctx, api);
        json j_arch = resolve_chat_info(target_cid);
        if (!j_arch.empty() && !j_arch.value("title", "").empty()) {
            chat_j = std::move(j_arch);
        }
    }

    const bool is_channel_broadcast = chat_j.value("is_channel", false) && !chat_j.value("is_group", false);
    const bool is_group_chat = chat_j.value("is_group", false);
    std::string chat_title = chat_j.value("title", "");

    // Проверка, что цель — реально группа/супергруппа (а не пользователь или ненайденный чат)
    if (chat_title.empty() && !is_group_chat && !is_channel_broadcast) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ Target chat not found or is not a group. Make sure your account has access to it."
            : "❌ Указанный чат не найден или не является группой. Убедитесь, что у аккаунта есть доступ к этому чату.");
        send_status(ctx, api, is_mine);
        return;
    }

    if (is_channel_broadcast && !is_group_chat) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Works only in groups (broadcast channels are not supported)."
                            : "❌ Работает только в группах (обычные каналы не поддерживаются).");
        send_status(ctx, api, is_mine);
        return;
    }

    // Нормализуем ID супергруппы/группы к Bot API формату (-100... / -...)
    long long json_cid = chat_j.value("id", 0LL);
    if (target_cid > 0) {
        if (json_cid < 0) {
            target_cid = json_cid;
        } else if (resolved_from_username || target_cid >= 1000000000LL) {
            target_cid = -1000000000000LL - target_cid;
        }
    }
    long long report_chat_id = target_cid;

    if (chat_title.empty()) {
        chat_title = (en ? "Chat " : "Чат ") + std::to_string(report_chat_id);
    }

    const bool is_current_chat = same_chat_id(target_cid, origin_cid);

    // 1. Первичный статус (в origin_cid — чат, где запущена команда!)
    g_stop_scan.store(false);
    g_scan_running.store(true);
    struct RunningGuard {
        ~RunningGuard() { g_scan_running.store(false); }
    } run_guard;

    if (is_mine) {
        api->c_reset(ctx);
        api->c_text(ctx, "⏳ ");
        api->c_fmt(ctx, en ? "Scanning message history..." : "Сканирую историю сообщений...", KOTO_ENT_BOLD);
        if (!is_current_chat) {
            api->c_text(ctx, en ? ("\nChat: " + chat_title).c_str() : ("\nЧат: " + chat_title).c_str());
        }
        api->c_text(ctx, en
            ? "\nThis may take some time as each member is checked."
            : "\nЭто может занять время, так как проверяется каждый участник.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    }

    // 2. Сбор всех участников целевого чата
    std::unordered_map<long long, ParticipantInfo> participants_map;
    std::unordered_set<long long> bot_ids;
    std::unordered_set<long long> full_json_ids;

    if (chat_j.contains("bot_ids") && chat_j["bot_ids"].is_array()) {
        for (const auto& v : chat_j["bot_ids"]) {
            if (v.is_number_integer()) bot_ids.insert(v.get<long long>());
        }
    }
    if (chat_j.contains("participant_ids") && chat_j["participant_ids"].is_array()) {
        for (const auto& v : chat_j["participant_ids"]) {
            if (v.is_number_integer()) {
                long long uid = v.get<long long>();
                if (uid > 0) full_json_ids.insert(uid);
            }
        }
    }

    const int expected_count = chat_j.value("participants_count", 0);

    // 2a. Для супергрупп на host >= 112 забираем участников постранично через telegram.chat.participants.v1
    // (даёт сразу name, username, is_bot, deleted без лишних RPC!)
    bool got_via_service = false;
    if (koto::services::available(ctx, api, 112)) {
        const int max_part_pages = 30; // до 6000 участников
        for (int page = 0; page < max_part_pages; ++page) {
            if (g_stop_scan.load()) break;
            std::string resp = koto::services::chat_participants(ctx, api, target_cid, page * 200, 200);
            auto pj = json::parse(resp, nullptr, false);
            if (!pj.is_object() || !pj.value("ok", false) ||
                !pj.contains("participants") || !pj["participants"].is_array()) {
                break;
            }
            const auto& arr = pj["participants"];
            if (arr.empty()) break;

            // Защита от скрытого фоллбэка на current chat, если target_cid != origin_cid
            if (page == 0 && !is_current_chat) {
                int svc_count = pj.value("count", 0);
                if (svc_count > 0 && expected_count > 0 &&
                    std::abs(svc_count - expected_count) > std::max(10, expected_count / 5)) {
                    break;
                }
                if (!full_json_ids.empty()) {
                    size_t checked = 0;
                    size_t matched = 0;
                    for (const auto& item : arr) {
                        long long uid = item.value("user_id", 0LL);
                        if (uid <= 0) continue;
                        checked++;
                        if (full_json_ids.count(uid)) matched++;
                    }
                    // Требуем минимум 50% совпадения с chat_full_json, чтобы один общий юзер (напр. me)
                    // не позволил подмешать участников origin-чата в отчёт по целевому чату.
                    if (checked > 0 && matched * 2 < checked) {
                        break;
                    }
                }
            }

            size_t before = participants_map.size();
            for (const auto& item : arr) {
                long long uid = item.value("user_id", 0LL);
                if (uid <= 0) continue;
                ParticipantInfo pi;
                pi.id = uid;
                pi.name = koto_utils::trim(item.value("name", ""));
                pi.username = item.value("username", "");
                pi.is_bot = item.value("is_bot", false) || (bot_ids.count(uid) > 0);
                pi.deleted = item.value("deleted", false);
                if (pi.name.empty()) pi.name = en ? "Unknown" : "Неизвестный";
                participants_map[uid] = std::move(pi);
            }
            got_via_service = true;

            if (arr.size() < 200) break;
            if (participants_map.size() == before) break;
            if (expected_count > 0 && static_cast<int>(participants_map.size()) >= expected_count) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
    }

    // 2b. Дополняем участниками из chat_full_json (для базовых групп или если сервис недоступен)
    for (long long uid : full_json_ids) {
        if (participants_map.count(uid)) continue;
        if (bot_ids.count(uid)) continue;

        ParticipantInfo pi;
        pi.id = uid;
        json uj = fetch_user_full(ctx, api, uid);
        if (!uj.empty()) {
            std::string fn = uj.value("first_name", "");
            std::string ln = uj.value("last_name", "");
            std::string un = uj.value("username", "");
            std::string dn = uj.value("display_name", "");
            if (uj.contains("is_bot") && uj["is_bot"].is_boolean()) {
                pi.is_bot = uj["is_bot"].get<bool>();
            }
            if (!fn.empty()) {
                pi.name = fn;
                if (!ln.empty()) pi.name += " " + ln;
            } else if (!dn.empty()) {
                pi.name = dn;
            } else if (!un.empty()) {
                pi.name = un;
            } else {
                // У удалённых аккаунтов в кэше Telegram пустые имя, фамилия и username
                pi.deleted = true;
            }
            pi.username = un;
        } else {
            pi.name = koto_utils::get_user_name(api, ctx, uid);
            pi.username = koto_utils::get_user_username(api, ctx, uid);
            if (pi.name.empty() && pi.username.empty()) pi.deleted = true;
        }
        if (pi.name.empty()) pi.name = en ? "Unknown" : "Неизвестный";
        participants_map[uid] = std::move(pi);
    }

    // Фильтруем ботов и удалённых (как в lastmsg.py: if user.bot or user.deleted: continue)
    std::vector<ParticipantInfo> members;
    std::unordered_set<long long> unseen_members;
    std::unordered_set<long long> known_member_ids;
    members.reserve(participants_map.size());
    for (const auto& [uid, pi] : participants_map) {
        known_member_ids.insert(uid);
        if (pi.is_bot || pi.deleted) continue;
        members.push_back(pi);
        unseen_members.insert(uid);
    }

    const bool participants_hidden = chat_j.value("participants_hidden", false) ||
                                     !chat_j.value("can_view_participants", true);
    const bool participants_hidden_fallback = members.empty() || (participants_hidden && !got_via_service);
    const int total_users = static_cast<int>(members.size());

    // 3. Поиск последнего сообщения каждого участника:
    //    На host 121+ (v0.4.24+) используем точный RPC telegram.messages.search.v1 (messages.search с from_id, limit=2),
    //    как в lastmsg.py — без лимита по количеству сообщений в истории!
    //    На старых хостах (<= 120) или при скрытом списке участников — авто-фоллбэк на скан истории.
    std::unordered_map<long long, long long> last_msg_ts; // user_id -> unix timestamp
    int scanned_messages = 0;
    bool reached_history_end = false;
    bool stopped_early = false;
    bool used_direct_search = false;

    auto last_ui_update = std::chrono::steady_clock::now();

    if (!participants_hidden_fallback && !members.empty() && host_supports_messages_search(ctx, api)) {
        bool service_broken = false;
        int processed_search = 0;

        for (size_t idx = 0; idx < members.size(); ++idx) {
            if (g_stop_scan.load()) {
                stopped_early = true;
                break;
            }
            const auto& m = members[idx];
            processed_search++;

            if (is_mine) {
                auto now_tp = std::chrono::steady_clock::now();
                auto elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(now_tp - last_ui_update).count();
                if (elapsed_s >= 8) {
                    api->c_reset(ctx);
                    api->c_text(ctx, "⏳ ");
                    std::string prog = en
                        ? ("Progress: " + std::to_string(processed_search) + "/" + std::to_string(total_users))
                        : ("Прогресс: " + std::to_string(processed_search) + "/" + std::to_string(total_users));
                    api->c_fmt(ctx, prog.c_str(), KOTO_ENT_CODE);
                    api->c_text(ctx, en ? "\nSearching last messages..." : "\nИщем последние сообщения...");
                    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
                    last_ui_update = now_tp;
                }
            }

            std::string sraw = koto::services::messages_search(ctx, api, target_cid, m.id, "", 2, 0, false);
            auto sj = json::parse(sraw, nullptr, false);
            if (!sj.is_object() || !sj.value("ok", false)) {
                std::string err = sj.is_object() ? sj.value("error", "") : "";
                if (idx == 0 && (err == "peer_not_resolved" || err == "unsupported" ||
                                 err == "unknown_method" || err == "host_too_old")) {
                    // Хост не поддержал метод или чат не разрешился через сервис — откатываемся на скан истории
                    service_broken = true;
                    break;
                }
                // Ошибка по конкретному пользователю (напр. USER_ID_INVALID) — пропускаем, как в lastmsg.py
            } else if (sj.contains("messages") && sj["messages"].is_array()) {
                long long best_date = 0;
                for (const auto& item : sj["messages"]) {
                    if (!item.is_object()) continue;
                    bool is_svc = item.value("is_service", false);
                    long long mdate = item.value("date", 0LL);
                    if (!is_svc && mdate > best_date) {
                        best_date = mdate;
                    }
                }
                if (best_date > 0) {
                    last_msg_ts[m.id] = best_date;
                }
            }

            // Анти-флуд пауза 100мс (как в lastmsg.py: await asyncio.sleep(0.1))
            if (idx + 1 < members.size()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }

        if (!service_broken) {
            used_direct_search = true;
            reached_history_end = true; // прямой поиск по всей истории чата Telegram
        } else {
            last_msg_ts.clear();
            stopped_early = false;
        }
    }

    if (!used_direct_search) {
        int offset_id = 0;
        while (scanned_messages < pa.scan_limit) {
            if (g_stop_scan.load()) {
                stopped_early = true;
                break;
            }
            if (!participants_hidden_fallback && unseen_members.empty()) {
                // Нашли последние сообщения ВСЕХ участников — выходим досрочно!
                break;
            }

            int remaining = pa.scan_limit - scanned_messages;
            int batch_lim = std::min(100, remaining);
            bool used_service = false;
            std::string hraw = fetch_history_page_json(ctx, api, target_cid, is_current_chat,
                                                       offset_id, batch_lim, used_service);
            auto arr = json::parse(hraw, nullptr, false);
            if (!arr.is_array() || arr.empty()) {
                reached_history_end = true;
                break;
            }

            int in_chunk = 0;
            int min_id = 0;
            for (const auto& item : arr) {
                if (!item.is_object()) continue;
                int mid = item.value("id", 0);
                long long sid = item.value("sender_id", 0LL);
                long long mdate = item.value("date", 0LL);
                bool is_svc = item.value("is_service", false);

                if (mid > 0) {
                    if (min_id == 0 || mid < min_id) min_id = mid;
                    in_chunk++;
                    scanned_messages++;
                }

                if (sid > 0 && mdate > 0 && !is_svc) {
                    auto it = last_msg_ts.find(sid);
                    if (it == last_msg_ts.end() || mdate > it->second) {
                        last_msg_ts[sid] = mdate;
                    }
                    if (!participants_hidden_fallback) {
                        unseen_members.erase(sid);
                    }
                }
            }

            if (in_chunk == 0 || min_id == 0 || min_id == offset_id) {
                reached_history_end = true;
                break;
            }
            if (in_chunk < batch_lim) {
                reached_history_end = true;
                break;
            }
            offset_id = min_id;

            // Обновляем статус в сообщении каждые ~8 секунд (только в origin_cid)
            if (is_mine) {
                auto now_tp = std::chrono::steady_clock::now();
                auto elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(now_tp - last_ui_update).count();
                if (elapsed_s >= 8) {
                    api->c_reset(ctx);
                    api->c_text(ctx, "⏳ ");
                    std::string prog;
                    if (!participants_hidden_fallback) {
                        int found = total_users - static_cast<int>(unseen_members.size());
                        prog = en
                            ? ("Progress: " + std::to_string(found) + "/" + std::to_string(total_users) +
                               " | msgs: " + std::to_string(scanned_messages))
                            : ("Прогресс: " + std::to_string(found) + "/" + std::to_string(total_users) +
                               " | сообщ.: " + std::to_string(scanned_messages));
                    } else {
                        prog = en
                            ? ("Scanned: " + std::to_string(scanned_messages) + " msgs | users: " +
                               std::to_string(last_msg_ts.size()))
                            : ("Просканировано: " + std::to_string(scanned_messages) + " сообщ. | авторов: " +
                               std::to_string(last_msg_ts.size()));
                    }
                    api->c_fmt(ctx, prog.c_str(), KOTO_ENT_CODE);
                    api->c_text(ctx, en ? "\nSearching last messages..." : "\nИщем последние сообщения...");
                    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
                    last_ui_update = now_tp;
                }
            }

            // Анти-флуд пауза между страницами
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
    }

    // Если список участников был скрыт — добавляем всех остальных авторов, найденных в истории
    if (participants_hidden_fallback) {
        for (const auto& [uid, ts] : last_msg_ts) {
            if (bot_ids.count(uid) || known_member_ids.count(uid)) continue;
            known_member_ids.insert(uid);
            ParticipantInfo pi;
            pi.id = uid;
            json uj = fetch_user_full(ctx, api, uid);
            if (!uj.empty()) {
                if (uj.contains("is_bot") && uj["is_bot"].is_boolean() && uj["is_bot"].get<bool>()) {
                    continue;
                }
                std::string fn = uj.value("first_name", "");
                std::string ln = uj.value("last_name", "");
                std::string dn = uj.value("display_name", "");
                pi.username = uj.value("username", "");
                if (!fn.empty()) {
                    pi.name = fn;
                    if (!ln.empty()) pi.name += " " + ln;
                } else if (!dn.empty()) {
                    pi.name = dn;
                } else if (!pi.username.empty()) {
                    pi.name = pi.username;
                }
            }
            if (pi.name.empty()) {
                pi.name = koto_utils::get_user_name(api, ctx, uid);
            }
            if (pi.name.empty()) pi.name = en ? "Unknown" : "Неизвестный";
            members.push_back(std::move(pi));
        }
    }

    if (members.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ No users found to analyze in this chat."
            : "❌ Не удалось найти участников для проверки в этом чате.");
        send_status(ctx, api, is_mine);
        return;
    }

    // 4. Формирование результатов и сортировка (от активных к неактивным)
    const long long now_utc = static_cast<long long>(std::time(nullptr));
    std::vector<ActivityResult> results;
    results.reserve(members.size());

    for (const auto& m : members) {
        ActivityResult r;
        r.id = m.id;
        r.name = m.name.empty() ? (en ? "Unknown" : "Неизвестный") : m.name;
        r.username = m.username;

        auto it = last_msg_ts.find(m.id);
        if (it != last_msg_ts.end() && it->second > 0) {
            long long diff = now_utc - it->second;
            if (diff < 0) diff = 0;
            r.has_msg = true;
            r.sort_key = diff;
            r.duration_str = format_duration_lastmsg(diff, true, en, reached_history_end, scanned_messages);
        } else {
            r.has_msg = false;
            r.sort_key = LLONG_MAX;
            r.duration_str = format_duration_lastmsg(0, false, en, reached_history_end, scanned_messages);
        }
        results.push_back(std::move(r));
    }

    std::sort(results.begin(), results.end(), [](const ActivityResult& a, const ActivityResult& b) {
        if (a.sort_key != b.sort_key) return a.sort_key < b.sort_key;
        return a.id < b.id;
    });

    std::string final_text = build_report_text(chat_title, results, en, stopped_early, participants_hidden_fallback);
    const int processed = static_cast<int>(results.size());

    // 5. Отправка результата строго в origin_cid (где запустили команду!)
    if (utf16_length(final_text) < INLINE_UTF16_LIMIT) {
        api->c_reset(ctx);
        api->c_fmt(ctx, final_text.c_str(), KOTO_ENT_CODE);
        send_status(ctx, api, is_mine);
    } else if (api->c_send_bytes) {
        std::string filename = "activity_report_" + std::to_string(report_chat_id) + ".txt";
        int host_ver = api->host_version ? api->host_version(ctx) : 0;
        int send_flags = KOTO_SEND_AS_FILE;
        if (is_mine && host_ver >= 118) {
            send_flags |= KOTO_NO_REPLY;
        }

        api->c_reset(ctx);
        api->c_text(ctx, "✅ ");
        api->c_fmt(ctx, en ? "Check completed!" : "Проверка завершена!", KOTO_ENT_BOLD);
        if (!is_current_chat) {
            api->c_text(ctx, en ? ("\nChat: " + chat_title).c_str() : ("\nЧат: " + chat_title).c_str());
        }
        std::string cap_tail;
        if (used_direct_search) {
            cap_tail = en
                ? ("\nProcessed users: " + std::to_string(processed) + "\nReport file is attached.")
                : ("\nОбработано пользователей: " + std::to_string(processed) + "\nФайл со списком прикреплен.");
        } else {
            cap_tail = en
                ? ("\nProcessed users: " + std::to_string(processed) +
                   "\nScanned messages: " + std::to_string(scanned_messages) +
                   "\nReport file is attached.")
                : ("\nОбработано пользователей: " + std::to_string(processed) +
                   "\nПросканировано сообщений: " + std::to_string(scanned_messages) +
                   "\nФайл со списком прикреплен.");
        }
        api->c_text(ctx, cap_tail.c_str());

        api->c_send_bytes(ctx, origin_cid, filename.c_str(),
                          reinterpret_cast<const unsigned char*>(final_text.data()),
                          static_cast<int>(final_text.size()), send_flags);
        if (is_mine && api->delete_msg) {
            api->delete_msg(ctx);
        }
    } else {
        // Фоллбэк для очень старых хостов без c_send_bytes
        std::string trimmed = final_text.substr(0, std::min<size_t>(final_text.size(), 3800));
        api->c_reset(ctx);
        api->c_fmt(ctx, trimmed.c_str(), KOTO_ENT_CODE);
        send_status(ctx, api, is_mine);
    }
}

// ── Регистрация модуля ──────────────────────────────────────────────────────

static const koto_command LASTMSG_COMMANDS[] = {
    {
        "lastmsg",
        cmd_lastmsg,
        KOTO_LEVEL_TRUSTED,
        "[ru] Проверить давность последнего сообщения участников чата [en] Check how long ago chat members sent their last message",
        "[link/@username/chat_id] [limit]"
    },
    {
        "stoplastmsg",
        cmd_stoplastmsg,
        KOTO_LEVEL_TRUSTED,
        "[ru] Остановить текущее сканирование .lastmsg [en] Stop the current .lastmsg scan",
        nullptr
    }
};

static const koto_module LASTMSG_MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Проверка давности последнего сообщения пользователей в группе (в т.ч. по ссылке или ID чата). [en] Check when group members last sent a message (including by chat link or ID).",
    MODULE_VERSION,
    60, // min_host_version: chat_type, chat_full_json, get_history_json, c_send_bytes
    0,  // flags
    LASTMSG_COMMANDS,
    static_cast<int>(sizeof(LASTMSG_COMMANDS) / sizeof(LASTMSG_COMMANDS[0])),
    nullptr, // on_watch
    0,       // watch_flags
    nullptr, // on_callback
    nullptr, // settings
    0,       // settings_count
    "https://t.me/KoteModulesMint"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &LASTMSG_MODULE;
}
