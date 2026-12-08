// petpet.cpp — Создаёт petpet GIF (рука гладит аватарку, фото, стикер или картинку по URL).
// Порт плагина petpet v1.0.6 (@limeplug) для KoteLoader (C++20 ABI 3).
// Поддерживает: фото/JPG/PNG/GIF/BMP (stb_image), WebP-стикеры (libwebpdecoder),
// .tgs анимированные стикеры (zlib + rlottie), аватарки по @username/ID/реплаю (telegram.peer.avatar.v1),
// прямые URL картинок и прозрачный адаптивный GIF89a (median-cut 255 цветов + transparency=255).
// Автор порта: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif

#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "giftgif_assets/stb_image.h"

#include "petpet_assets/petpet_assets.hpp"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

extern "C" {
typedef struct Lottie_Animation_S Lottie_Animation;
Lottie_Animation* lottie_animation_from_data(const char* data, const char* key, const char* resource_path);
void lottie_animation_destroy(Lottie_Animation* animation);
size_t lottie_animation_get_totalframe(const Lottie_Animation* animation);
void lottie_animation_render(Lottie_Animation* animation, size_t frame_num,
                             uint32_t* buffer, size_t width, size_t height, size_t bytes_per_line);
uint8_t* WebPDecodeRGBA(const uint8_t* data, size_t data_size, int* width, int* height);
void WebPFree(void* ptr);
}

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

static constexpr const char* MOD_VERSION = "1.0.0";
static constexpr int PETPET_FRAMES = 10;
static constexpr size_t MAX_IMAGE_BYTES = 10 * 1024 * 1024;

static constexpr long long EMO_HAND      = 5325547803936572038LL; // ✨
static constexpr long long EMO_CROSS     = 5778527486270770928LL; // ❌
static constexpr long long EMO_HOURGLASS = 5456591761558245861LL; // ⌛

static std::mutex g_render_mtx;
static std::atomic<uint64_t> g_seq{1};

struct RGBAImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> px; // straight RGBA, 4 bytes/pixel

    RGBAImage() = default;
    RGBAImage(int width, int height, uint8_t r = 0, uint8_t g = 0, uint8_t b = 0, uint8_t a = 0)
        : w(width), h(height), px(static_cast<size_t>(width) * height * 4) {
        if (r || g || b || a) {
            for (size_t i = 0; i < px.size(); i += 4) {
                px[i + 0] = r; px[i + 1] = g; px[i + 2] = b; px[i + 3] = a;
            }
        }
    }
    bool empty() const { return w <= 0 || h <= 0 || px.size() < static_cast<size_t>(w) * h * 4; }
};

static inline uint8_t clamp_u8(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// ── Утилиты настроек и строк ──────────────────────────────────────────────────

static std::string to_lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (!api || !api->cfg_get) return def ? def : "";
    char buf[128];
    int n = api->cfg_get(ctx, key, buf, sizeof(buf));
    if (n <= 0) return def ? def : "";
    return koto_utils::trim(std::string(buf, static_cast<size_t>(n)));
}

static int get_cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def, int lo, int hi) {
    std::string s = get_cfg_str(ctx, api, key, "");
    if (s.empty()) return def;
    int v = std::atoi(s.c_str());
    return std::max(lo, std::min(hi, v));
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    std::string s = to_lower_ascii(get_cfg_str(ctx, api, key, ""));
    if (s.empty()) return def;
    if (s == "1" || s == "true" || s == "yes" || s == "on") return true;
    if (s == "0" || s == "false" || s == "no" || s == "off") return false;
    return def;
}

static std::string get_cache_root(koto_ctx* ctx, const koto_api* api) {
    if (api && api->cache_dir) {
        char buf[512];
        int n = api->cache_dir(ctx, buf, sizeof(buf));
        if (n > 0) return std::string(buf, static_cast<size_t>(n)) + "/petpet";
    }
    return "/tmp/koto_petpet";
}

static void prune_old_cache(const std::string& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    auto now = fs::file_time_type::clock::now();
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        auto ft = entry.last_write_time(ec);
        if (ec) continue;
        auto age = std::chrono::duration_cast<std::chrono::seconds>(now - ft).count();
        if (age > 300) fs::remove(entry.path(), ec);
    }
}

static void respond(koto_ctx* ctx, const koto_api* api, int flags = 0) {
    if (api->is_outgoing && api->is_outgoing(ctx) && api->c_edit) {
        api->c_edit(ctx, flags);
    } else if (api->c_reply) {
        api->c_reply(ctx, flags);
    }
}

// ── Качественный ресайз RGBA (area averaging при уменьшении + bilinear при увеличении) ──

