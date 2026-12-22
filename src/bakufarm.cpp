// bakufarm.cpp — BakuFarm v2.0.1: полностью АСИНХРОННЫЙ (неблокирующий!) автофарм Mafia Baku Black 1 & 2.
// Работает на базе таймера хоста (koto.timer.set.v1 + koto_module_on_timer) — пока идёт фарм,
// ВСЕ остальные команды юзербота (.h, .tt, .ping, .tsay и т.д.) работают без задержек!
//
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122).
// Команды:
// • .bakufarm [1|2] [цель_$] | check [1|2] (алиас .bfarm) — запустить асинхронный автофарм
// • .bakubuffs [1|2] (алиас .bbuffs) — отдельно отключить все зелёные баффы (🟢 ON)
// • .stopbakufarm (алиасы .bakufarmstop, .bfarmstop) — мгновенно остановить
// • .bakufarmstat (алиас .bfarmstat) — показать текущий статус, балансы и лог
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "bakufarm";
constexpr const char* MODULE_VERSION = "2.0.3";
constexpr const char* TIMER_ID       = "bf_tick";

constexpr const char* BOT_BAKU_1     = "MafiaBakuBlackBot";
constexpr const char* BOT_BAKU_2     = "MafiaBakuBlack1Bot";
constexpr const char* CB_LANG_RU     = "page2:Language:ru";

enum class Phase {
    IDLE,
    PREP_START,
    PREP_LANG,
    PREP_PROF_SEND,
    PREP_PROF_READ,
    BUFFS_STEP,
    ROUND_GAME,
    ROUND_WAIT_BTN,
    ROUND_WAIT_JOIN,
    ROUND_SEND_START,
    ROUND_WAIT_ROLES,
    ROUND_WAIT_MORNING,
    ROUND_LEAVE,
    ROUND_LEAVE_2,
    ROUND_WAIT_OVER
};

struct FarmAccount {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
    bool is_admin = false;
    bool in_chat = true;
    bool bot_ready = false;
    long long bot_uid = 0;
    int dollars = -1;
    int buffs_off = 0;
    int prof_msg_id = 0;
    int init_green = -1;
    std::string last_err;
};

struct FarmFSM {
    bool running = false;
    bool check_only = false;
    bool buffs_only = false;
    bool disable_buffs = false;
    bool lang_en = false;
    Phase phase = Phase::IDLE;

    long long chat_id = 0;
    int status_msg_id = 0;
    long long main_uid = 0;
    long long admin_uid = 0;
    std::string bot_username;
    int target_dollars = 20;
    int cmd_delay_ms = 3300;
    int bot_cd_ms = 5200;
    int round_delay_ms = 5000;

    int rounds_done = 0;
    int prep_pass = 0;
    int buff_pass = 0;
    std::string status_line;
    std::vector<FarmAccount> accounts;
    std::vector<std::string> trace;

    // Текущий раунд
    int round_num = 0;
    std::vector<size_t> squad;
    int pre_chat_id = 0;
    std::unordered_map<long long, int> pre_join_dm_id;
    std::unordered_map<long long, int> pre_start_dm_id;
    std::unordered_set<long long> joined;
    std::unordered_set<long long> got_role;
    std::string start_payload;
    long long don_uid = 0;
    size_t don_idx = 0;
    bool tried_plain_start = false;
    bool peek_logged = false;
    int pre_morning_chat_id = 0;
    int pre_morning_don_dm = 0;
    int pre_leave_chat_id = 0;
    long long second_leave_uid = 0;
    bool final_recheck_done = false;
    long long step_started_ts = 0;
    int step_ticks = 0;
};

static std::mutex g_mtx;
static FarmFSM g_fsm;
static std::mutex g_peer_cache_mtx;
static std::unordered_map<std::string, json> g_twin_peer_cache;
static std::string g_arena_invite_hash;

// ── Утилиты ──────────────────────────────────────────────────────────────────

static void bf_log(const std::string& msg) {
    __android_log_print(ANDROID_LOG_INFO, "BakuFarm", "%s", msg.c_str());
}

static bool detect_lang_en(koto_ctx* ctx, const koto_api* api, bool fallback_en = false) {
    if (!api || !api->setting_get || !ctx) return fallback_en;
    char lang[16] = {0};
    int len = api->setting_get(ctx, "app_language", lang, sizeof(lang));
    if (len <= 0) len = api->setting_get(ctx, "language", lang, sizeof(lang));
    if (len <= 0) return fallback_en;
    return (strcasecmp(lang, "en") == 0 || strcasecmp(lang, "english") == 0);
}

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

static void add_trace_locked(const std::string& line) {
    std::time_t t = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&t, &tm_val);
    char tbuf[16] = {0};
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_val);
    g_fsm.trace.push_back(std::string(tbuf) + " " + line);
    if (g_fsm.trace.size() > 12) g_fsm.trace.erase(g_fsm.trace.begin());
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    if (!api || !api->cfg_get) return def;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    return buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y';
}

static int get_cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def, int lo, int hi) {
    if (!api || !api->cfg_get) return def;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    int v = std::atoi(buf);
    return std::clamp(v, lo, hi);
}

static void schedule_next_tick(koto_ctx* ctx, const koto_api* api, int delay_ms) {
    if (delay_ms < 1000) delay_ms = 1000;
    json req = {{"id", TIMER_ID}, {"interval_ms", delay_ms}, {"repeat", false}};
    koto::services::call(ctx, api, "koto.timer.set.v1", req.dump());
}

static void cancel_tick(koto_ctx* ctx, const koto_api* api) {
    koto::services::timer_cancel(ctx, api, TIMER_ID);
}

// ── TL / Host Service хелперы ────────────────────────────────────────────────

