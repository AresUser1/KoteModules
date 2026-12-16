// freegpt.cpp — Бесплатный ChatGPT и генерация изображений БЕЗ API и БЕЗ ботов (C++ ABI 3).
// Портирован из Python-модуля FreeGPT (by kote).
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdlib>

namespace {

constexpr const char* VERSION = "1.0.1";

static std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\n\r");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\n\r");
    return s.substr(start, end - start + 1);
}

static std::string url_encode(const std::string& value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;
    for (unsigned char c : value) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else if (c == ' ') {
            escaped << '+';
        } else {
            escaped << '%' << std::setw(2) << std::uppercase << int(c);
        }
    }
    return escaped.str();
}

// ── Command: .gf <вопрос> ─────────────────────────────────────────────────────
void cmd_gf(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::string query;
    const char* raw_args = api->cmd_args(ctx);
    if (raw_args && raw_args[0]) query = trim(raw_args);

    if (query.empty() && api->reply_text) {
        const char* r_text = api->reply_text(ctx);
        if (r_text && r_text[0]) query = trim(r_text);
    }

    if (query.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Please provide a question: .gf <question> or reply to a message"
                           : "❌ Нужно указать вопрос: .gf <вопрос> или в ответ на сообщение", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    // Сообщение о начале генерации
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🔄 Asking ChatGPT…" : "🔄 Спрашиваю ChatGPT…", KOTO_ENT_BOLD);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);

    // Модель и опциональный API-ключ из настроек (.cfg)
    char model_buf[64] = {0};
    std::string model = "openai-fast";
    if (api->cfg_get && api->cfg_get(ctx, "model", model_buf, sizeof(model_buf) - 1) > 0 && model_buf[0]) {
        model = trim(model_buf);
    } else if (api->setting_get && api->setting_get(ctx, "model", model_buf, sizeof(model_buf) - 1) > 0 && model_buf[0]) {
        model = trim(model_buf);
    }
    if (model == "openai" || model == "gpt-4o" || model.empty()) {
        model = "openai-fast"; // актуальная бесплатная модель Pollinations
    }

    char key_buf[256] = {0};
    std::string api_key;
    if (api->cfg_get && api->cfg_get(ctx, "api_key", key_buf, sizeof(key_buf) - 1) > 0 && key_buf[0]) {
        api_key = trim(key_buf);
    }

    // URL для Pollinations AI API (без сломанного ?model=openai)
    std::string enc = url_encode(query);
    std::string url = "https://text.pollinations.ai/" + enc;
    if (model != "openai-fast") {
        url += "?model=" + url_encode(model);
    }

    std::string answer;
    int http_status = 0;
    bool got_ok = false;

    // Сначала пробуем через http.request.v1 (видим точный HTTP-код 402/400 и поддерживаем Bearer api_key)
    nlohmann::json hreq = {
        {"url", url},
        {"method", "GET"},
        {"timeout_ms", 30000},
        {"headers", {{"User-Agent", "KoteLoader-FreeGPT/1.0.1"}}}
    };
    if (!api_key.empty()) {
        hreq["headers"]["Authorization"] = "Bearer " + api_key;
    }
    std::string hraw = koto::services::http_request(ctx, api, hreq.dump());
    if (!hraw.empty()) {
        try {
            auto hr = nlohmann::json::parse(hraw);
            http_status = hr.value("status", 0);
            if (hr.value("ok", false) && http_status >= 200 && http_status < 300) {
                answer = hr.value("body", "");
                got_ok = !answer.empty();
            } else if (http_status == 402 || http_status == 429) {
                api->c_reset(ctx);
                api->c_fmt(ctx, en
                    ? "⏳ Free AI rate limit: 1 request per 45s. Wait a moment or set api_key in .cfg (enter.pollinations.ai)."
                    : "⏳ Лимит бесплатного API: 1 запрос в 45 сек. Подожди немного или укажи api_key в .cfg (enter.pollinations.ai).",
                    KOTO_ENT_BOLD);
                if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
                else api->c_reply(ctx, 0);
                return;
            } else if (http_status == 400) {
                api->c_reset(ctx);
                api->c_fmt(ctx, en
                    ? "🚫 Pollinations rejected this prompt (HTTP 400). Try rephrasing your question."
                    : "🚫 Pollinations отклонил запрос (HTTP 400). Попробуй перефразировать вопрос.",
                    KOTO_ENT_BOLD);
                if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
                else api->c_reply(ctx, 0);
                return;
            }
        } catch (...) {}
    }

    // Фоллбэк на api->http_get для старых хостов
    if (!got_ok && http_status == 0) {
        std::vector<unsigned char> resp(65536, 0);
        long long n = api->http_get ? api->http_get(ctx, url.c_str(), resp.data(), (int)resp.size() - 1) : -1;
        if (n > 0) {
            answer.assign(reinterpret_cast<char*>(resp.data()), (size_t)n);
            got_ok = true;
        }
    }

    if (!got_ok || answer.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🚫 Error getting response from AI. Please try again later."
                           : "🚫 Ошибка получения ответа от нейросети. Попробуйте позже.", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    // Формируем результат
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "👨‍💻 Question: " : "👨‍💻 Вопрос: ", KOTO_ENT_BOLD);
    api->c_text(ctx, (query + "\n\n").c_str());

    api->c_fmt(ctx, en ? "🤖 Answer:\n" : "🤖 Ответ:\n", KOTO_ENT_BOLD);
    api->c_markdown(ctx, answer.c_str());

    api->c_text(ctx, "\n\n🖥 ");
    api->c_fmt(ctx, en ? "Model: " : "Модель: ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, model.c_str(), KOTO_ENT_CODE);

    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

// ── Command: .gfi <промпт> ────────────────────────────────────────────────────
void cmd_gfi(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::string prompt;
    const char* raw_args = api->cmd_args(ctx);
    if (raw_args && raw_args[0]) prompt = trim(raw_args);

    if (prompt.empty() && api->reply_text) {
        const char* r_text = api->reply_text(ctx);
        if (r_text && r_text[0]) prompt = trim(r_text);
    }

    if (prompt.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Please provide a prompt for generation: .gfi <prompt>"
                           : "❌ Нужно указать промпт для генерации: .gfi <промпт>", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    // Сообщение о начале генерации
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🔄 Generating image (Flux AI)…" : "🔄 Генерирую изображение (Flux AI)…", KOTO_ENT_BOLD);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);

    std::string img_model = "flux";
    char m_buf[64] = {0};
    if (api->setting_get && api->setting_get(ctx, "image_model", m_buf, sizeof(m_buf) - 1) > 0) {
        if (m_buf[0]) img_model = m_buf;
    }

    std::string enc = url_encode(prompt);
    std::string url = "https://image.pollinations.ai/prompt/" + enc + "?model=" + img_model + "&width=1024&height=1024&nologo=true";

    // Скачиваем байты изображения
    std::vector<unsigned char> img_bytes(4 * 1024 * 1024, 0);
    long long n = api->http_get ? api->http_get(ctx, url.c_str(), img_bytes.data(), (int)img_bytes.size()) : -1;

    long long cid = api->chat_id(ctx);

    if (n > 1000) {
        // Формируем подпись
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🖼 Prompt: " : "🖼 Промпт: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, prompt.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, "\n🖥 ");
        api->c_fmt(ctx, en ? "Model: " : "Модель: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, img_model.c_str(), KOTO_ENT_CODE);

        // Отправляем изображение в чат
        if (api->c_send_bytes) {
            api->c_send_bytes(ctx, cid, "freegpt_image.jpg", img_bytes.data(), (int)n, 0);
            if (api->is_outgoing(ctx) && api->delete_msg) {
                api->delete_msg(ctx);
            }
            return;
        }
    }

    // Если не удалось скачать изображение
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🚫 Error generating image. Try a different prompt."
                       : "🚫 Ошибка при генерации изображения. Попробуйте другой промпт.", KOTO_ENT_BOLD);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    (void)ctx; (void)api;
}

static const koto_setting_field SETTINGS[] = {
    {
        "model",
        "[ru] Текстовая модель (по умолчанию openai-fast) [en] Text model (default openai-fast)",
        KOTO_FIELD_STR,
        "openai-fast",
        nullptr
    },
    {
        "api_key",
        "[ru] Опциональный Pollinations API-ключ (без лимита 45с) [en] Optional Pollinations API key (no 45s limit)",
        KOTO_FIELD_STR,
        "",
        nullptr
    },
    {
        "image_model",
        "[ru] Модель генерации изображений (flux, turbo) [en] Image generation model (flux, turbo)",
        KOTO_FIELD_STR,
        "flux",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"gf", cmd_gf, KOTO_LEVEL_TRUSTED, "[ru] Задать вопрос ChatGPT (БЕЗ API, БЕЗ ботов) (by kote) [en] Ask ChatGPT (FREE, no API key, no bots).", "<вопрос>"},
    {"gfi", cmd_gfi, KOTO_LEVEL_TRUSTED, "[ru] Сгенерировать изображение через Flux AI (by kote) [en] Generate AI image via Flux (FREE).", "<промпт>"}
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "freegpt",
    "[ru] Бесплатный ChatGPT и генерация изображений Flux БЕЗ API и БЕЗ ботов (by kote). [en] Free ChatGPT & Flux AI image generation without API keys or bots (by kote).",
    VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr, 0,
    on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/freegpt.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register() {
    return &MODULE;
}
