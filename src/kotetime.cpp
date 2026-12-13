// kotetime.cpp — KoteTime (порт HerokuTime by @SunnexGB для Kotogram / KoteLoader).
// Показывает, сколько всего времени вы используете Kotogram с момента установки модуля,
// а также поддерживает авто-подстановку плейсхолдера {alltime} / {kotetime} в исходящих сообщениях!
// Команды:
// • .kotetime (алиасы .ktime, .alltime) — показать общее время использования Kotogram
// • .kotetimereset — сбросить счётчик времени на текущий момент
// Автор оригинала: @SunnexGB | Порт C++ ABI 3: Kote

#include "module_abi.h"
#include "koto_utils.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <string>

namespace {

constexpr const char* MODULE_NAME    = "kotetime";
constexpr const char* MODULE_VERSION = "1.0.0";
constexpr const char* DB_KEY_START   = "start_time";

static const long long g_session_start = static_cast<long long>(std::time(nullptr));

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    if (!api || !api->cfg_get) return def;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    return buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y';
}

static long long ensure_start_time(koto_ctx* ctx, const koto_api* api) {
    long long now = static_cast<long long>(std::time(nullptr));
    if (!api || !api->db_get) return g_session_start;
    char buf[64] = {0};
    int n = api->db_get(ctx, DB_KEY_START, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        long long saved = std::atoll(buf);
        if (saved > 1600000000LL) return saved;
    }
    if (api->db_set) {
        std::string s = std::to_string(now);
        api->db_set(ctx, DB_KEY_START, s.c_str());
    }
    return now;
}

static std::string format_duration(long long seconds, bool en) {
    if (seconds < 0) seconds = 0;
    const char* s_sec  = en ? "sec" : "сек";
    const char* s_min  = en ? "min" : "мин";
    const char* s_hour = en ? "h"   : "ч";
    const char* s_day  = en ? "d"   : "д";

    if (seconds < 60) {
        return std::to_string(seconds) + " " + s_sec;
    }
    long long minutes = seconds / 60;
    long long rem_sec = seconds % 60;
    if (minutes < 60) {
        return std::to_string(minutes) + " " + s_min + " " + std::to_string(rem_sec) + " " + s_sec;
    }
    long long hours = minutes / 60;
    long long rem_min = minutes % 60;
    if (hours < 24) {
        return std::to_string(hours) + " " + s_hour + " " + std::to_string(rem_min) + " " + s_min + " " +
               std::to_string(rem_sec) + " " + s_sec;
    }
    long long days = hours / 24;
    long long rem_hour = hours % 24;
    return std::to_string(days) + " " + s_day + " " + std::to_string(rem_hour) + " " + s_hour + " " +
           std::to_string(rem_min) + " " + s_min + " " + std::to_string(rem_sec) + " " + s_sec;
}

static std::string format_date(long long ts) {
    std::time_t t = static_cast<std::time_t>(ts);
    std::tm tm_val{};
    localtime_r(&t, &tm_val);
    char buf[64] = {0};
    std::strftime(buf, sizeof(buf), "%d.%m.%Y %H:%M", &tm_val);
    return std::string(buf);
}

