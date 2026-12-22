// colorpick.cpp — Extract top 3 dominant colors with 3 swatch PNGs & Rich copy buttons (C++ ABI 3).
// Ported from @pixelazer_modules ColorPick.py to KoteLoader C++ ABI 3.
// Command: .colorpick (reply to image or #HEX / R,G,B)

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "font8x8.hpp"
#include "nlohmann/json.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "stb_image.h"

#include <zlib.h>
#include <algorithm>
#include <cstdlib>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using Json = nlohmann::json;

namespace {

struct RGB {
    uint8_t r = 0, g = 0, b = 0;
};

struct ColorEntry {
    RGB rgb{};
    double share = -1.0; // -1 = single manual color
    std::string hex;
    std::string rgb_str;
    std::string hsl_str;
};

static std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out.push_back(c);
    }
    return out;
}

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
static std::vector<std::string> split_ws_str(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : s) {
        if (c <= ' ') { if (!cur.empty()) { out.push_back(std::move(cur)); cur.clear(); } }
        else cur.push_back(char(c));
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}
static std::string get_tmp_dir() {
    const char* td = std::getenv("TMPDIR");
    if (td && td[0]) return std::string(td);
    return "/data/user/0/dev.kotogram.loader/cache";
}
static void reply_html(koto_ctx* ctx, const koto_api* api, const std::string& html) {
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (api->is_outgoing && api->is_outgoing(ctx) && mid > 0 && cid != 0) {
        Json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}};
        std::string r = koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return; } catch (...) {}
    } else if (cid != 0) {
        Json req = {{"chat_id", cid}, {"text", html}, {"parse_mode", "html"}};
        if (mid > 0) req["reply_to_msg_id"] = mid;
        std::string r = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return; } catch (...) {}
    }
    if (api->c_text) {
        api->c_text(ctx, html.c_str());
        if (api->is_outgoing && api->is_outgoing(ctx) && api->c_edit) api->c_edit(ctx, 0);
        else if (api->c_reply) api->c_reply(ctx, 0);
    }
}

static bool send_rich_or_html(koto_ctx* ctx, const koto_api* api,
                              const std::string& rich_html, const std::string& fallback_html) {
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (api->is_outgoing && api->is_outgoing(ctx) && mid > 0) {
        Json req = {{"chat_id", cid}, {"msg_id", mid}, {"rich_html", rich_html}};
        std::string r = koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return true; } catch (...) {}
    } else if (cid != 0) {
        Json req = {{"chat_id", cid}, {"rich_html", rich_html}};
        if (mid > 0) req["reply_to_msg_id"] = mid;
        std::string r = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        try { if (Json::parse(r).value("ok", false)) return true; } catch (...) {}
    }
    reply_html(ctx, api, fallback_html);
    return false;
}

