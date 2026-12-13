#pragma once
#include "module_abi.h"
#include <algorithm>
#include <string>
#include <vector>

// Host 74+ / 110+ / 119+: JSON strings keep future named services independent of ABI layout.
// Declare module.min_host_version=74 (110 for channel/giveaway, 112 for stars/chat, 119 for peer.avatar),
// then discover methods with capabilities().
namespace koto::services {

namespace detail {
inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c >= 0x20) out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}
} // namespace detail

inline bool available(koto_ctx* ctx, const koto_api* api, int min_version = 74) {
    return api && api->host_version && api->host_version(ctx) >= min_version;
}

inline std::string call(koto_ctx* ctx, const koto_api* api, const char* method, const std::string& request = "{}") {
    if (!available(ctx, api, 74) || !api->host_call_json)
        return R"({"schema":1,"ok":false,"error":"host_too_old"})";
    std::vector<char> buffer(4096);
    int size = api->host_call_json(ctx, method, request.c_str(), buffer.data(), static_cast<int>(buffer.size()));
    if (size >= static_cast<int>(buffer.size()) && size <= 1024 * 1024) {
        buffer.resize(static_cast<size_t>(size) + 1);
        size = api->host_call_json(ctx, method, request.c_str(), buffer.data(), static_cast<int>(buffer.size()));
    }
    if (size < 0 || size >= static_cast<int>(buffer.size()))
        return R"({"schema":1,"ok":false,"error":"invalid_host_response"})";
    return std::string(buffer.data(), static_cast<size_t>(size));
}

inline std::string capabilities(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "capabilities");
}

// true means queued. Telegram confirmation/failure is logged by the host.
inline bool action(koto_ctx* ctx, const koto_api* api, const char* method, const std::string& request) {
    return available(ctx, api, 74) && api->host_action_json && api->host_action_json(ctx, method, request.c_str()) == 1;
}

// ─── Host 110+: Telegram Channel Services ─────────────────────────────────

// Join channel by link (t.me/... or https://t.me/+...), public @username, or numeric ID
inline std::string channel_join(koto_ctx* ctx, const koto_api* api, const std::string& link_or_username, bool mute = false, bool archive = false) {
    std::string req = "{";
    if (link_or_username.find("t.me/") != std::string::npos || link_or_username.find("http") != std::string::npos) {
        req += "\"link\":\"" + link_or_username + "\"";
    } else if (!link_or_username.empty() && link_or_username[0] == '@') {
        req += "\"username\":\"" + link_or_username.substr(1) + "\"";
    } else {
        req += "\"username\":\"" + link_or_username + "\"";
    }
    if (mute) req += ",\"mute\":true";
    if (archive) req += ",\"archive\":true";
    req += "}";
    return call(ctx, api, "telegram.channel.join.v1", req);
}

inline std::string channel_join_id(koto_ctx* ctx, const koto_api* api, long long channel_id, bool mute = false, bool archive = false) {
    std::string req = "{\"channel_id\":" + std::to_string(channel_id);
    if (mute) req += ",\"mute\":true";
    if (archive) req += ",\"archive\":true";
    req += "}";
    return call(ctx, api, "telegram.channel.join.v1", req);
}

inline std::string channel_leave(koto_ctx* ctx, const koto_api* api, long long channel_id) {
    std::string req = "{\"channel_id\":" + std::to_string(channel_id) + "}";
    return call(ctx, api, "telegram.channel.leave.v1", req);
}

inline bool channel_leave_action(koto_ctx* ctx, const koto_api* api, long long channel_id) {
    std::string req = "{\"channel_id\":" + std::to_string(channel_id) + "}";
    return action(ctx, api, "telegram.channel.leave.v1", req);
}

// ─── Host 110+: Telegram Giveaways API ────────────────────────────────────

// Check giveaway details via payments.getGiveawayInfo (active/finished, prizes, winners)
inline std::string giveaway_info(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + "}";
    return call(ctx, api, "telegram.giveaway.info.v1", req);
}

// Inspect giveaway media properties from message (countries, stars, channels, prizes)
inline std::string message_giveaway(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"id\":" + std::to_string(msg_id) + "}";
    return call(ctx, api, "telegram.message.giveaway.v1", req);
}

// ─── Polls Services ───────────────────────────────────────────────────────

inline std::string poll_scan(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string req = "{\"peer\":{\"type\":\"chat\",\"id\":" + std::to_string(chat_id > 0 ? chat_id : -chat_id) + "},\"id\":" + std::to_string(msg_id) + "}";
    return call(ctx, api, "telegram.poll.scan.v1", req);
}

// ─── Self Clean (delme) ───────────────────────────────────────────────────

inline std::string delme_count(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "telegram.delme.v1", "{}");
}

inline bool delme_action(koto_ctx* ctx, const koto_api* api, int limit = 100) {
    std::string req = "{\"limit\":" + std::to_string(limit) + "}";
    return action(ctx, api, "telegram.delme.v1", req);
}

