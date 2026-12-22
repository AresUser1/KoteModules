// steamdeals.cpp — Search Steam games & track regional Steam discounts with Rich UI (C++ ABI 3).
// Ported from @pixelazer_modules SteamDeals.py to KoteLoader C++ ABI 3.
// Commands: .steamdeals [-d] [-c region] [query], .steamcfg

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* KV_KEY = "steamdeals_cfg_v1";

struct SteamCfg {
    std::string cc = "ru";
    int max_results = 10;
    bool only_discounts = false;
};

struct DealItem {
    int appid = 0;
    std::string name;
    int discount = 0;
    bool has_initial = false;
    long long initial = 0;
    bool has_final = false;
    long long final_price = 0;
    std::string currency;
    long long expiration = 0;
    std::string metascore;
};

static std::mutex g_mu;
static SteamCfg g_cfg;
static bool g_loaded = false;

static void load_cfg(koto_ctx* ctx, const koto_api* api) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_loaded || !api->db_get) return;
    g_loaded = true;
    char buf[1024] = {0};
    int n = api->db_get(ctx, KV_KEY, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    try {
        Json j = Json::parse(std::string(buf, static_cast<size_t>(n)));
        g_cfg.cc = j.value("cc", "ru");
        g_cfg.max_results = std::clamp(j.value("max_results", 10), 1, 20);
        g_cfg.only_discounts = j.value("only_discounts", false);
    } catch (...) {}
}

static void save_cfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->db_set) return;
    Json j;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        j = {{"cc", g_cfg.cc}, {"max_results", g_cfg.max_results}, {"only_discounts", g_cfg.only_discounts}};
    }
    std::string d = j.dump();
    api->db_set(ctx, KV_KEY, d.c_str());
}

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

static std::string url_encode(const std::string& s) {
    std::ostringstream oss;
    oss << std::hex << std::uppercase;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            oss << static_cast<char>(c);
        } else if (c == ' ') {
            oss << '+';
        } else {
            oss << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return oss.str();
}

static std::string cur_symbol(const std::string& cur) {
    static const std::unordered_map<std::string, std::string> tbl = {
        {"RUB", "₽"}, {"USD", "$"}, {"EUR", "€"}, {"KZT", "₸"},
        {"UAH", "₴"}, {"TRY", "₺"}, {"GBP", "£"}, {"BRL", "R$"}, {"PLN", "zł"}
    };
    auto it = tbl.find(cur);
    return it != tbl.end() ? it->second : cur;
}

static std::string fmt_price(bool has_val, long long minor_units, const std::string& currency, bool en) {
    if (!has_val) return en ? "Free / F2P" : "Бесплатно";
    if (minor_units == 0) return en ? "Free" : "Бесплатно";
    long long whole = minor_units / 100;
    long long frac = std::llabs(minor_units % 100);
    std::string ws = std::to_string(whole);
    std::string grouped;
    int cnt = 0;
    for (int i = static_cast<int>(ws.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && cnt % 3 == 0) grouped.push_back(' ');
        grouped.push_back(ws[i]);
        cnt++;
    }
    std::reverse(grouped.begin(), grouped.end());
    if (frac != 0) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), ".%02lld", frac);
        grouped += buf;
    }
    std::string sym = cur_symbol(currency);
    return sym.empty() ? grouped : (grouped + " " + sym);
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
        try {
            if (Json::parse(r).value("ok", false)) return true;
        } catch (...) {}
    } else if (cid != 0) {
        Json req = {{"chat_id", cid}, {"rich_html", rich_html}};
        if (mid > 0) req["reply_to_msg_id"] = mid;
        std::string r = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
        try {
            if (Json::parse(r).value("ok", false)) return true;
        } catch (...) {}
    }
    reply_html(ctx, api, fallback_html);
    return false;
}

