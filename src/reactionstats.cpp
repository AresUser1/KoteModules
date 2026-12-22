// reactionstats.cpp — Статистика реакций в чате с PNG-карточкой (C++ ABI 3).
// Портирован из @Scp079Modules ReactionStats (v1.4.0) в KoteLoader C++ ABI 3.
// Команда: .rstats [period] [-l limit] [-t] (24h/7d/30d/all, -l лимит, -t только текст)

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_tl_builders.hpp"
#include "koto_utils.hpp"
#include "font8x8.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>

using Json = nlohmann::json;

namespace {

static std::string trim_s(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string to_lower_s(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

static bool parse_period(const std::string& tok, long long& sec_out, std::string& label_out) {
    if (tok == "all" || tok == "все" || tok == "всё") {
        sec_out = 0; label_out = "all"; return true;
    }
    if (tok.size() < 2) return false;
    char u = (char)std::tolower((unsigned char)tok.back());
    std::string ns = tok.substr(0, tok.size() - 1);
    for (char c : ns) if (!std::isdigit((unsigned char)c)) return false;
    long long n = std::atoll(ns.c_str());
    if (n <= 0 || n > 10000) return false;
    long long mult = 0;
    if (u == 'h') mult = 3600LL;
    else if (u == 'd') mult = 86400LL;
    else if (u == 'w') mult = 7LL * 86400LL;
    else if (u == 'm') mult = 30LL * 86400LL;
    else return false;
    sec_out = n * mult;
    label_out = ns + std::string(1, u);
    return true;
}

static long long extract_peer_id(const Json& p) {
    if (!p.is_object()) return 0;
    std::string t = p.value("_", "");
    if (t == "peerUser") return p.value("user_id", 0LL);
    if (t == "peerChannel") return -1000000000000LL - p.value("channel_id", 0LL);
    if (t == "peerChat") return -p.value("chat_id", 0LL);
    return 0;
}

static std::string reaction_key(const Json& r) {
    if (!r.is_object()) return "?";
    std::string t = r.value("_", "");
    if (t == "reactionEmoji") return r.value("emoticon", "👍");
    if (t == "reactionCustomEmoji") return "✨#" + std::to_string(r.value("document_id", 0LL));
    if (t == "reactionPaid") return "⭐";
    return "?";
}

struct TopMsg {
    long long id = 0;
    int count = 0;
    long long author_id = 0;
    std::string preview;
    std::string top_emoji;
};

// ── Простой dark-theme PNG рендер карточки статистики ────────────────────────
static void put_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((v >> 24) & 0xFF); out.push_back((v >> 16) & 0xFF);
    out.push_back((v >> 8) & 0xFF);  out.push_back(v & 0xFF);
}
static void write_chunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    put_be32(out, (uint32_t)len);
    size_t st = out.size();
    out.insert(out.end(), type, type + 4);
    if (len && data) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + st, (uInt)(4 + len));
    put_be32(out, (uint32_t)crc);
}
static void fill_rect(std::vector<uint8_t>& img, int W, int H, int x0, int y0, int rw, int rh, uint8_t r, uint8_t g, uint8_t b) {
    int x1 = std::max(0, x0), y1 = std::max(0, y0);
    int x2 = std::min(W, x0 + rw), y2 = std::min(H, y0 + rh);
    for (int y = y1; y < y2; ++y) {
        for (int x = x1; x < x2; ++x) {
            size_t o = ((size_t)y * W + x) * 3;
            img[o] = r; img[o + 1] = g; img[o + 2] = b;
        }
    }
}
static void draw_txt(std::vector<uint8_t>& img, int W, int H, int x0, int y0, const std::string& s, uint8_t r, uint8_t g, uint8_t b, int sc) {
    int x = x0;
    for (unsigned char ch : s) {
        if (ch >= 128) { x += 6 * sc; continue; }
        for (int row = 0; row < 8; ++row) {
            unsigned char bits = (unsigned char)font8x8_basic[ch][row];
            for (int col = 0; col < 8; ++col) {
                if (!(bits & (1u << col))) continue;
                fill_rect(img, W, H, x + col * sc, y0 + row * sc, sc, sc, r, g, b);
            }
        }
        x += 8 * sc;
    }
}
static std::string to_ascii_label(const std::string& utf8) {
    // Простая транслитерация для PNG-карточки
    static const char* ru_lo[] = {"a","b","v","g","d","e","zh","z","i","y","k","l","m","n","o","p","r","s","t","u","f","kh","ts","ch","sh","sch","","y","","e","yu","ya"};
    std::string out;
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = (unsigned char)utf8[i];
        if (c < 128) { out.push_back(c >= 32 ? (char)c : ' '); i++; }
        else if (c == 0xD0 && i + 1 < utf8.size()) {
            unsigned char c2 = (unsigned char)utf8[i + 1];
            if (c2 >= 0x90 && c2 <= 0xAF) out += ru_lo[c2 - 0x90];
            else if (c2 >= 0xB0 && c2 <= 0xBF) out += ru_lo[c2 - 0xB0];
            else if (c2 == 0x81) out += "yo";
            i += 2;
        } else if (c == 0xD1 && i + 1 < utf8.size()) {
            unsigned char c2 = (unsigned char)utf8[i + 1];
            if (c2 >= 0x80 && c2 <= 0x8F) out += ru_lo[16 + (c2 - 0x80)];
            else if (c2 == 0x91) out += "yo";
            i += 2;
        } else { i++; }
    }
    if (out.size() > 22) out = out.substr(0, 21) + ".";
    return out;
}

