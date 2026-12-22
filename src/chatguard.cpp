// chatguard.cpp — Защита чатов и ЛС от спама, ссылок, стикерпаков и запрещённых слов (C++ ABI 3).
// Порт Hikka-модуля ChatGuard (by @KaguraReMM) для KoteLoader.
// Команды: .asall, .astoggle, .asadd, .asdel, .aslist, .aspack, .aspackdel, .aspacklist

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_tl_builders.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* VERSION = "1.0.1";
constexpr const char* KV_KEY  = "chatguard_cfg_v1";

struct Config {
    bool all_enabled = false;
    std::set<long long> enabled_chats;
    std::set<long long> disabled_chats; // исключения при all_enabled=true
    std::set<std::string> banned_words; // хранятся в utf8_lower
    std::set<long long> banned_packs;
    long long deleted_count = 0;
};

static std::mutex g_mu;
static Config g_cfg;
static bool g_loaded = false;

// Антиспам: ключ "chat_id:sender_id" -> очередь временных меток (epoch sec)
static std::unordered_map<std::string, std::deque<std::time_t>> g_flood;

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// UTF-8 lowercase (ASCII + кириллица А-Я, Ё)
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
            if (c2 >= 0x90 && c2 <= 0x9F) {
                // А..П (U+0410..U+041F) -> а..п (U+0430..U+043F)
                out.push_back(char(0xD0));
                out.push_back(char(c2 + 0x20));
            } else if (c2 >= 0xA0 && c2 <= 0xAF) {
                // Р..Я (U+0420..U+042F) -> р..я (U+0440..U+044F)
                out.push_back(char(0xD1));
                out.push_back(char(c2 - 0x20));
            } else if (c2 == 0x81) {
                // Ё (U+0401) -> ё (U+0451)
                out.push_back(char(0xD1));
                out.push_back(char(0x91));
            } else {
                out.push_back(char(c));
                out.push_back(char(c2));
            }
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

static void load_cfg(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_loaded || !api->db_get) return;
    g_loaded = true;
    char buf[32768] = {0};
    int n = api->db_get(ctx, KV_KEY, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    try {
        Json j = Json::parse(std::string(buf, static_cast<size_t>(n)));
        g_cfg.all_enabled = j.value("all_enabled", false);
        g_cfg.deleted_count = j.value("deleted_count", 0LL);
        g_cfg.enabled_chats.clear();
        if (j.contains("enabled_chats") && j["enabled_chats"].is_array()) {
            for (const auto& v : j["enabled_chats"]) {
                if (v.is_number_integer()) g_cfg.enabled_chats.insert(v.get<long long>());
            }
        }
        g_cfg.disabled_chats.clear();
        if (j.contains("disabled_chats") && j["disabled_chats"].is_array()) {
            for (const auto& v : j["disabled_chats"]) {
                if (v.is_number_integer()) g_cfg.disabled_chats.insert(v.get<long long>());
            }
        }
        g_cfg.banned_words.clear();
        if (j.contains("banned_words") && j["banned_words"].is_array()) {
            for (const auto& v : j["banned_words"]) {
                if (v.is_string()) {
                    std::string w = utf8_lower(trim(v.get<std::string>()));
                    if (!w.empty()) g_cfg.banned_words.insert(std::move(w));
                }
            }
        }
        g_cfg.banned_packs.clear();
        if (j.contains("banned_packs") && j["banned_packs"].is_array()) {
            for (const auto& v : j["banned_packs"]) {
                if (v.is_number_integer()) g_cfg.banned_packs.insert(v.get<long long>());
            }
        }
    } catch (...) {}
}

static void save_cfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->db_set) return;
    Json j;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        j["all_enabled"] = g_cfg.all_enabled;
        j["deleted_count"] = g_cfg.deleted_count;
        j["enabled_chats"] = Json::array();
        for (long long id : g_cfg.enabled_chats) j["enabled_chats"].push_back(id);
        j["disabled_chats"] = Json::array();
        for (long long id : g_cfg.disabled_chats) j["disabled_chats"].push_back(id);
        j["banned_words"] = Json::array();
        for (const auto& w : g_cfg.banned_words) j["banned_words"].push_back(w);
        j["banned_packs"] = Json::array();
        for (long long id : g_cfg.banned_packs) j["banned_packs"].push_back(id);
    }
    std::string dump = j.dump();
    api->db_set(ctx, KV_KEY, dump.c_str());
}