static RGBAImage resize_rgba(const RGBAImage& src, int dst_w, int dst_h) {
    if (src.empty() || dst_w <= 0 || dst_h <= 0) return {};
    if (src.w == dst_w && src.h == dst_h) return src;
    RGBAImage dst(dst_w, dst_h);

    const float sx = static_cast<float>(src.w) / static_cast<float>(dst_w);
    const float sy = static_cast<float>(src.h) / static_cast<float>(dst_h);
    const bool down_x = sx > 1.0f;
    const bool down_y = sy > 1.0f;

    if (down_x || down_y) {
        // Premultiplied box/area filter для чистых краёв без ореолов
        for (int y = 0; y < dst_h; ++y) {
            float y0 = y * sy;
            float y1 = (y + 1) * sy;
            int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
            int iy1 = std::min(src.h - 1, static_cast<int>(std::ceil(y1)) - 1);
            if (iy1 < iy0) iy1 = iy0;

            for (int x = 0; x < dst_w; ++x) {
                float x0 = x * sx;
                float x1 = (x + 1) * sx;
                int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
                int ix1 = std::min(src.w - 1, static_cast<int>(std::ceil(x1)) - 1);
                if (ix1 < ix0) ix1 = ix0;

                float sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0, sum_w = 0;
                for (int yy = iy0; yy <= iy1; ++yy) {
                    float wy = std::min(y1, static_cast<float>(yy + 1)) - std::max(y0, static_cast<float>(yy));
                    if (wy <= 0.0f) wy = 1.0f;
                    const uint8_t* row = &src.px[static_cast<size_t>(yy) * src.w * 4];
                    for (int xx = ix0; xx <= ix1; ++xx) {
                        float wx = std::min(x1, static_cast<float>(xx + 1)) - std::max(x0, static_cast<float>(xx));
                        if (wx <= 0.0f) wx = 1.0f;
                        float w = wx * wy;
                        const uint8_t* p = row + xx * 4;
                        float a = p[3] / 255.0f;
                        sum_r += p[0] * a * w;
                        sum_g += p[1] * a * w;
                        sum_b += p[2] * a * w;
                        sum_a += a * w;
                        sum_w += w;
                    }
                }
                uint8_t* dp = &dst.px[(static_cast<size_t>(y) * dst_w + x) * 4];
                if (sum_w > 0.0f && sum_a > 1e-6f) {
                    dp[0] = clamp_u8(static_cast<int>(std::lround(sum_r / sum_a)));
                    dp[1] = clamp_u8(static_cast<int>(std::lround(sum_g / sum_a)));
                    dp[2] = clamp_u8(static_cast<int>(std::lround(sum_b / sum_a)));
                    dp[3] = clamp_u8(static_cast<int>(std::lround((sum_a / sum_w) * 255.0f)));
                } else {
                    dp[0] = dp[1] = dp[2] = dp[3] = 0;
                }
            }
        }
        return dst;
    }

    // Билинейная интерполяция в premultiplied RGBA
    for (int y = 0; y < dst_h; ++y) {
        float fy = (y + 0.5f) * sy - 0.5f;
        int y0 = std::max(0, std::min(src.h - 1, static_cast<int>(std::floor(fy))));
        int y1 = std::min(src.h - 1, y0 + 1);
        float ty = std::max(0.0f, std::min(1.0f, fy - y0));

        for (int x = 0; x < dst_w; ++x) {
            float fx = (x + 0.5f) * sx - 0.5f;
            int x0 = std::max(0, std::min(src.w - 1, static_cast<int>(std::floor(fx))));
            int x1 = std::min(src.w - 1, x0 + 1);
            float tx = std::max(0.0f, std::min(1.0f, fx - x0));

            const uint8_t* p00 = &src.px[(static_cast<size_t>(y0) * src.w + x0) * 4];
            const uint8_t* p10 = &src.px[(static_cast<size_t>(y0) * src.w + x1) * 4];
            const uint8_t* p01 = &src.px[(static_cast<size_t>(y1) * src.w + x0) * 4];
            const uint8_t* p11 = &src.px[(static_cast<size_t>(y1) * src.w + x1) * 4];

            float w00 = (1.0f - tx) * (1.0f - ty);
            float w10 = tx * (1.0f - ty);
            float w01 = (1.0f - tx) * ty;
            float w11 = tx * ty;

            float a00 = p00[3] / 255.0f, a10 = p10[3] / 255.0f;
            float a01 = p01[3] / 255.0f, a11 = p11[3] / 255.0f;
            float a = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            uint8_t* dp = &dst.px[(static_cast<size_t>(y) * dst_w + x) * 4];
            if (a > 1e-6f) {
                float r = (w00 * p00[0] * a00 + w10 * p10[0] * a10 + w01 * p01[0] * a01 + w11 * p11[0] * a11) / a;
                float g = (w00 * p00[1] * a00 + w10 * p10[1] * a10 + w01 * p01[1] * a01 + w11 * p11[1] * a11) / a;
                float b = (w00 * p00[2] * a00 + w10 * p10[2] * a10 + w01 * p01[2] * a01 + w11 * p11[2] * a11) / a;
                dp[0] = clamp_u8(static_cast<int>(std::lround(r)));
                dp[1] = clamp_u8(static_cast<int>(std::lround(g)));
                dp[2] = clamp_u8(static_cast<int>(std::lround(b)));
                dp[3] = clamp_u8(static_cast<int>(std::lround(a * 255.0f)));
            } else {
                dp[0] = dp[1] = dp[2] = dp[3] = 0;
            }
        }
    }
    return dst;
}

