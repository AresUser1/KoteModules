// top.cpp — Модуль для просмотра топа активности пользователей по количеству сообщений в чате (C++ ABI 3).
// Портирован из Python-модуля Top (Hikka / Telethon). Автор: Kote.
// Особенности:
// • Высокоскоростное сканирование истории сообщений (get_history_json)
// • Полноценная генерация красивого графика-диаграммы (PNG в темной теме Matplotlib) с градиентом, штриховкой и золотыми плашками
// • Поддержка как групповых чатов/супергрупп/каналов, так и личных сообщений (ЛС с собеседником)
// • Детальный форматированный текстовый отчёт с кастомными премиум-эмодзи и процентами активности

#include "module_abi.h"
#include "koto_utils.hpp"
#include "font8x8.hpp"
#include "nlohmann/json.hpp"
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <sstream>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <ctime>
#include <set>
#include <zlib.h>

// ── Кастомные премиум-эмодзи из оригинального модуля ───────────────────────────
static constexpr long long EMOJI_CHAT    = 5323538339062628165LL; // 💬
static constexpr long long EMOJI_LOADING = 5780543148782522693LL; // 🕒

// ── Графика и PNG энкодер ─────────────────────────────────────────────────────

struct Color {
    uint8_t r, g, b;
};

static inline Color color_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return {r, g, b};
}

static inline Color lerp_color(Color c1, Color c2, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    uint8_t r = (uint8_t)(c1.r + (c2.r - c1.r) * t);
    uint8_t g = (uint8_t)(c1.g + (c2.g - c1.g) * t);
    uint8_t b = (uint8_t)(c1.b + (c2.b - c1.b) * t);
    return {r, g, b};
}

class Canvas {
public:
    int width;
    int height;
    std::vector<uint8_t> pixels; // RGB 24-bit

    Canvas(int w, int h, Color bg) : width(w), height(h), pixels(w * h * 3) {
        for (int i = 0; i < w * h; ++i) {
            pixels[i * 3 + 0] = bg.r;
            pixels[i * 3 + 1] = bg.g;
            pixels[i * 3 + 2] = bg.b;
        }
    }

    inline void set_pixel(int x, int y, Color c) {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        int idx = (y * width + x) * 3;
        pixels[idx + 0] = c.r;
        pixels[idx + 1] = c.g;
        pixels[idx + 2] = c.b;
    }

    void fill_rect(int x, int y, int w, int h, Color c) {
        int x2 = std::min(width, x + w);
        int y2 = std::min(height, y + h);
        int x1 = std::max(0, x);
        int y1 = std::max(0, y);
        for (int cy = y1; cy < y2; ++cy) {
            for (int cx = x1; cx < x2; ++cx) {
                set_pixel(cx, cy, c);
            }
        }
    }

    void draw_rect(int x, int y, int w, int h, Color c) {
        draw_line(x, y, x + w - 1, y, c);
        draw_line(x, y + h - 1, x + w - 1, y + h - 1, c);
        draw_line(x, y, x, y + h - 1, c);
        draw_line(x + w - 1, y, x + w - 1, y + h - 1, c);
    }

    void draw_line(int x0, int y0, int x1, int y1, Color c) {
        int dx = std::abs(x1 - x0);
        int dy = std::abs(y1 - y0);
        int sx = (x0 < x1) ? 1 : -1;
        int sy = (y0 < y1) ? 1 : -1;
        int err = dx - dy;
        while (true) {
            set_pixel(x0, y0, c);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 > -dy) {
                err -= dy;
                x0 += sx;
            }
            if (e2 < dx) {
                err += dx;
                y0 += sy;
            }
        }
    }

    // Рисование диагональной штриховки (///) внутри прямоугольника (как в matplotlib set_hatch('///'))
    void draw_hatch(int x, int y, int w, int h, Color c, int step = 8) {
        int x2 = x + w;
        int y2 = y + h;
        for (int offset = -h; offset < w; offset += step) {
            int start_x = x + offset;
            int start_y = y;
            int end_x = start_x + h;
            int end_y = y2;
            // Обрезка линии по границам прямоугольника
            for (int cy = y; cy < y2; ++cy) {
                int cx = start_x + (cy - y);
                if (cx >= x && cx < x2) {
                    set_pixel(cx, cy, c);
                }
            }
        }
    }

    void draw_char(int x, int y, char ch, Color c, int scale = 1) {
        uint8_t uc = (uint8_t)ch;
        if (uc > 127) uc = '?';
        const uint8_t* glyph = font8x8_basic[uc];
        for (int r = 0; r < 8; ++r) {
            uint8_t row = glyph[r];
            for (int b = 0; b < 8; ++b) {
                if ((row >> b) & 1) {
                    if (scale == 1) {
                        set_pixel(x + b, y + r, c);
                    } else {
                        for (int dy = 0; dy < scale; ++dy) {
                            for (int dx = 0; dx < scale; ++dx) {
                                set_pixel(x + b * scale + dx, y + r * scale + dy, c);
                            }
                        }
                    }
                }
            }
        }
    }

    void draw_text(int x, int y, const std::string& str, Color c, int scale = 1) {
        int cx = x;
        for (char ch : str) {
            draw_char(cx, y, ch, c, scale);
            cx += 8 * scale;
        }
    }
};

