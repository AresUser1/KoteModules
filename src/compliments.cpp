// compliments.cpp — Инлайн-комплименты для девушек с защитой от флуда и управлением списком (C++ ABI 3).
// Портирован из @Scp079Modules Compliments (v4.0.0) в KoteLoader C++ ABI 3.
// Команды: .ilike [all | @username | id | reply], .cmp [set|add|del|list|export|reset]

#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using Json = nlohmann::json;

namespace {

constexpr const char* KV_CUSTOM = "cmp_custom_list_v1";
constexpr const char* DEFAULT_FINAL_RU = "И САМАЯ ЛУЧШАЯ НА СВЕТЕ ❤️";
constexpr const char* DEFAULT_FINAL_EN = "AND THE VERY BEST IN THE WORLD ❤️";

static const std::vector<std::string> DEFAULT_COMPLIMENTS = {
    "🌺 красивая", "🪴 заботливая", "👐 добрая", "🎓 умная",
    "💫 трогательная", "✨ изумительная", "🌹 прелестная", "☁️ мечтательная",
    "🫂 понимающая", "🗣 дружелюбная", "🤍 искренняя", "🌸 безупречная",
    "😊 ласковая", "😻 симпатичная", "🦄 сказочная", "🎨 креативная",
    "☀️ весёлая", "🔥 обалденная", "⚡ яркая", "🕊 ангельская",
    "💘 шикарная", "⭐ незабываемая", "😎 неповторимая", "🧸 очаровательная",
    "🥺 милая", "🍬 привлекательная"
};

static const std::vector<std::string> DEFAULT_COMPLIMENTS_EN = {
    "🌺 beautiful", "🪴 caring", "👐 kind", "🎓 smart",
    "💫 touching", "✨ amazing", "🌹 lovely", "☁️ dreamy",
    "🫂 understanding", "🗣 friendly", "🤍 sincere", "🌸 flawless",
    "😊 affectionate", "😻 cute", "🦄 magical", "🎨 creative",
    "☀️ cheerful", "🔥 stunning", "⚡ radiant", "🕊 angelic",
    "💘 gorgeous", "⭐ unforgettable", "😎 one of a kind", "🧸 charming",
    "🥺 sweet", "🍬 attractive"
};

static const std::vector<std::string>& default_compliments(bool en) {
    return en ? DEFAULT_COMPLIMENTS_EN : DEFAULT_COMPLIMENTS;
}

static std::mutex g_anim_mu;
static std::unordered_map<std::string, bool> g_running;
static std::unordered_map<std::string, bool> g_skip;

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

static std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim_s(line);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

static std::vector<std::string> load_custom_list(koto_ctx* ctx, const koto_api* api) {
    std::vector<std::string> out;
    if (!api->db_get) return out;
    std::vector<char> buf(65536, 0);
    int n = api->db_get(ctx, KV_CUSTOM, buf.data(), (int)buf.size() - 1);
    if (n <= 0) return out;
    auto j = Json::parse(buf.data(), buf.data() + n, nullptr, false);
    if (j.is_array()) {
        for (const auto& v : j) {
            if (v.is_string()) {
                std::string s = trim_s(v.get<std::string>());
                if (!s.empty()) out.push_back(std::move(s));
            }
        }
    }
    return out;
}

static void save_custom_list(koto_ctx* ctx, const koto_api* api, const std::vector<std::string>& lines) {
    if (!api->db_set) return;
    Json arr = Json::array();
    for (const auto& l : lines) arr.push_back(l);
    std::string d = arr.dump();
    api->db_set(ctx, KV_CUSTOM, d.c_str());
}

static std::string get_cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (!api->cfg_get) return def;
    char buf[256] = {0};
    int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
    return (n > 0 && buf[0]) ? std::string(buf) : std::string(def);
}

