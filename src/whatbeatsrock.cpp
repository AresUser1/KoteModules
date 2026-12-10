// whatbeatsrock.cpp — Бесконечные «Камень-ножницы-бумага» с ИИ (WhatBeatsRock v1.1.0) для Kotogram (C++ ABI 3).
// Портировано из whatbeatsrock.py (by @H_SunMods / whatbeatsrock.com) для Kotogram (by Kote).
// • .wbr — начать новую игру (🪨 камень / rock)
// • .wbr <догадка> или просто реплай на сообщение игры — сделать ход
// • Автоперевод объяснения ИИ на русский через telegram.messages.translate.v1 (Host 121+) без ломающих prompt-инъекций
// • Поддержка кастомного шаблона сообщения в .cfg (custom_message) и сохранение рекорда (best_score)
// • Полная RU / EN локализация

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>

namespace {

using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "whatbeatsrock";
constexpr const char* MODULE_VERSION = "1.1.0";
constexpr const char* API_URL        = "https://www.whatbeatsrock.com/api/vs";

struct WbrGame {
    long long chat_id = 0;
    long long msg_id = 0;
    long long owner_id = 0;
    std::string gid;
    std::string item = "rock";
    std::string display_item = "камень";
    std::string emoji = "🪨";
    std::string reason;
    int score = 0;
    bool game_over = false;
    time_t updated = 0;
};

static std::mutex g_mtx;
static std::unordered_map<long long, WbrGame> g_games; // chat_id -> game

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string gen_uuid() {
    std::random_device rd;
    std::mt19937_64 rng(rd() ^ static_cast<uint64_t>(time(nullptr)));
    const char* hex = "0123456789abcdef";
    std::string u = "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx";
    for (char& c : u) {
        if (c == 'x') c = hex[rng() & 15];
        else if (c == 'y') c = hex[(rng() & 3) | 8];
    }
    return u;
}

static bool has_cyrillic(const std::string& s) {
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xD0 || c == 0xD1) return true;
    }
    return false;
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key) {
    if (!api || !api->cfg_get) return "";
    char buf[1024] = {0};
    if (api->cfg_get(ctx, key, buf, sizeof(buf) - 1) > 0 && buf[0]) return std::string(buf);
    return "";
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def_val) {
    char buf[32] = {0};
    if (api->cfg_get && api->cfg_get(ctx, key, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::strcmp(buf, "0") != 0 && std::strcmp(buf, "false") != 0;
    }
    return def_val;
}

static int get_best_score(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_get_int) return 0;
    return (int)api->db_get_int(ctx, "wbr_best_score", 0);
}

static void update_best_score(koto_ctx* ctx, const koto_api* api, int score) {
    if (!api || !api->db_set_int) return;
    if (score > get_best_score(ctx, api)) {
        api->db_set_int(ctx, "wbr_best_score", score);
    }
}

static std::string translate_if_needed(koto_ctx* ctx, const koto_api* api, const std::string& text, bool en) {
    if (en || text.empty() || has_cyrillic(text)) return text;
    if (!get_cfg_bool(ctx, api, "auto_translate", true)) return text;
    if (!koto::services::available(ctx, api, 121)) return text;
    std::string resp = koto::services::messages_translate(ctx, api, text, "ru");
    auto j = json::parse(resp, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        std::string tr = j.value("text", std::string());
        if (!tr.empty()) return tr;
    }
    return text;
}

static std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

