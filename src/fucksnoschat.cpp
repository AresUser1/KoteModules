// fucksnoschat.cpp — Защита чатов от сноса (массовых банов/киков и бот-рейдов) (C++ ABI 3).
// Переписанный и исправленный порт FuckSnosChat v4.3.3 для KoteLoader (Host 121+).
// Команды: .fucks, .fuckslimit, .fucksdecay, .fucksstats, .fucksreset, .fuckschats, .fucksunban

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_tl_builders.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* VERSION = "5.0.1";
constexpr const char* KV_KEY  = "fucksnoschat_cfg_v5";

struct ChatLimitCfg {
    int ban_limit = 0;   // 0 = использовать глобальный
    int decay_hours = 0; // 0 = использовать глобальный
};

struct StrikeEntry {
    int count = 0;
    long long last_ts = 0;
};

struct State {
    bool enabled = false;
    int ban_limit = 3;
    int decay_hours = 12;
    std::map<long long, ChatLimitCfg> chat_limits; // ключ = norm_chat_id (-100...)
    std::map<long long, std::map<long long, StrikeEntry>> history; // uid -> (cid -> StrikeEntry)
    std::set<long long> owner_chats; // norm_chat_id (-100...)
};

struct PendingCmd {
    long long admin_id = 0;
    long long ts = 0;
};

static std::mutex g_mu;
static State g_st;
static bool g_loaded = false;
static long long g_owner_refreshed_ts = 0;

// Runtime caches
static std::unordered_map<long long, PendingCmd> g_pending; // cid -> PendingCmd
static std::unordered_map<std::string, std::deque<long long>> g_bot_burst; // "cid:bot_id" -> timestamps
static std::unordered_map<std::string, long long> g_dedup_kick; // "cid:target_uid" -> ts
static std::unordered_map<long long, std::pair<bool, long long>> g_bot_cache; // uid -> (is_bot, ts)

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string utf8_lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back((c >= 'A' && c <= 'Z') ? char(c + 32) : char(c));
            ++i;
        } else if (i + 1 < n && c == 0xD0) {
            unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
            if (c2 >= 0x90 && c2 <= 0x9F) { out.push_back(char(0xD0)); out.push_back(char(c2 + 0x20)); }
            else if (c2 >= 0xA0 && c2 <= 0xAF) { out.push_back(char(0xD1)); out.push_back(char(c2 - 0x20)); }
            else if (c2 == 0x81) { out.push_back(char(0xD1)); out.push_back(char(0x91)); }
            else { out.push_back(char(c)); out.push_back(char(c2)); }
            i += 2;
        } else {
            out.push_back(char(c));
            ++i;
        }
    }
    return out;
}

static std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out.push_back(c);
    }
    return out;
}

// Единая нормализация ID супергруппы: всегда -100<bare_id> для каналов/супергрупп
static long long norm_channel_id(long long id) {
    if (id == 0) return 0;
    if (id <= -1000000000000LL) return id;
    if (id > 0) return -1000000000000LL - id;
    return id; // базовая группа (-chat_id)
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
    if (api->c_reset && api->c_text) {
        api->c_reset(ctx);
        api->c_text(ctx, html.c_str());
        if (api->is_outgoing && api->is_outgoing(ctx) && api->c_edit) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        else if (api->c_reply) api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
    }
}

static void send_alert(koto_ctx* ctx, const koto_api* api, long long cid, const std::string& html) {
    Json req = {{"chat_id", cid}, {"text", html}, {"parse_mode", "html"}};
    koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
}

static int cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def_val) {
    if (!api->cfg_get) return def_val;
    char buf[32] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def_val;
    int v = std::atoi(buf);
    return v > 0 ? v : def_val;
}

static void load_state(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_loaded || !api->db_get) return;
    g_loaded = true;
    char buf[65536] = {0};
    int n = api->db_get(ctx, KV_KEY, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    try {
        Json j = Json::parse(std::string(buf, static_cast<size_t>(n)));
        g_st.enabled = j.value("enabled", false);
        g_st.ban_limit = std::max(1, j.value("ban_limit", 3));
        g_st.decay_hours = std::max(1, j.value("decay_hours", 12));
        g_st.owner_chats.clear();
        if (j.contains("owner_chats") && j["owner_chats"].is_array()) {
            for (const auto& v : j["owner_chats"]) {
                if (v.is_number_integer()) g_st.owner_chats.insert(norm_channel_id(v.get<long long>()));
            }
        }
        g_st.chat_limits.clear();
        if (j.contains("chat_limits") && j["chat_limits"].is_object()) {
            for (auto it = j["chat_limits"].begin(); it != j["chat_limits"].end(); ++it) {
                long long cid = norm_channel_id(std::strtoll(it.key().c_str(), nullptr, 10));
                if (cid != 0 && it.value().is_object()) {
                    ChatLimitCfg c;
                    c.ban_limit = it.value().value("ban_limit", 0);
                    c.decay_hours = it.value().value("decay_hours", 0);
                    g_st.chat_limits[cid] = c;
                }
            }
        }
        g_st.history.clear();
        if (j.contains("history") && j["history"].is_object()) {
            for (auto uit = j["history"].begin(); uit != j["history"].end(); ++uit) {
                long long uid = std::strtoll(uit.key().c_str(), nullptr, 10);
                if (uid <= 0 || !uit.value().is_object()) continue;
                for (auto cit = uit.value().begin(); cit != uit.value().end(); ++cit) {
                    long long cid = norm_channel_id(std::strtoll(cit.key().c_str(), nullptr, 10));
                    if (cid != 0 && cit.value().is_object()) {
                        StrikeEntry e;
                        e.count = cit.value().value("count", 0);
                        e.last_ts = cit.value().value("last_ts", 0LL);
                        if (e.count > 0) g_st.history[uid][cid] = e;
                    }
                }
            }
        }
    } catch (...) {}
}