// ── Транслитерация для отрисовки имён на графике ──────────────────────────────
static std::string transliterate(const std::string& utf8) {
    std::string out;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = (unsigned char)utf8[i];
        if (c < 0x80) {
            if (c >= 32 && c <= 126) out += (char)c;
            else out += ' ';
            i++;
        } else if (c == 0xD0 && i + 1 < utf8.size()) {
            unsigned char c2 = (unsigned char)utf8[i + 1];
            switch (c2) {
                case 0x90: out += "A"; break;
                case 0x91: out += "B"; break;
                case 0x92: out += "V"; break;
                case 0x93: out += "G"; break;
                case 0x94: out += "D"; break;
                case 0x95: out += "E"; break;
                case 0x81: out += "Yo"; break;
                case 0x96: out += "Zh"; break;
                case 0x97: out += "Z"; break;
                case 0x98: out += "I"; break;
                case 0x99: out += "Y"; break;
                case 0x9A: out += "K"; break;
                case 0x9B: out += "L"; break;
                case 0x9C: out += "M"; break;
                case 0x9D: out += "N"; break;
                case 0x9E: out += "O"; break;
                case 0x9F: out += "P"; break;
                case 0xA0: out += "R"; break;
                case 0xA1: out += "S"; break;
                case 0xA2: out += "T"; break;
                case 0xA3: out += "U"; break;
                case 0xA4: out += "F"; break;
                case 0xA5: out += "Kh"; break;
                case 0xA6: out += "Ts"; break;
                case 0xA7: out += "Ch"; break;
                case 0xA8: out += "Sh"; break;
                case 0xA9: out += "Shch"; break;
                case 0xAA: break;
                case 0xAB: out += "Y"; break;
                case 0xAC: break;
                case 0xAD: out += "E"; break;
                case 0xAE: out += "Yu"; break;
                case 0xAF: out += "Ya"; break;
                case 0xB0: out += "a"; break;
                case 0xB1: out += "b"; break;
                case 0xB2: out += "v"; break;
                case 0xB3: out += "g"; break;
                case 0xB4: out += "d"; break;
                case 0xB5: out += "e"; break;
                case 0xB6: out += "zh"; break;
                case 0xB7: out += "z"; break;
                case 0xB8: out += "i"; break;
                case 0xB9: out += "y"; break;
                case 0xBA: out += "k"; break;
                case 0xBB: out += "l"; break;
                case 0xBC: out += "m"; break;
                case 0xBD: out += "n"; break;
                case 0xBE: out += "o"; break;
                case 0xBF: out += "p"; break;
                default: out += " "; break;
            }
            i += 2;
        } else if (c == 0xD1 && i + 1 < utf8.size()) {
            unsigned char c2 = (unsigned char)utf8[i + 1];
            switch (c2) {
                case 0x80: out += "r"; break;
                case 0x81: out += "s"; break;
                case 0x82: out += "t"; break;
                case 0x83: out += "u"; break;
                case 0x84: out += "f"; break;
                case 0x85: out += "kh"; break;
                case 0x86: out += "ts"; break;
                case 0x87: out += "ch"; break;
                case 0x88: out += "sh"; break;
                case 0x89: out += "shch"; break;
                case 0x8A: break;
                case 0x8B: out += "y"; break;
                case 0x8C: break;
                case 0x8D: out += "e"; break;
                case 0x8E: out += "yu"; break;
                case 0x8F: out += "ya"; break;
                case 0x91: out += "yo"; break;
                default: out += " "; break;
            }
            i += 2;
        } else {
            out += " ";
            i++;
            while (i < utf8.size() && (unsigned char)utf8[i] >= 0x80 && (unsigned char)utf8[i] < 0xC0) i++;
        }
    }
    // Сжимаем лишние пробелы
    std::string clean;
    bool last_space = false;
    for (char ch : out) {
        if (ch == ' ') {
            if (!last_space && !clean.empty()) clean += ' ';
            last_space = true;
        } else {
            clean += ch;
            last_space = false;
        }
    }
    return clean;
}

// ── Генератор PNG (RGB24) ─────────────────────────────────────────────────────

static void write_u32_be(std::vector<uint8_t>& out, uint32_t val) {
    out.push_back((val >> 24) & 0xFF);
    out.push_back((val >> 16) & 0xFF);
    out.push_back((val >> 8) & 0xFF);
    out.push_back(val & 0xFF);
}

static void add_chunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    write_u32_be(out, (uint32_t)len);
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && data) {
        out.insert(out.end(), data, data + len);
    }
    uint32_t c = (uint32_t)crc32(0L, Z_NULL, 0);
    c = (uint32_t)crc32(c, out.data() + start, (uInt)(len + 4));
    write_u32_be(out, c);
}

static std::vector<uint8_t> encode_png(const Canvas& cv) {
    std::vector<uint8_t> png;
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), sig, sig + 8);

    // IHDR
    std::vector<uint8_t> ihdr;
    write_u32_be(ihdr, cv.width);
    write_u32_be(ihdr, cv.height);
    ihdr.push_back(8); // 8-bit depth
    ihdr.push_back(2); // Color type 2: RGB
    ihdr.push_back(0); // Compression
    ihdr.push_back(0); // Filter
    ihdr.push_back(0); // Interlace
    add_chunk(png, "IHDR", ihdr.data(), ihdr.size());

    // Scanlines с filter=0
    size_t row_len = 1 + cv.width * 3;
    std::vector<uint8_t> raw(cv.height * row_len);
    for (int y = 0; y < cv.height; ++y) {
        size_t off = y * row_len;
        raw[off] = 0; // Filter None
        std::memcpy(&raw[off + 1], &cv.pixels[y * cv.width * 3], cv.width * 3);
    }

    // Сжатие zlib
    uLongf dest_len = compressBound((uLong)raw.size());
    std::vector<uint8_t> idat(dest_len);
    if (compress(idat.data(), &dest_len, raw.data(), (uLong)raw.size()) != Z_OK) {
        return {};
    }
    idat.resize(dest_len);
    add_chunk(png, "IDAT", idat.data(), idat.size());

    // IEND
    add_chunk(png, "IEND", nullptr, 0);
    return png;
}

// ── Структура записи топа ─────────────────────────────────────────────────────

struct UserStat {
    long long user_id;
    int count;
    std::string name;
    std::string username;
};

// ── Отрисовка графика Matplotlib-стиля ─────────────────────────────────────────