static bool cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def_val) {
    if (!api->cfg_get) return def_val;
    char buf[32] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def_val;
    std::string v = utf8_lower(trim(buf));
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return def_val;
}

static int cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def_val) {
    if (!api->cfg_get) return def_val;
    char buf[32] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def_val;
    int v = std::atoi(buf);
    return v > 0 ? v : def_val;
}

static std::string cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def_val) {
    if (!api->cfg_get) return def_val;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def_val;
    std::string v = utf8_lower(trim(buf));
    return v.empty() ? std::string(def_val) : v;
}

static bool is_chat_protected(long long chat_id) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_cfg.all_enabled) {
        return g_cfg.disabled_chats.find(chat_id) == g_cfg.disabled_chats.end();
    }
    return g_cfg.enabled_chats.find(chat_id) != g_cfg.enabled_chats.end();
}

// Извлечь ID стикерпака из сообщения через MTProto TL (channels.getMessages / messages.getMessages)
static long long fetch_stickerset_id(koto_ctx* ctx, const koto_api* api, long long chat_id, long long msg_id) {
    if (msg_id <= 0 || chat_id == 0) return 0;
    Json id_arr = Json::array({Json{{"_", "inputMessageID"}, {"id", msg_id}}});
    Json res;
    if (chat_id <= -1000000000000LL) {
        res = koto::tl::invoke(ctx, api, "channels.getMessages", {
            {"channel", chat_id},
            {"id", id_arr}
        });
    } else {
        res = koto::tl::invoke(ctx, api, "messages.getMessages", {
            {"id", id_arr}
        });
    }
    if (!res.value("ok", false) || !res.contains("result")) return 0;
    const auto& r = res["result"];
    if (!r.contains("messages") || !r["messages"].is_array() || r["messages"].empty()) return 0;
    const auto& msg = r["messages"][0];
    if (!msg.contains("media") || !msg["media"].is_object()) return 0;
    const auto& media = msg["media"];
    if (!media.contains("document") || !media["document"].is_object()) return 0;
    const auto& doc = media["document"];
    if (!doc.contains("attributes") || !doc["attributes"].is_array()) return 0;
    for (const auto& attr : doc["attributes"]) {
        if (!attr.is_object()) continue;
        std::string t = attr.value("_", "");
        if (t == "documentAttributeSticker" || t == "documentAttributeCustomEmoji") {
            if (attr.contains("stickerset") && attr["stickerset"].is_object()) {
                const auto& ss = attr["stickerset"];
                if (ss.contains("id") && ss["id"].is_number_integer()) {
                    return ss["id"].get<long long>();
                }
            }
        }
    }
    return 0;
}

static bool has_link(koto_ctx* ctx, const koto_api* api, const std::string& lower_text) {
    if (api->msg_entity_count && api->msg_entity) {
        int cnt = api->msg_entity_count(ctx);
        for (int i = 0; i < cnt; ++i) {
            int type = 0, off = 0, len = 0;
            long long docid = 0;
            char url[512] = {0};
            if (api->msg_entity(ctx, i, &type, &off, &len, &docid, url, sizeof(url))) {
                if (type == KOTO_ENT_URL) return true;
            }
        }
    }
    static const char* PATS[] = {
        "http://", "https://", "t.me/", "telegram.me/", "telegram.dog/", "tg://", "www."
    };
    for (const char* p : PATS) {
        if (lower_text.find(p) != std::string::npos) return true;
    }
    return false;
}

