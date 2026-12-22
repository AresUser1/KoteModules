// botcleaner.cpp — Deletes messages from guest and inline bots in groups (C++ ABI 3).
// Ported from @pixelazer_modules BotCleaner.py to KoteLoader C++ ABI 3.
// Commands: .guestbotcleaner, .inlinebotcleaner, .botcleaner

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_tl_builders.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* KV_KEY = "botcleaner_cfg_v1";

struct Config {
    bool guest_enabled = false;
    bool inline_enabled = false;
    std::set<long long> watched_chats;
    std::set<long long> whitelist_bots;
    int deleted_count = 0;
};

struct PeerCacheEntry {
    bool is_bot = false;
    std::string username;
    std::time_t ts = 0;
};

struct MemberCacheEntry {
    bool is_member = true;
    std::time_t ts = 0;
};

static std::mutex g_mu;
static Config g_cfg;
static bool g_loaded = false;
static std::unordered_map<long long, PeerCacheEntry> g_peer_cache;
static std::unordered_map<std::string, MemberCacheEntry> g_member_cache;

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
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

static void load_cfg(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_loaded || !api->db_get) return;
    g_loaded = true;
    char buf[8192] = {0};
    int n = api->db_get(ctx, KV_KEY, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    try {
        Json j = Json::parse(std::string(buf, static_cast<size_t>(n)));
        g_cfg.guest_enabled = j.value("guest_enabled", false);
        g_cfg.inline_enabled = j.value("inline_enabled", false);
        g_cfg.deleted_count = j.value("deleted_count", 0);
        g_cfg.watched_chats.clear();
        if (j.contains("watched_chats") && j["watched_chats"].is_array()) {
            for (const auto& v : j["watched_chats"]) {
                if (v.is_number_integer()) g_cfg.watched_chats.insert(v.get<long long>());
            }
        }
        g_cfg.whitelist_bots.clear();
        if (j.contains("whitelist_bots") && j["whitelist_bots"].is_array()) {
            for (const auto& v : j["whitelist_bots"]) {
                if (v.is_number_integer()) g_cfg.whitelist_bots.insert(v.get<long long>());
            }
        }
    } catch (...) {}
}

static void save_cfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->db_set) return;
    Json j;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        j["guest_enabled"] = g_cfg.guest_enabled;
        j["inline_enabled"] = g_cfg.inline_enabled;
        j["deleted_count"] = g_cfg.deleted_count;
        j["watched_chats"] = std::vector<long long>(g_cfg.watched_chats.begin(), g_cfg.watched_chats.end());
        j["whitelist_bots"] = std::vector<long long>(g_cfg.whitelist_bots.begin(), g_cfg.whitelist_bots.end());
    }
    std::string dump = j.dump();
    api->db_set(ctx, KV_KEY, dump.c_str());
}

static bool check_is_bot(koto_ctx* ctx, const koto_api* api, long long uid, std::string& username) {
    std::time_t now = std::time(nullptr);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_peer_cache.find(uid);
        if (it != g_peer_cache.end() && (now - it->second.ts) < 600) {
            username = it->second.username;
            return it->second.is_bot;
        }
    }
    std::string raw = koto::services::call(ctx, api, "telegram.peer.v1", "{\"chat_id\":" + std::to_string(uid) + "}");
    bool is_bot = false;
    std::string uname;
    try {
        Json j = Json::parse(raw);
        if (j.value("ok", false)) {
            if (j.contains("peer") && j["peer"].is_object()) {
                is_bot = j["peer"].value("is_bot", false) || j["peer"].value("bot", false);
                uname = j["peer"].value("username", "");
            } else {
                is_bot = j.value("is_bot", false) || j.value("bot", false);
                uname = j.value("username", "");
            }
        }
    } catch (...) {}
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_peer_cache.size() > 512) g_peer_cache.clear();
        g_peer_cache[uid] = {is_bot, uname, now};
    }
    username = uname;
    return is_bot;
}

static bool check_is_member(koto_ctx* ctx, const koto_api* api, long long chat_id, long long uid) {
    std::string key = std::to_string(chat_id) + ":" + std::to_string(uid);
    std::time_t now = std::time(nullptr);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_member_cache.find(key);
        if (it != g_member_cache.end() && (now - it->second.ts) < 300) {
            return it->second.is_member;
        }
    }
    bool member = true;
    Json res = koto::tl::invoke(ctx, api, "channels.getParticipant", {
        {"channel", chat_id},
        {"participant", koto::tl::peer(uid)}
    });
    if (!res.value("ok", false)) {
        std::string err = res.value("error", "");
        if (err.find("USER_NOT_PARTICIPANT") != std::string::npos) {
            member = false;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_member_cache.size() > 512) g_member_cache.clear();
        g_member_cache[key] = {member, now};
    }
    return member;
}

