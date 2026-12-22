// webshot.cpp — Делает скриншоты сайтов по ссылке или реплаю (C++ ABI 3).
// Портирован из @Scp079Modules WebShot (v1.0.0) в KoteLoader C++ ABI 3.
// Команда: .ws [-m] [-f] [-d] <url | reply>

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

static std::string trim_s(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string url_encode(const std::string& s) {
    std::ostringstream oss;
    oss << std::hex << std::uppercase;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            oss << static_cast<char>(c);
        } else {
            oss << '%' << std::setw(2) << std::setfill('0') << int(c);
        }
    }
    return oss.str();
}

static std::string extract_url(const std::string& text) {
    static const std::regex re(R"((?:https?://)?(?:www\.)?[a-zA-Z0-9-]+(?:\.[a-zA-Z0-9-]+)+(?::\d+)?(?:/[^\s<>"']*)?)");
    std::smatch m;
    if (!std::regex_search(text, m, re)) return "";
    std::string raw = m.str(0);
    while (!raw.empty() && std::string(".,);:!?").find(raw.back()) != std::string::npos) {
        raw.pop_back();
    }
    if (raw.rfind("http://", 0) != 0 && raw.rfind("https://", 0) != 0) {
        raw = "https://" + raw;
    }
    return raw;
}

static bool is_valid_image(const unsigned char* d, size_t n) {
    if (!d || n < 2048) return false;
    bool is_png = (d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G');
    bool is_jpg = (d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF);
    bool is_webp = (n > 12 && std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WEBP", 4) == 0);
    return is_png || is_jpg || is_webp;
}

static void send_self(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

static void cmd_ws(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    int def_w = 1920, def_h = 1080;
    bool def_doc = false;
    if (api->cfg_get) {
        char buf[64] = {0};
        if (api->cfg_get(ctx, "width", buf, sizeof(buf) - 1) > 0 && buf[0]) def_w = std::clamp(std::atoi(buf), 320, 3840);
        buf[0] = 0;
        if (api->cfg_get(ctx, "height", buf, sizeof(buf) - 1) > 0 && buf[0]) def_h = std::clamp(std::atoi(buf), 320, 2160);
        buf[0] = 0;
        if (api->cfg_get(ctx, "send_doc", buf, sizeof(buf) - 1) > 0 && buf[0]) def_doc = (buf[0] == '1' || buf[0] == 't');
    }

    bool mobile = false;
    bool full_page = false;
    bool as_doc = def_doc;

    std::string raw = api->cmd_args ? trim_s(api->cmd_args(ctx)) : "";
    std::istringstream iss(raw);
    std::string tok;
    std::string rest;
    while (iss >> tok) {
        if (tok == "-m" || tok == "--mobile") mobile = true;
        else if (tok == "-f" || tok == "--full") full_page = true;
        else if (tok == "-d" || tok == "--doc") as_doc = true;
        else { if (!rest.empty()) rest += " "; rest += tok; }
    }

    std::string url = extract_url(rest);
    if (url.empty() && api->reply_text) {
        const char* rt = api->reply_text(ctx);
        if (rt && rt[0]) url = extract_url(rt);
    }

    if (url.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ No URL found.\n" : "❌ Ссылка не найдена.\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en
            ? "Usage: .ws [-m] [-f] [-d] <url> or reply to a message with a link.\n• -m — mobile (390×844)\n• -f — full page\n• -d — send as document"
            : "Использование: .ws [-m] [-f] [-d] <ссылка> или реплай на сообщение.\n• -m — мобильная версия (390×844)\n• -f — вся страница целиком\n• -d — отправить документом");
        send_self(ctx, api);
        return;
    }

    int w = mobile ? 390 : def_w;
    int h = mobile ? 844 : def_h;
    std::string mode_str = (mobile ? (en ? "mobile" : "мобильный") : (en ? "desktop" : "десктоп"))
                         + std::string(full_page ? (en ? ", full" : ", полная страница") : "");

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "📸 Capturing screenshot...\n" : "📸 Делаю скриншот...\n", KOTO_ENT_BOLD);
    api->c_fmt(ctx, url.c_str(), KOTO_ENT_CODE);
    send_self(ctx, api);

    std::string enc = url_encode(url);
    std::vector<std::pair<std::string, std::string>> providers;
    providers.push_back({
        "microlink.io",
        "https://api.microlink.io/?url=" + enc +
        "&screenshot=true&meta=false&embed=screenshot.url"
        "&viewport.width=" + std::to_string(w) +
        "&viewport.height=" + std::to_string(h) +
        "&viewport.isMobile=" + std::string(mobile ? "true" : "false") +
        "&screenshot.fullPage=" + std::string(full_page ? "true" : "false")
    });
    providers.push_back({
        "thum.io",
        full_page
            ? ("https://image.thum.io/get/width/" + std::to_string(w) + "/fullpage/noanimate/" + url)
            : ("https://image.thum.io/get/width/" + std::to_string(w) + "/crop/" + std::to_string(h) + "/noanimate/" + url)
    });
    providers.push_back({
        "wp.com/mshots",
        "https://s0.wp.com/mshots/v1/" + enc + "?w=" + std::to_string(w) + "&h=" + std::to_string(h)
    });

    std::vector<unsigned char> img(6 * 1024 * 1024);
    long long got_n = -1;
    std::string used_api;

    for (const auto& [pname, purl] : providers) {
        int attempts = (pname == "wp.com/mshots") ? 2 : 1;
        for (int a = 0; a < attempts; ++a) {
            long long n = api->http_get ? api->http_get(ctx, purl.c_str(), img.data(), (int)img.size()) : -1;
            if (n > 2048 && is_valid_image(img.data(), (size_t)n)) {
                got_n = n;
                used_api = pname;
                break;
            }
            if (a + 1 < attempts) std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        }
        if (got_n > 0) break;
    }

    if (got_n <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to capture screenshot.\n" : "❌ Не удалось сделать скриншот.\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "All providers returned an error or timed out." : "Все сервисы вернули ошибку или не ответили вовремя.");
        send_self(ctx, api);
        return;
    }

    bool is_jpg = (img[0] == 0xFF && img[1] == 0xD8);
    std::string fname = is_jpg ? "webshot.jpg" : "webshot.png";

    api->c_reset(ctx);
    api->c_fmt(ctx, "🌐 WebShot", KOTO_ENT_BOLD);
    api->c_text(ctx, (" (" + mode_str + ")\n🔗 ").c_str());
    api->c_fmt(ctx, url.c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, "\n⚙️ API: ");
    api->c_fmt(ctx, used_api.c_str(), KOTO_ENT_CODE);

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (api->c_send_bytes && cid != 0) {
        if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) api->delete_msg(ctx);
        int flags = as_doc ? 0 : KOTO_SEND_AS_PHOTO;
        api->c_send_bytes(ctx, cid, fname.c_str(), img.data(), (int)got_n, flags);
    } else {
        send_self(ctx, api);
    }
}