static std::vector<uint8_t> render_card_png(const std::string& title, const std::string& period,
                                            int scanned, int reacted, int total_r,
                                            const std::vector<std::pair<std::string, int>>& top_recv) {
    constexpr int W = 800, H = 480;
    std::vector<uint8_t> img((size_t)W * H * 3);
    fill_rect(img, W, H, 0, 0, W, H, 15, 23, 42);        // slate-900 bg
    fill_rect(img, W, H, 24, 24, W - 48, 92, 30, 41, 59); // header card

    draw_txt(img, W, H, 42, 42, "REACTION STATS (" + period + ")", 248, 250, 252, 3);
    std::string sub = to_ascii_label(title) + "  |  Msgs: " + std::to_string(scanned) +
                      "  |  Reacted: " + std::to_string(reacted) + "  |  Total: " + std::to_string(total_r);
    draw_txt(img, W, H, 42, 82, sub, 148, 163, 184, 2);

    draw_txt(img, W, H, 36, 138, "TOP RECEIVERS", 125, 211, 252, 2);
    int max_v = top_recv.empty() ? 1 : std::max(1, top_recv[0].second);
    int rows = std::min((int)top_recv.size(), 7);
    for (int i = 0; i < rows; ++i) {
        int y = 172 + i * 40;
        fill_rect(img, W, H, 32, y, W - 64, 30, 30, 41, 59);
        int bw = (int)((double)(W - 340) * top_recv[i].second / max_v);
        uint8_t br = i == 0 ? 250 : (i == 1 ? 56 : 99);
        uint8_t bg = i == 0 ? 204 : (i == 1 ? 189 : 102);
        uint8_t bb = i == 0 ? 21  : (i == 1 ? 248 : 241);
        fill_rect(img, W, H, 260, y + 6, std::max(8, bw), 18, br, bg, bb);
        std::string nm = std::to_string(i + 1) + ". " + to_ascii_label(top_recv[i].first);
        if (nm.size() > 14) nm = nm.substr(0, 14);
        draw_txt(img, W, H, 42, y + 8, nm, 241, 245, 249, 2);
        draw_txt(img, W, H, W - 96, y + 8, std::to_string(top_recv[i].second), 248, 250, 252, 2);
    }

    std::vector<uint8_t> raw;
    raw.reserve((size_t)H * (1 + W * 3));
    for (int y = 0; y < H; ++y) {
        raw.push_back(0);
        const uint8_t* row = img.data() + (size_t)y * W * 3;
        raw.insert(raw.end(), row, row + W * 3);
    }
    uLongf zlen = compressBound((uLong)raw.size());
    std::vector<uint8_t> zbuf(zlen);
    if (compress2(zbuf.data(), &zlen, raw.data(), (uLong)raw.size(), 6) != Z_OK) return {};
    zbuf.resize(zlen);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, W); put_be32(ihdr, H);
    ihdr.push_back(8); ihdr.push_back(2); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    write_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    write_chunk(png, "IDAT", zbuf.data(), zbuf.size());
    write_chunk(png, "IEND", nullptr, 0);
    return png;
}

