// quotes.cpp
// Нативный C++ модуль для создания красивых цитат и стикеров из сообщений Telegram
// и генерации фейковых цитат (.q, .fq, .qcfg).
// C++ ABI 3. Автор: Kote.

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <string>
#include <vector>
#include <map>
#include <sstream>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <algorithm>

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
                break;
        }
    }
    return out;
}

// ── Настройки модуля по умолчанию ───────────────────────────────────────────
static const koto_setting_field SETTINGS[] = {
    {
        "bg_color",
        "[ru] Цвет фона цитаты (#162330, black, red и т.д.) [en] Quote background color (#162330, black, red, etc.)",
        KOTO_FIELD_STR,
        "#162330",
        nullptr
    },
    {
        "type",
        "[ru] Формат шаблона цитаты (quote или stories) [en] Quote template format (quote or stories)",
        KOTO_FIELD_CHOICE,
        "quote",
        "quote,stories"
    },
    {
        "emoji_brand",
        "[ru] Стиль отрисовки эмодзи (apple, google, twitter, noto) [en] Emoji rendering style (apple, google, twitter, noto)",
        KOTO_FIELD_CHOICE,
        "apple",
        "apple,google,twitter,noto"
    },
    {
        "width",
        "[ru] Ширина холста цитаты [en] Quote canvas width",
        KOTO_FIELD_INT,
        "512",
        nullptr
    },
    {
        "height",
        "[ru] Высота холста цитаты [en] Quote canvas height",
        KOTO_FIELD_INT,
        "768",
        nullptr
    },
    {
        "scale",
        "[ru] Коэффициент масштабирования (scale) [en] Scale factor",
        KOTO_FIELD_INT,
        "2",
        nullptr
    },
    {
        "max_messages",
        "[ru] Максимальное число сообщений в цитате [en] Maximum number of messages in a quote",
        KOTO_FIELD_INT,
        "15",
        nullptr
    },
    {
        "endpoint",
        "[ru] API эндпоинт генератора цитат [en] Quote generator API endpoint",
        KOTO_FIELD_STR,
        "https://quote.yuri.ly/generate",
        nullptr
    }
};

static const size_t SETTINGS_COUNT = sizeof(SETTINGS) / sizeof(SETTINGS[0]);

struct QuotesConfig {
    std::string bg_color = "#162330";
    std::string type = "quote";
    std::string emoji_brand = "apple";
    int width = 512;
    int height = 768;
    int scale = 2;
    int max_messages = 15;
    std::string endpoint = "https://quote.yuri.ly/generate";
};

static const char* const FALLBACK_ENDPOINTS[] = {
    "https://quote.yuri.ly/generate",
    "https://kok.gay/gayotes/generate"
};