static void punish(koto_ctx* ctx, const koto_api* api, long long chat_id, long long msg_id, long long sender_id) {
    if (api->delete_message && msg_id > 0) {
        api->delete_message(ctx, chat_id, msg_id);
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cfg.deleted_count++;
    }
    // Дополнительная санкция (только для групп/супергрупп)
    if (chat_id < 0 && sender_id > 0) {
        std::string act = cfg_str(ctx, api, "action", "delete");
        if (act == "mute" && api->mute_user) {
            int sec = cfg_int(ctx, api, "mute_sec", 300);
            api->mute_user(ctx, chat_id, sender_id, sec);
        } else if (act == "kick" && api->kick_user) {
            api->kick_user(ctx, chat_id, sender_id);
        } else if (act == "ban" && api->ban_user) {
            api->ban_user(ctx, chat_id, sender_id, 0);
        }
    }
}

// ── Watcher входящих сообщений ────────────────────────────────────────────────
static int on_watch_in(koto_ctx* ctx, const koto_api* api) {
    if (!api->is_outgoing || api->is_outgoing(ctx)) return 0;
    load_cfg(ctx, api);

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    long long sid = api->sender_id ? api->sender_id(ctx) : 0;
    if (cid == 0 || mid <= 0) return 0;
    if (!is_chat_protected(cid)) return 0;

    // Не трогаем себя и доверенных, если включено ignore_admins
    if (cfg_bool(ctx, api, "ignore_admins", true)) {
        if (api->check_permission && api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) {
            return 0;
        }
    }

    const char* raw_text = api->msg_text ? api->msg_text(ctx) : nullptr;
    std::string text = raw_text ? raw_text : "";
    std::string lower = text.empty() ? "" : utf8_lower(text);

    // 1. Запрещённые слова
    if (!lower.empty()) {
        bool word_hit = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (const auto& w : g_cfg.banned_words) {
                if (!w.empty() && lower.find(w) != std::string::npos) {
                    word_hit = true;
                    break;
                }
            }
        }
        if (word_hit) {
            punish(ctx, api, cid, mid, sid);
            return 0;
        }
    }

    // 2. Ссылки
    if (!lower.empty() && cfg_bool(ctx, api, "block_links", true)) {
        if (has_link(ctx, api, lower)) {
            punish(ctx, api, cid, mid, sid);
            return 0;
        }
    }

    // 3. Антиспам / флуд
    if (sid > 0 && cfg_bool(ctx, api, "anti_spam", true)) {
        int limit = cfg_int(ctx, api, "spam_limit", 5);
        int window = cfg_int(ctx, api, "spam_window", 5);
        std::time_t now = std::time(nullptr);
        bool is_flood = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_flood.size() > 1024) g_flood.clear();
            auto& dq = g_flood[std::to_string(cid) + ":" + std::to_string(sid)];
            while (!dq.empty() && (now - dq.front()) >= window) {
                dq.pop_front();
            }
            dq.push_back(now);
            if (static_cast<int>(dq.size()) >= limit) {
                is_flood = true;
            }
        }
        if (is_flood) {
            punish(ctx, api, cid, mid, sid);
            return 0;
        }
    }

    // 4. Забаненные стикерпаки (только если список не пуст и текст пустой — стикеры не имеют текста)
    bool has_packs = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        has_packs = !g_cfg.banned_packs.empty();
    }
    if (has_packs && text.empty()) {
        long long pack_id = fetch_stickerset_id(ctx, api, cid, mid);
        if (pack_id != 0) {
            bool pack_banned = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                pack_banned = g_cfg.banned_packs.find(pack_id) != g_cfg.banned_packs.end();
            }
            if (pack_banned) {
                punish(ctx, api, cid, mid, sid);
                return 0;
            }
        }
    }

    return 0;
}