static std::vector<uint8_t> render_top_chart(const std::vector<UserStat>& stats, const std::string& chat_title, int total_scanned) {
    if (stats.empty()) return {};

    int count = (int)stats.size();
    int item_height = 36;
    int top_margin = 75;
    int bottom_margin = 55;
    int left_margin = 250;
    int right_margin = 110;

    int w = 960;
    int h = std::max(480, top_margin + bottom_margin + count * item_height);

    // Тёмный фон matplotlib dark_background
    Color bg_color = color_rgb(18, 18, 28);
    Canvas cv(w, h, bg_color);

    // Заголовок
    cv.draw_text(w / 2 - 130, 20, "TOP USERS BY MESSAGE COUNT", color_rgb(255, 255, 255), 2);

    std::string sub = transliterate(chat_title);
    if (sub.size() > 40) sub = sub.substr(0, 37) + "...";
    sub += " | Total scanned: " + std::to_string(total_scanned);
    cv.draw_text(w / 2 - (int)sub.size() * 4, 46, sub, color_rgb(160, 160, 200), 1);

    int max_val = 1;
    for (const auto& u : stats) {
        if (u.count > max_val) max_val = u.count;
    }

    int bar_area_w = w - left_margin - right_margin;
    int axis_y = h - bottom_margin;

    // Сетка и оси
    Color axis_color = color_rgb(138, 43, 226); // #8A2BE2
    Color grid_color = color_rgb(42, 42, 60);

    // Вертикальные линии сетки
    for (int step = 1; step <= 4; ++step) {
        int gx = left_margin + (bar_area_w * step) / 4;
        cv.draw_line(gx, top_margin - 10, gx, axis_y, grid_color);
        int val_mark = (max_val * step) / 4;
        std::string mark_str = std::to_string(val_mark);
        cv.draw_text(gx - (int)mark_str.size() * 4, axis_y + 8, mark_str, color_rgb(130, 130, 160), 1);
    }

    // Левая и нижняя границы осей
    cv.draw_line(left_margin, top_margin - 10, left_margin, axis_y, axis_color);
    cv.draw_line(left_margin, axis_y, w - right_margin, axis_y, axis_color);

    // Подпись оси X
    cv.draw_text(w / 2 - 48, axis_y + 26, "Message count", color_rgb(255, 255, 255), 1);

    // Отрисовка полос (bars)
    for (int i = 0; i < count; ++i) {
        const auto& item = stats[i];
        int by = top_margin + i * item_height;
        int bh = 22;

        int bw = (int)((double)item.count / max_val * bar_area_w);
        if (bw < 4) bw = 4;

        // Определение цвета бара: топ 3 — золотые плашки, остальные — градиент #8A2BE2 -> #4B0082
        Color bar_color;
        if (i == 0) {
            bar_color = color_rgb(255, 215, 0); // #FFD700 Gold
        } else if (i == 1) {
            bar_color = color_rgb(240, 195, 0); // Gold-bright
        } else if (i == 2) {
            bar_color = color_rgb(212, 175, 55); // Gold-amber
        } else {
            float t = (float)(i - 3) / std::max(1, count - 4);
            bar_color = lerp_color(color_rgb(138, 43, 226), color_rgb(75, 0, 130), t);
        }

        // Заливка бара
        cv.fill_rect(left_margin, by, bw, bh, bar_color);

        // Штриховка '///' как в matplotlib
        Color hatch_color = (i < 3) ? color_rgb(180, 140, 0) : color_rgb(45, 0, 80);
        cv.draw_hatch(left_margin, by, bw, bh, hatch_color, 8);

        // Контур бара
        cv.draw_rect(left_margin, by, bw, bh, color_rgb(0, 0, 0));

        // Имя пользователя слева от оси
        std::string uname = transliterate(!item.username.empty() ? ("@" + item.username) : item.name);
        if (uname.empty()) uname = "User " + std::to_string(item.user_id);
        if (uname.size() > 24) uname = uname.substr(0, 21) + "...";

        int text_x = left_margin - 12 - (int)uname.size() * 8;
        Color name_color = (i < 3) ? color_rgb(255, 225, 120) : color_rgb(220, 220, 235);
        cv.draw_text(text_x, by + 7, uname, name_color, 1);

        // Бейдж #1, #2, #3 и число сообщений справа от бара
        int val_x = left_margin + bw + 12;
        if (i < 3) {
            std::string rank_str = "#" + std::to_string(i + 1);
            cv.draw_text(val_x, by + 7, rank_str, color_rgb(255, 215, 0), 1);
            val_x += 28;
            cv.draw_text(val_x, by + 7, std::to_string(item.count), color_rgb(255, 255, 255), 1);
        } else {
            cv.draw_text(val_x, by + 7, std::to_string(item.count), color_rgb(200, 200, 220), 1);
        }
    }

    return encode_png(cv);
}

// ── Вспомогательные функции ───────────────────────────────────────────────────

static void send_result(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) {
        api->c_edit(ctx, 0);
    } else {
        api->c_reply(ctx, 0);
    }
}

static std::string trim(const std::string& s) {
    size_t first = s.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return "";
    size_t last = s.find_last_not_of(" \t\n\r");
    return s.substr(first, last - first + 1);
}

// ── Настройки v2.0.0 (глобальные, per-chat и блоклист) ────────────────────────

struct TopConfig {
    int top_limit = 20;
    bool show_chart = true;
    bool hide_bots = false;
    bool hide_deleted = true;
    std::string name_mode = "link";   // link | username | plain | id
    std::string msg_filter = "all";   // all | text | media
};

static std::string cfg_key_for_chat(long long cid) {
    return "top_cfg_chat_" + std::to_string(cid);
}

static TopConfig parse_top_cfg(const std::string& raw, const TopConfig& base) {
    TopConfig c = base;
    if (raw.empty()) return c;
    auto j = nlohmann::json::parse(raw, nullptr, false);
    if (!j.is_object()) return c;
    c.top_limit    = std::clamp(j.value("top_limit", c.top_limit), 5, 50);
    c.show_chart   = j.value("show_chart", c.show_chart);
    c.hide_bots    = j.value("hide_bots", c.hide_bots);
    c.hide_deleted = j.value("hide_deleted", c.hide_deleted);
    c.name_mode    = j.value("name_mode", c.name_mode);
    c.msg_filter   = j.value("msg_filter", c.msg_filter);
    return c;
}

static std::string dump_top_cfg(const TopConfig& c) {
    nlohmann::json j = {
        {"top_limit", c.top_limit},
        {"show_chart", c.show_chart},
        {"hide_bots", c.hide_bots},
        {"hide_deleted", c.hide_deleted},
        {"name_mode", c.name_mode},
        {"msg_filter", c.msg_filter},
    };
    return j.dump();
}

static TopConfig load_global_cfg(koto_ctx* ctx, const koto_api* api) {
    TopConfig def;
    if (api->cfg_get) {
        char cbuf[64] = {0};
        if (api->cfg_get(ctx, "TOP_LIMIT", cbuf, sizeof(cbuf) - 1) > 0 && cbuf[0]) {
            int tl = std::atoi(cbuf);
            if (tl >= 5 && tl <= 50) def.top_limit = tl;
        }
    }
    if (!api->db_get) return def;
    char buf[2048] = {0};
    int n = api->db_get(ctx, "top_cfg_global", buf, sizeof(buf) - 1);
    if (n > 0) return parse_top_cfg(std::string(buf, (size_t)n), def);
    return def;
}