static void cmd_steamcfg(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    const bool en = koto_is_lang_en(ctx, api) != 0;
    load_cfg(ctx, api);
    auto parts = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    if (parts.size() >= 2) {
        std::string k = to_lower_ascii(parts[0]);
        std::string v = to_lower_ascii(parts[1]);
        std::lock_guard<std::mutex> lk(g_mu);
        if (k == "cc" || k == "region") {
            if (v.size() == 2) g_cfg.cc = v;
        } else if (k == "max") {
            try { g_cfg.max_results = std::clamp(std::stoi(v), 1, 20); } catch (...) {}
        } else if (k == "discounts" || k == "d") {
            g_cfg.only_discounts = (v == "1" || v == "true" || v == "on" || v == "yes" || v == "да");
        }
        save_cfg(ctx, api);
    }
    SteamCfg snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_cfg; }
    reply_html(ctx, api, en
        ? ("⚙️ <b>SteamDeals</b>\n• Region: <code>" + esc(snap.cc) +
           "</code>\n• Max games: <code>" + std::to_string(snap.max_results) +
           "</code>\n• Discounts only: <code>" + (snap.only_discounts ? "ON" : "OFF") +
           "</code>\n\n<code>.steamcfg region us</code> | <code>.steamcfg max 10</code>")
        : ("⚙️ <b>SteamDeals</b>\n• Регион: <code>" + esc(snap.cc) +
           "</code>\n• Макс. игр: <code>" + std::to_string(snap.max_results) +
           "</code>\n• Только со скидкой: <code>" + (snap.only_discounts ? "ВКЛ" : "ВЫКЛ") +
           "</code>\n\n<code>.steamcfg region kz</code> | <code>.steamcfg max 10</code>"));
}

