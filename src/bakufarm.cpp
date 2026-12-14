// bakufarm.cpp — Автофарм долларов в Mafia Baku Black 1 & 2 (@MafiaBakuBlackBot / @MafiaBakuBlack1Bot) через твинков.
// Требует Kotogram / KoteLoader v0.4.25+ (Host 122 / Layer 237: account_id + telegram.tl.invoke.v1 + telegram.messages.send.v1).
//
// Как работает:
// 1. Проходит по всем онлайн-твинкам (и основе, если включено):
//    • Открывает ЛС бота; если диалога нет — шлёт /start и выбирает 🇷🇺 Русский.
//    • Шлёт /profile (если бот снова просит язык или приветствует — повторяет выбор языка и /profile).
//    • Парсит 💵 Доллар: N и отключает все зелёные баффы (🟢 ON).
// 2. Всех, у кого < target_dollars (по умолчанию 20$), ставит в очередь.
// 3. Собирает четвёрку (недостающие до 4 слотов добирает из уже нафармленных хелперов).
// 4. Запускает /game@Bot в чате, вытаскивает ссылку ?start=... из кнопки «Присоединиться к игре»,
//    заводит всех 4 через /start <payload> в ЛС бота.
// 5. Если среди наших аккаунтов есть админ чата — он жмёт /start@Bot, иначе просит админа в чате начать игру.
// 6. Ждёт НОВЫЕ сообщения в ЛС бота с «Твоя роль», определяет Дона:
//    • Если Дон без денег, а мирные уже с деньгами — мирные пишут /leave@Bot в чат (выигрывает Дон, +10$).
//    • Иначе /leave@Bot в чат пишет Дон (выигрывают 3 мирных, по +10$).
// 7. Ждёт 5 сек и переходит к следующему раунду, пока все аккаунты не дойдут до цели!
//
// Команды:
// • .bakufarm [1|2] [цель_$] (алиас .bfarm) — запустить автофарм в текущем чате
// • .bakufarm check [1|2] — только проверить балансы и выключить баффы
// • .stopbakufarm (алиасы .bakufarmstop, .bfarmstop) — остановить автофарм
// • .bakufarmstat (алиас .bfarmstat) — показать текущий статус/балансы
// Автор: Kote

#include "module_abi.h"
#include "koto_services.hpp"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "bakufarm";
constexpr const char* MODULE_VERSION = "1.5.0";

constexpr const char* BOT_BAKU_1 = "MafiaBakuBlackBot";
constexpr const char* BOT_BAKU_2 = "MafiaBakuBlack1Bot";
constexpr const char* CB_LANG_RU = "page2:Language:ru";

static void bf_log(koto_ctx* /*ctx*/, const koto_api* /*api*/, int level, const std::string& msg) {
    int prio = (level >= 2) ? ANDROID_LOG_WARN : ANDROID_LOG_INFO;
    __android_log_print(prio, "BakuFarm", "%s", msg.c_str());
}

struct FarmAccount {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
    bool is_admin = false;
    bool in_chat = true;
    bool bot_ready = false;
    long long bot_uid = 0;
    int dollars = -1; // -1 = неизвестно / ошибка
    int buffs_off = 0;
    std::string last_err;
};

struct FarmState {
    bool running = false;
    long long chat_id = 0;
    std::string bot_username;
    int target_dollars = 20;
    int rounds_done = 0;
    std::string phase;
    std::vector<FarmAccount> accounts;
    std::vector<std::string> trace;
};

static std::atomic<bool> g_stop_flag{false};
static std::mutex g_state_mtx;
static FarmState g_state;

static std::string html_escape_str(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else if (c == '\n' || c == '\r') out += ' ';
        else out += c;
    }
    return out;
}

static void add_trace(const std::string& line) {
    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&now, &tm_val);
    char tbuf[16] = {0};
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_val);
    std::lock_guard<std::mutex> lk(g_state_mtx);
    g_state.trace.push_back(std::string(tbuf) + " " + line);
    if (g_state.trace.size() > 12) {
        g_state.trace.erase(g_state.trace.begin());
    }
}

// ── Утилиты ──────────────────────────────────────────────────────────────────

static std::string trim_str(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
}

static bool get_cfg_bool(koto_ctx* ctx, const koto_api* api, const char* key, bool def) {
    if (!api || !api->cfg_get) return def;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    return buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y';
}