static void save_state(koto_ctx* ctx, const koto_api* api) {
    if (!api->db_set) return;
    Json j;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        j["enabled"] = g_st.enabled;
        j["ban_limit"] = g_st.ban_limit;
        j["decay_hours"] = g_st.decay_hours;
        j["owner_chats"] = Json::array();
        for (long long cid : g_st.owner_chats) j["owner_chats"].push_back(cid);
        j["chat_limits"] = Json::object();
        for (const auto& [cid, cl] : g_st.chat_limits) {
            j["chat_limits"][std::to_string(cid)] = {
                {"ban_limit", cl.ban_limit}, {"decay_hours", cl.decay_hours}
            };
        }
        j["history"] = Json::object();
        for (const auto& [uid, cmap] : g_st.history) {
            Json cj = Json::object();
            for (const auto& [cid, se] : cmap) {
                if (se.count > 0) cj[std::to_string(cid)] = {{"count", se.count}, {"last_ts", se.last_ts}};
            }
            if (!cj.empty()) j["history"][std::to_string(uid)] = std::move(cj);
        }
    }
    std::string dump = j.dump();
    api->db_set(ctx, KV_KEY, dump.c_str());
}

static int effective_limit_locked(long long cid) {
    auto it = g_st.chat_limits.find(cid);
    if (it != g_st.chat_limits.end() && it->second.ban_limit > 0) return it->second.ban_limit;
    return std::max(1, g_st.ban_limit);
}

static int effective_decay_locked(long long cid) {
    auto it = g_st.chat_limits.find(cid);
    if (it != g_st.chat_limits.end() && it->second.decay_hours > 0) return it->second.decay_hours;
    return std::max(1, g_st.decay_hours);
}

static void cleanup_history_locked() {
    long long now = static_cast<long long>(std::time(nullptr));
    for (auto uit = g_st.history.begin(); uit != g_st.history.end(); ) {
        auto& cmap = uit->second;
        for (auto cit = cmap.begin(); cit != cmap.end(); ) {
            long long decay_sec = static_cast<long long>(effective_decay_locked(cit->first)) * 3600LL;
            if (decay_sec <= 0) decay_sec = 3600LL;
            long long elapsed = now - cit->second.last_ts;
            if (elapsed >= decay_sec && cit->second.last_ts > 0) {
                long long periods = elapsed / decay_sec;
                cit->second.count = std::max(0, static_cast<int>(cit->second.count - periods));
                cit->second.last_ts += periods * decay_sec;
            }
            if (cit->second.count <= 0) cit = cmap.erase(cit);
            else ++cit;
        }
        if (cmap.empty()) uit = g_st.history.erase(uit);
        else ++uit;
    }
}

// ── Сканирование чатов владельца (0 лишних RPC через creator в telegram.dialogs.v1, фоллбэк на getParticipant) ──
static std::vector<std::pair<long long, std::string>> refresh_owner_chats(koto_ctx* ctx, const koto_api* api, bool force) {
    long long now = static_cast<long long>(std::time(nullptr));
    if (!force) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (now - g_owner_refreshed_ts < 300 && !g_st.owner_chats.empty()) {
            std::vector<std::pair<long long, std::string>> res;
            for (long long id : g_st.owner_chats) res.push_back({id, std::to_string(id)});
            return res;
        }
    }

    long long me = api->get_me ? api->get_me(ctx) : 0;
    std::set<long long> found_ids;
    std::vector<std::pair<long long, std::string>> found_list;

    Json req = {{"limit", 200}, {"exclude_pinned", false}};
    std::string raw = koto::services::call(ctx, api, "telegram.dialogs.v1", req.dump());
    try {
        Json resp = Json::parse(raw);
        if (resp.value("ok", false) && resp.contains("dialogs") && resp["dialogs"].is_array()) {
            for (const auto& d : resp["dialogs"]) {
                if (!d.is_object() || d.value("is_user", false)) continue;
                if (!d.contains("peer") || !d["peer"].is_object()) continue;
                const auto& p = d["peer"];
                std::string ptype = p.value("type", "");
                long long cid = p.value("id", 0LL);
                if (ptype == "channel" && cid > 0) cid = norm_channel_id(cid);
                else if (ptype == "chat" && cid > 0) cid = -cid;
                else continue;

                std::string title = d.value("title", std::to_string(cid));
                if (d.contains("creator") && d["creator"].is_boolean()) {
                    if (d["creator"].get<bool>()) {
                        found_ids.insert(cid);
                        found_list.push_back({cid, title});
                    }
                } else if (ptype == "channel" && me > 0) {
                    // Фоллбэк для хостов <= v0.4.30 (до добавления поля creator в telegram.dialogs.v1)
                    Json pr = koto::tl::invoke(ctx, api, "channels.getParticipant", {
                        {"channel", cid}, {"participant", koto::tl::peer(me)}
                    });
                    if (pr.value("ok", false) && pr.contains("result") && pr["result"].contains("participant")) {
                        std::string pt = pr["result"]["participant"].value("_", "");
                        if (pt == "channelParticipantCreator") {
                            found_ids.insert(cid);
                            found_list.push_back({cid, title});
                        }
                    }
                }
            }
        }
    } catch (...) {}

    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_st.owner_chats = found_ids;
        g_owner_refreshed_ts = now;
    }
    save_state(ctx, api);
    return found_list;
}

