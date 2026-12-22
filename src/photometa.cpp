// photometa.cpp — Full image metadata extractor (EXIF, GPS, PNG chunks, XMP) (C++ ABI 3).
// Ported from @pixelazer_modules PhotoMeta.py to KoteLoader C++ ABI 3.
// Command: .photometa [-j] (reply to photo or image file)

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using Json = nlohmann::json;

namespace {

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

static uint16_t rd16(const uint8_t* p, bool le) {
    return le ? uint16_t(p[0] | (uint16_t(p[1]) << 8)) : uint16_t((uint16_t(p[0]) << 8) | p[1]);
}
static uint32_t rd32(const uint8_t* p, bool le) {
    return le
        ? (uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24))
        : ((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]));
}

struct MetaResult {
    std::string format = "Unknown";
    int width = 0;
    int height = 0;
    size_t size_bytes = 0;
    std::map<std::string, std::string> exif;
    std::map<std::string, std::string> png_text;
    std::map<std::string, std::string> xmp;
    bool has_gps = false;
    double lat = 0.0;
    double lon = 0.0;
    bool has_alt = false;
    double alt = 0.0;
};

static std::string trim_nulls(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == '\0' || s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == '\0' || s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    std::string out = s.substr(a, b - a);
    if (out.size() > 260) out = out.substr(0, 259) + "…";
    return out;
}

static const char* exif_tag_name(uint16_t tag, bool is_gps) {
    if (is_gps) {
        switch (tag) {
            case 0x0001: return "GPSLatitudeRef";
            case 0x0002: return "GPSLatitude";
            case 0x0003: return "GPSLongitudeRef";
            case 0x0004: return "GPSLongitude";
            case 0x0005: return "GPSAltitudeRef";
            case 0x0006: return "GPSAltitude";
            default: return nullptr;
        }
    }
    switch (tag) {
        case 0x010F: return "Make";
        case 0x0110: return "Model";
        case 0x0112: return "Orientation";
        case 0x0131: return "Software";
        case 0x0132: return "DateTime";
        case 0x013B: return "Artist";
        case 0x8298: return "Copyright";
        case 0x829A: return "ExposureTime";
        case 0x829D: return "FNumber";
        case 0x8827: return "ISO";
        case 0x9003: return "DateTimeOriginal";
        case 0x9004: return "DateTimeDigitized";
        case 0x9204: return "ExposureBias";
        case 0x9207: return "MeteringMode";
        case 0x9209: return "Flash";
        case 0x920A: return "FocalLength";
        case 0xA001: return "ColorSpace";
        case 0xA405: return "FocalLength35mm";
        case 0xA433: return "LensMake";
        case 0xA434: return "LensModel";
        default: return nullptr;
    }
}