static json tl_invoke(koto_ctx* ctx, const koto_api* api, long long account_id,
                      const std::string& rpc_method, const json& params, long long main_uid = 0) {
    json req = {{"method", rpc_method}, {"params", params}};
    if (account_id > 0 && (main_uid <= 0 || account_id != main_uid)) {
        req["account_id"] = account_id;
    }
    std::string raw = koto::services::call(ctx, api, "telegram.tl.invoke.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    return j.is_object() ? j : json::object();
}

static long long resolve_bot_for_account(koto_ctx* ctx, const koto_api* api,
                                         long long account_id, bool is_main, const std::string& bot_user) {
    auto try_resolve = [&](const std::string& target, bool with_acc) -> long long {
        json req = {{"target", target}};
        if (with_acc && account_id > 0) req["account_id"] = account_id;
        std::string raw = koto::services::call(ctx, api, "telegram.peer.resolve.v1", req.dump());
        auto j = json::parse(raw, nullptr, false);
        if (j.is_object() && j.value("ok", false)) {
            long long cid = j.value("id", j.value("chat_id", 0LL));
            if (cid > 0) return cid;
            if (j.contains("peer") && j["peer"].is_object()) {
                long long pid = j["peer"].value("id", 0LL);
                if (pid > 0) return pid;
            }
        }
        return 0;
    };
    long long uid = try_resolve("@" + bot_user, !is_main);
    if (uid <= 0) uid = try_resolve(bot_user, !is_main);
    if (uid <= 0 && !is_main) uid = try_resolve("@" + bot_user, false);
    return uid;
}

static std::string extract_invite_hash_from_url(const std::string& url) {
    auto p = url.find("t.me/+");
    if (p != std::string::npos) {
        std::string h = url.substr(p + 6);
        auto e = h.find_first_of("/?# \t\r\n");
        return e == std::string::npos ? h : h.substr(0, e);
    }
    p = url.find("joinchat/");
    if (p != std::string::npos) {
        std::string h = url.substr(p + 9);
        auto e = h.find_first_of("/?# \t\r\n");
        return e == std::string::npos ? h : h.substr(0, e);
    }
    return "";
}

static json resolve_twin_group_peer(koto_ctx* ctx, const koto_api* api,
                                    long long account_id, long long chat_id) {
    long long bare = (chat_id <= -1000000000000LL) ? (-chat_id - 1000000000000LL) : (-chat_id);
    if (chat_id > -1000000000000LL) return {{"_", "inputPeerChat"}, {"chat_id", bare}};

    std::string ckey = std::to_string(account_id) + ":" + std::to_string(chat_id);
    {
        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
        auto it = g_twin_peer_cache.find(ckey);
        if (it != g_twin_peer_cache.end()) return it->second;
    }

    std::string inv_hash;
    {
        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
        inv_hash = g_arena_invite_hash;
    }
    if (!inv_hash.empty()) {
        auto cres = tl_invoke(ctx, api, account_id, "messages.checkChatInvite", {{"hash", inv_hash}});
        if (cres.value("ok", false) && cres.contains("result") && cres["result"].is_object()) {
            const auto& r = cres["result"];
            if (r.contains("chat") && r["chat"].is_object()) {
                const auto& ch = r["chat"];
                if (ch.contains("access_hash") && ch["access_hash"].is_number_integer()) {
                    json peer = {
                        {"_", "inputPeerChannel"},
                        {"channel_id", ch.value("id", bare)},
                        {"access_hash", ch["access_hash"].get<long long>()}
                    };
                    std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                    g_twin_peer_cache[ckey] = peer;
                    return peer;
                }
            }
        }
    }

    for (int folder : {1, 0}) {
        int off_date = 0, off_id = 0;
        for (int page = 0; page < 6; ++page) {
            json dlg_params = {
                {"exclude_pinned", false}, {"folder_id", folder},
                {"offset_date", off_date}, {"offset_id", off_id},
                {"offset_peer", {{"_", "inputPeerEmpty"}}}, {"limit", 15}, {"hash", 0}
            };
            auto dres = tl_invoke(ctx, api, account_id, "messages.getDialogs", dlg_params);
            if (!dres.value("ok", false) || !dres.contains("result") || !dres["result"].is_object()) break;
            const auto& r = dres["result"];
            if (r.contains("chats") && r["chats"].is_array()) {
                for (const auto& ch : r["chats"]) {
                    if (ch.is_object() && ch.value("id", 0LL) == bare &&
                        ch.contains("access_hash") && ch["access_hash"].is_number_integer()) {
                        json peer = {
                            {"_", "inputPeerChannel"}, {"channel_id", bare},
                            {"access_hash", ch["access_hash"].get<long long>()}
                        };
                        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                        g_twin_peer_cache[ckey] = peer;
                        return peer;
                    }
                }
            }
            if (!r.contains("messages") || !r["messages"].is_array() || r["messages"].size() < 15) break;
            const auto& lm = r["messages"].back();
            int nd = lm.value("date", 0), ni = lm.value("id", 0);
            if (nd <= 0 || (nd == off_date && ni == off_id)) break;
            off_date = nd; off_id = ni;
        }
    }
    return json();
}

static bool send_text_as(koto_ctx* ctx, const koto_api* api, long long account_id,
                         long long main_uid, long long chat_id, const std::string& text,
                         std::string* out_err = nullptr) {
    if (chat_id < 0 && main_uid > 0 && account_id != main_uid) {
        json resolved_peer = resolve_twin_group_peer(ctx, api, account_id, chat_id);
        if (resolved_peer.is_object()) {
            static std::atomic<long long> s_seq{1};
            long long rid = (now_sec() << 20) ^ (account_id & 0xFFFFF) ^ (s_seq.fetch_add(1) * 2654435761LL);
            auto sres = tl_invoke(ctx, api, account_id, "messages.sendMessage", {
                {"no_webpage", true}, {"peer", resolved_peer}, {"message", text}, {"random_id", rid}
            });
            if (sres.value("ok", false)) return true;
            if (out_err) *out_err = "tl:" + sres.value("error", std::string("unknown"));
        }
    }

    json req = {{"chat_id", chat_id}, {"text", text}, {"no_webpage", true}};
    if (account_id > 0 && (main_uid <= 0 || account_id != main_uid)) {
        req["account_id"] = account_id;
    }
    std::string raw = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false)) return true;
    std::string err = j.is_object() ? j.value("error", std::string("send_fail")) : "parse_fail";
    if (out_err) *out_err = out_err->empty() ? err : (*out_err + "|" + err);
    return false;
}

static json get_chat_text_history(koto_ctx* ctx, const koto_api* api, long long chat_id, int limit = 10) {
    json peer_obj;
    if (chat_id <= -1000000000000LL) peer_obj = {{"type", "channel"}, {"id", -chat_id - 1000000000000LL}};
    else if (chat_id < 0) peer_obj = {{"type", "chat"}, {"id", -chat_id}};
    else peer_obj = {{"type", "user"}, {"id", chat_id}};

    json req = {{"peer", peer_obj}, {"limit", limit}, {"include_text", true}};
    std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("messages") && j["messages"].is_array()) {
        return j["messages"];
    }
    return json::array();
}

static json get_dm_text_history(koto_ctx* ctx, const koto_api* api, long long account_id,
                                long long bot_uid, int limit = 5, std::string* out_err = nullptr,
                                long long main_uid = 0) {
    json req = {
        {"peer", {{"type", "user"}, {"id", bot_uid}}},
        {"limit", limit}, {"include_text", true}
    };
    if (account_id > 0 && (main_uid <= 0 || account_id != main_uid)) {
        req["account_id"] = account_id;
    }
    std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("messages") && j["messages"].is_array()) {
        return j["messages"];
    }
    if (out_err) *out_err = j.is_object() ? j.value("error", std::string("hist_fail")) : "parse_fail";
    return json::array();
}

static json get_raw_history(koto_ctx* ctx, const koto_api* api, long long account_id,
                            const json& peer_val, int limit = 2, std::string* out_err = nullptr,
                            long long main_uid = 0) {
    json params = {
        {"peer", peer_val}, {"offset_id", 0}, {"offset_date", 0}, {"add_offset", 0},
        {"limit", limit}, {"max_id", 0}, {"min_id", 0}, {"hash", 0}
    };
    auto res = tl_invoke(ctx, api, account_id, "messages.getHistory", params, main_uid);
    if (!res.value("ok", false)) {
        std::string err = res.value("error", std::string("unknown"));
        if (limit > 1 && (err.find("too_large") != std::string::npos || err.find("invalid_host_response") != std::string::npos)) {
            return get_raw_history(ctx, api, account_id, peer_val, 1, out_err, main_uid);
        }
        if (out_err) *out_err = err;
        return json::array();
    }
    if (res.contains("result") && res["result"].is_object() &&
        res["result"].contains("messages") && res["result"]["messages"].is_array()) {
        return res["result"]["messages"];
    }
    return json::array();
}

static bool click_callback_as(koto_ctx* ctx, const koto_api* api, long long account_id,
                              const json& peer_val, int msg_id, const std::string& data_b64,
                              long long main_uid = 0) {
    auto res = tl_invoke(ctx, api, account_id, "messages.getBotCallbackAnswer", {
        {"peer", peer_val}, {"msg_id", msg_id}, {"data", data_b64}
    }, main_uid);
    return res.value("ok", false);
}

struct InlineBtn { std::string text, callback_data, url; };

static std::vector<InlineBtn> extract_buttons(const json& msg) {
    std::vector<InlineBtn> out;
    if (!msg.is_object() || !msg.contains("reply_markup") || !msg["reply_markup"].is_object()) return out;
    const auto& rm = msg["reply_markup"];
    if (!rm.contains("rows") || !rm["rows"].is_array()) return out;
    for (const auto& row : rm["rows"]) {
        if (!row.is_object() || !row.contains("buttons") || !row["buttons"].is_array()) continue;
        for (const auto& b : row["buttons"]) {
            if (!b.is_object()) continue;
            InlineBtn ib;
            ib.text = b.value("text", std::string{});
            if (b.contains("type") && b["type"].is_object()) {
                const auto& bt = b["type"];
                if (bt.contains("data") && bt["data"].is_string()) ib.callback_data = bt["data"].get<std::string>();
                if (bt.contains("url") && bt["url"].is_string()) ib.url = bt["url"].get<std::string>();
            }
            if (ib.callback_data.empty() && b.contains("data") && b["data"].is_string()) ib.callback_data = b["data"].get<std::string>();
            if (ib.url.empty() && b.contains("url") && b["url"].is_string()) ib.url = b["url"].get<std::string>();
            out.push_back(std::move(ib));
        }
    }
    return out;
}

static int latest_msg_id(const json& msgs) {
    int mx = 0;
    if (!msgs.is_array()) return 0;
    for (const auto& m : msgs) if (m.is_object()) mx = std::max(mx, m.value("id", 0));
    return mx;
}

static bool is_incoming_bot_msg(const json& m) {
    return m.is_object() && !m.value("out", false) && m.value("_", "message") == "message";
}

static json find_latest_bot_msg(const json& hist) {
    json latest = json::object();
    int best_id = 0;
    if (!hist.is_array()) return latest;
    for (const auto& m : hist) {
        if (!is_incoming_bot_msg(m)) continue;
        int id = m.value("id", 0);
        if (id > best_id) { best_id = id; latest = m; }
    }
    return latest;
}

static bool is_lang_prompt_msg(const json& msg, std::string& out_ru_data) {
    out_ru_data.clear();
    if (!msg.is_object() || msg.empty()) return false;
    for (const auto& b : extract_buttons(msg)) {
        if (contains_str(b.text, "Русский")) {
            out_ru_data = !b.callback_data.empty() ? b.callback_data : std::string(CB_LANG_RU);
            return true;
        }
    }
    std::string txt = msg.value("message", msg.value("text", std::string{}));
    if (contains_str(txt, "Выберите язык") || contains_ci_ascii(txt, "Choose language") ||
        contains_ci_ascii(txt, "Select language") || contains_str(txt, "Dil seçin")) {
        out_ru_data = CB_LANG_RU;
        return true;
    }
    return false;
}

