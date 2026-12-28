// firstcomment.cpp
// Нативный C++20 ABI 3 порт модуля FirstComment (@ReMMods / @KaguraReMM / @remiuc) для KoteLoader.
// Автоматически оставляет первый комментарий под новыми постами в выбранных каналах.
// Без принудительных подписок. 100% RU / EN локализация.

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace {

std::mutex g_mu;
std::deque<std::string> g_seen_keys; // "chat_id:msg_id" и "grp:grouped_id"

std::mt19937_64& rng() {
    static thread_local std::mt19937_64 r{
        static_cast<uint64_t>(std::time(nullptr)) ^ 0xA5A55A5A9E3779B9ULL ^ reinterpret_cast<uintptr_t>(&r)
    };
    return r;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string bare_id(long long cid) {
    if (cid < 0) {
        std::string s = std::to_string(cid);
        if (s.rfind("-100", 0) == 0 && s.size() > 4) return s.substr(4);
        return s.substr(1);
    }
    return std::to_string(cid);
}

long long marked_channel_id(long long cid) {
    std::string b = bare_id(cid);
    return std::stoll("-100" + b);
}

std::string fmt_time(long long ts, bool en) {
    if (ts <= 0) return en ? "never" : "ещё не отправлялось";
    std::time_t t = static_cast<std::time_t>(ts);
    std::tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char out[32];
    std::snprintf(out, sizeof(out), "%02d.%02d.%04d %02d:%02d:%02d",
                  tm_buf.tm_mday, tm_buf.tm_mon + 1, tm_buf.tm_year + 1900,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return out;
}

std::string db_get_str(koto_ctx* ctx, const koto_api* api, const char* key) {
    std::vector<char> buf(65536, 0);
    int n = api->db_get(ctx, key, buf.data(), (int)buf.size() - 1);
    if (n <= 0) return "";
    if (n >= (int)buf.size()) n = (int)buf.size() - 1;
    buf[(size_t)n] = '\0';
    return std::string(buf.data(), (size_t)n);
}

json db_get_json(koto_ctx* ctx, const koto_api* api, const char* key, const json& def) {
    std::string raw = db_get_str(ctx, api, key);
    if (raw.empty()) return def;
    auto j = json::parse(raw, nullptr, false);
    if (j.is_discarded() || j.type() != def.type()) return def;
    return j;
}

void db_set_json(koto_ctx* ctx, const koto_api* api, const char* key, const json& val) {
    api->db_set(ctx, key, val.dump().c_str());
}

json host_call(koto_ctx* ctx, const koto_api* api, const char* method, const json& req) {
    if (!api || !api->host_call_json) return json::object();
    std::vector<char> buf(65536, 0);
    int n = api->host_call_json(ctx, method, req.dump().c_str(), buf.data(), (int)buf.size() - 1);
    if (n <= 0) return json::object();
    if (n >= (int)buf.size()) n = (int)buf.size() - 1;
    buf[(size_t)n] = '\0';
    auto j = json::parse(buf.data(), nullptr, false);
    return j.is_object() ? j : json::object();
}

void reply_or_edit(koto_ctx* ctx, const koto_api* api, int flags = KOTO_NO_LINK_PREVIEW) {
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, flags);
    else if (api->c_reply) api->c_reply(ctx, flags);
    else api->c_edit(ctx, flags);
}

// ── UTF-8 <-> UTF-16 утилиты для точного сохранения премиум-эмодзи из команды ─
std::vector<uint16_t> utf8_to_u16(const std::string& s) {
    std::vector<uint16_t> out;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F); i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) | ((unsigned char)s[i + 2] & 0x3F); i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) |
                 (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F); i += 4;
        } else { i += 1; continue; }
        if (cp <= 0xFFFF) out.push_back((uint16_t)cp);
        else {
            cp -= 0x10000;
            out.push_back((uint16_t)(0xD800 + (cp >> 10)));
            out.push_back((uint16_t)(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

std::string u16_to_utf8(const std::vector<uint16_t>& u, size_t pos, size_t len) {
    std::string out;
    size_t end = std::min(u.size(), pos + len);
    for (size_t i = pos; i < end;) {
        uint32_t cp = u[i++];
        if (cp >= 0xD800 && cp <= 0xDBFF && i < end && u[i] >= 0xDC00 && u[i] <= 0xDFFF) {
            cp = 0x10000 + (((cp - 0xD800) << 10) | (u[i++] - 0xDC00));
        }
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::string html_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o.push_back(c);
    }
    return o;
}

// Извлечь аргумент после skip_tokens пробельных токенов с сохранением <tg-emoji emoji-id="...">...</tg-emoji>
std::string extract_arg_with_emoji(koto_ctx* ctx, const koto_api* api, int skip_extra_tokens) {
    const char* raw_c = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw_c || !*raw_c) {
        const char* a = api->cmd_args ? api->cmd_args(ctx) : nullptr;
        return a ? trim(a) : "";
    }
    std::string raw(raw_c);
    // Пропускаем саму команду (токен 0) + skip_extra_tokens
    size_t pos = 0;
    int tokens_to_skip = 1 + skip_extra_tokens;
    for (int t = 0; t < tokens_to_skip; ++t) {
        while (pos < raw.size() && (raw[pos] == ' ' || raw[pos] == '\t' || raw[pos] == '\n' || raw[pos] == '\r')) ++pos;
        while (pos < raw.size() && raw[pos] != ' ' && raw[pos] != '\t' && raw[pos] != '\n' && raw[pos] != '\r') ++pos;
    }
    while (pos < raw.size() && (raw[pos] == ' ' || raw[pos] == '\t' || raw[pos] == '\n' || raw[pos] == '\r')) ++pos;
    if (pos >= raw.size()) return "";

    std::string arg = raw.substr(pos);
    while (!arg.empty() && (arg.back() == ' ' || arg.back() == '\t' || arg.back() == '\n' || arg.back() == '\r')) arg.pop_back();
    if (arg.empty()) return "";

    if (!api->msg_entity_count || !api->msg_entity) return arg;
    int ecnt = api->msg_entity_count(ctx);
    if (ecnt <= 0) return arg;

    auto prefix_u16 = utf8_to_u16(raw.substr(0, pos));
    auto arg_u16 = utf8_to_u16(arg);
    int base_off = (int)prefix_u16.size();
    int end_off = base_off + (int)arg_u16.size();

    struct CE { int s, e; long long doc_id; };
    std::vector<CE> ces;
    for (int i = 0; i < ecnt; ++i) {
        int type = 0, off = 0, len = 0;
        long long doc_id = 0;
        char ubuf[16] = {0};
        if (api->msg_entity(ctx, i, &type, &off, &len, &doc_id, ubuf, sizeof(ubuf) - 1)) {
            if (type == KOTO_ENT_CUSTOM_EMOJI && doc_id != 0 && off >= base_off && off + len <= end_off) {
                ces.push_back({off - base_off, off - base_off + len, doc_id});
            }
        }
    }
    if (ces.empty()) return arg;
    std::sort(ces.begin(), ces.end(), [](const CE& a, const CE& b) { return a.s < b.s; });

    std::string res;
    int cur = 0;
    for (const auto& ce : ces) {
        if (ce.s < cur) continue;
        res += u16_to_utf8(arg_u16, (size_t)cur, (size_t)(ce.s - cur));
        std::string ch = u16_to_utf8(arg_u16, (size_t)ce.s, (size_t)(ce.e - ce.s));
        if (ch.empty()) ch = "✨";
        res += "<tg-emoji emoji-id=\"" + std::to_string(ce.doc_id) + "\">" + ch + "</tg-emoji>";
        cur = ce.e;
    }
    if (cur < (int)arg_u16.size()) res += u16_to_utf8(arg_u16, (size_t)cur, arg_u16.size() - (size_t)cur);
    return res;
}

// Отрендерить текст с <tg-emoji emoji-id="...">...</tg-emoji> в композер KoteLoader
void c_append_with_emoji(koto_ctx* ctx, const koto_api* api, const std::string& text) {
    size_t pos = 0;
    const std::string open_tag = "<tg-emoji emoji-id=\"";
    const std::string close_tag = "</tg-emoji>";
    while (pos < text.size()) {
        size_t p = text.find(open_tag, pos);
        if (p == std::string::npos) {
            api->c_text(ctx, text.substr(pos).c_str());
            break;
        }
        if (p > pos) api->c_text(ctx, text.substr(pos, p - pos).c_str());
        size_t id_s = p + open_tag.size();
        size_t id_e = text.find('"', id_s);
        size_t gt = (id_e != std::string::npos) ? text.find('>', id_e) : std::string::npos;
        size_t cl = (gt != std::string::npos) ? text.find(close_tag, gt) : std::string::npos;
        if (id_e == std::string::npos || gt == std::string::npos || cl == std::string::npos) {
            api->c_text(ctx, text.substr(p).c_str());
            break;
        }
        long long doc_id = std::strtoll(text.substr(id_s, id_e - id_s).c_str(), nullptr, 10);
        std::string inner = text.substr(gt + 1, cl - (gt + 1));
        if (inner.empty()) inner = "✨";
        if (doc_id != 0 && api->c_emoji) api->c_emoji(ctx, inner.c_str(), doc_id);
        else api->c_text(ctx, inner.c_str());
        pos = cl + close_tag.size();
    }
}

// Сконвертировать текст с <tg-emoji> в безопасный HTML для telegram.messages.send.v1
std::string to_safe_tg_html(const std::string& text) {
    std::string out;
    size_t pos = 0;
    const std::string open_tag = "<tg-emoji emoji-id=\"";
    const std::string close_tag = "</tg-emoji>";
    while (pos < text.size()) {
        size_t p = text.find(open_tag, pos);
        if (p == std::string::npos) { out += html_escape(text.substr(pos)); break; }
        if (p > pos) out += html_escape(text.substr(pos, p - pos));
        size_t id_s = p + open_tag.size();
        size_t id_e = text.find('"', id_s);
        size_t gt = (id_e != std::string::npos) ? text.find('>', id_e) : std::string::npos;
        size_t cl = (gt != std::string::npos) ? text.find(close_tag, gt) : std::string::npos;
        if (id_e == std::string::npos || gt == std::string::npos || cl == std::string::npos) {
            out += html_escape(text.substr(p)); break;
        }
        std::string id_str = text.substr(id_s, id_e - id_s);
        std::string inner = html_escape(text.substr(gt + 1, cl - (gt + 1)));
        if (inner.empty()) inner = "✨";
        out += "<tg-emoji emoji-id=\"" + id_str + "\">" + inner + "</tg-emoji>";
        pos = cl + close_tag.size();
    }
    return out;
}

// ── Хранилище состояния FirstComment ─────────────────────────────────────────
bool is_active(koto_ctx* ctx, const koto_api* api) {
    return api->db_get_int(ctx, "fc_active", 1) != 0;
}

double get_delay(koto_ctx* ctx, const koto_api* api) {
    char buf[64] = {0};
    if (api->cfg_get && api->cfg_get(ctx, "delay", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        double v = std::atof(buf);
        if (std::isfinite(v) && v >= 0.0 && v <= 60.0) return v;
    }
    std::string ds = db_get_str(ctx, api, "fc_delay");
    if (!ds.empty()) {
        double v = std::atof(ds.c_str());
        if (std::isfinite(v) && v >= 0.0 && v <= 60.0) return v;
    }
    return 0.0;
}

json get_global_texts(koto_ctx* ctx, const koto_api* api) {
    std::string raw = db_get_str(ctx, api, "fc_texts");
    if (raw.empty()) {
        // Дефолтный пул как в оригинале
        return json::array({"Первый! 🚀", "Топ пост 🔥", "Интересно 💎"});
    }
    auto j = json::parse(raw, nullptr, false);
    return j.is_array() ? j : json::array();
}

json get_channels(koto_ctx* ctx, const koto_api* api) {
    return db_get_json(ctx, api, "fc_channels", json::array());
}

json get_channel_texts(koto_ctx* ctx, const koto_api* api) {
    return db_get_json(ctx, api, "fc_ch_texts", json::object());
}

json get_channel_meta(koto_ctx* ctx, const koto_api* api) {
    return db_get_json(ctx, api, "fc_ch_meta", json::object());
}

json get_last_sent(koto_ctx* ctx, const koto_api* api) {
    return db_get_json(ctx, api, "fc_last_sent", json::object());
}

bool has_channel(const json& channels, long long cid) {
    std::string target = bare_id(cid);
    for (const auto& v : channels) {
        if (v.is_number_integer() && bare_id(v.get<long long>()) == target) return true;
    }
    return false;
}

std::string channel_display_str(const json& meta_map, long long cid) {
    std::string k = std::to_string(marked_channel_id(cid));
    if (meta_map.contains(k) && meta_map[k].is_object()) {
        std::string title = meta_map[k].value("title", std::string{});
        std::string uname = meta_map[k].value("username", std::string{});
        if (!title.empty() && !uname.empty()) return title + " (@" + uname + ")";
        if (!uname.empty()) return "@" + uname;
        if (!title.empty()) return title;
    }
    return std::to_string(cid);
}

std::string channel_btn_label(const json& meta_map, long long cid) {
    std::string k = std::to_string(marked_channel_id(cid));
    std::string lbl;
    if (meta_map.contains(k) && meta_map[k].is_object()) {
        std::string uname = meta_map[k].value("username", std::string{});
        std::string title = meta_map[k].value("title", std::string{});
        if (!uname.empty()) lbl = "@" + uname;
        else if (!title.empty()) lbl = title;
    }
    if (lbl.empty()) lbl = std::to_string(cid);
    if (lbl.size() > 28) lbl = lbl.substr(0, 26) + "...";
    return "🗑 " + lbl;
}

bool resolve_channel_arg(koto_ctx* ctx, const koto_api* api, const std::string& raw,
                         long long& out_cid, std::string& out_title, std::string& out_uname, bool allow_raw_int) {
    std::string s = trim(raw);
    if (s.empty()) return false;

    // Сначала пробуем нативный telegram.peer.resolve.v1
    json r = host_call(ctx, api, "telegram.peer.resolve.v1", {{"target", s}});
    if (r.value("ok", false)) {
        std::string ptype = r.value("type", std::string{});
        long long id = r.value("id", 0LL);
        if (id != 0) {
            if (ptype == "channel" || id < -1000000000000LL) {
                out_cid = marked_channel_id(id);
                out_title = r.value("title", std::string{});
                out_uname = r.value("username", std::string{});
                return true;
            }
            if (!allow_raw_int) return false;
        }
    }

    // Фолбэк для числового ID (-100... или bare)
    bool all_digits = true;
    size_t st = (s[0] == '-') ? 1 : 0;
    if (st >= s.size()) all_digits = false;
    for (size_t i = st; i < s.size(); ++i) if (s[i] < '0' || s[i] > '9') { all_digits = false; break; }
    if (all_digits) {
        long long v = std::strtoll(s.c_str(), nullptr, 10);
        if (v != 0) {
            out_cid = marked_channel_id(v);
            if (api->chat_full_json) {
                std::vector<char> cbuf(8192, 0);
                int cn = api->chat_full_json(ctx, out_cid, cbuf.data(), (int)cbuf.size() - 1);
                if (cn > 0) {
                    auto cj = json::parse(cbuf.data(), nullptr, false);
                    if (cj.is_object()) {
                        out_title = cj.value("title", std::string{});
                        out_uname = cj.value("username", std::string{});
                    }
                }
            }
            return true;
        }
    }

    // Фолбэк api->resolve(@username)
    if (api->resolve) {
        std::string u = s;
        if (u[0] == '@') u.erase(u.begin());
        long long id = api->resolve(ctx, u.c_str());
        if (id != 0) {
            out_cid = marked_channel_id(id);
            out_uname = u;
            return true;
        }
    }
    return false;
}

bool remove_channel_data(koto_ctx* ctx, const koto_api* api, long long cid) {
    std::string target = bare_id(cid);
    json chs = get_channels(ctx, api);
    json next = json::array();
    bool removed = false;
    for (const auto& v : chs) {
        if (v.is_number_integer() && bare_id(v.get<long long>()) == target) removed = true;
        else next.push_back(v);
    }
    if (!removed) return false;
    db_set_json(ctx, api, "fc_channels", next);

    auto purge = [&](const char* key) {
        json m = db_get_json(ctx, api, key, json::object());
        std::vector<std::string> del;
        for (auto it = m.begin(); it != m.end(); ++it) {
            if (it.key() == "_global") continue;
            long long kcid = std::strtoll(it.key().c_str(), nullptr, 10);
            if (kcid != 0 && bare_id(kcid) == target) del.push_back(it.key());
        }
        for (const auto& k : del) m.erase(k);
        db_set_json(ctx, api, key, m);
    };
    purge("fc_ch_texts");
    purge("fc_ch_meta");
    purge("fc_last_sent");
    return true;
}

// ── Команды ──────────────────────────────────────────────────────────────────
void cmd_fchelp(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);
    if (en) {
        api->c_markdown(ctx,
            "🚀 **FirstComment Guide**\n\n"
            "📌 **Channels:**\n"
            "• `.fcadd @chan / id` — add channel\n"
            "• `.fcdel` — inline channel removal panel\n"
            "• `.fcdel @chan / id` — remove channel & its texts\n"
            "• `.fclist` — full summary (channels, texts, last comment)\n"
            "• `.fctoggle` — toggle auto-comments on/off\n\n"
            "✏️ **Texts (supports Premium Emoji):**\n"
            "• `.fctext <text>` — replace global text pool\n"
            "• `.fcaddtext <text>` — add text to global pool\n"
            "• `.fccleartexts` — clear global texts\n"
            "• `.fcchaddtext @chan <text>` — add custom text for channel\n"
            "• `.fcchcleartexts @chan` — clear channel custom texts\n"
            "• `.fcclearalltexts` — clear all texts\n\n"
            "⚙️ **Settings:**\n"
            "• `.fcdelay <0-60>` — delay before commenting (sec)"
        );
    } else {
        api->c_markdown(ctx,
            "🚀 **Инструкция FirstComment**\n\n"
            "📌 **Каналы:**\n"
            "• `.fcadd @chan / id` — добавить канал\n"
            "• `.fcdel` — инлайн-панель удаления каналов\n"
            "• `.fcdel @chan / id` — сразу удалить канал и его тексты\n"
            "• `.fclist` — полная сводка: каналы, тексты, последняя отправка\n"
            "• `.fctoggle` — вкл/выкл автокомментарии\n\n"
            "✏️ **Тексты (поддерживаются Премиум-эмодзи):**\n"
            "• `.fctext <текст>` — заменить общий пул на один текст\n"
            "• `.fcaddtext <текст>` — добавить текст в общий пул\n"
            "• `.fccleartexts` — очистить общие тексты\n"
            "• `.fcchaddtext @chan <текст>` — добавить личный текст каналу\n"
            "• `.fcchcleartexts @chan` — очистить личные тексты канала\n"
            "• `.fcclearalltexts` — очистить вообще все тексты\n\n"
            "⚙️ **Настройки:**\n"
            "• `.fcdelay <0-60>` — задержка перед отправкой (сек)"
        );
    }
    reply_or_edit(ctx, api);
}

void cmd_fctoggle(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    bool next = !is_active(ctx, api);
    api->db_set_int(ctx, "fc_active", next ? 1 : 0);
    api->c_reset(ctx);
    api->c_fmt(ctx,
               next ? (en ? "✅ Auto-comments enabled." : "✅ Автокомментарии включены.")
                    : (en ? "🔇 Auto-comments disabled." : "🔇 Автокомментарии выключены."),
               KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

void cmd_fcadd(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string args = trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    api->c_reset(ctx);
    if (args.empty()) {
        api->c_fmt(ctx, en ? "💡 Provide a channel @username or ID." : "💡 Укажи @username или ID канала.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    long long cid = 0;
    std::string title, uname;
    if (!resolve_channel_arg(ctx, api, args, cid, title, uname, false)) {
        api->c_fmt(ctx, en ? "⚠️ Specified chat is not a channel or not found." : "⚠️ Указанный чат не является каналом или не найден.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    json meta = get_channel_meta(ctx, api);
    if (!title.empty() || !uname.empty()) {
        meta[std::to_string(cid)] = {{"title", title}, {"username", uname}};
        db_set_json(ctx, api, "fc_ch_meta", meta);
    }
    std::string lbl = channel_display_str(meta, cid);
    json chs = get_channels(ctx, api);
    if (has_channel(chs, cid)) {
        api->c_fmt(ctx, (en ? "⚠️ Channel " + lbl + " is already in the list." : "⚠️ Канал " + lbl + " уже в списке.").c_str(), KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    chs.push_back(cid);
    db_set_json(ctx, api, "fc_channels", chs);
    api->c_fmt(ctx, (en ? "✅ Channel " + lbl + " added." : "✅ Канал " + lbl + " добавлен.").c_str(), KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

void render_del_panel(koto_ctx* ctx, const koto_api* api, const std::string& prefix_msg) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    json chs = get_channels(ctx, api);
    json meta = get_channel_meta(ctx, api);
    api->c_reset(ctx);
    if (!prefix_msg.empty()) {
        api->c_fmt(ctx, (prefix_msg + "\n\n").c_str(), KOTO_ENT_BOLD);
    }
    if (chs.empty()) {
        api->c_fmt(ctx, en ? "📦 Channel list is empty." : "📦 Список каналов пуст.", KOTO_ENT_BOLD);
        return;
    }
    api->c_fmt(ctx, en ? "🚫 Select a channel to remove" : "🚫 Выбери канал для удаления", KOTO_ENT_BOLD);
    api->c_text(ctx, "\n");
    api->c_fmt(ctx, en ? "Custom texts for that channel will also be cleared." : "Вместе с каналом очистятся и его личные тексты.", KOTO_ENT_ITALIC);
    for (const auto& v : chs) {
        if (!v.is_number_integer()) continue;
        long long cid = v.get<long long>();
        std::string lbl = channel_btn_label(meta, cid);
        std::string cbd = "fc_del:" + std::to_string(cid);
        api->c_button(ctx, lbl.c_str(), cbd.c_str(), 1);
    }
    api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", "fc_close", 1);
}

void cmd_fcdel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string args = trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    if (args.empty()) {
        render_del_panel(ctx, api, "");
        reply_or_edit(ctx, api);
        return;
    }
    long long cid = 0;
    std::string t, u;
    if (!resolve_channel_arg(ctx, api, args, cid, t, u, true)) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "⚠️ Channel not found in the list." : "⚠️ Канал не найден в списке.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    json meta = get_channel_meta(ctx, api);
    std::string lbl = channel_display_str(meta, cid);
    api->c_reset(ctx);
    if (!remove_channel_data(ctx, api, cid)) {
        api->c_fmt(ctx, en ? "⚠️ Channel not found in the list." : "⚠️ Канал не найден в списке.", KOTO_ENT_BOLD);
    } else {
        api->c_fmt(ctx, (en ? "🚫 Channel " + lbl + " and its custom texts removed." : "🚫 Канал " + lbl + " и его личные тексты удалены.").c_str(), KOTO_ENT_BOLD);
    }
    reply_or_edit(ctx, api);
}

void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw || !*raw) return;
    std::string data(raw);
    bool en = koto_is_lang_en(ctx, api) != 0;

    if (data == "fc_close") {
        if (api->cb_answer) api->cb_answer(ctx, en ? "Closed" : "Закрыто", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }
    if (data.rfind("fc_del:", 0) == 0) {
        long long cid = std::strtoll(data.substr(7).c_str(), nullptr, 10);
        json meta = get_channel_meta(ctx, api);
        std::string lbl = channel_display_str(meta, cid);
        remove_channel_data(ctx, api, cid);
        if (api->cb_answer) api->cb_answer(ctx, en ? "Removed" : "Удалено", 0);
        render_del_panel(ctx, api, en ? ("🚫 Channel " + lbl + " removed.") : ("🚫 Канал " + lbl + " и его тексты удалены."));
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    }
}

void cmd_fclist(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    bool act = is_active(ctx, api);
    double del = get_delay(ctx, api);
    json texts = get_global_texts(ctx, api);
    json chs = get_channels(ctx, api);
    json ch_texts = get_channel_texts(ctx, api);
    json meta = get_channel_meta(ctx, api);
    json lsent = get_last_sent(ctx, api);

    char del_s[32];
    std::snprintf(del_s, sizeof(del_s), "%.1f", del);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🚀 FirstComment — Summary\n" : "🚀 FirstComment — Сводка\n", KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "• Status: " : "• Статус: ");
    api->c_fmt(ctx, act ? (en ? "✅ Enabled\n" : "✅ Включено\n") : (en ? "🔇 Disabled\n" : "🔇 Выключено\n"), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "• Delay: " : "• Задержка: ");
    api->c_fmt(ctx, del_s, KOTO_ENT_CODE);
    api->c_text(ctx, en ? " sec\n" : " сек.\n");
    api->c_text(ctx, en ? "• Last sent: " : "• Последняя отправка: ");
    api->c_fmt(ctx, fmt_time(lsent.value("_global", 0LL), en).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, "\n\n");

    api->c_fmt(ctx, (en ? "📁 Global texts (" + std::to_string(texts.size()) + "):\n" : "📁 Общие тексты (" + std::to_string(texts.size()) + "):\n").c_str(), KOTO_ENT_BOLD);
    if (texts.empty()) {
        api->c_fmt(ctx, en ? "  Empty\n" : "  Пусто\n", KOTO_ENT_ITALIC);
    } else {
        for (size_t i = 0; i < texts.size(); ++i) {
            api->c_text(ctx, ("  " + std::to_string(i + 1) + ". ").c_str());
            c_append_with_emoji(ctx, api, texts[i].get<std::string>());
            api->c_text(ctx, "\n");
        }
    }

    api->c_text(ctx, "\n");
    api->c_fmt(ctx, (en ? "📌 Channels (" + std::to_string(chs.size()) + "):\n" : "📌 Каналы (" + std::to_string(chs.size()) + "):\n").c_str(), KOTO_ENT_BOLD);
    if (chs.empty()) {
        api->c_fmt(ctx, en ? "  Channel list is empty" : "  Список каналов пуст", KOTO_ENT_ITALIC);
    } else {
        for (size_t i = 0; i < chs.size(); ++i) {
            long long cid = chs[i].get<long long>();
            std::string k = std::to_string(marked_channel_id(cid));
            std::string lbl = channel_display_str(meta, cid);
            api->c_text(ctx, "\n");
            if (lbl != k) {
                api->c_fmt(ctx, (std::to_string(i + 1) + ". " + lbl + " ").c_str(), KOTO_ENT_BOLD);
                api->c_fmt(ctx, k.c_str(), KOTO_ENT_CODE);
            } else {
                api->c_fmt(ctx, (std::to_string(i + 1) + ". ").c_str(), KOTO_ENT_BOLD);
                api->c_fmt(ctx, k.c_str(), KOTO_ENT_CODE);
            }
            api->c_text(ctx, "\n  ⌛ ");
            api->c_fmt(ctx, fmt_time(lsent.value(k, 0LL), en).c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, "\n");
            if (ch_texts.contains(k) && ch_texts[k].is_array() && !ch_texts[k].empty()) {
                api->c_fmt(ctx, (en ? "  ✏️ Custom texts (" + std::to_string(ch_texts[k].size()) + "):\n" : "  ✏️ Свои тексты (" + std::to_string(ch_texts[k].size()) + "):\n").c_str(), KOTO_ENT_BOLD);
                for (size_t j = 0; j < ch_texts[k].size(); ++j) {
                    api->c_text(ctx, ("    " + std::to_string(j + 1) + ". ").c_str());
                    c_append_with_emoji(ctx, api, ch_texts[k][j].get<std::string>());
                    api->c_text(ctx, "\n");
                }
            } else {
                api->c_fmt(ctx, (en ? "  ✏️ Texts: global (" + std::to_string(texts.size()) + ")\n" : "  ✏️ Тексты: общие (" + std::to_string(texts.size()) + ")\n").c_str(), KOTO_ENT_ITALIC);
            }
        }
    }
    reply_or_edit(ctx, api);
}

void cmd_fctext(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string text = extract_arg_with_emoji(ctx, api, 0);
    api->c_reset(ctx);
    if (text.empty()) {
        api->c_fmt(ctx, en ? "Provide text." : "Укажи текст.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    db_set_json(ctx, api, "fc_texts", json::array({text}));
    api->c_fmt(ctx, en ? "✏️ Global text updated:\n" : "✏️ Общий текст обновлён:\n", KOTO_ENT_BOLD);
    c_append_with_emoji(ctx, api, text);
    reply_or_edit(ctx, api);
}

void cmd_fcaddtext(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string text = extract_arg_with_emoji(ctx, api, 0);
    api->c_reset(ctx);
    if (text.empty()) {
        api->c_fmt(ctx, en ? "Provide text." : "Укажи текст.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    json texts = get_global_texts(ctx, api);
    texts.push_back(text);
    db_set_json(ctx, api, "fc_texts", texts);
    api->c_fmt(ctx, (en ? "✨ Text added to global pool (" + std::to_string(texts.size()) + "):\n" : "✨ Текст добавлен в общий пул (" + std::to_string(texts.size()) + "):\n").c_str(), KOTO_ENT_BOLD);
    c_append_with_emoji(ctx, api, text);
    reply_or_edit(ctx, api);
}

void cmd_fccleartexts(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    db_set_json(ctx, api, "fc_texts", json::array());
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🚫 Global text list cleared." : "🚫 Общий список текстов очищен.", KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

void cmd_fcclearalltexts(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    db_set_json(ctx, api, "fc_texts", json::array());
    db_set_json(ctx, api, "fc_ch_texts", json::object());
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🚫 All texts (global and per-channel) cleared." : "🚫 Все тексты (общие и по всем каналам) очищены.", KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

void cmd_fcchaddtext(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string args = trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    size_t sp = args.find_first_of(" \t\n\r");
    api->c_reset(ctx);
    if (sp == std::string::npos) {
        api->c_fmt(ctx, en ? ".fcchaddtext @channel text" : ".fcchaddtext @channel текст", KOTO_ENT_CODE);
        reply_or_edit(ctx, api);
        return;
    }
    std::string chan_tok = args.substr(0, sp);
    std::string text = extract_arg_with_emoji(ctx, api, 1);
    if (text.empty()) {
        api->c_fmt(ctx, en ? ".fcchaddtext @channel text" : ".fcchaddtext @channel текст", KOTO_ENT_CODE);
        reply_or_edit(ctx, api);
        return;
    }
    long long cid = 0;
    std::string title, uname;
    if (!resolve_channel_arg(ctx, api, chan_tok, cid, title, uname, false)) {
        api->c_fmt(ctx, en ? "⚠️ Specified chat is not a channel." : "⚠️ Указанный чат не является каналом.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    json meta = get_channel_meta(ctx, api);
    if (!title.empty() || !uname.empty()) {
        meta[std::to_string(cid)] = {{"title", title}, {"username", uname}};
        db_set_json(ctx, api, "fc_ch_meta", meta);
    }
    std::string k = std::to_string(cid);
    json cht = get_channel_texts(ctx, api);
    if (!cht.contains(k) || !cht[k].is_array()) cht[k] = json::array();
    cht[k].push_back(text);
    db_set_json(ctx, api, "fc_ch_texts", cht);
    std::string lbl = channel_display_str(meta, cid);
    api->c_fmt(ctx, (en ? "✨ Text added for " + lbl + " (" + std::to_string(cht[k].size()) + "):\n" : "✨ Текст добавлен для " + lbl + " (" + std::to_string(cht[k].size()) + "):\n").c_str(), KOTO_ENT_BOLD);
    c_append_with_emoji(ctx, api, text);
    reply_or_edit(ctx, api);
}

void cmd_fcchcleartexts(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string args = trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    api->c_reset(ctx);
    long long cid = 0;
    std::string t, u;
    if (args.empty() || !resolve_channel_arg(ctx, api, args, cid, t, u, true)) {
        api->c_fmt(ctx, en ? "💡 Provide a channel @username or ID." : "💡 Укажи @username или ID канала.", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    std::string k = std::to_string(cid);
    json cht = get_channel_texts(ctx, api);
    cht.erase(k);
    db_set_json(ctx, api, "fc_ch_texts", cht);
    json meta = get_channel_meta(ctx, api);
    std::string lbl = channel_display_str(meta, cid);
    api->c_fmt(ctx, (en ? "🚫 Custom texts for " + lbl + " cleared." : "🚫 Личные тексты для " + lbl + " очищены.").c_str(), KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

void cmd_fcdelay(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string args = trim(api->cmd_args ? (api->cmd_args(ctx) ? api->cmd_args(ctx) : "") : "");
    for (char& c : args) if (c == ',') c = '.';
    char* endp = nullptr;
    double val = args.empty() ? -1.0 : std::strtod(args.c_str(), &endp);
    api->c_reset(ctx);
    if (args.empty() || endp == args.c_str() || !std::isfinite(val) || val < 0.0 || val > 60.0) {
        api->c_fmt(ctx, en ? "⚠️ Specify a number from 0 to 60 (e.g. 0 or 1.5)." : "⚠️ Укажи число от 0 до 60 (например, 0 или 1.5).", KOTO_ENT_BOLD);
        reply_or_edit(ctx, api);
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", val);
    if (api->cfg_set) api->cfg_set(ctx, "delay", buf);
    api->db_set(ctx, "fc_delay", buf);
    api->c_fmt(ctx, (en ? "⌛ Delay: " + std::string(buf) + " sec." : "⌛ Задержка: " + std::string(buf) + " сек.").c_str(), KOTO_ENT_BOLD);
    reply_or_edit(ctx, api);
}

// ── Watcher: автокомментарий под новыми постами в отслеживаемых каналах ───────
int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!ctx || !api) return 0;
    if (!is_active(ctx, api)) return 0;

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->msg_id ? api->msg_id(ctx) : 0;
    if (cid == 0 || mid <= 0) return 0;

    json chs = get_channels(ctx, api);
    if (chs.empty() || !has_channel(chs, cid)) return 0;

    // Проверяем метаданные сообщения (игнорируем сервисные, дедуплицируем альбомы grouped_id)
    std::string msg_key = bare_id(cid) + ":" + std::to_string(mid);
    std::string grp_key;
    json meta = host_call(ctx, api, "koto.msg_meta.v1", json::object());
    if (meta.value("ok", false)) {
        if (meta.value("is_service", false)) return 0;
        long long gid = meta.value("grouped_id", 0LL);
        if (gid != 0) grp_key = "grp:" + std::to_string(gid);
    }

    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& k : g_seen_keys) {
            if (k == msg_key || (!grp_key.empty() && k == grp_key)) return 0;
        }
        g_seen_keys.push_back(msg_key);
        if (!grp_key.empty()) g_seen_keys.push_back(grp_key);
        while (g_seen_keys.size() > 128) g_seen_keys.pop_front();
    }

    // Выбираем пул текстов (личный пул канала или общий)
    std::string ck = std::to_string(marked_channel_id(cid));
    json cht = get_channel_texts(ctx, api);
    json pool = (cht.contains(ck) && cht[ck].is_array() && !cht[ck].empty()) ? cht[ck] : get_global_texts(ctx, api);
    if (!pool.is_array() || pool.empty()) return 0;

    double delay = get_delay(ctx, api);
    if (delay > 0.0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(delay * 1000.0)));
    }

    // Получаем привязанный чат комментариев и root_msg_id через telegram.channel.discussion.v1
    long long mcid = marked_channel_id(cid);
    json disc;
    int attempts = (delay == 0.0) ? 3 : 2;
    for (int a = 0; a < attempts; ++a) {
        disc = host_call(ctx, api, "telegram.channel.discussion.v1", {{"chat_id", mcid}, {"msg_id", mid}});
        if (disc.value("ok", false) && disc.value("discussion_chat_id", 0LL) != 0 && disc.value("root_msg_id", 0) > 0) {
            break;
        }
        if (a + 1 < attempts) std::this_thread::sleep_for(std::chrono::milliseconds(450 * (a + 1)));
    }
    long long disc_cid = disc.value("discussion_chat_id", 0LL);
    int root_mid = disc.value("root_msg_id", 0);
    if (!disc.value("ok", false) || disc_cid == 0 || root_mid <= 0) return 0;

    std::uniform_int_distribution<size_t> dist(0, pool.size() - 1);
    std::string chosen = pool[dist(rng())].get<std::string>();
    std::string html_txt = to_safe_tg_html(chosen);

    json sent = host_call(ctx, api, "telegram.messages.send.v1", {
        {"chat_id", disc_cid},
        {"reply_to_msg_id", root_mid},
        {"text", html_txt},
        {"parse_mode", "html"}
    });
    if (sent.value("ok", false)) {
        long long now = static_cast<long long>(std::time(nullptr));
        json lsent = get_last_sent(ctx, api);
        lsent[ck] = now;
        lsent["_global"] = now;
        db_set_json(ctx, api, "fc_last_sent", lsent);
    }
    return 0;
}

} // namespace

static const koto_setting_field SETTINGS[] = {
    {
        "delay",
        "[ru] Задержка перед отправкой комментария (сек, 0-60) [en] Delay before commenting (sec, 0-60)",
        KOTO_FIELD_FLOAT,
        "0",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"fchelp",          &cmd_fchelp,          KOTO_LEVEL_TRUSTED, "[ru] Инструкция FirstComment [en] FirstComment guide", nullptr},
    {"fctoggle",        &cmd_fctoggle,        KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл автокомментарии [en] Toggle auto-comments", nullptr},
    {"fcadd",           &cmd_fcadd,           KOTO_LEVEL_TRUSTED, "[ru] Добавить канал для автокомментов [en] Add channel for auto-comments", "<@channel|id>"},
    {"fcdel",           &cmd_fcdel,           KOTO_LEVEL_TRUSTED, "[ru] Удалить канал или открыть панель [en] Remove channel or open panel", "[@channel|id]"},
    {"fclist",          &cmd_fclist,          KOTO_LEVEL_TRUSTED, "[ru] Сводка каналов и текстов [en] Summary of channels and texts", nullptr},
    {"fctext",          &cmd_fctext,          KOTO_LEVEL_TRUSTED, "[ru] Заменить общий текст комментария [en] Replace global comment text", "<text>"},
    {"fcaddtext",       &cmd_fcaddtext,       KOTO_LEVEL_TRUSTED, "[ru] Добавить текст в общий пул [en] Add text to global pool", "<text>"},
    {"fccleartexts",    &cmd_fccleartexts,    KOTO_LEVEL_TRUSTED, "[ru] Очистить общие тексты [en] Clear global texts", nullptr},
    {"fcclearalltexts", &cmd_fcclearalltexts, KOTO_LEVEL_TRUSTED, "[ru] Очистить вообще все тексты [en] Clear all texts", nullptr},
    {"fcchaddtext",     &cmd_fcchaddtext,     KOTO_LEVEL_TRUSTED, "[ru] Добавить личный текст для канала [en] Add custom text for channel", "<@channel|id> <text>"},
    {"fcchcleartexts",  &cmd_fcchcleartexts,  KOTO_LEVEL_TRUSTED, "[ru] Очистить личные тексты канала [en] Clear custom texts for channel", "<@channel|id>"},
    {"fcdelay",         &cmd_fcdelay,         KOTO_LEVEL_TRUSTED, "[ru] Задержка перед отправкой (0-60 сек) [en] Comment delay (0-60 sec)", "<seconds>"},
};

static const koto_module MODULE = {
    .abi_version = KOTO_MODULE_ABI,
    .name = "firstcomment",
    .description = "[ru] Автокомментарии под новыми постами в каналах с поддержкой премиум-эмодзи и инлайн-панелью. C++ ABI 3. [en] Auto-comments under new channel posts with Premium Emoji support and inline panel. C++ ABI 3.",
    .version = "1.0.1",
    .min_host_version = 121,
    .flags = 0,
    .commands = COMMANDS,
    .command_count = (int)(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    .on_watch = &on_watch,
    .watch_flags = KOTO_WATCH_ALL,
    .on_callback = &on_callback,
    .settings = SETTINGS,
    .settings_count = (int)(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    .update_url = "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/firstcomment.so"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
