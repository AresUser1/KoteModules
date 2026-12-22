// twinsync.cpp — Синхронная армия твинков: сообщения, реплаи, реакции и режим «Жди меня» (5 мин).
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122 / Layer 237: account_id + telegram.messages.react.v1 + KOTO_WATCH_REACTIONS).
// Команды:
// • .tsay <текст> (алиас .twrite) — удаляет команду и каждый аккаунт синхронно пишет <текст>
//   (если вызвано реплаем — все аккаунты отвечают реплаем на это же сообщение!)
// • .tlike <эмодзи | premium_emoji> (реплаем) — удаляет команду и все аккаунты ставят такую же реакцию
// • .twait (алиасы .tfollow, .жди) — режим «Жди меня» на 5 минут: любую реакцию (даже Premium!),
//   которую ты поставишь в этом чате (или на реплай-сообщение), все твинки сразу повторяют!
// • .twaitstop — выключить режим «Жди меня» досрочно
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "twinsync";
constexpr const char* MODULE_VERSION = "1.0.2";

struct TwinInfo {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
};

struct WaitSession {
    bool active = false;
    bool one_shot = true;
    long long chat_id = 0;
    int target_msg_id = 0; // 0 = любое сообщение в chat_id
    long long expires_at = 0;
    std::set<std::string> applied_keys; // дедупликация "msg_id:react_key"
};

static std::mutex g_wait_mtx;
static WaitSession g_wait;

static std::string trim_str(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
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
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static std::vector<TwinInfo> get_accounts(koto_ctx* ctx, const koto_api* api, bool include_main) {
    std::vector<TwinInfo> out;
    if (!api || !api->get_twins_json) return out;
    std::vector<char> buf(32768, 0);
    int n = api->get_twins_json(ctx, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return out;
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(n)), nullptr, false);
    if (!j.is_array()) return out;

    std::vector<TwinInfo> twins;
    for (const auto& item : j) {
        if (!item.is_object()) continue;
        TwinInfo ti;
        ti.uid = item.value("uid", 0LL);
        ti.name = item.value("name", std::string{});
        ti.is_main = item.value("is_main", false);
        ti.online = item.value("online", false);
        if (ti.uid == 0 || !ti.online) continue;
        if (ti.is_main) {
            if (include_main) out.push_back(std::move(ti));
        } else {
            twins.push_back(std::move(ti));
        }
    }
    for (auto& t : twins) out.push_back(std::move(t));
    return out;
}

static int get_current_topic_id(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->host_call_json) return 0;
    char buf[4096] = {0};
    int n = api->host_call_json(ctx, "koto.msg_meta.v1", "{}", buf, sizeof(buf) - 1);
    if (n <= 0) return 0;
    auto j = json::parse(std::string(buf, static_cast<size_t>(std::min<int>(n, sizeof(buf) - 1))), nullptr, false);
    return j.is_object() ? j.value("topic_id", 0) : 0;
}

static long long extract_first_custom_emoji_id(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->msg_entity_count || !api->msg_entity) return 0;
    int cnt = api->msg_entity_count(ctx);
    for (int i = 0; i < cnt; ++i) {
        int type = 0, off = 0, len = 0;
        long long doc_id = 0;
        char url[128] = {0};
        if (api->msg_entity(ctx, i, &type, &off, &len, &doc_id, url, sizeof(url) - 1) == 1) {
            if (type == KOTO_ENT_CUSTOM_EMOJI && doc_id != 0) return doc_id;
        }
    }
    return 0;
}