static ColorEntry make_entry(RGB c, double share = -1.0) {
    ColorEntry e;
    e.rgb = c;
    e.share = share;
    char hbuf[16];
    std::snprintf(hbuf, sizeof(hbuf), "#%02X%02X%02X", c.r, c.g, c.b);
    e.hex = hbuf;
    e.rgb_str = std::to_string(c.r) + ", " + std::to_string(c.g) + ", " + std::to_string(c.b);

    double r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    double l = (mx + mn) * 0.5;
    double h = 0.0, s = 0.0;
    if (mx != mn) {
        double d = mx - mn;
        s = l > 0.5 ? d / (2.0 - mx - mn) : d / (mx + mn);
        if (mx == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
        else if (mx == g) h = (b - r) / d + 2.0;
        else h = (r - g) / d + 4.0;
        h /= 6.0;
    }
    int hi = static_cast<int>(std::llround(h * 360.0)) % 360;
    int si = static_cast<int>(std::llround(s * 100.0));
    int li = static_cast<int>(std::llround(l * 100.0));
    e.hsl_str = std::to_string(hi) + "°, " + std::to_string(si) + "%, " + std::to_string(li) + "%";
    return e;
}

static double rel_luminance(RGB c) {
    auto ch = [](uint8_t u) {
        double v = u / 255.0;
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b);
}

static double color_dist(RGB a, RGB b) {
    double dr = double(a.r) - double(b.r);
    double dg = double(a.g) - double(b.g);
    double db = double(a.b) - double(b.b);
    return std::sqrt(dr * dr + dg * dg + db * db);
}

static bool parse_color_arg(const std::string& raw, RGB& out) {
    std::string s = koto_utils::trim(raw);
    if (s.empty()) return false;
    static const std::regex hex_re("^#?([0-9a-fA-F]{6}|[0-9a-fA-F]{3})$");
    std::smatch m;
    if (std::regex_match(s, m, hex_re)) {
        std::string h = m[1].str();
        if (h.size() == 3) {
            h = std::string{h[0], h[0], h[1], h[1], h[2], h[2]};
        }
        out.r = static_cast<uint8_t>(std::stoi(h.substr(0, 2), nullptr, 16));
        out.g = static_cast<uint8_t>(std::stoi(h.substr(2, 2), nullptr, 16));
        out.b = static_cast<uint8_t>(std::stoi(h.substr(4, 2), nullptr, 16));
        return true;
    }
    static const std::regex rgb_re("^(?:rgb\\s*\\(\\s*)?(\\d{1,3})\\s*[,\\s]\\s*(\\d{1,3})\\s*[,\\s]\\s*(\\d{1,3})\\s*\\)?$", std::regex::icase);
    if (std::regex_match(s, m, rgb_re)) {
        int r = std::stoi(m[1].str()), g = std::stoi(m[2].str()), b = std::stoi(m[3].str());
        if (r <= 255 && g <= 255 && b <= 255) {
            out = {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
            return true;
        }
    }
    return false;
}

static void draw_text(std::vector<uint8_t>& rgb, int w, int h, int x0, int y0,
                      const std::string& text, RGB fg, int scale) {
    int x = x0;
    for (unsigned char ch : text) {
        if (ch >= 128) { x += 8 * scale; continue; }
        for (int row = 0; row < 8; ++row) {
            unsigned char bits = static_cast<unsigned char>(font8x8_basic[ch][row]);
            for (int col = 0; col < 8; ++col) {
                if (!(bits & (1u << col))) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    int py = y0 + row * scale + sy;
                    if (py < 0 || py >= h) continue;
                    for (int sx = 0; sx < scale; ++sx) {
                        int px = x + col * scale + sx;
                        if (px < 0 || px >= w) continue;
                        size_t off = (static_cast<size_t>(py) * w + px) * 3;
                        rgb[off] = fg.r; rgb[off + 1] = fg.g; rgb[off + 2] = fg.b;
                    }
                }
            }
        }
        x += 8 * scale;
    }
}

static void put_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

static void write_png_chunk(std::vector<uint8_t>& out, const char type[4],
                            const uint8_t* data, size_t len) {
    put_be32(out, static_cast<uint32_t>(len));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && data) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + start, static_cast<uInt>(4 + len));
    put_be32(out, static_cast<uint32_t>(crc));
}

static bool save_swatch_png(const std::string& path, const ColorEntry& ce) {
    constexpr int W = 640, H = 360, BAR_H = 88;
    std::vector<uint8_t> img(static_cast<size_t>(W) * H * 3);
    bool dark_fg = rel_luminance(ce.rgb) > 0.35;
    RGB fg = dark_fg ? RGB{18, 18, 18} : RGB{245, 245, 245};
    RGB bar = {
        static_cast<uint8_t>(dark_fg ? std::min(255, int(ce.rgb.r) + 24) : std::max(0, int(ce.rgb.r) - 24)),
        static_cast<uint8_t>(dark_fg ? std::min(255, int(ce.rgb.g) + 24) : std::max(0, int(ce.rgb.g) - 24)),
        static_cast<uint8_t>(dark_fg ? std::min(255, int(ce.rgb.b) + 24) : std::max(0, int(ce.rgb.b) - 24)),
    };

    for (int y = 0; y < H; ++y) {
        RGB c = (y >= H - BAR_H) ? bar : ce.rgb;
        for (int x = 0; x < W; ++x) {
            size_t off = (static_cast<size_t>(y) * W + x) * 3;
            img[off] = c.r; img[off + 1] = c.g; img[off + 2] = c.b;
        }
    }

    draw_text(img, W, H, 24, H - BAR_H + 14, ce.hex, fg, 4);
    std::string sub = "RGB(" + ce.rgb_str + ")";
    if (ce.share >= 0.0) {
        char pbuf[24];
        std::snprintf(pbuf, sizeof(pbuf), "  %.1f%%", ce.share);
        sub += pbuf;
    }
    draw_text(img, W, H, 24, H - BAR_H + 56, sub, fg, 2);

    // Build raw scanlines (filter=0)
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(H) * (1 + W * 3));
    for (int y = 0; y < H; ++y) {
        raw.push_back(0);
        const uint8_t* row = img.data() + static_cast<size_t>(y) * W * 3;
        raw.insert(raw.end(), row, row + W * 3);
    }

    uLongf zlen = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> zbuf(zlen);
    if (compress2(zbuf.data(), &zlen, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        return false;
    }
    zbuf.resize(zlen);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, W);
    put_be32(ihdr, H);
    ihdr.push_back(8); // bit depth
    ihdr.push_back(2); // RGB
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    write_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    write_png_chunk(png, "IDAT", zbuf.data(), zbuf.size());
    write_png_chunk(png, "IEND", nullptr, 0);

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