static void paste_rgba_over(RGBAImage& dst, const RGBAImage& src, int ox, int oy) {
    for (int y = 0; y < src.h; ++y) {
        int dy = oy + y;
        if (dy < 0 || dy >= dst.h) continue;
        const uint8_t* srow = &src.px[static_cast<size_t>(y) * src.w * 4];
        uint8_t* drow = &dst.px[static_cast<size_t>(dy) * dst.w * 4];
        for (int x = 0; x < src.w; ++x) {
            int dx = ox + x;
            if (dx < 0 || dx >= dst.w) continue;
            const uint8_t* sp = srow + x * 4;
            uint8_t sa8 = sp[3];
            if (sa8 == 0) continue;
            uint8_t* dp = drow + dx * 4;
            if (sa8 == 255 || dp[3] == 0) {
                dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sa8;
                continue;
            }
            float sa = sa8 / 255.0f;
            float da = dp[3] / 255.0f;
            float out_a = sa + da * (1.0f - sa);
            if (out_a > 1e-6f) {
                dp[0] = clamp_u8(static_cast<int>(std::lround((sp[0] * sa + dp[0] * da * (1.0f - sa)) / out_a)));
                dp[1] = clamp_u8(static_cast<int>(std::lround((sp[1] * sa + dp[1] * da * (1.0f - sa)) / out_a)));
                dp[2] = clamp_u8(static_cast<int>(std::lround((sp[2] * sa + dp[2] * da * (1.0f - sa)) / out_a)));
                dp[3] = clamp_u8(static_cast<int>(std::lround(out_a * 255.0f)));
            }
        }
    }
}

// ── Декодирование любых изображений (JPG/PNG/GIF/BMP, WebP, .tgs Lottie) ──────

static bool gunzip_bytes(const uint8_t* data, size_t len, std::string& out) {
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(len);
    char buf[16384];
    int rc = Z_OK;
    out.clear();
    while (rc == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        rc = inflate(&zs, 0);
        if (out.size() < zs.total_out) {
            out.append(buf, zs.total_out - out.size());
        }
        if (out.size() > 16 * 1024 * 1024) { inflateEnd(&zs); return false; }
    }
    inflateEnd(&zs);
    return rc == Z_STREAM_END && !out.empty();
}

static bool decode_lottie_json(const std::string& ljson, int size, RGBAImage& out) {
    if (ljson.empty() || ljson[0] != '{') return false;
    std::string key = "petpet_tgs_" + std::to_string(g_seq.fetch_add(1));
    Lottie_Animation* anim = lottie_animation_from_data(ljson.c_str(), key.c_str(), "");
    if (!anim) return false;
    size_t total = lottie_animation_get_totalframe(anim);
    size_t frame = (total > 2) ? (total / 3) : 0;
    std::vector<uint32_t> buf(static_cast<size_t>(size) * size, 0u);
    lottie_animation_render(anim, frame, buf.data(), static_cast<size_t>(size), static_cast<size_t>(size), static_cast<size_t>(size) * 4);
    lottie_animation_destroy(anim);

    out = RGBAImage(size, size);
    for (size_t i = 0; i < buf.size(); ++i) {
        uint32_t p = buf[i]; // premultiplied BGRA (little-endian: B, G, R, A)
        uint8_t a = static_cast<uint8_t>((p >> 24) & 0xFF);
        uint8_t r = static_cast<uint8_t>((p >> 16) & 0xFF);
        uint8_t g = static_cast<uint8_t>((p >> 8) & 0xFF);
        uint8_t b = static_cast<uint8_t>(p & 0xFF);
        if (a > 0 && a < 255) {
            r = clamp_u8(static_cast<int>(r) * 255 / a);
            g = clamp_u8(static_cast<int>(g) * 255 / a);
            b = clamp_u8(static_cast<int>(b) * 255 / a);
        }
        out.px[i * 4 + 0] = r;
        out.px[i * 4 + 1] = g;
        out.px[i * 4 + 2] = b;
        out.px[i * 4 + 3] = a;
    }
    return !out.empty();
}

static bool decode_any_image(const uint8_t* data, size_t len, RGBAImage& out) {
    if (!data || len < 12) return false;

    // 1. .tgs (gzipped Lottie JSON)
    if (data[0] == 0x1F && data[1] == 0x8B) {
        std::string ljson;
        if (gunzip_bytes(data, len, ljson) && decode_lottie_json(ljson, 512, out)) {
            return true;
        }
    }

    // 2. WebP (стикеры Telegram и webp-картинки)
    if (len >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) {
        int w = 0, h = 0;
        uint8_t* rgba = WebPDecodeRGBA(data, len, &w, &h);
        if (rgba && w > 0 && h > 0) {
            out = RGBAImage(w, h);
            std::memcpy(out.px.data(), rgba, static_cast<size_t>(w) * h * 4);
            WebPFree(rgba);
            return true;
        }
        if (rgba) WebPFree(rgba);
    }

    // 3. JPG / PNG / GIF / BMP / TGA / PSD (stb_image)
    int w = 0, h = 0, comp = 0;
    stbi_uc* img = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &comp, 4);
    if (img && w > 0 && h > 0) {
        out = RGBAImage(w, h);
        std::memcpy(out.px.data(), img, static_cast<size_t>(w) * h * 4);
        stbi_image_free(img);
        return true;
    }
    if (img) stbi_image_free(img);
    return false;
}

static bool decode_image_file(const std::string& path, RGBAImage& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz <= 12 || static_cast<size_t>(sz) > MAX_IMAGE_BYTES) return false;
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), sz);
    if (!f) return false;
    return decode_any_image(buf.data(), buf.size(), out);
}

// ── Загрузка 10 кадров руки из встроенных GIF89a ──────────────────────────────

