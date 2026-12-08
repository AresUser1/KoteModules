#include "module_abi.h"
#include "nlohmann/json.hpp"

#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include <random>

namespace {
using json = nlohmann::json;

constexpr const char* VERSION = "1.0.0";

std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\n\r");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\n\r");
    return s.substr(start, end - start + 1);
}

std::string url_encode(const std::string& value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;
    for (char c : value) {
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else {
            escaped << '%' << std::uppercase << ((int)(unsigned char)c) << std::nouppercase;
        }
    }
    return escaped.str();
}

// ── Command: .r34 ────────────────────────────────────────────────────────────
void cmd_r34(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (api->is_outgoing(ctx)) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🔞 Searching art on Rule34…" : "🔞 Ищу арты на Rule34…", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
    }

    const char* raw_args = api->cmd_args(ctx);
    std::string args = raw_args ? trim(raw_args) : "";
    if (args.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Specify tags to search: .r34 <tags>" : "❌ Укажите теги для поиска: .r34 <теги>", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    // Replace spaces with + for tag query
    std::string tag_query;
    for (char c : args) tag_query += (c == ' ') ? '+' : c;

    std::string url = "https://api.rule34.xxx/index.php?page=dapi&s=post&q=index&json=1&limit=25&tags=" + url_encode(tag_query);
    std::vector<unsigned char> resp(256 * 1024, 0);
    long long n = api->http_get ? api->http_get(ctx, url.c_str(), resp.data(), (int)resp.size()) : -1;

    if (n <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to connect to Rule34 API." : "❌ Сбой подключения к API Rule34.", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    try {
        json j = json::parse(std::string(reinterpret_cast<char*>(resp.data()), (size_t)n));
        if (!j.is_array() || j.empty()) {
            api->c_reset(ctx);
            api->c_fmt(ctx, en ? "🔍 Nothing found for your tags." : "🔍 По вашим тегам ничего не найдено.", KOTO_ENT_BOLD);
            if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
            else api->c_reply(ctx, 0);
            return;
        }

        // Pick random post
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<size_t> dist(0, j.size() - 1);
        const auto& post = j[dist(gen)];

        std::string file_url = post.value("file_url", "");
        int score = post.value("score", 0);
        std::string tags = post.value("tags", "");
        if (tags.size() > 100) tags = tags.substr(0, 97) + "…";

        api->c_reset(ctx);
        api->c_fmt(ctx, "🔞 Rule34 (by kote)\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "🏷️ Tags: " : "🏷️ Теги: ");
        api->c_fmt(ctx, tags.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n⭐ Score: " : "\n⭐ Оценка: ");
        api->c_fmt(ctx, std::to_string(score).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n\n🔗 ");
        api->c_url(ctx, en ? "Open original" : "Открыть оригинал", file_url.c_str());

        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    } catch (...) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to parse Rule34 response." : "❌ Ошибка парсинга ответа от Rule34.", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
    }
}

// ── Command: .danbooru ───────────────────────────────────────────────────────
void cmd_danbooru(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (api->is_outgoing(ctx)) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🌸 Searching art on Danbooru…" : "🌸 Ищу арты на Danbooru…", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
    }

    const char* raw_args = api->cmd_args(ctx);
    std::string args = raw_args ? trim(raw_args) : "";
    if (args.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Specify tags: .danbooru <tags>" : "❌ Укажите теги: .danbooru <теги>", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    std::string tag_query;
    for (char c : args) tag_query += (c == ' ') ? '+' : c;

    std::string url = "https://danbooru.donmai.us/posts.json?limit=25&tags=" + url_encode(tag_query);
    std::vector<unsigned char> resp(256 * 1024, 0);
    long long n = api->http_get ? api->http_get(ctx, url.c_str(), resp.data(), (int)resp.size()) : -1;

    if (n <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to connect to Danbooru API." : "❌ Сбой подключения к API Danbooru.", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    try {
        json j = json::parse(std::string(reinterpret_cast<char*>(resp.data()), (size_t)n));
        if (!j.is_array() || j.empty()) {
            api->c_reset(ctx);
            api->c_fmt(ctx, en ? "🔍 Nothing found on Danbooru for your tags." : "🔍 По вашим тегам ничего не найдено на Danbooru.", KOTO_ENT_BOLD);
            if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
            else api->c_reply(ctx, 0);
            return;
        }

        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<size_t> dist(0, j.size() - 1);
        const auto& post = j[dist(gen)];

        std::string file_url = post.value("file_url", "");
        if (file_url.empty()) file_url = post.value("large_file_url", "");
        int score = post.value("score", 0);
        std::string artist = post.value("tag_string_artist", "");

        api->c_reset(ctx);
        api->c_fmt(ctx, "🌸 Danbooru (by kote)\n\n", KOTO_ENT_BOLD);
        if (!artist.empty()) {
            api->c_text(ctx, en ? "🎨 Artist: " : "🎨 Автор: ");
            api->c_fmt(ctx, artist.c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, "\n");
        }
        api->c_text(ctx, en ? "⭐ Score: " : "⭐ Оценка: ");
        api->c_fmt(ctx, std::to_string(score).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n\n🔗 ");
        api->c_url(ctx, en ? "Open art" : "Открыть арт", file_url.c_str());

        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    } catch (...) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to parse Danbooru response." : "❌ Ошибка парсинга Danbooru.", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
    }
}

const koto_command COMMANDS[] = {
    {"r34", cmd_r34, KOTO_LEVEL_TRUSTED, "[ru] Поиск артов на Rule34 по тегам (by kote) [en] Search Rule34 art by tags (by kote).", "[ru] <теги> [en] <tags>"},
    {"danbooru", cmd_danbooru, KOTO_LEVEL_TRUSTED, "[ru] Поиск аниме артов на Danbooru (by kote) [en] Search anime art on Danbooru (by kote).", "[ru] <теги> [en] <tags>"}
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "rule34_searcher",
    "[ru] Поиск артов и картинок на Rule34 и Danbooru (by kote). [en] Rule34 and Danbooru anime art searcher (by kote).",
    VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr, // on_watch
    0,
    nullptr, // on_callback
    nullptr,
    0,
    "https://github.com/AresUser1/KoteModules/blob/main/src/rule34_searcher.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register() {
    return &MODULE;
}
