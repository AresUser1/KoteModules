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

constexpr const char* VERSION = "1.3.1";

static std::string base64_encode(const unsigned char* data, size_t len) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned int v = (static_cast<unsigned int>(data[i]) << 16)
                       | (i + 1 < len ? (static_cast<unsigned int>(data[i + 1]) << 8) : 0)
                       | (i + 2 < len ? static_cast<unsigned int>(data[i + 2]) : 0);
        out.push_back(T[(v >> 18) & 0x3F]);
        out.push_back(T[(v >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? T[(v >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? T[v & 0x3F] : '=');
    }
    return out;
}

static bool is_image_bytes(const unsigned char* d, size_t n, std::string& mime) {
    if (n < 12) return false;
    if (d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) { mime = "image/jpeg"; return true; }
    if (d[0] == 0x89 && d[1] == 0x50 && d[2] == 0x4E && d[3] == 0x47) { mime = "image/png"; return true; }
    if (d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P') { mime = "image/webp"; return true; }
    if (d[0] == 'G' && d[1] == 'I' && d[2] == 'F') { mime = "image/gif"; return true; }
    return false;
}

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

    std::string reply_txt;
    if (api->reply_text) {
        const char* r_text = api->reply_text(ctx);
        if (r_text && r_text[0]) reply_txt = trim(r_text);
    }

    // Проверяем, есть ли прикреплённое фото/картинка в реплае
    std::vector<unsigned char> img_raw;
    std::string img_mime;
    bool has_reply_img = false;
    if (api->reply_msg_id && api->reply_msg_id(ctx) > 0 && api->reply_file) {
        long long decl = api->reply_file(ctx, nullptr, 0);
        if (decl > 0 && decl <= 4 * 1024 * 1024) {
            img_raw.resize(static_cast<size_t>(decl));
            long long got = api->reply_file(ctx, img_raw.data(), static_cast<int>(img_raw.size()));
            if (got > 12) {
                img_raw.resize(static_cast<size_t>(got));
                if (is_image_bytes(img_raw.data(), img_raw.size(), img_mime)) {
                    has_reply_img = true;
                } else {
                    img_raw.clear();
                }
            } else {
                img_raw.clear();
            }
        }
    }

    if (query.empty() && !reply_txt.empty()) query = reply_txt;
    if (query.empty() && has_reply_img) {
        query = en ? "Describe and explain what is on this image" : "Опиши и объясни, что на этом изображении";
    }

    if (query.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Please provide a question: .gf <question> or reply to a message/photo"
                           : "❌ Нужно указать вопрос: .gf <вопрос> или в ответ на сообщение/фото", KOTO_ENT_BOLD);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    // Сообщение о начале генерации
    api->c_reset(ctx);
    api->c_fmt(ctx, has_reply_img
        ? (en ? "🔄 Reading image & asking AI…" : "🔄 Распознаю картинку и спрашиваю AI…")
        : (en ? "🔄 Asking ChatGPT…" : "🔄 Спрашиваю ChatGPT…"), KOTO_ENT_BOLD);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);

    // Если есть фото в реплае — готовим base64 (для Vision API) и OCR-текст (для бесплатных текстовых моделей)
    std::string img_b64;
    std::string ocr_text;
    std::string effective_query = query;
    if (has_reply_img) {
        img_b64 = base64_encode(img_raw.data(), img_raw.size());
        // Бесплатный OCR (OCR.space Engine 2, RU+EN) через http_post (без лимита 128 КБ!)
        if (api->http_post && img_raw.size() <= 1024 * 1024) {
            std::string data_uri = "data:" + img_mime + ";base64," + img_b64;
            std::string form = "apikey=helloworld&language=rus&isOverlayRequired=false&OCREngine=2&base64Image=" + url_encode(data_uri);
            std::string hdrs = "Content-Type: application/x-www-form-urlencoded\r\nUser-Agent: Mozilla/5.0\r\n";
            std::vector<unsigned char> obuf(256 * 1024, 0);
            long long on = api->http_post(ctx, "https://api.ocr.space/parse/image", form.c_str(), hdrs.c_str(), obuf.data(), static_cast<int>(obuf.size()) - 1);
            if (on > 0) {
                try {
                    auto oj = nlohmann::json::parse(reinterpret_cast<const char*>(obuf.data()),
                                                    reinterpret_cast<const char*>(obuf.data()) + on);
                    if (oj.contains("ParsedResults") && oj["ParsedResults"].is_array() && !oj["ParsedResults"].empty()) {
                        ocr_text = trim(oj["ParsedResults"][0].value("ParsedText", ""));
                    }
                } catch (...) {}
            }
        }
        std::string ctx_block;
        if (!ocr_text.empty()) {
            ctx_block += (en ? "[Text recognized from attached image]:\n"
                             : "[Текст, распознанный с прикреплённого изображения]:\n") + ocr_text + "\n\n";
        }
        if (!reply_txt.empty() && reply_txt != query) {
            ctx_block += (en ? "[Image caption]: " : "[Подпись к изображению]: ") + reply_txt + "\n\n";
        }
        if (!ctx_block.empty()) {
            effective_query = ctx_block + (en ? "[User question]: " : "[Вопрос пользователя]: ") + query;
        }
    }

    // Модель, опциональный API-ключ и кастомный endpoint из настроек (.cfg)
    char model_buf[96] = {0};
    std::string model = "auto";
    if (api->cfg_get && api->cfg_get(ctx, "model", model_buf, sizeof(model_buf) - 1) > 0 && model_buf[0]) {
        model = trim(model_buf);
    } else if (api->setting_get && api->setting_get(ctx, "model", model_buf, sizeof(model_buf) - 1) > 0 && model_buf[0]) {
        model = trim(model_buf);
    }
    if (model == "openai" || model == "gpt-4o" || model == "openai-fast" || model.empty()) {
        model = "auto";
    }

    char key_buf[256] = {0};
    std::string api_key;
    if (api->cfg_get && api->cfg_get(ctx, "api_key", key_buf, sizeof(key_buf) - 1) > 0 && key_buf[0]) {
        api_key = trim(key_buf);
    }

    char base_buf[256] = {0};
    std::string base_url;
    if (api->cfg_get && api->cfg_get(ctx, "base_url", base_buf, sizeof(base_buf) - 1) > 0 && base_buf[0]) {
        base_url = trim(base_buf);
    }
    // Если пользователь не задал кастомный endpoint/ключ — используем YQCloud (без ключа и лимитов) первым
    bool has_custom_api = (!api_key.empty()) || (!base_url.empty() && base_url.find("llm7.io") == std::string::npos);

    std::string answer;
    std::string used_model = model;
    int last_status = 0;
    bool got_ok = false;

    auto try_openai_api = [&](const std::string& url, const std::vector<std::string>& models, const std::string& key, bool send_vision) {
        for (const auto& m : models) {
            nlohmann::json msg_content;
            if (send_vision && has_reply_img && !img_b64.empty()) {
                msg_content = nlohmann::json::array({
                    {{"type", "text"}, {"text", effective_query}},
                    {{"type", "image_url"}, {"image_url", {{"url", "data:" + img_mime + ";base64," + img_b64}}}}
                });
            } else {
                msg_content = effective_query;
            }
            nlohmann::json payload = {
                {"model", m},
                {"messages", {{{"role", "user"}, {"content", msg_content}}}}
            };
            std::string body_str = payload.dump();
            if (send_vision && has_reply_img && api->http_post) {
                std::string hdrs = "Content-Type: application/json\r\nUser-Agent: KoteLoader-FreeGPT/1.3.1\r\n";
                if (!key.empty()) hdrs += "Authorization: Bearer " + key + "\r\n";
                std::vector<unsigned char> rbuf(512 * 1024, 0);
                long long rn = api->http_post(ctx, url.c_str(), body_str.c_str(), hdrs.c_str(), rbuf.data(), static_cast<int>(rbuf.size()) - 1);
                if (rn > 0) {
                    try {
                        auto bj = nlohmann::json::parse(reinterpret_cast<const char*>(rbuf.data()),
                                                        reinterpret_cast<const char*>(rbuf.data()) + rn);
                        if (bj.contains("choices") && bj["choices"].is_array() && !bj["choices"].empty()) {
                            const auto& msg = bj["choices"][0]["message"];
                            if (msg.is_object() && msg.contains("content") && msg["content"].is_string()) {
                                answer = trim(msg["content"].get<std::string>());
                                if (!answer.empty()) {
                                    used_model = m + " (vision)";
                                    got_ok = true;
                                    return true;
                                }
                            }
                        }
                    } catch (...) {}
                }
                continue;
            }
            nlohmann::json headers = {
                {"Content-Type", "application/json"},
                {"User-Agent", "KoteLoader-FreeGPT/1.3.1"}
            };
            if (!key.empty()) {
                headers["Authorization"] = "Bearer " + key;
            }
            nlohmann::json hreq = {
                {"url", url},
                {"method", "POST"},
                {"timeout_ms", 45000},
                {"headers", headers},
                {"body", body_str}
            };
            std::string hraw = koto::services::http_request(ctx, api, hreq.dump());
            if (hraw.empty()) continue;
            try {
                auto hr = nlohmann::json::parse(hraw);
                last_status = hr.value("status", 0);
                std::string body = hr.value("body", "");
                if (hr.value("ok", false) && last_status >= 200 && last_status < 300) {
                    auto bj = nlohmann::json::parse(body);
                    if (bj.contains("choices") && bj["choices"].is_array() && !bj["choices"].empty()) {
                        const auto& msg = bj["choices"][0]["message"];
                        if (msg.is_object() && msg.contains("content") && msg["content"].is_string()) {
                            answer = trim(msg["content"].get<std::string>());
                            if (!answer.empty()) {
                                used_model = m;
                                got_ok = true;
                                return true;
                            }
                        }
                    }
                } else {
                    if (last_status == 429 || last_status == 402) return false;
                }
            } catch (...) {}
        }
        return false;
    };

    auto try_yqcloud = [&]() {
        nlohmann::json payload = {
            {"prompt", effective_query},
            {"userId", "#/chat/koteloader"},
            {"network", true},
            {"system", ""},
            {"withoutContext", false},
            {"stream", false}
        };
        nlohmann::json hreq = {
            {"url", "https://api.binjie.fun/api/generateStream"},
            {"method", "POST"},
            {"timeout_ms", 45000},
            {"headers", {
                {"Content-Type", "application/json"},
                {"Origin", "https://chat18.aichatos.xyz"},
                {"Referer", "https://chat18.aichatos.xyz/"},
                {"User-Agent", "Mozilla/5.0 (Linux; Android 15) AppleWebKit/537.36 Chrome/131.0 Mobile Safari/537.36"}
            }},
            {"body", payload.dump()}
        };
        std::string hraw = koto::services::http_request(ctx, api, hreq.dump());
        if (hraw.empty()) return false;
        try {
            auto hr = nlohmann::json::parse(hraw);
            last_status = hr.value("status", 0);
            if (hr.value("ok", false) && last_status >= 200 && last_status < 300) {
                std::string body = trim(hr.value("body", ""));
                if (!body.empty() && body.find("<!DOCTYPE") == std::string::npos && body.find("<html") == std::string::npos) {
                    answer = body;
                    used_model = (has_reply_img && !ocr_text.empty()) ? "yqcloud-gpt + ocr" : "yqcloud-gpt";
                    got_ok = true;
                    return true;
                }
            }
        } catch (...) {}
        return false;
    };

    // 1. Если задан свой api_key или кастомный base_url — сначала идём туда (с Vision если есть фото!)
    if (has_custom_api) {
        std::string url = base_url.empty() ? "https://api.llm7.io/v1/chat/completions" : base_url;
        std::string m = (model == "auto") ? "gpt-oss:20b" : model;
        try_openai_api(url, {m}, api_key, has_reply_img);
    }

    // 2. Бесплатный keyless провайдер #1: YQCloud (+ авто-OCR если в реплае фото)
    if (!got_ok) {
        try_yqcloud();
    }

    // 3. Фоллбэк #2: api.llm7.io
    if (!got_ok) {
        std::vector<std::string> llm7_models;
        if (model != "auto") llm7_models.push_back(model);
        for (const char* fb : {"gpt-oss:20b", "gemma4:31b", "mistral-Nemo-Instruct-2407"}) {
            if (model != fb) llm7_models.push_back(fb);
        }
        try_openai_api("https://api.llm7.io/v1/chat/completions", llm7_models, api_key, false);
    }

    // 4. Фоллбэк #3: Pollinations POST /openai (openai-fast)
    if (!got_ok) {
        try_openai_api("https://text.pollinations.ai/openai", {"openai-fast"}, "", false);
    }

    if (!got_ok || answer.empty()) {
        api->c_reset(ctx);
        if (last_status == 429 || last_status == 402) {
            api->c_fmt(ctx, en
                ? "⏳ Free AI rate limit reached. Wait ~30s and try again, or set api_key in .cfg."
                : "⏳ Лимит бесплатного API. Подожди ~30 сек и повтори, либо укажи api_key в .cfg.",
                KOTO_ENT_BOLD);
        } else {
            std::string err_msg = en
                ? "🚫 Error getting response from AI (HTTP " + std::to_string(last_status) + "). Try again later."
                : "🚫 Ошибка получения ответа от нейросети (HTTP " + std::to_string(last_status) + "). Попробуйте позже.";
            api->c_fmt(ctx, err_msg.c_str(), KOTO_ENT_BOLD);
        }
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }
    model = used_model;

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
        "[ru] Текстовая модель (auto = бесплатная без лимитов, или модель для своего API) [en] Text model (auto = free unlimited, or custom API model)",
        KOTO_FIELD_STR,
        "auto",
        nullptr
    },
    {
        "base_url",
        "[ru] Свой OpenAI-совместимый URL (пусто = авто YQCloud -> llm7 -> Pollinations) [en] Custom OpenAI-compatible URL (empty = auto YQCloud -> llm7 -> Pollinations)",
        KOTO_FIELD_STR,
        "",
        nullptr
    },
    {
        "api_key",
        "[ru] Опциональный Bearer API-ключ (llm7/openrouter/groq) [en] Optional Bearer API key (llm7/openrouter/groq)",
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
    {"gf", cmd_gf, KOTO_LEVEL_TRUSTED, "[ru] Задать вопрос ChatGPT (текст или реплай на фото, без API и ботов) (by kote). [en] Ask ChatGPT (text or reply to a photo, free, no API key or bots) (by kote).", "<question>"},
    {"gfi", cmd_gfi, KOTO_LEVEL_TRUSTED, "[ru] Сгенерировать изображение через Flux AI (by kote). [en] Generate an AI image via Flux (free) (by kote).", "<prompt>"}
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
