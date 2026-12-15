// whois.cpp — Модуль подробной информации о пользователе и анализа чата (C++ ABI 3).
// Портирован из Python-модуля whois.py (v1.2.0) с расширением глубокого анализа чатов.
// Команды, конфликтующие с системными (info, profile, user), удалены.
// Доступные команды: .whois, .whoischat, .chatanalysis, .chatinfo.
// Автор: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>

namespace {

static constexpr long long EMO_USER    = 5778145208411624388LL; // 👤
static constexpr long long EMO_CHAT    = 5778661935927004845LL; // 💬
static constexpr long long EMO_STAR    = 5469947168523558652LL; // ⭐
static constexpr long long EMO_SHIELD  = 5470049770997292425LL; // 🛡️
static constexpr long long EMO_BOT     = 5373067498193166118LL; // 🤖

static void send_result(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) {
        api->c_edit(ctx, 0);
    } else {
        api->c_reply(ctx, 0);
    }
}

static bool is_all_digits(const std::string& s) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '-') i = 1;
    if (i >= s.size()) return false;
    for (; i < s.size(); ++i) {
        if (!isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}

// Предварительное объявление анализа чата
static void cmd_chat_analysis(koto_ctx* ctx, const koto_api* api);

// ── Обработчик информации о пользователе (.whois) ───────────────────────────

static void cmd_whois(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw = api->cmd_args(ctx);
    std::string args = raw ? koto_utils::trim(raw) : "";

    // Если аргумент указывает на чат (начинается с '-' или -100...), перенаправляем на анализ чата
    if (!args.empty() && args[0] == '-' && is_all_digits(args)) {
        cmd_chat_analysis(ctx, api);
        return;
    }

    long long target_uid = 0;

    if (!args.empty()) {
        std::string clean_arg = args;
        size_t tme_pos = clean_arg.find("t.me/");
        if (tme_pos != std::string::npos) {
            clean_arg = clean_arg.substr(tme_pos + 5);
            size_t slash = clean_arg.find('/');
            if (slash != std::string::npos) clean_arg = clean_arg.substr(0, slash);
            size_t q = clean_arg.find('?');
            if (q != std::string::npos) clean_arg = clean_arg.substr(0, q);
        }

        if (is_all_digits(clean_arg)) {
            try { target_uid = std::stoll(clean_arg); } catch (...) { target_uid = 0; }
        } else {
            std::string uname = clean_arg;
            if (!uname.empty() && uname[0] == '@') uname = uname.substr(1);
            if (api->resolve) {
                target_uid = api->resolve(ctx, uname.c_str());
            }
        }
    } else {
        long long rep_mid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
        if (rep_mid > 0) {
            if (api->reply_sender_id) {
                target_uid = api->reply_sender_id(ctx);
            }
            if (target_uid <= 0) {
                // В личном чате автор входящего сообщения — собеседник (cid)
                long long cid = api->chat_id ? api->chat_id(ctx) : 0;
                long long me = api->get_me ? api->get_me(ctx) : 0;
                if (cid > 0 && cid != me) {
                    target_uid = cid;
                }
            }
        }
        if (target_uid == 0 && rep_mid == 0) {
            // Только если команда вызвана без реплая, берём автора команды / себя
            if (api->sender_id) {
                target_uid = api->sender_id(ctx);
            }
            if (target_uid == 0 && api->get_me) {
                target_uid = api->get_me(ctx);
            }
        }
    }

    // Если цель является чатом/каналом, автоматически перенаправляем в анализатор чата
    if (target_uid < 0) {
        cmd_chat_analysis(ctx, api);
        return;
    }

    if (target_uid == 0) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ ");
        api->c_fmt(ctx, en ? "User not found.\n\n" : "Пользователь не найден.\n\n", KOTO_ENT_BOLD);
        api->c_fmt(ctx, en ? "📌 Hint:\n" : "📌 Подсказка:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "• Specify @username or ID: " : "• Укажите @username или ID: ");
        api->c_fmt(ctx, ".whois @durov", KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Or reply with " : "\n• Либо ответьте командой ");
        api->c_fmt(ctx, ".whois", KOTO_ENT_CODE);
        api->c_text(ctx, en ? " to a user's message." : " на сообщение пользователя.");
        send_result(ctx, api);
        return;
    }

    std::string first_name = "";
    std::string last_name = "";
    std::string username = "";
    std::string display_name = "";
    std::string about = "";
    std::string phone = "";
    bool is_premium = false;
    bool is_bot = false;
    long long stargifts_count = 0;
    long long common_chats_count = 0;

    // Пробуем получить полный JSON через user_full_json
    bool got_full = false;
    if (api->user_full_json) {
        std::vector<char> buf(8192, 0);
        int n = api->user_full_json(ctx, target_uid, buf.data(), static_cast<int>(buf.size()));
        if (n > 0) {
            try {
                auto j = nlohmann::json::parse(std::string(buf.data(), static_cast<size_t>(n)));
                first_name = j.value("first_name", "");
                last_name = j.value("last_name", "");
                username = j.value("username", "");
                display_name = j.value("display_name", "");
                about = j.value("about", "");
                phone = j.value("phone", "");
                is_premium = j.value("is_premium", false);
                is_bot = j.value("is_bot", false);
                stargifts_count = j.value("stargifts_count", 0LL);
                common_chats_count = j.value("common_chats_count", 0LL);
                got_full = true;
            } catch (...) {}
        }
    }

    // Если full json не дал данные, используем точечные API
    if (!got_full) {
        char buf[512] = {0};
        if (api->user_first_name && api->user_first_name(ctx, target_uid, buf, sizeof(buf))) first_name = buf;
        buf[0] = '\0';
        if (api->user_last_name && api->user_last_name(ctx, target_uid, buf, sizeof(buf))) last_name = buf;
        buf[0] = '\0';
        if (api->user_username && api->user_username(ctx, target_uid, buf, sizeof(buf))) username = buf;
        buf[0] = '\0';
        if (api->user_name && api->user_name(ctx, target_uid, buf, sizeof(buf))) display_name = buf;
    }

    if (display_name.empty()) {
        display_name = first_name;
        if (!last_name.empty()) display_name += " " + last_name;
        if (display_name.empty()) display_name = "User " + std::to_string(target_uid);
    }

    // Формируем красивую карточку
    api->c_reset(ctx);
    api->c_emoji(ctx, "👤", EMO_USER);
    api->c_fmt(ctx, en ? " User information:\n\n" : " Информация о пользователе:\n\n", KOTO_ENT_BOLD);

    api->c_text(ctx, "🆔 ");
    api->c_fmt(ctx, "ID: ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, std::to_string(target_uid).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, "\n");

    api->c_text(ctx, "👤 ");
    api->c_fmt(ctx, en ? "First name: " : "Имя: ", KOTO_ENT_BOLD);
    api->c_text(ctx, (!first_name.empty() ? first_name : (en ? "Not set" : "Не указано")).c_str());
    api->c_text(ctx, "\n");

    if (!last_name.empty()) {
        api->c_text(ctx, "👤 ");
        api->c_fmt(ctx, en ? "Last name: " : "Фамилия: ", KOTO_ENT_BOLD);
        api->c_text(ctx, last_name.c_str());
        api->c_text(ctx, "\n");
    }

    api->c_text(ctx, "🔖 ");
    api->c_fmt(ctx, "Username: ", KOTO_ENT_BOLD);
    if (!username.empty()) {
        api->c_fmt(ctx, ("@" + username).c_str(), KOTO_ENT_CODE);
    } else {
        api->c_text(ctx, en ? "Not set" : "Не указан");
    }
    api->c_text(ctx, "\n");

    // Флаги и статусы
    std::vector<std::string> flags;
    if (is_bot) flags.push_back(en ? "🤖 Bot" : "🤖 Бот");
    if (is_premium) flags.push_back("🌟 Premium");
    if (target_uid == 777000 || target_uid == 42777) flags.push_back("⚡ Telegram");

    api->c_text(ctx, "🏳️ ");
    api->c_fmt(ctx, en ? "Status: " : "Статус: ", KOTO_ENT_BOLD);
    if (!flags.empty()) {
        std::string flg_str;
        for (size_t i = 0; i < flags.size(); ++i) {
            if (i > 0) flg_str += " | ";
            flg_str += flags[i];
        }
        api->c_fmt(ctx, flg_str.c_str(), KOTO_ENT_ITALIC);
    } else {
        api->c_text(ctx, en ? "Regular user" : "Обычный пользователь");
    }
    api->c_text(ctx, "\n");

    if (common_chats_count > 0) {
        api->c_text(ctx, "👥 ");
        api->c_fmt(ctx, en ? "Common chats: " : "Общих чатов: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, std::to_string(common_chats_count).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (stargifts_count > 0) {
        api->c_text(ctx, "⭐ ");
        api->c_fmt(ctx, en ? "Gifts (stars): " : "Подарков (звёзды): ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, std::to_string(stargifts_count).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (!about.empty()) {
        api->c_text(ctx, "\n📝 ");
        api->c_fmt(ctx, en ? "Bio:\n" : "О себе:\n", KOTO_ENT_BOLD);
        api->c_fmt(ctx, about.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    api->c_text(ctx, "\n🔗 ");
    std::string profile_link;
    if (!username.empty()) {
        profile_link = "https://t.me/" + username;
    } else {
        // Используем https://t.me/@id<uid> вместо tg://user?id=<uid>,
        // чтобы при отсутствии access_hash в кэше (например в Избранном) Telegram не возвращал CHANNEL_INVALID
        profile_link = "https://t.me/@id" + std::to_string(target_uid);
    }
    api->c_url(ctx, en ? "Open profile" : "Открыть профиль", profile_link.c_str());

    send_result(ctx, api);
}

// ── Обработчик анализа чата (.whoischat / .chatanalysis / .chatinfo) ─────────

static void cmd_chat_analysis(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw = api->cmd_args(ctx);
    std::string args = raw ? koto_utils::trim(raw) : "";

    long long target_cid = 0;

    if (!args.empty()) {
        std::string clean_arg = args;
        size_t tme_pos = clean_arg.find("t.me/");
        if (tme_pos != std::string::npos) {
            clean_arg = clean_arg.substr(tme_pos + 5);
            size_t slash = clean_arg.find('/');
            if (slash != std::string::npos) clean_arg = clean_arg.substr(0, slash);
            size_t q = clean_arg.find('?');
            if (q != std::string::npos) clean_arg = clean_arg.substr(0, q);
        }

        if (is_all_digits(clean_arg)) {
            try { target_cid = std::stoll(clean_arg); } catch (...) { target_cid = 0; }
        } else {
            std::string uname = clean_arg;
            if (!uname.empty() && uname[0] == '@') uname = uname.substr(1);
            if (api->resolve) {
                target_cid = api->resolve(ctx, uname.c_str());
            }
        }
    } else {
        if (api->chat_id) {
            target_cid = api->chat_id(ctx);
        }
    }

    if (target_cid == 0) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ ");
        api->c_fmt(ctx, en ? "Chat not found.\n" : "Чат не найден.\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "Use this command in a chat or specify ID / @username: " : "Используйте команду в чате или укажите ID / @username: ");
        api->c_fmt(ctx, ".whoischat -100123456789", KOTO_ENT_CODE);
        send_result(ctx, api);
        return;
    }

    std::string title = "";
    std::string username = "";
    std::string about = "";
    int participants_count = 0;
    int admins_count = 0;
    int pinned_msg_id = 0;
    bool is_channel = false;
    bool is_group = false;
    bool participants_hidden = false;
    bool can_view_participants = true;
    std::vector<long long> admin_ids;
    std::vector<long long> bot_ids;

    bool got_full = false;
    if (api->chat_full_json) {
        std::vector<char> buf(16384, 0);
        int n = api->chat_full_json(ctx, target_cid, buf.data(), static_cast<int>(buf.size()));
        if (n > 0) {
            try {
                auto j = nlohmann::json::parse(std::string(buf.data(), static_cast<size_t>(n)));
                title = j.value("title", "");
                username = j.value("username", "");
                about = j.value("about", "");
                participants_count = j.value("participants_count", 0);
                admins_count = j.value("admins_count", 0);
                pinned_msg_id = j.value("pinned_msg_id", 0);
                is_channel = j.value("is_channel", false);
                is_group = j.value("is_group", false);
                participants_hidden = j.value("participants_hidden", false);
                can_view_participants = j.value("can_view_participants", true);
                if (j.contains("admin_ids")) admin_ids = j.value("admin_ids", std::vector<long long>{});
                if (j.contains("bot_ids")) bot_ids = j.value("bot_ids", std::vector<long long>{});
                got_full = true;
            } catch (...) {}
        }
    }

    int ctype = 0;
    if (api->chat_type) {
        ctype = api->chat_type(ctx);
    }

    std::string type_name = en ? "Chat" : "Чат";
    if (is_channel || ctype == KOTO_CHAT_CHANNEL) type_name = en ? "📢 Channel" : "📢 Канал";
    else if (is_group || ctype == KOTO_CHAT_GROUP) type_name = en ? "👥 Supergroup / Group" : "👥 Супергруппа / Группа";
    else if (ctype == KOTO_CHAT_PRIVATE) type_name = en ? "👤 Private chat" : "👤 Личный диалог";

    if (title.empty()) {
        title = (en ? "Chat " : "Чат ") + std::to_string(target_cid);
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "📊", EMO_CHAT);
    api->c_fmt(ctx, en ? " Chat analysis: " : " Анализ чата: ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, title.c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, "\n\n");

    api->c_text(ctx, "🆔 ");
    api->c_fmt(ctx, "Chat ID: ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, std::to_string(target_cid).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, "\n");

    api->c_text(ctx, "🏷 ");
    api->c_fmt(ctx, en ? "Type: " : "Тип: ", KOTO_ENT_BOLD);
    api->c_text(ctx, type_name.c_str());
    api->c_text(ctx, "\n");

    if (!username.empty()) {
        api->c_text(ctx, "🔖 ");
        api->c_fmt(ctx, "Username: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, ("@" + username).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (participants_count > 0) {
        api->c_text(ctx, "👥 ");
        api->c_fmt(ctx, en ? "Total members: " : "Всего участников: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, std::to_string(participants_count).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (admins_count > 0 || !admin_ids.empty()) {
        int cnt = admins_count > 0 ? admins_count : static_cast<int>(admin_ids.size());
        api->c_text(ctx, "👮‍♂️ ");
        api->c_fmt(ctx, en ? "Administrators: " : "Администраторов: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, std::to_string(cnt).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (!bot_ids.empty()) {
        api->c_text(ctx, "🤖 ");
        api->c_fmt(ctx, en ? "Bots detected: " : "Ботов обнаружено: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, std::to_string(bot_ids.size()).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (pinned_msg_id > 0) {
        api->c_text(ctx, "📌 ");
        api->c_fmt(ctx, en ? "Pinned message: " : "Закреплённое сообщение: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, ("#" + std::to_string(pinned_msg_id)).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    // Метрики и безопасность
    api->c_text(ctx, "\n🛡️ ");
    api->c_fmt(ctx, en ? "Security & settings:\n" : "Безопасность и настройки:\n", KOTO_ENT_BOLD);

    api->c_text(ctx, en ? "• Member list: " : "• Список участников: ");
    if (participants_hidden) {
        api->c_fmt(ctx, en ? "🔒 Hidden" : "🔒 Скрыт", KOTO_ENT_ITALIC);
    } else {
        api->c_fmt(ctx, en ? "👁 Open" : "👁 Открыт", KOTO_ENT_ITALIC);
    }
    api->c_text(ctx, "\n");

    api->c_text(ctx, en ? "• Member list access: " : "• Доступ к участникам: ");
    api->c_text(ctx, can_view_participants ? (en ? "✅ Allowed" : "✅ Есть") : (en ? "❌ Restricted" : "❌ Ограничен"));
    api->c_text(ctx, "\n");

    if (participants_count > 0 && admins_count > 0) {
        double admin_ratio = (static_cast<double>(admins_count) / participants_count) * 100.0;
        char r_buf[32];
        snprintf(r_buf, sizeof(r_buf), "%.1f%%", admin_ratio);
        api->c_text(ctx, en ? "• Admin ratio: " : "• Доля администрации: ");
        api->c_fmt(ctx, r_buf, KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    if (!about.empty()) {
        api->c_text(ctx, "\n📝 ");
        api->c_fmt(ctx, en ? "Description:\n" : "Описание:\n", KOTO_ENT_BOLD);
        api->c_fmt(ctx, about.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }

    send_result(ctx, api);
}

const koto_command COMMANDS[] = {
    {
        "whois",
        &cmd_whois,
        KOTO_LEVEL_TRUSTED,
        "[ru] Подробная информация о пользователе или чате (по reply, ID, @username или о себе). [en] Detailed user or chat information (by reply, ID, @username, or self).",
        "[id|@username]"
    },
    {
        "whoischat",
        &cmd_chat_analysis,
        KOTO_LEVEL_TRUSTED,
        "[ru] Анализ чата или канала (участники, админы, боты, тип, права). [en] Chat or channel analysis (members, admins, bots, type, permissions).",
        "[chat_id|@username]"
    },
    {
        "chatanalysis",
        &cmd_chat_analysis,
        KOTO_LEVEL_TRUSTED,
        "[ru] Анализ текущего или указанного чата (псевдоним whoischat). [en] Analyze the current or specified chat (alias for whoischat).",
        "[chat_id|@username]"
    },
    {
        "chatinfo",
        &cmd_chat_analysis,
        KOTO_LEVEL_TRUSTED,
        "[ru] Информация и статистика чата (псевдоним whoischat). [en] Chat information and statistics (alias for whoischat).",
        "[chat_id|@username]"
    }
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "whois",
    "[ru] Подробная информация о пользователях и глубокий анализ чатов (C++ ABI 3). [en] Detailed user info and deep chat analysis (C++ ABI 3).",
    "1.2.2",
    26,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0,
    nullptr,
    nullptr, 0,
    nullptr
};

} // namespace

extern "C" const koto_module* koto_module_register(void) {
    return &MODULE;
}