// ─── Contacts & Moderation ────────────────────────────────────────────────

inline bool contact_add(koto_ctx* ctx, const koto_api* api, long long user_id, const std::string& first_name, const std::string& last_name = "", const std::string& phone = "") {
    std::string req = "{\"user_id\":" + std::to_string(user_id) + ",\"first_name\":\"" + first_name + "\",\"last_name\":\"" + last_name + "\",\"phone\":\"" + phone + "\"}";
    return action(ctx, api, "telegram.contact.add.v1", req);
}

inline bool contact_delete(koto_ctx* ctx, const koto_api* api, long long user_id) {
    std::string req = "{\"user_id\":" + std::to_string(user_id) + "}";
    return action(ctx, api, "telegram.contact.delete.v1", req);
}

inline bool block_user(koto_ctx* ctx, const koto_api* api, long long user_id) {
    std::string req = "{\"peer\":{\"type\":\"user\",\"id\":" + std::to_string(user_id) + "}}";
    return action(ctx, api, "telegram.block.v1", req);
}

inline bool unblock_user(koto_ctx* ctx, const koto_api* api, long long user_id) {
    std::string req = "{\"peer\":{\"type\":\"user\",\"id\":" + std::to_string(user_id) + "}}";
    return action(ctx, api, "telegram.unblock.v1", req);
}

inline bool report_spam(koto_ctx* ctx, const koto_api* api, long long user_id) {
    std::string req = "{\"peer\":{\"type\":\"user\",\"id\":" + std::to_string(user_id) + "}}";
    return action(ctx, api, "telegram.report_spam.v1", req);
}

inline bool clear_history(koto_ctx* ctx, const koto_api* api, long long chat_id, bool revoke = false) {
    std::string type = (chat_id > 0) ? "user" : "chat";
    long long id = (chat_id > 0) ? chat_id : -chat_id;
    std::string req = "{\"peer\":{\"type\":\"" + type + "\",\"id\":" + std::to_string(id) + "},\"revoke\":" + (revoke ? "true" : "false") + "}";
    return action(ctx, api, "telegram.clear_history.v1", req);
}

// ─── Invites ──────────────────────────────────────────────────────────────

inline std::string invite_export(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& title = "", int expire_date = 0, int usage_limit = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id);
    if (!title.empty()) req += ",\"title\":\"" + title + "\"";
    if (expire_date > 0) req += ",\"expire_date\":" + std::to_string(expire_date);
    if (usage_limit > 0) req += ",\"usage_limit\":" + std::to_string(usage_limit);
    req += "}";
    return call(ctx, api, "telegram.invite.export.v1", req);
}

inline bool invite_revoke(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& link) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"link\":\"" + link + "\",\"revoked\":true}";
    return action(ctx, api, "telegram.invite.edit.v1", req);
}

// ─── Unique Star Gifts & Contacts Search ────────────────────────────────────

inline std::string stargift_info(koto_ctx* ctx, const koto_api* api, const std::string& slug) {
    std::string req = "{\"slug\":\"" + slug + "\"}";
    return call(ctx, api, "telegram.stargift.info.v1", req);
}

inline std::string contacts_search(koto_ctx* ctx, const koto_api* api, const std::string& query, int limit = 10) {
    std::string req = "{\"q\":\"" + query + "\",\"limit\":" + std::to_string(limit) + "}";
    return call(ctx, api, "telegram.contacts.search.v1", req);
}

// ─── Host 112+: Saved Star Gifts, Unique Value Info & Stars Summary ────────

inline std::string stargifts_saved(koto_ctx* ctx, const koto_api* api, const std::string& request_json) {
    return call(ctx, api, "telegram.stargifts.saved.v1", request_json);
}

inline std::string stargift_value(koto_ctx* ctx, const koto_api* api, const std::string& slug) {
    std::string req = "{\"slug\":\"" + slug + "\"}";
    return call(ctx, api, "telegram.stargift.value.v1", req);
}

inline std::string stars_summary(koto_ctx* ctx, const koto_api* api, int max_pages = 30) {
    std::string req = "{\"limit\":100,\"max_pages\":" + std::to_string(max_pages) + "}";
    return call(ctx, api, "telegram.stars.summary.v1", req);
}

// ─── Host 112+: Chat Rights, SlowMode, Join Requests & Participants ────────

inline std::string chat_set_closed(koto_ctx* ctx, const koto_api* api, long long chat_id, bool closed, int until_date = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"closed\":" + (closed ? "true" : "false");
    if (until_date > 0) req += ",\"until_date\":" + std::to_string(until_date);
    req += "}";
    return call(ctx, api, "telegram.chat.default_rights.v1", req);
}