static const std::vector<RGBAImage>& get_hand_frames() {
    static std::vector<RGBAImage> hands;
    static std::once_flag once;
    std::call_once(once, []() {
        hands.resize(PETPET_FRAMES);
        for (int i = 0; i < PETPET_FRAMES; ++i) {
            decode_any_image(petpet_assets::HAND_FRAMES[i].data,
                             petpet_assets::HAND_FRAMES[i].size,
                             hands[i]);
        }
    });
    return hands;
}

// ── Адаптивный Median-Cut квантователь (255 цветов + 255 = прозрачность) ──────

struct RGBColor { uint8_t r, g, b; };

struct Palette255 {
    uint8_t rgb[256 * 3]{}; // индекс 255 зарезервирован под прозрачность
    int count = 1;
    // 5-bit-per-channel lookup cache (32×32×32 = 32 KB) для молниеносного маппинга
    uint8_t lut[32768]{};

    void build(const std::vector<RGBColor>& samples) {
        std::memset(rgb, 0, sizeof(rgb));
        if (samples.empty()) {
            count = 1;
            std::memset(lut, 0, sizeof(lut));
            return;
        }
        struct Box {
            std::vector<RGBColor> pts;
            int min_r = 255, max_r = 0, min_g = 255, max_g = 0, min_b = 255, max_b = 0;
            void recompute() {
                min_r = min_g = min_b = 255;
                max_r = max_g = max_b = 0;
                for (const auto& c : pts) {
                    if (c.r < min_r) min_r = c.r; if (c.r > max_r) max_r = c.r;
                    if (c.g < min_g) min_g = c.g; if (c.g > max_g) max_g = c.g;
                    if (c.b < min_b) min_b = c.b; if (c.b > max_b) max_b = c.b;
                }
            }
            int span() const {
                return std::max({max_r - min_r, max_g - min_g, max_b - min_b});
            }
            int longest_axis() const {
                int dr = max_r - min_r, dg = max_g - min_g, db = max_b - min_b;
                if (dg >= dr && dg >= db) return 1;
                if (dr >= db) return 0;
                return 2;
            }
        };

        std::vector<Box> boxes;
        boxes.reserve(255);
        Box root;
        root.pts = samples;
        root.recompute();
        boxes.push_back(std::move(root));

        while (boxes.size() < 255) {
            int best = -1;
            int best_score = 0;
            for (int i = 0; i < static_cast<int>(boxes.size()); ++i) {
                if (boxes[i].pts.size() < 2) continue;
                int sp = boxes[i].span();
                if (sp <= 0) continue;
                int score = sp * static_cast<int>(std::min<size_t>(boxes[i].pts.size(), 4096));
                if (score > best_score) { best_score = score; best = i; }
            }
            if (best < 0) break;

            Box cur = std::move(boxes[best]);
            boxes.erase(boxes.begin() + best);
            int axis = cur.longest_axis();
            size_t mid = cur.pts.size() / 2;
            std::nth_element(cur.pts.begin(), cur.pts.begin() + mid, cur.pts.end(),
                             [axis](const RGBColor& a, const RGBColor& b) {
                                 if (axis == 0) return a.r < b.r;
                                 if (axis == 1) return a.g < b.g;
                                 return a.b < b.b;
                             });
            Box left, right;
            left.pts.assign(cur.pts.begin(), cur.pts.begin() + mid);
            right.pts.assign(cur.pts.begin() + mid, cur.pts.end());
            left.recompute();
            right.recompute();
            boxes.push_back(std::move(left));
            boxes.push_back(std::move(right));
        }

        count = static_cast<int>(boxes.size());
        for (int i = 0; i < count; ++i) {
            uint64_t sr = 0, sg = 0, sb = 0;
            for (const auto& c : boxes[i].pts) { sr += c.r; sg += c.g; sb += c.b; }
            size_t n = std::max<size_t>(1, boxes[i].pts.size());
            rgb[i * 3 + 0] = static_cast<uint8_t>(sr / n);
            rgb[i * 3 + 1] = static_cast<uint8_t>(sg / n);
            rgb[i * 3 + 2] = static_cast<uint8_t>(sb / n);
        }

        // Предвычисляем 5-битную LUT для быстрого маппинга пикселей
        for (int r5 = 0; r5 < 32; ++r5) {
            int r = (r5 << 3) | (r5 >> 2);
            for (int g5 = 0; g5 < 32; ++g5) {
                int g = (g5 << 3) | (g5 >> 2);
                for (int b5 = 0; b5 < 32; ++b5) {
                    int b = (b5 << 3) | (b5 >> 2);
                    int best_idx = 0;
                    int best_d = 1 << 30;
                    for (int i = 0; i < count; ++i) {
                        int dr = r - rgb[i * 3 + 0];
                        int dg = g - rgb[i * 3 + 1];
                        int db = b - rgb[i * 3 + 2];
                        int d = dr * dr * 2 + dg * dg * 4 + db * db;
                        if (d < best_d) { best_d = d; best_idx = i; }
                    }
                    lut[(r5 << 10) | (g5 << 5) | b5] = static_cast<uint8_t>(best_idx);
                }
            }
        }
    }