static bool is_owner_chat(koto_ctx* ctx, const koto_api* api, long long cid) {
    cid = norm_channel_id(cid);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_st.owner_chats.count(cid) > 0) return true;
    }
    if (cid > -1000000000000LL) return false;
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (me <= 0) return false;
    Json pr = koto::tl::invoke(ctx, api, "channels.getParticipant", {
        {"channel", cid}, {"participant", koto::tl::peer(me)}
    });
    if (pr.value("ok", false) && pr.contains("result") && pr["result"].contains("participant")) {
        if (pr["result"]["participant"].value("_", "") == "channelParticipantCreator") {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_st.owner_chats.insert(cid);
            }
            save_state(ctx, api);
            return true;
        }
    }
    return false;
}

static bool is_user_bot(koto_ctx* ctx, const koto_api* api, long long uid) {
    long long now = static_cast<long long>(std::time(nullptr));
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_bot_cache.find(uid);
        if (it != g_bot_cache.end() && (now - it->second.second) < 600) return it->second.first;
    }
    bool bot = false;
    if (api->user_full_json) {
        char buf[4096] = {0};
        int n = api->user_full_json(ctx, uid, buf, sizeof(buf) - 1);
        if (n > 0) {
            try {
                Json j = Json::parse(std::string(buf, static_cast<size_t>(n)));
                bot = j.value("is_bot", false) || j.value("bot", false);
            } catch (...) {}
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_bot_cache.size() > 512) g_bot_cache.clear();
        g_bot_cache[uid] = {bot, now};
    }
    return bot;
}

static bool is_chat_admin(koto_ctx* ctx, const koto_api* api, long long cid, long long uid) {
    if (cid > -1000000000000LL || uid <= 0) return false;
    Json pr = koto::tl::invoke(ctx, api, "channels.getParticipant", {
        {"channel", cid}, {"participant", koto::tl::peer(uid)}
    });
    if (pr.value("ok", false) && pr.contains("result") && pr["result"].contains("participant")) {
        std::string t = pr["result"]["participant"].value("_", "");
        return t == "channelParticipantAdmin";
    }
    return false;
}

static long long get_bot_promoter(koto_ctx* ctx, const koto_api* api, long long cid, long long bot_id) {
    // 1. Напрямую из channels.getParticipant -> promoted_by
    Json pr = koto::tl::invoke(ctx, api, "channels.getParticipant", {
        {"channel", cid}, {"participant", koto::tl::peer(bot_id)}
    });
    if (pr.value("ok", false) && pr.contains("result") && pr["result"].contains("participant")) {
        const auto& p = pr["result"]["participant"];
        if (p.value("_", "") == "channelParticipantAdmin") {
            long long pb = p.value("promoted_by", 0LL);
            if (pb > 0) return pb;
        }
    }
    // 2. Исправленный фоллбэк: ищем в admin log событие promote, где new_participant.user_id == bot_id
    Json lr = koto::tl::invoke(ctx, api, "channels.getAdminLog", {
        {"channel", cid},
        {"q", ""},
        {"max_id", 0},
        {"min_id", 0},
        {"limit", 50},
        {"events_filter", {{"_", "channelAdminLogEventsFilter"}, {"promote", true}}}
    });
    if (lr.value("ok", false) && lr.contains("result") && lr["result"].contains("events") && lr["result"]["events"].is_array()) {
        for (const auto& ev : lr["result"]["events"]) {
            if (!ev.contains("action") || !ev["action"].is_object()) continue;
            const auto& act = ev["action"];
            if (act.contains("new_participant") && act["new_participant"].is_object()) {
                long long target = act["new_participant"].value("user_id", 0LL);
                if (target == bot_id) {
                    long long promoter = ev.value("user_id", 0LL);
                    if (promoter > 0 && promoter != bot_id) return promoter;
                }
            }
        }
    }
    return 0;
}

static bool demote_admin(koto_ctx* ctx, const koto_api* api, long long cid, long long uid) {
    Json res = koto::tl::invoke(ctx, api, "channels.editAdmin", {
        {"channel", cid},
        {"user_id", uid},
        {"admin_rights", {{"_", "chatAdminRights"}}},
        {"rank", ""}
    });
    return res.value("ok", false);
}

static std::string user_label(koto_ctx* ctx, const koto_api* api, long long uid) {
    char buf[256] = {0};
    if (api->user_username && api->user_username(ctx, uid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        std::string u = trim(buf);
        if (!u.empty()) return (u[0] == '@' ? u : "@" + u);
    }
    if (api->user_name && api->user_name(ctx, uid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return html_escape(trim(buf));
    }
    return "id" + std::to_string(uid);
}

static void add_strike(koto_ctx* ctx, const koto_api* api, long long cid, long long admin_id, const std::string& reason) {
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (admin_id <= 0 || admin_id == me) return; // Никогда не штрафуем владельца!

    int count = 0;
    int limit = 3;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cleanup_history_locked();
        auto& se = g_st.history[admin_id][cid];
        se.count++;
        se.last_ts = static_cast<long long>(std::time(nullptr));
        count = se.count;
        limit = effective_limit_locked(cid);
    }
    save_state(ctx, api);

    if (count >= limit) {
        if (demote_admin(ctx, api, cid, admin_id)) {
            // Сбрасываем страйки в этом чате после демоута (если владелец вернёт админа позже)
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto uit = g_st.history.find(admin_id);
                if (uit != g_st.history.end()) {
                    uit->second.erase(cid);
                    if (uit->second.empty()) g_st.history.erase(uit);
                }
            }
            save_state(ctx, api);
            bool bot = is_user_bot(ctx, api, admin_id);
            const bool en = koto_is_lang_en(ctx, api) != 0;
            std::string msg = "⚠️ " + std::string(bot ? (en ? "🤖 Bot " : "🤖 Бот ") : "👤 ") + user_label(ctx, api, admin_id)
                + (en ? " has been demoted from admin.\nStrikes in this chat: <code>"
                      : " лишён прав администратора.\nСтрайков в этом чате: <code>")
                + std::to_string(count) + "/" + std::to_string(limit) + "</code>";
            if (!reason.empty()) msg += (en ? "\nReason: " : "\nПричина: ") + html_escape(reason);
            send_alert(ctx, api, cid, msg);
        }
    }
}