static void cmd_guest(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en_now = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cfg.guest_enabled = !g_cfg.guest_enabled;
        en_now = g_cfg.guest_enabled;
    }
    save_cfg(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (en_now) {
        reply_html(ctx, api, en ? "✅ <b>GuestBotCleaner enabled.</b>" : "✅ <b>GuestBotCleaner включён.</b>");
    } else {
        reply_html(ctx, api, en ? "❌ <b>GuestBotCleaner disabled.</b>" : "❌ <b>GuestBotCleaner выключен.</b>");
    }
}

static void cmd_inline(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en_now = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cfg.inline_enabled = !g_cfg.inline_enabled;
        en_now = g_cfg.inline_enabled;
    }
    save_cfg(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    if (en_now) {
        reply_html(ctx, api, en ? "✅ <b>InlineBotCleaner enabled.</b>" : "✅ <b>InlineBotCleaner включён.</b>");
    } else {
        reply_html(ctx, api, en ? "❌ <b>InlineBotCleaner disabled.</b>" : "❌ <b>InlineBotCleaner выключен.</b>");
    }
}

static void cmd_status(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw = api->cmd_args ? koto_utils::trim(api->cmd_args(ctx)) : "";
    auto parts = split_ws_str(raw);

    if (!parts.empty()) {
        std::string sub = to_lower_ascii(parts[0]);
        if (sub == "chat") {
            long long cid = api->chat_id ? api->chat_id(ctx) : 0;
            bool added = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_cfg.watched_chats.count(cid)) g_cfg.watched_chats.erase(cid);
                else { g_cfg.watched_chats.insert(cid); added = true; }
            }
            save_cfg(ctx, api);
            if (en) {
                reply_html(ctx, api, added
                    ? "✅ Chat <code>" + std::to_string(cid) + "</code> added to the watch list."
                    : "🗑 Chat <code>" + std::to_string(cid) + "</code> removed from the watch list.");
            } else {
                reply_html(ctx, api, added
                    ? "✅ Чат <code>" + std::to_string(cid) + "</code> добавлен в список отслеживания."
                    : "🗑 Чат <code>" + std::to_string(cid) + "</code> удалён из списка отслеживания.");
            }
            return;
        }
        if ((sub == "wl" || sub == "whitelist") && parts.size() >= 2) {
            long long bid = 0;
            try { bid = std::stoll(parts[1]); } catch (...) { bid = 0; }
            if (bid <= 0) {
                reply_html(ctx, api, en
                    ? "❌ Specify a numeric bot ID: <code>.botcleaner wl 123456789</code>"
                    : "❌ Укажи числовой ID бота: <code>.botcleaner wl 123456789</code>");
                return;
            }
            bool added = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_cfg.whitelist_bots.count(bid)) g_cfg.whitelist_bots.erase(bid);
                else { g_cfg.whitelist_bots.insert(bid); added = true; }
            }
            save_cfg(ctx, api);
            if (en) {
                reply_html(ctx, api, added
                    ? "✅ Bot <code>" + std::to_string(bid) + "</code> added to the whitelist."
                    : "🗑 Bot <code>" + std::to_string(bid) + "</code> removed from the whitelist.");
            } else {
                reply_html(ctx, api, added
                    ? "✅ Бот <code>" + std::to_string(bid) + "</code> добавлен в белый список."
                    : "🗑 Бот <code>" + std::to_string(bid) + "</code> удалён из белого списка.");
            }
            return;
        }
    }

    Config snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        snap = g_cfg;
    }
    std::string out = "🧹 <b>BotCleaner</b>\n\n";
    if (en) {
        out += "• Guest bots: " + std::string(snap.guest_enabled ? "✅ ON" : "❌ OFF") + "\n";
        out += "• Inline bots: " + std::string(snap.inline_enabled ? "✅ ON" : "❌ OFF") + "\n";
        out += "• Filtered chats: <code>" + std::to_string(snap.watched_chats.size()) + "</code>" +
               (snap.watched_chats.empty() ? " (all groups)" : "") + "\n";
        out += "• Whitelisted bots: <code>" + std::to_string(snap.whitelist_bots.size()) + "</code>\n";
        out += "• Deleted messages: <code>" + std::to_string(snap.deleted_count) + "</code>\n\n";
    } else {
        out += "• Гостевые боты: " + std::string(snap.guest_enabled ? "✅ ВКЛ" : "❌ ВЫКЛ") + "\n";
        out += "• Инлайн-боты: " + std::string(snap.inline_enabled ? "✅ ВКЛ" : "❌ ВЫКЛ") + "\n";
        out += "• Чатов в фильтре: <code>" + std::to_string(snap.watched_chats.size()) + "</code>" +
               (snap.watched_chats.empty() ? " (все группы)" : "") + "\n";
        out += "• Белый список ботов: <code>" + std::to_string(snap.whitelist_bots.size()) + "</code>\n";
        out += "• Удалено сообщений: <code>" + std::to_string(snap.deleted_count) + "</code>\n\n";
    }
    out += "⚙️ <code>.guestbotcleaner</code> | <code>.inlinebotcleaner</code>\n";
    out += "⚙️ <code>.botcleaner chat</code> | <code>.botcleaner wl &lt;id&gt;</code>";
    reply_html(ctx, api, out);
}