// ── 1. Команда .tsay / .twrite <текст> (с поддержкой реплая и топиков) ───────
static void cmd_tsay(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string text = raw ? trim_str(raw) : "";
    if (text.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "ℹ️ Usage: .tsay <text> (or reply to a message)" : "ℹ️ Использование: .tsay <текст> (или реплаем на сообщение)");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long reply_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    int topic_id = get_current_topic_id(ctx, api);
    bool include_main = get_cfg_bool(ctx, api, "include_main_say", true);
    int delay_ms = get_cfg_int(ctx, api, "delay_ms", 120, 0, 5000);

    // Сразу удаляем исходную команду!
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }

    auto accounts = get_accounts(ctx, api, include_main);
    for (size_t i = 0; i < accounts.size(); ++i) {
        json req = {
            {"chat_id", cid},
            {"text", text},
            {"no_webpage", true},
            {"account_id", accounts[i].uid}
        };
        if (reply_id > 0) req["reply_to_msg_id"] = static_cast<int>(reply_id);
        if (topic_id > 0) req["topic_id"] = topic_id;
        koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        if (delay_ms > 0 && i + 1 < accounts.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
    }
}

// ── 2. Команда .tlike <эмодзи | premium_emoji> (реплаем на сообщение) ────────
static void cmd_tlike(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long reply_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    if (reply_id <= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "ℹ️ Reply to a message: .tlike 🔥" : "ℹ️ Ответь на сообщение: .tlike 🔥");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw ? trim_str(raw) : "";
    long long custom_doc_id = extract_first_custom_emoji_id(ctx, api);
    std::string emoji_str;
    if (custom_doc_id == 0) {
        if (!arg.empty() && std::all_of(arg.begin(), arg.end(), [](unsigned char c) { return std::isdigit(c); }) && arg.size() >= 10) {
            custom_doc_id = std::atoll(arg.c_str());
        } else {
            emoji_str = arg;
        }
    }
    if (custom_doc_id == 0 && emoji_str.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify an emoji." : "❌ Укажи эмодзи реакции.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Удаляем команду
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }

    bool include_main = get_cfg_bool(ctx, api, "include_main_react", true);
    int delay_ms = get_cfg_int(ctx, api, "delay_ms", 120, 0, 5000);
    auto accounts = get_accounts(ctx, api, include_main);

    for (size_t i = 0; i < accounts.size(); ++i) {
        json req = {
            {"chat_id", cid},
            {"msg_id", static_cast<int>(reply_id)},
            {"account_id", accounts[i].uid}
        };
        if (custom_doc_id != 0) req["document_id"] = custom_doc_id;
        else req["emoji"] = emoji_str;
        koto::services::call(ctx, api, "telegram.messages.react.v1", req.dump());
        if (delay_ms > 0 && i + 1 < accounts.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
    }
}

// ── 3. Команда .twait / .tfollow / .жди (режим «Жди меня» на 5 минут!) ───────
static void cmd_twait(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int target_mid = static_cast<int>(api->reply_msg_id ? api->reply_msg_id(ctx) : 0);
    int wait_sec = get_cfg_int(ctx, api, "wait_seconds", 300, 15, 3600);
    bool one_shot = get_cfg_bool(ctx, api, "wait_oneshot", true);
    const char* raw_arg = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw_arg ? trim_str(raw_arg) : "";
    if (arg == "multi" || arg == "loop" || arg == "all") one_shot = false;
    else if (arg == "once" || arg == "1") one_shot = true;
    long long now = static_cast<long long>(std::time(nullptr));

    {
        std::lock_guard<std::mutex> lk(g_wait_mtx);
        g_wait.active = true;
        g_wait.one_shot = one_shot;
        g_wait.chat_id = cid;
        g_wait.target_msg_id = target_mid;
        g_wait.expires_at = now + wait_sec;
        g_wait.applied_keys.clear();
    }

    // Удаляем команду из чата, чтобы не палиться, и пишем подтверждение в Избранное!
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (me > 0) {
        std::string info = en
            ? ("👀 TwinSync waiting for your reaction (up to " + std::to_string(wait_sec / 60) + "m" +
               (one_shot ? ", one-shot" : ", multi") + ") in chat " + std::to_string(cid) +
               (target_mid > 0 ? (" (msg #" + std::to_string(target_mid) + ")") : " (any message)") +
               (one_shot ? ". Tap any reaction (even Premium) — all twins will press it and stop!"
                         : ". Tap any reactions (even Premium) — all twins will mirror them!"))
            : ("👀 Твинки ждут твою реакцию (таймаут " + std::to_string(wait_sec / 60) + " мин" +
               (one_shot ? ", на 1 реакцию" : ", режим серии") + ") в чате " + std::to_string(cid) +
               (target_mid > 0 ? (" (сообщение #" + std::to_string(target_mid) + ")") : " (любое сообщение)") +
               (one_shot ? ". Поставь нужную реакцию (даже Premium) — все твинки сразу нажмут её и отключатся!"
                         : ". Ставь любые реакции (даже Premium) — все твинки будут сразу повторять их!"));
        api->c_reset(ctx);
        api->c_text(ctx, info.c_str());
        api->c_send(ctx, me, KOTO_NO_LINK_PREVIEW);
    }
}

static void cmd_twaitstop(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    {
        std::lock_guard<std::mutex> lk(g_wait_mtx);
        g_wait.active = false;
        g_wait.applied_keys.clear();
    }
    api->c_reset(ctx);
    api->c_text(ctx, en ? "⏹ TwinSync wait mode stopped." : "⏹ Режим «Жди меня» остановлен.");
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Watcher (KOTO_WATCH_REACTIONS): перехват твоей реакции в режиме «Жди меня»
static int on_watch(koto_ctx* ctx, const koto_api* api) {
    long long now = static_cast<long long>(std::time(nullptr));
    long long watch_cid = 0;
    int watch_mid = 0;
    {
        std::lock_guard<std::mutex> lk(g_wait_mtx);
        if (!g_wait.active) return 0;
        if (now > g_wait.expires_at) {
            g_wait.active = false;
            g_wait.applied_keys.clear();
            return 0;
        }
        watch_cid = g_wait.chat_id;
        watch_mid = g_wait.target_msg_id;
    }

    const char* raw = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw || raw[0] != '{') return 0;

    auto ev = json::parse(raw, nullptr, false);
    if (!ev.is_object() || ev.value("event", "") != "message_reactions") return 0;

    long long ev_cid = ev.value("chat_id", 0LL);
    int ev_mid = ev.value("msg_id", 0);
    if (ev_cid == 0 || ev_mid <= 0) return 0;
    if (watch_cid != 0 && ev_cid != watch_cid) return 0;
    if (watch_mid > 0 && ev_mid != watch_mid) return 0;

    if (!ev.contains("reactions") || !ev["reactions"].is_object()) return 0;
    const auto& rxs = ev["reactions"];
    if (!rxs.contains("results") || !rxs["results"].is_array()) return 0;

    // Находим реакцию с максимальным chosen_order — это именно та реакция, которую поставила ОСНОВА!
    int best_order = -1;
    long long chosen_doc_id = 0;
    std::string chosen_emoji;

    for (const auto& rc : rxs["results"]) {
        if (!rc.is_object() || !rc.contains("chosen_order") || !rc["chosen_order"].is_number_integer()) continue;
        int ord = rc["chosen_order"].get<int>();
        if (ord >= best_order && rc.contains("reaction") && rc["reaction"].is_object()) {
            const auto& r = rc["reaction"];
            std::string rtype = r.value("_", "");
            if (rtype == "reactionCustomEmoji" && r.contains("document_id") && r["document_id"].is_number_integer()) {
                best_order = ord;
                chosen_doc_id = r["document_id"].get<long long>();
                chosen_emoji.clear();
            } else if (rtype == "reactionEmoji" && r.contains("emoticon") && r["emoticon"].is_string()) {
                best_order = ord;
                chosen_doc_id = 0;
                chosen_emoji = r["emoticon"].get<std::string>();
            }
        }
    }

    if (best_order < 0 || (chosen_doc_id == 0 && chosen_emoji.empty())) return 0;

    std::string dedup_key = std::to_string(ev_mid) + ":" + (chosen_doc_id != 0 ? ("doc:" + std::to_string(chosen_doc_id)) : ("emo:" + chosen_emoji));
    {
        std::lock_guard<std::mutex> lk(g_wait_mtx);
        if (!g_wait.active) return 0;
        if (g_wait.applied_keys.count(dedup_key)) return 0;
        g_wait.applied_keys.insert(dedup_key);
        if (g_wait.one_shot) {
            // Одноразовый режим: поймали нужную реакцию — сразу снимаем ожидание!
            g_wait.active = false;
            g_wait.applied_keys.clear();
        }
    }

    int delay_ms = get_cfg_int(ctx, api, "delay_ms", 120, 0, 5000);
    // Ставим только с твинков (основа уже поставила эту реакцию!)
    auto twins = get_accounts(ctx, api, /*include_main=*/false);
    for (size_t i = 0; i < twins.size(); ++i) {
        json req = {
            {"chat_id", ev_cid},
            {"msg_id", ev_mid},
            {"account_id", twins[i].uid}
        };
        if (chosen_doc_id != 0) req["document_id"] = chosen_doc_id;
        else req["emoji"] = chosen_emoji;
        koto::services::call(ctx, api, "telegram.messages.react.v1", req.dump());
        if (delay_ms > 0 && i + 1 < twins.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
    }
    return 0;
}

static const koto_setting_field SETTINGS[] = {
    {
        "include_main_say",
        "[ru] Отправлять текст в .tsay также с основы [en] Also send message from main account in .tsay",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    },
    {
        "include_main_react",
        "[ru] Ставить реакцию в .tlike также с основы (первой) [en] Also react from main account first in .tlike",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    },
    {
        "delay_ms",
        "[ru] Пауза между твинками в мс (по умолчанию 120) [en] Delay between twins in ms (default 120)",
        KOTO_FIELD_INT,
        "120",
        nullptr
    },
    {
        "wait_seconds",
        "[ru] Таймаут ожидания реакции в .twait в секундах (по умолчанию 300 = 5 мин) [en] Reaction wait timeout in .twait in seconds (default 300 = 5m)",
        KOTO_FIELD_INT,
        "300",
        nullptr
    },
    {
        "wait_oneshot",
        "[ru] Автоматически отключать .twait после первой поставленной реакции (1 = да, 0 = повторять все до конца таймаута) [en] Auto-disarm .twait after the first reaction (1 = one-shot, 0 = multi)",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"tsay",      &cmd_tsay,      KOTO_LEVEL_OWNER, "[ru] Синхронно написать текст со всех твинков (команда удаляется, поддерживает реплай) [en] Sync-send text from all twins (deletes command, supports reply)", "<text>"},
    {"twrite",    &cmd_tsay,      KOTO_LEVEL_OWNER, "[ru] Алиас для .tsay [en] Alias for .tsay", "<text>"},
    {"tlike",     &cmd_tlike,     KOTO_LEVEL_OWNER, "[ru] Реплаем: поставить реакцию (обычную или Premium) со всех аккаунтов [en] Reply: react (standard or Premium) from all accounts", "<emoji>"},
    {"twait",     &cmd_twait,     KOTO_LEVEL_OWNER, "[ru] Ждать твою реакцию (до 5 мин): поставишь любую (даже Premium) — твинки сразу нажмут её и отключатся (.twait multi — серия) [en] Wait for your next reaction (up to 5m, one-shot): twins press it immediately (.twait multi for series)", "[reply | multi]"},
    {"tfollow",   &cmd_twait,     KOTO_LEVEL_OWNER, "[ru] Алиас для .twait [en] Alias for .twait", "[reply]"},
    {"twaitstop", &cmd_twaitstop, KOTO_LEVEL_OWNER, "[ru] Остановить режим «Жди меня» [en] Stop wait-for-me mode", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Синхронное управление твинками: .tsay (сообщения/реплаи), .tlike (реакции) и .twait (5-мин режим «Жди меня» для копирования даже Premium-реакций без према). [en] Synchronized twins: .tsay (messages/replies), .tlike (reactions), and .twait (5m mirror mode for copying even Premium reactions).",
    MODULE_VERSION,
    122,
    KOTO_MOD_NO_TWIN,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_REACTIONS,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/twinsync.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