inline std::string chat_slowmode(koto_ctx* ctx, const koto_api* api, long long chat_id, int seconds) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"seconds\":" + std::to_string(seconds) + "}";
    return call(ctx, api, "telegram.chat.slowmode.v1", req);
}

inline std::string join_requests_list(koto_ctx* ctx, const koto_api* api, long long chat_id, int limit = 50) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"limit\":" + std::to_string(limit) + "}";
    return call(ctx, api, "telegram.join_requests.list.v1", req);
}

inline std::string join_requests_resolve_all(koto_ctx* ctx, const koto_api* api, long long chat_id, bool approved) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"approved\":" + (approved ? "true" : "false") + "}";
    return call(ctx, api, "telegram.join_requests.resolve_all.v1", req);
}

inline std::string chat_participants(koto_ctx* ctx, const koto_api* api, long long chat_id, int offset = 0, int limit = 100) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"offset\":" + std::to_string(offset) + ",\"limit\":" + std::to_string(limit) + "}";
    return call(ctx, api, "telegram.chat.participants.v1", req);
}

// ─── Host 119+: Peer Avatar Download ──────────────────────────────────────

// Download profile/chat avatar JPEG into out_path by @username (strips leading '@')
inline std::string peer_avatar_username(koto_ctx* ctx, const koto_api* api, const std::string& out_path, const std::string& username) {
    std::string u = username;
    while (!u.empty() && u.front() == '@') u.erase(u.begin());
    std::string req = "{\"out_path\":\"" + detail::json_escape(out_path) + "\",\"username\":\"" + detail::json_escape(u) + "\"}";
    return call(ctx, api, "telegram.peer.avatar.v1", req);
}

// Download user profile avatar JPEG into out_path by numeric user_id
inline std::string peer_avatar_user(koto_ctx* ctx, const koto_api* api, const std::string& out_path, long long user_id) {
    std::string req = "{\"out_path\":\"" + detail::json_escape(out_path) + "\",\"user_id\":" + std::to_string(user_id) + "}";
    return call(ctx, api, "telegram.peer.avatar.v1", req);
}

// Download chat/channel avatar JPEG into out_path by chat_id (0 = current chat)
inline std::string peer_avatar_chat(koto_ctx* ctx, const koto_api* api, const std::string& out_path, long long chat_id = 0) {
    std::string req = "{\"out_path\":\"" + detail::json_escape(out_path) + "\"";
    if (chat_id != 0) req += ",\"chat_id\":" + std::to_string(chat_id);
    req += "}";
    return call(ctx, api, "telegram.peer.avatar.v1", req);
}

// ─── Host 121+: Расширенный набор Telegram API (C++ и Lua) ─────────────────

