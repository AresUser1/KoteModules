// twinonline.cpp — TwinOnline v1.0.0: «Всегда онлайн» для твинков (и основы) + перевод в «был(а) недавно» при выключении!
// Использует прямые MTProto-методы через telegram.tl.invoke.v1 (полностью асинхронно на таймере хоста):
// • При включении (.tonline on):
//     1) account.setPrivacy(inputPrivacyKeyStatusTimestamp -> inputPrivacyValueAllowAll) — открывает статус «в сети»
//     2) account.updateStatus(offline=false) каждые 4 минуты — держит аккаунты 24/7 «в сети»
// • При выключении (.tonline off / .stoptonline):
//     1) account.setPrivacy(inputPrivacyKeyStatusTimestamp -> inputPrivacyValueDisallowAll) — скрывает время («был(а) недавно»)
//     2) account.updateStatus(offline=true) — мгновенно снимает «в сети» и переводит в «был(а) недавно»!
//
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122).
// Команды:
// • .tonline [stat] — статус, список аккаунтов и счётчик пингов
// • .tonline on [twins | all | <номер/uid>] — включить вечный онлайн (по умолч. twins)
// • .tonline off [twins | all | <номер/uid>] (алиас .stoptonline) — выключить и перевести в «был(а) недавно»
// • .tonline recent [twins | all | <номер/uid>] — разово перевести в «был(а) недавно»
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "twinonline";
constexpr const char* MODULE_VERSION = "1.0.1";
constexpr const char* TIMER_ID       = "tonline_ping";

constexpr const char* DB_KEY_ENABLED = "enabled";
constexpr const char* DB_KEY_SCOPE   = "scope"; // "twins", "all", или CSV uid

struct AccInfo {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
};

struct State {
    bool loaded = false;
    bool enabled = false;
    bool timer_armed = false;
    std::string scope = "twins";
    long long main_uid = 0;
    long long last_ping_ts = 0;
    int ping_count = 0;
    int last_ok_cnt = 0;
    int last_total_cnt = 0;
    std::string last_err;
};

static std::mutex g_mtx;
static State g_st;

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

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else out += c;
    }
    return out;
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

static void save_state_locked(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_set) return;
    api->db_set(ctx, DB_KEY_ENABLED, g_st.enabled ? "1" : "0");
    api->db_set(ctx, DB_KEY_SCOPE, g_st.scope.c_str());
}

static void ensure_loaded_locked(koto_ctx* ctx, const koto_api* api) {
    if (g_st.loaded) return;
    g_st.loaded = true;
    if (!api || !api->db_get) return;
    char buf[256] = {0};
    int n = api->db_get(ctx, DB_KEY_ENABLED, buf, sizeof(buf) - 1);
    if (n > 0) { buf[n] = '\0'; g_st.enabled = (buf[0] == '1'); }
    std::memset(buf, 0, sizeof(buf));
    n = api->db_get(ctx, DB_KEY_SCOPE, buf, sizeof(buf) - 1);
    if (n > 0) { buf[n] = '\0'; std::string sc = trim_str(buf); if (!sc.empty()) g_st.scope = sc; }
}

static void schedule_ping(koto_ctx* ctx, const koto_api* api) {
    int sec = get_cfg_int(ctx, api, "interval_sec", 240, 60, 290);
    json req = {{"id", TIMER_ID}, {"interval_ms", sec * 1000}, {"repeat", false}};
    koto::services::call(ctx, api, "koto.timer.set.v1", req.dump());
    std::lock_guard<std::mutex> lk(g_mtx);
    g_st.timer_armed = true;
}

static void cancel_ping(koto_ctx* ctx, const koto_api* api) {
    koto::services::timer_cancel(ctx, api, TIMER_ID);
    std::lock_guard<std::mutex> lk(g_mtx);
    g_st.timer_armed = false;
}

// ── Получение аккаунтов и MTProto-вызовы ─────────────────────────────────────