static void handle_kick(koto_ctx* ctx, const koto_api* api, long long cid, long long actor_id, long long target_uid) {
    cid = norm_channel_id(cid);
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (actor_id <= 0 || actor_id == me) return; // Владельца не трогаем

    // Дедупликация: один и тот же кик (cid + target_uid) не засчитываем дважды в течение 10с
    long long now = static_cast<long long>(std::time(nullptr));
    if (target_uid > 0) {
        std::string dk = std::to_string(cid) + ":" + std::to_string(target_uid);
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_dedup_kick.size() > 512) g_dedup_kick.clear();
        auto it = g_dedup_kick.find(dk);
        if (it != g_dedup_kick.end() && (now - it->second) <= 10) return;
        g_dedup_kick[dk] = now;
    }

    const bool en = koto_is_lang_en(ctx, api) != 0;

    if (is_user_bot(ctx, api, actor_id)) {
        int burst_window = cfg_int(ctx, api, "bot_burst_window", 30);
        int burst_limit  = cfg_int(ctx, api, "bot_burst_limit", 3);
        int cmd_window   = cfg_int(ctx, api, "bot_cmd_window", 20);

        int burst_count = 0;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto& dq = g_bot_burst[std::to_string(cid) + ":" + std::to_string(actor_id)];
            while (!dq.empty() && (now - dq.front()) >= burst_window) dq.pop_front();
            dq.push_back(now);
            burst_count = static_cast<int>(dq.size());
        }

        long long promoter_id = get_bot_promoter(ctx, api, cid, actor_id);
        bool owner_bot = (promoter_id > 0 && promoter_id == me);

        PendingCmd pend{};
        bool has_pending = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_pending.find(cid);
            if (it != g_pending.end() && (now - it->second.ts) <= cmd_window) {
                pend = it->second;
                has_pending = true;
            }
        }

        if (burst_count >= burst_limit) {
            // Бот-рейд (пачка банов за короткое окно) — снимаем ЛЮБОГО бота (даже если ставил владелец!)
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_bot_burst[std::to_string(cid) + ":" + std::to_string(actor_id)].clear();
            }
            if (demote_admin(ctx, api, cid, actor_id)) {
                send_alert(ctx, api, cid,
                    en ? ("🚨 Bot " + user_label(ctx, api, actor_id) + " has been demoted.\nReason: bot raid (" +
                          std::to_string(burst_count) + " bans in " + std::to_string(burst_window) + " sec).")
                       : ("🚨 Бот " + user_label(ctx, api, actor_id) + " снят с должности.\nПричина: бот-рейд (" +
                          std::to_string(burst_count) + " банов за " + std::to_string(burst_window) + " сек)."));
            }
            if (promoter_id > 0 && promoter_id != me) {
                add_strike(ctx, api, cid, promoter_id,
                    (en ? "bot raid via " : "бот-рейд через ") + user_label(ctx, api, actor_id));
            }
        } else if (!has_pending) {
            // Если бота поставил владелец — на одиночный кик без команды не трогаем (нормальная модерация Iris/Rose и т.д.)
            if (owner_bot) return;
            // Сторонний бот кикнул без команды -> снимаем бота + страйк промоутеру
            if (demote_admin(ctx, api, cid, actor_id)) {
                send_alert(ctx, api, cid,
                    en ? ("🚨 Bot " + user_label(ctx, api, actor_id) + " has been demoted.\nReason: kick without an admin command.")
                       : ("🚨 Бот " + user_label(ctx, api, actor_id) + " снят с должности.\nПричина: кик без команды от администратора."));
            }
            if (promoter_id > 0 && promoter_id != me) {
                add_strike(ctx, api, cid, promoter_id,
                    en ? ("bot " + user_label(ctx, api, actor_id) + " kicked without a command")
                       : ("бот " + user_label(ctx, api, actor_id) + " кикнул без команды"));
            }
        } else {
            // Одиночный /ban через бота по команде админа -> страйк человеку (если это не владелец)
            if (pend.admin_id > 0 && pend.admin_id != me) {
                add_strike(ctx, api, cid, pend.admin_id, en ? "ban via bot" : "бан через бота");
            }
        }
    } else {
        // Человек-админ кикнул напрямую
        if (!is_chat_admin(ctx, api, cid, actor_id)) return;
        add_strike(ctx, api, cid, actor_id, en ? "member kick/ban" : "кик/бан участника");
    }
}