// ── .asall [off] ──────────────────────────────────────────────────────────────
static void cmd_asall(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? utf8_lower(trim(api->cmd_args(ctx))) : "";

    bool turn_off = (arg == "off" || arg == "0" || arg == "false" || arg == "выкл");
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (turn_off) {
            g_cfg.all_enabled = false;
            g_cfg.enabled_chats.clear();
            g_cfg.disabled_chats.clear();
        } else {
            g_cfg.all_enabled = true;
            g_cfg.disabled_chats.clear();
        }
    }
    save_cfg(ctx, api);

    if (turn_off) {
        reply_html(ctx, api, en
            ? "🛡 <b>ChatGuard disabled everywhere.</b>"
            : "🛡 <b>ChatGuard выключен во всех чатах и ЛС.</b>");
    } else {
        reply_html(ctx, api, en
            ? "🛡 <b>ChatGuard enabled for all groups and PMs.</b>\nUse <code>.asall off</code> to disable everywhere."
            : "🛡 <b>ChatGuard включён для всех групп и ЛС.</b>\nИспользуй <code>.asall off</code>, чтобы выключить везде.");
    }
}

// ── .astoggle ─────────────────────────────────────────────────────────────────
static void cmd_astoggle(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (cid == 0) return;

    bool now_on = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_cfg.all_enabled) {
            if (g_cfg.disabled_chats.erase(cid) > 0) {
                now_on = true;
            } else {
                g_cfg.disabled_chats.insert(cid);
                now_on = false;
            }
        } else {
            if (g_cfg.enabled_chats.erase(cid) > 0) {
                now_on = false;
            } else {
                g_cfg.enabled_chats.insert(cid);
                now_on = true;
            }
        }
    }
    save_cfg(ctx, api);

    if (now_on) {
        reply_html(ctx, api, en
            ? "✅ <b>ChatGuard enabled in this chat.</b>"
            : "✅ <b>Защита ChatGuard включена в этом чате.</b>");
    } else {
        reply_html(ctx, api, en
            ? "❌ <b>ChatGuard disabled in this chat.</b>"
            : "❌ <b>Защита ChatGuard выключена в этом чате.</b>");
    }
}

// ── .asadd <слово> ────────────────────────────────────────────────────────────
static void cmd_asadd(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string w = api->cmd_args ? utf8_lower(trim(api->cmd_args(ctx))) : "";
    if (w.empty()) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.asadd &lt;word&gt;</code>"
            : "❌ Укажи слово: <code>.asadd &lt;слово&gt;</code>");
        return;
    }
    bool inserted = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        inserted = g_cfg.banned_words.insert(w).second;
    }
    if (inserted) save_cfg(ctx, api);

    reply_html(ctx, api, inserted
        ? (en ? "✅ Added banned word: <code>" + html_escape(w) + "</code>"
              : "✅ Слово добавлено в бан: <code>" + html_escape(w) + "</code>")
        : (en ? "ℹ️ Word is already banned: <code>" + html_escape(w) + "</code>"
              : "ℹ️ Слово уже в списке: <code>" + html_escape(w) + "</code>"));
}

// ── .asdel <слово> ────────────────────────────────────────────────────────────
static void cmd_asdel(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string w = api->cmd_args ? utf8_lower(trim(api->cmd_args(ctx))) : "";
    if (w.empty()) {
        reply_html(ctx, api, en
            ? "❌ Usage: <code>.asdel &lt;word&gt;</code>"
            : "❌ Укажи слово: <code>.asdel &lt;слово&gt;</code>");
        return;
    }
    bool removed = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        removed = g_cfg.banned_words.erase(w) > 0;
    }
    if (removed) save_cfg(ctx, api);

    reply_html(ctx, api, removed
        ? (en ? "🗑 Removed banned word: <code>" + html_escape(w) + "</code>"
              : "🗑 Слово удалено из бана: <code>" + html_escape(w) + "</code>")
        : (en ? "ℹ️ Word not found: <code>" + html_escape(w) + "</code>"
              : "ℹ️ Слово не найдено: <code>" + html_escape(w) + "</code>"));
}