static void send_self(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

static void cmd_ilike(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long sender_uid = api->sender_id ? api->sender_id(ctx) : (api->get_me ? api->get_me(ctx) : 0);

    std::string raw = api->cmd_args ? trim_s(api->cmd_args(ctx)) : "";
    std::string low = to_lower_s(raw);

    bool is_all = (low == "all" || low == "все" || low == "всем");
    long long target_uid = 0;
    std::string target_name;

    if (!is_all) {
        if (!raw.empty()) {
            std::string arg = raw;
            if (arg[0] == '@') arg = arg.substr(1);
            bool all_dig = !arg.empty();
            for (char c : arg) if (!std::isdigit((unsigned char)c)) { all_dig = false; break; }
            if (all_dig) target_uid = std::atoll(arg.c_str());
            else if (api->resolve) target_uid = api->resolve(ctx, arg.c_str());
        } else if (api->reply_sender_id) {
            target_uid = api->reply_sender_id(ctx);
        } else {
            is_all = true;
        }
        if (!is_all && target_uid <= 0) {
            if (raw.empty()) {
                is_all = true;
            } else {
                api->c_reset(ctx);
                api->c_fmt(ctx, en ? "❌ Could not find the specified user." : "❌ Не удалось найти указанного пользователя.", KOTO_ENT_BOLD);
                send_self(ctx, api);
                return;
            }
        }
        if (!is_all && target_uid > 0) {
            target_name = koto_utils::get_user_first_name(api, ctx, target_uid);
            if (target_name.empty()) target_name = koto_utils::get_user_name(api, ctx, target_uid);
            if (target_name.empty()) target_name = "ID " + std::to_string(target_uid);
        }
    }

    api->c_reset(ctx);
    if (is_all) {
        api->c_fmt(ctx, en ? "I have something to say..." : "Я должен кое-что сказать...", KOTO_ENT_BOLD);
    } else {
        std::string url = "tg://user?id=" + std::to_string(target_uid);
        api->c_url(ctx, target_name.c_str(), url.c_str());
        api->c_text(ctx, en ? ", I have something to say..." : ", я должен кое-что сказать...");
    }

    std::string cb = "cmp:open:" + std::to_string(is_all ? 0LL : target_uid) + ":" + std::to_string(sender_uid);
    if (api->c_button) {
        api->c_button(ctx, en ? "💌 Open" : "💌 Открыть", cb.c_str(), 1);
    }
    send_self(ctx, api);
}

static void render_cmp_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    auto custom = load_custom_list(ctx, api);
    bool is_custom = !custom.empty();
    size_t count = is_custom ? custom.size() : default_compliments(en).size();
    std::string mode = get_cfg_str(ctx, api, "mode", "append");
    std::string delay = get_cfg_str(ctx, api, "delay", "1.2");

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "💌 Compliments — List Manager\n\n" : "💌 Compliments — управление списком\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "• Active list: " : "• Активный список: ");
    api->c_fmt(ctx, is_custom ? (en ? "custom" : "свой") : (en ? "default" : "стандартный"), KOTO_ENT_CODE);
    api->c_text(ctx, (" (" + std::to_string(count) + (en ? " lines)\n" : " строк)\n")).c_str());
    api->c_text(ctx, en ? "• Mode: " : "• Режим: ");
    api->c_fmt(ctx, mode.c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en ? " | Delay: " : " | Задержка: ");
    api->c_fmt(ctx, (delay + (en ? "s\n\n" : "с\n\n")).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, en
        ? "Commands:\n• .cmp set — reply to text or .txt\n• .cmp add <text> — add line(s)\n• .cmp del <num> — delete line\n• .cmp list — show numbered list\n• .cmp export — export to .txt\n• .cmp reset — restore default"
        : "Команды:\n• .cmp set — реплай на текст или .txt\n• .cmp add <текст> — добавить строки\n• .cmp del <номер> — удалить строку\n• .cmp list — показать список\n• .cmp export — экспорт в .txt\n• .cmp reset — вернуть стандартный");
    if (api->c_button) {
        api->c_button(ctx, en ? "📄 Export .txt" : "📄 Экспорт .txt", "cmp:mgr:export", 1);
        api->c_button(ctx, en ? "♻️ Reset" : "♻️ Сбросить", "cmp:mgr:reset", 0);
        api->c_button(ctx, en ? "🚫 Close" : "🚫 Закрыть", "cmp:mgr:close", 1);
    }
}

