// dcdl.cpp — Deubaso Composifity (18+ Video Downloader) для Kotogram / KoteLoader (C++ ABI 3).
// Портировано из dcdl.py (Copyright © 2026 Dinger_JC / @H_SunMods) для Kotogram (by Kote).
// Поддерживаемые сайты: Strip2 (vps402.strip2.co), AnalMedia (anal.media), Rule34Video (rule34video.com),
//                       XGroovy (rt.xgroovy.com / xgroovy.com), PornoBomba (porno-bomba.net).
// • .dcdl <ссылка> (или реплаем / без аргументов — главная панель)
// • Интерактивная инлайн-панель: превью, заголовок, кнопки Скачать / Настройки / История / Инфо / Закрыть
// • Сохранение истории в БД (до 100 записей) и настройки keep_on_disk / save_history
// • Полная RU / EN локализация

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <regex>
#include <string>
#include <vector>

namespace {

using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "dcdl";
constexpr const char* MODULE_VERSION = "1.0.1";
constexpr const char* APP_TITLE      = "Deubaso Composifity";
constexpr const char* APP_VER        = "2026.12.10.3";
constexpr const char* PLACEHOLDER_PREVIEW = "https://raw.githubusercontent.com/Dinger-JC/Deubaso-Composifity/main/main/images/png/preview.png";

static const char* QUALITY_TAGS[] = {"4k", "2k", "1080p", "720p", "640p", "480p", "360p", "240p", "144p"};

struct PanelState {
    long long chat_id = 0;
    long long owner_id = 0;
    std::string link;
    std::string site_name;
    std::string domain;
    std::string title;
    std::string video_url;
    std::string preview_url;
    std::string status;
    std::string state = "idle"; // idle, ready, downloading, error
    std::string saved_path;
};

static std::mutex g_mtx;
static PanelState g_win;

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def_val) {
    char buf[32] = {0};
    if (api->cfg_get && api->cfg_get(ctx, key, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::strcmp(buf, "0") != 0 && std::strcmp(buf, "false") != 0;
    }
    if (api->db_get && api->db_get(ctx, key, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::strcmp(buf, "0") != 0 && std::strcmp(buf, "false") != 0;
    }
    return def_val;
}

static void set_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool v) {
    const char* s = v ? "1" : "0";
    if (api->cfg_set) api->cfg_set(ctx, key, s);
    if (api->db_set) api->db_set(ctx, key, s);
}

static std::string extract_url(const std::string& text) {
    std::smatch m;
    static const std::regex re(R"(https?://\S+)");
    if (std::regex_search(text, m, re)) return m[0].str();
    return "";
}

static std::string extract_host(const std::string& url) {
    size_t p = url.find("://");
    if (p == std::string::npos) return "";
    size_t s = p + 3;
    size_t e = url.find_first_of("/?:#", s);
    std::string h = (e == std::string::npos) ? url.substr(s) : url.substr(s, e - s);
    return to_lower_ascii(h);
}

static std::string detect_site_key(const std::string& host, std::string& display_name) {
    if (host.find("strip2.co") != std::string::npos) { display_name = "Strip2"; return "strip2"; }
    if (host == "anal.media" || host.find(".anal.media") != std::string::npos) { display_name = "AnalMedia"; return "analmedia"; }
    if (host.find("rule34video.com") != std::string::npos) { display_name = "Rule34Video"; return "rule34video"; }
    if (host.find("xgroovy.com") != std::string::npos) { display_name = "XGroovy"; return "xgroovy"; }
    if (host.find("porno-bomba.net") != std::string::npos) { display_name = "PornoBomba"; return "pornobomba"; }
    return "";
}

static std::vector<std::string> make_headers(const std::string& domain) {
    return {
        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.6778.109 Safari/537.36",
        "Accept: */*",
        "Accept-Language: ru,en-US;q=0.9,en;q=0.8",
        "Referer: https://" + domain + "/"
    };
}

static std::string decode_html_entities(std::string s) {
    auto rep = [&](const char* from, const char* to) {
        size_t pos = 0;
        size_t flen = std::strlen(from);
        size_t tlen = std::strlen(to);
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, flen, to);
            pos += tlen;
        }
    };
    rep("&amp;", "&"); rep("&quot;", "\""); rep("&#39;", "'");
    rep("&lt;", "<"); rep("&gt;", ">"); rep("&nbsp;", " ");
    return s;
}