static bool has_chat_cfg(koto_ctx* ctx, const koto_api* api, long long cid) {
    if (!api->db_get) return false;
    char buf[16] = {0};
    return api->db_get(ctx, cfg_key_for_chat(cid).c_str(), buf, sizeof(buf) - 1) > 0;
}

static TopConfig load_effective_cfg(koto_ctx* ctx, const koto_api* api, long long cid) {
    TopConfig g = load_global_cfg(ctx, api);
    if (!api->db_get || cid == 0) return g;
    char buf[2048] = {0};
    int n = api->db_get(ctx, cfg_key_for_chat(cid).c_str(), buf, sizeof(buf) - 1);
    if (n > 0) return parse_top_cfg(std::string(buf, (size_t)n), g);
    return g;
}

static void save_cfg(koto_ctx* ctx, const koto_api* api, bool is_chat, long long cid, const TopConfig& c) {
    if (!api->db_set) return;
    std::string k = is_chat ? cfg_key_for_chat(cid) : std::string("top_cfg_global");
    std::string d = dump_top_cfg(c);
    api->db_set(ctx, k.c_str(), d.c_str());
}

static std::set<long long> load_blocklist(koto_ctx* ctx, const koto_api* api) {
    std::set<long long> bl;
    if (!api->db_get) return bl;
    char buf[8192] = {0};
    int n = api->db_get(ctx, "top_blocklist", buf, sizeof(buf) - 1);
    if (n <= 0) return bl;
    auto j = nlohmann::json::parse(buf, buf + n, nullptr, false);
    if (j.is_array()) {
        for (const auto& v : j) {
            if (v.is_number_integer()) bl.insert(v.get<long long>());
        }
    }
    return bl;
}

static void save_blocklist(koto_ctx* ctx, const koto_api* api, const std::set<long long>& bl) {
    if (!api->db_set) return;
    nlohmann::json arr = nlohmann::json::array();
    for (long long uid : bl) arr.push_back(uid);
    std::string d = arr.dump();
    api->db_set(ctx, "top_blocklist", d.c_str());
}

static bool parse_time_range(const std::string& tok, long long& sec_out, std::string& label_out) {
    if (tok.size() < 2) return false;
    char unit = (char)std::tolower((unsigned char)tok.back());
    std::string num_s = tok.substr(0, tok.size() - 1);
    for (char c : num_s) {
        if (!std::isdigit((unsigned char)c)) return false;
    }
    long long n = std::atoll(num_s.c_str());
    if (n <= 0 || n > 10000) return false;
    long long mult = 0;
    if (unit == 'h') mult = 3600LL;
    else if (unit == 'd') mult = 86400LL;
    else if (unit == 'w') mult = 7LL * 86400LL;
    else if (unit == 'm') mult = 30LL * 86400LL;
    else if (unit == 'y') mult = 365LL * 86400LL;
    else return false;
    sec_out = n * mult;
    label_out = num_s + std::string(1, unit);
    return true;
}

static bool is_bot_username(const std::string& u) {
    if (u.size() < 3) return false;
    std::string low = u;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return low.size() >= 3 && low.compare(low.size() - 3, 3, "bot") == 0;
}

static bool is_deleted_name(const std::string& name) {
    if (name.empty()) return true;
    std::string low = name;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return low == "deleted account" || low == "удалённый аккаунт" || low == "удаленный аккаунт";
}

static std::string name_mode_label(const std::string& m, bool en) {
    if (m == "username") return "@username";
    if (m == "plain") return en ? "Plain name" : "Просто имя";
    if (m == "id") return en ? "Name + ID" : "Имя + ID";
    return en ? "Clickable link" : "Ссылка-имя";
}

static std::string filter_label(const std::string& f, bool en) {
    if (f == "text") return en ? "Text only" : "Только текст";
    if (f == "media") return en ? "Media only" : "Только медиа";
    return en ? "All messages" : "Все сообщения";
}

static void render_cfg_menu(koto_ctx* ctx, const koto_api* api, bool is_chat, long long target_cid) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    TopConfig cfg = is_chat ? load_effective_cfg(ctx, api, target_cid) : load_global_cfg(ctx, api);
    bool custom_chat = is_chat && has_chat_cfg(ctx, api, target_cid);

    api->c_reset(ctx);
    api->c_fmt(ctx, is_chat
        ? (en ? "⚙️ Top Settings (Current Chat)\n\n" : "⚙️ Настройки Top (текущий чат)\n\n")
        : (en ? "⚙️ Top Settings (Global)\n\n" : "⚙️ Настройки Top (глобальные)\n\n"), KOTO_ENT_BOLD);

    if (is_chat) {
        api->c_text(ctx, en ? "Mode: " : "Режим: ");
        api->c_fmt(ctx, custom_chat ? (en ? "Custom for chat\n" : "Индивидуальные\n")
                                    : (en ? "Inherited from global\n" : "Из глобальных\n"), KOTO_ENT_CODE);
    }
    api->c_text(ctx, en ? "• Top limit: " : "• Топ пользователей: ");
    api->c_fmt(ctx, (std::to_string(cfg.top_limit) + "\n").c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "• Chart PNG: " : "• График PNG: ");
    api->c_fmt(ctx, en ? (cfg.show_chart ? "ON\n" : "OFF\n") : (cfg.show_chart ? "ВКЛ\n" : "ВЫКЛ\n"), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "• Name display: " : "• Отображение имён: ");
    api->c_fmt(ctx, (name_mode_label(cfg.name_mode, en) + "\n").c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "• Hide bots: " : "• Скрывать ботов: ");
    api->c_fmt(ctx, en ? (cfg.hide_bots ? "ON\n" : "OFF\n") : (cfg.hide_bots ? "ВКЛ\n" : "ВЫКЛ\n"), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "• Hide deleted: " : "• Скрывать удалённых: ");
    api->c_fmt(ctx, en ? (cfg.hide_deleted ? "ON\n" : "OFF\n") : (cfg.hide_deleted ? "ВКЛ\n" : "ВЫКЛ\n"), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "• Message filter: " : "• Фильтр сообщений: ");
    api->c_fmt(ctx, (filter_label(cfg.msg_filter, en) + "\n").c_str(), KOTO_ENT_CODE);

    std::string pfx = is_chat ? ("topcfg:c:" + std::to_string(target_cid) + ":") : "topcfg:g:0:";
    if (api->c_button) {
        api->c_button(ctx, ((en ? "Limit: " : "Топ: ") + std::to_string(cfg.top_limit)).c_str(), (pfx + "limit").c_str(), 1);
        api->c_button(ctx, (std::string(en ? "Chart: " : "График: ") + (cfg.show_chart ? "✅" : "❌")).c_str(), (pfx + "chart").c_str(), 0);
        api->c_button(ctx, ((en ? "Names: " : "Имена: ") + name_mode_label(cfg.name_mode, en)).c_str(), (pfx + "name").c_str(), 1);
        api->c_button(ctx, (std::string(en ? "Hide bots: " : "Без ботов: ") + (cfg.hide_bots ? "✅" : "❌")).c_str(), (pfx + "bots").c_str(), 1);
        api->c_button(ctx, (std::string(en ? "Hide del: " : "Без удал.: ") + (cfg.hide_deleted ? "✅" : "❌")).c_str(), (pfx + "del").c_str(), 0);
        api->c_button(ctx, ((en ? "Filter: " : "Фильтр: ") + filter_label(cfg.msg_filter, en)).c_str(), (pfx + "filter").c_str(), 1);
        if (is_chat && custom_chat) {
            api->c_button(ctx, en ? "♻️ Reset to global" : "♻️ Сбросить на глобальные", (pfx + "reset").c_str(), 1);
        }
        api->c_button(ctx, en ? "✖️ Close" : "✖️ Закрыть", (pfx + "close").c_str(), 1);
    }
}