static void parse_tiff_ifd(const uint8_t* base, size_t len, uint32_t off, bool le,
                           bool is_gps, MetaResult& res,
                           double gps_lat[3], bool& got_lat, std::string& lat_ref,
                           double gps_lon[3], bool& got_lon, std::string& lon_ref,
                           int depth = 0) {
    if (depth > 3 || off + 2 > len) return;
    uint16_t count = rd16(base + off, le);
    uint32_t pos = off + 2;
    for (uint16_t i = 0; i < count; ++i) {
        if (pos + 12 > len) break;
        uint16_t tag = rd16(base + pos, le);
        uint16_t type = rd16(base + pos + 2, le);
        uint32_t num = rd32(base + pos + 4, le);
        uint32_t val_off_raw = rd32(base + pos + 8, le);
        const uint8_t* inline_ptr = base + pos + 8;
        pos += 12;

        if (!is_gps && tag == 0x8769) { // ExifIFD
            parse_tiff_ifd(base, len, val_off_raw, le, false, res, gps_lat, got_lat, lat_ref, gps_lon, got_lon, lon_ref, depth + 1);
            continue;
        }
        if (!is_gps && tag == 0x8825) { // GPSInfo
            parse_tiff_ifd(base, len, val_off_raw, le, true, res, gps_lat, got_lat, lat_ref, gps_lon, got_lon, lon_ref, depth + 1);
            continue;
        }

        const char* tname = exif_tag_name(tag, is_gps);
        if (!tname) continue;

        size_t type_sz = 1;
        if (type == 3) type_sz = 2;
        else if (type == 4 || type == 9) type_sz = 4;
        else if (type == 5 || type == 10) type_sz = 8;
        size_t total = size_t(num) * type_sz;
        const uint8_t* data_ptr = (total <= 4) ? inline_ptr : (val_off_raw + total <= len ? base + val_off_raw : nullptr);
        if (!data_ptr) continue;

        if (type == 2) { // ASCII
            std::string s = trim_nulls(std::string(reinterpret_cast<const char*>(data_ptr), total));
            if (is_gps && tag == 0x0001) lat_ref = s;
            else if (is_gps && tag == 0x0003) lon_ref = s;
            else if (!s.empty()) res.exif[tname] = s;
        } else if (type == 3 && num >= 1) { // SHORT
            uint16_t v = rd16(data_ptr, le);
            if (!is_gps) res.exif[tname] = std::to_string(v);
        } else if (type == 4 && num >= 1) { // LONG
            uint32_t v = rd32(data_ptr, le);
            if (!is_gps) res.exif[tname] = std::to_string(v);
        } else if ((type == 5 || type == 10) && num >= 1) { // RATIONAL / SRATIONAL
            if (is_gps && (tag == 0x0002 || tag == 0x0004) && num >= 3) {
                double dms[3] = {0, 0, 0};
                for (int k = 0; k < 3; ++k) {
                    uint32_t n = rd32(data_ptr + k * 8, le);
                    uint32_t d = rd32(data_ptr + k * 8 + 4, le);
                    dms[k] = d ? (double(n) / double(d)) : 0.0;
                }
                if (tag == 0x0002) { std::memcpy(gps_lat, dms, sizeof(dms)); got_lat = true; }
                else { std::memcpy(gps_lon, dms, sizeof(dms)); got_lon = true; }
            } else if (is_gps && tag == 0x0006) {
                uint32_t n = rd32(data_ptr, le), d = rd32(data_ptr + 4, le);
                if (d) { res.has_alt = true; res.alt = double(n) / double(d); }
            } else {
                double f = 0.0;
                if (type == 10) {
                    int32_t n = static_cast<int32_t>(rd32(data_ptr, le));
                    int32_t d = static_cast<int32_t>(rd32(data_ptr + 4, le));
                    f = d ? (double(n) / double(d)) : 0.0;
                } else {
                    uint32_t n = rd32(data_ptr, le), d = rd32(data_ptr + 4, le);
                    f = d ? (double(n) / double(d)) : 0.0;
                }
                char buf[48];
                if (tag == 0x829A && f > 0.0 && f < 1.0) {
                    std::snprintf(buf, sizeof(buf), "1/%d s", static_cast<int>(std::llround(1.0 / f)));
                } else if (tag == 0x829A) {
                    std::snprintf(buf, sizeof(buf), "%.2g s", f);
                } else if (tag == 0x829D) {
                    std::snprintf(buf, sizeof(buf), "f/%.2g", f);
                } else if (tag == 0x920A) {
                    std::snprintf(buf, sizeof(buf), "%.3g mm", f);
                } else {
                    std::snprintf(buf, sizeof(buf), "%.4g", f);
                }
                res.exif[tname] = buf;
            }
        }
    }
}

static void parse_exif_block(const uint8_t* p, size_t len, MetaResult& res) {
    if (len < 8) return;
    if (len >= 14 && std::memcmp(p, "Exif\0\0", 6) == 0) {
        p += 6; len -= 6;
    }
    bool le = false;
    if (p[0] == 'I' && p[1] == 'I') le = true;
    else if (p[0] == 'M' && p[1] == 'M') le = false;
    else return;
    if (rd16(p + 2, le) != 42) return;
    uint32_t ifd0 = rd32(p + 4, le);
    double glat[3] = {0}, glon[3] = {0};
    bool got_lat = false, got_lon = false;
    std::string lat_ref, lon_ref;
    parse_tiff_ifd(p, len, ifd0, le, false, res, glat, got_lat, lat_ref, glon, got_lon, lon_ref, 0);
    if (got_lat && got_lon) {
        res.has_gps = true;
        res.lat = glat[0] + glat[1] / 60.0 + glat[2] / 3600.0;
        res.lon = glon[0] + glon[1] / 60.0 + glon[2] / 3600.0;
        if (!lat_ref.empty() && (lat_ref[0] == 'S' || lat_ref[0] == 's')) res.lat = -res.lat;
        if (!lon_ref.empty() && (lon_ref[0] == 'W' || lon_ref[0] == 'w')) res.lon = -res.lon;
    }
}