static bool base64_decode(const std::string& in, std::vector<unsigned char>& out) {
    static const int T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1, 0,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    out.clear();
    out.reserve((in.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        int d = T[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<unsigned char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return !out.empty();
}

static bool extract_image(const unsigned char* raw, size_t len, std::vector<unsigned char>& out, bool& is_png) {
    if (!raw || len < 8) return false;

    // 1. Прямой бинарный ответ (WEBP или PNG)
    if (len >= 12 && memcmp(raw, "RIFF", 4) == 0 && memcmp(raw + 8, "WEBP", 4) == 0) {
        out.assign(raw, raw + len);
        is_png = false;
        return true;
    }
    if (len >= 8 && memcmp(raw, "\x89PNG\r\n\x1a\n", 8) == 0) {
        out.assign(raw, raw + len);
        is_png = true;
        return true;
    }

    // 2. JSON-ответ: {"ok":true,"result":{"image":"<base64>","type":"quote"}}
    const char* text = reinterpret_cast<const char*>(raw);
    std::string_view s(text, len);
    size_t k = s.find("\"image\"");
    if (k == std::string_view::npos) k = s.find("\"img\"");
    if (k != std::string_view::npos) {
        size_t col = s.find(':', k);
        if (col != std::string_view::npos) {
            size_t q1 = s.find('"', col);
            if (q1 != std::string_view::npos) {
                size_t q2 = s.find('"', q1 + 1);
                if (q2 != std::string_view::npos && q2 > q1 + 1) {
                    std::string b64(s.substr(q1 + 1, q2 - q1 - 1));
                    if (base64_decode(b64, out)) {
                        if (out.size() >= 8 && memcmp(out.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
                            is_png = true;
                            return true;
                        }
                        if (out.size() >= 12 && memcmp(out.data(), "RIFF", 4) == 0 && memcmp(out.data() + 8, "WEBP", 4) == 0) {
                            is_png = false;
                            return true;
                        }
                        if (out.size() > 100) {
                            is_png = false;
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

static QuotesConfig load_config(koto_ctx* ctx, const koto_api* api) {
    QuotesConfig c;
    if (!api || !api->cfg_get) return c;

    char buf[256];
    auto get_str = [&](const char* key, std::string& dest) {
        int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
        if (n > 0) { buf[n] = '\0'; dest = trim(buf); }
    };
    auto get_int = [&](const char* key, int& dest) {
        int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            try { int v = std::stoi(buf); if (v > 0) dest = v; } catch (...) {}
        }
    };

    get_str("bg_color", c.bg_color);
    get_str("type", c.type);
    get_str("emoji_brand", c.emoji_brand);
    get_int("width", c.width);
    get_int("height", c.height);
    get_int("scale", c.scale);
    get_int("max_messages", c.max_messages);
    get_str("endpoint", c.endpoint);

    if (c.endpoint.empty() || c.endpoint.find("fl1yd.su") != std::string::npos || c.endpoint.find("kok.gay") != std::string::npos) {
        c.endpoint = "https://quote.yuri.ly/generate";
    }
    return c;
}

// ── Преобразование KOTO_ENT_* в имя сущности для Quotes API ──────────────────
static const char* ent_type_to_api(int type) {
    switch (type) {
        case KOTO_ENT_BOLD:         return "bold";
        case KOTO_ENT_ITALIC:       return "italic";
        case KOTO_ENT_UNDERLINE:    return "underline";
        case KOTO_ENT_STRIKE:       return "strikethrough";
        case KOTO_ENT_CODE:         return "code";
        case KOTO_ENT_PRE:          return "pre";
        case KOTO_ENT_URL:          return "text_link";
        case KOTO_ENT_MENTION:      return "mention";
        case KOTO_ENT_SPOILER:      return "spoiler";
        case KOTO_ENT_CUSTOM_EMOJI: return "custom_emoji";
        case KOTO_ENT_BLOCKQUOTE:   return "blockquote";
        default:                    return nullptr;
    }
}

// Формирование JSON-объекта сообщения для API
struct QuoteMessageItem {
    long long sender_id = 0;
    std::string name;
    std::string first_name;
    std::string last_name;
    std::string username;
    std::string text;
    struct Entity {
        int type;
        int off;
        int len;
        long long docid;
        std::string url;
    };
    std::vector<Entity> entities;
};

static std::string build_message_json(const QuoteMessageItem& item) {
    std::ostringstream ss;
    ss << "{";
    ss << "\"from\":{";
    ss << "\"id\":" << item.sender_id << ",";
    ss << "\"name\":\"" << json_escape(item.name.empty() ? "User" : item.name) << "\",";
    ss << "\"first_name\":\"" << json_escape(item.first_name.empty() ? (item.name.empty() ? "User" : item.name) : item.first_name) << "\",";
    if (!item.last_name.empty()) {
        ss << "\"last_name\":\"" << json_escape(item.last_name) << "\",";
    }
    if (!item.username.empty()) {
        ss << "\"username\":\"" << json_escape(item.username) << "\",";
    }
    // Если есть username, передаём прямую ссылку на аватар
    if (!item.username.empty()) {
        ss << "\"photo\":{\"url\":\"https://t.me/i/userpic/320/" << item.username << ".jpg\"}";
    } else {
        ss << "\"photo\":{}";
    }
    ss << "},";
    ss << "\"text\":\"" << json_escape(item.text) << "\",";
    ss << "\"avatar\":true,";
    ss << "\"entities\":[";
    bool first_e = true;
    for (const auto& e : item.entities) {
        const char* t_str = ent_type_to_api(e.type);
        if (!t_str) continue;
        if (!first_e) ss << ",";
        first_e = false;
        ss << "{\"type\":\"" << t_str << "\",\"offset\":" << e.off << ",\"length\":" << e.len;
        if (e.type == KOTO_ENT_URL && !e.url.empty()) {
            ss << ",\"url\":\"" << json_escape(e.url) << "\"";
        } else if (e.type == KOTO_ENT_CUSTOM_EMOJI && e.docid > 0) {
            ss << ",\"custom_emoji_id\":\"" << e.docid << "\"";
        }
        ss << "}";
    }
    ss << "]}";
    return ss.str();
}

struct SenderCacheEntry {
    std::string name;
    std::string first_name;
    std::string last_name;
    std::string username;
};

static void fill_sender_info(koto_ctx* ctx, const koto_api* api, long long uid,
                             std::map<long long, SenderCacheEntry>& cache,
                             QuoteMessageItem& item) {
    item.sender_id = uid;
    if (uid <= 0) {
        if (item.name.empty()) item.name = "User";
        return;
    }
    auto it = cache.find(uid);
    if (it != cache.end()) {
        item.name = it->second.name;
        item.first_name = it->second.first_name;
        item.last_name = it->second.last_name;
        item.username = it->second.username;
        return;
    }

    SenderCacheEntry entry;
    char buf[128];
    if (api->user_name && api->user_name(ctx, uid, buf, sizeof(buf) - 1) > 0) entry.name = buf;
    if (api->user_first_name && api->user_first_name(ctx, uid, buf, sizeof(buf) - 1) > 0) entry.first_name = buf;
    if (api->user_last_name && api->user_last_name(ctx, uid, buf, sizeof(buf) - 1) > 0) entry.last_name = buf;
    if (api->user_username && api->user_username(ctx, uid, buf, sizeof(buf) - 1) > 0) entry.username = buf;
    if (entry.name.empty()) {
        entry.name = entry.first_name;
        if (!entry.last_name.empty()) {
            if (!entry.name.empty()) entry.name += " ";
            entry.name += entry.last_name;
        }
    }
    if (entry.name.empty() && !entry.username.empty()) {
        entry.name = "@" + entry.username;
    }

    item.name = entry.name;
    item.first_name = entry.first_name;
    item.last_name = entry.last_name;
    item.username = entry.username;
    cache[uid] = std::move(entry);
}

// ── .q ──────────────────────────────────────────────────────────────────────
static void cmd_quote(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!api->http_post) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ HTTP POST network API is unavailable on this Kotogram core."
                           : "❌ Сетевой API HTTP POST недоступен на этом ядре Kotogram.", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }

    const char* r_text = api->reply_text ? api->reply_text(ctx) : nullptr;
    long long r_mid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    if (r_mid <= 0 && (!r_text || !r_text[0])) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Reply to a message to create a quote."
                           : "❌ Ответьте на сообщение (реплай), чтобы создать цитату.", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }

    QuotesConfig cfg = load_config(ctx, api);

    const char* raw = api->cmd_args(ctx);
    std::string args = raw ? trim(raw) : "";

    int count = 1;
    bool as_file = false;
    std::string bg_color = cfg.bg_color;

    if (!args.empty()) {
        std::istringstream iss(args);
        std::string token;
        while (iss >> token) {
            if (token == "!file" || token == "file" || token == "png") {
                as_file = true;
            } else {
                bool is_num = true;
                for (char c : token) { if (!std::isdigit((unsigned char)c)) { is_num = false; break; } }
                if (is_num) {
                    try {
                        int val = std::stoi(token);
                        if (val > 0) count = std::min(val, cfg.max_messages);
                    } catch (...) {}
                } else {
                    bg_color = token;
                }
            }
        }
    }

    // Сообщаем статус пользователю
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🎨 Rendering quote..." : "🎨 Рендеринг цитаты...", KOTO_ENT_ITALIC);
    api->c_edit(ctx, 0);

    std::vector<QuoteMessageItem> items;
    std::map<long long, SenderCacheEntry> sender_cache;

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long cur_mid = api->msg_id ? api->msg_id(ctx) : 0;
    long long my_uid = api->get_me ? api->get_me(ctx) : 0;

    // Собираем сообщение из реплая
    QuoteMessageItem rep_item;
    long long r_uid = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;
    rep_item.text = r_text ? r_text : "";
    fill_sender_info(ctx, api, r_uid, sender_cache, rep_item);

    int n_ents = api->reply_entity_count ? api->reply_entity_count(ctx) : 0;
    for (int i = 0; i < n_ents; ++i) {
        int type = 0, off = 0, len = 0;
        long long docid = 0;
        char url[512] = {0};
        if (api->reply_entity && api->reply_entity(ctx, i, &type, &off, &len, &docid, url, sizeof(url))) {
            QuoteMessageItem::Entity e;
            e.type = type;
            e.off = off;
            e.len = len;
            e.docid = docid;
            e.url = url;
            rep_item.entities.push_back(e);
        }
    }

    items.push_back(rep_item);

    // Если запрошено больше 1 сообщения (.q <count>), добираем следующие по порядку из истории чата
    if (count > 1 && r_mid > 0 && cid != 0 && api->get_history_json) {
        std::map<long long, nlohmann::json> by_id;
        long long min_seen_id = 0;

        auto collect_batch = [&](int offset_id, int limit, int add_offset) {
            std::vector<char> hbuf(262144, '\0');
            int n = api->get_history_json(ctx, cid, offset_id, limit, add_offset, hbuf.data(), (int)hbuf.size() - 1);
            if (n <= 0) return;
            auto j = nlohmann::json::parse(hbuf.data(), nullptr, false);
            if (!j.is_array()) return;
            for (const auto& obj : j) {
                if (!obj.is_object()) continue;
                long long id = obj.value("id", 0LL);
                if (id <= 0) continue;
                if (min_seen_id == 0 || id < min_seen_id) min_seen_id = id;
                by_id[id] = obj;
            }
        };

        collect_batch(0, std::max(count * 3 + 10, 60), 0);
        if (by_id.empty() || min_seen_id > r_mid) {
            collect_batch((int)r_mid, count + 12, -(count + 3));
        }

        for (const auto& [id, obj] : by_id) {
            if ((int)items.size() >= count) break;
            if (id <= r_mid || id == cur_mid) continue;

            std::string m_text = obj.value("text", "");
            if (m_text.empty()) continue;

            QuoteMessageItem next_item;
            next_item.text = std::move(m_text);

            long long sid = obj.value("sender_id", 0LL);
            bool is_out = obj.value("out", false);
            if (is_out && my_uid > 0 && (sid == 0 || sid == cid)) {
                sid = my_uid;
            }
            fill_sender_info(ctx, api, sid, sender_cache, next_item);

            if (obj.contains("entities") && obj["entities"].is_array()) {
                for (const auto& ej : obj["entities"]) {
                    if (!ej.is_object()) continue;
                    QuoteMessageItem::Entity ent;
                    ent.type = ej.value("type", 0);
                    ent.off = ej.value("offset", 0);
                    ent.len = ej.value("length", 0);
                    ent.docid = ej.value("document_id", 0LL);
                    ent.url = ej.value("url", "");
                    next_item.entities.push_back(std::move(ent));
                }
            }

            items.push_back(std::move(next_item));
        }
    }

    // Формируем JSON запрос к API
    std::string ext = as_file ? "png" : "webp";

    std::ostringstream payload;
    payload << "{";
    payload << "\"backgroundColor\":\"" << json_escape(bg_color) << "\",";
    payload << "\"width\":" << cfg.width << ",";
    payload << "\"height\":" << cfg.height << ",";
    payload << "\"scale\":" << cfg.scale << ",";
    payload << "\"emojiBrand\":\"" << json_escape(cfg.emoji_brand) << "\",";
    payload << "\"format\":\"" << ext << "\",";
    payload << "\"type\":\"" << json_escape(cfg.type) << "\",";
    payload << "\"messages\":[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) payload << ",";
        payload << build_message_json(items[i]);
    }
    payload << "]}";

    std::vector<std::string> endpoints;
    if (!cfg.endpoint.empty()) endpoints.push_back(cfg.endpoint);
    for (const char* fb : FALLBACK_ENDPOINTS) {
        if (std::find(endpoints.begin(), endpoints.end(), fb) == endpoints.end()) {
            endpoints.push_back(fb);
        }
    }

    std::vector<unsigned char> resp(2 * 1024 * 1024); // 2 MB буфер под ответ
    std::vector<unsigned char> final_img;
    bool is_png = false;
    bool success = false;
    std::string last_err;

    for (const auto& ep : endpoints) {
        // 1. Сначала пробуем прямой эндпоинт (JSON Base64) - гарантирует проход через JNI без усечения NUL-байтами
        long long got = api->http_post(ctx, ep.c_str(), payload.str().c_str(), "Content-Type: application/json", resp.data(), (int)resp.size());
        if (got > 0 && extract_image(resp.data(), (size_t)got, final_img, is_png)) {
            success = true;
            break;
        } else if (got > 0 && got < 256) {
            last_err.assign(reinterpret_cast<char*>(resp.data()), (size_t)got);
        }

        // 2. Фоллбэк: бинарный эндпоинт с расширением (.webp или .png)
        std::string req_url = ep + "." + ext;
        got = api->http_post(ctx, req_url.c_str(), payload.str().c_str(), "Content-Type: application/json", resp.data(), (int)resp.size());
        if (got > 0 && extract_image(resp.data(), (size_t)got, final_img, is_png)) {
            success = true;
            break;
        }
    }

    if (!success || final_img.empty()) {
        api->c_reset(ctx);
        if (!last_err.empty()) {
            api->c_fmt(ctx, en ? "❌ Quote service error: " : "❌ Ошибка сервиса цитат: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, last_err.c_str(), KOTO_ENT_CODE);
        } else {
            api->c_fmt(ctx, en ? "❌ Network request to quote generator failed."
                               : "❌ Ошибка сетевого запроса к генератору цитат.", KOTO_ENT_BOLD);
        }
        api->c_edit(ctx, 0);
        return;
    }

    // Удаляем статусное сообщение
    api->delete_msg(ctx);

    // Отправляем готовую цитату в чат
    std::string fname = as_file ? (is_png ? "Quote.png" : "Quote.webp") : (is_png ? "Quote.png" : "Quote.webp");
    int flags = as_file ? 2 /* KOTO_SEND_AS_FILE */ : 0;
    api->c_reset(ctx);
    api->c_send_bytes(ctx, cid, fname.c_str(), final_img.data(), (int)final_img.size(), flags);
}

// ── .fq (Fake Quote) ────────────────────────────────────────────────────────
static void cmd_fake_quote(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (!api->http_post) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ HTTP POST network API is unavailable on this Kotogram core."
                           : "❌ Сетевой API HTTP POST недоступен на этом ядре Kotogram.", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }

    const char* raw = api->cmd_args(ctx);
    std::string args = raw ? trim(raw) : "";

    const char* r_text = api->reply_text ? api->reply_text(ctx) : nullptr;
    long long r_sender = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;

    if (args.empty() && r_sender <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Usage:\n" : "❌ Использование:\n", KOTO_ENT_BOLD);
        api->c_fmt(ctx, en ? ".fq @username Message text\n.fq Text (replying to someone's message)\n.fq @user1 text1; @user2 text2"
                           : ".fq @username Текст сообщения\n.fq Текст (в ответ на чьё-то сообщение)\n.fq @user1 текст1; @user2 текст2", KOTO_ENT_CODE);
        api->c_edit(ctx, 0);
        return;
    }

    QuotesConfig cfg = load_config(ctx, api);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🎭 Generating fake quote..." : "🎭 Генерирую фейк-цитату...", KOTO_ENT_ITALIC);
    api->c_edit(ctx, 0);

    std::vector<QuoteMessageItem> items;

    if (r_sender > 0 && (args.empty() || args[0] != '@')) {
        // Случай 1: реплай на человека, а в аргументах — текст, который он якобы сказал
        QuoteMessageItem item;
        item.sender_id = r_sender;
        item.text = args.empty() ? (r_text ? r_text : "...") : args;

        char n_buf[128] = {0};
        if (api->user_name && api->user_name(ctx, r_sender, n_buf, sizeof(n_buf) - 1) > 0) item.name = n_buf;
        char fn_buf[128] = {0};
        if (api->user_first_name && api->user_first_name(ctx, r_sender, fn_buf, sizeof(fn_buf) - 1) > 0) item.first_name = fn_buf;
        char ln_buf[128] = {0};
        if (api->user_last_name && api->user_last_name(ctx, r_sender, ln_buf, sizeof(ln_buf) - 1) > 0) item.last_name = ln_buf;
        char un_buf[128] = {0};
        if (api->user_username && api->user_username(ctx, r_sender, un_buf, sizeof(un_buf) - 1) > 0) item.username = un_buf;
        if (item.name.empty()) item.name = "User";

        items.push_back(item);
    } else {
        // Случай 2: разбор сегментов через точку с запятой ";"
        std::istringstream ss_all(args);
        std::string segment;
        while (std::getline(ss_all, segment, ';')) {
            segment = trim(segment);
            if (segment.empty()) continue;

            size_t sp = segment.find_first_of(" \t");
            std::string user_token = (sp == std::string::npos) ? segment : segment.substr(0, sp);
            std::string text_token = (sp == std::string::npos) ? "" : trim(segment.substr(sp + 1));

            QuoteMessageItem item;
            item.text = text_token.empty() ? "..." : text_token;

            long long uid = 0;
            std::string un_lookup;
            if (user_token.size() > 1 && user_token[0] == '@') {
                un_lookup = user_token.substr(1);
            } else {
                try { uid = std::stoll(user_token); } catch (...) { un_lookup = user_token; }
            }

            if (uid == 0 && !un_lookup.empty() && api->resolve) {
                uid = api->resolve(ctx, un_lookup.c_str());
            }

            item.sender_id = uid > 0 ? uid : 12345678LL;
            item.username = un_lookup;

            if (uid > 0) {
                char n_buf[128] = {0};
                if (api->user_name && api->user_name(ctx, uid, n_buf, sizeof(n_buf) - 1) > 0) item.name = n_buf;
                char fn_buf[128] = {0};
                if (api->user_first_name && api->user_first_name(ctx, uid, fn_buf, sizeof(fn_buf) - 1) > 0) item.first_name = fn_buf;
                char ln_buf[128] = {0};
                if (api->user_last_name && api->user_last_name(ctx, uid, ln_buf, sizeof(ln_buf) - 1) > 0) item.last_name = ln_buf;
                char un_buf[128] = {0};
                if (api->user_username && api->user_username(ctx, uid, un_buf, sizeof(un_buf) - 1) > 0) item.username = un_buf;
            }

            if (item.name.empty()) {
                item.name = !un_lookup.empty() ? un_lookup : ("ID " + std::to_string(uid));
                item.first_name = item.name;
            }

            items.push_back(item);
        }
    }

    if (items.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Failed to determine participants for the fake quote."
                           : "❌ Не удалось определить участников для фейк-цитаты.", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }

    std::ostringstream payload;
    payload << "{";
    payload << "\"backgroundColor\":\"" << json_escape(cfg.bg_color) << "\",";
    payload << "\"width\":" << cfg.width << ",";
    payload << "\"height\":" << cfg.height << ",";
    payload << "\"scale\":" << cfg.scale << ",";
    payload << "\"emojiBrand\":\"" << json_escape(cfg.emoji_brand) << "\",";
    payload << "\"format\":\"webp\",";
    payload << "\"type\":\"" << json_escape(cfg.type) << "\",";
    payload << "\"messages\":[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) payload << ",";
        payload << build_message_json(items[i]);
    }
    payload << "]}";

    std::vector<std::string> endpoints;
    if (!cfg.endpoint.empty()) endpoints.push_back(cfg.endpoint);
    for (const char* fb : FALLBACK_ENDPOINTS) {
        if (std::find(endpoints.begin(), endpoints.end(), fb) == endpoints.end()) {
            endpoints.push_back(fb);
        }
    }

    std::vector<unsigned char> resp(2 * 1024 * 1024);
    std::vector<unsigned char> final_img;
    bool is_png = false;
    bool success = false;
    std::string last_err;

    for (const auto& ep : endpoints) {
        // 1. Сначала пробуем прямой эндпоинт (JSON Base64)
        long long got = api->http_post(ctx, ep.c_str(), payload.str().c_str(), "Content-Type: application/json", resp.data(), (int)resp.size());
        if (got > 0 && extract_image(resp.data(), (size_t)got, final_img, is_png)) {
            success = true;
            break;
        } else if (got > 0 && got < 256) {
            last_err.assign(reinterpret_cast<char*>(resp.data()), (size_t)got);
        }

        // 2. Фоллбэк: бинарный .webp
        std::string req_url = ep + ".webp";
        got = api->http_post(ctx, req_url.c_str(), payload.str().c_str(), "Content-Type: application/json", resp.data(), (int)resp.size());
        if (got > 0 && extract_image(resp.data(), (size_t)got, final_img, is_png)) {
            success = true;
            break;
        }
    }

    if (!success || final_img.empty()) {
        api->c_reset(ctx);
        if (!last_err.empty()) {
            api->c_fmt(ctx, en ? "❌ Quote service error: " : "❌ Ошибка сервиса цитат: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, last_err.c_str(), KOTO_ENT_CODE);
        } else {
            api->c_fmt(ctx, en ? "❌ Network request to quote generator failed."
                               : "❌ Ошибка сетевого запроса к генератору цитат.", KOTO_ENT_BOLD);
        }
        api->c_edit(ctx, 0);
        return;
    }

    api->delete_msg(ctx);

    long long cid = api->chat_id(ctx);
    std::string fname = is_png ? "FakeQuote.png" : "FakeQuote.webp";
    api->c_reset(ctx);
    api->c_send_bytes(ctx, cid, fname.c_str(), final_img.data(), (int)final_img.size(), 0);
}

// ── .qcfg ───────────────────────────────────────────────────────────────────
static void cmd_quotes_cfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw = api->cmd_args(ctx);
    std::string args = raw ? trim(raw) : "";

    QuotesConfig cfg = load_config(ctx, api);

    if (args.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "⚙️ Quotes Module Settings:\n\n" : "⚙️ Настройки модуля Quotes:\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "• Background color: " : "• Цвет фона: ");
        api->c_fmt(ctx, cfg.bg_color.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Format: " : "\n• Формат: ");
        api->c_fmt(ctx, cfg.type.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Emoji style: " : "\n• Стиль эмодзи: ");
        api->c_fmt(ctx, cfg.emoji_brand.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Size: " : "\n• Размер: ");
        api->c_fmt(ctx, (std::to_string(cfg.width) + "x" + std::to_string(cfg.height)).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Scale: " : "\n• Масштаб: ");
        api->c_fmt(ctx, std::to_string(cfg.scale).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Max messages: " : "\n• Макс. сообщений: ");
        api->c_fmt(ctx, std::to_string(cfg.max_messages).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? "\n• Endpoint: " : "\n• Эндпоинт: ");
        api->c_fmt(ctx, cfg.endpoint.c_str(), KOTO_ENT_CODE);
        api->c_fmt(ctx, en ? "\n\nChange: " : "\n\nИзменить: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, ".qcfg bg_color black", KOTO_ENT_CODE);
        api->c_edit(ctx, 0);
        return;
    }

    size_t sp = args.find_first_of(" \t");
    std::string key = (sp == std::string::npos) ? args : args.substr(0, sp);
    std::string val = (sp == std::string::npos) ? "" : trim(args.substr(sp + 1));

    for (char& c : key) c = (char)std::tolower((unsigned char)c);

    if (val.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Specify a value: " : "❌ Укажите значение: ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, (".qcfg " + key + (en ? " <value>" : " <значение>")).c_str(), KOTO_ENT_CODE);
        api->c_edit(ctx, 0);
        return;
    }

    if (key == "bg_color" || key == "type" || key == "emoji_brand" || key == "width" ||
        key == "height" || key == "scale" || key == "max_messages" || key == "endpoint") {
        if (api->cfg_set) {
            api->cfg_set(ctx, key.c_str(), val.c_str());
        }
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "✅ Parameter " : "✅ Параметр ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, key.c_str(), KOTO_ENT_CODE);
        api->c_fmt(ctx, en ? " set to " : " установлен в ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, val.c_str(), KOTO_ENT_CODE);
        api->c_edit(ctx, 0);
    } else {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Unknown parameter. Available: bg_color, type, emoji_brand, width, height, scale, max_messages, endpoint."
                           : "❌ Неизвестный параметр. Доступны: bg_color, type, emoji_brand, width, height, scale, max_messages, endpoint.", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
    }
}

static const koto_command COMMANDS[] = {
    {
        "q",
        &cmd_quote,
        KOTO_LEVEL_TRUSTED,
        "[ru] Создать цитату-стикер из реплая (поддержка кол-ва, цвета и !file). [en] Create a quote sticker from reply (supports count, color, and !file).",
        "[count] [color] [!file]"
    },
    {
        "fq",
        &cmd_fake_quote,
        KOTO_LEVEL_TRUSTED,
        "[ru] Создать фейковую цитату (.fq @user текст или .fq текст в реплай). [en] Create a fake quote (.fq @user text or .fq text in reply).",
        "<@user/text>"
    },
    {
        "qcfg",
        &cmd_quotes_cfg,
        KOTO_LEVEL_TRUSTED,
        "[ru] Настройки генератора цитат (цвет, размер, эмодзи, эндпоинт). [en] Quote generator settings (color, size, emoji, endpoint).",
        "[param] [value]"
    }
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "quotes",
    "[ru] Создание стикеров-цитат и фейк-цитат из сообщений Telegram через сервис Quotes API. C++ ABI 3. [en] Create quote stickers and fake quotes from Telegram messages via Quotes API. C++ ABI 3.",
    "1.2.1",
    24,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0,
    nullptr,
    SETTINGS,
    SETTINGS_COUNT,
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/quotes.so"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