// Только реальные команды бана/кика (без unban/unmute/mute/warn — защита от подмены pending!)
static bool matches_ban_cmd(const std::string& raw) {
    std::string t = utf8_lower(trim(raw));
    if (t.empty()) return false;
    static const char* PREF_CMDS[] = {
        "!ban", "/ban", ".ban", "!kick", "/kick", ".kick",
        "!sban", "/sban", ".sban", "!skick", "/skick", ".skick",
        "!tban", "/tban", ".tban",
        "!бан", "/бан", ".бан", "!кик", "/кик", ".кик",
        "!забанить", "/забанить", ".забанить", "!кикнуть", "/кикнуть", ".кикнуть",
        "бан", "кик"
    };
    for (const char* p : PREF_CMDS) {
        size_t len = std::strlen(p);
        if (t.size() >= len && t.compare(0, len, p) == 0) {
            if (t.size() == len || t[len] == ' ' || t[len] == '\n' || t[len] == '@') return true;
        }
    }
    return false;
}

// ── Unified watcher (Incoming + Outgoing + Raw UpdateChannelParticipant) ─────
static int on_watch(koto_ctx* ctx, const koto_api* api) {
    load_state(ctx, api);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_st.enabled) return 0;
    }

    // 1. Проверяем сырое событие UpdateChannelParticipant через koto.msg_meta.v1 (если host поддерживает)
    if (api->host_call_json) {
        char mbuf[8192] = {0};
        int mn = api->host_call_json(ctx, "koto.msg_meta.v1", "{}", mbuf, sizeof(mbuf) - 1);
        if (mn > 0) {
            try {
                Json meta = Json::parse(std::string(mbuf, static_cast<size_t>(mn)));
                if (meta.contains("raw_update") && meta["raw_update"].is_object()) {
                    const auto& ru = meta["raw_update"];
                    if (ru.value("_", "") == "updateChannelParticipant") {
                        long long ch_id = norm_channel_id(ru.value("channel_id", 0LL));
                        long long actor_id = ru.value("actor_id", 0LL);
                        long long target_uid = ru.value("user_id", 0LL);
                        if (ch_id != 0 && ru.contains("new_participant") && ru["new_participant"].is_object()) {
                            const auto& np = ru["new_participant"];
                            if (np.value("_", "") == "channelParticipantBanned" &&
                                np.contains("banned_rights") && np["banned_rights"].is_object() &&
                                np["banned_rights"].value("view_messages", false)) {
                                // Проверяем prev_participant: не даём ложный страйк за правку уже забаненного
                                bool was_already_banned = false;
                                if (ru.contains("prev_participant") && ru["prev_participant"].is_object()) {
                                    const auto& pp = ru["prev_participant"];
                                    if (pp.value("_", "") == "channelParticipantBanned" &&
                                        pp.contains("banned_rights") && pp["banned_rights"].is_object() &&
                                        pp["banned_rights"].value("view_messages", false)) {
                                        was_already_banned = true;
                                    }
                                }
                                if (!was_already_banned && is_owner_chat(ctx, api, ch_id)) {
                                    handle_kick(ctx, api, ch_id, actor_id, target_uid);
                                }
                            }
                        }
                        return 0;
                    }
                }
            } catch (...) {}
        }
    }

    // 2. Трекинг команд бана в чатах владельца (для привязки /ban -> бот)
    long long cid = api->chat_id ? norm_channel_id(api->chat_id(ctx)) : 0;
    if (cid >= 0) return 0; // только группы/супергруппы
    const char* raw_text = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw_text || !raw_text[0]) return 0;
    if (!matches_ban_cmd(raw_text)) return 0;
    if (!is_owner_chat(ctx, api, cid)) return 0;

    long long sid = api->sender_id ? api->sender_id(ctx) : 0;
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (sid <= 0) return 0;
    if (sid != me && !is_chat_admin(ctx, api, cid, sid)) return 0;

    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_pending[cid] = {sid, static_cast<long long>(std::time(nullptr))};
    }
    return 0;
}

static long long resolve_user_arg(koto_ctx* ctx, const koto_api* api, const std::string& arg) {
    std::string a = trim(arg);
    if (!a.empty() && a[0] == '@') a.erase(a.begin());
    if (a.empty()) return 0;
    char* ep = nullptr;
    long long num = std::strtoll(a.c_str(), &ep, 10);
    if (ep && *ep == '\0' && num != 0) return num;
    if (api->resolve) {
        long long r = api->resolve(ctx, a.c_str());
        if (r != 0) return r;
    }
    return 0;
}

// ── .fucks on/off ─────────────────────────────────────────────────────────────
static void cmd_fucks(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? utf8_lower(trim(api->cmd_args(ctx))) : "";

    if (arg == "on" || arg == "вкл") {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.enabled = true;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? "🔍 <b>Scanning chats where you are the owner...</b>"
                                : "🔍 <b>Сканирую чаты, где ты владелец...</b>");
        auto chats = refresh_owner_chats(ctx, api, true);
        int lim = 3, dec = 12;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            lim = g_st.ban_limit;
            dec = g_st.decay_hours;
        }
        reply_html(ctx, api,
            en ? ("🟢 <b>FuckSnosChat v" + std::string(VERSION) + " enabled.</b>\n\n"
                  "• Monitored owner chats: <code>" + std::to_string(chats.size()) + "</code>\n"
                  "• Global limit: <code>" + std::to_string(lim) + "</code> strikes | Decay: <code>" + std::to_string(dec) + "h</code>")
               : ("🟢 <b>FuckSnosChat v" + std::string(VERSION) + " включён.</b>\n\n"
                  "• Отслеживается чатов (владелец): <code>" + std::to_string(chats.size()) + "</code>\n"
                  "• Глобальный лимит: <code>" + std::to_string(lim) + "</code> страйков | Сброс: <code>" + std::to_string(dec) + "ч</code>"));
        return;
    }
    if (arg == "off" || arg == "выкл") {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.enabled = false;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? "🔴 <b>FuckSnosChat disabled.</b>" : "🔴 <b>FuckSnosChat выключен.</b>");
        return;
    }
    reply_html(ctx, api, en ? "❌ Usage:\n<code>.fucks on</code>\n<code>.fucks off</code>"
                            : "❌ Использование:\n<code>.fucks on</code>\n<code>.fucks off</code>");
}