static void parse_xmp_text(const std::string& xml, MetaResult& res) {
    static const char* keys[] = {
        "CreatorTool", "CreateDate", "ModifyDate", "Make", "Model",
        "Lens", "Credit", "Description", "Title", "Software", "DigitalSourceType"
    };
    for (const char* k : keys) {
        std::string pat1 = std::string(k) + "=\"";
        size_t pos = xml.find(pat1);
        if (pos != std::string::npos) {
            pos += pat1.size();
            size_t end = xml.find('"', pos);
            if (end != std::string::npos && end > pos) {
                std::string v = trim_nulls(xml.substr(pos, end - pos));
                if (!v.empty()) res.xmp[k] = v;
            }
            continue;
        }
        std::string open = ":" + std::string(k) + ">";
        pos = xml.find(open);
        if (pos != std::string::npos) {
            pos += open.size();
            size_t end = xml.find('<', pos);
            if (end != std::string::npos && end > pos) {
                std::string v = trim_nulls(xml.substr(pos, end - pos));
                if (!v.empty()) res.xmp[k] = v;
            }
        }
    }
}

static MetaResult analyze_bytes(const std::vector<uint8_t>& b) {
    MetaResult res;
    res.size_bytes = b.size();
    const uint8_t* d = b.data();
    size_t n = b.size();

    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {
        res.format = "JPEG";
        size_t i = 2;
        while (i + 4 <= n) {
            if (d[i] != 0xFF) { i++; continue; }
            while (i < n && d[i] == 0xFF) i++;
            if (i >= n) break;
            uint8_t mk = d[i++];
            if (mk == 0xD9 || mk == 0xDA) break;
            if (i + 2 > n) break;
            uint16_t slen = rd16(d + i, false);
            if (slen < 2 || i + slen > n) break;
            const uint8_t* seg = d + i + 2;
            size_t sdata = slen - 2;
            if ((mk >= 0xC0 && mk <= 0xC3) || (mk >= 0xC5 && mk <= 0xC7) || (mk >= 0xC9 && mk <= 0xCB)) {
                if (sdata >= 5 && res.width == 0) {
                    res.height = rd16(seg + 1, false);
                    res.width = rd16(seg + 3, false);
                }
            } else if (mk == 0xE1) {
                if (sdata > 6 && std::memcmp(seg, "Exif\0\0", 6) == 0) {
                    parse_exif_block(seg, sdata, res);
                } else if (sdata > 29 && std::memcmp(seg, "http://ns.adobe.com/xap/1.0/\0", 29) == 0) {
                    parse_xmp_text(std::string(reinterpret_cast<const char*>(seg + 29), sdata - 29), res);
                }
            }
            i += slen;
        }
    } else if (n >= 24 && std::memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0) {
        res.format = "PNG";
        size_t i = 8;
        while (i + 12 <= n) {
            uint32_t clen = rd32(d + i, false);
            std::string ctype(reinterpret_cast<const char*>(d + i + 4), 4);
            if (i + 12 + clen > n) break;
            const uint8_t* cd = d + i + 8;
            if (ctype == "IHDR" && clen >= 8) {
                res.width = static_cast<int>(rd32(cd, false));
                res.height = static_cast<int>(rd32(cd + 4, false));
            } else if (ctype == "eXIf") {
                parse_exif_block(cd, clen, res);
            } else if (ctype == "tEXt") {
                const uint8_t* nul = static_cast<const uint8_t*>(std::memchr(cd, 0, clen));
                if (nul && nul > cd) {
                    std::string k(reinterpret_cast<const char*>(cd), static_cast<size_t>(nul - cd));
                    std::string v(reinterpret_cast<const char*>(nul + 1), clen - static_cast<size_t>(nul - cd) - 1);
                    if (k == "XML:com.adobe.xmp") parse_xmp_text(v, res);
                    else res.png_text[k] = trim_nulls(v);
                }
            } else if (ctype == "iTXt") {
                const uint8_t* nul = static_cast<const uint8_t*>(std::memchr(cd, 0, clen));
                if (nul && static_cast<size_t>(nul - cd) + 5 < clen) {
                    std::string k(reinterpret_cast<const char*>(cd), static_cast<size_t>(nul - cd));
                    uint8_t comp_flag = *(nul + 1);
                    if (comp_flag == 0) {
                        const uint8_t* p2 = nul + 3;
                        const uint8_t* end = cd + clen;
                        const uint8_t* n2 = static_cast<const uint8_t*>(std::memchr(p2, 0, static_cast<size_t>(end - p2)));
                        if (n2 && n2 + 1 < end) {
                            const uint8_t* n3 = static_cast<const uint8_t*>(std::memchr(n2 + 1, 0, static_cast<size_t>(end - n2 - 1)));
                            if (n3 && n3 + 1 < end) {
                                std::string v(reinterpret_cast<const char*>(n3 + 1), static_cast<size_t>(end - n3 - 1));
                                if (k == "XML:com.adobe.xmp") parse_xmp_text(v, res);
                                else res.png_text[k] = trim_nulls(v);
                            }
                        }
                    }
                }
            }
            i += 12 + clen;
        }
    } else if (n >= 16 && std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WEBP", 4) == 0) {
        res.format = "WEBP";
        size_t i = 12;
        while (i + 8 <= n) {
            std::string fourcc(reinterpret_cast<const char*>(d + i), 4);
            uint32_t clen = rd32(d + i + 4, true);
            if (i + 8 + clen > n) break;
            const uint8_t* cd = d + i + 8;
            if (fourcc == "VP8X" && clen >= 10) {
                res.width = 1 + (cd[4] | (cd[5] << 8) | (cd[6] << 16));
                res.height = 1 + (cd[7] | (cd[8] << 8) | (cd[9] << 16));
            } else if (fourcc == "VP8 " && clen >= 10 && res.width == 0) {
                res.width = rd16(cd + 6, true) & 0x3FFF;
                res.height = rd16(cd + 8, true) & 0x3FFF;
            } else if (fourcc == "VP8L" && clen >= 5 && res.width == 0) {
                uint32_t bits = rd32(cd + 1, true);
                res.width = 1 + static_cast<int>(bits & 0x3FFF);
                res.height = 1 + static_cast<int>((bits >> 14) & 0x3FFF);
            } else if (fourcc == "EXIF") {
                parse_exif_block(cd, clen, res);
            } else if (fourcc == "XMP ") {
                parse_xmp_text(std::string(reinterpret_cast<const char*>(cd), clen), res);
            }
            i += 8 + clen + (clen & 1);
        }
    } else if (n >= 10 && (std::memcmp(d, "GIF87a", 6) == 0 || std::memcmp(d, "GIF89a", 6) == 0)) {
        res.format = "GIF";
        res.width = rd16(d + 6, true);
        res.height = rd16(d + 8, true);
    } else if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
        res.format = "BMP";
        res.width = static_cast<int>(rd32(d + 18, true));
        res.height = std::abs(static_cast<int>(rd32(d + 22, true)));
    }
    return res;
}

