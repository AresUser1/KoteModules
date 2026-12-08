// tagcleaner.cpp — Сканер и очистка белых меток (тегов) обычных участников в группах Telegram.
// Работает через telegram.chat.participants.v1 (rank + is_admin) и telegram.chat.edit_rank.v1.
// Требует Kotogram >= host 121 (v0.4.24+).

#include "module_abi.h"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"
#include <string>
#include <vector>
#include <unordered_set>
#include <thread>
#include <chrono>
#include <cctype>

namespace {

using json = nlohmann::json;

struct TaggedMember {
    long long user_id = 0;
    std::string name;
    std::string username;
    std::string rank;
    std::string role;
};

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static void send_out(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

static long long resolve_chat_arg(koto_ctx* ctx, const koto_api* api, const std::string& arg) {
    if (arg.empty()) return api->chat_id ? api->chat_id(ctx) : 0;
    std::string clean = trim_str(arg);
    if (!clean.empty() && (clean[0] == '-' || std::isdigit(static_cast<unsigned char>(clean[0])))) {
        try { return std::stoll(clean); } catch (...) {}
    }
    auto res_str = koto::services::call(ctx, api, "telegram.peer.resolve.v1",
                                        "{\"target\":\"" + koto::services::detail::json_escape(clean) + "\"}");
    auto j = json::parse(res_str, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        return j.value("id", 0LL);
    }
    return 0;
}

static bool scan_white_tags(koto_ctx* ctx, const koto_api* api, long long chat_id,
                            std::vector<TaggedMember>& out, int& total_scanned, int& skipped_deleted, std::string& err) {
    out.clear();
    total_scanned = 0;
    skipped_deleted = 0;
    std::unordered_set<long long> seen;
    const int page_size = 200;
    const int max_pages = 50; // до 10 000 участников

    for (int page = 0; page < max_pages; ++page) {
        int offset = page * page_size;
        std::string resp = koto::services::chat_participants(ctx, api, chat_id, offset, page_size);
        auto j = json::parse(resp, nullptr, false);
        if (j.is_discarded() || !j.is_object() || !j.value("ok", false)) {
            if (page == 0) {
                err = j.is_object() ? j.value("error", std::string("participants_failed")) : "invalid_response";
                return false;
            }
            break;
        }
        if (!j.contains("participants") || !j["participants"].is_array()) break;
        const auto& arr = j["participants"];
        if (arr.empty()) break;

        int added_this_page = 0;
        for (const auto& p : arr) {
            if (!p.is_object()) continue;
            long long uid = p.value("user_id", 0LL);
            if (uid == 0 || !seen.insert(uid).second) continue;
            ++total_scanned;
            ++added_this_page;

            bool is_admin = p.value("is_admin", false);
            std::string role = p.value("role", std::string("member"));
            if (is_admin || role == "admin" || role == "creator") continue;

            std::string rank = trim_str(p.value("rank", std::string{}));
            if (rank.empty()) continue;

            if (p.value("deleted", false)) {
                ++skipped_deleted;
                continue;
            }

            TaggedMember m;
            m.user_id = uid;
            m.name = p.value("name", std::string{});
            m.username = p.value("username", std::string{});
            m.rank = rank;
            m.role = role;
            out.push_back(std::move(m));
        }

        int total_count = j.value("count", 0);
        if ((int)arr.size() < page_size || added_this_page == 0 || (total_count > 0 && offset + (int)arr.size() >= total_count)) {
            break;
        }
    }
    return true;
}

static std::string format_member_label(const TaggedMember& m) {
    if (!m.username.empty()) return "@" + m.username;
    if (!m.name.empty()) return m.name;
    return "ID " + std::to_string(m.user_id);
}

static void cmd_tags(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? trim_str(api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "";
    long long cid = resolve_chat_arg(ctx, api, arg);
    if (cid >= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ This command only works in supergroups (specify chat_id/@username or run in a group)." : "❌ Команда работает только в супергруппах (укажите chat_id/@username или запустите в группе).");
        send_out(ctx, api);
        return;
    }

    api->c_reset(ctx);
    api->c_text(ctx, en ? "🔍 Scanning member white tags..." : "🔍 Сканирую белые метки (теги) участников...");
    send_out(ctx, api);

    std::vector<TaggedMember> found;
    int scanned = 0;
    int skipped_deleted = 0;
    std::string err;
    if (!scan_white_tags(ctx, api, cid, found, scanned, skipped_deleted, err)) {
        api->c_reset(ctx);
        api->c_text(ctx, (std::string(en ? "❌ Failed to scan members: " : "❌ Не удалось просканировать участников: ") + err).c_str());
        send_out(ctx, api);
        return;
    }

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🏷 White tags (non-admin titles)\n\n" : "🏷 Белые метки (теги без админки)\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, (std::string(en ? "👥 Members scanned: " : "👥 Проверено участников: ") + std::to_string(scanned) + "\n").c_str());
    api->c_text(ctx, (std::string(en ? "🔖 Found with white tags: " : "🔖 Найдено с белыми тегами: ") + std::to_string(found.size()) + "\n").c_str());
    if (skipped_deleted > 0) {
        api->c_text(ctx, (std::string(en ? "👻 Skipped deleted accounts: " : "👻 Пропущено удалённых аккаунтов: ") + std::to_string(skipped_deleted) + "\n").c_str());
    }

    if (found.empty()) {
        api->c_text(ctx, en ? "\n✅ No regular members have white tags." : "\n✅ У обычных участников белых меток нет.");
    } else {
        api->c_text(ctx, "\n");
        size_t limit = found.size() > 60 ? 60 : found.size();
        for (size_t i = 0; i < limit; ++i) {
            const auto& m = found[i];
            api->c_text(ctx, (std::to_string(i + 1) + ". " + format_member_label(m) + " — ").c_str());
            api->c_fmt(ctx, m.rank.c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, "\n");
        }
        if (found.size() > limit) {
            api->c_text(ctx, (std::string(en ? "... and " : "... и ещё ") + std::to_string(found.size() - limit) + (en ? " more\n" : "\n")).c_str());
        }
        api->c_text(ctx, en ? "\n💡 To clear all white tags: " : "\n💡 Для снятия всех белых тегов: ");
        api->c_fmt(ctx, ".cleartags", KOTO_ENT_CODE);
    }
    send_out(ctx, api);
}

static void cmd_cleartags(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string arg = api->cmd_args ? trim_str(api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "";
    long long cid = resolve_chat_arg(ctx, api, arg);
    if (cid >= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ This command only works in supergroups." : "❌ Команда работает только в супергруппах.");
        send_out(ctx, api);
        return;
    }

    api->c_reset(ctx);
    api->c_text(ctx, en ? "🧹 Scanning group and clearing white tags (non-admins only)..." : "🧹 Сканирую группу и снимаю белые метки (только без админ-прав)...");
    send_out(ctx, api);

    std::vector<TaggedMember> found;
    int scanned = 0;
    int skipped_deleted = 0;
    std::string err;
    if (!scan_white_tags(ctx, api, cid, found, scanned, skipped_deleted, err)) {
        api->c_reset(ctx);
        api->c_text(ctx, (std::string(en ? "❌ Scan error: " : "❌ Ошибка сканирования: ") + err).c_str());
        send_out(ctx, api);
        return;
    }

    if (found.empty()) {
        api->c_reset(ctx);
        std::string msg = std::string(en ? "✅ Members scanned: " : "✅ Проверено участников: ") + std::to_string(scanned) +
                          (en ? ". No white tags found on regular members." : ". Белых меток у обычных участников не найдено.");
        if (skipped_deleted > 0) msg += std::string(en ? "\n👻 Skipped deleted accounts: " : "\n👻 Пропущено удалённых аккаунтов: ") + std::to_string(skipped_deleted);
        api->c_text(ctx, msg.c_str());
        send_out(ctx, api);
        return;
    }

    int removed = 0;
    int failed = 0;
    std::string last_err;
    std::vector<std::string> removed_lines;

    for (size_t i = 0; i < found.size(); ++i) {
        const auto& m = found[i];
        std::string r = koto::services::chat_edit_rank(ctx, api, cid, m.user_id, "");
        auto rj = json::parse(r, nullptr, false);
        if (rj.is_object() && rj.value("ok", false)) {
            ++removed;
            if (removed_lines.size() < 40) {
                removed_lines.push_back(format_member_label(m) + " [" + m.rank + "]");
            }
        } else {
            std::string e = rj.is_object() ? rj.value("error", std::string("unknown")) : "invalid_response";
            if (e.find("INPUT_USER_DEACTIVATED") != std::string::npos) {
                ++skipped_deleted;
            } else {
                ++failed;
                last_err = e;
                if (last_err.find("CHAT_ADMIN_REQUIRED") != std::string::npos ||
                    last_err.find("RIGHT_FORBIDDEN") != std::string::npos) {
                    break;
                }
            }
        }
        if (i + 1 < found.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    }

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🧹 White tag cleanup finished\n\n" : "🧹 Очистка белых меток завершена\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, (std::string(en ? "👥 Members scanned: " : "👥 Проверено участников: ") + std::to_string(scanned) + "\n").c_str());
    api->c_text(ctx, (std::string(en ? "🏷 Found with white tags: " : "🏷 Найдено с белыми тегами: ") + std::to_string(found.size()) + "\n").c_str());
    api->c_text(ctx, (std::string(en ? "✅ Tags removed: " : "✅ Снято меток: ") + std::to_string(removed) + "\n").c_str());
    if (skipped_deleted > 0) {
        api->c_text(ctx, (std::string(en ? "👻 Skipped deleted accounts: " : "👻 Пропущено удалённых аккаунтов: ") + std::to_string(skipped_deleted) + "\n").c_str());
    }
    if (failed > 0) {
        api->c_text(ctx, (std::string(en ? "⚠️ Errors: " : "⚠️ Ошибок: ") + std::to_string(failed) + " (" + last_err + ")\n").c_str());
    }
    if (!removed_lines.empty()) {
        api->c_text(ctx, en ? "\nRemoved from:\n" : "\nСнято у:\n");
        for (const auto& line : removed_lines) {
            api->c_text(ctx, ("• " + line + "\n").c_str());
        }
        if (removed > (int)removed_lines.size()) {
            api->c_text(ctx, (std::string(en ? "... and " : "... и ещё ") + std::to_string(removed - (int)removed_lines.size()) + (en ? " more\n" : "\n")).c_str());
        }
    }
    send_out(ctx, api);
}

static long long resolve_target_user(koto_ctx* ctx, const koto_api* api, const std::string& token) {
    if (!token.empty()) {
        std::string t = trim_str(token);
        if (!t.empty() && std::isdigit(static_cast<unsigned char>(t[0]))) {
            try { return std::stoll(t); } catch (...) {}
        }
        auto res_str = koto::services::call(ctx, api, "telegram.peer.resolve.v1",
                                            "{\"target\":\"" + koto::services::detail::json_escape(t) + "\"}");
        auto j = json::parse(res_str, nullptr, false);
        if (j.is_object() && j.value("ok", false)) return j.value("id", 0LL);
        return 0;
    }
    if (api->reply_sender_id) {
        long long ruid = api->reply_sender_id(ctx);
        if (ruid > 0) return ruid;
    }
    return 0;
}

static void cmd_settag(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    std::string raw = api->cmd_args ? trim_str(api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "";
    long long uid = 0;
    std::string tag = raw;

    long long ruid = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;
    if (ruid > 0) {
        uid = ruid;
    } else if (!raw.empty()) {
        size_t sp = raw.find(' ');
        if (sp != std::string::npos) {
            uid = resolve_target_user(ctx, api, raw.substr(0, sp));
            tag = trim_str(raw.substr(sp + 1));
        }
    }
    if (cid >= 0 || uid <= 0 || tag.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "Usage: reply to a message with " : "Использование: ответом на сообщение ");
        api->c_fmt(ctx, en ? ".settag cool guy" : ".settag крутой чел", KOTO_ENT_CODE);
        api->c_text(ctx, en ? " or " : " или ");
        api->c_fmt(ctx, en ? ".settag @user cool guy" : ".settag @user крутой чел", KOTO_ENT_CODE);
        send_out(ctx, api);
        return;
    }
    std::string r = koto::services::chat_edit_rank(ctx, api, cid, uid, tag);
    auto j = json::parse(r, nullptr, false);
    api->c_reset(ctx);
    if (j.is_object() && j.value("ok", false)) {
        api->c_text(ctx, en ? "✅ Tag set: " : "✅ Метка установлена: ");
        api->c_fmt(ctx, tag.c_str(), KOTO_ENT_CODE);
    } else {
        api->c_text(ctx, (std::string(en ? "❌ Failed to set tag: " : "❌ Не удалось установить метку: ") + (j.is_object() ? j.value("error", std::string("error")) : "invalid_response")).c_str());
    }
    send_out(ctx, api);
}

static void cmd_deltag(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    std::string arg = api->cmd_args ? trim_str(api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "";
    long long uid = resolve_target_user(ctx, api, arg);
    if (cid >= 0 || uid <= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "Usage: reply to a message with " : "Использование: ответом на сообщение ");
        api->c_fmt(ctx, ".deltag", KOTO_ENT_CODE);
        api->c_text(ctx, en ? " or " : " или ");
        api->c_fmt(ctx, ".deltag @user", KOTO_ENT_CODE);
        send_out(ctx, api);
        return;
    }
    std::string r = koto::services::chat_edit_rank(ctx, api, cid, uid, "");
    auto j = json::parse(r, nullptr, false);
    api->c_reset(ctx);
    if (j.is_object() && j.value("ok", false)) {
        api->c_text(ctx, en ? "✅ White tag removed." : "✅ Белая метка снята.");
    } else {
        api->c_text(ctx, (std::string(en ? "❌ Failed to remove tag: " : "❌ Не удалось снять метку: ") + (j.is_object() ? j.value("error", std::string("error")) : "invalid_response")).c_str());
    }
    send_out(ctx, api);
}

static const koto_command kCommands[] = {
    {"tags",      &cmd_tags,      KOTO_LEVEL_TRUSTED, "[ru] Список участников с белыми метками (без админки) [en] List members with white tags (non-admins)", ".tags [chat_id/@user]"},
    {"cleartags", &cmd_cleartags, KOTO_LEVEL_OWNER,   "[ru] Снять белые метки со всех обычных участников [en] Remove white tags from all regular members",     ".cleartags [chat_id/@user]"},
    {"settag",    &cmd_settag,    KOTO_LEVEL_OWNER,   "[ru] Поставить белую метку участнику [en] Set a white tag on a member",                                   ".settag [@user] <tag>"},
    {"deltag",    &cmd_deltag,    KOTO_LEVEL_OWNER,   "[ru] Снять белую метку с участника [en] Remove a white tag from a member",                                ".deltag [@user]"},
};

static const koto_module kModule = {
    KOTO_MODULE_ABI,
    "tagcleaner",
    "[ru] Сканирование и очистка белых меток (тегов) обычных участников в группах [en] Scan and clear white tags (titles) of regular members in groups",
    "1.0.0",
    121,
    0,
    kCommands,
    (int)(sizeof(kCommands) / sizeof(kCommands[0])),
    nullptr, 0,
    nullptr,
    nullptr, 0,
    nullptr
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &kModule;
}