static void cmd_cmp(koto_ctx* ctx, const koto_api* api) {
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string raw = api->cmd_args ? trim_s(api->cmd_args(ctx)) : "";

    if (raw.empty()) {
        render_cmp_panel(ctx, api);
        send_self(ctx, api);
        return;
    }

    size_t sp = raw.find_first_of(" \t\r\n");
    std::string sub = to_lower_s(sp == std::string::npos ? raw : raw.substr(0, sp));
    std::string rest = sp == std::string::npos ? "" : trim_s(raw.substr(sp + 1));

    if (sub == "set") {
        std::string payload = rest;
        if (payload.empty()) {
            if (api->reply_text) {
                const char* rt = api->reply_text(ctx);
                if (rt && rt[0]) payload = rt;
            }
            if (payload.empty() && api->reply_file) {
                std::vector<unsigned char> fb(65536, 0);
                long long n = api->reply_file(ctx, fb.data(), (int)fb.size() - 1);
                if (n > 0) payload.assign(reinterpret_cast<char*>(fb.data()), (size_t)n);
            }
        }
        auto lines = split_lines(payload);
        api->c_reset(ctx);
        if (lines.empty()) {
            api->c_fmt(ctx, en ? "❌ No valid lines found." : "❌ Не найдено ни одной непустой строки.", KOTO_ENT_BOLD);
        } else {
            save_custom_list(ctx, api, lines);
            std::string msg = (en ? "✅ Custom list updated (" : "✅ Свой список обновлён (") +
                              std::to_string(lines.size()) + (en ? " lines)." : " строк).");
            api->c_fmt(ctx, msg.c_str(), KOTO_ENT_BOLD);
        }
        send_self(ctx, api);
        return;
    }

    if (sub == "add") {
        auto add_lines = split_lines(rest);
        api->c_reset(ctx);
        if (add_lines.empty()) {
            api->c_fmt(ctx, en ? "❌ Usage: .cmp add <text>" : "❌ Использование: .cmp add <текст>", KOTO_ENT_BOLD);
        } else {
            auto cur = load_custom_list(ctx, api);
            for (auto& l : add_lines) cur.push_back(std::move(l));
            save_custom_list(ctx, api, cur);
            std::string msg = (en ? "✅ Added " : "✅ Добавлено строк: ") + std::to_string(add_lines.size()) +
                              (en ? ". Total: " : ". Всего в своём списке: ") + std::to_string(cur.size());
            api->c_fmt(ctx, msg.c_str(), KOTO_ENT_BOLD);
        }
        send_self(ctx, api);
        return;
    }

    if (sub == "del") {
        auto cur = load_custom_list(ctx, api);
        api->c_reset(ctx);
        if (cur.empty()) {
            api->c_text(ctx, en ? "ℹ️ Custom list is empty." : "ℹ️ Свой список пуст.");
            send_self(ctx, api);
            return;
        }
        int idx = std::atoi(rest.c_str());
        if (idx < 1 || idx > (int)cur.size()) {
            api->c_text(ctx, ((en ? "❌ Valid range: 1–" : "❌ Неверный номер. Допустимо: 1–") + std::to_string(cur.size())).c_str());
            send_self(ctx, api);
            return;
        }
        std::string removed = cur[idx - 1];
        cur.erase(cur.begin() + (idx - 1));
        save_custom_list(ctx, api, cur);
        api->c_text(ctx, ((en ? "🗑️ Removed #" : "🗑️ Удалена строка #") + std::to_string(idx) + ": ").c_str());
        api->c_fmt(ctx, removed.c_str(), KOTO_ENT_CODE);
        send_self(ctx, api);
        return;
    }

    if (sub == "reset") {
        if (api->db_del) api->db_del(ctx, KV_CUSTOM);
        api->c_reset(ctx);
        api->c_fmt(ctx, ((en ? "♻️ Restored default list (" : "♻️ Возвращён стандартный список (") +
                         std::to_string(default_compliments(en).size()) + (en ? " lines)." : " строк).")).c_str(), KOTO_ENT_BOLD);
        send_self(ctx, api);
        return;
    }

    if (sub == "list") {
        auto custom = load_custom_list(ctx, api);
        const auto& active = custom.empty() ? default_compliments(en) : custom;
        api->c_reset(ctx);
        api->c_fmt(ctx, ((en ? "📋 Compliments (" : "📋 Комплименты (") +
                         std::string(custom.empty() ? (en ? "default" : "стандартный") : (en ? "custom" : "свой")) +
                         ", " + std::to_string(active.size()) + "):\n\n").c_str(), KOTO_ENT_BOLD);
        std::string body;
        for (size_t i = 0; i < active.size(); ++i) {
            std::string line = std::to_string(i + 1) + ". " + active[i] + "\n";
            if (body.size() + line.size() > 3600) { body += "...\n"; break; }
            body += line;
        }
        api->c_text(ctx, body.c_str());
        send_self(ctx, api);
        return;
    }

    if (sub == "export") {
        auto custom = load_custom_list(ctx, api);
        const auto& active = custom.empty() ? default_compliments(en) : custom;
        std::string content;
        for (const auto& l : active) content += l + "\n";
        long long cid = api->chat_id ? api->chat_id(ctx) : 0;
        api->c_reset(ctx);
        api->c_text(ctx, ((en ? "📄 Active compliments (" : "📄 Активный список комплиментов (") +
                          std::to_string(active.size()) + ")").c_str());
        if (api->c_send_bytes && cid != 0) {
            if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) api->delete_msg(ctx);
            api->c_send_bytes(ctx, cid, "compliments.txt",
                              reinterpret_cast<const unsigned char*>(content.data()), (int)content.size(), 0);
        } else {
            send_self(ctx, api);
        }
        return;
    }

    render_cmp_panel(ctx, api);
    send_self(ctx, api);
}

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    if (!api->cb_data) return;
    std::string data = api->cb_data(ctx) ? api->cb_data(ctx) : "";
    if (data.rfind("cmp:", 0) != 0) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::vector<std::string> parts;
    std::stringstream ss(data);
    std::string tok;
    while (std::getline(ss, tok, ':')) parts.push_back(tok);
    if (parts.size() < 3) return;

    if (parts[1] == "mgr") {
        if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Owner only" : "Только для владельца", 1);
            return;
        }
        if (parts[2] == "close") {
            if (api->cb_answer) api->cb_answer(ctx, "OK", 0);
            if (api->delete_msg) api->delete_msg(ctx);
            return;
        }
        if (parts[2] == "reset") {
            if (api->db_del) api->db_del(ctx, KV_CUSTOM);
            if (api->cb_answer) api->cb_answer(ctx, en ? "♻️ Reset" : "♻️ Сброшено", 0);
            render_cmp_panel(ctx, api);
            if (api->c_edit) api->c_edit(ctx, 0);
            return;
        }
        if (parts[2] == "export") {
            auto custom = load_custom_list(ctx, api);
            const auto& active = custom.empty() ? default_compliments(en) : custom;
            std::string content;
            for (const auto& l : active) content += l + "\n";
            long long cid = api->chat_id ? api->chat_id(ctx) : 0;
            if (api->cb_answer) api->cb_answer(ctx, en ? "📄 Exported" : "📄 Экспортировано", 0);
            if (api->c_send_bytes && cid != 0) {
                api->c_reset(ctx);
                api->c_text(ctx, "📄 compliments.txt");
                api->c_send_bytes(ctx, cid, "compliments.txt",
                                  reinterpret_cast<const unsigned char*>(content.data()), (int)content.size(), 0);
            }
            return;
        }
        return;
    }

    long long target_uid = std::atoll(parts[2].c_str());
    long long sender_uid = parts.size() >= 4 ? std::atoll(parts[3].c_str()) : 0;
    long long clicker = api->sender_id ? api->sender_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;
    std::string anim_key = std::to_string(mid) + ":" + std::to_string(target_uid);

    if (parts[1] == "close") {
        if (target_uid != 0 && clicker != target_uid && clicker != sender_uid && !api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Only sender or recipient can close." : "Закрыть может только отправитель или получатель.", 1);
            return;
        }
        if (api->cb_answer) api->cb_answer(ctx, "OK", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }

    if (parts[1] == "skip") {
        {
            std::lock_guard<std::mutex> lk(g_anim_mu);
            g_skip[anim_key] = true;
        }
        if (api->cb_answer) api->cb_answer(ctx, en ? "Skipped ⏩" : "Пропущено до конца ⏩", 0);
        return;
    }

    if (parts[1] != "open") return;

    if (target_uid != 0 && clicker != target_uid && clicker != sender_uid && !api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
        if (api->cb_answer) api->cb_answer(ctx, en ? "This button is not for you 👀" : "Эта кнопка не для тебя 👀", 1);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_anim_mu);
        if (g_running[anim_key]) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Animation is already running ⏳" : "Анимация уже идёт ⏳", 0);
            return;
        }
        g_running[anim_key] = true;
        g_skip[anim_key] = false;
    }

    if (api->cb_answer) api->cb_answer(ctx, "💌", 0);

    auto custom = load_custom_list(ctx, api);
    std::vector<std::string> items = custom.empty() ? default_compliments(en) : custom;
    std::string mode = to_lower_s(get_cfg_str(ctx, api, "mode", "append"));
    double delay_s = std::clamp(std::atof(get_cfg_str(ctx, api, "delay", "1.2").c_str()), 0.5, 4.0);
    int delay_ms = (int)(delay_s * 1000.0);
    bool do_shuffle = get_cfg_str(ctx, api, "shuffle", "0") == "1";
    int max_items = std::atoi(get_cfg_str(ctx, api, "max_items", "0").c_str());
    bool allow_skip = get_cfg_str(ctx, api, "allow_skip", "1") != "0";
    std::string final_line = get_cfg_str(ctx, api, "final_line", "");
    if (final_line.empty() || (en && final_line == DEFAULT_FINAL_RU)) {
        final_line = en ? DEFAULT_FINAL_EN : DEFAULT_FINAL_RU;
    }

    if (do_shuffle) {
        std::mt19937 rng((unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
        std::shuffle(items.begin(), items.end(), rng);
    }
    if (max_items > 0 && (int)items.size() > max_items) {
        items.resize((size_t)max_items);
    }

    bool is_all = (target_uid == 0);
    const char* intro[3] = {
        en ? (is_all ? "Every girl in this chat..." : "You...")
           : (is_all ? "Каждая девушка в этом чате..." : "Ты..."),
        en ? (is_all ? "Every girl in this chat is wonderful..." : "You... are wonderful...")
           : (is_all ? "Каждая девушка в этом чате прекрасна..." : "Ты... прекрасная..."),
        en ? (is_all ? "Every girl in this chat is wonderful, and also each of them is:" : "You... are wonderful, and also...")
           : (is_all ? "Каждая девушка в этом чате прекрасна, а ещё каждая из них:" : "Ты... прекрасная, а ещё...")
    };
    const std::string header = intro[2];
    std::string skip_cb = "cmp:skip:" + std::to_string(target_uid) + ":" + std::to_string(sender_uid);
    std::string close_cb = "cmp:close:" + std::to_string(target_uid) + ":" + std::to_string(sender_uid);

    auto is_skipped = [&]() {
        std::lock_guard<std::mutex> lk(g_anim_mu);
        return g_skip[anim_key];
    };

    auto push_frame = [&](const std::string& text, bool final_frame) {
        api->c_reset(ctx);
        api->c_text(ctx, text.c_str());
        if (api->c_button) {
            if (final_frame) api->c_button(ctx, en ? "🚫 Close" : "🚫 Закрыть", close_cb.c_str(), 1);
            else if (allow_skip) api->c_button(ctx, "⏩", skip_cb.c_str(), 1);
        }
        if (api->c_edit) api->c_edit(ctx, 0);
    };

    for (int i = 0; i < 3 && !is_skipped(); ++i) {
        push_frame(intro[i], false);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }

    std::string acc = header;
    for (size_t i = 0; i < items.size() && !is_skipped(); ++i) {
        if (mode == "replace") {
            push_frame(header + "\n\n" + items[i], false);
        } else {
            if (acc.size() + items[i].size() + 2 < 3600) acc += "\n" + items[i];
            push_frame(acc, false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }

    // Финальный кадр со всем списком + финальной строкой
    std::string full = header;
    for (const auto& l : items) {
        if (full.size() + l.size() + 64 < 3700) full += "\n" + l;
    }
    if (!final_line.empty()) full += "\n\n" + final_line;
    push_frame(full, true);

    {
        std::lock_guard<std::mutex> lk(g_anim_mu);
        g_running.erase(anim_key);
        g_skip.erase(anim_key);
    }
}

static const koto_setting_field SETTINGS[] = {
    {"mode", "[ru] Режим анимации (append / replace) [en] Animation mode (append / replace)", KOTO_FIELD_STR, "append", nullptr},
    {"delay", "[ru] Задержка между кадрами в сек (0.5–4.0) [en] Delay between frames in sec (0.5–4.0)", KOTO_FIELD_STR, "1.2", nullptr},
    {"shuffle", "[ru] Перемешивать список (0/1) [en] Shuffle list (0/1)", KOTO_FIELD_STR, "0", nullptr},
    {"max_items", "[ru] Макс. строк за анимацию (0 = все) [en] Max lines (0 = all)", KOTO_FIELD_INT, "0", nullptr},
    {"allow_skip", "[ru] Кнопка пропуска ⏩ (0/1) [en] Show skip button (0/1)", KOTO_FIELD_STR, "1", nullptr},
    {"final_line", "[ru] Финальная строка (пусто = стандартная) [en] Final line (empty = default)", KOTO_FIELD_STR, "", nullptr},
};

static const koto_command COMMANDS[] = {
    {"ilike", &cmd_ilike, KOTO_LEVEL_TRUSTED, "[ru] Отправить инлайн-комплимент. [en] Send inline compliment.", "[all | @username | id | reply]"},
    {"cmp", &cmd_cmp, KOTO_LEVEL_OWNER, "[ru] Управление списком комплиментов. [en] Manage compliments list.", "[set|add|del|list|export|reset]"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "compliments",
    "[ru] Инлайн-комплименты для девушек с защитой от флуда и управлением списком (by @Scp079Modules). [en] Inline compliments with animation, flood protection, and list manager.",
    "4.0.1",
    121,
    0,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    nullptr, 0,
    &on_callback,
    SETTINGS,
    sizeof(SETTINGS) / sizeof(SETTINGS[0]),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/dist/android-arm64-v8a/compliments.so"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
