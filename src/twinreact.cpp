// twinreact.cpp — Накрутка реакций на посты в ТГК и чатах с твинков (в т. ч. Premium-эмодзи).
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122 / Layer 237: telegram.messages.react.v1 + account_id).
// Команды:
// • .treact <ссылка_на_пост> <эмодзи | custom_emoji | doc_id> (или реплаем: .treact <эмодзи>)
// • .treactclear <ссылка_на_пост> (или реплаем) — снять реакции со всех твинков
// Хитрость для Premium-реакций: если включён include_main=1 (по умолчанию), сначала реакцию
// ставит основа (с Premium), после чего даже обычные твинки без Premium могут нажать на неё!
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "twinreact";
constexpr const char* MODULE_VERSION = "1.0.0";

struct TwinInfo {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
};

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

    // Сначала основа (если include_main), чтобы она поставила Premium-реакцию первой!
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

struct PostTarget {
    long long chat_id = 0;
    std::string username; // для публичных ссылок t.me/<username>/<msg_id>
    int msg_id = 0;
    bool valid = false;
};

static PostTarget parse_post_link(const std::string& token) {
    PostTarget pt;
    try {
        // Приватная ссылка: t.me/c/1234567890/456 или t.me/c/1234567890/40/456
        std::smatch m;
        std::regex re_priv(R"((?:https?://)?t\.me/c/(\d+)/(?:\d+/)?(\d+))");
        if (std::regex_search(token, m, re_priv)) {
            long long raw_id = std::atoll(m[1].str().c_str());
            pt.chat_id = -1000000000000LL - raw_id;
            pt.msg_id = std::atoi(m[2].str().c_str());
            pt.valid = (raw_id > 0 && pt.msg_id > 0);
            return pt;
        }
        // Публичная ссылка: t.me/username/456 или t.me/username/40/456
        std::regex re_pub(R"((?:https?://)?t\.me/([A-Za-z0-9_]{3,})/(?:\d+/)?(\d+))");
        if (std::regex_search(token, m, re_pub)) {
            pt.username = m[1].str();
            pt.msg_id = std::atoi(m[2].str().c_str());
            pt.valid = (!pt.username.empty() && pt.msg_id > 0);
            return pt;
        }
    } catch (...) {}
    return pt;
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

static void reply_text(koto_ctx* ctx, const koto_api* api, const std::string& text) {
    api->c_reset(ctx);
    api->c_text(ctx, text.c_str());
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void run_react(koto_ctx* ctx, const koto_api* api, bool clear_mode) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!koto::services::available(ctx, api, 122)) {
        reply_text(ctx, api, en ? "❌ Requires KoteLoader v0.4.25+ (Host 122)." : "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        return;
    }

    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw ? trim_str(raw) : "";

    // Разбиваем аргументы на токены
    std::vector<std::string> tokens;
    {
        std::istringstream iss(args);
        std::string t;
        while (iss >> t) tokens.push_back(t);
    }

    PostTarget pt;
    std::string react_arg;

    if (!tokens.empty() && tokens[0].find("t.me/") != std::string::npos) {
        pt = parse_post_link(tokens[0]);
        if (tokens.size() >= 2) react_arg = tokens[1];
    } else {
        long long rid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
        if (rid > 0) {
            pt.chat_id = api->chat_id ? api->chat_id(ctx) : 0;
            pt.msg_id = static_cast<int>(rid);
            pt.valid = (pt.chat_id != 0 && pt.msg_id > 0);
            if (!tokens.empty()) react_arg = tokens[0];
        }
    }

    if (!pt.valid) {
        reply_text(ctx, api, en
            ? "ℹ️ Usage:\n• .treact https://t.me/channel/123 🔥\n• .treact https://t.me/channel/123 <premium_emoji>\n• Reply to a post: .treact 🔥"
            : "ℹ️ Использование:\n• .treact https://t.me/channel/123 🔥\n• .treact https://t.me/channel/123 <премиум_эмодзи>\n• Реплаем на пост: .treact 🔥");
        return;
    }

    long long custom_doc_id = 0;
    std::string emoji_str;
    if (!clear_mode) {
        custom_doc_id = extract_first_custom_emoji_id(ctx, api);
        if (custom_doc_id == 0) {
            if (!react_arg.empty() && std::all_of(react_arg.begin(), react_arg.end(), [](unsigned char c) { return std::isdigit(c); }) && react_arg.size() >= 10) {
                custom_doc_id = std::atoll(react_arg.c_str());
            } else if (!react_arg.empty()) {
                emoji_str = react_arg;
            }
        }
        if (custom_doc_id == 0 && emoji_str.empty()) {
            reply_text(ctx, api, en ? "❌ Specify an emoji or custom emoji." : "❌ Укажи эмодзи (обычный или премиум).");
            return;
        }
    }

    bool include_main = get_cfg_bool(ctx, api, "include_main", true);
    int delay_ms = get_cfg_int(ctx, api, "delay_ms", 150, 0, 5000);
    auto accounts = get_accounts(ctx, api, include_main);
    if (accounts.empty()) {
        reply_text(ctx, api, en ? "❌ No online accounts/twins found." : "❌ Нет подключённых аккаунтов/твинков.");
        return;
    }

    // Если публичная ссылка — резолвим для основы, чтобы знать chat_id (но каждый твинк резолвит сам через username!)
    int ok_cnt = 0;
    int fail_cnt = 0;
    std::string last_err;

    for (size_t i = 0; i < accounts.size(); ++i) {
        const auto& acc = accounts[i];
        json req = {
            {"msg_id", pt.msg_id},
            {"account_id", acc.uid}
        };
        if (!pt.username.empty()) {
            req["username"] = pt.username;
        } else {
            req["chat_id"] = pt.chat_id;
        }

        if (clear_mode) {
            req["clear"] = true;
        } else if (custom_doc_id != 0) {
            req["document_id"] = custom_doc_id;
        } else {
            req["emoji"] = emoji_str;
        }

        std::string res = koto::services::call(ctx, api, "telegram.messages.react.v1", req.dump());
        auto rj = json::parse(res, nullptr, false);
        if (rj.is_object() && rj.value("ok", false)) {
            ++ok_cnt;
        } else {
            ++fail_cnt;
            if (rj.is_object() && rj.contains("error") && rj["error"].is_string()) {
                last_err = rj["error"].get<std::string>();
            }
        }
        if (delay_ms > 0 && i + 1 < accounts.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
    }

    std::string out;
    if (en) {
        out = (clear_mode ? "🧹 Reactions cleared: " : "🔥 Reactions sent: ") +
              std::to_string(ok_cnt) + "/" + std::to_string(accounts.size());
        if (fail_cnt > 0 && !last_err.empty()) out += "\n⚠️ Last error: " + last_err;
    } else {
        out = (clear_mode ? "🧹 Реакции сняты: " : "🔥 Реакции поставлены: ") +
              std::to_string(ok_cnt) + "/" + std::to_string(accounts.size());
        if (fail_cnt > 0 && !last_err.empty()) out += "\n⚠️ Последняя ошибка: " + last_err;
    }
    reply_text(ctx, api, out);
}

static void cmd_treact(koto_ctx* ctx, const koto_api* api) { run_react(ctx, api, false); }
static void cmd_treactclear(koto_ctx* ctx, const koto_api* api) { run_react(ctx, api, true); }

static const koto_setting_field SETTINGS[] = {
    {
        "include_main",
        "[ru] Ставить реакцию также с основы (первой, чтобы твинки без Premium могли нажать премиум-реакцию) [en] Also react from main account first (lets non-Premium twins click custom emoji reactions)",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    },
    {
        "delay_ms",
        "[ru] Пауза между твинками в мс (по умолчанию 150) [en] Delay between twins in ms (default 150)",
        KOTO_FIELD_INT,
        "150",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"treact",      &cmd_treact,      KOTO_LEVEL_OWNER, "[ru] Накрутить реакцию (обычную или Premium) на пост в ТГК/чате со всех твинков [en] Send a reaction (standard or Premium) to a post from all twins", "<t.me/link | reply> <emoji>"},
    {"boostreact",  &cmd_treact,      KOTO_LEVEL_OWNER, "[ru] Алиас для .treact [en] Alias for .treact", "<t.me/link | reply> <emoji>"},
    {"treactclear", &cmd_treactclear, KOTO_LEVEL_OWNER, "[ru] Снять реакции с поста со всех твинков [en] Clear reactions on a post from all twins", "<t.me/link | reply>"}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Накрутка реакций (обычных и Premium) на посты в каналах и чатах со всех подключённых твинков. [en] Reaction booster for channel/chat posts (standard & Premium emoji) across all connected twins.",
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
    "https://github.com/AresUser1/KoteModules/blob/main/src/twinreact.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