// ── .fuckslimit <count> [chat_id] ─────────────────────────────────────────────
static void cmd_fuckslimit(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    std::istringstream iss(raw);
    std::string a1, a2;
    iss >> a1 >> a2;
    int count = a1.empty() ? 0 : std::atoi(a1.c_str());
    if (count < 1) {
        reply_html(ctx, api, en ? "❌ Specify a number ≥ 1.\nExamples:\n<code>.fuckslimit 5</code>\n<code>.fuckslimit 10 -100123456789</code>"
                                : "❌ Укажи число ≥ 1.\nПримеры:\n<code>.fuckslimit 5</code>\n<code>.fuckslimit 10 -100123456789</code>");
        return;
    }
    if (!a2.empty()) {
        long long cid = norm_channel_id(std::strtoll(a2.c_str(), nullptr, 10));
        if (cid == 0) { reply_html(ctx, api, en ? "❌ Invalid chat_id." : "❌ Неверный ID чата."); return; }
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.chat_limits[cid].ban_limit = count;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? ("✅ Limit for chat <code>" + std::to_string(cid) + "</code>: <b>" + std::to_string(count) + "</b> strikes.")
                                : ("✅ Лимит для чата <code>" + std::to_string(cid) + "</code>: <b>" + std::to_string(count) + "</b> страйков."));
    } else {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.ban_limit = count;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? ("✅ Global limit: <b>" + std::to_string(count) + "</b> strikes.")
                                : ("✅ Глобальный лимит: <b>" + std::to_string(count) + "</b> страйков."));
    }
}

// ── .fucksdecay <hours> [chat_id] ─────────────────────────────────────────────
static void cmd_fucksdecay(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    std::istringstream iss(raw);
    std::string a1, a2;
    iss >> a1 >> a2;
    int hours = a1.empty() ? 0 : std::atoi(a1.c_str());
    if (hours < 1) {
        reply_html(ctx, api, en ? "❌ Specify hours ≥ 1.\nExamples:\n<code>.fucksdecay 12</code>\n<code>.fucksdecay 24 -100123456789</code>"
                                : "❌ Укажи часы ≥ 1.\nПримеры:\n<code>.fucksdecay 12</code>\n<code>.fucksdecay 24 -100123456789</code>");
        return;
    }
    if (!a2.empty()) {
        long long cid = norm_channel_id(std::strtoll(a2.c_str(), nullptr, 10));
        if (cid == 0) { reply_html(ctx, api, en ? "❌ Invalid chat_id." : "❌ Неверный ID чата."); return; }
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.chat_limits[cid].decay_hours = hours;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? ("✅ Strike decay for chat <code>" + std::to_string(cid) + "</code>: <b>" + std::to_string(hours) + "h</b>.")
                                : ("✅ Сброс страйка для чата <code>" + std::to_string(cid) + "</code>: <b>" + std::to_string(hours) + "ч</b>."));
    } else {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_st.decay_hours = hours;
        }
        save_state(ctx, api);
        reply_html(ctx, api, en ? ("✅ Global strike decay: <b>" + std::to_string(hours) + "h</b>.")
                                : ("✅ Глобальный сброс страйка: <b>" + std::to_string(hours) + "ч</b>."));
    }
}

// ── .fuckschats ───────────────────────────────────────────────────────────────
static void cmd_fuckschats(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    reply_html(ctx, api, en ? "🔍 Scanning chats..." : "🔍 Сканирую чаты...");
    auto chats = refresh_owner_chats(ctx, api, true);
    if (chats.empty()) {
        reply_html(ctx, api, en ? "⚠️ No chats found where you are the owner." : "⚠️ Нет чатов, где ты владелец.");
        return;
    }
    std::string out;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        out = en ? ("👁 <b>Monitoring: " + std::to_string(chats.size()) + " chat(s)</b>\n"
                    "Global: limit <code>" + std::to_string(g_st.ban_limit) +
                    "</code> | decay <code>" + std::to_string(g_st.decay_hours) + "h</code>\n\n")
                 : ("👁 <b>Мониторинг: " + std::to_string(chats.size()) + " чат(ов)</b>\n"
                    "Глобально: лимит <code>" + std::to_string(g_st.ban_limit) +
                    "</code> | сброс <code>" + std::to_string(g_st.decay_hours) + "ч</code>\n\n");
        for (const auto& [cid, title] : chats) {
            out += "• " + html_escape(title) + " (<code>" + std::to_string(cid) + "</code>)";
            auto it = g_st.chat_limits.find(cid);
            if (it != g_st.chat_limits.end() && (it->second.ban_limit > 0 || it->second.decay_hours > 0)) {
                out += " [";
                if (it->second.ban_limit > 0) out += (en ? "limit: " : "лимит: ") + std::to_string(it->second.ban_limit);
                if (it->second.ban_limit > 0 && it->second.decay_hours > 0) out += ", ";
                if (it->second.decay_hours > 0) out += (en ? "decay: " : "сброс: ") + std::to_string(it->second.decay_hours) + (en ? "h" : "ч");
                out += "]";
            }
            out += "\n";
        }
    }
    reply_html(ctx, api, out);
}

