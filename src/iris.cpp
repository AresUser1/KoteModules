// iris.cpp — Помощник и реальная авто-ферма для бота Iris (C++ ABI 3, Host 121+ / fallback).
// v2.0.0:
// • Реальный авто-сбор «Фарма» каждые 4 часа через системный таймер koto.timer.set.v1 + koto_module_on_timer
//   (и резервная проверка времени в on_watch для совместимости со старыми версиями хоста)
// • Автоматический парсинг реального кулдауна из ответа Ириса («через X ч. Y мин.») и нафармленных коинов
// • Настройка целевого чата (.irchat или кнопка «📍 Этот чат»), команды фарма и интервала (.cfg)
// • Интерактивная инлайн-панель (.iris / .irf) и RU/EN локализация
// Автор: Kote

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
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* VERSION = "2.0.2";
constexpr const char* TIMER_ID = "iris_farm_tick";
constexpr long long DEFAULT_INTERVAL_SEC = 4 * 3600 + 60; // 4 ч 1 мин

struct IrisState {
    long long coins = 0;
    int farm_count = 0;
    long long target_chat_id = 0;
    long long next_farm_at = 0;
    long long last_sent_at = 0;
    std::string last_farm_time = "Не запускалась";
    std::string last_log = "Нет записей";
    bool auto_farm = false;
};

static std::string trim_str(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (!api || !api->cfg_get) return def;
    char buf[512] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string v = trim_str(buf);
        if (!v.empty()) return v;
    }
    return def;
}

static long long get_interval_sec(koto_ctx* ctx, const koto_api* api) {
    std::string raw = get_cfg_str(ctx, api, "interval_minutes", "241");
    long long mins = std::atoll(raw.c_str());
    if (mins < 10) mins = 241;
    if (mins > 1440) mins = 1440;
    return mins * 60LL;
}

static std::string get_farm_cmd(koto_ctx* ctx, const koto_api* api) {
    return get_cfg_str(ctx, api, "farm_command", "Фарма");
}

static void save_state(koto_ctx* ctx, const koto_api* api, const IrisState& st) {
    json j = {
        {"coins", st.coins},
        {"farm_count", st.farm_count},
        {"target_chat_id", st.target_chat_id},
        {"next_farm_at", st.next_farm_at},
        {"last_sent_at", st.last_sent_at},
        {"last_farm_time", st.last_farm_time},
        {"last_log", st.last_log},
        {"auto_farm", st.auto_farm}
    };
    api->db_set(ctx, "iris_state", j.dump().c_str());
}

static IrisState load_state(koto_ctx* ctx, const koto_api* api) {
    IrisState st;
    std::vector<char> buf(8192, 0);
    int n = api->db_get(ctx, "iris_state", buf.data(), static_cast<int>(buf.size()) - 1);
    if (n > 0) {
        try {
            json j = json::parse(std::string(buf.data(), static_cast<size_t>(n)));
            st.coins = j.value("coins", 0LL);
            st.farm_count = j.value("farm_count", 0);
            st.target_chat_id = j.value("target_chat_id", 0LL);
            st.next_farm_at = j.value("next_farm_at", 0LL);
            st.last_sent_at = j.value("last_sent_at", 0LL);
            st.last_farm_time = j.value("last_farm_time", std::string("Не запускалась"));
            st.last_log = j.value("last_log", std::string("Нет записей"));
            st.auto_farm = j.value("auto_farm", false);
        } catch (...) {}
    }
    return st;
}

static std::string format_time_hms(std::time_t t) {
    char buf[32] = {0};
    std::tm* lt = std::localtime(&t);
    if (lt) std::strftime(buf, sizeof(buf), "%H:%M:%S", lt);
    return buf[0] ? std::string(buf) : "00:00:00";
}

static std::string format_countdown(long long sec, bool en) {
    if (sec <= 0) return en ? "ready now" : "готов к сбору";
    long long h = sec / 3600;
    long long m = (sec % 3600) / 60;
    long long s = sec % 60;
    char buf[64] = {0};
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), en ? "in %lldh %lldm" : "через %lld ч %lld мин", h, m);
    } else if (m > 0) {
        std::snprintf(buf, sizeof(buf), en ? "in %lldm %llds" : "через %lld мин %lld сек", m, s);
    } else {
        std::snprintf(buf, sizeof(buf), en ? "in %llds" : "через %lld сек", s);
    }
    return buf;
}