    inline uint8_t map(uint8_t r, uint8_t g, uint8_t b) const {
        return lut[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
    }
};

// ── Прозрачный GIF89a кодировщик (disposal=2, transparency=255, loop=0) ──────

class TransparentGifEncoder {
public:
    bool open(const std::string& path, int w, int h, int delay_ms, const Palette255& pal) {
        w_ = w;
        h_ = h;
        delay_cs_ = std::max(2, delay_ms / 10);
        pal_ = &pal;
        fp_ = std::fopen(path.c_str(), "wb");
        if (!fp_) return false;

        // Header
        std::fwrite("GIF89a", 1, 6, fp_);
        write_u16(static_cast<uint16_t>(w_));
        write_u16(static_cast<uint16_t>(h_));
        std::fputc(0xF7, fp_); // Global Color Table flag (1), color res (7), sort (0), size=256 (7)
        std::fputc(255, fp_);  // Background color index = transparent (255)
        std::fputc(0, fp_);    // Pixel aspect ratio
        std::fwrite(pal.rgb, 1, 256 * 3, fp_);

        // NETSCAPE2.0 infinite loop
        const uint8_t netscape[] = {
            0x21, 0xFF, 0x0B,
            'N','E','T','S','C','A','P','E','2','.','0',
            0x03, 0x01, 0x00, 0x00, 0x00
        };
        std::fwrite(netscape, 1, sizeof(netscape), fp_);
        return true;
    }

    void write_frame(const RGBAImage& img) {
        if (!fp_) return;
        // Graphic Control Extension: disposal=2 (restore to background), transparent flag=1 -> 0x09
        uint8_t gce[8] = {
            0x21, 0xF9, 0x04,
            0x09,
            static_cast<uint8_t>(delay_cs_ & 0xFF),
            static_cast<uint8_t>((delay_cs_ >> 8) & 0xFF),
            255, // Transparent color index
            0x00
        };
        std::fwrite(gce, 1, 8, fp_);

        // Image Descriptor
        std::fputc(0x2C, fp_);
        write_u16(0);
        write_u16(0);
        write_u16(static_cast<uint16_t>(w_));
        write_u16(static_cast<uint16_t>(h_));
        std::fputc(0x00, fp_); // No local color table

        std::vector<uint8_t> idx(static_cast<size_t>(w_) * h_);
        for (int i = 0; i < w_ * h_; ++i) {
            const uint8_t* p = &img.px[static_cast<size_t>(i) * 4];
            if (p[3] < 8) {
                idx[i] = 255; // Прозрачный пиксель (как _ALPHA_MASK_LUT в petpet.plugin)
            } else {
                idx[i] = pal_->map(p[0], p[1], p[2]);
            }
        }
        write_lzw(idx);
    }

    bool close() {
        if (!fp_) return false;
        std::fputc(0x3B, fp_); // Trailer
        bool ok = std::ferror(fp_) == 0;
        std::fclose(fp_);
        fp_ = nullptr;
        return ok;
    }

    ~TransparentGifEncoder() { if (fp_) std::fclose(fp_); }

private:
    FILE* fp_ = nullptr;
    int w_ = 0, h_ = 0, delay_cs_ = 4;
    const Palette255* pal_ = nullptr;

    void write_u16(uint16_t v) {
        std::fputc(v & 0xFF, fp_);
        std::fputc((v >> 8) & 0xFF, fp_);
    }