static int get_cfg_int(koto_ctx* ctx, const koto_api* api, const char* key, int def, int lo, int hi) {
    if (!api || !api->cfg_get) return def;
    char buf[64] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    if (n <= 0) return def;
    buf[n] = '\0';
    int v = std::atoi(buf);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static void sleep_interruptible(int ms) {
    int left = ms;
    while (left > 0 && !g_stop_flag.load()) {
        int step = std::min(left, 200);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        left -= step;
    }
}

static bool contains_ci_ascii(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(
        hay.begin(), hay.end(),
        needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != hay.end();
}

static bool contains_str(const std::string& hay, const std::string& needle) {
    return !needle.empty() && hay.find(needle) != std::string::npos;
}

static std::vector<FarmAccount> get_online_accounts(koto_ctx* ctx, const koto_api* api, bool include_main) {
    std::vector<FarmAccount> out;
    if (!api || !api->get_twins_json) return out;
    std::vector<char> buf(32768, 0);
    int n = api->get_twins_json(ctx, buf.data(), static_cast<int>(buf.size()) - 1);
    if (n <= 0) return out;
    auto j = json::parse(std::string(buf.data(), static_cast<size_t>(n)), nullptr, false);
    if (!j.is_array()) return out;

    for (const auto& item : j) {
        if (!item.is_object()) continue;
        FarmAccount a;
        a.uid = item.value("uid", 0LL);
        a.name = item.value("name", std::string{});
        a.is_main = item.value("is_main", false);
        a.online = item.value("online", false);
        if (a.uid == 0 || !a.online) continue;
        if (a.is_main && !include_main) continue;
        if (a.name.empty()) a.name = "UID:" + std::to_string(a.uid);
        out.push_back(std::move(a));
    }
    return out;
}

// ── TL / Host Service хелперы ────────────────────────────────────────────────

static json tl_invoke(koto_ctx* ctx, const koto_api* api, long long account_id,
                      const std::string& rpc_method, const json& params) {
    json req = {
        {"method", rpc_method},
        {"params", params},
        {"account_id", account_id}
    };
    std::string raw = koto::services::call(ctx, api, "telegram.tl.invoke.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    return j.is_object() ? j : json::object();
}

static long long resolve_bot_for_account(koto_ctx* ctx, const koto_api* api,
                                         long long account_id, const std::string& bot_user) {
    json req = {
        {"target", "@" + bot_user},
        {"account_id", account_id}
    };
    std::string raw = koto::services::call(ctx, api, "telegram.peer.resolve.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        long long cid = j.value("chat_id", 0LL);
        if (cid > 0) return cid;
        if (j.contains("peer") && j["peer"].is_object()) {
            long long pid = j["peer"].value("id", 0LL);
            if (pid > 0) return pid;
        }
    }
    return 0;
}

// Кэш собственных inputPeerChannel твинков для текущей группы (чтобы не путать access_hash с основой!)
static std::mutex g_peer_cache_mtx;
static std::unordered_map<std::string, json> g_twin_peer_cache;
static std::string g_arena_invite_hash; // хэш из кнопки «Перейти в группу» (https://t.me/+<hash>)

static std::string extract_invite_hash_from_url(const std::string& url) {
    auto p = url.find("t.me/+");
    if (p != std::string::npos) {
        std::string h = url.substr(p + 6);
        auto e = h.find_first_of("/?# \t\r\n");
        return e == std::string::npos ? h : h.substr(0, e);
    }
    p = url.find("joinchat/");
    if (p != std::string::npos) {
        std::string h = url.substr(p + 9);
        auto e = h.find_first_of("/?# \t\r\n");
        return e == std::string::npos ? h : h.substr(0, e);
    }
    return "";
}

static json resolve_twin_group_peer(koto_ctx* ctx, const koto_api* api,
                                    long long account_id, long long chat_id) {
    long long bare = (chat_id <= -1000000000000LL) ? (-chat_id - 1000000000000LL) : (-chat_id);
    if (chat_id > -1000000000000LL) {
        return {{"_", "inputPeerChat"}, {"chat_id", bare}};
    }

    std::string ckey = std::to_string(account_id) + ":" + std::to_string(chat_id);
    {
        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
        auto it = g_twin_peer_cache.find(ckey);
        if (it != g_twin_peer_cache.end()) return it->second;
    }

    // Способ 1 (самый быстрый и 100% работает даже если группа глубоко в Архиве!):
    // messages.checkChatInvite по ссылке из кнопки «Перейти в группу» -> chatInviteAlready.chat.access_hash!
    std::string inv_hash;
    {
        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
        inv_hash = g_arena_invite_hash;
    }
    if (!inv_hash.empty()) {
        auto cres = tl_invoke(ctx, api, account_id, "messages.checkChatInvite", {{"hash", inv_hash}});
        if (cres.value("ok", false) && cres.contains("result") && cres["result"].is_object()) {
            const auto& r = cres["result"];
            if (r.contains("chat") && r["chat"].is_object()) {
                const auto& ch = r["chat"];
                if (ch.contains("access_hash") && ch["access_hash"].is_number_integer()) {
                    long long ch_id = ch.value("id", bare);
                    json peer = {
                        {"_", "inputPeerChannel"},
                        {"channel_id", ch_id},
                        {"access_hash", ch["access_hash"].get<long long>()}
                    };
                    std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                    g_twin_peer_cache[ckey] = peer;
                    return peer;
                }
            }
        }
    }

    // Способ 2: постраничный messages.getDialogs (limit=15, до 6 страниц в основном списке и в Архиве)
    for (int folder : {1, 0}) {
        int off_date = 0;
        int off_id = 0;
        json off_peer = {{"_", "inputPeerEmpty"}};
        for (int page = 0; page < 6 && !g_stop_flag.load(); ++page) {
            json dlg_params = {
                {"exclude_pinned", false},
                {"folder_id", folder},
                {"offset_date", off_date},
                {"offset_id", off_id},
                {"offset_peer", off_peer},
                {"limit", 15},
                {"hash", 0}
            };
            auto dres = tl_invoke(ctx, api, account_id, "messages.getDialogs", dlg_params);
            if (!dres.value("ok", false) || !dres.contains("result") || !dres["result"].is_object()) break;
            const auto& r = dres["result"];
            if (r.contains("chats") && r["chats"].is_array()) {
                for (const auto& ch : r["chats"]) {
                    if (!ch.is_object()) continue;
                    if (ch.value("id", 0LL) == bare && ch.contains("access_hash") && ch["access_hash"].is_number_integer()) {
                        json peer = {
                            {"_", "inputPeerChannel"},
                            {"channel_id", bare},
                            {"access_hash", ch["access_hash"].get<long long>()}
                        };
                        std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                        g_twin_peer_cache[ckey] = peer;
                        return peer;
                    }
                }
            }
            if (!r.contains("messages") || !r["messages"].is_array() || r["messages"].size() < 15) break;
            const auto& last_m = r["messages"].back();
            if (!last_m.is_object()) break;
            int ndate = last_m.value("date", 0);
            int nid = last_m.value("id", 0);
            if (ndate <= 0 || (ndate == off_date && nid == off_id)) break;
            off_date = ndate;
            off_id = nid;
        }
    }
    return json();
}

static bool send_text_as(koto_ctx* ctx, const koto_api* api, long long account_id,
                         long long chat_id, const std::string& text, std::string* out_err = nullptr) {
    long long me_uid = api->get_me ? api->get_me(ctx) : 0;

    // Для твинка в группе (chat_id < 0): сначала резолвим СОБСТВЕННЫЙ access_hash твинка
    // через checkChatInvite (из кнопки «Перейти в группу») или постраничный getDialogs (Архив + основной),
    // чтобы гарантированно обойти проблему Архива и чужого access_hash основы!
    if (chat_id < 0 && me_uid > 0 && account_id != me_uid) {
        json resolved_peer = resolve_twin_group_peer(ctx, api, account_id, chat_id);
        if (resolved_peer.is_object()) {
            static std::atomic<long long> s_rand_seq{1};
            long long rid = (static_cast<long long>(std::time(nullptr)) << 20) ^ (account_id & 0xFFFFF) ^ (s_rand_seq.fetch_add(1) * 2654435761LL);
            json sm_params = {
                {"no_webpage", true},
                {"peer", resolved_peer},
                {"message", text},
                {"random_id", rid}
            };
            auto sres = tl_invoke(ctx, api, account_id, "messages.sendMessage", sm_params);
            if (sres.value("ok", false)) return true;
            if (out_err) *out_err = "tl_send:" + sres.value("error", std::string("unknown"));
        }
    }

    // Стандартный telegram.messages.send.v1 (для основы, ЛС бота, или как fallback)
    json req = {
        {"chat_id", chat_id},
        {"text", text},
        {"no_webpage", true},
        {"account_id", account_id}
    };
    std::string raw = koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false)) return true;
    std::string err = j.is_object() ? j.value("error", std::string("send_fail")) : "parse_fail";
    if (out_err) *out_err = out_err->empty() ? err : (*out_err + " | " + err);
    bf_log(ctx, api, 2, "send_text_as fail uid=" + std::to_string(account_id) + " cid=" + std::to_string(chat_id) + " err=" + err);
    return false;
}

// Лёгкое чтение истории текущего чата через telegram.history.v1 (peer:{} = current chat, только id + text!)
static json get_chat_text_history(koto_ctx* ctx, const koto_api* api, long long /*chat_id*/, int limit = 10) {
    json req = {
        {"peer", json::object()},
        {"limit", limit},
        {"include_text", true}
    };
    std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("messages") && j["messages"].is_array()) {
        return j["messages"];
    }
    return json::array();
}

// Лёгкое чтение ЛС бота от имени любого твинка через telegram.history.v1 (~500 байт на 5 сообщений!)
static json get_dm_text_history(koto_ctx* ctx, const koto_api* api, long long account_id,
                                long long bot_uid, int limit = 5, std::string* out_err = nullptr) {
    json req = {
        {"peer", {{"type", "user"}, {"id", bot_uid}}},
        {"limit", limit},
        {"include_text", true},
        {"account_id", account_id}
    };
    std::string raw = koto::services::call(ctx, api, "telegram.history.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (j.is_object() && j.value("ok", false) && j.contains("messages") && j["messages"].is_array()) {
        return j["messages"];
    }
    if (out_err) *out_err = j.is_object() ? j.value("error", std::string("hist_fail")) : "parse_fail";
    return json::array();
}

static json get_raw_history(koto_ctx* ctx, const koto_api* api, long long account_id,
                            const json& peer_val, int limit = 2, std::string* out_err = nullptr) {
    json params = {
        {"peer", peer_val},
        {"offset_id", 0},
        {"offset_date", 0},
        {"add_offset", 0},
        {"limit", limit},
        {"max_id", 0},
        {"min_id", 0},
        {"hash", 0}
    };
    auto res = tl_invoke(ctx, api, account_id, "messages.getHistory", params);
    if (!res.value("ok", false)) {
        std::string err = res.value("error", std::string("unknown"));
        if (limit > 1 && (err.find("too_large") != std::string::npos || err.find("invalid_host_response") != std::string::npos)) {
            return get_raw_history(ctx, api, account_id, peer_val, 1, out_err);
        }
        if (out_err) *out_err = err;
        bf_log(ctx, api, 2, "getHistory fail uid=" + std::to_string(account_id) + " err=" + err);
        return json::array();
    }
    if (res.contains("result") && res["result"].is_object() &&
        res["result"].contains("messages") && res["result"]["messages"].is_array()) {
        return res["result"]["messages"];
    }
    if (out_err) *out_err = "no_messages_field";
    return json::array();
}

static std::unordered_set<long long> get_chat_member_uids(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    std::unordered_set<long long> members;
    for (int offset = 0; offset < 1000; offset += 200) {
        std::string raw = koto::services::chat_participants(ctx, api, chat_id, offset, 200);
        auto j = json::parse(raw, nullptr, false);
        if (!j.is_object() || !j.value("ok", false)) break;
        int added = 0;
        const char* keys[] = {"participants", "users", "members"};
        for (const char* k : keys) {
            if (j.contains(k) && j[k].is_array()) {
                for (const auto& it : j[k]) {
                    if (!it.is_object()) continue;
                    long long uid = it.value("user_id", it.value("id", 0LL));
                    if (uid > 0 && members.insert(uid).second) added++;
                }
            }
        }
        if (added < 150) break;
    }
    return members;
}