// ── .aslist ───────────────────────────────────────────────────────────────────
static void cmd_aslist(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;

    std::vector<std::string> words;
    bool all_on = false;
    bool here_on = is_chat_protected(cid);
    long long del_cnt = 0;
    size_t packs_cnt = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        all_on = g_cfg.all_enabled;
        del_cnt = g_cfg.deleted_count;
        packs_cnt = g_cfg.banned_packs.size();
        for (const auto& w : g_cfg.banned_words) words.push_back(w);
    }

    std::string out = en ? "🛡 <b>ChatGuard — Banned Words</b>\n" : "🛡 <b>ChatGuard — Запрещённые слова</b>\n";
    out += (en ? "• Global (.asall): " : "• Везде (.asall): ") + std::string(all_on ? "✅" : "❌") + "\n";
    out += (en ? "• This chat: " : "• Этот чат: ") + std::string(here_on ? "✅" : "❌") + "\n";
    out += (en ? "• Banned packs: " : "• Стикерпаков в бане: ") + std::to_string(packs_cnt)
        + (en ? " | Deleted: " : " | Удалено: ") + std::to_string(del_cnt) + "\n\n";

    if (words.empty()) {
        out += en ? "<i>Word list is empty.</i>" : "<i>Список запрещённых слов пуст.</i>";
    } else {
        int idx = 1;
        for (const auto& w : words) {
            out += std::to_string(idx++) + ". <code>" + html_escape(w) + "</code>\n";
        }
    }
    reply_html(ctx, api, out);
}

static long long parse_or_reply_pack_id(koto_ctx* ctx, const koto_api* api) {
    std::string arg = api->cmd_args ? trim(api->cmd_args(ctx)) : "";
    if (!arg.empty()) {
        char* endp = nullptr;
        long long id = std::strtoll(arg.c_str(), &endp, 10);
        if (endp && *endp == '\0' && id != 0) return id;
    }
    long long rmid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (rmid > 0 && cid != 0) {
        return fetch_stickerset_id(ctx, api, cid, rmid);
    }
    return 0;
}

// ── .aspack [id | reply] ──────────────────────────────────────────────────────
static void cmd_aspack(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long pack_id = parse_or_reply_pack_id(ctx, api);
    if (pack_id == 0) {
        reply_html(ctx, api, en
            ? "❌ Reply to a sticker or specify a numeric stickerpack ID: <code>.aspack &lt;id&gt;</code>"
            : "❌ Ответь на стикер или укажи числовой ID стикерпака: <code>.aspack &lt;id&gt;</code>");
        return;
    }

    bool inserted = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        inserted = g_cfg.banned_packs.insert(pack_id).second;
    }
    if (inserted) save_cfg(ctx, api);

    reply_html(ctx, api, inserted
        ? (en ? "✅ Stickerpack banned: <code>" + std::to_string(pack_id) + "</code>"
              : "✅ Стикерпак добавлен в бан: <code>" + std::to_string(pack_id) + "</code>")
        : (en ? "ℹ️ Stickerpack is already banned: <code>" + std::to_string(pack_id) + "</code>"
              : "ℹ️ Стикерпак уже в бане: <code>" + std::to_string(pack_id) + "</code>"));
}

// ── .aspackdel [id | reply] ───────────────────────────────────────────────────
static void cmd_aspackdel(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long pack_id = parse_or_reply_pack_id(ctx, api);
    if (pack_id == 0) {
        reply_html(ctx, api, en
            ? "❌ Reply to a sticker or specify a numeric stickerpack ID: <code>.aspackdel &lt;id&gt;</code>"
            : "❌ Ответь на стикер или укажи числовой ID стикерпака: <code>.aspackdel &lt;id&gt;</code>");
        return;
    }

    bool removed = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        removed = g_cfg.banned_packs.erase(pack_id) > 0;
    }
    if (removed) save_cfg(ctx, api);

    reply_html(ctx, api, removed
        ? (en ? "🗑 Stickerpack unbanned: <code>" + std::to_string(pack_id) + "</code>"
              : "🗑 Стикерпак убран из бана: <code>" + std::to_string(pack_id) + "</code>")
        : (en ? "ℹ️ Stickerpack not found in banlist: <code>" + std::to_string(pack_id) + "</code>"
              : "ℹ️ Стикерпак не найден в бане: <code>" + std::to_string(pack_id) + "</code>"));
}