    void write_lzw(const std::vector<uint8_t>& data) {
        const int min_code_size = 8;
        const int clear_code = 1 << min_code_size;
        const int eoi_code = clear_code + 1;
        std::fputc(min_code_size, fp_);

        uint8_t block[256];
        int block_len = 0;
        uint32_t bit_buf = 0;
        int bit_cnt = 0;

        auto flush_block = [&]() {
            if (block_len > 0) {
                std::fputc(block_len, fp_);
                std::fwrite(block, 1, block_len, fp_);
                block_len = 0;
            }
        };
        auto emit_code = [&](int code, int width) {
            bit_buf |= (static_cast<uint32_t>(code) << bit_cnt);
            bit_cnt += width;
            while (bit_cnt >= 8) {
                block[block_len++] = static_cast<uint8_t>(bit_buf & 0xFF);
                bit_buf >>= 8;
                bit_cnt -= 8;
                if (block_len == 255) flush_block();
            }
        };

        constexpr int HTAB_SIZE = 8192;
        std::vector<int32_t> hkey(HTAB_SIZE, -1);
        std::vector<int16_t> hval(HTAB_SIZE, 0);

        int next_code = eoi_code + 1;
        int code_size = min_code_size + 1;
        emit_code(clear_code, code_size);

        int prefix = data.empty() ? -1 : data[0];
        for (size_t i = 1; i < data.size(); ++i) {
            int k = data[i];
            int32_t key = (prefix << 8) | k;
            int slot = ((prefix << 5) ^ (k * 2654435761u)) & (HTAB_SIZE - 1);
            int found = -1;
            while (hkey[slot] != -1) {
                if (hkey[slot] == key) { found = hval[slot]; break; }
                slot = (slot + 1) & (HTAB_SIZE - 1);
            }
            if (found != -1) {
                prefix = found;
            } else {
                emit_code(prefix, code_size);
                if (next_code < 4096) {
                    hkey[slot] = key;
                    hval[slot] = static_cast<int16_t>(next_code++);
                    if (next_code > (1 << code_size) && code_size < 12) code_size++;
                } else {
                    emit_code(clear_code, code_size);
                    std::fill(hkey.begin(), hkey.end(), -1);
                    next_code = eoi_code + 1;
                    code_size = min_code_size + 1;
                }
                prefix = k;
            }
        }
        if (prefix >= 0) emit_code(prefix, code_size);
        emit_code(eoi_code, code_size);
        if (bit_cnt > 0) block[block_len++] = static_cast<uint8_t>(bit_buf & 0xFF);
        flush_block();
        std::fputc(0, fp_);
    }
};

// ── Генерация petpet GIF (точная геометрия squish_box из petpet.plugin) ──────

static bool render_petpet_gif(const RGBAImage& avatar_in, int resolution, int delay_ms,
                              const std::string& out_path, std::string& err, bool en) {
    if (avatar_in.empty()) { err = en ? "empty image" : "пустое изображение"; return false; }
    const auto& src_hands = get_hand_frames();
    if (src_hands.size() != PETPET_FRAMES || src_hands[0].empty()) {
        err = en ? "failed to decode built-in hand frames" : "не удалось декодировать встроенные кадры руки";
        return false;
    }

    // Ограничиваем исходник до max(resolution*2, 160), как в petpet.plugin
    RGBAImage avatar = avatar_in;
    int limit = std::max(resolution * 2, 160);
    if (std::max(avatar.w, avatar.h) > limit) {
        double scale = static_cast<double>(limit) / static_cast<double>(std::max(avatar.w, avatar.h));
        int nw = std::max(1, static_cast<int>(std::lround(avatar.w * scale)));
        int nh = std::max(1, static_cast<int>(std::lround(avatar.h * scale)));
        avatar = resize_rgba(avatar, nw, nh);
    }

    // Масштабируем 10 кадров руки до resolution×resolution
    std::vector<RGBAImage> hands(PETPET_FRAMES);
    for (int i = 0; i < PETPET_FRAMES; ++i) {
        hands[i] = resize_rgba(src_hands[i], resolution, resolution);
    }

    // Собираем общую адаптивную палитру из аватарки + первого кадра руки
    std::vector<RGBColor> samples;
    int pal_sz = std::min(120, resolution);
    RGBAImage pal_av = resize_rgba(avatar, std::max(1, static_cast<int>(0.8 * pal_sz)),
                                   std::max(1, static_cast<int>(0.8 * pal_sz)));
    RGBAImage pal_hand = resize_rgba(src_hands[0], pal_sz, pal_sz);
    samples.reserve(static_cast<size_t>(pal_av.w) * pal_av.h + static_cast<size_t>(pal_hand.w) * pal_hand.h);
    auto collect_samples = [&](const RGBAImage& im) {
        for (size_t i = 0; i < im.px.size(); i += 4) {
            if (im.px[i + 3] >= 8) {
                samples.push_back({im.px[i + 0], im.px[i + 1], im.px[i + 2]});
            }
        }
    };
    collect_samples(pal_av);
    collect_samples(pal_hand);
    Palette255 pal;
    pal.build(samples);

    TransparentGifEncoder enc;
    if (!enc.open(out_path, resolution, resolution, delay_ms, pal)) {
        err = en ? "failed to create GIF file" : "не удалось создать файл GIF";
        return false;
    }

    for (int i = 0; i < PETPET_FRAMES; ++i) {
        double bounce = (i < PETPET_FRAMES / 2) ? static_cast<double>(i) : static_cast<double>(PETPET_FRAMES - i);
        double width = 0.8 + bounce * 0.02;
        double height = 0.8 - bounce * 0.05;
        double offset_x = (1.0 - width) * 0.5 + 0.1;
        double offset_y = 1.0 - height - 0.08;
        int box_w = std::max(1, static_cast<int>(width * resolution));
        int box_h = std::max(1, static_cast<int>(height * resolution));
        int pos_x = static_cast<int>(offset_x * resolution);
        int pos_y = static_cast<int>(offset_y * resolution);

        RGBAImage canvas(resolution, resolution, 0, 0, 0, 0);
        RGBAImage squeezed = resize_rgba(avatar, box_w, box_h);
        paste_rgba_over(canvas, squeezed, pos_x, pos_y);
        paste_rgba_over(canvas, hands[i], 0, 0);
        enc.write_frame(canvas);
    }

    if (!enc.close()) {
        err = en ? "GIF write error" : "ошибка записи GIF";
        return false;
    }
    return true;
}

// ── Парсинг аргумента (URL / @username / t.me / user_id) ──────────────────────

static bool is_http_url(const std::string& s) {
    std::string l = to_lower_ascii(s);
    return l.rfind("http://", 0) == 0 || l.rfind("https://", 0) == 0;
}

static bool is_valid_username(const std::string& s) {
    if (s.size() < 4 || s.size() > 32) return false;
    if (!std::isalpha(static_cast<unsigned char>(s[0]))) return false;
    for (char c : s) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    }
    return true;
}

static std::string parse_username_arg(const std::string& raw) {
    std::string s = koto_utils::trim(raw);
    if (s.empty()) return "";
    std::string low = to_lower_ascii(s);
    static const char* PREFIXES[] = {
        "https://t.me/", "http://t.me/",
        "https://telegram.me/", "http://telegram.me/",
        "tg://resolve?domain=", "t.me/"
    };
    static const char* SKIP[] = {
        "c", "addstickers", "proxy", "socks", "joinchat", "s", "share", "boost", "login", "iv"
    };
    for (const char* p : PREFIXES) {
        size_t plen = std::strlen(p);
        if (low.rfind(p, 0) == 0) {
            std::string rest = s.substr(plen);
            auto pos = rest.find_first_of("/? \t");
            if (pos != std::string::npos) rest.resize(pos);
            while (!rest.empty() && rest[0] == '@') rest.erase(0, 1);
            std::string rl = to_lower_ascii(rest);
            for (const char* sk : SKIP) if (rl == sk) return "";
            return is_valid_username(rest) ? rest : "";
        }
    }
    if (s[0] == '@') s.erase(0, 1);
    return is_valid_username(s) ? s : "";
}