static std::vector<AccInfo> get_all_online_accounts(koto_ctx* ctx, const koto_api* api) {
    std::vector<AccInfo> out;
    if (!api || !api->get_twins_json) return out;
    std::vector<char> buf(32768, 0);
    int n = api->get_twins_json(ctx, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return out;
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(n)), nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& it : j) {
        if (!it.is_object()) continue;
        AccInfo a;
        a.uid = it.value("uid", 0LL);
        a.name = it.value("name", std::string{});
        a.is_main = it.value("is_main", false);
        a.online = it.value("online", false);
        if (a.uid <= 0 || !a.online) continue;
        if (a.name.empty()) a.name = "UID:" + std::to_string(a.uid);
        out.push_back(std::move(a));
    }
    return out;
}

static std::vector<AccInfo> filter_accounts(const std::vector<AccInfo>& all, const std::string& scope) {
    std::vector<AccInfo> res;
    if (scope == "all") {
        return all;
    }
    if (scope == "twins") {
        for (const auto& a : all) if (!a.is_main) res.push_back(a);
        return res;
    }
    // Конкретные uid (через запятую или один uid)
    std::unordered_set<long long> want;
    std::stringstream ss(scope);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        long long u = std::atoll(trim_str(tok).c_str());
        if (u > 0) want.insert(u);
    }
    for (const auto& a : all) {
        if (want.count(a.uid)) res.push_back(a);
    }
    return res;
}

static json tl_invoke_for(koto_ctx* ctx, const koto_api* api, const AccInfo& acc,
                          const std::string& method, const json& params) {
    json req = {{"method", method}, {"params", params}};
    if (!acc.is_main && acc.uid > 0) {
        req["account_id"] = acc.uid;
    }
    std::string raw = koto::services::call(ctx, api, "telegram.tl.invoke.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    return j.is_object() ? j : json::object();
}

// Особый MTProto-метод: account.setPrivacy(inputPrivacyKeyStatusTimestamp)
// allow_all = true  -> «Все» (все видят зелёный «в сети»)
// allow_all = false -> «Никто» (Telegram показывает всем «был(а) недавно»!)
static bool set_last_seen_privacy(koto_ctx* ctx, const koto_api* api, const AccInfo& acc,
                                  bool allow_all, std::string* out_err = nullptr) {
    json params = {
        {"key", {{"_", "inputPrivacyKeyStatusTimestamp"}}},
        {"rules", json::array({
            {{"_", allow_all ? "inputPrivacyValueAllowAll" : "inputPrivacyValueDisallowAll"}}
        })}
    };
    auto res = tl_invoke_for(ctx, api, acc, "account.setPrivacy", params);
    if (res.value("ok", false)) return true;
    if (out_err) *out_err = res.value("error", std::string("privacy_err"));
    return false;
}

// MTProto-метод: account.updateStatus(offline=false/true)
static bool set_online_status(koto_ctx* ctx, const koto_api* api, const AccInfo& acc,
                              bool online, std::string* out_err = nullptr) {
    auto res = tl_invoke_for(ctx, api, acc, "account.updateStatus", {{"offline", !online}});
    if (res.value("ok", false)) return true;
    if (out_err) *out_err = res.value("error", std::string("status_err"));
    return false;
}

struct ApplyResult {
    int total = 0;
    int status_ok = 0;
    int privacy_ok = 0;
    std::string last_err;
};

static ApplyResult apply_mode_to_targets(koto_ctx* ctx, const koto_api* api,
                                         const std::vector<AccInfo>& targets,
                                         bool make_online, bool touch_privacy) {
    ApplyResult r;
    r.total = static_cast<int>(targets.size());
    for (const auto& a : targets) {
        std::string err;
        if (touch_privacy) {
            if (set_last_seen_privacy(ctx, api, a, make_online, &err)) r.privacy_ok++;
            else if (!err.empty()) r.last_err = a.name + ": " + err;
        }
        err.clear();
        if (set_online_status(ctx, api, a, make_online, &err)) r.status_ok++;
        else if (!err.empty()) r.last_err = a.name + ": " + err;
    }
    return r;
}

static void on_timer_ping(koto_ctx* ctx, const koto_api* api) {
    std::string scope;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);
        if (!g_st.enabled) {
            g_st.timer_armed = false;
            return;
        }
        scope = g_st.scope;
    }
    auto all = get_all_online_accounts(ctx, api);
    auto targets = filter_accounts(all, scope);
    auto res = apply_mode_to_targets(ctx, api, targets, /*make_online=*/true, /*touch_privacy=*/false);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_st.last_ping_ts = now_sec();
        g_st.ping_count++;
        g_st.last_ok_cnt = res.status_ok;
        g_st.last_total_cnt = res.total;
        g_st.last_err = res.last_err;
    }
    schedule_ping(ctx, api);
}