static void render_wbr(koto_ctx* ctx, const koto_api* api, const WbrGame& g) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    int best = get_best_score(ctx, api);
    std::string custom = get_cfg_str(ctx, api, "custom_message");

    api->c_reset(ctx);
    if (!custom.empty()) {
        std::string msg = custom;
        msg = replace_all(msg, "{item}", g.display_item);
        msg = replace_all(msg, "{emoji}", g.emoji);
        msg = replace_all(msg, "{reason}", g.reason);
        msg = replace_all(msg, "{score}", std::to_string(g.score));
        api->c_text(ctx, msg.c_str());
    } else {
        if (g.game_over) {
            api->c_fmt(ctx, en ? "💀 Game Over — WhatBeatsRock\n\n" : "💀 Игра окончена — WhatBeatsRock\n\n", KOTO_ENT_BOLD);
        } else {
            api->c_fmt(ctx, en ? "🪨 What beats:\n" : "🪨 Что бьёт:\n", KOTO_ENT_BOLD);
            api->c_text(ctx, (g.emoji + " ").c_str());
            api->c_fmt(ctx, (g.display_item + "?").c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, "\n\n");
        }
        if (!g.reason.empty()) {
            api->c_fmt(ctx, g.reason.c_str(), KOTO_ENT_BLOCKQUOTE);
            api->c_text(ctx, "\n\n");
        }
        std::string stats = (en ? "🏆 Score: " : "🏆 Счёт: ") + std::to_string(g.score) +
                            (en ? "  |  Best: " : "  |  Рекорд: ") + std::to_string(best) + "\n";
        api->c_fmt(ctx, stats.c_str(), KOTO_ENT_BOLD);
        if (!g.game_over) {
            api->c_fmt(ctx, en ? "Reply to this message or type: .wbr <guess>"
                               : "Ответьте на это сообщение или напишите: .wbr <догадка>", KOTO_ENT_ITALIC);
        }
    }

    std::string cid_s = std::to_string(g.chat_id);
    if (api->c_button_ex) {
        api->c_button_ex(ctx, en ? "🔄 New game" : "🔄 Заново", ("wbr:new:" + cid_s).c_str(), 1, KOTO_BTN_SUCCESS, 0);
        api->c_button_ex(ctx, en ? "❌ Close" : "❌ Закрыть", ("wbr:close:" + cid_s).c_str(), 0, KOTO_BTN_DANGER, 0);
    } else {
        api->c_button(ctx, en ? "🔄 New game" : "🔄 Заново", ("wbr:new:" + cid_s).c_str(), 1);
        api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", ("wbr:close:" + cid_s).c_str(), 0);
    }
}

static bool query_wbr_api(koto_ctx* ctx, const koto_api* api,
                          const std::string& prev_item, const std::string& guess, const std::string& gid,
                          bool& wins, std::string& emoji, std::string& reason, std::string& err) {
    json payload = {
        {"prev", prev_item},
        {"guess", guess},
        {"gid", gid}
    };
    std::string body = payload.dump();

    std::string resp;
    if (koto::services::available(ctx, api, 121)) {
        json req = {
            {"method", "POST"},
            {"url", API_URL},
            {"headers", {
                {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/131.0.0.0 Safari/537.36"},
                {"Accept", "*/*"},
                {"Content-Type", "application/json"},
                {"Origin", "https://www.whatbeatsrock.com"},
                {"Referer", "https://www.whatbeatsrock.com/"}
            }},
            {"body", body},
            {"timeout_ms", 20000}
        };
        std::string raw = koto::services::http_request(ctx, api, req.dump());
        auto rj = json::parse(raw, nullptr, false);
        if (rj.is_object() && rj.value("ok", false)) {
            resp = rj.value("body", std::string());
        } else {
            err = rj.is_object() ? rj.value("error", std::string("http_error")) : "http_error";
        }
    }
    if (resp.empty() && api->http_post) {
        std::vector<char> buf(65536, 0);
        const char* hdrs = "Content-Type: application/json\r\nOrigin: https://www.whatbeatsrock.com\r\nReferer: https://www.whatbeatsrock.com/\r\n";
        int n = api->http_post(ctx, API_URL, body.c_str(), hdrs, reinterpret_cast<unsigned char*>(buf.data()), (int)buf.size() - 1);
        if (n > 0) resp.assign(buf.data(), n);
    }
    if (resp.empty()) {
        if (err.empty()) err = "empty_response";
        return false;
    }

    auto j = json::parse(resp, nullptr, false);
    if (!j.is_object() || !j.contains("data") || !j["data"].is_object()) {
        err = j.is_object() ? j.value("error", std::string("invalid_json")) : "invalid_json";
        return false;
    }
    const auto& d = j["data"];
    wins   = d.value("guess_wins", false);
    emoji  = d.value("guess_emoji", std::string("✨"));
    reason = d.value("reason", std::string());
    return true;
}

static void process_guess(koto_ctx* ctx, const koto_api* api, WbrGame& g, const std::string& guess, bool edit_game_msg) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    bool wins = false;
    std::string emoji, reason, err;

    if (!query_wbr_api(ctx, api, g.item, guess, g.gid, wins, emoji, reason, err)) {
        g.reason = (en ? "API error: " : "Ошибка API: ") + err;
    } else {
        std::string tr_reason = translate_if_needed(ctx, api, reason, en);
        if (wins) {
            g.item = guess;
            g.display_item = guess;
            g.emoji = emoji.empty() ? "✨" : emoji;
            g.reason = tr_reason;
            g.score += 1;
            g.game_over = false;
            update_best_score(ctx, api, g.score);
        } else {
            g.reason = tr_reason;
            g.game_over = true;
            update_best_score(ctx, api, g.score);
        }
    }
    g.updated = time(nullptr);
    render_wbr(ctx, api, g);

    if (edit_game_msg && g.msg_id > 0) {
        api->c_edit_message(ctx, g.chat_id, g.msg_id, KOTO_NO_LINK_PREVIEW);
    } else if (api->is_outgoing(ctx)) {
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    } else {
        api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
    }
}