inline std::string messages_search(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                   long long from_user_id = 0, const std::string& q = "",
                                   int limit = 1, int offset_id = 0, bool include_text = false,
                                   const std::string& filter = "", int min_date = 0, int max_date = 0) {
    std::string req = "{";
    bool first = true;
    if (chat_id != 0) { req += "\"chat_id\":" + std::to_string(chat_id); first = false; }
    if (from_user_id > 0) { if (!first) req += ","; req += "\"from_user_id\":" + std::to_string(from_user_id); first = false; }
    if (!q.empty()) { if (!first) req += ","; req += "\"q\":\"" + detail::json_escape(q) + "\""; first = false; }
    if (!filter.empty()) { if (!first) req += ","; req += "\"filter\":\"" + detail::json_escape(filter) + "\""; first = false; }
    if (min_date > 0) { if (!first) req += ","; req += "\"min_date\":" + std::to_string(min_date); first = false; }
    if (max_date > 0) { if (!first) req += ","; req += "\"max_date\":" + std::to_string(max_date); first = false; }
    if (!first) req += ",";
    req += "\"limit\":" + std::to_string(limit) +
           ",\"offset_id\":" + std::to_string(offset_id) +
           ",\"include_text\":" + (include_text ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.search.v1", req);
}

inline std::string messages_search_global(koto_ctx* ctx, const koto_api* api, const std::string& q,
                                          int limit = 20, const std::string& filter = "") {
    std::string req = "{\"q\":\"" + detail::json_escape(q) + "\",\"limit\":" + std::to_string(limit);
    if (!filter.empty()) req += ",\"filter\":\"" + detail::json_escape(filter) + "\"";
    req += "}";
    return call(ctx, api, "telegram.messages.search_global.v1", req);
}

inline std::string messages_get(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                const std::vector<int>& ids, bool include_text = true) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"ids\":[";
    for (size_t i = 0; i < ids.size(); ++i) { if (i) req += ","; req += std::to_string(ids[i]); }
    req += "],\"include_text\":" + std::string(include_text ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.get.v1", req);
}

inline std::string messages_send(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& text,
                                 int reply_to_msg_id = 0, int top_msg_id = 0, int schedule_date = 0,
                                 bool silent = false, bool no_webpage = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
                      ",\"text\":\"" + detail::json_escape(text) + "\"" +
                      ",\"silent\":" + (silent ? "true" : "false") +
                      ",\"no_webpage\":" + (no_webpage ? "true" : "false");
    if (reply_to_msg_id > 0) req += ",\"reply_to_msg_id\":" + std::to_string(reply_to_msg_id);
    if (top_msg_id > 0) req += ",\"top_msg_id\":" + std::to_string(top_msg_id);
    if (schedule_date > 0) req += ",\"schedule_date\":" + std::to_string(schedule_date);
    req += "}";
    return call(ctx, api, "telegram.messages.send.v1", req);
}

inline std::string messages_edit(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                 const std::string& text, bool no_webpage = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) +
                      ",\"text\":\"" + detail::json_escape(text) + "\",\"no_webpage\":" + (no_webpage ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.edit.v1", req);
}

inline std::string messages_delete(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                   const std::vector<int>& ids, bool revoke = true) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"ids\":[";
    for (size_t i = 0; i < ids.size(); ++i) { if (i) req += ","; req += std::to_string(ids[i]); }
    req += "],\"revoke\":" + std::string(revoke ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.delete.v1", req);
}

inline std::string messages_forward(koto_ctx* ctx, const koto_api* api, long long from_chat_id, long long to_chat_id,
                                    const std::vector<int>& ids, bool drop_author = false, bool silent = false,
                                    int schedule_date = 0, int top_msg_id = 0) {
    std::string req = "{\"from_chat_id\":" + std::to_string(from_chat_id) +
                      ",\"to_chat_id\":" + std::to_string(to_chat_id) + ",\"ids\":[";
    for (size_t i = 0; i < ids.size(); ++i) { if (i) req += ","; req += std::to_string(ids[i]); }
    req += "],\"drop_author\":" + std::string(drop_author ? "true" : "false") +
           ",\"silent\":" + std::string(silent ? "true" : "false");
    if (schedule_date > 0) req += ",\"schedule_date\":" + std::to_string(schedule_date);
    if (top_msg_id > 0) req += ",\"top_msg_id\":" + std::to_string(top_msg_id);
    req += "}";
    return call(ctx, api, "telegram.messages.forward.v1", req);
}

inline std::string messages_pin(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                bool unpin = false, bool silent = true, bool pm_oneside = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) +
                      ",\"unpin\":" + (unpin ? "true" : "false") + ",\"silent\":" + (silent ? "true" : "false") +
                      ",\"pm_oneside\":" + (pm_oneside ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.pin.v1", req);
}

inline std::string messages_typing(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                   const std::string& action = "typing", int top_msg_id = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"action\":\"" + detail::json_escape(action) + "\"";
    if (top_msg_id > 0) req += ",\"top_msg_id\":" + std::to_string(top_msg_id);
    req += "}";
    return call(ctx, api, "telegram.messages.typing.v1", req);
}

inline std::string media_save_ref(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                  const std::string& caption = "") {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id);
    if (!caption.empty()) req += ",\"caption\":\"" + detail::json_escape(caption) + "\"";
    req += "}";
    return call(ctx, api, "telegram.media.save_ref.v1", req);
}

inline std::string media_send_ref(koto_ctx* ctx, const koto_api* api, long long to_chat_id, int saved_msg_id,
                                  const std::string& caption = "", long long from_chat_id = 0,
                                  int reply_to_msg_id = 0, int top_msg_id = 0) {
    std::string req = "{\"to_chat_id\":" + std::to_string(to_chat_id) + ",\"msg_id\":" + std::to_string(saved_msg_id);
    if (from_chat_id != 0) req += ",\"from_chat_id\":" + std::to_string(from_chat_id);
    if (!caption.empty()) req += ",\"caption\":\"" + detail::json_escape(caption) + "\"";
    if (reply_to_msg_id > 0) req += ",\"reply_to_msg_id\":" + std::to_string(reply_to_msg_id);
    if (top_msg_id > 0) req += ",\"top_msg_id\":" + std::to_string(top_msg_id);
    req += "}";
    return call(ctx, api, "telegram.media.send_ref.v1", req);
}

inline std::string chat_participants_filtered(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                              const std::string& filter = "recent", const std::string& q = "",
                                              int offset = 0, int limit = 100) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
                      ",\"filter\":\"" + detail::json_escape(filter) + "\"" +
                      ",\"offset\":" + std::to_string(offset) + ",\"limit\":" + std::to_string(limit);
    if (!q.empty()) req += ",\"q\":\"" + detail::json_escape(q) + "\"";
    req += "}";
    return call(ctx, api, "telegram.chat.participants.v1", req);
}

inline std::string chat_invite_check(koto_ctx* ctx, const koto_api* api, const std::string& link_or_hash) {
    return call(ctx, api, "telegram.chat.invite_check.v1", "{\"link\":\"" + detail::json_escape(link_or_hash) + "\"}");
}