// ── UI и команды ─────────────────────────────────────────────────────────────

static void send_html(koto_ctx* ctx, const koto_api* api, const std::string& html) {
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

static std::string parse_scope_arg(const std::string& arg, const std::vector<AccInfo>& all, bool def_include_main) {
    std::string low = to_lower_ascii(trim_str(arg));
    if (low.empty()) return def_include_main ? "all" : "twins";
    if (low == "all" || low == "все") return "all";
    if (low == "twins" || low == "твинки") return "twins";

    // Поддержка номера из списка (1..N) или конкретного UID
    std::vector<std::string> uids;
    std::stringstream ss(low);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok = trim_str(tok);
        if (tok.empty()) continue;
        long long v = std::atoll(tok.c_str());
        if (v >= 1 && v <= static_cast<long long>(all.size())) {
            uids.push_back(std::to_string(all[static_cast<size_t>(v - 1)].uid));
        } else if (v > 10000) {
            uids.push_back(std::to_string(v));
        }
    }
    if (uids.empty()) return def_include_main ? "all" : "twins";
    std::string joined;
    for (size_t i = 0; i < uids.size(); ++i) {
        if (i) joined += ",";
        joined += uids[i];
    }
    return joined;
}

static std::string build_status_html(koto_ctx* ctx, const koto_api* api, const std::vector<AccInfo>& all) {
    const bool en = koto_is_lang_en(ctx, api) != 0;
    bool enabled = false;
    std::string scope;
    int pings = 0, ok_c = 0, tot_c = 0;
    long long last_ts = 0;
    std::string err;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        enabled = g_st.enabled;
        scope = g_st.scope;
        pings = g_st.ping_count;
        ok_c = g_st.last_ok_cnt;
        tot_c = g_st.last_total_cnt;
        last_ts = g_st.last_ping_ts;
        err = g_st.last_err;
    }

    int interval_s = get_cfg_int(ctx, api, "interval_sec", 240, 60, 290);
    auto active = filter_accounts(all, scope);
    std::unordered_set<long long> active_ids;
    for (const auto& a : active) active_ids.insert(a.uid);

    std::ostringstream oss;
    oss << "🟢 <b>TwinOnline v" << MODULE_VERSION << "</b>\n";
    if (en) {
        oss << "📌 Mode: " << (enabled ? "<b>🟢 Always online (24/7)</b>" : "<b>⚪ Off (\"last seen recently\")</b>") << "\n";
        oss << "🎯 Scope: <code>" << html_escape(scope) << "</code> | Interval: <b>" << interval_s << "s</b>\n";
        if (pings > 0 && last_ts > 0) {
            long long ago = std::max(0LL, now_sec() - last_ts);
            oss << "📡 Pings: <b>" << pings << "</b> (last: " << ok_c << "/" << tot_c << ", " << ago << "s ago)\n";
        }
        if (!err.empty()) {
            oss << "⚠️ Last error: <code>" << html_escape(err) << "</code>\n";
        }
        oss << "\n<b>Online accounts (" << all.size() << "):</b>\n";
        for (size_t i = 0; i < all.size(); ++i) {
            const auto& a = all[i];
            bool in_scope = active_ids.count(a.uid) > 0;
            oss << (i + 1) << ". " << (in_scope && enabled ? "🟢 " : "▫️ ")
                << html_escape(a.name) << (a.is_main ? " [main]" : "")
                << " (<code>" << a.uid << "</code>)\n";
        }
        oss << "\n⚙️ Commands:\n"
            << "• <code>.tonline on [twins|all|1,2]</code> — always online\n"
            << "• <code>.tonline off [twins|all|1,2]</code> — off → <b>\"last seen recently\"</b>\n"
            << "• <code>.tonline recent [twins|all]</code> — hide as \"last seen recently\" once";
    } else {
        oss << "📌 Режим: " << (enabled ? "<b>🟢 Всегда в сети (24/7)</b>" : "<b>⚪ Выключен («был(а) недавно»)</b>") << "\n";
        oss << "🎯 Охват: <code>" << html_escape(scope) << "</code> | Интервал: <b>" << interval_s << "с</b>\n";
        if (pings > 0 && last_ts > 0) {
            long long ago = std::max(0LL, now_sec() - last_ts);
            oss << "📡 Пингов: <b>" << pings << "</b> (последний: " << ok_c << "/" << tot_c << ", " << ago << "с назад)\n";
        }
        if (!err.empty()) {
            oss << "⚠️ Последняя ошибка: <code>" << html_escape(err) << "</code>\n";
        }
        oss << "\n<b>Аккаунты онлайн (" << all.size() << "):</b>\n";
        for (size_t i = 0; i < all.size(); ++i) {
            const auto& a = all[i];
            bool in_scope = active_ids.count(a.uid) > 0;
            oss << (i + 1) << ". " << (in_scope && enabled ? "🟢 " : "▫️ ")
                << html_escape(a.name) << (a.is_main ? " [основа]" : "")
                << " (<code>" << a.uid << "</code>)\n";
        }
        oss << "\n⚙️ Команды:\n"
            << "• <code>.tonline on [twins|all|1,2]</code> — вечный онлайн\n"
            << "• <code>.tonline off [twins|all|1,2]</code> — выкл → <b>«был(а) недавно»</b>\n"
            << "• <code>.tonline recent [twins|all]</code> — разово скрыть в «недавно»";
    }
    return oss.str();
}