static void send_self(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

static void cmd_rstats(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    if (cid == 0) return;

    long long dur_sec = 7LL * 86400LL;
    std::string period_label = "7d";
    int scan_limit = 2000;
    bool text_only = false;

    std::string raw = api->cmd_args ? trim_s(api->cmd_args(ctx)) : "";
    std::istringstream iss(raw);
    std::string tok;
    while (iss >> tok) {
        std::string low = to_lower_s(tok);
        if (low == "-t" || low == "--text") {
            text_only = true;
        } else if ((low == "-l" || low == "--limit") && (iss >> tok)) {
            scan_limit = std::clamp(std::atoi(tok.c_str()), 50, 20000);
        } else {
            long long ds = 0; std::string pl;
            if (parse_period(low, ds, pl)) { dur_sec = ds; period_label = pl; }
        }
    }

    long long cutoff_ts = dur_sec > 0 ? ((long long)std::time(nullptr) - dur_sec) : 0;

    std::string period_disp = (!en && period_label == "all") ? "всё время" : period_label;

    api->c_reset(ctx);
    api->c_fmt(ctx, (std::string(en ? "📊 Scanning reactions (" : "📊 Сканирую реакции (") +
                     period_disp + (en ? ", limit " : ", лимит ") + std::to_string(scan_limit) + ")...").c_str(), KOTO_ENT_BOLD);
    send_self(ctx, api);

    std::string chat_title = en ? "Chat" : "Чат";
    std::string full_j = koto_utils::get_chat_full_json(api, ctx, cid);
    try {
        if (!full_j.empty() && full_j != "{}") {
            auto j = Json::parse(full_j);
            if (j.contains("title") && j["title"].is_string()) chat_title = j["title"].get<std::string>();
        }
    } catch (...) {}

    int scanned = 0, reacted_msgs = 0, total_reactions = 0;
    std::map<std::string, int> emojis;
    std::map<long long, int> receivers;
    std::map<long long, int> reactors;
    std::map<long long, std::string> names_map;
    std::vector<TopMsg> top_msgs;

    int offset_id = 0;
    bool reached_cutoff = false;
    while (scanned < scan_limit && !reached_cutoff) {
        int batch = std::min(100, scan_limit - scanned);
        Json res = koto::tl::invoke(ctx, api, "messages.getHistory", {
            {"peer", cid},
            {"offset_id", offset_id},
            {"offset_date", 0},
            {"add_offset", 0},
            {"limit", batch},
            {"max_id", 0},
            {"min_id", 0},
            {"hash", 0}
        });
        if (!res.value("ok", false) || !res.contains("result") || !res["result"].is_object()) break;
        const auto& rj = res["result"];

        // Кэшируем имена пользователей из users
        if (rj.contains("users") && rj["users"].is_array()) {
            for (const auto& u : rj["users"]) {
                if (!u.is_object()) continue;
                long long uid = u.value("id", 0LL);
                if (uid > 0 && !names_map.count(uid)) {
                    std::string fn = u.value("first_name", "");
                    std::string ln = u.value("last_name", "");
                    std::string nm = trim_s(fn + (ln.empty() ? "" : (" " + ln)));
                    if (nm.empty()) nm = u.value("username", "ID " + std::to_string(uid));
                    names_map[uid] = nm;
                }
            }
        }

        if (!rj.contains("messages") || !rj["messages"].is_array() || rj["messages"].empty()) break;
        const auto& msgs = rj["messages"];
        int in_chunk = 0;
        long long min_id = 0;

        for (const auto& m : msgs) {
            if (!m.is_object()) continue;
            long long mid = m.value("id", 0LL);
            long long mdate = m.value("date", 0LL);
            if (cutoff_ts > 0 && mdate > 0 && mdate < cutoff_ts) {
                reached_cutoff = true;
                break;
            }
            if (mid <= 0) continue;
            if (min_id == 0 || mid < min_id) min_id = mid;
            in_chunk++;
            scanned++;

            if (!m.contains("reactions") || !m["reactions"].is_object()) continue;
            const auto& rx = m["reactions"];
            if (!rx.contains("results") || !rx["results"].is_array() || rx["results"].empty()) continue;

            int msg_r_sum = 0;
            std::string best_em;
            int best_em_cnt = 0;
            for (const auto& rc : rx["results"]) {
                if (!rc.is_object()) continue;
                int c = rc.value("count", 0);
                if (c <= 0) continue;
                std::string ek = reaction_key(rc.value("reaction", Json::object()));
                emojis[ek] += c;
                msg_r_sum += c;
                if (c > best_em_cnt) { best_em_cnt = c; best_em = ek; }
            }
            if (msg_r_sum <= 0) continue;

            reacted_msgs++;
            total_reactions += msg_r_sum;

            long long author = m.contains("from_id") ? extract_peer_id(m["from_id"]) : 0;
            if (author > 0) receivers[author] += msg_r_sum;

            if (rx.contains("recent_reactions") && rx["recent_reactions"].is_array()) {
                for (const auto& rr : rx["recent_reactions"]) {
                    if (!rr.is_object() || !rr.contains("peer_id")) continue;
                    long long ruid = extract_peer_id(rr["peer_id"]);
                    if (ruid > 0) reactors[ruid]++;
                }
            }

            std::string prev = trim_s(m.value("message", ""));
            if (prev.empty()) prev = en ? "[media]" : "[медиа]";
            if (prev.size() > 42) prev = prev.substr(0, 40) + "…";
            top_msgs.push_back({mid, msg_r_sum, author, prev, best_em});
        }

        if (reached_cutoff || in_chunk == 0 || min_id == 0 || min_id == offset_id || in_chunk < batch) break;
        offset_id = (int)min_id;
    }

    if (total_reactions == 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, (std::string(en ? "ℹ️ No reactions found in " : "ℹ️ Реакций не найдено за период ") +
                         period_disp + " (" + std::to_string(scanned) + (en ? " msgs scanned)." : " сообщ.).")).c_str(), KOTO_ENT_BOLD);
        send_self(ctx, api);
        return;
    }

    auto get_nm = [&](long long uid) -> std::string {
        auto it = names_map.find(uid);
        if (it != names_map.end() && !it->second.empty()) return it->second;
        std::string n = koto_utils::get_user_name(api, ctx, uid);
        return n.empty() ? ("ID " + std::to_string(uid)) : n;
    };

    std::vector<std::pair<std::string, int>> top_em(emojis.begin(), emojis.end());
    std::sort(top_em.begin(), top_em.end(), [](auto& a, auto& b) { return a.second > b.second; });

    std::vector<std::pair<long long, int>> top_recv_id(receivers.begin(), receivers.end());
    std::sort(top_recv_id.begin(), top_recv_id.end(), [](auto& a, auto& b) { return a.second > b.second; });

    std::vector<std::pair<long long, int>> top_react_id(reactors.begin(), reactors.end());
    std::sort(top_react_id.begin(), top_react_id.end(), [](auto& a, auto& b) { return a.second > b.second; });

    std::sort(top_msgs.begin(), top_msgs.end(), [](const TopMsg& a, const TopMsg& b) { return a.count > b.count; });

    std::vector<std::pair<std::string, int>> card_recv;
    for (size_t i = 0; i < std::min<size_t>(top_recv_id.size(), 7); ++i) {
        card_recv.push_back({get_nm(top_recv_id[i].first), top_recv_id[i].second});
    }

    // Составляем текстовый отчёт
    api->c_reset(ctx);
    api->c_fmt(ctx, ("📊 " + std::string(en ? "ReactionStats: " : "Статистика реакций: ") +
                     chat_title + " (" + period_disp + ")\n\n").c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "• Scanned: " : "• Проверено сообщений: ");
    api->c_fmt(ctx, std::to_string(scanned).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? " | With reactions: " : " | С реакциями: ");
    api->c_fmt(ctx, std::to_string(reacted_msgs).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n• Total reactions: " : "\n• Всего реакций: ");
    api->c_fmt(ctx, (std::to_string(total_reactions) + "\n").c_str(), KOTO_ENT_CODE);

    if (!top_em.empty()) {
        api->c_fmt(ctx, en ? "\n🔥 Top reactions:\n" : "\n🔥 Топ реакций:\n", KOTO_ENT_BOLD);
        for (size_t i = 0; i < std::min<size_t>(top_em.size(), 8); ++i) {
            if (i > 0) api->c_text(ctx, "  ");
            api->c_text(ctx, (top_em[i].first + " ").c_str());
            api->c_fmt(ctx, std::to_string(top_em[i].second).c_str(), KOTO_ENT_CODE);
        }
        api->c_text(ctx, "\n");
    }

    if (!top_recv_id.empty()) {
        api->c_fmt(ctx, en ? "\n🏆 Top receivers:\n" : "\n🏆 Больше всего получили:\n", KOTO_ENT_BOLD);
        for (size_t i = 0; i < std::min<size_t>(top_recv_id.size(), 5); ++i) {
            api->c_text(ctx, (std::to_string(i + 1) + ". ").c_str());
            std::string url = "tg://user?id=" + std::to_string(top_recv_id[i].first);
            api->c_url(ctx, get_nm(top_recv_id[i].first).c_str(), url.c_str());
            api->c_text(ctx, " — ");
            api->c_fmt(ctx, (std::to_string(top_recv_id[i].second) + "\n").c_str(), KOTO_ENT_CODE);
        }
    }

    if (!top_react_id.empty()) {
        api->c_fmt(ctx, en ? "\n❤️ Top reactors:\n" : "\n❤️ Активные реакторы:\n", KOTO_ENT_BOLD);
        for (size_t i = 0; i < std::min<size_t>(top_react_id.size(), 5); ++i) {
            api->c_text(ctx, (std::to_string(i + 1) + ". ").c_str());
            std::string url = "tg://user?id=" + std::to_string(top_react_id[i].first);
            api->c_url(ctx, get_nm(top_react_id[i].first).c_str(), url.c_str());
            api->c_text(ctx, " — ");
            api->c_fmt(ctx, (std::to_string(top_react_id[i].second) + "\n").c_str(), KOTO_ENT_CODE);
        }
    }

    if (!top_msgs.empty()) {
        api->c_fmt(ctx, en ? "\n💬 Top messages:\n" : "\n💬 Топ сообщений:\n", KOTO_ENT_BOLD);
        long long bare_cid = cid <= -1000000000000LL ? (-cid - 1000000000000LL) : 0;
        for (size_t i = 0; i < std::min<size_t>(top_msgs.size(), 3); ++i) {
            const auto& tm = top_msgs[i];
            api->c_text(ctx, (std::to_string(i + 1) + ". " + tm.top_emoji + " ").c_str());
            api->c_fmt(ctx, std::to_string(tm.count).c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, " — ");
            if (bare_cid > 0) {
                std::string murl = "https://t.me/c/" + std::to_string(bare_cid) + "/" + std::to_string(tm.id);
                api->c_url(ctx, tm.preview.c_str(), murl.c_str());
            } else {
                api->c_text(ctx, tm.preview.c_str());
            }
            api->c_text(ctx, "\n");
        }
    }

    if (!text_only && api->c_send_bytes) {
        auto png = render_card_png(chat_title, period_label, scanned, reacted_msgs, total_reactions, card_recv);
        if (!png.empty()) {
            if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) api->delete_msg(ctx);
            api->c_send_bytes(ctx, cid, "rstats.png", png.data(), (int)png.size(), KOTO_SEND_AS_PHOTO);
            return;
        }
    }
    send_self(ctx, api);
}

static const koto_command COMMANDS[] = {
    {"rstats", &cmd_rstats, KOTO_LEVEL_TRUSTED, "[ru] Статистика реакций в чате (24h/7d/30d/all, -l лимит, -t только текст). [en] Chat reaction stats (24h/7d/30d/all, -l limit, -t text only).", "[period] [-l limit] [-t]"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "reactionstats",
    "[ru] Статистика реакций в чате: топ эмодзи, получатели, реакторы, лучшие сообщения и PNG-карточка (by @Scp079Modules). [en] Chat reaction statistics: top emojis, receivers, reactors, best messages, and PNG summary card (by @Scp079Modules).",
    "1.4.1",
    121,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0,
    nullptr,
    nullptr, 0,
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/dist/android-arm64-v8a/reactionstats.so"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
