// antisleep.cpp — Антисон (AntiSleep) для KoteLoader / Kotogram (C++20 ABI 3).
// Поднимает невидимый сквозной оверлей (KOTO_OVERLAY_PASSTHROUGH, касания проходят насквозь),
// переводя процесс приложения и :modsandbox в приоритет IMPORTANT_FOREGROUND (0 сна на Android 14–16).
// Автор: Kote

#include "module_abi.h"
#include <string>
#include <cstring>
#include <ctime>
#include <mutex>
#include <algorithm>

static const char* MODULE_NAME    = "antisleep";
static const char* MODULE_VERSION = "1.0.0";

static std::mutex g_mu;
static time_t g_last_check_ts = 0;

static std::string to_lower_trim(const char* s) {
    if (!s) return "";
    std::string str(s);
    size_t b = str.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = str.find_last_not_of(" \t\r\n");
    str = str.substr(b, e - b + 1);
    for (char& c : str) c = (char)std::tolower((unsigned char)c);
    return str;
}

static bool is_en_lang(koto_ctx* ctx, const koto_api* api) {
    char buf[32] = {0};
    if (api->setting_get && api->setting_get(ctx, "app_lang", buf, sizeof(buf)) > 0) {
        std::string l = to_lower_trim(buf);
        return l == "en" || l.rfind("en_", 0) == 0 || l.rfind("en-", 0) == 0;
    }
    return false;
}

static bool is_overlay_running(koto_ctx* ctx, const koto_api* api) {
    if (!api->overlay_get_state) return false;
    char buf[512] = {0};
    int n = api->overlay_get_state(ctx, buf, sizeof(buf));
    if (n <= 0) return false;
    std::string j(buf, n);
    return j.find("\"running\":true") != std::string::npos ||
           j.find("\"running\": true") != std::string::npos ||
           j.find("\"is_running\":true") != std::string::npos;
}

static bool start_antisleep_overlay(koto_ctx* ctx, const koto_api* api) {
    if (!api->overlay_show) return false;
    int ok = api->overlay_show(ctx, KOTO_OVERLAY_PASSTHROUGH, nullptr);
    if (ok && api->overlay_clear) {
        api->overlay_clear(ctx);
    }
    return ok != 0;
}

static void stop_antisleep_overlay(koto_ctx* ctx, const koto_api* api) {
    if (api->overlay_hide) {
        api->overlay_hide(ctx);
    }
}

static void render_status(koto_ctx* ctx, const koto_api* api, bool enabled, bool running, bool perm_failed) {
    bool en = is_en_lang(ctx, api);
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "⚡ AntiSleep (No-Doze Overlay)\n\n" : "⚡ Антисон (невидимый оверлей)\n\n", KOTO_ENT_BOLD);

    if (perm_failed) {
        api->c_text(ctx, en
            ? "❌ Failed to start overlay.\nGrant «Display over other apps» permission in Android settings (the settings window has been opened) and try again."
            : "❌ Не удалось запустить оверлей.\nВыдай разрешение «Поверх других окон» в настройках Android (окно настроек открылось автоматически) и включи снова.");
    } else {
        api->c_text(ctx, en ? "Mode: " : "Режим: ");
        api->c_fmt(ctx, enabled ? (en ? "✅ ON\n" : "✅ ВКЛ\n") : (en ? "❌ OFF\n" : "❌ ВЫКЛ\n"), KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "Overlay active: " : "Оверлей активен: ");
        api->c_fmt(ctx, running ? (en ? "🟢 Running (0 sleep)\n" : "🟢 Работает (0 сна)\n")
                                : (en ? "⚪ Stopped\n" : "⚪ Остановлен\n"), KOTO_ENT_CODE);
        api->c_text(ctx, en
            ? "\nInvisible passthrough overlay keeps KoteLoader & :modsandbox in IMPORTANT_FOREGROUND without blocking touches."
            : "\nНевидимый сквозной оверлей держит KoteLoader и :modsandbox в приоритете IMPORTANT_FOREGROUND и не мешает нажатиям.");
    }

    const char* btn_txt = enabled
        ? (en ? "🔴 Disable AntiSleep" : "🔴 Выключить Антисон")
        : (en ? "🟢 Enable AntiSleep" : "🟢 Включить Антисон");
    if (api->c_button_ex) {
        api->c_button_ex(ctx, btn_txt, "aslp:toggle", 1, enabled ? KOTO_BTN_DANGER : KOTO_BTN_SUCCESS, 0);
        api->c_button_ex(ctx, en ? "🔄 Refresh" : "🔄 Обновить", "aslp:refresh", 0, KOTO_BTN_PRIMARY, 0);
    } else {
        api->c_button(ctx, btn_txt, "aslp:toggle", 1);
        api->c_button(ctx, en ? "🔄 Refresh" : "🔄 Обновить", "aslp:refresh", 0);
    }
}