static int parse_dollars(const std::string& text) {
    const char* keys[] = {"Доллар:", "доллар:", "Dollar:", "dollar:"};
    for (const char* k : keys) {
        auto pos = text.find(k);
        if (pos == std::string::npos) continue;
        pos += std::strlen(k);
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
        if (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
            int val = 0;
            while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
                val = val * 10 + (text[pos] - '0');
                ++pos;
            }
            return val;
        }
    }
    return -1;
}

static int count_green_buffs(const json& prof_msg, std::string& first_green_data) {
    first_green_data.clear();
    int cnt = 0;
    for (const auto& b : extract_buttons(prof_msg)) {
        if (!b.callback_data.empty() && contains_str(b.text, "ON") &&
            (contains_str(b.text, "🟢") || contains_str(b.text, "- ON"))) {
            if (first_green_data.empty()) first_green_data = b.callback_data;
            cnt++;
        }
    }
    return cnt;
}

static bool is_joined_message(const std::string& text) {
    return contains_str(text, "присоединился к игре") || contains_str(text, "присоединилась к игре") ||
           contains_str(text, "уже в игре") || contains_ci_ascii(text, "joined the game");
}

static bool is_role_message(const std::string& text) {
    return contains_str(text, "Твоя роль") || contains_str(text, "твоя роль") ||
           contains_str(text, "Мафия проводит голосование") ||
           contains_str(text, "Мирный Житель") || contains_str(text, "Комиссар Каттани") ||
           contains_ci_ascii(text, "Your role");
}

static bool is_don_role(const std::string& text) {
    return is_role_message(text) && (contains_str(text, "Дон") || contains_str(text, "дон") ||
           contains_str(text, "Мафия проводит голосование") || contains_ci_ascii(text, "Don"));
}

static bool is_morning_message(const std::string& text) {
    return contains_str(text, "Утро:") || contains_str(text, "Сейчас самое время обсудить") ||
           contains_str(text, "Странно, этой ночью все остались");
}

static bool is_game_over_message(const std::string& text) {
    return contains_str(text, "Игра окончена") || contains_str(text, "Победители:");
}

static std::string extract_start_payload(const std::string& url) {
    auto pos = url.find("start=");
    if (pos == std::string::npos) return "";
    pos += 6;
    auto end = url.find_first_of("&# \t\r\n", pos);
    return end == std::string::npos ? url.substr(pos) : url.substr(pos, end - pos);
}

static std::vector<FarmAccount> get_online_accounts(koto_ctx* ctx, const koto_api* api, bool include_main) {
    std::vector<FarmAccount> out;
    if (!api || !api->get_twins_json) return out;
    std::vector<char> buf(32768, 0);
    int n = api->get_twins_json(ctx, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return out;
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(n)), nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& item : j) {
        if (!item.is_object()) continue;
        FarmAccount a;
        a.uid = item.value("uid", 0LL);
        a.name = item.value("name", std::string{});
        a.is_main = item.value("is_main", false);
        a.online = item.value("online", false);
        if (a.uid == 0 || !a.online) continue;
        if (a.is_main && !include_main) continue;
        if (a.name.empty()) a.name = "UID:" + std::to_string(a.uid);
        out.push_back(std::move(a));
    }
    return out;
}

static std::unordered_set<long long> get_chat_admin_uids(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    std::unordered_set<long long> admins;
    std::string raw = koto::services::call(ctx, api, "telegram.chat.admins.v1", json{{"chat_id", chat_id}}.dump());
    auto j = json::parse(raw, nullptr, false);
    if (!j.is_object() || !j.value("ok", false)) return admins;
    for (const char* k : {"admins", "participants", "users"}) {
        if (j.contains(k) && j[k].is_array()) {
            for (const auto& it : j[k]) {
                if (it.is_object()) {
                    long long uid = it.value("user_id", it.value("id", 0LL));
                    if (uid > 0) admins.insert(uid);
                }
            }
        }
    }
    return admins;
}

static std::unordered_set<long long> get_chat_member_uids(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    std::unordered_set<long long> members;
    for (int offset = 0; offset < 1000; offset += 200) {
        std::string raw = koto::services::chat_participants(ctx, api, chat_id, offset, 200);
        auto j = json::parse(raw, nullptr, false);
        if (!j.is_object() || !j.value("ok", false)) break;
        int added = 0;
        for (const char* k : {"participants", "users", "members"}) {
            if (j.contains(k) && j[k].is_array()) {
                for (const auto& it : j[k]) {
                    if (it.is_object()) {
                        long long uid = it.value("user_id", it.value("id", 0LL));
                        if (uid > 0 && members.insert(uid).second) added++;
                    }
                }
            }
        }
        if (added < 150) break;
    }
    return members;
}

// ── Отрисовка статус-карточки ────────────────────────────────────────────────

static std::string build_status_html_locked(bool en) {
    std::ostringstream oss;
    oss << "🎲 <b>BakuFarm v" << MODULE_VERSION << "</b> (@" << g_fsm.bot_username << ")\n";
    oss << (en ? "📌 Status: <b>" : "📌 Статус: <b>") << html_escape_str(g_fsm.status_line) << "</b>\n";
    if (en) {
        oss << "🎯 Goal: <b>$" << g_fsm.target_dollars << "</b> | Rounds: <b>" << g_fsm.rounds_done << "</b>\n\n";
    } else {
        oss << "🎯 Цель: <b>" << g_fsm.target_dollars << "$</b> | Раундов: <b>" << g_fsm.rounds_done << "</b>\n\n";
    }

    int done_cnt = 0, need_cnt = 0;
    for (const auto& a : g_fsm.accounts) {
        if (!a.in_chat) oss << "🚫 ";
        else if (a.dollars >= g_fsm.target_dollars) { done_cnt++; oss << "✅ "; }
        else if (a.dollars >= 0) { need_cnt++; oss << "⏳ "; }
        else oss << "⚠️ ";

        oss << html_escape_str(a.name);
        if (a.is_main) oss << (en ? " [main]" : " [основа]");
        if (a.is_admin) oss << " 👑";
        oss << " — ";
        if (!a.in_chat) oss << (en ? "not in group" : "не в группе");
        else if (a.dollars >= 0) oss << "<b>" << (en ? "$" : "") << a.dollars << (en ? "" : "$") << "</b>";
        else if (!a.last_err.empty()) oss << "<code>" << html_escape_str(a.last_err) << "</code>";
        else oss << (en ? "checking..." : "проверка...");
        if (a.buffs_off > 0) oss << (en ? " (buffs -" : " (баффы -") << a.buffs_off << ")";
        oss << "\n";
    }
    oss << (en ? "\n📊 Done: " : "\n📊 Готово: ") << done_cnt << (en ? " | Queued: " : " | В очереди: ") << need_cnt;
    if (!g_fsm.trace.empty()) {
        oss << (en ? "\n\n📋 <b>Log:</b>\n<pre>" : "\n\n📋 <b>Лог:</b>\n<pre>");
        for (const auto& l : g_fsm.trace) oss << html_escape_str(l) << "\n";
        oss << "</pre>";
    }
    if (g_fsm.running) oss << (en ? "\n⏹ Stop: <code>.stopbakufarm</code>" : "\n⏹ Остановить: <code>.stopbakufarm</code>");
    return oss.str();
}

static void push_status_edit(koto_ctx* ctx, const koto_api* api) {
    long long cid = 0;
    int mid = 0;
    bool fallback_en = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        fallback_en = g_fsm.lang_en;
    }
    bool en = detect_lang_en(ctx, api, fallback_en);
    std::string html;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_fsm.lang_en = en;
        cid = g_fsm.chat_id;
        mid = g_fsm.status_msg_id;
        html = build_status_html_locked(en);
    }
    if (cid != 0 && mid > 0) {
        json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
        koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
    }
}

// ── Асинхронный конечный автомат (выполняет 1 быстрый шаг за тик таймера!) ──