static std::string fmt_size(size_t b, bool en) {
    char buf[32];
    if (b < 1024) { std::snprintf(buf, sizeof(buf), en ? "%zu B" : "%zu Б", b); return buf; }
    if (b < 1024 * 1024) { std::snprintf(buf, sizeof(buf), en ? "%.1f KB" : "%.1f КБ", double(b) / 1024.0); return buf; }
    std::snprintf(buf, sizeof(buf), en ? "%.2f MB" : "%.2f МБ", double(b) / (1024.0 * 1024.0));
    return buf;
}

static void cmd_photometa(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw_args = api->cmd_args ? to_lower_ascii(koto_utils::trim(api->cmd_args(ctx))) : "";
    bool as_json = (raw_args.find("-j") != std::string::npos || raw_args.find("--json") != std::string::npos);

    long long rmid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (rmid <= 0 || cid == 0) {
        reply_html(ctx, api, en
            ? "❌ <b>Reply to a photo or image file:</b> <code>.photometa [-j]</code>"
            : "❌ <b>Ответь на фото или файл-картинку:</b> <code>.photometa [-j]</code>");
        return;
    }

    reply_html(ctx, api, en ? "🔎 <b>Extracting image metadata...</b>" : "🔎 <b>Читаю метаданные изображения...</b>");

    std::string tmp = get_tmp_dir() + "/photometa_" + std::to_string(rmid) + ".bin";

    std::string dl_raw = koto::services::media_download(ctx, api, cid, static_cast<int>(rmid), tmp);
    std::string fpath;
    try {
        Json dj = Json::parse(dl_raw);
        if (!dj.value("ok", false)) {
            reply_html(ctx, api, (en ? "❌ <b>Download error:</b> <code>" : "❌ <b>Ошибка загрузки:</b> <code>") + esc(dj.value("error", "no_media")) + "</code>");
            return;
        }
        fpath = dj.value("path", tmp);
    } catch (...) {
        reply_html(ctx, api, en ? "❌ <b>Failed to download media.</b>" : "❌ <b>Не удалось скачать медиа.</b>");
        return;
    }

    std::ifstream ifs(fpath, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ifs.close();
    std::remove(fpath.c_str());

    if (bytes.empty()) {
        reply_html(ctx, api, en ? "❌ <b>Empty file.</b>" : "❌ <b>Пустой файл.</b>");
        return;
    }

    MetaResult m = analyze_bytes(bytes);
    int g = (m.width > 0 && m.height > 0) ? std::gcd(m.width, m.height) : 1;
    std::string aspect = (m.width > 0 && m.height > 0)
        ? (std::to_string(m.width / g) + ":" + std::to_string(m.height / g)) : "—";
    char mpbuf[32];
    std::snprintf(mpbuf, sizeof(mpbuf), en ? "%.2f MP" : "%.2f МП", (double(m.width) * double(m.height)) / 1000000.0);

    if (as_json) {
        Json out;
        out["format"] = m.format;
        out["width"] = m.width;
        out["height"] = m.height;
        out["aspect"] = aspect;
        out["size_bytes"] = m.size_bytes;
        out["exif"] = m.exif;
        out["png_text"] = m.png_text;
        out["xmp"] = m.xmp;
        if (m.has_gps) {
            out["gps"] = {{"lat", m.lat}, {"lon", m.lon}};
            if (m.has_alt) out["gps"]["alt"] = m.alt;
        }
        std::string dump = out.dump(2);
        if (dump.size() > 3800) dump = dump.substr(0, 3800) + "\n...";
        reply_html(ctx, api, "<pre>" + esc(dump) + "</pre>");
        return;
    }

    std::string fmt_disp = (!en && m.format == "Unknown") ? "Неизвестно" : m.format;
    std::string size_str = fmt_size(m.size_bytes, en);

    std::string rich = "<details open><summary><b>📷 PhotoMeta — " + esc(fmt_disp) + "</b></summary><table bordered>"
                       "<tr><th align=\"left\">" + std::string(en ? "Format" : "Формат") + "</th><td><code>" + esc(fmt_disp) + "</code></td></tr>"
                       "<tr><th align=\"left\">" + std::string(en ? "Resolution" : "Разрешение") + "</th><td><code>" +
                       std::to_string(m.width) + " × " + std::to_string(m.height) + " (" + mpbuf + ", " + aspect + ")</code></td></tr>"
                       "<tr><th align=\"left\">" + std::string(en ? "Size" : "Размер") + "</th><td><code>" + esc(size_str) + "</code></td></tr>"
                       "</table></details>";

    std::string fb = "📷 <b>PhotoMeta</b>\n"
                     "• " + std::string(en ? "Format" : "Формат") + ": <code>" + esc(fmt_disp) + "</code>\n"
                     "• " + std::string(en ? "Resolution" : "Разрешение") + ": <code>" + std::to_string(m.width) + " × " + std::to_string(m.height) +
                     " (" + mpbuf + ", " + aspect + ")</code>\n"
                     "• " + std::string(en ? "Size" : "Размер") + ": <code>" + esc(size_str) + "</code>\n";

    if (!m.exif.empty()) {
        rich += "<details open><summary><b>🎞 EXIF (" + std::to_string(m.exif.size()) + ")</b></summary><table bordered>";
        fb += "\n<b>🎞 EXIF:</b>\n";
        for (const auto& [k, v] : m.exif) {
            rich += "<tr><th align=\"left\">" + esc(k) + "</th><td><code>" + esc(v) + "</code></td></tr>";
            fb += "• " + esc(k) + ": <code>" + esc(v) + "</code>\n";
        }
        rich += "</table></details>";
    }

    if (m.has_gps) {
        char cbuf[64];
        std::snprintf(cbuf, sizeof(cbuf), "%.6f, %.6f", m.lat, m.lon);
        std::string gmaps = "https://maps.google.com/?q=" + std::string(cbuf);
        rich += "<details open><summary><b>📍 GPS</b></summary><table bordered>"
                "<tr><th align=\"left\">" + std::string(en ? "Coords" : "Координаты") + "</th><td><code>" + std::string(cbuf) + "</code></td></tr>";
        if (m.has_alt) {
            char abuf[32]; std::snprintf(abuf, sizeof(abuf), en ? "%.1f m" : "%.1f м", m.alt);
            rich += "<tr><th align=\"left\">" + std::string(en ? "Altitude" : "Высота") + "</th><td><code>" + std::string(abuf) + "</code></td></tr>";
        }
        rich += "</table><tg-button-row>"
                "<tg-button type=\"url\" url=\"" + esc(gmaps) + "\" style=\"primary\">🗺 Google Maps</tg-button>"
                "<tg-button type=\"copy_text\" text=\"" + std::string(cbuf) + "\">" + std::string(en ? "📋 Copy GPS" : "📋 Копировать GPS") + "</tg-button>"
                "</tg-button-row></details>";
        fb += "\n📍 <b>GPS:</b> <a href=\"" + esc(gmaps) + "\"><code>" + std::string(cbuf) + "</code></a>\n";
    }

    if (!m.png_text.empty()) {
        rich += "<details><summary><b>" + std::string(en ? "🧩 PNG Chunks (" : "🧩 PNG-чанки (") + std::to_string(m.png_text.size()) + ")</b></summary><table bordered>";
        fb += en ? "\n<b>🧩 PNG Chunks:</b>\n" : "\n<b>🧩 PNG-чанки:</b>\n";
        for (const auto& [k, v] : m.png_text) {
            rich += "<tr><th align=\"left\">" + esc(k) + "</th><td><code>" + esc(v) + "</code></td></tr>";
            fb += "• " + esc(k) + ": <code>" + esc(v) + "</code>\n";
        }
        rich += "</table></details>";
    }

    if (!m.xmp.empty()) {
        rich += "<details><summary><b>🏷 XMP (" + std::to_string(m.xmp.size()) + ")</b></summary><table bordered>";
        fb += "\n<b>🏷 XMP:</b>\n";
        for (const auto& [k, v] : m.xmp) {
            rich += "<tr><th align=\"left\">" + esc(k) + "</th><td><code>" + esc(v) + "</code></td></tr>";
            fb += "• " + esc(k) + ": <code>" + esc(v) + "</code>\n";
        }
        rich += "</table></details>";
    }

    if (m.exif.empty() && !m.has_gps && m.png_text.empty() && m.xmp.empty()) {
        std::string note = en
            ? "ℹ️ Telegram strips EXIF on compressed photos. Send as an uncompressed file to inspect full EXIF/GPS."
            : "ℹ️ Telegram удаляет EXIF у сжатых фото. Для полных EXIF/GPS отправь картинку как файл (без сжатия).";
        rich += "<p><i>" + note + "</i></p>";
        fb += "\n<i>" + note + "</i>";
    }

    send_rich_or_html(ctx, api, rich, fb);
}

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    static const koto_command CMDS[] = {
        {"photometa", &cmd_photometa, KOTO_LEVEL_TRUSTED, "[ru] Извлечь полные метаданные фото/файла (EXIF, GPS, PNG, XMP). [en] Extract full image metadata (EXIF, GPS, PNG, XMP).", "[-j]"},
    };
    static const koto_module MOD = {
        KOTO_MODULE_ABI, "photometa",
        "[ru] Извлечение метаданных фото и файлов (EXIF, GPS, PNG-чанки, XMP) с Rich-таблицами (by @pixelazer_modules). [en] Extract full image metadata (EXIF, GPS, PNG chunks, XMP) with Rich tables (by @pixelazer_modules).",
        "1.0.1", 121, 0,
        CMDS, 1,
        nullptr, 0, nullptr, nullptr, 0, nullptr
    };
    return &MOD;
}