static std::vector<ColorEntry> extract_dominant(const uint8_t* data, size_t len) {
    int w = 0, h = 0, ch = 0;
    unsigned char* px = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &ch, 4);
    if (!px || w <= 0 || h <= 0) {
        if (px) stbi_image_free(px);
        return {};
    }

    // Sample up to ~10,000 pixels into 5-bit color histogram (32x32x32 = 32768 bins)
    int step = std::max(1, static_cast<int>(std::sqrt(double(w) * double(h) / 10000.0)));
    struct Bin { uint64_t r = 0, g = 0, b = 0, cnt = 0; };
    std::vector<Bin> bins(32768);
    uint64_t total = 0;

    for (int y = 0; y < h; y += step) {
        for (int x = 0; x < w; x += step) {
            const unsigned char* p = px + (static_cast<size_t>(y) * w + x) * 4;
            if (p[3] < 128) continue;
            int idx = ((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3);
            bins[idx].r += p[0];
            bins[idx].g += p[1];
            bins[idx].b += p[2];
            bins[idx].cnt++;
            total++;
        }
    }
    stbi_image_free(px);
    if (total == 0) return {};

    // Collect top 64 non-empty bins
    struct Cluster { RGB c; uint64_t cnt; };
    std::vector<Cluster> cl;
    for (const auto& b : bins) {
        if (b.cnt == 0) continue;
        cl.push_back({{
            static_cast<uint8_t>(b.r / b.cnt),
            static_cast<uint8_t>(b.g / b.cnt),
            static_cast<uint8_t>(b.b / b.cnt)
        }, b.cnt});
    }
    std::sort(cl.begin(), cl.end(), [](const Cluster& a, const Cluster& b) { return a.cnt > b.cnt; });

    // Merge nearby clusters (radius 36) to consolidate gradients
    std::vector<Cluster> merged;
    for (const auto& c : cl) {
        bool found = false;
        for (auto& m : merged) {
            if (color_dist(m.c, c.c) < 36.0) {
                uint64_t nt = m.cnt + c.cnt;
                m.c.r = static_cast<uint8_t>((m.c.r * m.cnt + c.c.r * c.cnt) / nt);
                m.c.g = static_cast<uint8_t>((m.c.g * m.cnt + c.c.g * c.cnt) / nt);
                m.c.b = static_cast<uint8_t>((m.c.b * m.cnt + c.c.b * c.cnt) / nt);
                m.cnt = nt;
                found = true;
                break;
            }
        }
        if (!found) {
            merged.push_back(c);
            if (merged.size() >= 24) break;
        }
    }
    std::sort(merged.begin(), merged.end(), [](const Cluster& a, const Cluster& b) { return a.cnt > b.cnt; });

    // Pick top 3 visually distinct colors (min distance 45, fallback 20)
    std::vector<Cluster> picked;
    for (double min_d : {45.0, 20.0, 0.0}) {
        for (const auto& c : merged) {
            if (picked.size() >= 3) break;
            bool ok = true;
            for (const auto& p : picked) {
                if (color_dist(p.c, c.c) < min_d) { ok = false; break; }
            }
            if (ok) picked.push_back(c);
        }
        if (picked.size() >= 3) break;
    }

    std::vector<ColorEntry> res;
    for (const auto& p : picked) {
        double pct = (double(p.cnt) * 100.0) / double(total);
        res.push_back(make_entry(p.c, pct));
    }
    return res;
}