static void fsm_step(koto_ctx* ctx, const koto_api* api) {
    Phase cur_phase;
    bool fallback_en = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (!g_fsm.running || g_fsm.phase == Phase::IDLE) return;
        cur_phase = g_fsm.phase;
        fallback_en = g_fsm.lang_en;
    }
    const bool en = detect_lang_en(ctx, api, fallback_en);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_fsm.lang_en = en;
    }

    int next_delay_ms = 1500;
    bool keep_running = true;
    std::string finish_notify_html;

    if (cur_phase == Phase::PREP_START) {
        bool any_started = false;
        bool any_lang_prompt = false;
        int fast_prof_sent = 0;
        std::string bot_user;
        long long main_uid = 0;
        std::vector<FarmAccount> accs;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            bot_user = g_fsm.bot_username;
            main_uid = g_fsm.main_uid;
            accs = g_fsm.accounts;
        }
        long long shared_bot_uid = 0;
        for (auto& a : accs) {
            if (!a.in_chat) continue;
            a.bot_uid = resolve_bot_for_account(ctx, api, a.uid, a.is_main, bot_user);
            if (a.bot_uid > 0 && shared_bot_uid == 0) shared_bot_uid = a.bot_uid;
        }
        for (auto& a : accs) {
            if (!a.in_chat) continue;
            if (a.bot_uid <= 0 && shared_bot_uid > 0) a.bot_uid = shared_bot_uid;
            if (a.bot_uid <= 0) { a.last_err = "resolve_bot_fail"; continue; }
            std::string herr;
            auto hist = get_dm_text_history(ctx, api, a.uid, a.bot_uid, 2, &herr, main_uid);
            if (!herr.empty()) {
                // Фолбэк на raw history, если telegram.history.v1 вернул ошибку
                herr.clear();
                hist = get_raw_history(ctx, api, a.uid, a.bot_uid, 2, &herr, main_uid);
            }
            if (!herr.empty()) {
                a.last_err = herr;
                continue;
            }
            if (!hist.is_array() || hist.empty()) {
                send_text_as(ctx, api, a.uid, main_uid, a.bot_uid, "/start");
                any_started = true;
            } else {
                // Диалог с ботом уже активен — /start НЕ пишем!
                json latest = find_latest_bot_msg(hist);
                std::string ru_data;
                if (is_lang_prompt_msg(latest, ru_data)) {
                    any_lang_prompt = true;
                } else {
                    // Сразу шлём /profile без потери времени на /start и проверку языка!
                    send_text_as(ctx, api, a.uid, main_uid, a.bot_uid, "/profile");
                    fast_prof_sent++;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.accounts = accs;
            if (any_started || any_lang_prompt) {
                g_fsm.phase = Phase::PREP_LANG;
                g_fsm.status_line = any_started
                    ? (en ? "Sent /start to new accounts — waiting 5s..." : "Отправлен /start новым аккаунтам — ждём 5с...")
                    : (en ? "Checking account languages..." : "Проверка языка у аккаунтов...");
                add_trace_locked(any_started ? "prep: /start sent (wait 5s)" : "prep: lang check");
                next_delay_ms = any_started ? g_fsm.bot_cd_ms : 1000;
            } else {
                // Все диалоги активны — /profile уже отправлен!
                g_fsm.prep_pass = 0;
                g_fsm.phase = Phase::PREP_PROF_READ;
                g_fsm.status_line = (en ? "Dialogs active! Requested /profile (" : "Диалоги активны! Запрошен /profile (")
                    + std::to_string(fast_prof_sent) + (en ? " acc.)..." : " акк.)...");
                add_trace_locked("prep: active dialogs -> /profile x" + std::to_string(fast_prof_sent));
                next_delay_ms = g_fsm.bot_cd_ms;
            }
        }
    } else if (cur_phase == Phase::PREP_LANG) {
        std::vector<FarmAccount> accs;
        long long main_uid = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            accs = g_fsm.accounts;
            main_uid = g_fsm.main_uid;
        }
        int clicked = 0;
        for (auto& a : accs) {
            if (!a.in_chat || a.bot_uid <= 0 || a.bot_ready) continue;
            auto hist = get_raw_history(ctx, api, a.uid, a.bot_uid, 2, nullptr, main_uid);
            json latest = find_latest_bot_msg(hist);
            std::string ru_data;
            if (is_lang_prompt_msg(latest, ru_data)) {
                int mid = latest.value("id", 0);
                if (mid > 0) { click_callback_as(ctx, api, a.uid, a.bot_uid, mid, ru_data, main_uid); clicked++; }
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.prep_pass = 0;
            g_fsm.phase = Phase::PREP_PROF_SEND;
            g_fsm.status_line = clicked > 0
                ? ((en ? "Selected Russian for bot (" : "Выбран Русский (") + std::to_string(clicked) + (en ? " acc.), waiting 5s..." : " акк.), ждём 5с..."))
                : (en ? "Requesting /profile..." : "Запрос /profile...");
            if (clicked > 0) add_trace_locked("prep: clicked RU x" + std::to_string(clicked));
            next_delay_ms = clicked > 0 ? g_fsm.bot_cd_ms : 1000;
        }
    } else if (cur_phase == Phase::PREP_PROF_SEND) {
        std::vector<FarmAccount> accs;
        long long main_uid = 0;
        int pass = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            accs = g_fsm.accounts;
            main_uid = g_fsm.main_uid;
            pass = g_fsm.prep_pass;
        }
        int sent = 0;
        for (auto& a : accs) {
            if (!a.in_chat || a.bot_uid <= 0 || a.bot_ready) continue;
            send_text_as(ctx, api, a.uid, main_uid, a.bot_uid, "/profile");
            sent++;
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (sent == 0 || pass >= 4) {
                g_fsm.phase = g_fsm.disable_buffs ? Phase::BUFFS_STEP : (g_fsm.check_only ? Phase::IDLE : Phase::ROUND_GAME);
                if (g_fsm.phase == Phase::IDLE) {
                    g_fsm.running = false;
                    g_fsm.status_line = en ? "Check complete ✅" : "Проверка завершена ✅";
                    keep_running = false;
                }
                next_delay_ms = 1000;
            } else {
                g_fsm.phase = Phase::PREP_PROF_READ;
                g_fsm.status_line = (en ? "Requesting /profile (" : "Запрос /profile (")
                    + std::to_string(sent) + (en ? " acc., pass " : " акк., проход ")
                    + std::to_string(pass + 1) + "/4)...";
                next_delay_ms = g_fsm.bot_cd_ms;
            }
        }
    } else if (cur_phase == Phase::PREP_PROF_READ) {
        std::vector<FarmAccount> accs;
        long long main_uid = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            accs = g_fsm.accounts;
            main_uid = g_fsm.main_uid;
        }
        int clicked_lang = 0;
        int unready = 0;
        for (auto& a : accs) {
            if (!a.in_chat || a.bot_uid <= 0 || a.bot_ready) continue;
            std::string herr;
            auto hist = get_raw_history(ctx, api, a.uid, a.bot_uid, 2, &herr, main_uid);
            if (!herr.empty()) { a.last_err = herr; unready++; continue; }
            json latest = find_latest_bot_msg(hist);
            if (latest.empty()) { a.last_err = "no_bot_reply"; unready++; continue; }

            std::string ru_data;
            if (is_lang_prompt_msg(latest, ru_data)) {
                int mid = latest.value("id", 0);
                if (mid > 0) { click_callback_as(ctx, api, a.uid, a.bot_uid, mid, ru_data, main_uid); clicked_lang++; }
                unready++;
                continue;
            }
            int parsed = parse_dollars(latest.value("message", std::string{}));
            if (parsed >= 0) {
                a.dollars = parsed;
                a.bot_ready = true;
                a.last_err.clear();
                a.prof_msg_id = latest.value("id", 0);
                std::string dummy;
                a.init_green = count_green_buffs(latest, dummy);
            } else {
                a.last_err = (en ? "not a profile (mid=" : "не профиль (mid=") + std::to_string(latest.value("id", 0)) + ")";
                unready++;
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.accounts = accs;
            g_fsm.prep_pass++;
            if (unready > 0 && g_fsm.prep_pass < 4) {
                g_fsm.phase = Phase::PREP_PROF_SEND;
                next_delay_ms = clicked_lang > 0 ? g_fsm.bot_cd_ms : 1500;
            } else if (g_fsm.disable_buffs || g_fsm.buffs_only) {
                g_fsm.buff_pass = 0;
                g_fsm.phase = Phase::BUFFS_STEP;
                next_delay_ms = 1000;
            } else if (g_fsm.check_only) {
                g_fsm.running = false;
                g_fsm.phase = Phase::IDLE;
                g_fsm.status_line = en ? "Check complete ✅" : "Проверка завершена ✅";
                keep_running = false;
            } else {
                int ready_cnt = 0;
                for (const auto& a : g_fsm.accounts) if (a.in_chat && a.bot_ready && a.dollars >= 0) ready_cnt++;
                if (ready_cnt < 4) {
                    g_fsm.running = false;
                    g_fsm.phase = Phase::IDLE;
                    g_fsm.status_line = (en ? "Error: fewer than 4 ready accounts in group (" : "Ошибка: готовых аккаунтов в группе меньше 4 (")
                        + std::to_string(ready_cnt) + ")";
                    keep_running = false;
                } else {
                    g_fsm.phase = Phase::ROUND_GAME;
                    next_delay_ms = 1000;
                }
            }
        }
    } else if (cur_phase == Phase::BUFFS_STEP) {
        std::vector<FarmAccount> accs;
        long long main_uid = 0;
        int bpass = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            accs = g_fsm.accounts;
            main_uid = g_fsm.main_uid;
            bpass = g_fsm.buff_pass;
        }
        int clicked = 0;
        for (auto& a : accs) {
            if (!a.bot_ready || a.bot_uid <= 0 || a.prof_msg_id <= 0) continue;
            auto hist = get_raw_history(ctx, api, a.uid, a.bot_uid, 2, nullptr, main_uid);
            for (const auto& m : hist) {
                if (m.is_object() && m.value("id", 0) == a.prof_msg_id) {
                    std::string gdata;
                    int cur_g = count_green_buffs(m, gdata);
                    if (a.init_green >= 0) a.buffs_off = std::max(0, a.init_green - cur_g);
                    if (cur_g > 0 && !gdata.empty() && bpass < 6) {
                        click_callback_as(ctx, api, a.uid, a.bot_uid, a.prof_msg_id, gdata, main_uid);
                        clicked++;
                    }
                    break;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.accounts = accs;
            g_fsm.buff_pass++;
            if (clicked > 0 && g_fsm.buff_pass <= 6) {
                g_fsm.status_line = (en ? "Disabling buffs: step " : "Отключение баффов: шаг ")
                    + std::to_string(g_fsm.buff_pass) + " (" + std::to_string(clicked)
                    + (en ? " acc., 5s)..." : " акк., 5с)...");
                next_delay_ms = g_fsm.bot_cd_ms;
            } else if (g_fsm.buffs_only || g_fsm.check_only) {
                g_fsm.running = false;
                g_fsm.phase = Phase::IDLE;
                g_fsm.status_line = en ? "Buffs disabled ✅" : "Отключение баффов завершено ✅";
                keep_running = false;
            } else {
                g_fsm.phase = Phase::ROUND_GAME;
                next_delay_ms = 1000;
            }
        }
    } else if (cur_phase == Phase::ROUND_GAME) {
        std::vector<size_t> squad;
        long long chat_id = 0, starter_uid = 0, main_uid = 0;
        std::string bot_user;
        int rnum = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            std::vector<size_t> needy, helpers;
            for (size_t i = 0; i < g_fsm.accounts.size(); ++i) {
                const auto& a = g_fsm.accounts[i];
                if (!a.in_chat || !a.bot_ready || a.dollars < 0) continue;
                if (a.dollars < g_fsm.target_dollars) needy.push_back(i);
                else helpers.push_back(i);
            }
            if (needy.empty()) {
                if (g_fsm.rounds_done > 0 && !g_fsm.final_recheck_done) {
                    // Перепроверяем реальные балансы через /profile перед финишем!
                    g_fsm.final_recheck_done = true;
                    g_fsm.prep_pass = 0;
                    for (auto& a : g_fsm.accounts) {
                        if (a.in_chat && a.bot_uid > 0) a.bot_ready = false;
                    }
                    g_fsm.phase = Phase::PREP_PROF_SEND;
                    g_fsm.status_line = en ? "Verifying actual balances (/profile)..." : "Сверка реальных балансов (/profile)...";
                    add_trace_locked("recheck real /profile balances");
                    next_delay_ms = 1500;
                    // Выходим из ROUND_GAME без запуска /game
                    squad.clear();
                } else {
                    g_fsm.running = false;
                    g_fsm.phase = Phase::IDLE;
                    g_fsm.status_line = en ? "All accounts reached the goal! 🎉" : "Все аккаунты достигли цели! 🎉";
                    keep_running = false;
                }
            } else {
                g_fsm.final_recheck_done = false;
                std::sort(needy.begin(), needy.end(), [&](size_t a, size_t b) {
                    return g_fsm.accounts[a].dollars < g_fsm.accounts[b].dollars;
                });
                for (size_t idx : needy) if (squad.size() < 4) squad.push_back(idx);
                for (size_t idx : helpers) if (squad.size() < 4) squad.push_back(idx);
                if (squad.size() < 4) {
                    g_fsm.running = false;
                    g_fsm.phase = Phase::IDLE;
                    g_fsm.status_line = en ? "Error: fewer than 4 ready accounts" : "Ошибка: меньше 4 готовых аккаунтов";
                    keep_running = false;
                } else {
                    g_fsm.squad = squad;
                    g_fsm.round_num = g_fsm.rounds_done + 1;
                    rnum = g_fsm.round_num;
                    chat_id = g_fsm.chat_id;
                    bot_user = g_fsm.bot_username;
                    main_uid = g_fsm.main_uid;
                    starter_uid = (g_fsm.admin_uid != 0) ? g_fsm.admin_uid : g_fsm.accounts[squad[0]].uid;
                    g_fsm.joined.clear();
                    g_fsm.got_role.clear();
                    g_fsm.start_payload.clear();
                    g_fsm.don_uid = 0;
                    g_fsm.tried_plain_start = false;
                    g_fsm.peek_logged = false;
                    g_fsm.pre_join_dm_id.clear();
                    g_fsm.pre_start_dm_id.clear();
                }
            }
        }
        if (keep_running && !squad.empty()) {
            int pre_cid = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 5));
            std::unordered_map<long long, int> pre_dm;
            for (size_t idx : squad) {
                long long uid = 0, buid = 0;
                { std::lock_guard<std::mutex> lk(g_mtx); uid = g_fsm.accounts[idx].uid; buid = g_fsm.accounts[idx].bot_uid; }
                pre_dm[uid] = latest_msg_id(get_dm_text_history(ctx, api, uid, buid, 3, nullptr, main_uid));
            }
            std::string gerr;
            bool gok = send_text_as(ctx, api, starter_uid, main_uid, chat_id, "/game@" + bot_user, &gerr);
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_fsm.pre_chat_id = pre_cid;
                g_fsm.pre_join_dm_id = pre_dm;
                g_fsm.pre_start_dm_id = pre_dm;
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::ROUND_WAIT_BTN;
                g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                    + (en ? ": waiting for join button..." : ": ждём кнопку регистрации...");
                add_trace_locked("R" + std::to_string(rnum) + " /game ok=" + std::to_string(gok) + (gerr.empty() ? "" : " " + gerr));
            }
            next_delay_ms = 1500;
        }
    } else if (cur_phase == Phase::ROUND_WAIT_BTN) {
        long long chat_id = 0, main_uid = 0;
        int pre_cid = 0;
        long long started_ts = 0;
        std::string bot_user;
        std::vector<size_t> squad;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            chat_id = g_fsm.chat_id; main_uid = g_fsm.main_uid;
            pre_cid = g_fsm.pre_chat_id; started_ts = g_fsm.step_started_ts;
            bot_user = g_fsm.bot_username; squad = g_fsm.squad;
        }
        auto cmsgs = get_raw_history(ctx, api, main_uid, chat_id, 6, nullptr, main_uid);
        std::string payload;
        for (const auto& m : cmsgs) {
            if (!m.is_object() || m.value("id", 0) <= pre_cid) continue;
            for (const auto& b : extract_buttons(m)) {
                if (!b.url.empty() && contains_ci_ascii(b.url, bot_user) && b.url.find("start=") != std::string::npos) {
                    payload = extract_start_payload(b.url);
                    break;
                }
            }
            if (!payload.empty()) break;
        }
        if (!payload.empty()) {
            for (size_t idx : squad) {
                long long uid = 0, buid = 0;
                { std::lock_guard<std::mutex> lk(g_mtx); uid = g_fsm.accounts[idx].uid; buid = g_fsm.accounts[idx].bot_uid; }
                send_text_as(ctx, api, uid, main_uid, buid, "/start " + payload);
            }
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_fsm.start_payload = payload;
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::ROUND_WAIT_JOIN;
                g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(g_fsm.round_num)
                    + (en ? ": 4 accounts joining the game..." : ": 4 аккаунта заходят в игру...");
            }
            next_delay_ms = 2000;
        } else if (now_sec() - started_ts >= 20) {
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("R" + std::to_string(g_fsm.round_num) + " no /game btn, retry");
            g_fsm.phase = Phase::ROUND_GAME;
            next_delay_ms = 5000;
        } else {
            next_delay_ms = 1500;
        }
    } else if (cur_phase == Phase::ROUND_WAIT_JOIN) {
        std::vector<size_t> squad;
        long long started_ts = 0, main_uid = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            squad = g_fsm.squad; started_ts = g_fsm.step_started_ts; main_uid = g_fsm.main_uid;
        }
        for (size_t idx : squad) {
            long long uid = 0, buid = 0;
            int pre_id = 0;
            bool already = false;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                uid = g_fsm.accounts[idx].uid; buid = g_fsm.accounts[idx].bot_uid;
                pre_id = g_fsm.pre_join_dm_id[uid];
                already = g_fsm.joined.count(uid) > 0;
            }
            if (already) continue;
            auto dm = get_dm_text_history(ctx, api, uid, buid, 5, nullptr, main_uid);
            for (const auto& m : dm) {
                if (!m.is_object() || m.value("out", false)) continue;
                int mid = m.value("id", 0);
                if (mid <= pre_id) continue;
                if (is_joined_message(m.value("text", m.value("message", std::string{})))) {
                    std::lock_guard<std::mutex> lk(g_mtx);
                    g_fsm.joined.insert(uid);
                    if (mid > g_fsm.pre_start_dm_id[uid]) g_fsm.pre_start_dm_id[uid] = mid;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_fsm.joined.size() >= g_fsm.squad.size() || now_sec() - started_ts >= 15) {
                add_trace_locked("R" + std::to_string(g_fsm.round_num) + " joined=" + std::to_string(g_fsm.joined.size()) + "/4");
                g_fsm.phase = Phase::ROUND_SEND_START;
                next_delay_ms = g_fsm.cmd_delay_ms;
            } else {
                next_delay_ms = 1500;
            }
        }
    } else if (cur_phase == Phase::ROUND_SEND_START) {
        long long admin_uid = 0, main_uid = 0, chat_id = 0;
        std::string bot_user;
        int rnum = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            admin_uid = g_fsm.admin_uid; main_uid = g_fsm.main_uid;
            chat_id = g_fsm.chat_id; bot_user = g_fsm.bot_username; rnum = g_fsm.round_num;
        }
        if (admin_uid != 0) {
            std::string serr;
            bool sok = send_text_as(ctx, api, admin_uid, main_uid, chat_id, "/start@" + bot_user, &serr);
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("R" + std::to_string(rnum) + " /start ok=" + std::to_string(sok) + (serr.empty() ? "" : " " + serr));
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                + (en ? ": starting game, waiting for roles..." : ": старт игры, ждём роли...");
        } else {
            send_text_as(ctx, api, main_uid, main_uid, chat_id,
                (en ? "⏳ All 4 accounts joined! Admin, please send /start@" : "⏳ Все 4 аккаунта зашли! Админ, напишите /start@") + bot_user);
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                + (en ? ": waiting for admin (/start)..." : ": ждём админа (/start)...");
        }
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.step_started_ts = now_sec();
            g_fsm.phase = Phase::ROUND_WAIT_ROLES;
        }
        next_delay_ms = 2000;
    } else if (cur_phase == Phase::ROUND_WAIT_ROLES) {
        std::vector<size_t> squad;
        long long started_ts = 0, admin_uid = 0, main_uid = 0, chat_id = 0;
        bool tried_plain = false, peek_done = false;
        int rnum = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            squad = g_fsm.squad; started_ts = g_fsm.step_started_ts;
            admin_uid = g_fsm.admin_uid; main_uid = g_fsm.main_uid; chat_id = g_fsm.chat_id;
            tried_plain = g_fsm.tried_plain_start; peek_done = g_fsm.peek_logged; rnum = g_fsm.round_num;
        }
        long long elapsed = now_sec() - started_ts;

        if (elapsed >= 6 && !tried_plain && admin_uid != 0) {
            bool any_role = false;
            { std::lock_guard<std::mutex> lk(g_mtx); any_role = !g_fsm.got_role.empty(); g_fsm.tried_plain_start = true; }
            if (!any_role) {
                bool sok2 = send_text_as(ctx, api, admin_uid, main_uid, chat_id, "/start");
                std::lock_guard<std::mutex> lk(g_mtx);
                add_trace_locked("R" + std::to_string(rnum) + " /start(plain) ok=" + std::to_string(sok2));
            }
        }

        for (size_t idx : squad) {
            long long uid = 0, buid = 0;
            int pre_id = 0;
            std::string aname;
            bool already = false;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                uid = g_fsm.accounts[idx].uid; buid = g_fsm.accounts[idx].bot_uid;
                aname = g_fsm.accounts[idx].name;
                pre_id = g_fsm.pre_start_dm_id[uid];
                already = g_fsm.got_role.count(uid) > 0;
            }
            if (already) continue;
            auto dm = get_dm_text_history(ctx, api, uid, buid, 5, nullptr, main_uid);
            if (!peek_done && elapsed >= 10 && idx == squad[0]) {
                int lm = latest_msg_id(dm);
                std::string sample;
                for (const auto& m : dm) {
                    if (m.is_object() && m.value("id", 0) == lm) {
                        sample = m.value("text", "");
                        if (sample.size() > 28) sample = sample.substr(0, 28);
                        break;
                    }
                }
                std::lock_guard<std::mutex> lk(g_mtx);
                g_fsm.peek_logged = true;
                add_trace_locked("peek " + aname + " pre=" + std::to_string(pre_id) + " lm=" + std::to_string(lm) + " [" + sample + "]");
            }
            for (const auto& m : dm) {
                if (!m.is_object() || m.value("out", false)) continue;
                int mid = m.value("id", 0);
                if (mid <= pre_id) continue;
                std::string txt = m.value("text", m.value("message", std::string{}));
                if (is_role_message(txt)) {
                    bool is_d = is_don_role(txt);
                    std::lock_guard<std::mutex> lk(g_mtx);
                    g_fsm.got_role.insert(uid);
                    if (is_d) { g_fsm.don_uid = uid; g_fsm.don_idx = idx; }
                    add_trace_locked("role " + aname + " don=" + std::to_string(is_d) + " mid=" + std::to_string(mid));
                    break;
                }
            }
        }

        long long don_uid = 0;
        size_t don_idx = 0;
        bool done_roles = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            don_uid = g_fsm.don_uid; don_idx = g_fsm.don_idx;
            done_roles = (don_uid != 0 || g_fsm.got_role.size() >= g_fsm.squad.size());
        }

        if (don_uid != 0) {
            long long don_buid = 0;
            { std::lock_guard<std::mutex> lk(g_mtx); don_buid = g_fsm.accounts[don_idx].bot_uid; }
            auto raw_dm = get_raw_history(ctx, api, don_uid, don_buid, 2, nullptr, main_uid);
            for (const auto& m : raw_dm) {
                for (const auto& b : extract_buttons(m)) {
                    if (!b.url.empty()) {
                        std::string h = extract_invite_hash_from_url(b.url);
                        if (!h.empty()) {
                            std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                            g_arena_invite_hash = h;
                            break;
                        }
                    }
                }
            }
            int pre_c = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 5));
            int pre_d = latest_msg_id(get_dm_text_history(ctx, api, don_uid, don_buid, 3, nullptr, main_uid));
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_fsm.pre_morning_chat_id = pre_c;
                g_fsm.pre_morning_don_dm = pre_d;
                g_fsm.step_started_ts = now_sec();
                g_fsm.step_ticks = 0;
                g_fsm.phase = Phase::ROUND_WAIT_MORNING;
                g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                    + (en ? ": Don is " : ": Дон — ") + g_fsm.accounts[don_idx].name
                    + (en ? ", waiting for Morning 1 (~60s)..." : ", ждём Утро: 1 (~60с)...");
                add_trace_locked("wait morning: don=" + g_fsm.accounts[don_idx].name);
            }
            next_delay_ms = 2500;
        } else if (done_roles || elapsed >= 75) {
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("R" + std::to_string(rnum) + " don not found (" + std::to_string(g_fsm.got_role.size()) + "/4), retry");
            g_fsm.phase = Phase::ROUND_GAME;
            next_delay_ms = g_fsm.round_delay_ms;
        } else {
            next_delay_ms = 2000;
        }
    } else if (cur_phase == Phase::ROUND_WAIT_MORNING) {
        long long chat_id = 0, don_uid = 0, don_buid = 0, started_ts = 0, main_uid = 0;
        int pre_c = 0, pre_d = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            chat_id = g_fsm.chat_id; don_uid = g_fsm.don_uid; main_uid = g_fsm.main_uid;
            don_buid = g_fsm.accounts[g_fsm.don_idx].bot_uid;
            pre_c = g_fsm.pre_morning_chat_id; pre_d = g_fsm.pre_morning_don_dm;
            started_ts = g_fsm.step_started_ts;
        }
        bool morning = false;
        std::string src = "timeout68s";
        auto cmsgs = get_chat_text_history(ctx, api, chat_id, 10);
        for (const auto& m : cmsgs) {
            if (!m.is_object() || m.value("id", 0) <= pre_c) continue;
            if (is_morning_message(m.value("text", m.value("message", std::string{})))) {
                morning = true; src = "chat"; break;
            }
        }
        if (!morning) {
            auto dmsgs = get_dm_text_history(ctx, api, don_uid, don_buid, 3, nullptr, main_uid);
            for (const auto& m : dmsgs) {
                if (!m.is_object() || m.value("out", false) || m.value("id", 0) <= pre_d) continue;
                std::string txt = m.value("text", m.value("message", std::string{}));
                if (contains_str(txt, "Голосование завершено") || contains_str(txt, "линчевал")) {
                    morning = true; src = "don_dm"; break;
                }
            }
        }
        if (morning || (now_sec() - started_ts) >= 68) {
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("morning! src=" + src);
            g_fsm.phase = Phase::ROUND_LEAVE;
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(g_fsm.round_num)
                + (en ? ": Morning! Sending /leave..." : ": Утро! Отправляем /leave...");
            next_delay_ms = g_fsm.cmd_delay_ms;
        } else {
            next_delay_ms = 2500;
        }
    } else if (cur_phase == Phase::ROUND_LEAVE) {
        long long chat_id = 0, main_uid = 0, don_uid = 0;
        size_t don_idx = 0;
        std::string bot_user;
        int target = 20, rnum = 0;
        std::vector<size_t> squad;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            chat_id = g_fsm.chat_id; main_uid = g_fsm.main_uid;
            don_uid = g_fsm.don_uid; don_idx = g_fsm.don_idx;
            bot_user = g_fsm.bot_username; target = g_fsm.target_dollars;
            rnum = g_fsm.round_num; squad = g_fsm.squad;
        }

        int pre_leave = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 3));
        std::vector<size_t> peaceful;
        int peaceful_needy = 0;
        bool don_needs = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            don_needs = g_fsm.accounts[don_idx].dollars < target;
            for (size_t idx : squad) {
                if (idx == don_idx) continue;
                peaceful.push_back(idx);
                if (g_fsm.accounts[idx].dollars < target) peaceful_needy++;
            }
        }

        if (don_needs && peaceful_needy == 0) {
            std::string lerr;
            long long p1_uid = 0, p2_uid = 0;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                if (peaceful.size() >= 1) p1_uid = g_fsm.accounts[peaceful[0]].uid;
                if (peaceful.size() >= 2) p2_uid = g_fsm.accounts[peaceful[1]].uid;
            }
            bool ok1 = (p1_uid != 0) && send_text_as(ctx, api, p1_uid, main_uid, chat_id, "/leave@" + bot_user, &lerr);
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("leave peaceful#1 ok=" + std::to_string(ok1) + (lerr.empty() ? "" : " " + lerr));
            g_fsm.pre_leave_chat_id = pre_leave;
            g_fsm.second_leave_uid = p2_uid;
            if (p2_uid != 0) {
                // Второй мирный шлёт /leave через 3.5с, чтобы бот не отклонил по кд 3с!
                g_fsm.phase = Phase::ROUND_LEAVE_2;
                g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                    + (en ? ": waiting 3.5s for second /leave..." : ": ждём 3.5с для второго /leave...");
                next_delay_ms = g_fsm.cmd_delay_ms;
            } else {
                g_fsm.step_started_ts = now_sec();
                g_fsm.phase = Phase::ROUND_WAIT_OVER;
                g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                    + (en ? ": waiting for Game Over..." : ": ждём «Игра окончена!»...");
                next_delay_ms = 2000;
            }
        } else {
            std::string lerr;
            bool lok = send_text_as(ctx, api, don_uid, main_uid, chat_id, "/leave@" + bot_user, &lerr);
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("leave don=" + g_fsm.accounts[don_idx].name + " ok=" + std::to_string(lok) + (lerr.empty() ? "" : " " + lerr));
            if (lok) {
                for (size_t pidx : peaceful) g_fsm.accounts[pidx].dollars += 10;
            }
            g_fsm.pre_leave_chat_id = pre_leave;
            g_fsm.step_started_ts = now_sec();
            g_fsm.phase = Phase::ROUND_WAIT_OVER;
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                + (en ? ": waiting for Game Over..." : ": ждём «Игра окончена!»...");
            next_delay_ms = 2000;
        }
    } else if (cur_phase == Phase::ROUND_LEAVE_2) {
        long long chat_id = 0, main_uid = 0, p2_uid = 0;
        size_t don_idx = 0;
        std::string bot_user;
        int rnum = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            chat_id = g_fsm.chat_id; main_uid = g_fsm.main_uid;
            p2_uid = g_fsm.second_leave_uid; don_idx = g_fsm.don_idx;
            bot_user = g_fsm.bot_username; rnum = g_fsm.round_num;
        }
        std::string lerr;
        bool ok2 = (p2_uid != 0) && send_text_as(ctx, api, p2_uid, main_uid, chat_id, "/leave@" + bot_user, &lerr);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            add_trace_locked("leave peaceful#2 ok=" + std::to_string(ok2) + (lerr.empty() ? "" : " " + lerr));
            if (ok2) g_fsm.accounts[don_idx].dollars += 10;
            g_fsm.second_leave_uid = 0;
            g_fsm.step_started_ts = now_sec();
            g_fsm.phase = Phase::ROUND_WAIT_OVER;
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(rnum)
                + (en ? ": waiting for Game Over..." : ": ждём «Игра окончена!»...");
        }
        next_delay_ms = 2000;
    } else if (cur_phase == Phase::ROUND_WAIT_OVER) {
        long long chat_id = 0, started_ts = 0;
        int pre_l = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            chat_id = g_fsm.chat_id; started_ts = g_fsm.step_started_ts; pre_l = g_fsm.pre_leave_chat_id;
        }
        bool over = false;
        auto cmsgs = get_chat_text_history(ctx, api, chat_id, 8);
        for (const auto& m : cmsgs) {
            if (m.is_object() && m.value("id", 0) > pre_l &&
                is_game_over_message(m.value("text", m.value("message", std::string{})))) {
                over = true; break;
            }
        }
        if (over || (now_sec() - started_ts) >= 25) {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_fsm.rounds_done++;
            add_trace_locked("R" + std::to_string(g_fsm.round_num) + " done! (over=" + std::to_string(over) + ")");
            g_fsm.phase = Phase::ROUND_GAME;
            g_fsm.status_line = (en ? "Round #" : "Раунд #") + std::to_string(g_fsm.rounds_done)
                + (en ? " finished, pausing 5s..." : " завершён, пауза 5с...");
            next_delay_ms = g_fsm.round_delay_ms;
        } else {
            next_delay_ms = 2000;
        }
    }

    push_status_edit(ctx, api);
    if (keep_running) {
        schedule_next_tick(ctx, api, next_delay_ms);
    } else {
        cancel_tick(ctx, api);
        // Отправляем отдельное уведомление в чат, чтобы пользователь сразу увидел завершение!
        long long notify_cid = 0;
        std::string notify_text;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            notify_cid = g_fsm.chat_id;
            std::ostringstream oss;
            oss << (en ? "🔔 <b>BakuFarm finished!</b>\n" : "🔔 <b>BakuFarm завершён!</b>\n")
                << "📌 " << html_escape_str(g_fsm.status_line) << "\n";
            if (en) {
                oss << "🎯 Goal: <b>$" << g_fsm.target_dollars << "</b> | Rounds played: <b>" << g_fsm.rounds_done << "</b>";
            } else {
                oss << "🎯 Цель: <b>" << g_fsm.target_dollars << "$</b> | Сыграно раундов: <b>" << g_fsm.rounds_done << "</b>";
            }
            int done_c = 0, total_c = 0;
            for (const auto& a : g_fsm.accounts) {
                if (!a.in_chat) continue;
                total_c++;
                if (a.dollars >= g_fsm.target_dollars) done_c++;
            }
            oss << (en ? "\n📊 Done: <b>" : "\n📊 Готово: <b>") << done_c << "/" << total_c << "</b>";
            notify_text = oss.str();
        }
        if (notify_cid != 0 && !notify_text.empty()) {
            json req = {{"chat_id", notify_cid}, {"text", notify_text}, {"parse_mode", "html"}, {"no_webpage", true}};
            koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        }
    }
}