static void cmd_tonline(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (!koto::services::available(ctx, api, 122)) {
        send_html(ctx, api, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        return;
    }

    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw ? trim_str(raw) : "";
    std::istringstream iss(args);
    std::string sub, rest;
    iss >> sub;
    std::getline(iss, rest);
    sub = to_lower_ascii(sub);
    rest = trim_str(rest);

    auto all = get_all_online_accounts(ctx, api);
    bool def_main = get_cfg_bool(ctx, api, "include_main", false);
    bool manage_priv = get_cfg_bool(ctx, api, "manage_privacy", true);

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);
    }

    if (sub.empty() || sub == "stat" || sub == "status" || sub == "list") {
        bool need_arm = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_st.enabled && !g_st.timer_armed) need_arm = true;
        }
        if (need_arm) schedule_ping(ctx, api);
        send_html(ctx, api, build_status_html(ctx, api, all));
        return;
    }

    if (sub == "on" || sub == "start") {
        std::string scope = parse_scope_arg(rest, all, def_main);
        auto targets = filter_accounts(all, scope);
        if (targets.empty()) {
            send_html(ctx, api, (en ? "❌ No matching online accounts for scope <code>"
                                    : "❌ Нет подходящих онлайн-аккаунтов для охвата <code>") + html_escape(scope) + "</code>.");
            return;
        }
        auto res = apply_mode_to_targets(ctx, api, targets, /*make_online=*/true, /*touch_privacy=*/manage_priv);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_st.enabled = true;
            g_st.scope = scope;
            g_st.last_ping_ts = now_sec();
            g_st.ping_count++;
            g_st.last_ok_cnt = res.status_ok;
            g_st.last_total_cnt = res.total;
            g_st.last_err = res.last_err;
            save_state_locked(ctx, api);
        }
        schedule_ping(ctx, api);

        std::ostringstream oss;
        if (en) {
            oss << "🟢 <b>Always-online ENABLED!</b>\n"
                << "🎯 Scope: <code>" << html_escape(scope) << "</code>\n"
                << "📡 Online status: <b>" << res.status_ok << "/" << res.total << "</b>";
            if (manage_priv) oss << " | Privacy (Everybody): <b>" << res.privacy_ok << "/" << res.total << "</b>";
            if (!res.last_err.empty()) oss << "\n⚠️ " << html_escape(res.last_err);
            oss << "\n\n⏹ Turn off (to \"last seen recently\"): <code>.tonline off</code>";
        } else {
            oss << "🟢 <b>Вечный онлайн ВКЛЮЧЁН!</b>\n"
                << "🎯 Охват: <code>" << html_escape(scope) << "</code>\n"
                << "📡 Статус «в сети»: <b>" << res.status_ok << "/" << res.total << "</b>";
            if (manage_priv) oss << " | Приватность (Все): <b>" << res.privacy_ok << "/" << res.total << "</b>";
            if (!res.last_err.empty()) oss << "\n⚠️ " << html_escape(res.last_err);
            oss << "\n\n⏹ Выключить (в «был(а) недавно»): <code>.tonline off</code>";
        }
        send_html(ctx, api, oss.str());
        return;
    }

    if (sub == "off" || sub == "stop" || sub == "recent" || sub == "hide") {
        bool is_off = (sub == "off" || sub == "stop");
        std::string scope;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            scope = rest.empty() ? g_st.scope : parse_scope_arg(rest, all, def_main);
        }
        if (is_off) cancel_ping(ctx, api);

        auto targets = filter_accounts(all, scope);
        // Сначала скрываем время захода (DisallowAll -> «был(а) недавно»), затем сбрасываем онлайн (offline=true)!
        auto res = apply_mode_to_targets(ctx, api, targets, /*make_online=*/false, /*touch_privacy=*/manage_priv);

        if (is_off) {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_st.enabled = false;
            g_st.last_err = res.last_err;
            save_state_locked(ctx, api);
        }

        std::ostringstream oss;
        if (en) {
            oss << (is_off ? "⚪ <b>Always-online DISABLED!</b>\n" : "🕵️ <b>Switched to \"last seen recently\"!</b>\n")
                << "🔒 Privacy (\"last seen recently\"): <b>" << res.privacy_ok << "/" << res.total << "</b>\n"
                << "💤 Offline status: <b>" << res.status_ok << "/" << res.total << "</b>";
        } else {
            oss << (is_off ? "⚪ <b>Вечный онлайн ВЫКЛЮЧЕН!</b>\n" : "🕵️ <b>Перевод в «был(а) недавно» выполнен!</b>\n")
                << "🔒 Приватность («был(а) недавно»): <b>" << res.privacy_ok << "/" << res.total << "</b>\n"
                << "💤 Статус «не в сети»: <b>" << res.status_ok << "/" << res.total << "</b>";
        }
        if (!res.last_err.empty()) oss << "\n⚠️ " << html_escape(res.last_err);
        send_html(ctx, api, oss.str());
        return;
    }

    send_html(ctx, api, en
        ? "❓ Usage:\n"
          "• <code>.tonline</code> — status and account list\n"
          "• <code>.tonline on [twins|all|1,2]</code> — enable always-online\n"
          "• <code>.tonline off [twins|all|1,2]</code> — off → <b>\"last seen recently\"</b>\n"
          "• <code>.tonline recent [twins|all]</code> — hide as \"last seen recently\" once"
        : "❓ Использование:\n"
          "• <code>.tonline</code> — статус и список\n"
          "• <code>.tonline on [twins|all|1,2]</code> — вечный онлайн\n"
          "• <code>.tonline off [twins|all|1,2]</code> — выкл → <b>«был(а) недавно»</b>\n"
          "• <code>.tonline recent [twins|all]</code> — разово скрыть в «недавно»");
}