// ── Команда .wbr ─────────────────────────────────────────────────────────────

static void cmd_wbr(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string guess = raw ? trim_str(raw) : "";

    WbrGame g;
    if (guess.empty()) {
        // Старт новой игры
        g.chat_id = cid;
        g.owner_id = sender;
        g.gid = gen_uuid();
        g.item = en ? "rock" : "камень";
        g.display_item = en ? "rock" : "камень";
        g.emoji = "🪨";
        g.score = 0;
        g.game_over = false;
        g.updated = time(nullptr);
        long long mid = api->msg_id ? api->msg_id(ctx) : 0;
        g.msg_id = mid;

        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games[cid] = g;
        }
        render_wbr(ctx, api, g);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Ход командой .wbr <догадка>
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_games.find(cid);
        if (it == g_games.end() || it->second.game_over) {
            g.chat_id = cid;
            g.owner_id = sender;
            g.gid = gen_uuid();
            g.item = en ? "rock" : "камень";
            g.display_item = g.item;
            g.emoji = "🪨";
        } else {
            g = it->second;
        }
    }

    api->c_reset(ctx);
    api->c_text(ctx, en ? "🤔 Asking AI..." : "🤔 Спрашиваю ИИ...");
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);

    process_guess(ctx, api, g, guess, false);
    if (api->msg_id && api->is_outgoing(ctx)) {
        g.msg_id = api->msg_id(ctx);
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_games[cid] = g;
    }
}

// ── Watcher: ходы простым реплаем на сообщение игры ──────────────────────────

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!api->reply_msg_id || !api->msg_text) return 0;
    long long rmid = api->reply_msg_id(ctx);
    if (rmid <= 0) return 0;

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    const char* raw = api->msg_text(ctx);
    if (!raw || !raw[0]) return 0;
    std::string guess = trim_str(raw);
    if (guess.empty() || guess[0] == '.' || guess[0] == '/' || guess[0] == '!') return 0;
    if (guess.size() > 80) return 0;

    WbrGame g;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_games.find(cid);
        if (it == g_games.end() || it->second.game_over) return 0;
        if (it->second.msg_id <= 0 || std::abs(it->second.msg_id - rmid) > 3) return 0;
        g = it->second;
        g.msg_id = rmid;
    }

    process_guess(ctx, api, g, guess, true);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_games[cid] = g;
    }
    return 1;
}

// ── Callback инлайн-кнопок ───────────────────────────────────────────────────

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw || std::strncmp(raw, "wbr:", 4) != 0) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string data(raw);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;

    if (data.rfind("wbr:close:", 0) == 0) {
        long long gcid = std::atoll(data.c_str() + 10);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games.erase(gcid ? gcid : cid);
        }
        if (api->cb_answer) api->cb_answer(ctx, en ? "Closed" : "Закрыто", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }

    if (data.rfind("wbr:new:", 0) == 0) {
        long long gcid = std::atoll(data.c_str() + 8);
        if (gcid == 0) gcid = cid;

        WbrGame g;
        g.chat_id = gcid;
        g.msg_id = mid;
        g.owner_id = sender;
        g.gid = gen_uuid();
        g.item = en ? "rock" : "камень";
        g.display_item = g.item;
        g.emoji = "🪨";
        g.score = 0;
        g.game_over = false;
        g.updated = time(nullptr);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games[gcid] = g;
        }
        if (api->cb_answer) api->cb_answer(ctx, en ? "New game!" : "Новая игра!", 0);
        render_wbr(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
    }
}

static const koto_setting_field SETTINGS[] = {
    {"auto_translate", "[ru] Автоперевод объяснений ИИ на русский (Host 121+) [en] Auto-translate AI reasons to Russian (Host 121+)", KOTO_FIELD_BOOL, "1", nullptr},
    {"custom_message", "[ru] Кастомный шаблон сообщения ({item}, {emoji}, {reason}, {score}) [en] Custom inline message template ({item}, {emoji}, {reason}, {score})", KOTO_FIELD_STR, "", nullptr},
};

static const koto_command COMMANDS[] = {
    {"wbr", &cmd_wbr, KOTO_LEVEL_ALL, "[ru] Игра WhatBeatsRock: что бьёт камень (с ИИ) [en] WhatBeatsRock AI game", "[guess]"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] WhatBeatsRock — бесконечные камень-ножницы-бумага с ИИ (whatbeatsrock.com), реплай-ходы, рекорд и автоперевод. [en] WhatBeatsRock — endless AI rock-paper-scissors game (whatbeatsrock.com).",
    MODULE_VERSION,
    60,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_ALL,
    &on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/whatbeatsrock.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