// ── Команды (все возвращаются МГНОВЕННО, не блокируя юзербот!) ───────────────

static void start_fsm_session(koto_ctx* ctx, const koto_api* api, bool check_only, bool buffs_only,
                              int bot_num, int target_dollars) {
    const bool en = koto_is_lang_en(ctx, api) != 0;
    long long chat_id = api->chat_id ? api->chat_id(ctx) : 0;
    int status_msg_id = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    if (!buffs_only && !check_only && chat_id >= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Run .bakufarm in a group where the Mafia Baku bot is added!"
                            : "❌ Запускай .bakufarm в группе, где добавлен бот Mafia Baku!");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    std::string bot_user = (bot_num == 2) ? BOT_BAKU_2 : BOT_BAKU_1;
    bool include_main = get_cfg_bool(ctx, api, "include_main", true);
    bool disable_buffs = buffs_only ? true : get_cfg_bool(ctx, api, "disable_buffs", false);

    auto accounts = get_online_accounts(ctx, api, include_main);
    if (accounts.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ No online accounts found." : "❌ Нет онлайн-аккаунтов.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    auto admin_uids = (chat_id < 0) ? get_chat_admin_uids(ctx, api, chat_id) : std::unordered_set<long long>{};
    auto member_uids = (!check_only && !buffs_only && chat_id < 0)
        ? get_chat_member_uids(ctx, api, chat_id) : std::unordered_set<long long>{};

    long long admin_uid = 0;
    int in_chat_cnt = 0;
    for (auto& a : accounts) {
        if (admin_uids.count(a.uid)) { a.is_admin = true; if (admin_uid == 0) admin_uid = a.uid; }
        if (!check_only && !buffs_only && !member_uids.empty()) {
            a.in_chat = a.is_main || a.is_admin || (member_uids.count(a.uid) > 0);
        } else {
            a.in_chat = true;
        }
        if (a.in_chat) in_chat_cnt++;
    }
    if (!check_only && !buffs_only && in_chat_cnt < 4) {
        api->c_reset(ctx);
        std::string msg = (en ? "❌ At least 4 of your accounts must be in this group, found: "
                              : "❌ В этой группе нужно минимум 4 наших аккаунта-участника, найдено: ")
            + std::to_string(in_chat_cnt);
        api->c_text(ctx, msg.c_str());
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    long long me_uid = api->get_me ? api->get_me(ctx) : accounts[0].uid;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_fsm = FarmFSM{};
        g_fsm.running = true;
        g_fsm.check_only = check_only;
        g_fsm.buffs_only = buffs_only;
        g_fsm.disable_buffs = disable_buffs;
        g_fsm.lang_en = en;
        g_fsm.phase = Phase::PREP_START;
        g_fsm.chat_id = chat_id;
        g_fsm.status_msg_id = status_msg_id;
        g_fsm.main_uid = me_uid;
        g_fsm.admin_uid = admin_uid;
        g_fsm.bot_username = bot_user;
        g_fsm.target_dollars = target_dollars;
        g_fsm.cmd_delay_ms = get_cfg_int(ctx, api, "cmd_delay_ms", 3300, 1000, 15000);
        g_fsm.bot_cd_ms = get_cfg_int(ctx, api, "bot_action_delay_ms", 5200, 2000, 15000);
        g_fsm.round_delay_ms = get_cfg_int(ctx, api, "round_delay_sec", 5, 3, 60) * 1000;
        g_fsm.accounts = accounts;
        g_fsm.status_line = buffs_only
            ? (en ? "Disabling buffs asynchronously..." : "Асинхронное отключение баффов...")
            : (en ? "Starting asynchronously (userbot remains free!)..." : "Асинхронный запуск (юзербот свободен!)...");
        add_trace_locked("async v" + std::string(MODULE_VERSION) + " bot=@" + bot_user + " admin=" + std::to_string(admin_uid));
    }

    push_status_edit(ctx, api);
    schedule_next_tick(ctx, api, 1000);
}

static void cmd_bakufarm(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ KoteLoader v0.4.25+ (Host 122) is required." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (g_fsm.running) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "⚠️ BakuFarm is already running in the background! Status: .bakufarmstat | Stop: .stopbakufarm"
                                : "⚠️ BakuFarm уже работает в фоне! Статус: .bakufarmstat | Остановить: .stopbakufarm");
            api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
            return;
        }
    }

    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args_str = raw_args ? trim_str(raw_args) : "";
    bool check_only = false;
    int bot_num = 1;
    int target_dollars = get_cfg_int(ctx, api, "target_dollars", 20, 10, 10000);

    std::istringstream iss(args_str);
    std::string tok;
    bool bot_set = false;
    while (iss >> tok) {
        if (contains_ci_ascii(tok, "check") || contains_ci_ascii(tok, "scan") || tok == "чек") check_only = true;
        else if (!bot_set && (tok == "1" || tok == "2")) { bot_num = std::atoi(tok.c_str()); bot_set = true; }
        else if (contains_ci_ascii(tok, "black1")) { bot_num = 2; bot_set = true; }
        else if (std::all_of(tok.begin(), tok.end(), [](unsigned char c) { return std::isdigit(c); })) {
            int v = std::atoi(tok.c_str());
            if (v >= 10) target_dollars = v;
        }
    }
    start_fsm_session(ctx, api, check_only, false, bot_num, target_dollars);
}