static void cmd_stoptonline(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    cancel_ping(ctx, api);
    auto all = get_all_online_accounts(ctx, api);
    std::string scope;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ensure_loaded_locked(ctx, api);
        scope = g_st.scope;
    }
    bool manage_priv = get_cfg_bool(ctx, api, "manage_privacy", true);
    auto targets = filter_accounts(all, scope);
    auto res = apply_mode_to_targets(ctx, api, targets, false, manage_priv);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_st.enabled = false;
        g_st.last_err = res.last_err;
        save_state_locked(ctx, api);
    }
    std::ostringstream oss;
    if (en) {
        oss << "⚪ <b>TwinOnline stopped!</b>\n"
            << "🔒 Switched to \"last seen recently\": <b>" << res.privacy_ok << "/" << res.total << "</b> (offline: " << res.status_ok << "/" << res.total << ")";
    } else {
        oss << "⚪ <b>TwinOnline остановлен!</b>\n"
            << "🔒 Переведено в «был(а) недавно»: <b>" << res.privacy_ok << "/" << res.total << "</b> (не в сети: " << res.status_ok << "/" << res.total << ")";
    }
    send_html(ctx, api, oss.str());
}

static const koto_setting_field SETTINGS[] = {
    {"interval_sec", "[ru] Интервал пинга онлайна в сек (по умолч. 240 — раз в 4 мин) [en] Online keepalive interval sec (default 240)", KOTO_FIELD_INT, "240", nullptr},
    {"include_main", "[ru] По умолчанию включать и основу вместе с твинками [en] Include main account by default", KOTO_FIELD_BOOL, "0", nullptr},
    {"manage_privacy", "[ru] Автоматически переключать приватность (Все ↔ «был(а) недавно») через account.setPrivacy [en] Auto-switch last seen privacy (AllowAll <-> DisallowAll)", KOTO_FIELD_BOOL, "1", nullptr}
};