static void cmd_topcfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    render_cfg_menu(ctx, api, false, 0);
    send_result(ctx, api);
}

static void cmd_chatcfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    render_cfg_menu(ctx, api, true, cid);
    send_result(ctx, api);
}

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    if (!api->cb_data) return;
    std::string data = api->cb_data(ctx) ? api->cb_data(ctx) : "";
    if (data.rfind("topcfg:", 0) != 0) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
        if (api->cb_answer) api->cb_answer(ctx, en ? "❌ Owner only" : "❌ Только для владельца", 1);
        return;
    }

    // format: topcfg:<g|c>:<cid>:<action>
    std::vector<std::string> parts;
    std::stringstream ss(data);
    std::string tok;
    while (std::getline(ss, tok, ':')) parts.push_back(tok);
    if (parts.size() < 4) return;

    bool is_chat = (parts[1] == "c");
    long long target_cid = std::atoll(parts[2].c_str());
    const std::string& act = parts[3];

    if (act == "close") {
        if (api->cb_answer) api->cb_answer(ctx, en ? "Closed" : "Закрыто", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }
    if (act == "reset" && is_chat) {
        if (api->db_del) api->db_del(ctx, cfg_key_for_chat(target_cid).c_str());
        if (api->cb_answer) api->cb_answer(ctx, en ? "♻️ Reset to global" : "♻️ Сброшено на глобальные", 0);
        render_cfg_menu(ctx, api, true, target_cid);
        if (api->c_edit) api->c_edit(ctx, 0);
        return;
    }

    TopConfig cfg = is_chat ? load_effective_cfg(ctx, api, target_cid) : load_global_cfg(ctx, api);
    if (act == "limit") {
        static const int limits[] = {5, 10, 15, 20, 30, 50};
        int next = 10;
        for (size_t i = 0; i < 6; ++i) {
            if (cfg.top_limit == limits[i]) { next = limits[(i + 1) % 6]; break; }
        }
        cfg.top_limit = next;
    } else if (act == "chart") {
        cfg.show_chart = !cfg.show_chart;
    } else if (act == "bots") {
        cfg.hide_bots = !cfg.hide_bots;
    } else if (act == "del") {
        cfg.hide_deleted = !cfg.hide_deleted;
    } else if (act == "name") {
        if (cfg.name_mode == "link") cfg.name_mode = "username";
        else if (cfg.name_mode == "username") cfg.name_mode = "plain";
        else if (cfg.name_mode == "plain") cfg.name_mode = "id";
        else cfg.name_mode = "link";
    } else if (act == "filter") {
        if (cfg.msg_filter == "all") cfg.msg_filter = "text";
        else if (cfg.msg_filter == "text") cfg.msg_filter = "media";
        else cfg.msg_filter = "all";
    }

    save_cfg(ctx, api, is_chat, target_cid, cfg);
    if (api->cb_answer) api->cb_answer(ctx, en ? "✅ Saved" : "✅ Сохранено", 0);
    render_cfg_menu(ctx, api, is_chat, target_cid);
    if (api->c_edit) api->c_edit(ctx, 0);
}

static long long resolve_target_uid(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw ? trim(raw) : "";
    if (!arg.empty()) {
        if (arg[0] == '@') arg = arg.substr(1);
        bool all_dig = !arg.empty();
        for (char c : arg) if (!std::isdigit((unsigned char)c)) { all_dig = false; break; }
        if (all_dig) return std::atoll(arg.c_str());
        if (api->resolve) return api->resolve(ctx, arg.c_str());
    }
    if (api->reply_sender_id) {
        long long rsid = api->reply_sender_id(ctx);
        if (rsid > 0) return rsid;
    }
    return 0;
}