static bool click_callback_as(koto_ctx* ctx, const koto_api* api, long long account_id,
                              const json& peer_val, int msg_id, const std::string& data_b64) {
    json params = {
        {"peer", peer_val},
        {"msg_id", msg_id},
        {"data", data_b64}
    };
    auto res = tl_invoke(ctx, api, account_id, "messages.getBotCallbackAnswer", params);
    bool ok = res.value("ok", false);
    if (!ok) {
        std::string err = res.value("error", std::string("unknown"));
        // BOT_RESPONSE_TIMEOUT часто бывает нормой, если бот тихо отредактировал сообщение без toast
        if (err.find("BOT_RESPONSE_TIMEOUT") == std::string::npos) {
            bf_log(ctx, api, 2, "click_cb fail uid=" + std::to_string(account_id) +
                   " mid=" + std::to_string(msg_id) + " err=" + err);
        }
    }
    return ok;
}

struct InlineBtn {
    std::string text;
    std::string callback_data;
    std::string url;
};

// Поддержка и Layer 237 (keyboardInlineButton + nested type), и legacy кнопок!
static std::vector<InlineBtn> extract_buttons(const json& msg) {
    std::vector<InlineBtn> out;
    if (!msg.is_object() || !msg.contains("reply_markup") || !msg["reply_markup"].is_object()) {
        return out;
    }
    const auto& rm = msg["reply_markup"];
    if (!rm.contains("rows") || !rm["rows"].is_array()) return out;

    for (const auto& row : rm["rows"]) {
        if (!row.is_object() || !row.contains("buttons") || !row["buttons"].is_array()) continue;
        for (const auto& b : row["buttons"]) {
            if (!b.is_object()) continue;
            InlineBtn ib;
            ib.text = b.value("text", std::string{});
            // Layer 237: b["type"] = {"_": "keyboardButtonTypeCallback", "data": "..."} или {"_": "keyboardButtonTypeUrl", "url": "..."}
            if (b.contains("type") && b["type"].is_object()) {
                const auto& bt = b["type"];
                if (bt.contains("data") && bt["data"].is_string()) ib.callback_data = bt["data"].get<std::string>();
                if (bt.contains("url") && bt["url"].is_string()) ib.url = bt["url"].get<std::string>();
            }
            // Legacy fallback
            if (ib.callback_data.empty() && b.contains("data") && b["data"].is_string()) {
                ib.callback_data = b["data"].get<std::string>();
            }
            if (ib.url.empty() && b.contains("url") && b["url"].is_string()) {
                ib.url = b["url"].get<std::string>();
            }
            out.push_back(std::move(ib));
        }
    }
    return out;
}

static int latest_msg_id(const json& msgs) {
    int mx = 0;
    if (!msgs.is_array()) return 0;
    for (const auto& m : msgs) {
        if (m.is_object()) {
            int id = m.value("id", 0);
            if (id > mx) mx = id;
        }
    }
    return mx;
}

static bool is_incoming_bot_msg(const json& m) {
    if (!m.is_object()) return false;
    if (m.value("out", false)) return false;
    return m.value("_", "") == "message";
}

// Парсим «💵 Доллар: 123» или «Доллар: 123» / «Dollar: 123»
static int parse_dollars(const std::string& text) {
    const char* keys[] = {"Доллар:", "доллар:", "Dollar:", "dollar:"};
    for (const char* k : keys) {
        auto pos = text.find(k);
        if (pos == std::string::npos) continue;
        pos += std::strlen(k);
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
        if (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
            int val = 0;
            while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
                val = val * 10 + (text[pos] - '0');
                ++pos;
            }
            return val;
        }
    }
    return -1;
}

static bool is_morning_message(const std::string& text) {
    return contains_str(text, "Утро:") ||
           contains_str(text, "Сейчас самое время обсудить") ||
           contains_str(text, "Странно, этой ночью все остались");
}

static bool is_game_over_message(const std::string& text) {
    return contains_str(text, "Игра окончена") || contains_str(text, "Победители:");
}

static bool is_role_message(const std::string& text) {
    return contains_str(text, "Твоя роль") || contains_str(text, "твоя роль") ||
           contains_str(text, "Мафия проводит голосование") ||
           contains_str(text, "Мирный Житель") ||
           contains_str(text, "Комиссар Каттани") ||
           contains_ci_ascii(text, "Your role");
}

static bool is_don_role(const std::string& text) {
    if (!is_role_message(text)) return false;
    return contains_str(text, "Дон") || contains_str(text, "дон") ||
           contains_str(text, "Мафия проводит голосование") ||
           contains_ci_ascii(text, "Don");
}

static bool is_joined_message(const std::string& text) {
    return contains_str(text, "присоединился к игре") ||
           contains_str(text, "присоединилась к игре") ||
           contains_str(text, "уже в игре") ||
           contains_ci_ascii(text, "joined the game");
}

static std::string extract_start_payload(const std::string& url) {
    auto pos = url.find("start=");
    if (pos == std::string::npos) return "";
    pos += 6;
    auto end = url.find_first_of("&# \t\r\n", pos);
    return end == std::string::npos ? url.substr(pos) : url.substr(pos, end - pos);
}

static std::unordered_set<long long> get_chat_admin_uids(koto_ctx* ctx, const koto_api* api, long long chat_id) {
    std::unordered_set<long long> admins;
    json req = {{"chat_id", chat_id}};
    std::string raw = koto::services::call(ctx, api, "telegram.chat.admins.v1", req.dump());
    auto j = json::parse(raw, nullptr, false);
    if (!j.is_object() || !j.value("ok", false)) return admins;
    const char* arr_keys[] = {"admins", "participants", "users"};
    for (const char* k : arr_keys) {
        if (j.contains(k) && j[k].is_array()) {
            for (const auto& it : j[k]) {
                if (!it.is_object()) continue;
                long long uid = it.value("user_id", it.value("id", 0LL));
                if (uid > 0) admins.insert(uid);
            }
        }
    }
    return admins;
}

// ── Синхронная (батчевая) подготовка ВСЕХ аккаунтов разом:
// 1) Резолв бота + проверка диалогов -> всем с пустым диалогом разом /start
// 2) Если слали /start -> ждём 5 сек
// 3) Всем, у кого «Выберите язык» -> жмём кнопку Русский (callback page2:Language:ru)
// 4) Всем разом /profile (до 3 проходов на случай повторного запроса языка/приветствия бота)
// 5) Всем разом отключаем все зелёные баффы (🟢 ON)

static json find_latest_bot_msg(const json& hist) {
    json latest = json::object();
    int best_id = 0;
    if (!hist.is_array()) return latest;
    for (const auto& m : hist) {
        if (!is_incoming_bot_msg(m)) continue;
        int id = m.value("id", 0);
        if (id > best_id) {
            best_id = id;
            latest = m;
        }
    }
    return latest;
}

static bool is_lang_prompt_msg(const json& msg, std::string& out_ru_data) {
    out_ru_data.clear();
    if (!msg.is_object() || msg.empty()) return false;
    auto btns = extract_buttons(msg);
    for (const auto& b : btns) {
        if (contains_str(b.text, "Русский")) {
            out_ru_data = !b.callback_data.empty() ? b.callback_data : std::string(CB_LANG_RU);
            return true;
        }
    }
    std::string txt = msg.value("message", std::string{});
    if (contains_str(txt, "Выберите язык") || contains_ci_ascii(txt, "Choose language") ||
        contains_ci_ascii(txt, "Select language") || contains_str(txt, "Dil seçin")) {
        out_ru_data = CB_LANG_RU;
        return true;
    }
    return false;
}

static void prepare_all_accounts_sync(koto_ctx* ctx, const koto_api* api,
                                      std::vector<FarmAccount>& accounts,
                                      const std::string& bot_user, bool disable_buffs,
                                      long long status_cid, int status_mid);

// ── Форматирование статуса ───────────────────────────────────────────────────