static void cmd_bakubuffs(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ KoteLoader v0.4.25+ (Host 122) is required." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (g_fsm.running) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "⚠️ BakuFarm is already running in the background! Stop: .stopbakufarm"
                                : "⚠️ BakuFarm уже работает в фоне! Остановить: .stopbakufarm");
            api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
            return;
        }
    }
    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw_args ? trim_str(raw_args) : "";
    int bot_num = (arg == "2" || contains_ci_ascii(arg, "black1")) ? 2 : 1;
    start_fsm_session(ctx, api, false, true, bot_num, get_cfg_int(ctx, api, "target_dollars", 20, 10, 10000));
}

static void cmd_stopbakufarm(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    cancel_tick(ctx, api);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_fsm.running = false;
        g_fsm.phase = Phase::IDLE;
        g_fsm.lang_en = en;
        g_fsm.status_line = en ? "Stopped by user ⏹" : "Остановлено пользователем ⏹";
        add_trace_locked("stopped by user");
    }
    push_status_edit(ctx, api);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "⏹ BakuFarm stopped." : "⏹ BakuFarm остановлен.");
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_bakufarmstat(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string html;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        html = g_fsm.accounts.empty()
            ? (en ? "ℹ️ BakuFarm has not been started yet." : "ℹ️ BakuFarm ещё не запускался.")
            : build_status_html_locked(en);
    }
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