static bool parse_numeric_id(const std::string& s, long long& out_id) {
    if (s.size() < 5 || s.size() > 16) return false;
    size_t i = (s[0] == '-') ? 1 : 0;
    if (i >= s.size()) return false;
    for (; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    out_id = std::strtoll(s.c_str(), nullptr, 10);
    return out_id != 0;
}

// ── Скачивание аватарки через telegram.peer.avatar.v1 (Host >= 119) ──────────

static bool fetch_peer_avatar(koto_ctx* ctx, const koto_api* api,
                              const std::string& username, long long user_id, long long chat_id,
                              const std::string& cache_dir, RGBAImage& out, std::string& err) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    if (!api || !api->host_call_json || !api->host_version || api->host_version(ctx) < 119) {
        err = en ? "KoteLoader 0.4.22+ is required to download avatars (reply to a photo/sticker or pass a URL)"
                 : "для скачивания аватарок требуется KoteLoader 0.4.22+ (ответьте на фото/стикер или передайте URL)";
        return false;
    }
    std::string tmp_path = cache_dir + "/av_" + std::to_string(std::time(nullptr))
                         + "_" + std::to_string(g_seq.fetch_add(1)) + ".jpg";
    json req = {{"out_path", tmp_path}};
    if (!username.empty()) req["username"] = username;
    else if (user_id > 0) req["user_id"] = user_id;
    else if (chat_id != 0) req["chat_id"] = chat_id;

    std::string req_str = req.dump();
    std::vector<char> resp_buf(4096);
    int n = api->host_call_json(ctx, "telegram.peer.avatar.v1", req_str.c_str(),
                                resp_buf.data(), static_cast<int>(resp_buf.size()));
    if (n <= 0) {
        err = en ? "failed to request avatar from Telegram" : "не удалось запросить аватарку у Telegram";
        return false;
    }
    try {
        json r = json::parse(std::string(resp_buf.data(), static_cast<size_t>(std::min<int>(n, static_cast<int>(resp_buf.size()) - 1))));
        if (!r.value("ok", false)) {
            std::string code = r.value("error", std::string("unknown"));
            if (code == "no_avatar") err = en ? "user or chat has no avatar" : "у пользователя или чата нет аватарки";
            else if (code == "peer_not_resolved") err = en ? "user not found" : "не удалось найти пользователя";
            else err = (en ? "avatar download error (" : "ошибка загрузки аватарки (") + code + ")";
            return false;
        }
    } catch (...) {
        err = en ? "invalid avatar service response" : "некорректный ответ сервиса аватарок";
        return false;
    }
    bool ok = decode_image_file(tmp_path, out);
    std::error_code ec;
    fs::remove(tmp_path, ec);
    if (!ok) err = en ? "failed to decode avatar file" : "не удалось декодировать файл аватарки";
    return ok;
}

static bool fetch_url_image(koto_ctx* ctx, const koto_api* api, const std::string& url,
                            const std::string& cache_dir, RGBAImage& out, std::string& err) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string tmp_path = cache_dir + "/url_" + std::to_string(std::time(nullptr))
                         + "_" + std::to_string(g_seq.fetch_add(1)) + ".bin";
    if (api && api->download_file && api->download_file(ctx, url.c_str(), tmp_path.c_str()) != 0) {
        bool ok = decode_image_file(tmp_path, out);
        std::error_code ec;
        fs::remove(tmp_path, ec);
        if (ok) return true;
    }
    if (api && api->http_get) {
        std::vector<unsigned char> buf(4 * 1024 * 1024);
        long long n = api->http_get(ctx, url.c_str(), buf.data(), static_cast<int>(buf.size()));
        if (n > 12 && decode_any_image(buf.data(), static_cast<size_t>(n), out)) {
            return true;
        }
    }
    err = en ? "failed to download image from URL" : "не удалось загрузить картинку по ссылке";
    return false;
}

// ── Обработчик команды .petpet / .петпет ─────────────────────────────────────