// ── .fucksstats [@user | id] ──────────────────────────────────────────────────
static void cmd_fucksstats(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    long long target_uid = 0;
    if (!arg.empty()) {
        target_uid = resolve_user_arg(ctx, api, arg);
        if (target_uid <= 0) {
            reply_html(ctx, api, (en ? "❌ Not found: <code>" : "❌ Не найден: <code>") + html_escape(arg) + "</code>");
            return;
        }
    }

    std::map<long long, std::map<long long, StrikeEntry>> snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cleanup_history_locked();
        snap = g_st.history;
    }
    save_state(ctx, api);

    if (snap.empty()) {
        reply_html(ctx, api, en ? "⚠️ Strike history is empty." : "⚠️ История нарушений пуста.");
        return;
    }

    std::string out = en ? "📊 <b>Strike history (per-chat)</b>\n\n" : "📊 <b>История нарушений (по чатам)</b>\n\n";
    int shown = 0;
    for (const auto& [uid, cmap] : snap) {
        if (target_uid > 0 && uid != target_uid) continue;
        shown++;
        bool bot = is_user_bot(ctx, api, uid);
        out += std::string(bot ? "🤖 " : "👤 ") + "<b>" + user_label(ctx, api, uid) + "</b> (<code>" + std::to_string(uid) + "</code>)\n";
        for (const auto& [cid, se] : cmap) {
            int lim = 3, dec = 12;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                lim = effective_limit_locked(cid);
                dec = effective_decay_locked(cid);
            }
            std::time_t reset_t = static_cast<std::time_t>(se.last_ts + static_cast<long long>(dec) * 3600LL);
            char tbuf[32] = "?";
            std::tm tm_val{};
            if (gmtime_r(&reset_t, &tm_val)) {
                std::strftime(tbuf, sizeof(tbuf), "%d.%m %H:%M UTC", &tm_val);
            }
            out += "  • <code>" + std::to_string(cid) + "</code>: <b>" + std::to_string(se.count) + "/" +
                   std::to_string(lim) + (en ? "</b> | reset: " : "</b> | сброс: ") + std::string(tbuf) + "\n";
        }
        out += "\n";
    }
    if (shown == 0) {
        reply_html(ctx, api, (en ? "⚠️ No strikes recorded for <code>" : "⚠️ Нарушений нет для <code>") + html_escape(arg) + "</code>.");
        return;
    }
    reply_html(ctx, api, out);
}

// ── .fucksreset [@user | id] ──────────────────────────────────────────────────
static void cmd_fucksreset(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    if (!arg.empty()) {
        long long uid = resolve_user_arg(ctx, api, arg);
        if (uid <= 0) { reply_html(ctx, api, (en ? "❌ Not found: <code>" : "❌ Не найден: <code>") + html_escape(arg) + "</code>"); return; }
        bool erased = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            erased = g_st.history.erase(uid) > 0;
        }
        if (erased) {
            save_state(ctx, api);
            reply_html(ctx, api, en ? ("✅ Strike history cleared for <code>" + html_escape(arg) + "</code>.")
                                    : ("✅ История для <code>" + html_escape(arg) + "</code> очищена."));
        } else {
            reply_html(ctx, api, en ? ("⚠️ No records found for <code>" + html_escape(arg) + "</code>.")
                                    : ("⚠️ Записей нет для <code>" + html_escape(arg) + "</code>."));
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_st.history.clear();
    }
    save_state(ctx, api);
    reply_html(ctx, api, en ? "✅ All strike history cleared." : "✅ Вся история нарушений очищена.");
}