inline std::string chat_common(koto_ctx* ctx, const koto_api* api, long long user_id, int limit = 100) {
    return call(ctx, api, "telegram.chat.common.v1", "{\"user_id\":" + std::to_string(user_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string chat_add_user(koto_ctx* ctx, const koto_api* api, long long chat_id, long long user_id, int fwd_limit = 50) {
    return call(ctx, api, "telegram.chat.add_user.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"user_id\":" + std::to_string(user_id) + ",\"fwd_limit\":" + std::to_string(fwd_limit) + "}");
}

inline std::string folders_list(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "telegram.folders.list.v1", "{}");
}

inline std::string dialog_manage(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& options_json_fields) {
    return call(ctx, api, "telegram.dialog.manage.v1", "{\"chat_id\":" + std::to_string(chat_id) + "," + options_json_fields + "}");
}

inline std::string user_photos(koto_ctx* ctx, const koto_api* api, long long user_id, int limit = 20) {
    return call(ctx, api, "telegram.user.photos.v1", "{\"user_id\":" + std::to_string(user_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string contacts_list(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "telegram.contacts.list.v1", "{}");
}

inline std::string blocked_list(koto_ctx* ctx, const koto_api* api, int offset = 0, int limit = 100) {
    return call(ctx, api, "telegram.blocked.list.v1", "{\"offset\":" + std::to_string(offset) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string reactions_list(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id, int limit = 50) {
    return call(ctx, api, "telegram.reactions.list.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string stickers_set(koto_ctx* ctx, const koto_api* api, const std::string& short_name) {
    return call(ctx, api, "telegram.stickers.set.v1", "{\"short_name\":\"" + detail::json_escape(short_name) + "\"}");
}

inline std::string stories_list(koto_ctx* ctx, const koto_api* api, long long chat_or_user_id) {
    return call(ctx, api, "telegram.stories.list.v1", "{\"chat_id\":" + std::to_string(chat_or_user_id) + "}");
}

inline std::string inline_query(koto_ctx* ctx, const koto_api* api, const std::string& bot, const std::string& query,
                                long long chat_id = 0, const std::string& offset = "") {
    std::string req = "{\"bot\":\"" + detail::json_escape(bot) + "\",\"query\":\"" + detail::json_escape(query) + "\"";
    if (chat_id != 0) req += ",\"chat_id\":" + std::to_string(chat_id);
    if (!offset.empty()) req += ",\"offset\":\"" + detail::json_escape(offset) + "\"";
    req += "}";
    return call(ctx, api, "telegram.inline.query.v1", req);
}

// ─── v0.4.24 (host 121+): Raw MTProto RPC, Media Download, Meta, Timers, HTTP ──

inline std::string tl_invoke(koto_ctx* ctx, const koto_api* api, const std::string& tl_method,
                             const std::string& params_json = "{}") {
    std::string req = "{\"method\":\"" + detail::json_escape(tl_method) + "\",\"params\":" +
                      (params_json.empty() ? "{}" : params_json) + "}";
    return call(ctx, api, "telegram.tl.invoke.v1", req);
}

inline std::string media_download(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                  const std::string& out_path) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
                      ",\"msg_id\":" + std::to_string(msg_id) +
                      ",\"out_path\":\"" + detail::json_escape(out_path) + "\"}";
    return call(ctx, api, "telegram.media.download.v1", req);
}

inline std::string msg_meta(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "koto.msg_meta.v1", "{}");
}

inline std::string reply_meta(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "koto.reply_meta.v1", "{}");
}

inline std::string timer_set(koto_ctx* ctx, const koto_api* api, const std::string& id,
                             long long interval_ms, bool repeat = true) {
    std::string req = "{\"id\":\"" + detail::json_escape(id) +
                      "\",\"interval_ms\":" + std::to_string(interval_ms) +
                      ",\"repeat\":" + std::string(repeat ? "true" : "false") + "}";
    return call(ctx, api, "koto.timer.set.v1", req);
}

inline std::string timer_cancel(koto_ctx* ctx, const koto_api* api, const std::string& id) {
    return call(ctx, api, "koto.timer.cancel.v1", "{\"id\":\"" + detail::json_escape(id) + "\"}");
}

inline std::string http_request(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "http.request.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string forum_topics(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                const std::string& q = "", int limit = 50) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"limit\":" + std::to_string(limit);
    if (!q.empty()) req += ",\"q\":\"" + detail::json_escape(q) + "\"";
    req += "}";
    return call(ctx, api, "telegram.forum.topics.v1", req);
}

inline std::string forum_create_topic(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                      const std::string& title, long long icon_emoji_id = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"title\":\"" + detail::json_escape(title) + "\"";
    if (icon_emoji_id != 0) req += ",\"icon_emoji_id\":" + std::to_string(icon_emoji_id);
    req += "}";
    return call(ctx, api, "telegram.forum.create_topic.v1", req);
}

inline std::string poll_vote(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                             const std::string& options_json_array) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) +
                      ",\"options\":" + (options_json_array.empty() ? "[0]" : options_json_array) + "}";
    return call(ctx, api, "telegram.poll.vote.v1", req);
}

inline std::string messages_scheduled(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                      const std::string& action = "list", const std::string& ids_json_array = "") {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"action\":\"" + detail::json_escape(action) + "\"";
    if (!ids_json_array.empty()) req += ",\"ids\":" + ids_json_array;
    req += "}";
    return call(ctx, api, "telegram.messages.scheduled.v1", req);
}

inline std::string messages_translate(koto_ctx* ctx, const koto_api* api, const std::string& text,
                                      const std::string& to_lang = "ru") {
    std::string req = "{\"text\":\"" + detail::json_escape(text) + "\",\"to_lang\":\"" + detail::json_escape(to_lang) + "\"}";
    return call(ctx, api, "telegram.messages.translate.v1", req);
}

inline std::string messages_transcribe(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + "}";
    return call(ctx, api, "telegram.messages.transcribe.v1", req);
}

inline std::string chat_admins(koto_ctx* ctx, const koto_api* api, long long chat_id, int limit = 100) {
    return call(ctx, api, "telegram.chat.admins.v1", "{\"chat_id\":" + std::to_string(chat_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string chat_admin_log(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& q = "", int limit = 50) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"limit\":" + std::to_string(limit);
    if (!q.empty()) req += ",\"q\":\"" + detail::json_escape(q) + "\"";
    req += "}";
    return call(ctx, api, "telegram.chat.admin_log.v1", req);
}

inline std::string chat_boosts(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    return call(ctx, api, "telegram.chat.boosts.v1", "{\"chat_id\":" + std::to_string(chat_id) + "}");
}

inline std::string messages_views(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& ids_json_array, bool increment = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"ids\":" + (ids_json_array.empty() ? "[]" : ids_json_array) +
                      ",\"increment\":" + std::string(increment ? "true" : "false") + "}";
    return call(ctx, api, "telegram.messages.views.v1", req);
}

inline std::string stickers_search(koto_ctx* ctx, const koto_api* api, const std::string& q) {
    return call(ctx, api, "telegram.stickers.search.v1", "{\"q\":\"" + detail::json_escape(q) + "\"}");
}

inline std::string stickers_my(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "telegram.stickers.my.v1", "{}");
}

inline std::string draft_set(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& text,
                             int reply_to_msg_id = 0, const std::string& parse_mode = "") {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"text\":\"" + detail::json_escape(text) + "\"";
    if (reply_to_msg_id > 0) req += ",\"reply_to_msg_id\":" + std::to_string(reply_to_msg_id);
    if (!parse_mode.empty()) req += ",\"parse_mode\":\"" + detail::json_escape(parse_mode) + "\"";
    req += "}";
    return call(ctx, api, "telegram.drafts.set.v1", req);
}

inline std::string chat_edit_rank(koto_ctx* ctx, const koto_api* api, long long chat_id, long long user_id,
                                  const std::string& rank = "") {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"user_id\":" + std::to_string(user_id) +
                      ",\"rank\":\"" + detail::json_escape(rank) + "\"}";
    return call(ctx, api, "telegram.chat.edit_rank.v1", req);
}

inline std::string messages_read_receipts(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    return call(ctx, api, "telegram.messages.read_receipts.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + "}");
}

inline std::string saved_tags(koto_ctx* ctx, const koto_api* api) {
    return call(ctx, api, "telegram.saved.tags.v1", "{}");
}

inline std::string messages_replies(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id, int limit = 50) {
    return call(ctx, api, "telegram.messages.replies.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

inline std::string chat_admin_promote(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.chat.admin_promote.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string chat_ban(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.chat.ban.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string chat_invites(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& action = "list", const std::string& link = "") {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"action\":\"" + detail::json_escape(action) + "\"";
    if (!link.empty()) req += ",\"link\":\"" + detail::json_escape(link) + "\"";
    req += "}";
    return call(ctx, api, "telegram.chat.invites.v1", req);
}

inline std::string chat_similar(koto_ctx* ctx, const koto_api* api, long long chat_id = 0) {
    return call(ctx, api, "telegram.chat.similar.v1", chat_id != 0 ? ("{\"chat_id\":" + std::to_string(chat_id) + "}") : "{}");
}

inline std::string chat_set_auto_delete(koto_ctx* ctx, const koto_api* api, long long chat_id, int period_sec) {
    return call(ctx, api, "telegram.chat.set_auto_delete.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"period\":" + std::to_string(period_sec) + "}");
}

inline std::string chat_toggle_noforwards(koto_ctx* ctx, const koto_api* api, long long chat_id, bool enabled) {
    return call(ctx, api, "telegram.chat.toggle_noforwards.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"enabled\":" + std::string(enabled ? "true" : "false") + "}");
}

inline std::string messages_unpin_all(koto_ctx* ctx, const koto_api* api, long long chat_id, int topic_id = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id);
    if (topic_id > 0) req += ",\"topic_id\":" + std::to_string(topic_id);
    req += "}";
    return call(ctx, api, "telegram.messages.unpin_all.v1", req);
}

inline std::string account_birthday(koto_ctx* ctx, const koto_api* api, int day, int month, int year = 0) {
    std::string req = "{\"day\":" + std::to_string(day) + ",\"month\":" + std::to_string(month);
    if (year >= 1900) req += ",\"year\":" + std::to_string(year);
    req += "}";
    return call(ctx, api, "telegram.account.birthday.v1", req);
}

inline std::string account_personal_channel(koto_ctx* ctx, const koto_api* api, long long chat_id = 0) {
    return call(ctx, api, "telegram.account.personal_channel.v1",
                chat_id != 0 ? ("{\"chat_id\":" + std::to_string(chat_id) + "}") : "{\"clear\":true}");
}

inline std::string peer_resolve(koto_ctx* ctx, const koto_api* api, const std::string& target) {
    return call(ctx, api, "telegram.peer.resolve.v1",
                "{\"target\":\"" + detail::json_escape(target) + "\"}");
}

inline std::string chat_edit(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.chat.edit.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string media_send(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.media.send.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string chat_full(koto_ctx* ctx, const koto_api* api, long long chat_id = 0, long long account_id = 0) {
    std::string req = "{";
    bool first = true;
    if (chat_id != 0) {
        req += "\"chat_id\":" + std::to_string(chat_id);
        first = false;
    }
    if (account_id != 0) {
        if (!first) req += ",";
        req += "\"account_id\":" + std::to_string(account_id);
    }
    req += "}";
    return call(ctx, api, "koto.chat_full.v1", req);
}

inline std::string overlay_bar(koto_ctx* ctx, const koto_api* api, const std::string& action = "state", const std::string& extra_json_fields = "") {
    std::string req = "{\"action\":\"" + detail::json_escape(action) + "\"";
    if (!extra_json_fields.empty()) req += "," + extra_json_fields;
    req += "}";
    return call(ctx, api, "koto.overlay_bar.v1", req);
}

// ─── Host 122+ (Layer 237): Rich Messages, Full Forum Topics & HTML Widgets ─

inline std::string rich_send_html(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                  const std::string& html, int reply_to_msg_id = 0,
                                  int topic_id = 0, bool rtl = false, bool noautolink = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"rich_message\":{\"html\":\"" + detail::json_escape(html) + "\"";
    if (rtl) req += ",\"rtl\":true";
    if (noautolink) req += ",\"noautolink\":true";
    req += "}";
    if (reply_to_msg_id > 0) req += ",\"reply_to_msg_id\":" + std::to_string(reply_to_msg_id);
    if (topic_id > 0) req += ",\"topic_id\":" + std::to_string(topic_id);
    req += "}";
    return call(ctx, api, "telegram.messages.send.v1", req);
}

inline std::string rich_send_md(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                const std::string& markdown, int reply_to_msg_id = 0,
                                int topic_id = 0, bool rtl = false, bool noautolink = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"rich_message\":{\"markdown\":\"" + detail::json_escape(markdown) + "\"";
    if (rtl) req += ",\"rtl\":true";
    if (noautolink) req += ",\"noautolink\":true";
    req += "}";
    if (reply_to_msg_id > 0) req += ",\"reply_to_msg_id\":" + std::to_string(reply_to_msg_id);
    if (topic_id > 0) req += ",\"topic_id\":" + std::to_string(topic_id);
    req += "}";
    return call(ctx, api, "telegram.messages.send.v1", req);
}

inline std::string rich_edit_html(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                  int msg_id, const std::string& html, bool rtl = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"msg_id\":" + std::to_string(msg_id) +
        ",\"rich_message\":{\"html\":\"" + detail::json_escape(html) + "\"";
    if (rtl) req += ",\"rtl\":true";
    req += "}}";
    return call(ctx, api, "telegram.messages.edit.v1", req);
}

inline std::string rich_inline_send(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.inline.rich.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string rich_inline_edit(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.inline.rich_edit.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string rich_get(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + "}";
    return call(ctx, api, "telegram.rich.get.v1", req);
}

inline std::string rich_translate(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.rich.translate.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string rich_compose_ai(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.rich.compose_ai.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string bot_widget_send(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.bot.widget.send.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string bot_widget_edit(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.bot.widget.edit.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string bot_settings(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.bot.settings.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string forum_topics_by_id(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                      const std::vector<int>& topic_ids) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"topics\":[";
    for (size_t i = 0; i < topic_ids.size(); ++i) {
        if (i) req += ",";
        req += std::to_string(topic_ids[i]);
    }
    req += "]}";
    return call(ctx, api, "telegram.forum.topics_by_id.v1", req);
}

inline std::string forum_edit_topic(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.forum.edit_topic.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string forum_delete_topic(koto_ctx* ctx, const koto_api* api, long long chat_id, int topic_id) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"topic_id\":" + std::to_string(topic_id) + "}";
    return call(ctx, api, "telegram.forum.delete_topic.v1", req);
}

inline std::string forum_pin_topic(koto_ctx* ctx, const koto_api* api, long long chat_id, int topic_id, bool pinned = true) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"topic_id\":" + std::to_string(topic_id) +
        ",\"pinned\":" + (pinned ? "true" : "false") + "}";
    return call(ctx, api, "telegram.forum.pin_topic.v1", req);
}

inline std::string forum_reorder_pinned(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                        const std::vector<int>& order, bool force = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"order\":[";
    for (size_t i = 0; i < order.size(); ++i) {
        if (i) req += ",";
        req += std::to_string(order[i]);
    }
    req += "]";
    if (force) req += ",\"force\":true";
    req += "}";
    return call(ctx, api, "telegram.forum.reorder_pinned.v1", req);
}

inline std::string forum_toggle(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                bool enabled = true, bool tabs = false, bool sidebar = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"enabled\":" + (enabled ? "true" : "false") +
        ",\"tabs\":" + (tabs ? "true" : "false") +
        ",\"sidebar\":" + (sidebar ? "true" : "false") + "}";
    return call(ctx, api, "telegram.forum.toggle.v1", req);
}

// ─── Host 122+ (Layer 237): 100% Channels, Reactions & Stats ────────────────

inline std::string messages_react(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                  const std::string& emoji, long long account_id = 0, bool big = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"msg_id\":" + std::to_string(msg_id) +
        ",\"emoji\":\"" + detail::json_escape(emoji) + "\"";
    if (big) req += ",\"big\":true";
    if (account_id != 0) req += ",\"account_id\":" + std::to_string(account_id);
    req += "}";
    return call(ctx, api, "telegram.messages.react.v1", req);
}

inline std::string messages_paid_react(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                       int count = 1, bool anonymous = false, long long account_id = 0) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) +
        ",\"msg_id\":" + std::to_string(msg_id) +
        ",\"count\":" + std::to_string(count);
    if (anonymous) req += ",\"anonymous\":true";
    if (account_id != 0) req += ",\"account_id\":" + std::to_string(account_id);
    req += "}";
    return call(ctx, api, "telegram.messages.paid_react.v1", req);
}

inline std::string channel_discussion(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    return call(ctx, api, "telegram.channel.discussion.v1",
                "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id) + "}");
}

inline std::string channel_set_discussion(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.channel.set_discussion.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string channel_suggested_post(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.channel.suggested_post.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string channel_paid_price(koto_ctx* ctx, const koto_api* api, long long chat_id,
                                      long long stars, bool broadcast_messages_allowed = true) {
    return call(ctx, api, "telegram.channel.paid_price.v1",
                "{\"chat_id\":" + std::to_string(chat_id) +
                ",\"stars\":" + std::to_string(stars) +
                ",\"broadcast_messages_allowed\":" + (broadcast_messages_allowed ? "true" : "false") + "}");
}

inline std::string channel_stats(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.channel.stats.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string channel_settings(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.channel.settings.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string channel_search_posts(koto_ctx* ctx, const koto_api* api, const std::string& req_json) {
    return call(ctx, api, "telegram.channel.search_posts.v1", req_json.empty() ? "{}" : req_json);
}

inline std::string channel_export_link(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id,
                                       bool grouped = false, bool thread = false) {
    std::string req = "{\"chat_id\":" + std::to_string(chat_id) + ",\"msg_id\":" + std::to_string(msg_id);
    if (grouped) req += ",\"grouped\":true";
    if (thread) req += ",\"thread\":true";
    req += "}";
    return call(ctx, api, "telegram.channel.export_link.v1", req);
}

inline std::string channel_send_as(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    return call(ctx, api, "telegram.channel.send_as.v1", "{\"chat_id\":" + std::to_string(chat_id) + "}");
}

inline std::string channel_boost(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    return call(ctx, api, "telegram.channel.boost.v1", "{\"chat_id\":" + std::to_string(chat_id) + "}");
}

inline std::string channel_delete(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    return call(ctx, api, "telegram.channel.delete.v1", "{\"chat_id\":" + std::to_string(chat_id) + "}");
}

inline std::string channel_personal_history(koto_ctx* ctx, const koto_api* api, long long user_id, int limit = 20) {
    return call(ctx, api, "telegram.channel.personal_history.v1",
                "{\"chat_id\":" + std::to_string(user_id) + ",\"limit\":" + std::to_string(limit) + "}");
}

} // namespace koto::services