static int on_message_cb(koto_ctx* ctx, const koto_api* api) {
    load_cfg(ctx, api);
    bool guest_on = false, inline_on = false;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (cid >= 0) return 0; // only groups/supergroups

    {
        std::lock_guard<std::mutex> lk(g_mu);
        guest_on = g_cfg.guest_enabled;
        inline_on = g_cfg.inline_enabled;
        if (!guest_on && !inline_on) return 0;
        if (!g_cfg.watched_chats.empty() && !g_cfg.watched_chats.count(cid)) return 0;
    }

    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (mid <= 0) return 0;
    if (api->is_outgoing && api->is_outgoing(ctx)) return 0;

    long long bot_id = 0;

    if (inline_on) {
        std::string mraw = koto::services::msg_meta(ctx, api);
        try {
            Json mj = Json::parse(mraw);
            long long via = mj.value("via_bot_id", 0LL);
            if (via > 0) bot_id = via;
        } catch (...) {}
        if (bot_id == 0) {
            std::string graw = koto::services::messages_get(ctx, api, cid, {static_cast<int>(mid)});
            try {
                Json gj = Json::parse(graw);
                if (gj.contains("messages") && gj["messages"].is_array() && !gj["messages"].empty()) {
                    long long via = gj["messages"][0].value("via_bot_id", 0LL);
                    if (via > 0) bot_id = via;
                }
            } catch (...) {}
        }
    }

    if (bot_id == 0 && guest_on) {
        long long sid = api->sender_id ? api->sender_id(ctx) : 0;
        if (sid > 0) {
            std::string uname;
            if (check_is_bot(ctx, api, sid, uname)) {
                if (!check_is_member(ctx, api, cid, sid)) {
                    bot_id = sid;
                }
            }
        }
    }

    if (bot_id <= 0) return 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_cfg.whitelist_bots.count(bot_id)) return 0;
    }

    std::string del_res = koto::services::messages_delete(ctx, api, cid, {static_cast<int>(mid)}, true);
    try {
        Json dj = Json::parse(del_res);
        if (dj.value("ok", false)) {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_cfg.deleted_count++;
            }
            save_cfg(ctx, api);
        }
    } catch (...) {}
    return 0;
}
} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    static const koto_command CMDS[] = {
        {"guestbotcleaner", &cmd_guest, KOTO_LEVEL_OWNER, "[ru] Вкл/выкл удаление сообщений гостевых ботов. [en] Toggle guest bot deletion.", nullptr},
        {"inlinebotcleaner", &cmd_inline, KOTO_LEVEL_OWNER, "[ru] Вкл/выкл удаление сообщений инлайн-ботов. [en] Toggle inline bot deletion.", nullptr},
        {"botcleaner", &cmd_status, KOTO_LEVEL_OWNER, "[ru] Статус и настройки BotCleaner. [en] BotCleaner status and settings.", "[chat|wl <id>]"},
    };
    static const koto_module MOD = {
        KOTO_MODULE_ABI, "botcleaner",
        "[ru] Автоудаление сообщений от гостевых и инлайн-ботов в группах (by @pixelazer_modules). [en] Deletes messages from guest and inline bots in groups (by @pixelazer_modules).",
        "1.0.1", 121, 0,
        CMDS, 3,
        &on_message_cb, KOTO_WATCH_INCOMING,
        nullptr, nullptr, 0, nullptr
    };
    return &MOD;
}