static const koto_setting_field SETTINGS[] = {
    {"target_dollars", "[ru] Целевой баланс долларов (по умолч. 20) [en] Target dollar balance (default 20)", KOTO_FIELD_INT, "20", nullptr},
    {"include_main", "[ru] Участвовать основой вместе с твинками [en] Include main account", KOTO_FIELD_BOOL, "1", nullptr},
    {"disable_buffs", "[ru] Отключать баффы во время .bakufarm (по умолч. 0 — используй .bakubuffs) [en] Disable buffs during .bakufarm (default 0 — use .bakubuffs)", KOTO_FIELD_BOOL, "0", nullptr},
    {"cmd_delay_ms", "[ru] Пауза перед командами боту в мс (по умолч. 3300) [en] Delay before bot commands in ms (default 3300)", KOTO_FIELD_INT, "3300", nullptr},
    {"bot_action_delay_ms", "[ru] Пауза между действиями в ЛС бота в мс (по умолч. 5200) [en] Delay between bot DM actions in ms (default 5200)", KOTO_FIELD_INT, "5200", nullptr},
    {"round_delay_sec", "[ru] Пауза между раундами в сек (по умолч. 5) [en] Delay between rounds in sec (default 5)", KOTO_FIELD_INT, "5", nullptr}
};