static void cmd_colorpick(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    long long rmid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    std::string args = api->cmd_args ? koto_utils::trim(api->cmd_args(ctx)) : "";

    std::string base_dir = get_tmp_dir();

    std::vector<ColorEntry> colors;
    RGB manual{};
    if (!args.empty() && parse_color_arg(args, manual)) {
        colors.push_back(make_entry(manual, -1.0));
    } else if (rmid > 0 && cid != 0) {
        reply_html(ctx, api, en ? "🎨 <b>Extracting dominant colors...</b>" : "🎨 <b>Извлекаю доминирующие цвета...</b>");
        std::string tmp = base_dir + "/colorpick_src_" + std::to_string(rmid) + ".bin";
        std::string dl = koto::services::media_download(ctx, api, cid, static_cast<int>(rmid), tmp);
        std::string fpath;
        try {
            Json dj = Json::parse(dl);
            if (!dj.value("ok", false)) {
                reply_html(ctx, api, (en ? "❌ <b>Download error:</b> <code>" : "❌ <b>Ошибка скачивания:</b> <code>") + esc(dj.value("error", "no_media")) + "</code>");
                return;
            }
            fpath = dj.value("path", tmp);
        } catch (...) {
            reply_html(ctx, api, en ? "❌ <b>Failed to download image.</b>" : "❌ <b>Не удалось скачать изображение.</b>");
            return;
        }
        std::ifstream ifs(fpath, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ifs.close();
        std::remove(fpath.c_str());
        if (bytes.empty()) { reply_html(ctx, api, en ? "❌ <b>Empty file.</b>" : "❌ <b>Пустой файл.</b>"); return; }
        colors = extract_dominant(bytes.data(), bytes.size());
        if (colors.empty()) {
            reply_html(ctx, api, en ? "❌ <b>Unsupported or corrupted image.</b>" : "❌ <b>Не удалось декодировать картинку (JPEG/PNG/BMP/GIF).</b>");
            return;
        }
    } else {
        reply_html(ctx, api, en
            ? "❌ <b>Usage:</b> reply to an image or pass <code>.colorpick #FF5733</code> / <code>255, 87, 51</code>"
            : "❌ <b>Использование:</b> ответь на картинку или введи <code>.colorpick #FF5733</code> / <code>255, 87, 51</code>");
        return;
    }

    // Generate & send swatch PNGs
    for (size_t i = 0; i < colors.size(); ++i) {
        std::string sw_path = base_dir + "/swatch_" + std::to_string(mid) + "_" + std::to_string(i + 1) + ".png";
        if (save_swatch_png(sw_path, colors[i])) {
            std::string cap = std::to_string(i + 1) + ". " + colors[i].hex + " — RGB(" + colors[i].rgb_str + ")";
            Json sreq = {
                {"chat_id", cid},
                {"path", sw_path},
                {"caption", cap},
                {"as_photo", true}
            };
            if (rmid > 0) sreq["reply_to_msg_id"] = rmid;
            koto::services::media_send(ctx, api, sreq.dump());
            std::remove(sw_path.c_str());
        }
    }

    // Rich HTML summary with copy_text buttons
    std::string rich = "<details open><summary><b>🎨 ColorPick (" + std::to_string(colors.size()) + ")</b></summary>"
                       "<table bordered><tr><th align=\"left\">#</th><th align=\"left\">HEX</th>"
                       "<th align=\"left\">RGB</th><th align=\"left\">HSL</th></tr>";
    std::string fb = "🎨 <b>ColorPick</b>\n\n";

    for (size_t i = 0; i < colors.size(); ++i) {
        const auto& c = colors[i];
        std::string share_s;
        if (c.share >= 0.0) {
            char pbuf[16]; std::snprintf(pbuf, sizeof(pbuf), " (%.1f%%)", c.share);
            share_s = pbuf;
        }
        rich += "<tr><td><b>" + std::to_string(i + 1) + "</b>" + esc(share_s) + "</td>"
                "<td><code>" + esc(c.hex) + "</code></td>"
                "<td><code>" + esc(c.rgb_str) + "</code></td>"
                "<td><code>" + esc(c.hsl_str) + "</code></td></tr>";
        fb += std::to_string(i + 1) + ". <code>" + esc(c.hex) + "</code> | <code>rgb(" +
              esc(c.rgb_str) + ")</code> | <code>hsl(" + esc(c.hsl_str) + ")</code>" + esc(share_s) + "\n";
    }
    rich += "</table>";
    for (size_t i = 0; i < colors.size(); ++i) {
        const auto& c = colors[i];
        rich += "<tg-button-row>"
                "<tg-button type=\"copy_text\" text=\"" + esc(c.hex) + "\" style=\"primary\">📋 " + esc(c.hex) + "</tg-button>"
                "<tg-button type=\"copy_text\" text=\"rgb(" + esc(c.rgb_str) + ")\">RGB</tg-button>"
                "<tg-button type=\"copy_text\" text=\"hsl(" + esc(c.hsl_str) + ")\">HSL</tg-button>"
                "</tg-button-row>";
    }
    rich += "</details>";

    send_rich_or_html(ctx, api, rich, fb);
}

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    static const koto_command CMDS[] = {
        {"colorpick", &cmd_colorpick, KOTO_LEVEL_TRUSTED, "[ru] 3 главных цвета картинки с PNG-плашками и Rich-кнопками. [en] Extract 3 dominant colors with swatch PNGs.", "[#HEX | R,G,B]"},
    };
    static const koto_module MOD = {
        KOTO_MODULE_ABI, "colorpick",
        "[ru] Извлечение 3 доминирующих цветов из картинки с PNG-плашками и Rich-кнопками копирования (by @pixelazer_modules). [en] Extract top 3 dominant colors with swatch photos and Rich copy buttons.",
        "1.0.1", 121, 0,
        CMDS, 1,
        nullptr, 0, nullptr, nullptr, 0, nullptr
    };
    return &MOD;
}