static const koto_command COMMANDS[] = {
    {"tonline",     &cmd_tonline,     KOTO_LEVEL_OWNER, "[ru] Вечный онлайн твинков + перевод в «был(а) недавно» при выключении [en] Always-online for twins with 'last seen recently' on off", "[on|off|recent] [twins|all|1,2]"},
    {"twonline",    &cmd_tonline,     KOTO_LEVEL_OWNER, "[ru] Алиас для .tonline [en] Alias for .tonline", "[on|off|recent] [twins|all|1,2]"},
    {"stoptonline", &cmd_stoptonline, KOTO_LEVEL_OWNER, "[ru] Выключить вечный онлайн и перевести в «был(а) недавно» [en] Stop TwinOnline and switch to last seen recently", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] TwinOnline — асинхронный «вечный онлайн» для твинков и основы (account.updateStatus каждые 4 мин), а при отключении автоматически переводит в «был(а) недавно» (account.setPrivacy DisallowAll + offline=true). [en] TwinOnline — async always-online for twins and main account, automatically switching to 'last seen recently' privacy when turned off.",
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
    "https://github.com/AresUser1/KoteModules/blob/main/src/twinonline.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}

extern "C" __attribute__((visibility("default"))) void koto_module_on_timer(
    koto_ctx* ctx, const koto_api* api, const char* timer_id) {
    if (!timer_id || std::strcmp(timer_id, TIMER_ID) != 0) return;
    on_timer_ping(ctx, api);
}