static const koto_command COMMANDS[] = {
    {"bakufarm",     &cmd_bakufarm,     KOTO_LEVEL_OWNER, "[ru] Асинхронный автофарм Mafia Baku 1/2 (не блокирует юзербот!) [en] Non-blocking Mafia Baku 1/2 auto-farm", "[1|2] [target]"},
    {"bfarm",        &cmd_bakufarm,     KOTO_LEVEL_OWNER, "[ru] Алиас для .bakufarm [en] Alias for .bakufarm", "[1|2] [target]"},
    {"bakubuffs",    &cmd_bakubuffs,    KOTO_LEVEL_OWNER, "[ru] Асинхронно отключить зелёные баффы (🟢 ON) на всех аккаунтах [en] Async disable green buffs on all accounts", "[1|2]"},
    {"bbuffs",       &cmd_bakubuffs,    KOTO_LEVEL_OWNER, "[ru] Алиас для .bakubuffs [en] Alias for .bakubuffs", "[1|2]"},
    {"stopbakufarm", &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Остановить автофарм BakuFarm [en] Stop BakuFarm", nullptr},
    {"bakufarmstop", &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Алиас для .stopbakufarm [en] Alias for .stopbakufarm", nullptr},
    {"bfarmstop",    &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Алиас для .stopbakufarm [en] Alias for .stopbakufarm", nullptr},
    {"bakufarmstat", &cmd_bakufarmstat, KOTO_LEVEL_OWNER, "[ru] Показать статус, балансы и лог BakuFarm [en] Show BakuFarm status and log", nullptr},
    {"bfarmstat",    &cmd_bakufarmstat, KOTO_LEVEL_OWNER, "[ru] Алиас для .bakufarmstat [en] Alias for .bakufarmstat", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] BakuFarm — полностью асинхронный автофарм Mafia Baku Black 1 & 2 на таймерах хоста (не блокирует остальные команды юзербота!). [en] BakuFarm — fully async non-blocking Mafia Baku Black 1 & 2 twin auto-farm on host timers.",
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
    "https://github.com/AresUser1/KoteModules/blob/main/src/bakufarm.cpp"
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