static std::string build_status_text(const FarmState& st) {
    std::ostringstream oss;
    oss << "🎲 <b>BakuFarm</b> (@" << st.bot_username << ")\n";
    oss << "📌 Статус: <b>" << st.phase << "</b>\n";
    oss << "🎯 Цель: <b>" << st.target_dollars << "$</b> | Раундов: <b>" << st.rounds_done << "</b>\n\n";

    int done_cnt = 0, need_cnt = 0;
    for (const auto& a : st.accounts) {
        if (!a.in_chat) {
            oss << "🚫 ";
        } else if (a.dollars >= st.target_dollars) {
            done_cnt++;
            oss << "✅ ";
        } else if (a.dollars >= 0) {
            need_cnt++;
            oss << "⏳ ";
        } else {
            oss << "⚠️ ";
        }
        oss << html_escape_str(a.name);
        if (a.is_main) oss << " [основа]";
        if (a.is_admin) oss << " 👑";
        oss << " — ";
        if (!a.in_chat) oss << "не в группе";
        else if (a.dollars >= 0) oss << "<b>" << a.dollars << "$</b>";
        else if (!a.last_err.empty()) oss << "<code>" << a.last_err << "</code>";
        else oss << "нет ответа";
        if (a.buffs_off > 0) oss << " (баффы -" << a.buffs_off << ")";
        oss << "\n";
    }
    oss << "\n📊 Готово: " << done_cnt << " | В очереди: " << need_cnt;
    if (!st.trace.empty()) {
        oss << "\n\n📋 <b>Лог:</b>\n<pre>";
        for (const auto& l : st.trace) {
            oss << html_escape_str(l) << "\n";
        }
        oss << "</pre>";
    }
    if (st.running) oss << "\n⏹ Остановить: <code>.stopbakufarm</code>";
    return oss.str();
}

static void edit_progress(koto_ctx* ctx, const koto_api* api, long long chat_id, int msg_id) {
    std::string html;
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        html = build_status_text(g_state);
    }
    if (msg_id > 0) {
        json req = {
            {"chat_id", chat_id},
            {"msg_id", msg_id},
            {"text", html},
            {"parse_mode", "html"},
            {"no_webpage", true}
        };
        koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
    }
}

static void set_phase(const std::string& p) {
    std::lock_guard<std::mutex> lk(g_state_mtx);
    g_state.phase = p;
}

static int count_green_buffs(const json& prof_msg, std::string& first_green_data) {
    first_green_data.clear();
    int cnt = 0;
    auto btns = extract_buttons(prof_msg);
    for (const auto& b : btns) {
        if (!b.callback_data.empty() &&
            contains_str(b.text, "ON") &&
            (contains_str(b.text, "🟢") || contains_str(b.text, "- ON"))) {
            if (first_green_data.empty()) first_green_data = b.callback_data;
            cnt++;
        }
    }
    return cnt;
}

static void prepare_all_accounts_sync(koto_ctx* ctx, const koto_api* api,
                                      std::vector<FarmAccount>& accounts,
                                      const std::string& bot_user, bool disable_buffs,
                                      long long status_cid, int status_mid) {
    const size_t N = accounts.size();
    const int bot_cd_ms = get_cfg_int(ctx, api, "bot_action_delay_ms", 5200, 2000, 15000);
    std::vector<int> profile_msg_ids(N, 0);
    std::vector<int> initial_green(N, -1);

    // Фаза 1: Резолв бота для всех аккаунтов + проверка, у кого пустой диалог -> синхронный /start
    set_phase("Резолв бота и проверка диалогов (" + std::to_string(N) + " акк.)...");
    edit_progress(ctx, api, status_cid, status_mid);
    bf_log(ctx, api, 1, "Start sync prepare for " + std::to_string(N) + " accounts, bot=@" + bot_user);

    bool any_started = false;
    for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
        if (!accounts[i].in_chat) continue;
        accounts[i].bot_uid = resolve_bot_for_account(ctx, api, accounts[i].uid, bot_user);
        if (accounts[i].bot_uid <= 0) {
            accounts[i].last_err = "resolve_bot_fail";
            bf_log(ctx, api, 2, "Failed to resolve @" + bot_user + " for " + accounts[i].name);
            continue;
        }

        std::string herr;
        auto hist = get_raw_history(ctx, api, accounts[i].uid, accounts[i].bot_uid, 2, &herr);
        if (!herr.empty()) {
            accounts[i].last_err = herr;
        } else if (!hist.is_array() || hist.empty()) {
            send_text_as(ctx, api, accounts[i].uid, accounts[i].bot_uid, "/start");
            bf_log(ctx, api, 1, "Sent /start (new dialog) for " + accounts[i].name);
            any_started = true;
            sleep_interruptible(150);
        }
    }
    if (g_stop_flag.load()) return;

    // Фаза 2: Если кому-то отправляли /start — ждём 5.2 сек (защита бота)
    if (any_started) {
        set_phase("Отправлен /start новым аккаунтам — ждём 5с...");
        edit_progress(ctx, api, status_cid, status_mid);
        sleep_interruptible(bot_cd_ms);
        if (g_stop_flag.load()) return;
    }

    // Хелпер: синхронно кликает page2:Language:ru всем, у кого последнее сообщение от бота — выбор языка
    auto click_ru_for_all = [&]() -> int {
        int clicked = 0;
        for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
            if (!accounts[i].in_chat || accounts[i].bot_uid <= 0 || accounts[i].bot_ready) continue;
            std::string herr;
            auto hist = get_raw_history(ctx, api, accounts[i].uid, accounts[i].bot_uid, 2, &herr);
            if (!herr.empty()) { accounts[i].last_err = herr; continue; }
            json latest = find_latest_bot_msg(hist);
            std::string ru_data;
            if (is_lang_prompt_msg(latest, ru_data)) {
                int mid = latest.value("id", 0);
                if (mid > 0) {
                    click_callback_as(ctx, api, accounts[i].uid, accounts[i].bot_uid, mid, ru_data);
                    bf_log(ctx, api, 1, "Clicked RU lang (" + ru_data + ") for " + accounts[i].name + " mid=" + std::to_string(mid));
                    clicked++;
                    sleep_interruptible(150);
                }
            }
        }
        return clicked;
    };

    // Фаза 3: Если после /start или с прошлого раза висит «Выберите язык» — жмём Русский и ждём 5.2 сек!
    int lang_clicked = click_ru_for_all();
    if (lang_clicked > 0) {
        set_phase("Выбран русский язык (" + std::to_string(lang_clicked) + " акк.) — ждём 5с...");
        edit_progress(ctx, api, status_cid, status_mid);
        sleep_interruptible(bot_cd_ms);
        if (g_stop_flag.load()) return;
    }

    // Фаза 4: Синхронный /profile всем (до 5 проходов с паузой 5.2с на защиту бота!)
    // Если бот снова выкинул «Выберите язык» — жмём page2:Language:ru, ждём 5.2с, и на след. проходе шлём /profile!
    for (int pass = 0; pass < 5 && !g_stop_flag.load(); ++pass) {
        int need_profile = 0;
        for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
            if (!accounts[i].in_chat || accounts[i].bot_uid <= 0 || accounts[i].bot_ready) continue;
            send_text_as(ctx, api, accounts[i].uid, accounts[i].bot_uid, "/profile");
            need_profile++;
            sleep_interruptible(150);
        }
        if (need_profile == 0) break;

        set_phase("Запрос /profile (" + std::to_string(need_profile) + " акк., проход " + std::to_string(pass + 1) + "/5, ждём 5с)...");
        edit_progress(ctx, api, status_cid, status_mid);
        sleep_interruptible(bot_cd_ms);
        if (g_stop_flag.load()) return;

        int clicked_lang = 0;
        for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
            if (!accounts[i].in_chat || accounts[i].bot_uid <= 0 || accounts[i].bot_ready) continue;
            std::string herr;
            auto hist = get_raw_history(ctx, api, accounts[i].uid, accounts[i].bot_uid, 2, &herr);
            if (!herr.empty()) {
                accounts[i].last_err = herr;
                continue;
            }
            json latest = find_latest_bot_msg(hist);
            if (latest.empty()) {
                accounts[i].last_err = "no_bot_reply";
                continue;
            }

            std::string ru_data;
            if (is_lang_prompt_msg(latest, ru_data)) {
                int mid = latest.value("id", 0);
                if (mid > 0) {
                    click_callback_as(ctx, api, accounts[i].uid, accounts[i].bot_uid, mid, ru_data);
                    bf_log(ctx, api, 1, "Pass " + std::to_string(pass + 1) + ": clicked RU lang for " + accounts[i].name);
                    clicked_lang++;
                    sleep_interruptible(150);
                }
                continue;
            }

            std::string txt = latest.value("message", std::string{});
            int parsed = parse_dollars(txt);
            if (parsed >= 0) {
                accounts[i].dollars = parsed;
                accounts[i].bot_ready = true;
                accounts[i].last_err.clear();
                profile_msg_ids[i] = latest.value("id", 0);
                std::string dummy;
                initial_green[i] = count_green_buffs(latest, dummy);
                bf_log(ctx, api, 1, "Profile OK: " + accounts[i].name + " = " + std::to_string(parsed) + "$ (green buffs=" + std::to_string(initial_green[i]) + ")");
            } else {
                accounts[i].last_err = "не профиль (mid=" + std::to_string(latest.value("id", 0)) + ")";
            }
        }

        {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            g_state.accounts = accounts;
        }
        edit_progress(ctx, api, status_cid, status_mid);

        if (clicked_lang > 0) {
            set_phase("Нажат Русский (" + std::to_string(clicked_lang) + " акк.) — ждём 5с перед /profile...");
            edit_progress(ctx, api, status_cid, status_mid);
            sleep_interruptible(bot_cd_ms);
        }
    }

    // Фаза 5: Синхронное отключение всех зелёных баффов (🟢 ON) с паузой 5.2с на каждый клик!
    if (disable_buffs && !g_stop_flag.load()) {
        // Проверяем, есть ли вообще у кого-то включённые зелёные баффы
        bool any_has_green = false;
        for (size_t i = 0; i < N; ++i) {
            if (accounts[i].bot_ready && initial_green[i] > 0) { any_has_green = true; break; }
        }

        if (any_has_green) {
            for (int bpass = 0; bpass < 6 && !g_stop_flag.load(); ++bpass) {
                int clicked_this_pass = 0;
                for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
                    if (!accounts[i].bot_ready || accounts[i].bot_uid <= 0 || profile_msg_ids[i] <= 0) continue;
                    auto hist = get_raw_history(ctx, api, accounts[i].uid, accounts[i].bot_uid, 2);
                    json prof_msg = json::object();
                    for (const auto& m : hist) {
                        if (m.is_object() && m.value("id", 0) == profile_msg_ids[i]) {
                            prof_msg = m;
                            break;
                        }
                    }
                    if (prof_msg.empty()) continue;

                    std::string green_data;
                    int cur_green = count_green_buffs(prof_msg, green_data);
                    if (initial_green[i] >= 0) {
                        accounts[i].buffs_off = std::max(0, initial_green[i] - cur_green);
                    }
                    if (cur_green == 0 || green_data.empty()) continue;

                    click_callback_as(ctx, api, accounts[i].uid, accounts[i].bot_uid, profile_msg_ids[i], green_data);
                    clicked_this_pass++;
                    sleep_interruptible(150);
                }

                {
                    std::lock_guard<std::mutex> lk(g_state_mtx);
                    g_state.accounts = accounts;
                }
                if (clicked_this_pass == 0) break;

                set_phase("Отключение баффов: шаг " + std::to_string(bpass + 1) + " (" + std::to_string(clicked_this_pass) + " акк., ждём 5с)...");
                edit_progress(ctx, api, status_cid, status_mid);
                sleep_interruptible(bot_cd_ms);
            }

            // Финальный пересчёт реально выключенных баффов
            for (size_t i = 0; i < N && !g_stop_flag.load(); ++i) {
                if (!accounts[i].bot_ready || accounts[i].bot_uid <= 0 || profile_msg_ids[i] <= 0 || initial_green[i] <= 0) continue;
                auto hist = get_raw_history(ctx, api, accounts[i].uid, accounts[i].bot_uid, 2);
                for (const auto& m : hist) {
                    if (m.is_object() && m.value("id", 0) == profile_msg_ids[i]) {
                        std::string dummy;
                        int cur_green = count_green_buffs(m, dummy);
                        accounts[i].buffs_off = std::max(0, initial_green[i] - cur_green);
                        break;
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lk(g_state_mtx);
                g_state.accounts = accounts;
            }
            edit_progress(ctx, api, status_cid, status_mid);
        }
    }
}