static const koto_setting_field SETTINGS[] = {
    {"width", "[ru] Ширина десктопа (по умолчанию 1920) [en] Desktop width (default 1920)", KOTO_FIELD_INT, "1920", nullptr},
    {"height", "[ru] Высота десктопа (по умолчанию 1080) [en] Desktop height (default 1080)", KOTO_FIELD_INT, "1080", nullptr},
    {"send_doc", "[ru] Отправлять документом по умолчанию (0/1) [en] Send as document by default (0/1)", KOTO_FIELD_STR, "0", nullptr},
};

static const koto_command COMMANDS[] = {
    {"ws", &cmd_ws, KOTO_LEVEL_TRUSTED, "[ru] Скриншот сайта по ссылке или реплаю (-m мобильный, -f вся страница, -d документ). [en] Website screenshot (-m mobile, -f full page, -d document).", "[-m] [-f] [-d] <url | reply>"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "webshot",
    "[ru] Делает скриншоты сайтов по ссылке или реплаю с поддержкой мобильного вида и полной страницы (by @Scp079Modules). [en] Capture website screenshots via URL or reply with mobile and full-page support (by @Scp079Modules).",
    "1.0.1",
    118,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0,
    nullptr,
    SETTINGS,
    sizeof(SETTINGS) / sizeof(SETTINGS[0]),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/dist/android-arm64-v8a/webshot.so"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
