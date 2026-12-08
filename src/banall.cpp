// Mass moderation through the host queue. No Telegram calls are made directly.
#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {
using nlohmann::json;
void send_result(koto_ctx* ctx, const koto_api* api, const std::string& text) {
    api->c_reset(ctx);
    api->c_text(ctx, text.c_str());
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}
long long positive_id(const json& value) {
    if (value.is_number_unsigned()) {
        auto n = value.get<unsigned long long>();
        if (n <= static_cast<unsigned long long>(std::numeric_limits<long long>::max()))
            return static_cast<long long>(n);
    } else if (value.is_number_integer()) {
        auto n = value.get<long long>();
        if (n > 0) return n;
    }
    return 0;
}
void clean_chat(koto_ctx* ctx, const koto_api* api, bool kick) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    int type = api->chat_type(ctx);
    if (type != KOTO_CHAT_GROUP && type != KOTO_CHAT_CHANNEL) {
        send_result(ctx, api, en ? "❌ This command only works in groups and channels." : "❌ Эта команда работает только в группах и каналах.");
        return;
    }
    long long my_id = api->get_me ? api->get_me(ctx) : 0;
    if (my_id <= 0) {
        send_result(ctx, api, en ? "❌ Core did not return the current account ID. Cannot exclude yourself from cleanup. No requests sent." : "❌ Ядро не вернуло ID текущего аккаунта. Нельзя исключить себя из очистки. Запросы не отправлены.");
        return;
    }
    long long chat_id = api->chat_id(ctx);
    auto snapshot = json::parse(koto_utils::get_chat_full_json(api, ctx, chat_id), nullptr, false);
    if (!snapshot.is_object() || !snapshot.contains("participant_ids") || !snapshot["participant_ids"].is_array()) {
        send_result(ctx, api, en ? "❌ Core did not return participant_ids. Cannot determine members to remove. No requests sent.\nRetry after refreshing group info." : "❌ Ядро не вернуло список participant_ids. Нельзя определить участников для очистки. Запросы не отправлены.\nПовторите команду после обновления сведений о группе.");
        return;
    }
    if (!snapshot.contains("admin_ids") || !snapshot["admin_ids"].is_array()) {
        send_result(ctx, api, en ? "❌ Core did not return admin_ids. Cannot exclude admins from cleanup. No requests sent." : "❌ Ядро не вернуло список admin_ids. Нельзя исключить администраторов из очистки. Запросы не отправлены.");
        return;
    }
    std::set<long long> admins, seen;
    for (const auto& entry : snapshot["admin_ids"]) {
        if (auto id = positive_id(entry)) admins.insert(id);
    }
    if (snapshot.contains("creator_id")) {
        if (auto id = positive_id(snapshot["creator_id"])) admins.insert(id);
    }
    std::vector<long long> targets;
    std::vector<std::string> skipped;
    size_t self_count = 0, admin_count = 0, invalid_count = 0, duplicates = 0;
    for (const auto& entry : snapshot["participant_ids"]) {
        auto uid = positive_id(entry);
        if (uid <= 0) { ++invalid_count; continue; }
        if (!seen.insert(uid).second) { ++duplicates; continue; }
        if (uid == my_id) {
            ++self_count;
            skipped.push_back("ID " + std::to_string(uid) + (en ? " — current account" : " — текущий аккаунт"));
        } else if (admins.count(uid)) {
            ++admin_count;
            skipped.push_back("ID " + std::to_string(uid) + (en ? " — admin or owner" : " — администратор или владелец"));
        } else targets.push_back(uid);
    }
    const bool available = kick ? api->kick_user != nullptr : api->ban_user != nullptr;
    if (available) {
        for (auto uid : targets) {
            if (kick) api->kick_user(ctx, chat_id, uid);
            else api->ban_user(ctx, chat_id, uid, 0);
        }
    }
    std::ostringstream out;
    if (!available) out << (en ? "❌ Cleanup did not start: core does not provide " : "❌ Очистка не началась: ядро не предоставляет ") << (kick ? "kick_user" : "ban_user") << ".\n";
    else if (targets.empty()) out << (en ? "ℹ️ Cleanup did not start: no eligible members in the fetched list.\n" : "ℹ️ Очистка не началась: в полученном списке нет подходящих участников.\n");
    else out << (en ? "Chat cleanup\n" : "Очистка чата\n");
    out << (en ? "Chat ID: " : "ID чата: ") << chat_id << "\n";
    out << (en ? "Members fetched: " : "Получено участников: ") << seen.size() << "\n";
    long long total = snapshot.contains("participants_count") ? positive_id(snapshot["participants_count"]) : 0;
    if (total > 0) out << (en ? "Total per group info: " : "Всего по сведениям группы: ") << total << "\n";
    out << (en ? (kick ? "Kick requests: " : "Ban requests: ") : (kick ? "Запросов на кик: " : "Запросов на бан: ")) << (available ? targets.size() : 0) << "\n";
    out << (en ? "Skipped current account: " : "Пропущен текущий аккаунт: ") << self_count << "\n";
    out << (en ? "Skipped admins/owner: " : "Пропущены администраторы/владелец: ") << admin_count << "\n";
    if (invalid_count) out << (en ? "Invalid IDs in list: " : "Некорректных ID в списке: ") << invalid_count << "\n";
    if (duplicates) out << (en ? "Duplicate entries excluded: " : "Повторных записей исключено: ") << duplicates << "\n";
    if (!available && !targets.empty()) out << (en ? "Requests not sent for members: " : "Не отправлены запросы для участников: ") << targets.size() << "\n";
    constexpr size_t detail_limit = 12;
    if (!skipped.empty()) {
        out << (en ? "\nSkipped:\n" : "\nКто пропущен:\n");
        for (size_t i = 0; i < skipped.size() && i < detail_limit; ++i) out << "• " << skipped[i] << "\n";
        if (skipped.size() > detail_limit) out << (en ? "… and " : "… ещё ") << skipped.size() - detail_limit << (en ? " more\n" : "\n");
    }
    if (!targets.empty()) {
        out << (en ? (available ? "\nTargeted members:\n" : "\nNot processed due to missing function:\n") : (available ? "\nУчастники для запросов:\n" : "\nНе обработаны из-за отсутствия функции:\n"));
        for (size_t i = 0; i < targets.size() && i < detail_limit; ++i) out << "• ID " << targets[i] << "\n";
        if (targets.size() > detail_limit) out << (en ? "… and " : "… ещё ") << targets.size() - detail_limit << (en ? " more\n" : "\n");
    }
    if (total > static_cast<long long>(seen.size()))
        out << (en ? "\n⚠️ Incomplete list: fetched " : "\n⚠️ Список неполный: получено ") << seen.size() << (en ? " of " : " из ") << total << (en ? ". Remaining members were not processed.\n" : ". Остальные участники не обработаны.\n");
    if (snapshot.value("participants_hidden", json(false)) == true || snapshot.value("can_view_participants", json(true)) == false)
        out << (en ? "\n⚠️ Telegram restricts viewing members; the list may be incomplete.\n" : "\n⚠️ Telegram ограничивает просмотр участников; список может быть неполным.\n");
    if (targets.empty())
        out << (en ? "\nIf a member joined recently, retry in a minute: member info may update with a delay.\n" : "\nЕсли участник вступил недавно, повторите команду через минуту: сведения об участниках могут обновляться с задержкой.\n");
    send_result(ctx, api, out.str());
}
void cmd_banall(koto_ctx* ctx, const koto_api* api) { clean_chat(ctx, api, false); }
void cmd_kickall(koto_ctx* ctx, const koto_api* api) { clean_chat(ctx, api, true); }
const koto_command COMMANDS[] = {
    {"banall", &cmd_banall, KOTO_LEVEL_OWNER, "[ru] Забанить обычных участников; показать причины пропусков. [en] Ban regular members; show skip reasons.", nullptr},
    {"kickall", &cmd_kickall, KOTO_LEVEL_OWNER, "[ru] Исключить обычных участников; показать причины пропусков. [en] Kick regular members; show skip reasons.", nullptr}
};
const koto_module MODULE = {
    KOTO_MODULE_ABI, "banall", "[ru] Очистка чата с отчётом по участникам и причинам пропуска. [en] Chat cleanup with a report on members and skip reasons.",
    "1.1.0", 60, 0, COMMANDS, sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0, nullptr, nullptr, 0, nullptr
};
}
extern "C" const koto_module* koto_module_register(void) { return &MODULE; }