// ── Основная команда .bakufarm [1|2] [цель_$] | check [1|2] ──────────────────

static void cmd_bakufarm(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;

    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        if (g_state.running) {
            api->c_reset(ctx);
            api->c_text(ctx, "⚠️ Автофарм уже запущен! Остановить: .stopbakufarm");
            api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
            return;
        }
    }

    long long chat_id = api->chat_id ? api->chat_id(ctx) : 0;
    int status_msg_id = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    if (chat_id >= 0) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ Запускай .bakufarm в группе, где добавлен бот Mafia Baku!");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Парсим аргументы: .bakufarm [1|2] [target] или .bakufarm check [1|2]
    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args_str = raw_args ? trim_str(raw_args) : "";
    bool check_only = false;
    int bot_num = 1;
    int target_dollars = get_cfg_int(ctx, api, "target_dollars", 20, 10, 10000);

    {
        std::istringstream iss(args_str);
        std::string tok;
        bool bot_set = false;
        while (iss >> tok) {
            if (contains_ci_ascii(tok, "check") || contains_ci_ascii(tok, "scan") || tok == "чек") {
                check_only = true;
            } else if (!bot_set && (tok == "1" || tok == "2")) {
                bot_num = std::atoi(tok.c_str());
                bot_set = true;
            } else if (contains_ci_ascii(tok, "black1")) {
                bot_num = 2;
                bot_set = true;
            } else if (std::all_of(tok.begin(), tok.end(), [](unsigned char c) { return std::isdigit(c); })) {
                int v = std::atoi(tok.c_str());
                if (v >= 10) target_dollars = v;
            }
        }
    }

    std::string bot_user = (bot_num == 2) ? BOT_BAKU_2 : BOT_BAKU_1;
    bool include_main = get_cfg_bool(ctx, api, "include_main", true);
    bool disable_buffs = get_cfg_bool(ctx, api, "disable_buffs", false);
    int cmd_delay_ms = get_cfg_int(ctx, api, "cmd_delay_ms", 3300, 1000, 15000);
    int round_delay_sec = get_cfg_int(ctx, api, "round_delay_sec", 5, 3, 60);

    auto accounts = get_online_accounts(ctx, api, include_main);
    if (accounts.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ Нет онлайн-аккаунтов.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Проверяем, кто из наших аккаунтов админ в этом чате и кто является участником этой группы!
    auto admin_uids = get_chat_admin_uids(ctx, api, chat_id);
    auto member_uids = check_only ? std::unordered_set<long long>{} : get_chat_member_uids(ctx, api, chat_id);
    long long admin_uid = 0;
    int in_chat_cnt = 0;
    for (auto& a : accounts) {
        if (admin_uids.count(a.uid)) {
            a.is_admin = true;
            if (admin_uid == 0) admin_uid = a.uid;
        }
        if (!check_only && !member_uids.empty()) {
            a.in_chat = a.is_main || a.is_admin || (member_uids.count(a.uid) > 0);
        } else {
            a.in_chat = true;
        }
        if (a.in_chat) in_chat_cnt++;
    }
    if (!check_only && in_chat_cnt < 4) {
        api->c_reset(ctx);
        std::string msg = "❌ В этой группе нужно минимум 4 наших аккаунта-участника, сейчас найдено: " + std::to_string(in_chat_cnt);
        api->c_text(ctx, msg.c_str());
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    g_stop_flag.store(false);
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        g_state.running = true;
        g_state.chat_id = chat_id;
        g_state.bot_username = bot_user;
        g_state.target_dollars = target_dollars;
        g_state.rounds_done = 0;
        g_state.phase = "Проверка профилей и отключение баффов...";
        g_state.accounts = accounts;
        g_state.trace.clear();
    }
    add_trace("start v" + std::string(MODULE_VERSION) + " bot=@" + bot_user + " cid=" + std::to_string(chat_id) + " admin=" + std::to_string(admin_uid));
    edit_progress(ctx, api, chat_id, status_msg_id);

    // ── ЭТАП 1: Синхронная подготовка всех аккаунтов (язык -> 5с -> /profile -> баффы) ──
    prepare_all_accounts_sync(ctx, api, accounts, bot_user, disable_buffs, chat_id, status_msg_id);

    if (check_only || g_stop_flag.load()) {
        {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            g_state.running = false;
            g_state.phase = g_stop_flag.load() ? "Остановлено пользователем" : "Проверка завершена";
            g_state.accounts = accounts;
        }
        edit_progress(ctx, api, chat_id, status_msg_id);
        return;
    }

    // Проверяем, сколько аккаунтов в группе готовы к игре
    std::vector<size_t> ready_indices;
    for (size_t i = 0; i < accounts.size(); ++i) {
        if (accounts[i].in_chat && accounts[i].bot_ready && accounts[i].dollars >= 0) ready_indices.push_back(i);
    }
    if (ready_indices.size() < 4) {
        {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            g_state.running = false;
            g_state.phase = "Ошибка: готовых аккаунтов в группе меньше 4 (" + std::to_string(ready_indices.size()) + ")";
            g_state.accounts = accounts;
        }
        edit_progress(ctx, api, chat_id, status_msg_id);
        return;
    }

    // ── ЭТАП 2: Основной цикл раундов фарма ──────────────────────────────────
    long long main_reader_uid = accounts[0].uid;
    json bot_peer = "@" + bot_user;

    while (!g_stop_flag.load()) {
        // Собираем очередь тех, у кого < target_dollars
        std::vector<size_t> needy, helpers;
        for (size_t idx : ready_indices) {
            if (accounts[idx].dollars < target_dollars) needy.push_back(idx);
            else helpers.push_back(idx);
        }
        if (needy.empty()) break; // Все нафармлены!

        // Сортируем needy по возрастанию баланса (сначала у кого 0$, потом 10$)
        std::sort(needy.begin(), needy.end(), [&](size_t a, size_t b) {
            return accounts[a].dollars < accounts[b].dollars;
        });

        // Формируем четвёрку на этот раунд
        std::vector<size_t> squad;
        for (size_t idx : needy) {
            if (squad.size() < 4) squad.push_back(idx);
        }
        for (size_t idx : helpers) {
            if (squad.size() < 4) squad.push_back(idx);
        }
        if (squad.size() < 4) break;

        int round_num = 0;
        {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            round_num = g_state.rounds_done + 1;
            g_state.phase = "Раунд #" + std::to_string(round_num) + ": запуск /game@" + bot_user + "...";
        }
        edit_progress(ctx, api, chat_id, status_msg_id);

        // Запоминаем последние msg_id ДО начала раунда через лёгкий telegram.history.v1 (никогда не переполняется!)
        int pre_chat_id = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 5));
        std::unordered_map<long long, int> pre_join_dm_id;
        for (size_t idx : squad) {
            pre_join_dm_id[accounts[idx].uid] = latest_msg_id(get_dm_text_history(ctx, api, accounts[idx].uid, accounts[idx].bot_uid, 3));
        }

        // Отправляем /game@Bot в чат
        long long starter_uid = (admin_uid != 0) ? admin_uid : accounts[squad[0]].uid;
        std::string gerr;
        bool gok = send_text_as(ctx, api, starter_uid, chat_id, "/game@" + bot_user, &gerr);
        add_trace("R" + std::to_string(round_num) + " /game ok=" + std::to_string(gok) + (gerr.empty() ? "" : " " + gerr));
        edit_progress(ctx, api, chat_id, status_msg_id);

        // Ждём сообщение «Ведётся набор в игру» с кнопкой ?start=... (до 20 сек)
        std::string start_payload;
        for (int t = 0; t < 20 && !g_stop_flag.load(); ++t) {
            sleep_interruptible(1000);
            auto chat_msgs = get_raw_history(ctx, api, main_reader_uid, chat_id, 8);
            for (const auto& m : chat_msgs) {
                if (!m.is_object() || m.value("id", 0) <= pre_chat_id) continue;
                auto btns = extract_buttons(m);
                for (const auto& b : btns) {
                    if (!b.url.empty() && contains_ci_ascii(b.url, bot_user) && b.url.find("start=") != std::string::npos) {
                        start_payload = extract_start_payload(b.url);
                        break;
                    }
                }
                if (!start_payload.empty()) break;
            }
            if (!start_payload.empty()) break;
        }

        if (g_stop_flag.load()) break;
        if (start_payload.empty()) {
            set_phase("Раунд #" + std::to_string(round_num) + ": бот не ответил на /game, повтор через 5с...");
            edit_progress(ctx, api, chat_id, status_msg_id);
            sleep_interruptible(5000);
            continue;
        }

        // Заводим всех 4 игроков через /start <payload> в ЛС бота
        set_phase("Раунд #" + std::to_string(round_num) + ": вход 4 аккаунтов в игру...");
        edit_progress(ctx, api, chat_id, status_msg_id);

        for (size_t idx : squad) {
            if (g_stop_flag.load()) break;
            send_text_as(ctx, api, accounts[idx].uid, accounts[idx].bot_uid, "/start " + start_payload);
            sleep_interruptible(450);
        }
        if (g_stop_flag.load()) break;

        // Ждём подтверждения входа («Ты присоединился к игре!») через лёгкий telegram.history.v1
        std::unordered_map<long long, int> pre_start_dm_id = pre_join_dm_id;
        std::unordered_set<long long> joined;
        for (int t = 0; t < 15 && joined.size() < squad.size() && !g_stop_flag.load(); ++t) {
            sleep_interruptible(1000);
            for (size_t idx : squad) {
                long long uid = accounts[idx].uid;
                if (joined.count(uid)) continue;
                std::string jerr;
                auto dm = get_dm_text_history(ctx, api, uid, accounts[idx].bot_uid, 5, &jerr);
                if (!jerr.empty() && t == 1) add_trace("j_err " + accounts[idx].name + ":" + jerr);
                for (const auto& m : dm) {
                    if (!m.is_object() || m.value("out", false)) continue;
                    int mid = m.value("id", 0);
                    if (mid <= pre_join_dm_id[uid]) continue;
                    std::string txt = m.value("text", m.value("message", std::string{}));
                    if (is_joined_message(txt)) {
                        joined.insert(uid);
                        if (mid > pre_start_dm_id[uid]) pre_start_dm_id[uid] = mid;
                    }
                }
            }
        }
        if (g_stop_flag.load()) break;

        add_trace("R" + std::to_string(round_num) + " joined=" + std::to_string(joined.size()) + "/4");
        // Выдерживаем кулдаун 3+ сек перед /start@Bot
        sleep_interruptible(cmd_delay_ms);
        if (g_stop_flag.load()) break;

        // Запускаем игру (/start@Bot если есть админ, иначе просим в чат)
        if (admin_uid != 0) {
            set_phase("Раунд #" + std::to_string(round_num) + ": старт игры (/start@" + bot_user + ")...");
            std::string serr;
            bool sok = send_text_as(ctx, api, admin_uid, chat_id, "/start@" + bot_user, &serr);
            add_trace("R" + std::to_string(round_num) + " /start ok=" + std::to_string(sok) + (serr.empty() ? "" : " " + serr));
            edit_progress(ctx, api, chat_id, status_msg_id);
        } else {
            set_phase("Раунд #" + std::to_string(round_num) + ": ждём, пока админ напишет /start@" + bot_user + "...");
            edit_progress(ctx, api, chat_id, status_msg_id);
            send_text_as(ctx, api, main_reader_uid, chat_id,
                         "⏳ Все 4 аккаунта зашли! Админ, напишите /start@" + bot_user + " чтобы начать раунд.");
        }

        // Ждём НОВЫЕ сообщения с ролями («Твоя роль - ...») через лёгкий telegram.history.v1!
        // Ждём до 75с (на случай если /start@Bot не сработал и бот авто-стартанёт через 60с).
        // Если через 6с ролей нет и есть админ — пробуем также просто /start без @Bot!
        long long don_uid = 0;
        std::unordered_set<long long> got_role;
        int role_wait_sec = 75;
        bool tried_plain_start = false;
        for (int t = 0; t < role_wait_sec && !g_stop_flag.load(); ++t) {
            sleep_interruptible(1000);
            if (t == 6 && got_role.empty() && admin_uid != 0 && !tried_plain_start) {
                tried_plain_start = true;
                std::string serr2;
                bool sok2 = send_text_as(ctx, api, admin_uid, chat_id, "/start", &serr2);
                add_trace("R" + std::to_string(round_num) + " /start(plain) ok=" + std::to_string(sok2));
                edit_progress(ctx, api, chat_id, status_msg_id);
            }
            for (size_t idx : squad) {
                long long uid = accounts[idx].uid;
                if (got_role.count(uid)) continue;
                std::string dm_err;
                auto dm = get_dm_text_history(ctx, api, uid, accounts[idx].bot_uid, 5, &dm_err);
                if (!dm_err.empty() && t == 2) {
                    add_trace("dm_err " + accounts[idx].name + ": " + dm_err);
                }
                if (t == 10 && idx == squad[0]) {
                    int lm = latest_msg_id(dm);
                    std::string sample;
                    for (const auto& m : dm) {
                        if (m.is_object() && m.value("id", 0) == lm) {
                            sample = m.value("text", "");
                            if (sample.size() > 30) sample = sample.substr(0, 30);
                            break;
                        }
                    }
                    add_trace("peek " + accounts[idx].name + " pre=" + std::to_string(pre_start_dm_id[uid]) +
                              " lm=" + std::to_string(lm) + " [" + sample + "]");
                    edit_progress(ctx, api, chat_id, status_msg_id);
                }
                for (const auto& m : dm) {
                    if (!m.is_object() || m.value("out", false)) continue;
                    int mid = m.value("id", 0);
                    if (mid <= pre_start_dm_id[uid]) continue;
                    std::string txt = m.value("text", m.value("message", std::string{}));
                    if (is_role_message(txt)) {
                        got_role.insert(uid);
                        bool is_d = is_don_role(txt);
                        if (is_d) don_uid = uid;
                        add_trace("role " + accounts[idx].name + " don=" + std::to_string(is_d) + " mid=" + std::to_string(mid));
                        break;
                    }
                }
            }
            if (don_uid != 0 || got_role.size() >= squad.size()) break;
        }

        // Если нашли Дона — разово вытаскиваем инвайт-хэш из кнопки «Перейти в группу» (для обхода Архива!)
        if (don_uid != 0 && !g_stop_flag.load()) {
            long long don_bot_uid = 0;
            for (size_t idx : squad) {
                if (accounts[idx].uid == don_uid) { don_bot_uid = accounts[idx].bot_uid; break; }
            }
            if (don_bot_uid > 0) {
                auto raw_dm = get_raw_history(ctx, api, don_uid, don_bot_uid, 2);
                for (const auto& m : raw_dm) {
                    auto btns = extract_buttons(m);
                    for (const auto& b : btns) {
                        if (!b.url.empty()) {
                            std::string h = extract_invite_hash_from_url(b.url);
                            if (!h.empty()) {
                                std::lock_guard<std::mutex> lk(g_peer_cache_mtx);
                                g_arena_invite_hash = h;
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (g_stop_flag.load()) break;

        if (don_uid == 0) {
            std::string diag = "⚠️ [BakuFarm] Раунд #" + std::to_string(round_num) +
                               ": роль Дона не найдена (ролей=" + std::to_string(got_role.size()) + "/4)";
            set_phase(diag);
            edit_progress(ctx, api, chat_id, status_msg_id);
            send_text_as(ctx, api, main_reader_uid, chat_id, diag);
            sleep_interruptible(round_delay_sec * 1000);
            continue;
        }

        // Определяем, кто ливает (/leave@Bot в ЧАТ):
        // • Если Дон без денег (< target), а среди остальных 3 мирных НИКТО не нуждается в деньгах — выходят минимум 2 мирных (выигрывает Дон, +10$).
        // • Иначе (у мирных есть нуждающиеся, или Дон уже с деньгами) — выходит Дон (выигрывают 3 мирных, по +10$).
        size_t don_idx = squad[0];
        int peaceful_needy = 0;
        std::vector<size_t> peaceful_squad;
        for (size_t idx : squad) {
            if (accounts[idx].uid == don_uid) {
                don_idx = idx;
            } else {
                peaceful_squad.push_back(idx);
                if (accounts[idx].dollars < target_dollars) peaceful_needy++;
            }
        }
        bool don_needs = accounts[don_idx].dollars < target_dollars;

        // Ждём наступления утра («Утро: 1» / «Сейчас самое время обсудить» / «Странно, этой ночью...»)
        // ИЛИ «Голосование завершено» в ЛС Дона, но не дольше 68с (ночь в Баку длится ровно 60с!)
        int pre_morning_chat_id = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 5));
        int pre_morning_don_dm = latest_msg_id(get_dm_text_history(ctx, api, don_uid, accounts[don_idx].bot_uid, 3));
        add_trace("wait morning: don=" + accounts[don_idx].name + " pre_c=" + std::to_string(pre_morning_chat_id) + " pre_d=" + std::to_string(pre_morning_don_dm));
        set_phase("Раунд #" + std::to_string(round_num) + ": Дон — " + accounts[don_idx].name + ", ждём Утро: 1 (~60с)...");
        edit_progress(ctx, api, chat_id, status_msg_id);

        bool morning_arrived = false;
        std::string morning_src = "timeout68s";
        long long wait_start_ts = static_cast<long long>(std::time(nullptr));
        int tick = 0;
        while (!g_stop_flag.load() && (static_cast<long long>(std::time(nullptr)) - wait_start_ts) < 68) {
            sleep_interruptible(2000);
            tick++;
            // 1. Проверяем чат группы (лёгкий telegram.history.v1)
            auto cmsgs = get_chat_text_history(ctx, api, chat_id, 10);
            for (const auto& m : cmsgs) {
                if (!m.is_object() || m.value("id", 0) <= pre_morning_chat_id) continue;
                std::string txt = m.value("text", m.value("message", std::string{}));
                if (is_morning_message(txt)) {
                    morning_arrived = true;
                    morning_src = "chat mid=" + std::to_string(m.value("id", 0));
                    break;
                }
            }
            if (morning_arrived) break;

            // 2. Дублирующий триггер: «Голосование завершено» в ЛС Дона приходит в ту же секунду, что и Утро: 1!
            auto dmsgs = get_dm_text_history(ctx, api, don_uid, accounts[don_idx].bot_uid, 3);
            for (const auto& m : dmsgs) {
                if (!m.is_object() || m.value("out", false) || m.value("id", 0) <= pre_morning_don_dm) continue;
                std::string txt = m.value("text", m.value("message", std::string{}));
                if (contains_str(txt, "Голосование завершено") || contains_str(txt, "линчевал")) {
                    morning_arrived = true;
                    morning_src = "don_dm mid=" + std::to_string(m.value("id", 0));
                    break;
                }
            }
            if (morning_arrived) break;

            if (tick % 10 == 0) {
                add_trace("waiting " + std::to_string(static_cast<long long>(std::time(nullptr)) - wait_start_ts) + "s c=" + std::to_string(latest_msg_id(cmsgs)) + " d=" + std::to_string(latest_msg_id(dmsgs)));
                edit_progress(ctx, api, chat_id, status_msg_id);
            }
        }
        if (g_stop_flag.load()) break;
        add_trace("morning! src=" + morning_src);
        edit_progress(ctx, api, chat_id, status_msg_id);

        // После «Утро: 1» ждём 3с и сразу пишем /leave@Bot в чат группы!
        sleep_interruptible(cmd_delay_ms);
        if (g_stop_flag.load()) break;

        int pre_leave_chat_id = latest_msg_id(get_chat_text_history(ctx, api, chat_id, 3));

        if (don_needs && peaceful_needy == 0) {
            set_phase("Раунд #" + std::to_string(round_num) + ": Утро! Дон (" + accounts[don_idx].name + ") фармит — выходят 2 мирных!");
            edit_progress(ctx, api, chat_id, status_msg_id);
            std::string lerr;
            int left_ok = 0;
            size_t need_leave = std::min<size_t>(2, peaceful_squad.size());
            for (size_t pi = 0; pi < need_leave && !g_stop_flag.load(); ++pi) {
                if (send_text_as(ctx, api, accounts[peaceful_squad[pi]].uid, chat_id, "/leave@" + bot_user, &lerr)) left_ok++;
                if (pi + 1 < need_leave) sleep_interruptible(1200);
            }
            if (left_ok >= 2) {
                accounts[don_idx].dollars += 10;
            } else {
                std::string diag = "⚠️ [BakuFarm] ошибка /leave мирных (" + std::to_string(left_ok) + "/2): " + lerr;
                set_phase(diag);
                edit_progress(ctx, api, chat_id, status_msg_id);
                send_text_as(ctx, api, main_reader_uid, chat_id, diag);
            }
        } else {
            set_phase("Раунд #" + std::to_string(round_num) + ": Утро! Ливает Дон (" + accounts[don_idx].name + ") — мирные +10$!");
            edit_progress(ctx, api, chat_id, status_msg_id);
            std::string lerr;
            bool lok = send_text_as(ctx, api, don_uid, chat_id, "/leave@" + bot_user, &lerr);
            add_trace("leave don=" + accounts[don_idx].name + " ok=" + std::to_string(lok) + (lerr.empty() ? "" : " err=" + lerr));
            if (lok) {
                for (size_t pidx : peaceful_squad) {
                    accounts[pidx].dollars += 10;
                }
            } else {
                std::string diag = "⚠️ [BakuFarm] ошибка /leave от Дона (" + accounts[don_idx].name + "): " + lerr;
                set_phase(diag);
                edit_progress(ctx, api, chat_id, status_msg_id);
                send_text_as(ctx, api, main_reader_uid, chat_id, diag);
            }
        }

        // Ждём «Игра окончена!» (до 10с) через лёгкий telegram.history.v1
        for (int gt = 0; gt < 10 && !g_stop_flag.load(); ++gt) {
            sleep_interruptible(1000);
            auto cmsgs = get_chat_text_history(ctx, api, chat_id, 8);
            bool over = false;
            for (const auto& m : cmsgs) {
                if (m.is_object() && m.value("id", 0) > pre_leave_chat_id &&
                    is_game_over_message(m.value("text", m.value("message", std::string{})))) {
                    over = true;
                    break;
                }
            }
            if (over) break;
        }

        {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            g_state.rounds_done++;
            g_state.accounts = accounts;
            g_state.phase = "Раунд #" + std::to_string(g_state.rounds_done) + " завершён, пауза " + std::to_string(round_delay_sec) + "с...";
        }
        edit_progress(ctx, api, chat_id, status_msg_id);
        sleep_interruptible(round_delay_sec * 1000);
    }

    // Финал
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        g_state.running = false;
        g_state.accounts = accounts;
        g_state.phase = g_stop_flag.load() ? "Остановлено пользователем ⏹" : "Все аккаунты достигли цели! 🎉";
    }
    edit_progress(ctx, api, chat_id, status_msg_id);
}

static void cmd_bakubuffs(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    if (!koto::services::available(ctx, api, 122)) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ Нужен KoteLoader v0.4.25+ (Host 122).");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        if (g_state.running) {
            api->c_reset(ctx);
            api->c_text(ctx, "⚠️ BakuFarm уже занят! Остановить: .stopbakufarm");
            api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
            return;
        }
    }

    long long chat_id = api->chat_id ? api->chat_id(ctx) : 0;
    int status_msg_id = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    const char* raw_args = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw_args ? trim_str(raw_args) : "";
    int bot_num = (arg == "2" || contains_ci_ascii(arg, "black1")) ? 2 : 1;
    std::string bot_user = (bot_num == 2) ? BOT_BAKU_2 : BOT_BAKU_1;
    bool include_main = get_cfg_bool(ctx, api, "include_main", true);

    auto accounts = get_online_accounts(ctx, api, include_main);
    if (accounts.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "❌ Нет онлайн-аккаунтов.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    g_stop_flag.store(false);
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        g_state.running = true;
        g_state.chat_id = chat_id;
        g_state.bot_username = bot_user;
        g_state.target_dollars = get_cfg_int(ctx, api, "target_dollars", 20, 10, 10000);
        g_state.rounds_done = 0;
        g_state.phase = "Отключение зелёных баффов на всех аккаунтах...";
        g_state.accounts = accounts;
    }
    edit_progress(ctx, api, chat_id, status_msg_id);

    prepare_all_accounts_sync(ctx, api, accounts, bot_user, /*disable_buffs=*/true, chat_id, status_msg_id);

    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        g_state.running = false;
        g_state.accounts = accounts;
        g_state.phase = g_stop_flag.load() ? "Остановлено ⏹" : "Отключение баффов завершено ✅";
    }
    edit_progress(ctx, api, chat_id, status_msg_id);
}

