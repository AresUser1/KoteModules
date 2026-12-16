// koto_tl_builders.hpp — Layer 237 TL builders & RPC helpers for KoteLoader C++20 modules.
// Works over the host's telegram.tl.invoke.v1 service (all 913 Layer 237 RPCs across 29 namespaces).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "nlohmann/json.hpp"
#include "koto_services.hpp"

namespace koto::tl {

using Json = nlohmann::json;

inline constexpr int LAYER = 237;

// ── Core invoke helper ───────────────────────────────────────────────────────
inline Json invoke(koto_ctx* ctx, const koto_api* api,
                   const std::string& method,
                   const Json& params = Json::object()) {
    std::string raw = koto::services::tl_invoke(ctx, api, method, params.dump());
    if (raw.empty()) return Json{{"ok", false}, {"error", "empty_response"}};
    try {
        return Json::parse(raw);
    } catch (...) {
        return Json{{"ok", false}, {"error", "invalid_json"}, {"raw", raw}};
    }
}

// ── Auto-resolved peer/channel/user tokens (resolved recursively by host) ────
inline Json peer(int64_t chat_id)             { return Json{{"_resolve_peer", chat_id}}; }
inline Json peer(const std::string& username) { return Json{{"_resolve_peer", username}}; }
inline Json peer_self()                       { return Json{{"_", "inputPeerSelf"}}; }
inline Json peer_empty()                      { return Json{{"_", "inputPeerEmpty"}}; }

inline Json channel(int64_t chat_id)             { return Json{{"_resolve_channel", chat_id}}; }
inline Json channel(const std::string& username) { return Json{{"_resolve_channel", username}}; }

inline Json user(int64_t user_id)             { return Json{{"_resolve_user", user_id}}; }
inline Json user(const std::string& username) { return Json{{"_resolve_user", username}}; }
inline Json user_self()                       { return Json{{"_", "inputUserSelf"}}; }

inline Json dialog_peer(int64_t chat_id)         { return Json{{"_", "inputDialogPeer"}, {"peer", peer(chat_id)}}; }
inline Json dialog_peer_folder(int32_t folder_id){ return Json{{"_", "inputDialogPeerFolder"}, {"folder_id", folder_id}}; }

// ── Reactions ────────────────────────────────────────────────────────────────
inline Json reaction_empty()                    { return Json{{"_", "reactionEmpty"}}; }
inline Json reaction_paid()                     { return Json{{"_", "reactionPaid"}}; }
inline Json reaction_emoji(const std::string& e){ return Json{{"_", "reactionEmoji"}, {"emoticon", e}}; }
inline Json reaction_custom(int64_t doc_id)     { return Json{{"_", "reactionCustomEmoji"}, {"document_id", doc_id}}; }

// ── Emoji Status ─────────────────────────────────────────────────────────────
inline Json emoji_status_empty() { return Json{{"_", "emojiStatusEmpty"}}; }
inline Json emoji_status(int64_t doc_id, int32_t until = 0) {
    Json j = {{"_", "emojiStatus"}, {"document_id", doc_id}};
    if (until > 0) j["until"] = until;
    return j;
}

// ── Privacy Keys & Rules ─────────────────────────────────────────────────────
inline Json privacy_key_status()        { return Json{{"_", "inputPrivacyKeyStatusTimestamp"}}; }
inline Json privacy_key_phone()         { return Json{{"_", "inputPrivacyKeyPhoneNumber"}}; }
inline Json privacy_key_chat_invite()   { return Json{{"_", "inputPrivacyKeyChatInvite"}}; }
inline Json privacy_key_phone_call()    { return Json{{"_", "inputPrivacyKeyPhoneCall"}}; }
inline Json privacy_key_profile_photo() { return Json{{"_", "inputPrivacyKeyProfilePhoto"}}; }
inline Json privacy_key_forwards()      { return Json{{"_", "inputPrivacyKeyForwards"}}; }
inline Json privacy_key_about()         { return Json{{"_", "inputPrivacyKeyAbout"}}; }
inline Json privacy_key_birthday()      { return Json{{"_", "inputPrivacyKeyBirthday"}}; }

inline Json privacy_allow_all()      { return Json{{"_", "inputPrivacyValueAllowAll"}}; }
inline Json privacy_allow_contacts() { return Json{{"_", "inputPrivacyValueAllowContacts"}}; }
inline Json privacy_disallow_all()   { return Json{{"_", "inputPrivacyValueDisallowAll"}}; }

// ── Stars & StarGifts (Layer 230-237) ────────────────────────────────────────
inline Json stars_amount(int64_t amount, int32_t nanos = 0) {
    return Json{{"_", "starsAmount"}, {"amount", amount}, {"nanos", nanos}};
}
inline Json stars_ton_amount(int64_t amount) {
    return Json{{"_", "starsTonAmount"}, {"amount", amount}};
}
inline Json saved_gift_user(int32_t msg_id) {
    return Json{{"_", "inputSavedStarGiftUser"}, {"msg_id", msg_id}};
}
inline Json saved_gift_chat(int64_t chat_id, int64_t saved_id) {
    return Json{{"_", "inputSavedStarGiftChat"}, {"peer", peer(chat_id)}, {"saved_id", saved_id}};
}
inline Json saved_gift_slug(const std::string& slug) {
    return Json{{"_", "inputSavedStarGiftSlug"}, {"slug", slug}};
}

// ── Messages, Replies & Inline Buttons (Layer 237) ───────────────────────────
inline Json input_msg_id(int32_t id) { return Json{{"_", "inputMessageID"}, {"id", id}}; }

inline Json reply_to_msg(int32_t msg_id, int32_t top_msg_id = 0) {
    Json j = {{"_", "inputReplyToMessage"}, {"reply_to_msg_id", msg_id}};
    if (top_msg_id > 0) j["top_msg_id"] = top_msg_id;
    return j;
}

inline Json text_with_entities(const std::string& text, const Json& entities = Json::array()) {
    return Json{{"_", "textWithEntities"}, {"text", text}, {"entities", entities}};
}

inline Json inline_btn_url(const std::string& text, const std::string& url) {
    return Json{
        {"_", "keyboardInlineButton"},
        {"text", text},
        {"type", Json{{"_", "inlineButtonTypeUrl"}, {"url", url}}}
    };
}

inline Json inline_btn_callback(const std::string& text, const std::string& data) {
    return Json{
        {"_", "keyboardInlineButton"},
        {"text", text},
        {"type", Json{{"_", "inlineButtonTypeCallback"}, {"data", data}}}
    };
}

inline Json inline_row(const Json& buttons) {
    return Json{{"_", "keyboardInlineButtonRow"}, {"buttons", buttons}};
}

inline Json inline_markup(const Json& rows) {
    return Json{{"_", "replyInlineMarkup"}, {"rows", rows}};
}

// ── High-level Layer 237 convenience shortcuts ───────────────────────────────
namespace rpc {

inline Json get_config(koto_ctx* ctx, const koto_api* api) {
    return invoke(ctx, api, "help.getConfig");
}

inline Json send_reaction(koto_ctx* ctx, const koto_api* api,
                          int64_t chat_id, int32_t msg_id,
                          const Json& reactions_arr, bool big = false) {
    return invoke(ctx, api, "messages.sendReaction", {
        {"peer", chat_id}, {"msg_id", msg_id},
        {"reaction", reactions_arr}, {"big", big}
    });
}

inline Json set_privacy(koto_ctx* ctx, const koto_api* api,
                        const Json& key, const Json& rules) {
    return invoke(ctx, api, "account.setPrivacy", {{"key", key}, {"rules", rules}});
}

inline Json update_status(koto_ctx* ctx, const koto_api* api, bool offline) {
    return invoke(ctx, api, "account.updateStatus", {{"offline", offline}});
}

inline Json update_emoji_status(koto_ctx* ctx, const koto_api* api, const Json& status) {
    return invoke(ctx, api, "account.updateEmojiStatus", {{"emoji_status", status}});
}

inline Json get_channels(koto_ctx* ctx, const koto_api* api, const std::vector<int64_t>& chat_ids) {
    Json arr = Json::array();
    for (int64_t cid : chat_ids) arr.push_back(channel(cid));
    return invoke(ctx, api, "channels.getChannels", {{"id", arr}});
}

inline Json get_users(koto_ctx* ctx, const koto_api* api, const std::vector<int64_t>& user_ids) {
    Json arr = Json::array();
    for (int64_t uid : user_ids) arr.push_back(user(uid));
    return invoke(ctx, api, "users.getUsers", {{"id", arr}});
}

inline Json aicompose_tones(koto_ctx* ctx, const koto_api* api, int64_t hash = 0) {
    return invoke(ctx, api, "aicompose.getTones", {{"hash", hash}});
}

inline Json wallet_state(koto_ctx* ctx, const koto_api* api) {
    return invoke(ctx, api, "wallet.getState");
}

}  // namespace rpc
}  // namespace koto::tl