static void sync_timer(koto_ctx* ctx, const koto_api* api, bool enabled) {
    if (!koto::services::available(ctx, api, 121)) return;
    if (enabled) {
        std::string req = std::string("{\"id\":\"") + TIMER_ID + "\",\"interval_ms\":60000,\"repeat\":true}";
        koto::services::call(ctx, api, "koto.timer.set.v1", req);
    } else {
        std::string req = std::string("{\"id\":\"") + TIMER_ID + "\"}";
        koto::services::call(ctx, api, "koto.timer.cancel.v1", req);
    }
}

static bool send_farm_message(koto_ctx* ctx, const koto_api* api, long long chat_id, const std::string& cmd_text) {
    if (chat_id == 0 || cmd_text.empty()) return false;
    if (koto::services::available(ctx, api, 121)) {
        json req = {
            {"chat_id", chat_id},
            {"text", cmd_text},
            {"no_webpage", true}
        };
        std::string res = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        auto j = json::parse(res, nullptr, false);
        if (j.is_object() && j.value("ok", false)) return true;
    }
    if (api->c_reset && api->c_text && api->c_send) {
        api->c_reset(ctx);
        api->c_text(ctx, cmd_text.c_str());
        api->c_send(ctx, chat_id, KOTO_NO_LINK_PREVIEW);
        return true;
    }
    return false;
}

static void maybe_run_autofarm(koto_ctx* ctx, const koto_api* api) {
    IrisState st = load_state(ctx, api);
    if (!st.auto_farm || st.target_chat_id == 0) return;

    long long now = static_cast<long long>(std::time(nullptr));
    if (now < st.next_farm_at) return;
    if (st.last_sent_at > 0 && now - st.last_sent_at < 120) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string fcmd = get_farm_cmd(ctx, api);
    long long interval = get_interval_sec(ctx, api);

    st.last_sent_at = now;
    st.next_farm_at = now + interval;
    st.last_log = "[" + format_time_hms(static_cast<std::time_t>(now)) +
                  (en ? "] Auto-sent: " : "] Авто-отправка: ") + fcmd;
    save_state(ctx, api, st);

    send_farm_message(ctx, api, st.target_chat_id, fcmd);
}

// Парсим оставшийся кулдаун из ответа Ириса («через 2 ч. 15 мин.», «через 45 минут», «через 3 часа 5 сек.»)
static long long parse_cooldown_seconds(const std::string& text) {
    long long total = 0;
    try {
        std::smatch m;
        // Часы
        {
            std::regex re_h(R"((\d+)\s*(?:ч\.|час|ч\b|h\b))");
            if (std::regex_search(text, m, re_h)) total += std::atoll(m[1].str().c_str()) * 3600LL;
        }
        // Минуты
        {
            std::regex re_m(R"((\d+)\s*(?:мин|м\.|m\b))");
            if (std::regex_search(text, m, re_m)) total += std::atoll(m[1].str().c_str()) * 60LL;
        }
        // Секунды
        {
            std::regex re_s(R"((\d+)\s*(?:сек|с\.|s\b))");
            if (std::regex_search(text, m, re_s)) total += std::atoll(m[1].str().c_str());
        }
    } catch (...) {}
    return total;
}

// Парсим заработанные коины («+150», «150 ирис-коинов», «150 🍪», «150 ирисок»)
static long long parse_earned_coins(const std::string& text) {
    try {
        std::smatch m;
        std::regex re1(R"(\+\s*(\d[\d\s]{0,12}))");
        if (std::regex_search(text, m, re1)) {
            std::string digits;
            for (char c : m[1].str()) if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
            if (!digits.empty()) return std::atoll(digits.c_str());
        }
        std::regex re2(R"((\d[\d\s]{0,12})\s*(?:ирис-коин|ирисок|коин|🍪))");
        if (std::regex_search(text, m, re2)) {
            std::string digits;
            for (char c : m[1].str()) if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
            if (!digits.empty()) return std::atoll(digits.c_str());
        }
    } catch (...) {}
    return 0;
}

static std::string format_display_log(const std::string& log, bool en) {
    if (en) {
        if (log == "Нет записей") return "No entries";
        std::string s = koto_utils::replace_all(log, "] Авто-отправка: ", "] Auto-sent: ");
        return koto_utils::replace_all(s, "] Ручной запуск: ", "] Manual run: ");
    } else {
        if (log == "No entries") return "Нет записей";
        std::string s = koto_utils::replace_all(log, "] Auto-sent: ", "] Авто-отправка: ");
        return koto_utils::replace_all(s, "] Manual run: ", "] Ручной запуск: ");
    }
}