static void cmd_antisleep(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);

    if (!api->overlay_show || !api->overlay_hide) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Update KoteLoader APK to support overlay." : "❌ Обновите APK KoteLoader для поддержки оверлея.");
        api->c_edit(ctx, 0);
        return;
    }

    std::string arg = to_lower_trim(api->cmd_args ? api->cmd_args(ctx) : nullptr);
    bool enabled = api->db_get_int(ctx, "enabled", 0) != 0;
    bool perm_failed = false;

    if (arg == "status" || arg == "статус" || arg == "info") {
        bool running = is_overlay_running(ctx, api);
        render_status(ctx, api, enabled, running, false);
        api->c_edit(ctx, 0);
        return;
    }

    bool target_on = enabled;
    if (arg == "on" || arg == "1" || arg == "вкл") {
        target_on = true;
    } else if (arg == "off" || arg == "0" || arg == "выкл") {
        target_on = false;
    } else if (arg.empty()) {
        target_on = !enabled;
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .antisleep [on|off|status]" : "❌ Использование: .antisleep [on|off|status]");
        api->c_edit(ctx, 0);
        return;
    }

    if (target_on) {
        bool ok = start_antisleep_overlay(ctx, api);
        if (ok) {
            api->db_set_int(ctx, "enabled", 1);
            render_status(ctx, api, true, true, false);
        } else {
            api->db_set_int(ctx, "enabled", 0);
            perm_failed = true;
            render_status(ctx, api, false, false, true);
        }
    } else {
        stop_antisleep_overlay(ctx, api);
        api->db_set_int(ctx, "enabled", 0);
        render_status(ctx, api, false, false, false);
    }
    api->c_edit(ctx, 0);
}

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* dp = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!dp || std::strncmp(dp, "aslp:", 5) != 0) return;

    bool en = is_en_lang(ctx, api);
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if ((me == 0 || sender != me) && !api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
        api->cb_answer(ctx, en ? "⛔ Owner only!" : "⛔ Только для владельца!", 1);
        return;
    }

    std::string data(dp);
    if (data == "aslp:refresh") {
        bool enabled = api->db_get_int(ctx, "enabled", 0) != 0;
        bool running = is_overlay_running(ctx, api);
        api->cb_answer(ctx, running ? (en ? "🟢 Active" : "🟢 Активен") : (en ? "⚪ Stopped" : "⚪ Остановлен"), 0);
        render_status(ctx, api, enabled, running, false);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "aslp:toggle") {
        bool enabled = api->db_get_int(ctx, "enabled", 0) != 0;
        if (!enabled) {
            bool ok = start_antisleep_overlay(ctx, api);
            if (ok) {
                api->db_set_int(ctx, "enabled", 1);
                api->cb_answer(ctx, en ? "⚡ AntiSleep ON" : "⚡ Антисон ВКЛ", 0);
                render_status(ctx, api, true, true, false);
            } else {
                api->db_set_int(ctx, "enabled", 0);
                api->cb_answer(ctx, en ? "Grant overlay permission!" : "Выдай разрешение «Поверх окон»!", 1);
                render_status(ctx, api, false, false, true);
            }
        } else {
            stop_antisleep_overlay(ctx, api);
            api->db_set_int(ctx, "enabled", 0);
            api->cb_answer(ctx, en ? "AntiSleep OFF" : "Антисон ВЫКЛ", 0);
            render_status(ctx, api, false, false, false);
        }
        api->c_edit(ctx, 0);
    }
}

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    // Если включён Антисон — раз в 60 сек проверяем, не сбросился ли оверлей (например после рестарта APK), и авто-восстанавливаем
    time_t now = std::time(nullptr);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (now - g_last_check_ts < 60) return 0;
        g_last_check_ts = now;
    }
    if (api->db_get_int(ctx, "enabled", 0) != 0 && api->overlay_show) {
        if (!is_overlay_running(ctx, api)) {
            start_antisleep_overlay(ctx, api);
        }
    }
    return 0;
}

static const koto_command COMMANDS[] = {
    {"antisleep", cmd_antisleep, KOTO_LEVEL_OWNER, "[ru] Вкл/выкл невидимый антисон-оверлей (0 сна на Android) [en] Toggle invisible anti-sleep overlay (no Android doze)", "[on|off|status]"},
    {"nosleep",   cmd_antisleep, KOTO_LEVEL_OWNER, "[ru] Вкл/выкл невидимый антисон-оверлей (алиас .antisleep) [en] Toggle invisible anti-sleep overlay (alias for .antisleep)", "[on|off|status]"},
};

static const koto_module MOD = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Антисон — невидимый сквозной оверлей, который не даёт Android усыплять KoteLoader и модули в фоне. [en] AntiSleep — invisible passthrough overlay that keeps KoteLoader and modules awake in the background.",
    MODULE_VERSION,
    24,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    on_watch,
    KOTO_WATCH_ALL,
    on_callback,
    nullptr,
    0,
    "https://t.me/KoteModulesMint"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MOD;
}