// ── .fucksunban @admin [chat_id] (с пагинацией до 1000 событий!) ─────────────
static void cmd_fucksunban(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_state(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    std::istringstream iss(raw);
    std::string a1, a2;
    iss >> a1 >> a2;
    if (a1.empty()) {
        reply_html(ctx, api, en ? "❌ Specify an admin.\nExamples:\n<code>.fucksunban @username</code>\n<code>.fucksunban 123456 -100987654321</code>"
                                : "❌ Укажи админа.\nПримеры:\n<code>.fucksunban @username</code>\n<code>.fucksunban 123456 -100987654321</code>");
        return;
    }
    long long target_admin = resolve_user_arg(ctx, api, a1);
    if (target_admin <= 0) {
        reply_html(ctx, api, (en ? "❌ Not found: <code>" : "❌ Не найден: <code>") + html_escape(a1) + "</code>");
        return;
    }
    long long cid = 0;
    if (!a2.empty()) cid = norm_channel_id(std::strtoll(a2.c_str(), nullptr, 10));
    else cid = api->chat_id ? norm_channel_id(api->chat_id(ctx)) : 0;
    if (cid > -1000000000000LL) {
        reply_html(ctx, api, en ? "❌ Specify a supergroup ID (<code>-100...</code>) or run the command inside a supergroup."
                                : "❌ Укажи ID супергруппы (<code>-100...</code>) или вызови команду в супергруппе.");
        return;
    }

    reply_html(ctx, api, en ? "🔍 Searching for everyone banned by this admin (up to 1000 log events)..."
                            : "🔍 Ищу всех, кого забанил этот администратор (до 1000 событий лога)...");

    std::set<long long> banned_uids;
    long long max_id = 0;
    for (int page = 0; page < 10; ++page) {
        Json lr = koto::tl::invoke(ctx, api, "channels.getAdminLog", {
            {"channel", cid},
            {"q", ""},
            {"max_id", max_id},
            {"min_id", 0},
            {"limit", 100},
            {"events_filter", {{"_", "channelAdminLogEventsFilter"}, {"ban", true}, {"kick", true}}}
        });
        if (!lr.value("ok", false) || !lr.contains("result") || !lr["result"].contains("events") || !lr["result"]["events"].is_array()) {
            break;
        }
        const auto& evs = lr["result"]["events"];
        if (evs.empty()) break;

        long long min_ev_id = 0;
        for (const auto& ev : evs) {
            long long eid = ev.value("id", 0LL);
            if (eid > 0 && (min_ev_id == 0 || eid < min_ev_id)) min_ev_id = eid;
            if (ev.value("user_id", 0LL) != target_admin) continue;
            if (!ev.contains("action") || !ev["action"].is_object()) continue;
            const auto& act = ev["action"];
            if (!act.contains("new_participant") || !act["new_participant"].is_object()) continue;
            const auto& np = act["new_participant"];
            if (np.value("_", "") != "channelParticipantBanned") continue;
            long long buid = np.value("user_id", 0LL);
            if (buid <= 0 && np.contains("peer") && np["peer"].is_object()) {
                buid = np["peer"].value("user_id", 0LL);
            }
            if (buid > 0) banned_uids.insert(buid);
        }
        if (min_ev_id == 0 || min_ev_id == max_id || evs.size() < 100) break;
        max_id = min_ev_id;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    if (banned_uids.empty()) {
        reply_html(ctx, api, en ? "⚠️ No bans by this admin were found in the admin log."
                                : "⚠️ В логах не найдено банов от этого администратора.");
        return;
    }

    reply_html(ctx, api, en ? ("🔓 Unbanning <b>" + std::to_string(banned_uids.size()) + "</b> users...")
                            : ("🔓 Снимаю бан с <b>" + std::to_string(banned_uids.size()) + "</b> пользователей..."));

    int unbanned = 0, failed = 0;
    for (long long uid : banned_uids) {
        Json ur = koto::tl::invoke(ctx, api, "channels.editBanned", {
            {"channel", cid},
            {"participant", koto::tl::peer(uid)},
            {"banned_rights", {{"_", "chatBannedRights"}, {"until_date", 0}}}
        });
        if (ur.value("ok", false)) unbanned++;
        else failed++;
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
    }

    std::string out = (en ? "✅ Unbanned: <b>" : "✅ Разбанено: <b>") + std::to_string(unbanned) + "/" + std::to_string(banned_uids.size()) +
                      (en ? "</b> banned by " : "</b> от ") + user_label(ctx, api, target_admin);
    if (failed > 0) out += (en ? "\n⚠️ Failed: <code>" : "\n⚠️ Не удалось: <code>") + std::to_string(failed) + "</code>";
    out += en ? "\n\nℹ️ <i>Users have been unbanned; an invite is needed for them to rejoin the chat.</i>"
              : "\n\nℹ️ <i>Пользователи разбанены, для возврата в чат нужно приглашение.</i>";
    reply_html(ctx, api, out);
}

static const koto_command COMMANDS[] = {
    {"fucks",      cmd_fucks,      KOTO_LEVEL_OWNER, "[ru] Включить/выключить защиту чатов от сноса [en] Toggle anti-nuke chat protection", "<on|off>"},
    {"fuckslimit", cmd_fuckslimit, KOTO_LEVEL_OWNER, "[ru] Лимит страйков до снятия админа (глобально или для ID чата) [en] Strike limit before demoting an admin (global or per chat_id)", "<count> [chat_id]"},
    {"fucksdecay", cmd_fucksdecay, KOTO_LEVEL_OWNER, "[ru] Время сброса -1 страйка в часах (глобально или для ID чата) [en] Strike decay time in hours (global or per chat_id)", "<hours> [chat_id]"},
    {"fuckschats", cmd_fuckschats, KOTO_LEVEL_OWNER, "[ru] Список отслеживаемых чатов владельца с лимитами [en] List monitored owner chats and limits", nullptr},
    {"fucksstats", cmd_fucksstats, KOTO_LEVEL_OWNER, "[ru] История страйков по чатам [en] Per-chat strike history", "[@user|id]"},
    {"fucksreset", cmd_fucksreset, KOTO_LEVEL_OWNER, "[ru] Сбросить историю страйков [en] Reset strike history", "[@user|id]"},
    {"fucksunban", cmd_fucksunban, KOTO_LEVEL_OWNER, "[ru] Разбанить всех, кого забанил указанный админ (до 1000 событий) [en] Unban all users banned by an admin (up to 1000 log events)", "@admin [chat_id]"},
};

static const koto_setting_field SETTINGS[] = {
    {"bot_burst_limit",  "[ru] Порог банов от бота для детекта бот-рейда [en] Bot raid ban threshold", KOTO_FIELD_INT, "3", nullptr},
    {"bot_burst_window", "[ru] Окно бот-рейда в секундах [en] Bot raid window in seconds", KOTO_FIELD_INT, "30", nullptr},
    {"bot_cmd_window",   "[ru] Окно между /ban и киком бота (сек) [en] Window between /ban and bot kick (sec)", KOTO_FIELD_INT, "20", nullptr},
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "fucksnoschat",
    "[ru] Защита чатов от сноса (массовых банов/киков и бот-рейдов) с индивидуальными лимитами для чатов и .fucksunban. [en] Anti-nuke chat protection against mass bans/kicks and bot raids, with per-chat limits and .fucksunban.",
    VERSION,
    121,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    on_watch,
    KOTO_WATCH_INCOMING | KOTO_WATCH_OUTGOING | KOTO_WATCH_RAW,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/fucksnoschat.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register() {
    return &MODULE;
}