static void render_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    IrisState st = load_state(ctx, api);
    long long now = static_cast<long long>(std::time(nullptr));

    std::string disp_time = st.last_farm_time;
    if (en && disp_time == "Не запускалась") disp_time = "Never run";
    else if (!en && disp_time == "Never run") disp_time = "Не запускалась";
    std::string disp_log = format_display_log(st.last_log, en);
    std::string chat_str = st.target_chat_id != 0 ? std::to_string(st.target_chat_id) : (en ? "not set" : "не выбран");
    std::string next_str = st.auto_farm
        ? format_countdown(st.next_farm_at - now, en)
        : (en ? "disabled" : "выключена");

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🌿 Iris Assistant v2.0 (by kote)\n\n" : "🌿 Помощник Iris v2.0 (by kote)\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "⚙️ Auto-farm: " : "⚙️ Авто-ферма: ");
    api->c_fmt(ctx, st.auto_farm ? (en ? "Enabled ✅" : "Включена ✅") : (en ? "Disabled ❌" : "Выключена ❌"), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "\n💬 Target chat: " : "\n💬 Чат фарма: ");
    api->c_fmt(ctx, chat_str.c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n⏳ Next harvest: " : "\n⏳ Следующий сбор: ");
    api->c_fmt(ctx, next_str.c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n💰 Coins farmed: " : "\n💰 Нафармлено коинов: ");
    api->c_fmt(ctx, std::to_string(st.coins).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n🌾 Total harvests: " : "\n🌾 Всего сборов: ");
    api->c_fmt(ctx, std::to_string(st.farm_count).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n⏰ Last harvest: " : "\n⏰ Последний сбор: ");
    api->c_fmt(ctx, disp_time.c_str(), KOTO_ENT_ITALIC);
    api->c_text(ctx, en ? "\n\n📝 Last event:\n" : "\n\n📝 Последнее событие:\n");
    api->c_fmt(ctx, disp_log.c_str(), KOTO_ENT_BLOCKQUOTE);

    if (api->c_button) {
        api->c_button(ctx, en ? "🌾 Farm now" : "🌾 Собрать сейчас", "ir:farm", 1);
        api->c_button(ctx, en ? "🎒 Bag" : "🎒 Мешок", "ir:bag", 0);
        api->c_button(ctx, st.auto_farm ? (en ? "⏹ Stop auto" : "⏹ Выкл авто") : (en ? "▶ Start auto" : "▶ Вкл авто"), "ir:toggle", 1);
        api->c_button(ctx, en ? "📍 This chat" : "📍 Этот чат", "ir:setchat", 0);
        api->c_button(ctx, en ? "🔄 Refresh" : "🔄 Обновить", "ir:refresh", 1);
    }
}

// ── Command: .iris / .irf ────────────────────────────────────────────────────
static void cmd_iris(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    render_panel(ctx, api);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Command: .irchat [chat_id] ───────────────────────────────────────────────
static void cmd_irchat(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw ? trim_str(raw) : "";

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (!arg.empty() && arg != "here" && arg != "здесь" && arg != "тут") {
        long long parsed = std::atoll(arg.c_str());
        if (parsed != 0) cid = parsed;
    }

    IrisState st = load_state(ctx, api);
    st.target_chat_id = cid;
    save_state(ctx, api, st);

    api->c_reset(ctx);
    api->c_text(ctx, en ? "✅ Iris auto-farm chat set to: " : "✅ Чат для авто-фермы Iris установлен: ");
    api->c_fmt(ctx, std::to_string(cid).c_str(), KOTO_ENT_CODE);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Command: .irfarm ─────────────────────────────────────────────────────────
static void cmd_irfarm(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    IrisState st = load_state(ctx, api);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long now = static_cast<long long>(std::time(nullptr));
    if (st.target_chat_id == 0 && cid != 0) st.target_chat_id = cid;
    st.last_sent_at = now;
    save_state(ctx, api, st);

    // Iris игнорирует отредактированные сообщения — удаляем .irfarm и шлём НОВОЕ сообщение!
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }
    send_farm_message(ctx, api, cid, get_farm_cmd(ctx, api));
}

// ── Command: .irbag ──────────────────────────────────────────────────────────
static void cmd_irbag(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    // Iris игнорирует отредактированные сообщения — удаляем .irbag и шлём НОВОЕ сообщение!
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }
    send_farm_message(ctx, api, cid, "Мешок");
}

// ── Command: .irlogs ─────────────────────────────────────────────────────────
static void cmd_irlogs(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    IrisState st = load_state(ctx, api);
    std::string disp_log = format_display_log(st.last_log, en);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "📋 Iris Assistant Logs (by kote)\n\n" : "📋 Журнал помощника Iris (by kote)\n\n", KOTO_ENT_BOLD);
    api->c_fmt(ctx, disp_log.c_str(), KOTO_ENT_CODE);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Command: .irreset ────────────────────────────────────────────────────────
static void cmd_irreset(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    sync_timer(ctx, api, false);
    api->db_del(ctx, "iris_state");
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🔄 Iris state and statistics reset." : "🔄 Состояние и статистика Iris сброшены.", KOTO_ENT_BOLD);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Callback Handler ────────────────────────────────────────────────────────
static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* data_raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!data_raw) return;
    std::string data = data_raw;
    if (data.rfind("ir:", 0) != 0) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;

    IrisState st = load_state(ctx, api);

    if (data == "ir:farm") {
        long long dst = st.target_chat_id != 0 ? st.target_chat_id : cid;
        if (st.target_chat_id == 0 && dst != 0) {
            st.target_chat_id = dst;
        }
        long long now = static_cast<long long>(std::time(nullptr));
        st.last_sent_at = now;
        st.next_farm_at = now + get_interval_sec(ctx, api);
        st.last_log = "[" + format_time_hms(static_cast<std::time_t>(now)) +
                      (en ? "] Manual run: " : "] Ручной запуск: ") + get_farm_cmd(ctx, api);
        save_state(ctx, api, st);
        if (api->cb_answer) api->cb_answer(ctx, en ? "Sending farm request…" : "Отправляю «Фарма»…", 0);
        send_farm_message(ctx, api, dst, get_farm_cmd(ctx, api));
        render_panel(ctx, api);
        if (api->c_edit_message) api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (data == "ir:bag") {
        long long dst = st.target_chat_id != 0 ? st.target_chat_id : cid;
        if (api->cb_answer) api->cb_answer(ctx, en ? "Requesting bag…" : "Запрашиваю мешок…", 0);
        send_farm_message(ctx, api, dst, "Мешок");
        return;
    }

    if (data == "ir:setchat") {
        if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Owner only" : "Только для владельца", 1);
            return;
        }
        st.target_chat_id = cid;
        save_state(ctx, api, st);
        if (api->cb_answer) api->cb_answer(ctx, en ? "Target chat updated" : "Чат фарма обновлён", 0);
        render_panel(ctx, api);
        if (api->c_edit_message) api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (data == "ir:toggle") {
        if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Owner only" : "Только для владельца", 1);
            return;
        }
        st.auto_farm = !st.auto_farm;
        if (st.auto_farm) {
            if (st.target_chat_id == 0 && cid != 0) st.target_chat_id = cid;
            long long now = static_cast<long long>(std::time(nullptr));
            if (st.next_farm_at <= 0) st.next_farm_at = now; // соберёт сразу на ближайшем тике
        }
        save_state(ctx, api, st);
        sync_timer(ctx, api, st.auto_farm);
        if (api->cb_answer) {
            api->cb_answer(ctx, st.auto_farm ? (en ? "Auto-farm ON (every 4h)" : "Авто-ферма ВКЛ (раз в 4ч)")
                                             : (en ? "Auto-farm OFF" : "Авто-ферма ВЫКЛ"), 0);
        }
        if (st.auto_farm) maybe_run_autofarm(ctx, api);
        render_panel(ctx, api);
        if (api->c_edit_message) api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (data == "ir:refresh") {
        if (api->cb_answer) api->cb_answer(ctx, en ? "Updated" : "Обновлено", 0);
        render_panel(ctx, api);
        if (api->c_edit_message) api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
}

// ── Watcher: трекинг ответов Iris + резервный тик авто-фермы ─────────────────
static int on_watch(koto_ctx* ctx, const koto_api* api) {
    // Резервный запуск авто-фермы по часам (работает даже на старых APK без on_timer)
    maybe_run_autofarm(ctx, api);

    if (api->is_outgoing && api->is_outgoing(ctx)) return 0;
    const char* text_raw = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!text_raw || !text_raw[0]) return 0;
    std::string text(text_raw);

    bool looks_like_iris = (
        text.find("ЗАЧЁТ") != std::string::npos ||
        text.find("ЗАЧЕТ") != std::string::npos ||
        text.find("Ферма") != std::string::npos ||
        text.find("ирис-коин") != std::string::npos ||
        text.find("ирисок") != std::string::npos ||
        text.find("НЕ ЗАЧЁТ") != std::string::npos ||
        text.find("следующий сбор") != std::string::npos ||
        text.find("Попробуйте через") != std::string::npos
    );
    if (!looks_like_iris) return 0;

    IrisState st = load_state(ctx, api);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (st.target_chat_id != 0 && cid != st.target_chat_id) return 0;

    long long now = static_cast<long long>(std::time(nullptr));
    // Считаем ответ Ириса НАШИМ только если мы сами отправляли «Фарма» в последние 45 секунд
    // (чтобы не накручивать чужие сборы из общего чата).
    if (st.last_sent_at <= 0 || now - st.last_sent_at > 45) return 0;

    std::string t_str = format_time_hms(static_cast<std::time_t>(now));
    st.last_log = "[" + t_str + "] " + (text.size() > 140 ? text.substr(0, 137) + "…" : text);

    bool is_fail = (text.find("НЕ ЗАЧЁТ") != std::string::npos ||
                    text.find("НЕ ЗАЧЕТ") != std::string::npos ||
                    text.find("Попробуйте через") != std::string::npos ||
                    text.find("следующий сбор") != std::string::npos);

    if (is_fail) {
        long long cd = parse_cooldown_seconds(text);
        if (cd > 0 && cd <= 24 * 3600) {
            st.next_farm_at = now + cd + 15;
        }
        st.last_sent_at = 0; // ответ обработан
    } else if (text.find("ЗАЧЁТ") != std::string::npos ||
               text.find("ЗАЧЕТ") != std::string::npos ||
               text.find("собрана") != std::string::npos ||
               text.find("Ферма") != std::string::npos) {
        st.farm_count++;
        st.last_farm_time = t_str;
        long long earned = parse_earned_coins(text);
        if (earned > 0) st.coins += earned;
        st.next_farm_at = now + get_interval_sec(ctx, api);
        st.last_sent_at = 0; // ответ обработан, не считаем повторно
    }

    save_state(ctx, api, st);
    return 0;
}

static const koto_setting_field SETTINGS[] = {
    {
        "interval_minutes",
        "[ru] Интервал авто-фермы в минутах (по умолчанию 241 = 4ч 1м) [en] Auto-farm interval in minutes (default 241 = 4h 1m)",
        KOTO_FIELD_INT,
        "241",
        nullptr
    },
    {
        "farm_command",
        "[ru] Текст команды фарма для Iris (по умолчанию Фарма) [en] Farm command text sent to Iris (default Фарма)",
        KOTO_FIELD_STR,
        "Фарма",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"iris",    cmd_iris,    KOTO_LEVEL_TRUSTED, "[ru] Панель помощника и авто-фермы Iris (раз в 4ч) [en] Iris bot assistant & 4h auto-farm panel", nullptr},
    {"irf",     cmd_iris,    KOTO_LEVEL_TRUSTED, "[ru] Алиас для .iris [en] Alias for .iris", nullptr},
    {"irchat",  cmd_irchat,  KOTO_LEVEL_OWNER,   "[ru] Установить текущий чат (или ID) для авто-фермы Iris [en] Set current chat (or ID) for Iris auto-farm", "[chat_id]"},
    {"irfarm",  cmd_irfarm,  KOTO_LEVEL_TRUSTED, "[ru] Собрать ферму Iris сейчас [en] Harvest Iris farm now", nullptr},
    {"irbag",   cmd_irbag,   KOTO_LEVEL_TRUSTED, "[ru] Посмотреть мешок Iris [en] View Iris inventory", nullptr},
    {"irlogs",  cmd_irlogs,  KOTO_LEVEL_TRUSTED, "[ru] Логи событий Iris бота [en] View Iris bot logs", nullptr},
    {"irreset", cmd_irreset, KOTO_LEVEL_OWNER,   "[ru] Сбросить статистику и остановить авто-ферму Iris [en] Reset Iris stats and stop auto-farm", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "iris",
    "[ru] Помощник и реальная авто-ферма Iris (отправка «Фарма» каждые 4 часа по таймеру, парсинг кулдауна и коинов). [en] Iris bot assistant & real 4h auto-farm timer with cooldown and coin tracking.",
    VERSION,
    74,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    on_watch,
    KOTO_WATCH_ALL,
    on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/iris.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}

extern "C" __attribute__((visibility("default"))) void koto_module_on_load(koto_ctx* ctx, const koto_api* api) {
    IrisState st = load_state(ctx, api);
    if (st.auto_farm) {
        sync_timer(ctx, api, true);
    }
}

extern "C" __attribute__((visibility("default"))) void koto_module_on_timer(koto_ctx* ctx, const koto_api* api, const char* timer_id) {
    if (!timer_id || std::strcmp(timer_id, TIMER_ID) != 0) return;
    maybe_run_autofarm(ctx, api);
}