static void cmd_steamdeals(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    load_cfg(ctx, api);
    const bool en = koto_is_lang_en(ctx, api) != 0;

    SteamCfg snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_cfg; }

    std::string cc = snap.cc;
    bool only_discounts = snap.only_discounts;
    std::vector<std::string> qparts;
    auto toks = split_ws_str(api->cmd_args ? api->cmd_args(ctx) : "");
    for (size_t i = 0; i < toks.size(); ++i) {
        std::string low = to_lower_ascii(toks[i]);
        if ((low == "-c" || low == "--cc" || low == "-r") && i + 1 < toks.size() && toks[i + 1].size() == 2) {
            cc = to_lower_ascii(toks[++i]);
        } else if (low == "-d" || low == "--discounts" || low == "--sale") {
            only_discounts = true;
        } else {
            qparts.push_back(toks[i]);
        }
    }
    std::string query;
    for (size_t i = 0; i < qparts.size(); ++i) {
        if (i) query += " ";
        query += qparts[i];
    }

    std::string cc_up = cc;
    for (char& c : cc_up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    if (query.empty()) {
        reply_html(ctx, api, en
            ? "🎮 <b>Fetching top Steam discounts (" + cc_up + ")...</b>"
            : "🎮 <b>Загружаю топ скидок Steam (" + cc_up + ")...</b>");
    } else {
        reply_html(ctx, api, en
            ? "🔍 <b>Searching Steam for</b> <code>" + esc(query) + "</code> <b>(" + cc_up + ")...</b>"
            : "🔍 <b>Ищу в Steam:</b> <code>" + esc(query) + "</code> <b>(" + cc_up + ")...</b>");
    }

    std::string lang = en ? "english" : "russian";
    std::string url = query.empty()
        ? ("https://store.steampowered.com/api/featuredcategories/?cc=" + cc + "&l=" + lang)
        : ("https://store.steampowered.com/api/storesearch/?term=" + url_encode(query) + "&l=" + lang + "&cc=" + cc);

    Json hreq = {
        {"url", url},
        {"method", "GET"},
        {"timeout_ms", 12000},
        {"headers", {{"User-Agent", "KoteLoader-SteamDeals/1.0"}}}
    };
    std::string hraw = koto::services::http_request(ctx, api, hreq.dump());
    Json data;
    try {
        Json hr = Json::parse(hraw);
        if (!hr.value("ok", false)) {
            reply_html(ctx, api, (en ? "❌ <b>Steam API error:</b> <code>" : "❌ <b>Ошибка Steam API:</b> <code>") + esc(hr.value("error", "http_error")) + "</code>");
            return;
        }
        int status = hr.value("status", 0);
        if (status != 200) {
            reply_html(ctx, api, (en ? "❌ <b>Steam API HTTP " : "❌ <b>Ошибка Steam API HTTP ") + std::to_string(status) + "</b>");
            return;
        }
        data = Json::parse(hr.value("body", "{}"));
    } catch (const std::exception& e) {
        reply_html(ctx, api, (en ? "❌ <b>Steam API parse error:</b> <code>" : "❌ <b>Ошибка разбора ответа Steam API:</b> <code>") + esc(e.what()) + "</code>");
        return;
    }

    std::vector<DealItem> items;
    if (query.empty()) {
        if (data.contains("specials") && data["specials"].is_object() &&
            data["specials"].contains("items") && data["specials"]["items"].is_array()) {
            std::set<int> seen;
            for (const auto& it : data["specials"]["items"]) {
                if (!it.is_object() || !it.contains("id") || !it["id"].is_number_integer()) continue;
                int id = it["id"].get<int>();
                if (!seen.insert(id).second) continue;
                int disc = it.value("discount_percent", 0);
                if (disc <= 0) continue;
                DealItem d;
                d.appid = id;
                d.name = it.value("name", "App " + std::to_string(id));
                d.discount = disc;
                if (it.contains("original_price") && it["original_price"].is_number_integer()) {
                    d.has_initial = true; d.initial = it["original_price"].get<long long>();
                }
                if (it.contains("final_price") && it["final_price"].is_number_integer()) {
                    d.has_final = true; d.final_price = it["final_price"].get<long long>();
                }
                d.currency = it.value("currency", "");
                if (it.contains("discount_expiration") && it["discount_expiration"].is_number_integer()) {
                    d.expiration = it["discount_expiration"].get<long long>();
                }
                items.push_back(std::move(d));
            }
        }
    } else {
        if (data.contains("items") && data["items"].is_array()) {
            for (const auto& it : data["items"]) {
                if (!it.is_object() || !it.contains("id") || !it["id"].is_number_integer()) continue;
                DealItem d;
                d.appid = it["id"].get<int>();
                d.name = it.value("name", "App " + std::to_string(d.appid));
                if (it.contains("price") && it["price"].is_object()) {
                    const auto& pr = it["price"];
                    if (pr.contains("initial") && pr["initial"].is_number_integer()) {
                        d.has_initial = true; d.initial = pr["initial"].get<long long>();
                    }
                    if (pr.contains("final") && pr["final"].is_number_integer()) {
                        d.has_final = true; d.final_price = pr["final"].get<long long>();
                    }
                    d.currency = pr.value("currency", "");
                    if (d.has_initial && d.has_final && d.initial > d.final_price && d.final_price >= 0) {
                        d.discount = static_cast<int>(std::llround((1.0 - double(d.final_price) / double(d.initial)) * 100.0));
                    }
                }
                if (it.contains("metascore") && it["metascore"].is_string()) d.metascore = it["metascore"].get<std::string>();
                if (only_discounts && d.discount <= 0) continue;
                items.push_back(std::move(d));
            }
        }
    }

    if (items.empty()) {
        if (!query.empty() && only_discounts) {
            reply_html(ctx, api, en
                ? "ℹ️ <b>No discounted games found for</b> <code>" + esc(query) + "</code>."
                : "ℹ️ <b>По запросу</b> <code>" + esc(query) + "</code> <b>сейчас нет скидок.</b>");
        } else if (query.empty()) {
            reply_html(ctx, api, en
                ? "❌ <b>No Steam discounts found</b> (" + cc_up + ")."
                : "❌ <b>Скидки Steam не найдены</b> (" + cc_up + ").");
        } else {
            reply_html(ctx, api, en
                ? "❌ <b>No games found for</b> <code>" + esc(query) + "</code> (" + cc_up + ")."
                : "❌ <b>Ничего не найдено по запросу</b> <code>" + esc(query) + "</code> (" + cc_up + ").");
        }
        return;
    }

    std::sort(items.begin(), items.end(), [](const DealItem& a, const DealItem& b) {
        if (a.discount != b.discount) return a.discount > b.discount;
        return a.name < b.name;
    });
    if (static_cast<int>(items.size()) > snap.max_results) items.resize(snap.max_results);

    std::string title = query.empty()
        ? (en ? "🔥 Top Steam Discounts (" + cc_up + ")" : "🔥 Топ скидок Steam (" + cc_up + ")")
        : (en ? "🎮 Steam Search: " + query + " (" + cc_up + ")" : "🎮 Поиск в Steam: " + query + " (" + cc_up + ")");

    // Rich HTML (table + collapsible per-game cards with buttons)
    std::string rich = "<details open><summary><b>" + esc(title) + "</b> (" + std::to_string(items.size()) + ")</summary>"
                       "<table bordered><tr><th align=\"left\">" + std::string(en ? "Game" : "Игра") + "</th>"
                       "<th align=\"center\">" + std::string(en ? "Discount" : "Скидка") + "</th>"
                       "<th align=\"right\">" + std::string(en ? "Price" : "Цена") + "</th></tr>";
    std::string fb = "<b>" + esc(title) + "</b>\n\n";

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        std::string disc = it.discount > 0 ? ("-" + std::to_string(it.discount) + "%") : "—";
        std::string pr = fmt_price(it.has_final, it.final_price, it.currency, en);
        rich += "<tr><td align=\"left\"><b>" + esc(it.name) + "</b></td>"
                "<td align=\"center\"><code>" + esc(disc) + "</code></td>"
                "<td align=\"right\"><code>" + esc(pr) + "</code></td></tr>";

        std::string store_url = "https://store.steampowered.com/app/" + std::to_string(it.appid) + "/";
        fb += std::to_string(i + 1) + ". <a href=\"" + store_url + "\"><b>" + esc(it.name) + "</b></a> — ";
        if (it.discount > 0) fb += "<code>" + disc + "</code> ";
        fb += "<code>" + esc(pr) + "</code>\n";
    }
    rich += "</table></details>";

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        std::string store_url = "https://store.steampowered.com/app/" + std::to_string(it.appid) + "/";
        std::string db_url = "https://steamdb.info/app/" + std::to_string(it.appid) + "/";
        std::string badge = it.discount > 0 ? (" (-" + std::to_string(it.discount) + "%)") : "";
        rich += "<details><summary><b>" + std::to_string(i + 1) + ". " + esc(it.name) + esc(badge) + "</b></summary><table bordered>";
        if (it.discount > 0 && it.has_initial) {
            rich += "<tr><th align=\"left\">" + std::string(en ? "Old price" : "Старая цена") +
                    "</th><td align=\"left\"><s>" + esc(fmt_price(true, it.initial, it.currency, en)) + "</s></td></tr>";
        }
        rich += "<tr><th align=\"left\">" + std::string(en ? "Price" : "Цена сейчас") +
                "</th><td align=\"left\"><b>" + esc(fmt_price(it.has_final, it.final_price, it.currency, en)) + "</b></td></tr>";
        if (it.expiration > 0) {
            std::time_t et = static_cast<std::time_t>(it.expiration);
            std::tm ut{};
#ifdef _WIN32
            gmtime_s(&ut, &et);
#else
            gmtime_r(&et, &ut);
#endif
            char dbuf[32];
            std::strftime(dbuf, sizeof(dbuf), "%d.%m.%Y %H:%M UTC", &ut);
            rich += "<tr><th align=\"left\">" + std::string(en ? "Ends" : "До") +
                    "</th><td align=\"left\"><code>" + std::string(dbuf) + "</code></td></tr>";
        }
        if (!it.metascore.empty()) {
            rich += "<tr><th align=\"left\">Metascore</th><td align=\"left\"><b>" + esc(it.metascore) + "</b>/100</td></tr>";
        }
        rich += "</table><tg-button-row>"
                "<tg-button type=\"url\" url=\"" + store_url + "\" style=\"primary\">🛒 Steam</tg-button>"
                "<tg-button type=\"url\" url=\"" + db_url + "\">📊 SteamDB</tg-button>"
                "<tg-button type=\"copy_text\" text=\"" + store_url + "\">📋 " + std::string(en ? "Copy" : "Ссылка") + "</tg-button>"
                "</tg-button-row></details>";
    }

    send_rich_or_html(ctx, api, rich, fb);
}

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    static const koto_command CMDS[] = {
        {"steamdeals", &cmd_steamdeals, KOTO_LEVEL_TRUSTED, "[ru] Топ скидок Steam или поиск игры с региональными ценами. [en] Top Steam discounts or game search with regional prices.", "[-d] [-c region] [query]"},
        {"steamcfg", &cmd_steamcfg, KOTO_LEVEL_OWNER, "[ru] Настройки SteamDeals (region/max/discounts). [en] SteamDeals settings (region/max/discounts).", "[region|max|discounts] [val]"},
    };
    static const koto_module MOD = {
        KOTO_MODULE_ABI, "steamdeals",
        "[ru] Поиск игр и актуальных скидок Steam с региональными ценами и Rich-таблицами (by @pixelazer_modules). [en] Search Steam games and track regional discounts with Rich tables (by @pixelazer_modules).",
        "1.0.1", 121, 0,
        CMDS, 2,
        nullptr, 0, nullptr, nullptr, 0, nullptr
    };
    return &MOD;
}