static void cmd_kotetime(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long start_ts = ensure_start_time(ctx, api);
    long long now = static_cast<long long>(std::time(nullptr));
    long long total = now - start_ts;
    long long session = now - g_session_start;

    std::string total_str = format_duration(total, en);
    std::string sess_str = format_duration(session, en);
    std::string since_str = format_date(start_ts);

    api->c_reset(ctx);
    if (en) {
        api->c_fmt(ctx, "⏱ KoteTime", KOTO_ENT_BOLD);
        api->c_text(ctx, "\n\n🐾 Total Kotogram usage: ");
        api->c_fmt(ctx, total_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n⚡ Current session: ");
        api->c_fmt(ctx, sess_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n📅 Tracking since: ");
        api->c_fmt(ctx, since_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n\n💡 Placeholder: ");
        api->c_fmt(ctx, "{alltime}", KOTO_ENT_CODE);
        api->c_text(ctx, " or ");
        api->c_fmt(ctx, "{kotetime}", KOTO_ENT_CODE);
    } else {
        api->c_fmt(ctx, "⏱ KoteTime", KOTO_ENT_BOLD);
        api->c_text(ctx, "\n\n🐾 Всего с Kotogram: ");
        api->c_fmt(ctx, total_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n⚡ Текущая сессия: ");
        api->c_fmt(ctx, sess_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n📅 Отсчёт с: ");
        api->c_fmt(ctx, since_str.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n\n💡 Плейсхолдер: ");
        api->c_fmt(ctx, "{alltime}", KOTO_ENT_CODE);
        api->c_text(ctx, " или ");
        api->c_fmt(ctx, "{kotetime}", KOTO_ENT_CODE);
    }

    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_kotetimereset(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long now = static_cast<long long>(std::time(nullptr));
    if (api->db_set) {
        std::string s = std::to_string(now);
        api->db_set(ctx, DB_KEY_START, s.c_str());
    }

    api->c_reset(ctx);
    api->c_text(ctx, en ? "🔄 KoteTime counter has been reset to 0 sec." : "🔄 Счётчик KoteTime сброшен на 0 сек.");
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// Watcher: фиксируем start_time при первом исходящем сообщении и раскрываем плейсхолдер {alltime}/{kotetime}!
static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!api->is_outgoing || !api->is_outgoing(ctx)) return 0;
    long long start_ts = ensure_start_time(ctx, api);

    if (!get_cfg_bool(ctx, api, "expand_placeholder", true)) return 0;
    const char* raw = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw || !raw[0]) return 0;

    std::string text(raw);
    bool has_all = text.find("{alltime}") != std::string::npos;
    bool has_kote = text.find("{kotetime}") != std::string::npos;
    if (!has_all && !has_kote) return 0;

    // Не трогаем сам вывод команды .kotetime
    if (text.find("KoteTime") != std::string::npos && text.find("🐾") != std::string::npos) return 0;

    bool en = koto_is_lang_en(ctx, api) != 0;
    long long now = static_cast<long long>(std::time(nullptr));
    std::string val = format_duration(now - start_ts, en);

    auto replace_all = [](std::string& s, const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replace_all(text, "{alltime}", val);
    replace_all(text, "{kotetime}", val);

    api->c_reset(ctx);
    api->c_text(ctx, text.c_str());
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    return 0;
}

static const koto_setting_field SETTINGS[] = {
    {
        "expand_placeholder",
        "[ru] Автоматически заменять {alltime} и {kotetime} в исходящих сообщениях на время использования Kotogram [en] Auto-replace {alltime} and {kotetime} in outgoing messages",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"kotetime",      &cmd_kotetime,      KOTO_LEVEL_OWNER, "[ru] Показать, сколько всего времени вы используете Kotogram [en] Show total Kotogram usage time", nullptr},
    {"ktime",         &cmd_kotetime,      KOTO_LEVEL_OWNER, "[ru] Алиас для .kotetime [en] Alias for .kotetime", nullptr},
    {"alltime",       &cmd_kotetime,      KOTO_LEVEL_OWNER, "[ru] Алиас для .kotetime [en] Alias for .kotetime", nullptr},
    {"kotetimereset", &cmd_kotetimereset, KOTO_LEVEL_OWNER, "[ru] Сбросить счётчик KoteTime [en] Reset KoteTime counter", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] KoteTime (порт HerokuTime by @SunnexGB) — считает общее время использования Kotogram с момента установки и поддерживает плейсхолдеры {alltime} / {kotetime}. [en] Shows total Kotogram usage time since installation + {alltime}/{kotetime} placeholders.",
    MODULE_VERSION,
    26,
    KOTO_MOD_NO_TWIN,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_OUTGOING,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/kotetime.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