// ── .aspacklist ───────────────────────────────────────────────────────────────
static void cmd_aspacklist(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    load_cfg(ctx, api);
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::vector<long long> packs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (long long id : g_cfg.banned_packs) packs.push_back(id);
    }

    std::string out = en ? "📦 <b>ChatGuard — Banned Stickerpacks</b>\n\n" : "📦 <b>ChatGuard — Забаненные стикерпаки</b>\n\n";
    if (packs.empty()) {
        out += en ? "<i>No banned stickerpacks.</i>" : "<i>Список забаненных стикерпаков пуст.</i>";
    } else {
        int idx = 1;
        for (long long id : packs) {
            out += std::to_string(idx++) + ". <code>" + std::to_string(id) + "</code>\n";
        }
    }
    reply_html(ctx, api, out);
}

static const koto_command COMMANDS[] = {
    {"asall",      cmd_asall,      KOTO_LEVEL_OWNER, "[ru] Включить защиту для всех групп и ЛС (аргумент off чтобы выключить везде). [en] Enable guard for all groups and PMs (pass off to disable everywhere).", "[off]"},
    {"astoggle",   cmd_astoggle,   KOTO_LEVEL_OWNER, "[ru] Включить или выключить защиту в этом чате. [en] Toggle guard in current chat.", nullptr},
    {"asadd",      cmd_asadd,      KOTO_LEVEL_OWNER, "[ru] Добавить запрещённое слово. [en] Add banned word.", "<word>"},
    {"asdel",      cmd_asdel,      KOTO_LEVEL_OWNER, "[ru] Удалить запрещённое слово. [en] Remove banned word.", "<word>"},
    {"aslist",     cmd_aslist,     KOTO_LEVEL_OWNER, "[ru] Показать список запрещённых слов и статус. [en] Show banned words list and status.", nullptr},
    {"aspack",     cmd_aspack,     KOTO_LEVEL_OWNER, "[ru] Добавить стикерпак в бан (ответом на стикер или по id). [en] Ban stickerpack (reply to sticker or by id).", "[id]"},
    {"aspackdel",  cmd_aspackdel,  KOTO_LEVEL_OWNER, "[ru] Убрать стикерпак из бана (ответом на стикер или по id). [en] Unban stickerpack (reply to sticker or by id).", "[id]"},
    {"aspacklist", cmd_aspacklist, KOTO_LEVEL_OWNER, "[ru] Список забаненных ID стикерпаков. [en] List banned stickerpack IDs.", nullptr},
};

static const koto_setting_field SETTINGS[] = {
    {"block_links",   "[ru] Удалять ссылки (http/t.me/www) [en] Delete links", KOTO_FIELD_BOOL, "true", nullptr},
    {"anti_spam",     "[ru] Антиспам/антифлуд [en] Anti-spam / anti-flood", KOTO_FIELD_BOOL, "true", nullptr},
    {"spam_limit",    "[ru] Порог сообщений для антиспама [en] Max messages per window", KOTO_FIELD_INT, "5", nullptr},
    {"spam_window",   "[ru] Окно антиспама в секундах [en] Anti-spam window in seconds", KOTO_FIELD_INT, "5", nullptr},
    {"action",        "[ru] Действие: delete / mute / kick / ban [en] Action: delete / mute / kick / ban", KOTO_FIELD_STR, "delete", nullptr},
    {"mute_sec",      "[ru] Длительность мута в секундах [en] Mute duration in seconds", KOTO_FIELD_INT, "300", nullptr},
    {"ignore_admins", "[ru] Игнорировать владельца и доверенных [en] Ignore owner and trusted users", KOTO_FIELD_BOOL, "true", nullptr},
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "chatguard",
    "[ru] Защита чатов и ЛС от спама, ссылок, стикерпаков и запрещённых слов (порт ChatGuard by @KaguraReMM). [en] Protect groups and PMs from spam, links, stickerpacks, and banned words.",
    VERSION,
    121,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    on_watch_in,
    KOTO_WATCH_INCOMING,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/chatguard.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register() {
    return &MODULE;
}