static void cmd_blockuser(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long uid = resolve_target_uid(ctx, api);
    api->c_reset(ctx);
    if (uid <= 0) {
        api->c_fmt(ctx, en ? "❌ Specify user ID, @username, or reply to a message."
                           : "❌ Укажи ID, @username или ответь на сообщение пользователя.", KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }
    auto bl = load_blocklist(ctx, api);
    bl.insert(uid);
    save_blocklist(ctx, api, bl);
    api->c_text(ctx, en ? "🚫 Added to Top blocklist: " : "🚫 Добавлен в блоклист Top: ");
    api->c_fmt(ctx, std::to_string(uid).c_str(), KOTO_ENT_CODE);
    send_result(ctx, api);
}

static void cmd_unblockuser(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long uid = resolve_target_uid(ctx, api);
    api->c_reset(ctx);
    if (uid <= 0) {
        api->c_fmt(ctx, en ? "❌ Specify user ID, @username, or reply to a message."
                           : "❌ Укажи ID, @username или ответь на сообщение пользователя.", KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }
    auto bl = load_blocklist(ctx, api);
    bool removed = bl.erase(uid) > 0;
    save_blocklist(ctx, api, bl);
    api->c_text(ctx, removed
        ? (en ? "✅ Removed from Top blocklist: " : "✅ Удалён из блоклиста Top: ")
        : (en ? "ℹ️ Not in Top blocklist: " : "ℹ️ Нет в блоклисте Top: "));
    api->c_fmt(ctx, std::to_string(uid).c_str(), KOTO_ENT_CODE);
    send_result(ctx, api);
}

static void cmd_blocklist(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    auto bl = load_blocklist(ctx, api);
    api->c_reset(ctx);
    if (bl.empty()) {
        api->c_fmt(ctx, en ? "📋 Top blocklist is empty." : "📋 Блоклист Top пуст.", KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }
    api->c_fmt(ctx, (std::string(en ? "🚫 Top Blocklist (" : "🚫 Блоклист Top (") +
                     std::to_string(bl.size()) + "):\n\n").c_str(), KOTO_ENT_BOLD);
    for (long long uid : bl) {
        std::string nm = koto_utils::get_user_name(api, ctx, uid);
        api->c_text(ctx, "• ");
        api->c_fmt(ctx, std::to_string(uid).c_str(), KOTO_ENT_CODE);
        if (!nm.empty()) api->c_text(ctx, (" — " + nm).c_str());
        api->c_text(ctx, "\n");
    }
    send_result(ctx, api);
}

// ── Обработчик команды .top ───────────────────────────────────────────────────

static void cmd_top(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    long long cid = api->chat_id(ctx);
    if (cid == 0) return;

    // Первым делом информируем о начале подсчёта сообщений
    api->c_reset(ctx);
    api->c_emoji(ctx, "🕒", EMOJI_LOADING);
    api->c_fmt(ctx, en ? " Message counting started, please wait, this may take a while..." : " Подсчет сообщений начался, пожалуйста подождите, это может занять некоторое время...", KOTO_ENT_BOLD);
    send_result(ctx, api);

    int ctype = api->chat_type(ctx);
    long long me = api->get_me ? api->get_me(ctx) : 0;

    // Читаем эффективные настройки (per-chat -> global -> .cfg)
    constexpr int HARD_MAX_SCAN = 200000;
    int cfg_scan_limit = 0; // 0 = вся история
    TopConfig eff = load_effective_cfg(ctx, api, cid);
    std::set<long long> blocklist = load_blocklist(ctx, api);
    if (api->cfg_get) {
        char cbuf[64] = {0};
        if (api->cfg_get(ctx, "SCAN_LIMIT", cbuf, sizeof(cbuf) - 1) > 0 && cbuf[0]) {
            cfg_scan_limit = std::atoi(cbuf);
            if (cfg_scan_limit < 0) cfg_scan_limit = 0;
            if (cfg_scan_limit > HARD_MAX_SCAN) cfg_scan_limit = HARD_MAX_SCAN;
        }
    }

    int max_scan_messages = (cfg_scan_limit > 0) ? cfg_scan_limit : HARD_MAX_SCAN;
    bool scan_all_mode = (cfg_scan_limit == 0);
    int top_n = eff.top_limit;
    long long cutoff_ts = 0;
    std::string period_label;

    // Считываем аргументы: .top [12h|1d|7d|2w|1m|1y] [all] [top_n (1..50)] [scan_limit (>50)]
    const char* raw_args = api->cmd_args(ctx);
    std::string args = raw_args ? trim(raw_args) : "";
    if (!args.empty()) {
        std::istringstream iss(args);
        std::string tok;
        while (iss >> tok) {
            std::string low = tok;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            long long dur_sec = 0;
            std::string plabel;
            if (parse_time_range(low, dur_sec, plabel)) {
                cutoff_ts = (long long)std::time(nullptr) - dur_sec;
                period_label = plabel;
            } else if (low == "all" || low == "все" || low == "всё" || low == "0") {
                max_scan_messages = HARD_MAX_SCAN;
                scan_all_mode = true;
            } else {
                int val = std::atoi(tok.c_str());
                if (val > 50) {
                    max_scan_messages = std::min(HARD_MAX_SCAN, val);
                    scan_all_mode = false;
                } else if (val > 0) {
                    top_n = val;
                }
            }
        }
    }

    auto item_matches_filter = [&](const nlohmann::json& item) -> bool {
        if (eff.msg_filter == "all") return true;
        bool has_media = item.value("has_media", false) ||
                         (item.contains("media") && !item["media"].is_null());
        if (eff.msg_filter == "media") return has_media;
        if (eff.msg_filter == "text") return !has_media && !item.value("text", "").empty();
        return true;
    };

    // ── 1. Режим ЛИЧНОГО ЧАТА (Private) ───────────────────────────────────────
    if (ctype == KOTO_CHAT_PRIVATE || (cid > 0 && ctype == KOTO_CHAT_UNKNOWN)) {
        long long target_uid = cid;

        int my_count = 0;
        int their_count = 0;
        int total_scanned = 0;
        bool hit_limit = false;

        if (api->get_history_json) {
            int offset_id = 0;
            std::vector<char> hbuf(262144, 0);

            while (total_scanned < max_scan_messages) {
                int batch = std::min(100, max_scan_messages - total_scanned);
                int hlen = api->get_history_json(ctx, cid, offset_id, batch, 0, hbuf.data(), (int)hbuf.size() - 1);
                if (hlen <= 2) break;

                auto arr = nlohmann::json::parse(hbuf.data(), hbuf.data() + hlen, nullptr, false);
                if (!arr.is_array() || arr.empty()) break;

                int in_chunk = 0;
                long long min_id = 0;

                bool reached_cutoff = false;
                for (const auto& item : arr) {
                    if (!item.is_object()) continue;
                    long long mid = item.value("id", 0LL);
                    long long sid = item.value("sender_id", 0LL);
                    long long mdate = item.value("date", 0LL);
                    bool is_out = item.value("out", false);
                    if (cutoff_ts > 0 && mdate > 0 && mdate < cutoff_ts) {
                        reached_cutoff = true;
                        break;
                    }
                    if (mid > 0) {
                        if (min_id == 0 || mid < min_id) min_id = mid;
                        in_chunk++;
                        if (!item_matches_filter(item)) continue;
                        total_scanned++;
                        if (is_out || (me > 0 && sid == me)) my_count++;
                        else their_count++;
                    }
                }

                if (reached_cutoff || in_chunk == 0 || min_id == 0 || min_id == offset_id || in_chunk < batch) break;
                offset_id = (int)min_id;
                if (total_scanned >= max_scan_messages) {
                    hit_limit = true;
                    break;
                }
                if (total_scanned % 2000 == 0 && api->is_outgoing && api->is_outgoing(ctx)) {
                    api->c_reset(ctx);
                    api->c_emoji(ctx, "🕒", EMOJI_LOADING);
                    std::string prog = (en ? " Scanning history: " : " Сканирую историю: ") + std::to_string(total_scanned) + (en ? " msgs..." : " сообщ...");
                    api->c_fmt(ctx, prog.c_str(), KOTO_ENT_BOLD);
                    api->c_edit(ctx, 0);
                }
            }
        }

        std::string my_name = koto_utils::get_user_first_name(api, ctx, me);
        if (my_name.empty()) my_name = en ? "You" : "Вы";

        std::string target_name = koto_utils::get_user_first_name(api, ctx, target_uid);
        if (target_name.empty()) target_name = koto_utils::get_user_name(api, ctx, target_uid);
        if (target_name.empty()) target_name = en ? "Chat partner" : "Собеседник";

        std::vector<UserStat> stats;
        stats.push_back({me, my_count, my_name, koto_utils::get_user_username(api, ctx, me)});
        stats.push_back({target_uid, their_count, target_name, koto_utils::get_user_username(api, ctx, target_uid)});

        std::sort(stats.begin(), stats.end(), [](const UserStat& a, const UserStat& b) {
            return a.count > b.count;
        });

        auto png = render_top_chart(stats, (en ? "Dialog with " : "Диалог с ") + target_name, total_scanned);

        // Формирование текстового отчёта
        api->c_reset(ctx);
        api->c_emoji(ctx, "💬", EMOJI_CHAT);
        api->c_fmt(ctx, en ? " Message count in private chat with " : " Количество сообщений в личном чате с ", KOTO_ENT_BOLD);
        api->c_fmt(ctx, target_name.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, ":\n\n");

        int sum = my_count + their_count;
        for (size_t i = 0; i < stats.size(); ++i) {
            const auto& st = stats[i];
            float pct = (sum > 0) ? ((float)st.count / sum * 100.0f) : 0.0f;
            char pct_buf[32];
            snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct);

            if (i == 0) api->c_text(ctx, "🥇 ");
            else if (i == 1) api->c_text(ctx, "🥈 ");

            api->c_fmt(ctx, (std::to_string(i + 1) + ". ").c_str(), KOTO_ENT_BOLD);
            api->c_fmt(ctx, st.name.c_str(), KOTO_ENT_BOLD);
            api->c_text(ctx, " — ");
            api->c_fmt(ctx, std::to_string(st.count).c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, en ? " msgs (" : " сообщ. (");
            api->c_fmt(ctx, pct_buf, KOTO_ENT_ITALIC);
            api->c_text(ctx, ")\n");
        }

        api->c_text(ctx, en ? "\n📊 Total messages scanned: " : "\n📊 Всего проанализировано: ");
        api->c_fmt(ctx, std::to_string(total_scanned).c_str(), KOTO_ENT_CODE);
        if (hit_limit && !scan_all_mode) {
            api->c_text(ctx, en ? " (limit)" : " (лимит)");
        }

        if (!png.empty() && api->c_send_bytes) {
            api->delete_msg(ctx);
            api->c_send_bytes(ctx, cid, "top_chat.png", png.data(), (int)png.size(), 0);
        } else {
            send_result(ctx, api);
        }
        return;
    }

    // ── 2. Режим ГРУППОВОГО ЧАТА (Group / Supergroup / Channel) ───────────────

    // Название чата
    std::string chat_title = en ? "Chat" : "Чат";
    std::string full_json = koto_utils::get_chat_full_json(api, ctx, cid);
    try {
        if (!full_json.empty() && full_json != "{}") {
            auto j = nlohmann::json::parse(full_json);
            if (j.contains("title")) chat_title = j["title"].get<std::string>();
        }
    } catch (...) {}

    std::map<long long, int> message_counts;
    int total_scanned = 0;
    bool hit_limit = false;

    if (api->get_history_json) {
        int offset_id = 0;
        std::vector<char> hbuf(262144, 0);

        while (total_scanned < max_scan_messages) {
            int batch = std::min(100, max_scan_messages - total_scanned);
            int hlen = api->get_history_json(ctx, cid, offset_id, batch, 0, hbuf.data(), (int)hbuf.size() - 1);
            if (hlen <= 2) break;

            auto arr = nlohmann::json::parse(hbuf.data(), hbuf.data() + hlen, nullptr, false);
            if (!arr.is_array() || arr.empty()) break;

            int in_chunk = 0;
            long long min_id = 0;

            bool reached_cutoff = false;
            for (const auto& item : arr) {
                if (!item.is_object()) continue;
                long long mid = item.value("id", 0LL);
                long long sid = item.value("sender_id", 0LL);
                long long mdate = item.value("date", 0LL);
                if (cutoff_ts > 0 && mdate > 0 && mdate < cutoff_ts) {
                    reached_cutoff = true;
                    break;
                }
                if (mid > 0) {
                    if (min_id == 0 || mid < min_id) min_id = mid;
                    in_chunk++;
                    if (!item_matches_filter(item)) continue;
                    total_scanned++;
                    if (sid > 0 && !blocklist.count(sid)) {
                        message_counts[sid]++;
                    }
                }
            }

            if (reached_cutoff || in_chunk == 0 || min_id == 0 || min_id == offset_id || in_chunk < batch) break;
            offset_id = (int)min_id;
            if (total_scanned >= max_scan_messages) {
                hit_limit = true;
                break;
            }
            if (total_scanned % 2000 == 0 && api->is_outgoing && api->is_outgoing(ctx)) {
                api->c_reset(ctx);
                api->c_emoji(ctx, "🕒", EMOJI_LOADING);
                std::string prog = (en ? " Scanning history: " : " Сканирую историю: ") + std::to_string(total_scanned) + (en ? " msgs..." : " сообщ...");
                api->c_fmt(ctx, prog.c_str(), KOTO_ENT_BOLD);
                api->c_edit(ctx, 0);
            }
        }
    }

    if (message_counts.empty()) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "💬", EMOJI_CHAT);
        api->c_fmt(ctx, en ? " Failed to analyze messages or chat history is empty." : " Не удалось проанализировать сообщения или история чата пуста.", KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }

    // Сортировка по количеству сообщений
    std::vector<std::pair<long long, int>> sorted_counts(message_counts.begin(), message_counts.end());
    std::sort(sorted_counts.begin(), sorted_counts.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    std::vector<UserStat> stats;
    for (size_t i = 0; i < sorted_counts.size() && (int)stats.size() < top_n; ++i) {
        long long uid = sorted_counts[i].first;
        int count = sorted_counts[i].second;

        std::string fname = koto_utils::get_user_first_name(api, ctx, uid);
        if (fname.empty()) fname = koto_utils::get_user_name(api, ctx, uid);
        std::string uname = koto_utils::get_user_username(api, ctx, uid);

        if (eff.hide_deleted && is_deleted_name(fname)) continue;
        if (eff.hide_bots && is_bot_username(uname)) continue;
        if (fname.empty()) fname = "ID " + std::to_string(uid);

        stats.push_back({uid, count, fname, uname});
    }

    // Генерация PNG диаграммы (если включено в настройках)
    std::string chart_hdr = chat_title + (period_label.empty() ? "" : (" (" + period_label + ")"));
    std::vector<uint8_t> png;
    if (eff.show_chart && !stats.empty()) {
        png = render_top_chart(stats, chart_hdr, total_scanned);
    }

    // Составление текстового сообщения
    api->c_reset(ctx);
    api->c_emoji(ctx, "💬", EMOJI_CHAT);
    api->c_fmt(ctx, en ? " Top users in " : " Топ пользователей в ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, chart_hdr.c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, ":\n\n");

    for (size_t i = 0; i < stats.size(); ++i) {
        const auto& st = stats[i];
        float pct = (total_scanned > 0) ? ((float)st.count / total_scanned * 100.0f) : 0.0f;
        char pct_buf[32];
        snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct);

        if (i == 0) api->c_text(ctx, "🥇 ");
        else if (i == 1) api->c_text(ctx, "🥈 ");
        else if (i == 2) api->c_text(ctx, "🥉 ");
        else api->c_text(ctx, "▫️ ");

        api->c_fmt(ctx, (std::to_string(i + 1) + ". ").c_str(), KOTO_ENT_BOLD);

        if (eff.name_mode == "username" && !st.username.empty()) {
            std::string user_tag = "@" + st.username;
            api->c_fmt(ctx, user_tag.c_str(), KOTO_ENT_BOLD);
        } else if (eff.name_mode == "plain") {
            api->c_fmt(ctx, st.name.c_str(), KOTO_ENT_BOLD);
        } else if (eff.name_mode == "id") {
            api->c_fmt(ctx, st.name.c_str(), KOTO_ENT_BOLD);
            api->c_text(ctx, " (");
            api->c_fmt(ctx, std::to_string(st.user_id).c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, ")");
        } else {
            std::string url = "tg://user?id=" + std::to_string(st.user_id);
            api->c_url(ctx, st.name.c_str(), url.c_str());
        }

        api->c_text(ctx, " — ");
        api->c_fmt(ctx, std::to_string(st.count).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, en ? " msgs (" : " сообщ. (");
        api->c_fmt(ctx, pct_buf, KOTO_ENT_ITALIC);
        api->c_text(ctx, ")\n");
    }

    api->c_text(ctx, en ? "\n📊 Total analyzed: " : "\n📊 Всего проанализировано: ");
    api->c_fmt(ctx, std::to_string(total_scanned).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? " msgs (unique authors: " : " сообщ. (уникальных авторов: ");
    api->c_fmt(ctx, std::to_string(message_counts.size()).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, hit_limit && !scan_all_mode ? (en ? ", limit reached)" : ", достигнут лимит)") : ")");

    if (!png.empty() && api->c_send_bytes) {
        api->delete_msg(ctx);
        api->c_send_bytes(ctx, cid, "top_chart.png", png.data(), (int)png.size(), 0);
    } else {
        send_result(ctx, api);
    }
}

// ── Реестр команд ─────────────────────────────────────────────────────────────

static const koto_command COMMANDS[] = {
    {
        "top",
        &cmd_top,
        KOTO_LEVEL_TRUSTED,
        "[ru] Посмотреть топ активности в чате с периодом, фильтрами и графиком. [en] View chat top list with time range, filters, and chart.",
        "[12h|1d|7d|2w|1m|1y | all | top_n]"
    },
    {
        "chatcfg",
        &cmd_chatcfg,
        KOTO_LEVEL_OWNER,
        "[ru] Инлайн-меню настроек Top для текущего чата. [en] Open inline settings menu for current chat.",
        nullptr
    },
    {
        "topcfg",
        &cmd_topcfg,
        KOTO_LEVEL_OWNER,
        "[ru] Глобальное инлайн-меню настроек Top. [en] Open global inline settings menu.",
        nullptr
    },
    {
        "blockuser",
        &cmd_blockuser,
        KOTO_LEVEL_OWNER,
        "[ru] Добавить пользователя в блоклист Top. [en] Add user to top blocklist.",
        "[reply|id|@username]"
    },
    {
        "unblockuser",
        &cmd_unblockuser,
        KOTO_LEVEL_OWNER,
        "[ru] Удалить пользователя из блоклиста Top. [en] Remove user from top blocklist.",
        "[reply|id|@username]"
    },
    {
        "blocklist",
        &cmd_blocklist,
        KOTO_LEVEL_TRUSTED,
        "[ru] Показать заблокированные ID в Top. [en] Show blocked user IDs.",
        nullptr
    }
};

// ── Схема настроек модуля для панели .cfg ─────────────────────────────────────

static const koto_setting_field SETTINGS[] = {
    {
        "SCAN_LIMIT",
        "[ru] Лимит сообщений для сканирования (0 = вся история, до 200000) [en] Max messages to scan (0 = full history, up to 200000)",
        KOTO_FIELD_INT,
        "0",
        nullptr
    },
    {
        "TOP_LIMIT",
        "[ru] Количество пользователей в топе (5-50) [en] Number of users in top list (5-50)",
        KOTO_FIELD_INT,
        "20",
        nullptr
    }
};

// ── Метаданные модуля ─────────────────────────────────────────────────────────

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "top",
    "[ru] Топ активности в чате с инлайн-настройками (.topcfg/.chatcfg), фильтрами, периодами времени, блоклистом и графиком (by @Scp079Modules). [en] View top list in chat with inline config (.topcfg/.chatcfg), filters, time range, blocklist, and chart (by @Scp079Modules).",
    "2.0.1",
    60,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, // on_watch
    0,
    &on_callback,
    SETTINGS,
    sizeof(SETTINGS) / sizeof(SETTINGS[0]),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/dist/android-arm64-v8a/top.so"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