static void cmd_petpet(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::string args = koto_utils::trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    bool is_out = api->is_outgoing && api->is_outgoing(ctx);
    long long reply_mid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    long long reply_uid = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;

    int delay_ms = get_cfg_int(ctx, api, "delay", 40, 20, 100);
    int resolution = get_cfg_int(ctx, api, "resolution", 128, 64, 512);
    bool prefer_media = get_cfg_bool(ctx, api, "prefer_media", true);
    bool want_reply = get_cfg_bool(ctx, api, "reply", true);

    std::error_code ec;
    std::string cache_dir = get_cache_root(ctx, api);
    fs::create_directories(cache_dir, ec);
    prune_old_cache(cache_dir);

    if (is_out) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "⌛", EMO_HOURGLASS);
        api->c_text(ctx, en ? " Making petpet…" : " Делаю petpet…");
        api->c_edit(ctx, 0);
    }

    RGBAImage src_img;
    std::string err;

    // 1. Явный аргумент: @username / t.me / numeric ID / http(s) URL
    if (!args.empty()) {
        std::string first_tok = args;
        auto sp = first_tok.find_first_of(" \t\r\n");
        if (sp != std::string::npos) first_tok.resize(sp);

        std::string uname = parse_username_arg(first_tok);
        long long target_id = 0;
        if (!uname.empty()) {
            fetch_peer_avatar(ctx, api, uname, 0, 0, cache_dir, src_img, err);
        } else if (is_http_url(first_tok)) {
            fetch_url_image(ctx, api, first_tok, cache_dir, src_img, err);
        } else if (parse_numeric_id(first_tok, target_id)) {
            if (target_id > 0) fetch_peer_avatar(ctx, api, "", target_id, 0, cache_dir, src_img, err);
            else fetch_peer_avatar(ctx, api, "", 0, target_id, cache_dir, src_img, err);
        } else {
            err = en ? "usage: .petpet [@user|id|url] — or reply to a photo/sticker/message"
                     : "использование: .petpet [@user|id|url] — или ответом на фото/стикер/сообщение";
        }
    } else {
        // 2. Без аргумента: сначала медиа в реплае (если prefer_media=1), затем аватарка автора реплая, затем аватарка чата
        bool got_media = false;
        if (prefer_media && api->reply_file && (reply_mid > 0 || reply_uid > 0)) {
            std::vector<unsigned char> fbuf(MAX_IMAGE_BYTES);
            long long n = api->reply_file(ctx, fbuf.data(), static_cast<int>(fbuf.size()));
            if (n > 12) {
                got_media = decode_any_image(fbuf.data(), static_cast<size_t>(n), src_img);
            }
        }
        if (!got_media) {
            if (reply_uid > 0) {
                fetch_peer_avatar(ctx, api, "", reply_uid, 0, cache_dir, src_img, err);
            } else if (cid != 0) {
                if (cid > 0) fetch_peer_avatar(ctx, api, "", cid, 0, cache_dir, src_img, err);
                else fetch_peer_avatar(ctx, api, "", 0, cid, cache_dir, src_img, err);
            } else {
                err = en ? "no image: reply to a photo/sticker, specify @user or URL"
                         : "нет картинки: ответьте на фото/стикер, укажите @user или URL";
            }
        }
    }

    if (src_img.empty()) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, ((en ? " Failed to make petpet: " : " Не удалось сделать petpet: ") + (err.empty() ? (en ? "no suitable image" : "нет подходящего изображения") : err)).c_str());
        respond(ctx, api);
        return;
    }

    std::string out_path = cache_dir + "/petpet_" + std::to_string(std::time(nullptr))
                         + "_" + std::to_string(g_seq.fetch_add(1)) + ".gif";
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(g_render_mtx);
        ok = render_petpet_gif(src_img, resolution, delay_ms, out_path, err, en);
    }

    if (!ok) {
        fs::remove(out_path, ec);
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", EMO_CROSS);
        api->c_text(ctx, ((en ? " Petpet render error: " : " Ошибка рендера petpet: ") + err).c_str());
        respond(ctx, api);
        return;
    }

    int send_flags = 0;
    if (api->host_version && api->host_version(ctx) >= 118 && is_out) {
        if (want_reply && (reply_mid > 0 || reply_uid > 0)) {
            send_flags = KOTO_REPLY_TO_TARGET;
        } else {
            send_flags = KOTO_NO_REPLY;
        }
    }

    // Не удаляем out_path сразу: c_send_file выполняется хостом отложенно после возврата!
    api->c_reset(ctx);
    if (api->c_send_file) {
        api->c_send_file(ctx, cid, out_path.c_str(), send_flags);
    }
    if (is_out && api->delete_msg) {
        api->delete_msg(ctx);
    }
}

// ── Декларация модуля ─────────────────────────────────────────────────────────

static const koto_command COMMANDS[] = {
    {
        "petpet",
        &cmd_petpet,
        KOTO_LEVEL_TRUSTED,
        "[ru] Сделать petpet GIF (рука гладит фото, стикер, аватарку или картинку по URL). [en] Create a petpet GIF (hand petting a photo, sticker, avatar, or image URL).",
        "[@user|id|url]"
    },
    {
        "петпет",
        &cmd_petpet,
        KOTO_LEVEL_TRUSTED,
        "[ru] Алиас .petpet — сделать гифку, где рука гладит картинку или аватарку. [en] Alias for .petpet — create a hand-petting GIF.",
        "[@user|id|url]"
    }
};

static const koto_setting_field SETTINGS[] = {
    {"delay",        "[ru] Задержка кадра (мс) [en] Frame delay (ms)",                   KOTO_FIELD_CHOICE, "40",  "20,30,40,50,70,100"},
    {"resolution",   "[ru] Разрешение гифки (px) [en] GIF resolution (px)",              KOTO_FIELD_CHOICE, "128", "64,128,256,512"},
    {"prefer_media", "[ru] Брать фото/стикер из реплая [en] Use photo/sticker from reply", KOTO_FIELD_BOOL, "1",   nullptr},
    {"reply",        "[ru] Отправлять гифку ответом на реплай [en] Send GIF as reply",   KOTO_FIELD_BOOL,   "1",   nullptr},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "petpet",
    "[ru] Создаёт petpet GIF (рука гладит аватарку, фото, стикер WebP/.tgs или картинку по URL, by Kote). [en] Creates a petpet GIF (hand petting an avatar, photo, WebP/.tgs sticker, or image URL, by Kote).",
    MOD_VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr,
    0,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/petpet.so"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