static std::string extract_title(const std::string& html, const std::string& site) {
    std::smatch m;
    static const std::regex re_title(R"(<title[^>]*>([\s\S]*?)</title>)", std::regex::icase);
    std::string title;
    if (std::regex_search(html, m, re_title)) {
        title = trim_str(decode_html_entities(m[1].str()));
    }
    if (site == "strip2") {
        title = std::regex_replace(title, std::regex(R"(\s*[-–—]\s*Strip2\.co\s*$)", std::regex::icase), "");
    } else if (site == "analmedia") {
        title = std::regex_replace(title, std::regex(R"(\s*[-–—]\s*AnalMedia\s*$)", std::regex::icase), "");
    } else if (site == "pornobomba") {
        title = std::regex_replace(title, std::regex(R"(\s*порно видео онлайн смотреть бесплатно\s*$)", std::regex::icase), "");
    }
    title = trim_str(title);
    return title.empty() ? "video" : title;
}

static std::string find_video_url(const std::string& site, const std::string& html) {
    std::smatch m;
    if (site == "strip2") {
        std::regex re(R"(href=["']([^"']*vps402\.strip2\.co\.mp4[^"']*)["'])", std::regex::icase);
        std::vector<std::string> srcs;
        auto it = std::sregex_iterator(html.begin(), html.end(), re);
        for (; it != std::sregex_iterator(); ++it) srcs.push_back(decode_html_entities((*it)[1].str()));
        if (srcs.empty()) return "";
        std::string pref = "/x" + std::to_string(srcs.size() - 1) + "/";
        for (const auto& s : srcs) if (s.find(pref) != std::string::npos) return s;
        return srcs.back();
    }
    if (site == "analmedia") {
        std::regex re(R"(<video[\s\S]*?<source[^>]+src=["']([^"']+)["'])", std::regex::icase);
        if (std::regex_search(html, m, re)) return decode_html_entities(m[1].str());
        std::regex re2(R"(<source[^>]+src=["']([^"']+\.mp4[^"']*)["'])", std::regex::icase);
        if (std::regex_search(html, m, re2)) return decode_html_entities(m[1].str());
        return "";
    }
    if (site == "rule34video") {
        std::regex re(R"(<a[^>]*class=["'][^"']*tag_item[^"']*["'][^>]*href=["']([^"']+)["'][^>]*>([\s\S]*?)</a>)", std::regex::icase);
        std::vector<std::pair<std::string, std::string>> items;
        auto it = std::sregex_iterator(html.begin(), html.end(), re);
        for (; it != std::sregex_iterator(); ++it) {
            items.emplace_back(decode_html_entities((*it)[1].str()), to_lower_ascii((*it)[2].str()));
        }
        // Также обратный порядок атрибутов href перед class
        std::regex re2(R"(<a[^>]*href=["']([^"']+)["'][^>]*class=["'][^"']*tag_item[^"']*["'][^>]*>([\s\S]*?)</a>)", std::regex::icase);
        auto it2 = std::sregex_iterator(html.begin(), html.end(), re2);
        for (; it2 != std::sregex_iterator(); ++it2) {
            items.emplace_back(decode_html_entities((*it2)[1].str()), to_lower_ascii((*it2)[2].str()));
        }
        for (const char* tag : QUALITY_TAGS) {
            for (const auto& p : items) {
                if (p.second.find(tag) != std::string::npos) return p.first;
            }
        }
        if (!items.empty()) return items.front().first;
        return "";
    }
    if (site == "xgroovy") {
        std::regex re(R"(<source[^>]+>)", std::regex::icase);
        std::regex re_src(R"(src=["']([^"']+)["'])", std::regex::icase);
        std::regex re_title(R"(title=["']([^"']+)["'])", std::regex::icase);
        std::vector<std::pair<std::string, std::string>> items;
        auto it = std::sregex_iterator(html.begin(), html.end(), re);
        for (; it != std::sregex_iterator(); ++it) {
            std::string tag = (*it)[0].str();
            std::smatch ms, mt;
            if (std::regex_search(tag, ms, re_src)) {
                std::string t = std::regex_search(tag, mt, re_title) ? to_lower_ascii(mt[1].str()) : "";
                items.emplace_back(decode_html_entities(ms[1].str()), t);
            }
        }
        for (const char* q : QUALITY_TAGS) {
            for (const auto& p : items) {
                if (p.second == q) return p.first;
            }
        }
        if (!items.empty()) return items.front().first;
        return "";
    }
    if (site == "pornobomba") {
        std::regex re(R"(https?://[^\s"'<>]+?/get_file/\d+/[0-9a-f]+/\d+/\d+/\d+\.mp4/?)", std::regex::icase);
        if (std::regex_search(html, m, re)) return decode_html_entities(m[0].str());
        return "";
    }
    return "";
}

static std::string find_preview_url(const std::string& site, const std::string& html) {
    std::smatch m;
    if (site == "strip2") {
        std::regex re(R"(https://ru-xts\.spac\.me/tfil/[^"']+\.jpg)");
        if (std::regex_search(html, m, re)) return m[0].str();
    } else if (site == "analmedia") {
        std::regex re(R"(https://anal\.media/uploads/img/[^"']+\.jpg)");
        if (std::regex_search(html, m, re)) return m[0].str();
    } else if (site == "rule34video") {
        for (const char* q : QUALITY_TAGS) {
            std::regex re(std::string(R"(https://rule34video\.com/contents/videos_screenshots/\d+/\d+/preview_)") + q + R"(\.mp4\.jpg)");
            if (std::regex_search(html, m, re)) return m[0].str();
        }
    } else if (site == "xgroovy") {
        std::regex re(R"(https://i\.xgroovy\.com/contents/videos_screenshots/[^"']+\.jpg)");
        if (std::regex_search(html, m, re)) return m[0].str();
    } else if (site == "pornobomba") {
        std::regex re(R"(https://img\.pbembed\.me/contents/videos_screenshots/\d+/\d+/preview_m\.mp4\.jpg)");
        if (std::regex_search(html, m, re)) {
            std::string u = m[0].str();
            size_t p = u.rfind("_m.mp4.jpg");
            if (p != std::string::npos) u.replace(p, 10, ".mp4.jpg");
            return u;
        }
    }
    return PLACEHOLDER_PREVIEW;
}

static std::string sanitize_filename(std::string name) {
    for (char& c : name) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            c = '_';
    }
    if (name.size() > 64) name.resize(64);
    name = trim_str(name);
    return name.empty() ? "dcdl_video" : name;
}

static void save_history_entry(koto_ctx* ctx, const koto_api* api, const std::string& link) {
    if (!api->db_get || !api->db_set) return;
    std::string raw(32768, '\0');
    json arr = json::array();
    int n = api->db_get(ctx, "dcdl_history", raw.data(), (int)raw.size() - 1);
    if (n > 0) {
        raw.resize(n);
        auto parsed = json::parse(raw, nullptr, false);
        if (parsed.is_array()) arr = std::move(parsed);
    }
    arr.push_back({{"ts", (long long)time(nullptr)}, {"link", link}});
    while (arr.size() > 100) arr.erase(arr.begin());
    api->db_set(ctx, "dcdl_history", arr.dump().c_str());
}

// ── Отрисовка окон панели ────────────────────────────────────────────────────

static void render_main_panel(koto_ctx* ctx, const koto_api* api, const PanelState& st) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);
    if (api->c_banner && !st.preview_url.empty()) {
        api->c_banner(ctx, st.preview_url.c_str(), KOTO_BANNER_ABOVE);
    }

    api->c_fmt(ctx, (std::string("🎬 ") + APP_TITLE + "\n").c_str(), KOTO_ENT_BOLD);
    api->c_fmt(ctx, (std::string(en ? "Version: " : "Версия: ") + APP_VER + "\n\n").c_str(), KOTO_ENT_ITALIC);

    if (!st.title.empty()) {
        api->c_fmt(ctx, st.title.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, "\n");
    } else {
        api->c_text(ctx, en ? "Supported: Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba\n"
                            : "Сайты: Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba\n");
    }
    if (!st.site_name.empty()) {
        api->c_text(ctx, en ? "Site: " : "Сайт: ");
        api->c_fmt(ctx, st.site_name.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n");
    }
    api->c_text(ctx, en ? "Status: " : "Статус: ");
    api->c_fmt(ctx, st.status.c_str(), KOTO_ENT_ITALIC);

    if (api->c_button_ex) {
        if (!st.video_url.empty() && st.state != "downloading") {
            api->c_button_ex(ctx, en ? "⬇️ Download" : "⬇️ Скачать", "dcdl:dl", 1, KOTO_BTN_SUCCESS, 0);
        }
        api->c_button_ex(ctx, en ? "⚙️ Settings" : "⚙️ Настройки", "dcdl:cfg", st.video_url.empty() ? 1 : 0, KOTO_BTN_DEFAULT, 0);
        api->c_button_ex(ctx, en ? "📜 History" : "📜 История", "dcdl:hist", 1, KOTO_BTN_DEFAULT, 0);
        api->c_button_ex(ctx, en ? "ℹ️ Info" : "ℹ️ Инфо", "dcdl:info", 0, KOTO_BTN_DEFAULT, 0);
        api->c_button_ex(ctx, en ? "❌ Close" : "❌ Закрыть", "dcdl:close", 1, KOTO_BTN_DANGER, 0);
    } else {
        if (!st.video_url.empty()) api->c_button(ctx, en ? "⬇️ Download" : "⬇️ Скачать", "dcdl:dl", 1);
        api->c_button(ctx, en ? "⚙️ Settings" : "⚙️ Настройки", "dcdl:cfg", 1);
        api->c_button(ctx, en ? "📜 History" : "📜 История", "dcdl:hist", 0);
        api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", "dcdl:close", 1);
    }
}

static void render_settings_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    bool keep = get_cfg_bool(ctx, api, "keep_on_disk", false);
    bool hist = get_cfg_bool(ctx, api, "save_history", true);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "⚙️ Deubaso Composifity — Settings\n\n" : "⚙️ Deubaso Composifity — Настройки\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, (std::string(en ? "• Save history: " : "• Сохранять историю: ") + (hist ? "✅" : "❌") + "\n").c_str());
    api->c_text(ctx, (std::string(en ? "• Keep on disk: " : "• Хранить на диске: ") + (keep ? "✅" : "❌") + "\n").c_str());

    if (api->c_button_ex) {
        api->c_button_ex(ctx, (std::string(en ? "📜 History: " : "📜 История: ") + (hist ? (en ? "ON" : "ВКЛ") : (en ? "OFF" : "ВЫКЛ"))).c_str(),
                         "dcdl:t_hist", 1, hist ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT, 0);
        api->c_button_ex(ctx, (std::string(en ? "💾 Keep file: " : "💾 На диске: ") + (keep ? (en ? "ON" : "ВКЛ") : (en ? "OFF" : "ВЫКЛ"))).c_str(),
                         "dcdl:t_keep", 1, keep ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT, 0);
        api->c_button_ex(ctx, en ? "🗑 Clear history" : "🗑 Очистить историю", "dcdl:clr", 1, KOTO_BTN_DANGER, 0);
        api->c_button_ex(ctx, en ? "⬅️ Back" : "⬅️ Назад", "dcdl:main", 1, KOTO_BTN_DEFAULT, 0);
    } else {
        api->c_button(ctx, en ? "Toggle History" : "История", "dcdl:t_hist", 1);
        api->c_button(ctx, en ? "Toggle Keep" : "На диске", "dcdl:t_keep", 1);
        api->c_button(ctx, en ? "Clear History" : "Очистить", "dcdl:clr", 1);
        api->c_button(ctx, en ? "Back" : "Назад", "dcdl:main", 1);
    }
}

static void render_history_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "📜 Download History\n\n" : "📜 История проверенных ссылок\n\n", KOTO_ENT_BOLD);

    std::string raw(32768, '\0');
    json arr = json::array();
    if (api->db_get) {
        int n = api->db_get(ctx, "dcdl_history", raw.data(), (int)raw.size() - 1);
        if (n > 0) {
            raw.resize(n);
            auto parsed = json::parse(raw, nullptr, false);
            if (parsed.is_array()) arr = std::move(parsed);
        }
    }

    if (arr.empty()) {
        api->c_text(ctx, en ? "History is empty." : "История пуста.");
    } else {
        int shown = 0;
        for (auto it = arr.rbegin(); it != arr.rend() && shown < 15; ++it, ++shown) {
            if (!it->is_object()) continue;
            time_t ts = (time_t)it->value("ts", 0LL);
            std::string link = it->value("link", "");
            struct tm tm_buf;
            localtime_r(&ts, &tm_buf);
            char tbuf[32];
            snprintf(tbuf, sizeof(tbuf), "%02d.%02d %02d:%02d", tm_buf.tm_mday, tm_buf.tm_mon + 1, tm_buf.tm_hour, tm_buf.tm_min);
            api->c_text(ctx, (std::string("• ") + tbuf + " — ").c_str());
            if (api->c_url) api->c_url(ctx, link.c_str(), link.c_str());
            else api->c_text(ctx, link.c_str());
            api->c_text(ctx, "\n");
        }
    }

    api->c_button(ctx, en ? "⬅️ Back" : "⬅️ Назад", "dcdl:main", 1);
}