static void cmd_stopbakufarm(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    g_stop_flag.store(true);
    api->c_reset(ctx);
    api->c_text(ctx, "⏹ Сигнал остановки BakuFarm отправлен.");
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_bakufarmstat(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    std::string html;
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        if (g_state.accounts.empty()) {
            html = "ℹ️ BakuFarm ещё не запускался в этой сессии.";
        } else {
            html = build_status_text(g_state);
        }
    }
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    int mid = static_cast<int>(api->msg_id ? api->msg_id(ctx) : 0);
    if (api->is_outgoing && api->is_outgoing(ctx) && mid > 0) {
        json req = {{"chat_id", cid}, {"msg_id", mid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
        koto::services::call(ctx, api, "telegram.messages.edit.v1", req.dump());
    } else {
        json req = {{"chat_id", cid}, {"text", html}, {"parse_mode", "html"}, {"no_webpage", true}};
        koto::services::call(ctx, api, "telegram.messages.send.v1", req.dump());
    }
}

static const koto_setting_field SETTINGS[] = {
    {
        "target_dollars",
        "[ru] Целевой баланс долларов на каждый аккаунт (по умолчанию 20) [en] Target dollar balance per account (default 20)",
        KOTO_FIELD_INT,
        "20",
        nullptr
    },
    {
        "include_main",
        "[ru] Участвовать основой вместе с твинками (1 = да, 0 = только твинки) [en] Include main account along with twins (1 = yes, 0 = twins only)",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    },
    {
        "disable_buffs",
        "[ru] Автоматически отключать зелёные баффы во время .bakufarm (по умолч. 0 — используй .bakubuffs) [en] Auto-disable green buffs during .bakufarm (default 0 — use .bakubuffs)",
        KOTO_FIELD_BOOL,
        "0",
        nullptr
    },
    {
        "cmd_delay_ms",
        "[ru] Пауза перед командами боту в мс (по умолчанию 3300 из-за 3с кд бота) [en] Delay between bot commands in ms (default 3300)",
        KOTO_FIELD_INT,
        "3300",
        nullptr
    },
    {
        "bot_action_delay_ms",
        "[ru] Пауза в мс между действиями в ЛС бота (язык, /profile, выкл. баффов; по умолч. 5200 из-за защиты бота) [en] Delay in ms between bot DM actions (default 5200)",
        KOTO_FIELD_INT,
        "5200",
        nullptr
    },
    {
        "round_delay_sec",
        "[ru] Пауза между раундами после /leave в секундах (по умолчанию 5) [en] Delay between rounds after /leave in seconds (default 5)",
        KOTO_FIELD_INT,
        "5",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"bakufarm",     &cmd_bakufarm,     KOTO_LEVEL_OWNER, "[ru] Автофарм долларов в Mafia Baku 1/2 через твинков (.bakufarm [1|2] [цель_$] | check [1|2]) [en] Auto-farm dollars in Mafia Baku 1/2 with twins", "[1|2] [цель_$]"},
    {"bfarm",        &cmd_bakufarm,     KOTO_LEVEL_OWNER, "[ru] Алиас для .bakufarm [en] Alias for .bakufarm", "[1|2] [цель_$]"},
    {"bakubuffs",    &cmd_bakubuffs,    KOTO_LEVEL_OWNER, "[ru] Отдельно отключить все зелёные баффы (🟢 ON) на всех аккаунтах (.bakubuffs [1|2]) [en] Disable all green buffs across all accounts", "[1|2]"},
    {"bbuffs",       &cmd_bakubuffs,    KOTO_LEVEL_OWNER, "[ru] Алиас для .bakubuffs [en] Alias for .bakubuffs", "[1|2]"},
    {"stopbakufarm", &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Остановить автофарм BakuFarm [en] Stop BakuFarm", nullptr},
    {"bakufarmstop", &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Алиас для .stopbakufarm [en] Alias for .stopbakufarm", nullptr},
    {"bfarmstop",    &cmd_stopbakufarm, KOTO_LEVEL_OWNER, "[ru] Алиас для .stopbakufarm [en] Alias for .stopbakufarm", nullptr},
    {"bakufarmstat", &cmd_bakufarmstat, KOTO_LEVEL_OWNER, "[ru] Показать статус и балансы BakuFarm [en] Show BakuFarm status and balances", nullptr},
    {"bfarmstat",    &cmd_bakufarmstat, KOTO_LEVEL_OWNER, "[ru] Алиас для .bakufarmstat [en] Alias for .bakufarmstat", nullptr}
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Автофарм долларов в Mafia Baku Black 1 & 2 (@MafiaBakuBlackBot / @MafiaBakuBlack1Bot) через твинков: авто-настройка языка, отключение баффов, очередь фарма, умный /leave Дона или мирных. [en] Mafia Baku Black 1 & 2 auto-farm with twins.",
    MODULE_VERSION,
    122,
    KOTO_MOD_NO_TWIN,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr,
    0,
    nullptr,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/bakufarm.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