static void render_info_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);
    api->c_fmt(ctx, (std::string("ℹ️ ") + APP_TITLE + " (" + APP_VER + ")\n\n").c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, en
        ? "Video downloader for Strip2, AnalMedia, Rule34Video, XGroovy and PornoBomba.\nPorted to Kotogram C++ ABI 3.\nUsage: .dcdl <url> (or reply to a link)"
        : "Загрузчик видео с сайтов Strip2, AnalMedia, Rule34Video, XGroovy и PornoBomba.\nПорт для Kotogram C++ ABI 3.\nИспользование: .dcdl <ссылка> (или реплаем)");
    api->c_button(ctx, en ? "⬅️ Back" : "⬅️ Назад", "dcdl:main", 1);
}

// ── Команда .dcdl ────────────────────────────────────────────────────────────

static void cmd_dcdl(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;

    std::string raw_args = (api->cmd_args && api->cmd_args(ctx)) ? std::string(api->cmd_args(ctx)) : "";
    std::string link = extract_url(raw_args);
    if (link.empty() && api->reply_text && api->reply_text(ctx)) {
        link = extract_url(api->reply_text(ctx));
    }

    PanelState st;
    st.chat_id = cid;
    st.owner_id = sender;
    st.preview_url = PLACEHOLDER_PREVIEW;

    if (link.empty()) {
        st.status = en ? "Send .dcdl <url> to analyze a video" : "Отправьте .dcdl <ссылка> для разбора видео";
        { std::lock_guard<std::mutex> lk(g_mtx); g_win = st; }
        render_main_panel(ctx, api, st);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    st.link = link;
    st.domain = extract_host(link);
    std::string site = detect_site_key(st.domain, st.site_name);
    if (site.empty()) {
        st.state = "error";
        st.status = en ? "Unsupported site (only Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba)"
                       : "Сайт не поддерживается (только Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba)";
        { std::lock_guard<std::mutex> lk(g_mtx); g_win = st; }
        render_main_panel(ctx, api, st);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (get_cfg_bool(ctx, api, "save_history", true)) {
        save_history_entry(ctx, api, link);
    }

    // Показываем статус подключения сразу
    api->c_reset(ctx);
    api->c_text(ctx, en ? "⏳ Connecting and extracting video..." : "⏳ Подключение и поиск видео...");
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);

    auto headers = make_headers(st.domain);
    std::string html = koto_utils::http_get(api, ctx, link, headers, 30);
    if (html.empty()) {
        st.state = "error";
        st.status = en ? "Failed to fetch page" : "Не удалось загрузить страницу";
    } else {
        st.video_url = find_video_url(site, html);
        st.title = extract_title(html, site);
        st.preview_url = find_preview_url(site, html);
        if (st.video_url.empty()) {
            st.state = "error";
            st.status = en ? "Video extraction error" : "Не удалось извлечь ссылку на видео";
        } else {
            st.state = "ready";
            st.status = en ? "Video is ready! Press Download." : "Видео найдено! Нажмите «Скачать».";
        }
    }

    { std::lock_guard<std::mutex> lk(g_mtx); g_win = st; }
    render_main_panel(ctx, api, st);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Callback обработчик ──────────────────────────────────────────────────────

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw || std::strncmp(raw, "dcdl:", 5) != 0) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    if (api->check_permission && !api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) {
        if (api->cb_answer) api->cb_answer(ctx, en ? "Access denied" : "Нет доступа", 1);
        return;
    }

    std::string act(raw + 5);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;

    if (act == "close") {
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }
    if (act == "main") {
        PanelState st;
        { std::lock_guard<std::mutex> lk(g_mtx); st = g_win; }
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_main_panel(ctx, api, st);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "cfg") {
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_settings_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "hist") {
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_history_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "info") {
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_info_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "t_hist") {
        bool cur = get_cfg_bool(ctx, api, "save_history", true);
        set_cfg_bool(ctx, api, "save_history", !cur);
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_settings_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "t_keep") {
        bool cur = get_cfg_bool(ctx, api, "keep_on_disk", false);
        set_cfg_bool(ctx, api, "keep_on_disk", !cur);
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_settings_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "clr") {
        if (api->db_set) api->db_set(ctx, "dcdl_history", "[]");
        if (api->cb_answer) api->cb_answer(ctx, en ? "History cleared" : "История очищена", 0);
        render_settings_panel(ctx, api);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }
    if (act == "dl") {
        PanelState st;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            if (g_win.video_url.empty()) {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Insert a link first" : "Сначала укажите ссылку", 1);
                return;
            }
            if (g_win.state == "downloading") {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Already downloading" : "Уже скачивается", 1);
                return;
            }
            g_win.state = "downloading";
            g_win.status = en ? "Downloading video..." : "Скачивание видео...";
            st = g_win;
        }

        if (api->cb_answer) api->cb_answer(ctx, en ? "Downloading..." : "Скачивание...", 0);
        render_main_panel(ctx, api, st);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);

        std::string cdir = "/tmp";
        if (api->cache_dir) {
            char cbuf[512] = {0};
            if (api->cache_dir(ctx, cbuf, sizeof(cbuf) - 1) > 0 && cbuf[0]) cdir = cbuf;
        }
        std::string out_path = cdir + "/" + sanitize_filename(st.title) + ".mp4";

        bool ok = false;
        if (api->download_file) {
            ok = (api->download_file(ctx, st.video_url.c_str(), out_path.c_str()) == 0);
        }
        if (!ok) {
            std::string bin = koto_utils::http_get(api, ctx, st.video_url, make_headers(st.domain));
            if (bin.size() > 1024) {
                std::ofstream f(out_path, std::ios::binary);
                if (f.is_open()) {
                    f.write(bin.data(), (std::streamsize)bin.size());
                    ok = true;
                }
            }
        }

        if (!ok) {
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_win.state = "error";
                g_win.status = en ? "Download failed" : "Ошибка скачивания видео";
                st = g_win;
            }
            render_main_panel(ctx, api, st);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }

        long long target_cid = (st.chat_id != 0) ? st.chat_id : cid;
        api->c_reset(ctx);
        api->c_text(ctx, st.title.c_str());
        api->c_send_file(ctx, target_cid, out_path.c_str(), KOTO_NO_REPLY);

        bool keep = get_cfg_bool(ctx, api, "keep_on_disk", false);
        if (!keep) {
            std::remove(out_path.c_str());
        }

        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_win.state = "ready";
            g_win.status = keep ? ((en ? "Saved: " : "Сохранено: ") + out_path) : (en ? "Done <3" : "Готово <3");
            st = g_win;
        }
        render_main_panel(ctx, api, st);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
    }
}

static const koto_setting_field SETTINGS[] = {
    {"keep_on_disk", "[ru] Сохранять скачанные файлы на диск после отправки [en] Keep downloaded files on disk after sending", KOTO_FIELD_BOOL, "0", nullptr},
    {"save_history", "[ru] Сохранять историю проверенных ссылок [en] Save checked video links to history", KOTO_FIELD_BOOL, "1", nullptr},
};

static const koto_command COMMANDS[] = {
    {"dcdl", &cmd_dcdl, KOTO_LEVEL_TRUSTED, "[ru] Загрузчик видео Deubaso Composifity (Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba) [en] Video downloader (Strip2, AnalMedia, Rule34Video, XGroovy, PornoBomba)", "[url]"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Deubaso Composifity — загрузчик видео с Strip2, AnalMedia, Rule34Video, XGroovy и PornoBomba с инлайн-панелью и историей. [en] Deubaso Composifity — video downloader for Strip2, AnalMedia, Rule34Video, XGroovy & PornoBomba.",
    MODULE_VERSION,
    60,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr, 0,
    &on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/dcdl.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
