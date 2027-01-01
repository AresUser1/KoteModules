// mafia_multitool.cpp — Мафия Мульти-Тул для Kotogram / KoteLoader (C++ ABI 3).
// Портирован из Python-модуля mafia_multitool.py (v1.2.6) с сохранением 1:1 логики:
// • Три модуля в одном: CombatMafia + TrueMafia + Baku + Koto + Mafioso
// • Поддержка мульти-аккаунтов (Main + Twins), заморозка твинков (.mfreeze)
// • Режим живых игроков (.mhuman) с имитацией пачек и задержек
// • Авто-голосование Combat (.mcombat, .mlast, .mprelast, .mvesh)
// • Регистрация (.mreg), скан ролей (.mrole), подтверждения линча (.mlike, .mdis)
// • Аналитика Baku (.mbaku) и KotoMafia (.mkgraf)
// Автор: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include <string>
#include <vector>
#include <set>
#include <map>
#include <sstream>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <thread>
#include <random>
#include <mutex>

static const char* MODULE_NAME = "mafia_multitool";
static const char* MODULE_VERSION = "1.8.2";

static const char* COMBAT_BOT = "CombatMafiaSOBot";
static const char* TRUE_BOT   = "TrueMafiaBlackBot";
static const char* BAKU_BOT   = "MafiaBakuBlackBot";
static const char* BAKU_BOT2  = "MafiaBakuBlack1Bot";
static const char* KOTO_BOT   = "KoteMafiaBot";
static const char* OSO_BOT    = "MafiososBot";
static const char* OSO_BOT2   = "mafiozi";

// ── Структура аккаунта (Main + Twins) ─────────────────────────────────────────
struct AccountInfo {
    long long uid = 0;
    std::string name;
    bool is_main = false;
    bool online = false;
    bool frozen = false;
};

// ── Вспомогательные функции парсинга JSON ─────────────────────────────────────
static std::string json_unescape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char next = s[++i];
            if (next == 'n') out += '\n';
            else if (next == 'r') out += '\r';
            else if (next == 't') out += '\t';
            else if (next == '"') out += '"';
            else if (next == '\\') out += '\\';
            else if (next == '/') out += '/';
            else { out += '\\'; out += next; }
        } else {
            out += s[i];
        }
    }
    return out;
}

static std::string json_get_string(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\":\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return "";
    size_t val_start = pos + needle.size();
    size_t val_end = val_start;
    while (val_end < obj.size()) {
        if (obj[val_end] == '"' && obj[val_end - 1] != '\\') break;
        val_end++;
    }
    if (val_end < obj.size()) {
        return json_unescape(obj.substr(val_start, val_end - val_start));
    }
    return "";
}

static long long json_get_int64(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return 0;
    size_t val_start = pos + needle.size();
    while (val_start < obj.size() && (obj[val_start] == ' ' || obj[val_start] == '\t')) val_start++;
    return std::atoll(obj.c_str() + val_start);
}

static bool json_get_bool(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return false;
    size_t val_start = pos + needle.size();
    while (val_start < obj.size() && (obj[val_start] == ' ' || obj[val_start] == '\t')) val_start++;
    return obj.compare(val_start, 4, "true") == 0;
}

// ── Кнопка из истории или сообщения ───────────────────────────────────────────
struct MsgButton {
    std::string text;
    std::string data;
    std::string url;
    int row = 0;
    int col = 0;
};

// ── Сообщение из истории ──────────────────────────────────────────────────────
struct HistoryMessage {
    int id = 0;
    long long sender_id = 0;
    long long chat_id = 0;
    int date = 0;
    bool out = false;
    std::string text;
    std::vector<MsgButton> buttons;
};

static std::vector<MsgButton> parse_buttons_json(const std::string& bjson) {
    std::vector<MsgButton> res;
    size_t pos = 0;
    while ((pos = bjson.find('{', pos)) != std::string::npos) {
        size_t end_pos = bjson.find('}', pos);
        if (end_pos == std::string::npos) break;
        std::string obj = bjson.substr(pos, end_pos - pos + 1);
        MsgButton btn;
        btn.text = json_get_string(obj, "text");
        btn.data = json_get_string(obj, "data");
        btn.url = json_get_string(obj, "url");
        btn.row = (int)json_get_int64(obj, "row");
        btn.col = (int)json_get_int64(obj, "col");
        res.push_back(btn);
        pos = end_pos + 1;
    }
    return res;
}

static std::vector<HistoryMessage> parse_history_json(const std::string& hjson) {
    std::vector<HistoryMessage> res;
    size_t pos = 0;
    while ((pos = hjson.find("{\"id\":", pos)) != std::string::npos) {
        size_t end_pos = hjson.find("{\"id\":", pos + 6);
        std::string obj;
        if (end_pos != std::string::npos) {
            obj = hjson.substr(pos, end_pos - pos);
            pos = end_pos;
        } else {
            obj = hjson.substr(pos);
            pos = std::string::npos;
        }
        HistoryMessage m;
        m.id = (int)json_get_int64(obj, "id");
        m.sender_id = json_get_int64(obj, "sender_id");
        m.chat_id = json_get_int64(obj, "chat_id");
        m.date = (int)json_get_int64(obj, "date");
        m.out = json_get_bool(obj, "out");
        m.text = json_get_string(obj, "text");

        size_t bpos = obj.find("\"buttons\":[");
        if (bpos != std::string::npos) {
            size_t bend = obj.find(']', bpos);
            if (bend != std::string::npos) {
                m.buttons = parse_buttons_json(obj.substr(bpos + 10, bend - bpos - 9));
            }
        }
        res.push_back(m);
        if (pos == std::string::npos) break;
    }
    return res;
}

// ── Очистка и нормализация строк/ников ────────────────────────────────────────
static std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

static std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static char decode_math_cp(uint32_t cp) {
    static const struct { uint32_t start, end; char base; } r[] = {
        {0x1D400, 0x1D419, 'a'}, {0x1D41A, 0x1D433, 'a'}, // Bold
        {0x1D434, 0x1D44D, 'a'}, {0x1D44E, 0x1D467, 'a'}, // Italic
        {0x1D468, 0x1D481, 'a'}, {0x1D482, 0x1D49B, 'a'}, // Bold Italic
        {0x1D49C, 0x1D4B5, 'a'}, {0x1D4B6, 0x1D4CF, 'a'}, // Script
        {0x1D4D0, 0x1D4E9, 'a'}, {0x1D4EA, 0x1D503, 'a'}, // Bold Script
        {0x1D504, 0x1D51D, 'a'}, {0x1D51E, 0x1D537, 'a'}, // Fraktur
        {0x1D538, 0x1D551, 'a'}, {0x1D552, 0x1D56B, 'a'}, // Double-struck
        {0x1D56C, 0x1D585, 'a'}, {0x1D586, 0x1D59F, 'a'}, // Sans-serif
        {0x1D5A0, 0x1D5B9, 'a'}, {0x1D5BA, 0x1D5D3, 'a'}, // Sans-serif Bold
        {0x1D5D4, 0x1D5ED, 'a'}, {0x1D5EE, 0x1D607, 'a'}, // Sans-serif Italic
        {0x1D608, 0x1D621, 'a'}, {0x1D622, 0x1D63B, 'a'}, // Sans Bold Italic
        {0x1D63C, 0x1D655, 'a'}, {0x1D656, 0x1D66F, 'a'}, // Monospace
        {0x1D670, 0x1D689, 'a'}, {0x1D68A, 0x1D6A3, 'a'}, // Monospace
    };
    for (const auto& item : r) {
        if (cp >= item.start && cp <= item.end) {
            return (char)(item.base + (cp - item.start) % 26);
        }
    }
    static const struct { uint32_t start, end; } d[] = {
        {0x1D7CE, 0x1D7D7}, {0x1D7D8, 0x1D7E1}, {0x1D7E2, 0x1D7EB},
        {0x1D7EC, 0x1D7F5}, {0x1D7F6, 0x1D7FF}
    };
    for (const auto& item : d) {
        if (cp >= item.start && cp <= item.end) {
            return (char)('0' + (cp - item.start));
        }
    }
    return 0;
}

static std::string normalize_small_caps_and_unicode(const std::string& str) {
    std::string out;
    size_t i = 0;
    while (i < str.size()) {
        unsigned char c = (unsigned char)str[i];
        if (c < 0x80) {
            out += (char)std::tolower(c);
            i++;
            continue;
        }
        if (i + 3 < str.size() && (unsigned char)str[i] == 0xF0 && (unsigned char)str[i+1] == 0x9D) {
            uint32_t b3 = (unsigned char)str[i+2];
            uint32_t b4 = (unsigned char)str[i+3];
            uint32_t cp = ((0xF0 & 0x07) << 18) | ((0x9D & 0x3F) << 12) | ((b3 & 0x3F) << 6) | (b4 & 0x3F);
            char mch = decode_math_cp(cp);
            if (mch) {
                out += mch;
                i += 4;
                continue;
            }
        }
        if (i + 2 < str.size() && (unsigned char)str[i] == 0xE1 && (unsigned char)str[i+1] == 0xB4) {
            unsigned char b3 = (unsigned char)str[i+2];
            char repl = 0;
            switch (b3) {
                case 0x80: repl = 'a'; break;
                case 0x84: repl = 'c'; break;
                case 0x85: repl = 'd'; break;
                case 0x87: repl = 'e'; break;
                case 0x8A: repl = 'j'; break;
                case 0x8B: repl = 'k'; break;
                case 0x8D: repl = 'm'; break;
                case 0x8F: repl = 'o'; break;
                case 0x98: repl = 'p'; break;
                case 0x9B: repl = 't'; break;
                case 0x9C: repl = 'u'; break;
                case 0xA1: repl = 'w'; break;
                case 0xA2: repl = 'z'; break;
            }
            if (repl) { out += repl; i += 3; continue; }
        }
        if (i + 1 < str.size() && (unsigned char)str[i] == 0xCA) {
            unsigned char b2 = (unsigned char)str[i+1];
            char repl = 0;
            switch (b2) {
                case 0x99: repl = 'b'; break;
                case 0x9C: repl = 'h'; break;
                case 0x9F: repl = 'l'; break;
                case 0x80: repl = 'r'; break;
                case 0x93: repl = 's'; break;
                case 0x8F: repl = 'y'; break;
            }
            if (repl) { out += repl; i += 2; continue; }
        }
        if (i + 1 < str.size() && (unsigned char)str[i] == 0xC9) {
            unsigned char b2 = (unsigned char)str[i+1];
            char repl = 0;
            switch (b2) {
                case 0xA2: repl = 'g'; break;
                case 0xAA: repl = 'i'; break;
                case 0xB4: repl = 'n'; break;
            }
            if (repl) { out += repl; i += 2; continue; }
        }
        if (i + 1 < str.size() && (unsigned char)str[i] == 0xD0) {
            unsigned char b2 = (unsigned char)str[i+1];
            if (b2 >= 0x90 && b2 <= 0x9F) {
                out += (char)0xD0;
                out += (char)(b2 + 0x20);
                i += 2;
                continue;
            } else if (b2 >= 0xA0 && b2 <= 0xAF) {
                out += (char)0xD1;
                out += (char)(b2 - 0x20);
                i += 2;
                continue;
            } else if (b2 == 0x81) {
                out += (char)0xD1;
                out += (char)(b2);
                i += 2;
                continue;
            }
        }
        out += str[i];
        i++;
    }
    return out;
}

static std::vector<std::string> extract_core_tokens(const std::string& raw) {
    std::string s = normalize_small_caps_and_unicode(raw);
    std::vector<std::string> tokens;
    std::string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        bool is_letter_or_digit = false;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            is_letter_or_digit = true;
            cur += (char)c;
        } else if (c >= 0xC0 && i + 1 < s.size()) {
            unsigned char c2 = (unsigned char)s[i+1];
            if ((c == 0xD0 && c2 >= 0xB0) || (c == 0xD1 && c2 <= 0x9F) || (c == 0xD1 && c2 == 0x91)) {
                is_letter_or_digit = true;
                cur += (char)c;
                cur += (char)c2;
                i++;
            }
        }
        if (!is_letter_or_digit) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        }
    }
    if (!cur.empty()) {
        tokens.push_back(cur);
    }
    std::vector<std::string> filtered;
    for (const auto& t : tokens) {
        if (t == "kt" || t == "кт" || t == "defbykote" || t == "bot" || t == "net" || t == "team") continue;
        if (t.size() < 2) continue;
        bool all_digits = true;
        for (char ch : t) if (ch < '0' || ch > '9') { all_digits = false; break; }
        if (all_digits) continue;
        filtered.push_back(t);
    }
    return filtered;
}

// Строгая направленная проверка: ВСЕ значимые токены цели (target) должны присутствовать в candidate (кнопке).
// Пример: target="❄️ AT | Kitty 🥶" (["at","kitty"]) НЕ совпадёт с candidate="❄️ AT | Ⲇⲉⳝⳝυ 🥶" (["at"])!
static bool target_matches_candidate(const std::string& target, const std::string& candidate) {
    auto t1 = extract_core_tokens(target);
    auto t2 = extract_core_tokens(candidate);
    if (t1.empty() || t2.empty()) return false;

    auto token_matches = [](const std::string& a, const std::string& b) -> bool {
        if (a == b) return true;
        if (a.size() >= 4 && b.find(a) != std::string::npos) return true;
        if (b.size() >= 4 && a.find(b) != std::string::npos) return true;
        return false;
    };

    for (const auto& wt : t1) {
        bool found = false;
        for (const auto& wc : t2) {
            if (token_matches(wt, wc)) { found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}

static bool is_same_player(const std::string& name1, const std::string& name2) {
    return target_matches_candidate(name1, name2) && target_matches_candidate(name2, name1);
}

static std::string normalize_nick(std::string nick) {
    std::string norm = normalize_small_caps_and_unicode(nick);
    std::string out;
    for (size_t i = 0; i < norm.size(); ++i) {
        unsigned char c = (unsigned char)norm[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ') {
            out += (char)c;
        } else if (c >= 0xC0) {
            out += (char)c;
        } else if (c >= 0x80) {
            out += (char)c;
        }
    }
    std::string res;
    bool sp = false;
    for (char c : out) {
        if (c == ' ') {
            if (!sp && !res.empty()) { res += ' '; sp = true; }
        } else {
            res += c;
            sp = false;
        }
    }
    return trim(res);
}

static std::string clean_nick_baku(std::string nick) {
    size_t link_pos = nick.find("](tg://user?id=");
    if (link_pos != std::string::npos) {
        size_t close_pos = nick.find(')', link_pos);
        if (close_pos != std::string::npos) nick.erase(link_pos, close_pos - link_pos + 1);
    }
    while (!nick.empty() && (nick.front() == '[' || nick.front() == ']')) nick.erase(nick.begin());
    while (!nick.empty() && (nick.back() == '[' || nick.back() == ']')) nick.pop_back();

    const std::string heart = "\xF0\x9F\xAB\x80";
    size_t hp = 0;
    while ((hp = nick.find(heart, hp)) != std::string::npos) nick.erase(hp, heart.size());

    bool changed = true;
    while (changed) {
        changed = false;
        size_t s = nick.find_first_not_of(" \t\r\n");
        if (s != std::string::npos && s > 0) { nick.erase(0, s); changed = true; }
        const std::string blue = "\xF0\x9F\x94\xB5";
        const std::string red  = "\xF0\x9F\x94\xB4";
        if (nick.rfind(blue, 0) == 0) { nick.erase(0, blue.size()); changed = true; }
        else if (nick.rfind(red, 0) == 0) { nick.erase(0, red.size()); changed = true; }
    }

    static const std::vector<std::string> u_spaces = {
        "\xC2\xA0", "\xE2\x80\x80", "\xE2\x80\x81", "\xE2\x80\x82", "\xE2\x80\x83",
        "\xE2\x80\x84", "\xE2\x80\x85", "\xE2\x80\x86", "\xE2\x80\x87", "\xE2\x80\x88",
        "\xE2\x80\x89", "\xE2\x80\x8A", "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80"
    };
    for (const auto& sp : u_spaces) {
        size_t pos = 0;
        while ((pos = nick.find(sp, pos)) != std::string::npos) {
            nick.replace(pos, sp.size(), " ");
            pos += 1;
        }
    }

    std::string result;
    bool in_space = false;
    for (char c : nick) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!in_space && !result.empty()) { result += ' '; in_space = true; }
        } else {
            result += c;
            in_space = false;
        }
    }
    if (!result.empty() && result.back() == ' ') result.pop_back();
    return result;
}

static std::string normalize_nick_true(std::string nick) {
    static const std::vector<std::string> emojis = {
        "🕵️‍♂️","🕵️‍♀️","🕵️","👮‍♂️","👮‍♀️","👮","🤵🏻","🤵‍♂️","🤵‍♀️","🤵","👿","🐧","🤐","🚑","💌","💣","🔫"
    };
    for (const auto& e : emojis) {
        size_t pos = 0;
        while ((pos = nick.find(e, pos)) != std::string::npos) nick.erase(pos, e.size());
    }
    size_t p = 0;
    while ((p = nick.find("||")) != std::string::npos) nick.erase(p, 2);
    while ((p = nick.find('|')) != std::string::npos) nick.erase(p, 1);
    return normalize_nick(nick);
}

static std::string normalize_baku_btn(std::string text) {
    text = clean_nick_baku(text);
    return to_lower(text);
}

static int baku_match_score(const std::string& target_norm, const std::string& btn_norm) {
    if (target_norm.empty() || btn_norm.empty()) return 0;
    std::stringstream ss(target_norm);
    std::string w;
    int score = 0;
    while (ss >> w) {
        if (btn_norm.find(w) != std::string::npos) score++;
    }
    return score;
}

// ── Загрузка настроек модуля ──────────────────────────────────────────────────
struct Settings {
    long long tourney_chat_id = 0;
    long long arena_id = 0;
    bool enabled_combat = false;
    bool enabled_true = false;
    bool auto_role = false;
    bool auto_unknown = false;
    bool auto_pin_unknown = false;
    bool dedup_allies = true;
    std::string color_source = "auto"; // "auto", "main", "twins"
    int unknown_delay_sec = 10;        // 1..60 сек ожидания пересланных ролей/союзов
    int vote_delay_ms = 0;
    std::string active_bot = "auto"; // "auto", "combat", "true", "baku", "koto", "oso"
    std::string combat_mode = "last"; // "last", "prelast", "name"
    std::string combat_target_name;
    std::string combat_direction;

    bool human_mode = false;
    int human_instant = 0;
    int human_window_sec = 10;
    int human_batch_min = 2;
    int human_batch_max = 4;

    std::set<std::string> frozen_twins;
};

struct LynchCacheEntry {
    long long chat_id = 0;
    int msg_id = 0;
    time_t seen_at = 0;
    std::vector<MsgButton> buttons;
};

static std::mutex g_cache_mu;
static bool g_settings_cached = false;
static time_t g_settings_cached_at = 0;
static long long g_cached_combat_rev = -1;
static Settings g_cached_settings;
static std::map<long long, std::string> g_cached_colors;
static LynchCacheEntry g_lynch_cache;
static long long g_last_alive_chat = 0;
static long long g_last_alive_msg_id = 0;
static long long g_last_vote_chat = 0;
static long long g_last_vote_msg_id = 0;
static std::map<long long, long long> g_last_pm_vote_msg_by_uid;
static std::set<std::pair<long long, int>> g_auto_role_forwarded;
static std::map<std::string, time_t> g_allies_dedup_ts;

struct HumanSlotPlan {
    std::vector<int> delays_ms;
    size_t next_slot = 0;
    std::set<long long> done_uids;
    time_t created_at = 0;
};
static std::map<std::pair<long long, long long>, HumanSlotPlan> g_human_plans;

struct MroleRunState {
    std::set<long long> claimed_uids;
    std::set<long long> done_uids;
    int forwarded_count = 0;
    time_t created_at = 0;
};
static std::map<std::pair<long long, long long>, MroleRunState> g_mrole_runs;

struct AlivePlayerEntry {
    int num = 0;
    std::string color;
    std::string name;
};

struct KnownAllyEntry {
    std::string name;
    std::string role;
    time_t seen_at = 0;
};

struct UnknownTrackerState {
    bool waiting_first_alive = false;
    bool alive_captured = false;
    bool unknown_posted = false;
    bool handling_alive = false;
    time_t game_started_at = 0;
    time_t post_due_at = 0;
    long long alive_msg_id = 0;
    std::string my_color;
    std::vector<AlivePlayerEntry> alive_players;
    std::vector<KnownAllyEntry> known_allies;
};
static UnknownTrackerState g_unk;

static std::string normalize_bot_key(std::string key) {
    key = to_lower(trim(key));
    if (key == "combat" || key == "combatmafia" || key == "combatmafiasobot") return "combat";
    if (key == "true" || key == "truemafia" || key == "truemafiablackbot") return "true";
    if (key == "baku" || key == "mafiabaku" || key == "mafiabakublackbot") return "baku";
    if (key == "koto" || key == "kotomafia" || key == "kotemafiabot") return "koto";
    if (key == "oso" || key == "mafioso" || key == "mafiososbot" || key == "mafiozi") return "oso";
    if (key == "auto" || key == "авто") return "auto";
    return "";
}

static std::string bot_display_label(const std::string& key, bool en = false) {
    if (key == "combat") return "⚔️ Combat";
    if (key == "true")   return "🎩 TrueMafia";
    if (key == "baku")   return "🏙 Baku";
    if (key == "koto")   return "🐱 KotoMafia";
    if (key == "oso")    return "🕶 Mafioso";
    return en ? "🤖 Auto" : "🤖 Авто";
}

static Settings load_settings(koto_ctx* ctx, const koto_api* api) {
    Settings s;
    s.tourney_chat_id = api->db_get_int(ctx, "tourney_chat_id", 0);
    s.arena_id        = api->db_get_int(ctx, "arena_id", 0);
    s.enabled_combat  = api->db_get_int(ctx, "enabled_combat", 0) != 0;
    s.enabled_true    = api->db_get_int(ctx, "enabled_true", 0) != 0;
    s.auto_role         = api->db_get_int(ctx, "auto_role", 0) != 0;
    s.auto_unknown      = api->db_get_int(ctx, "auto_unknown", 0) != 0;
    s.auto_pin_unknown  = api->db_get_int(ctx, "auto_pin_unknown", 0) != 0;
    s.dedup_allies      = api->db_get_int(ctx, "dedup_allies", 1) != 0;
    s.unknown_delay_sec = (int)api->db_get_int(ctx, "unknown_delay_sec", 10);
    if (s.unknown_delay_sec < 1) s.unknown_delay_sec = 1;
    if (s.unknown_delay_sec > 60) s.unknown_delay_sec = 60;
    s.vote_delay_ms     = (int)api->db_get_int(ctx, "vote_delay_ms", 0);

    char buf[512];
    if (api->db_get(ctx, "active_bot", buf, sizeof(buf)) > 0) {
        std::string nb = normalize_bot_key(buf);
        if (!nb.empty()) s.active_bot = nb;
    }
    if (api->db_get(ctx, "combat_mode", buf, sizeof(buf)) > 0) s.combat_mode = buf;
    if (api->db_get(ctx, "combat_target_name", buf, sizeof(buf)) > 0) s.combat_target_name = buf;
    if (api->db_get(ctx, "combat_direction", buf, sizeof(buf)) > 0) s.combat_direction = buf;
    if (api->db_get(ctx, "color_source", buf, sizeof(buf)) > 0) {
        std::string cs = to_lower(trim(buf));
        if (cs == "main" || cs == "twins" || cs == "auto") s.color_source = cs;
    }

    s.human_mode       = api->db_get_int(ctx, "human_mode", 0) != 0;
    s.human_instant    = (int)api->db_get_int(ctx, "human_instant", 0);
    s.human_window_sec = (int)api->db_get_int(ctx, "human_window_sec", 10);
    s.human_batch_min  = (int)api->db_get_int(ctx, "human_batch_min", 2);
    s.human_batch_max  = (int)api->db_get_int(ctx, "human_batch_max", 4);

    char fbuf[4096];
    int flen = api->db_get(ctx, "frozen_twins", fbuf, sizeof(fbuf));
    if (flen > 0) {
        std::stringstream ss(std::string(fbuf, flen));
        std::string token;
        while (std::getline(ss, token, ',')) {
            token = trim(token);
            if (!token.empty()) s.frozen_twins.insert(token);
        }
    }
    long long combat_rev = api->db_get_int(ctx, "combat_state_rev", 0);
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        g_cached_settings = s;
        g_settings_cached = true;
        g_settings_cached_at = std::time(nullptr);
        g_cached_combat_rev = combat_rev;
    }
    return s;
}

static Settings load_settings_fast(koto_ctx* ctx, const koto_api* api) {
    time_t now = std::time(nullptr);
    long long combat_rev = api->db_get_int(ctx, "combat_state_rev", 0);
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (g_settings_cached && combat_rev == g_cached_combat_rev &&
            now >= g_settings_cached_at && (now - g_settings_cached_at) < 30) {
            return g_cached_settings;
        }
    }
    return load_settings(ctx, api);
}

static void save_settings(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    api->db_set_int(ctx, "tourney_chat_id", s.tourney_chat_id);
    api->db_set_int(ctx, "arena_id", s.arena_id);
    api->db_set_int(ctx, "enabled_combat", s.enabled_combat ? 1 : 0);
    api->db_set_int(ctx, "enabled_true", s.enabled_true ? 1 : 0);
    api->db_set_int(ctx, "auto_role", s.auto_role ? 1 : 0);
    api->db_set_int(ctx, "auto_unknown", s.auto_unknown ? 1 : 0);
    api->db_set_int(ctx, "auto_pin_unknown", s.auto_pin_unknown ? 1 : 0);
    api->db_set_int(ctx, "dedup_allies", s.dedup_allies ? 1 : 0);
    api->db_set_int(ctx, "unknown_delay_sec", s.unknown_delay_sec);
    api->db_set_int(ctx, "vote_delay_ms", s.vote_delay_ms);

    api->db_set(ctx, "active_bot", s.active_bot.c_str());
    api->db_set(ctx, "combat_mode", s.combat_mode.c_str());
    api->db_set(ctx, "combat_target_name", s.combat_target_name.c_str());
    api->db_set(ctx, "combat_direction", s.combat_direction.c_str());
    api->db_set(ctx, "color_source", s.color_source.c_str());

    api->db_set_int(ctx, "human_mode", s.human_mode ? 1 : 0);
    api->db_set_int(ctx, "human_instant", s.human_instant);
    api->db_set_int(ctx, "human_window_sec", s.human_window_sec);
    api->db_set_int(ctx, "human_batch_min", s.human_batch_min);
    api->db_set_int(ctx, "human_batch_max", s.human_batch_max);

    std::string fstr;
    for (const auto& name : s.frozen_twins) {
        if (!fstr.empty()) fstr += ",";
        fstr += name;
    }
    api->db_set(ctx, "frozen_twins", fstr.c_str());
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        g_cached_settings = s;
        g_settings_cached = true;
        g_settings_cached_at = std::time(nullptr);
    }
}

// ── Получение списка активных аккаунтов ───────────────────────────────────────
static std::vector<AccountInfo> get_all_accounts(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    std::vector<AccountInfo> res;
    char tbuf[16384];
    int tlen = api->get_twins_json ? api->get_twins_json(ctx, tbuf, sizeof(tbuf)) : 0;
    if (tlen > 0) {
        std::string json(tbuf, tlen);
        size_t pos = 0;
        while ((pos = json.find('{', pos)) != std::string::npos) {
            size_t end_pos = json.find('}', pos);
            if (end_pos == std::string::npos) break;
            std::string obj = json.substr(pos, end_pos - pos + 1);
            AccountInfo acc;
            acc.uid = json_get_int64(obj, "uid");
            acc.name = json_get_string(obj, "name");
            acc.is_main = json_get_bool(obj, "is_main");
            acc.online = json_get_bool(obj, "online");
            acc.frozen = (s.frozen_twins.count(acc.name) > 0 || s.frozen_twins.count(std::to_string(acc.uid)) > 0);
            res.push_back(acc);
            pos = end_pos + 1;
        }
    }
    if (res.empty()) {
        AccountInfo main_acc;
        main_acc.uid = api->get_me(ctx);
        char me_name[256];
        if (api->get_me_name(ctx, me_name, sizeof(me_name)) > 0) main_acc.name = me_name;
        else main_acc.name = "Main";
        main_acc.is_main = true;
        main_acc.online = true;
        main_acc.frozen = (s.frozen_twins.count(main_acc.name) > 0);
        res.push_back(main_acc);
    }
    return res;
}


static bool is_running_on_twin(koto_ctx* ctx, const koto_api* api) {
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (me <= 0 || !api->get_twins_json) return false;
    char tbuf[16384];
    int tlen = api->get_twins_json(ctx, tbuf, sizeof(tbuf));
    if (tlen <= 0) return false;
    std::string j(tbuf, tlen);
    size_t pos = 0;
    while ((pos = j.find('{', pos)) != std::string::npos) {
        size_t end_pos = j.find('}', pos);
        if (end_pos == std::string::npos) break;
        std::string obj = j.substr(pos, end_pos - pos + 1);
        if (json_get_int64(obj, "uid") == me) {
            return !json_get_bool(obj, "is_main");
        }
        pos = end_pos + 1;
    }
    return false;
}

static std::vector<AccountInfo> get_active_accounts(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    auto all = get_all_accounts(ctx, api, s);
    std::vector<AccountInfo> active;
    for (const auto& a : all) {
        if (!a.frozen && a.online) active.push_back(a);
    }
    return active;
}

static bool is_en_lang(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->setting_get) return false;
    char buf[32] = {};
    int n = api->setting_get(ctx, "app_language", buf, sizeof(buf));
    if (n <= 0) n = api->setting_get(ctx, "language", buf, sizeof(buf));
    if (n <= 0) return false;
    std::string lang = to_lower(std::string(buf, static_cast<size_t>(n)));
    return lang == "en" || lang == "english";
}

// ── Проверка нахождения в лог-чате ───────────────────────────────────────────
static bool check_tourney(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    long long cur = api->chat_id(ctx);
    // Если команда из терминала KoteLoader (cur == 0) или лог-чат не задан — разрешаем
    if (cur == 0 || s.tourney_chat_id == 0) return true;
    // Если лог-чат задан — разрешаем команды в лог-чате и в арене
    if (cur == s.tourney_chat_id || (s.arena_id != 0 && cur == s.arena_id)) return true;

    bool en = is_en_lang(ctx, api);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "❌ Command is only allowed in the tournament log chat or arena."
                        : "❌ Команда разрешена только в турнирном лог-чате или арене.");
    api->c_edit(ctx, 0);
    return false;
}

// ── Получение названия чата ──────────────────────────────────────────────────
static std::string get_chat_title(koto_ctx* ctx, const koto_api* api, long long cid) {
    if (cid == 0) return is_en_lang(ctx, api) ? "(not set)" : "(не задан)";
    char buf[4096];
    int len = api->chat_full_json ? api->chat_full_json(ctx, cid, buf, sizeof(buf)) : 0;
    if (len > 0) {
        std::string j(buf, len);
        std::string t = json_get_string(j, "title");
        if (!t.empty()) return t;
    }
    return "ID " + std::to_string(cid);
}

// ── Human scatter (per-twin real-time slot scheduler for sandbox IPC) ────────
// В песочнице :modsandbox twin_send/twin_click_button уходят хосту при возврате из команды.
// Поэтому при s.human_mode == true каждый аккаунт (основа + каждый активный твинк)
// берёт свой слот из общего плана пачек, спит ровно свою дельту, пушит ТОЛЬКО СВОЁ
// действие и сразу выходит → хост мгновенно выполняет клик/отправку по расписанию!
static int human_take_slot_delay_ms(koto_ctx* ctx, const koto_api* api,
                                    long long me_uid, size_t total_accounts,
                                    const Settings& s) {
    long long cur_chat = api->chat_id ? api->chat_id(ctx) : 0;
    long long cmd_mid  = api->msg_id ? api->msg_id(ctx) : 0;
    auto key = std::make_pair(cur_chat, cmd_mid);
    time_t now = std::time(nullptr);

    std::lock_guard<std::mutex> lk(g_cache_mu);
    for (auto it = g_human_plans.begin(); it != g_human_plans.end(); ) {
        if (now - it->second.created_at > 120) it = g_human_plans.erase(it);
        else ++it;
    }
    auto& plan = g_human_plans[key];
    if (plan.created_at == 0) {
        plan.created_at = now;
        size_t n = std::max<size_t>(1, total_accounts);
        int instant = std::max(0, s.human_instant);
        size_t imm = std::min<size_t>((size_t)instant, n);
        for (size_t i = 0; i < imm; ++i) plan.delays_ms.push_back(0);

        size_t rem = n - imm;
        if (rem > 0) {
            int bmin = std::max(1, s.human_batch_min);
            int bmax = std::max(bmin, s.human_batch_max);
            double window_ms = std::max(1000.0, (double)s.human_window_sec * 1000.0);
            std::mt19937 rng((unsigned)std::chrono::system_clock::now().time_since_epoch().count());
            std::uniform_int_distribution<int> bdist(bmin, bmax);
            std::uniform_int_distribution<int> intra_dist(90, 260);

            std::vector<size_t> batch_sizes;
            size_t left = rem;
            while (left > 0) {
                size_t sz = std::min<size_t>((size_t)bdist(rng), left);
                batch_sizes.push_back(sz);
                left -= sz;
            }
            // Минимум 2 пачки, если аккаунтов >= 2, чтобы никогда не уходили одной кучей
            if (batch_sizes.size() == 1 && rem >= 2) {
                size_t half = rem / 2;
                batch_sizes = { half, rem - half };
            }
            double step_ms = window_ms / (double)std::max<size_t>(1, batch_sizes.size());
            std::uniform_real_distribution<double> jdist(0.55, 1.0);
            for (size_t bi = 0; bi < batch_sizes.size(); ++bi) {
                int first_delay = (bi == 0 && imm == 0) ? 0 : (int)(step_ms * jdist(rng));
                for (size_t k = 0; k < batch_sizes[bi]; ++k) {
                    plan.delays_ms.push_back(k == 0 ? first_delay : intra_dist(rng));
                }
            }
        }
    }
    if (!plan.done_uids.insert(me_uid).second) return -1;
    size_t idx = plan.next_slot++;
    if (idx < plan.delays_ms.size()) return plan.delays_ms[idx];
    return 150;
}

static bool human_prepare_self_account(koto_ctx* ctx, const koto_api* api,
                                       const Settings& s,
                                       const std::vector<AccountInfo>& all_active,
                                       AccountInfo& out_self) {
    long long me_uid = api->get_me ? api->get_me(ctx) : 0;
    if (me_uid <= 0) return false;
    bool found = false;
    for (const auto& a : all_active) {
        if (a.uid == me_uid) { out_self = a; found = true; break; }
    }
    if (!found) return false;
    int delay_ms = human_take_slot_delay_ms(ctx, api, me_uid, all_active.size(), s);
    if (delay_ms < 0) return false;
    if (delay_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }
    return true;
}

template<typename F>
static void human_scatter(const std::vector<AccountInfo>& accounts, const Settings& s, F&& task_fn) {
    if (accounts.empty()) return;
    if (!s.human_mode) {
        for (const auto& acc : accounts) task_fn(acc);
        return;
    }

    int instant = s.human_instant;
    size_t imm_count = std::min((size_t)std::max(0, instant), accounts.size());
    for (size_t i = 0; i < imm_count; ++i) {
        task_fn(accounts[i]);
    }
    if (imm_count >= accounts.size()) return;

    std::vector<AccountInfo> deferred(accounts.begin() + imm_count, accounts.end());
    int bmin = std::max(1, s.human_batch_min);
    int bmax = std::max(bmin, s.human_batch_max);
    double window = std::max(1.0, (double)s.human_window_sec);

    std::vector<std::vector<AccountInfo>> batches;
    std::mt19937 rng((unsigned)std::chrono::system_clock::now().time_since_epoch().count());
    std::uniform_int_distribution<int> bdist(bmin, bmax);

    size_t idx = 0;
    while (idx < deferred.size()) {
        int sz = bdist(rng);
        size_t cur_end = std::min(idx + sz, deferred.size());
        batches.emplace_back(deferred.begin() + idx, deferred.begin() + cur_end);
        idx = cur_end;
    }

    size_t n = batches.size();
    double step = window / (double)n;
    for (size_t i = 0; i < n; ++i) {
        std::uniform_real_distribution<double> sdist(0.1, 0.9);
        double delay_sec = step * sdist(rng);
        if (delay_sec > 0.05) {
            std::this_thread::sleep_for(std::chrono::milliseconds((int)(delay_sec * 1000)));
        }
        for (const auto& acc : batches[i]) {
            task_fn(acc);
        }
    }
}

// ════════════════════════════════════════════════════════════════════════════
// КОМАНДЫ МОДУЛЯ
// ════════════════════════════════════════════════════════════════════════════

// ── .mset <tourney|arena> [id] ───────────────────────────────────────────────
static void cmd_mset(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string args = args_ptr ? trim(args_ptr) : "";
    std::stringstream ss(args);
    std::string param, id_str;
    ss >> param >> id_str;
    param = to_lower(param);

    if (param.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "Usage: .mset <param> [id]\n\n" : "Использование: .mset <параметр> [id]\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx, "• ");
        api->c_fmt(ctx, "tourney", KOTO_ENT_CODE);
        api->c_text(ctx, en ? " — log chat (control commands only from here)\n• " : " — лог-чат (команды управления только отсюда)\n• ");
        api->c_fmt(ctx, "arena", KOTO_ENT_CODE);
        api->c_text(ctx, en ? " — game arena for bots (combat, baku, true, koto)" : " — игровая арена для ботов (combat, baku, true, koto)");
        api->c_edit(ctx, 0);
        return;
    }

    long long target_chat = id_str.empty() ? api->chat_id(ctx) : std::atoll(id_str.c_str());
    if (param == "tourney") {
        s.tourney_chat_id = target_chat;
        save_settings(ctx, api, s);
        std::string title = get_chat_title(ctx, api, target_chat);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "✅ Log chat (tourney) set: " : "✅ Лог-чат (tourney) установлен: ");
        api->c_fmt(ctx, title.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, " (");
        api->c_fmt(ctx, std::to_string(target_chat).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, ")");
        api->c_edit(ctx, 0);
    } else if (param == "arena") {
        s.arena_id = target_chat;
        save_settings(ctx, api, s);
        std::string title = get_chat_title(ctx, api, target_chat);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "✅ Arena set: " : "✅ Арена установлена: ");
        api->c_fmt(ctx, title.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, " (");
        api->c_fmt(ctx, std::to_string(target_chat).c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, ")");
        api->c_edit(ctx, 0);
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Unknown parameter. Use tourney or arena." : "❌ Неизвестный параметр. Используйте tourney или arena.");
        api->c_edit(ctx, 0);
    }
}

// ── .mdelay [мс] ─────────────────────────────────────────────────────────────
static void cmd_mdelay(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string args = args_ptr ? trim(args_ptr) : "";
    if (args.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "⏱ Current voting delay: " : "⏱ Текущая задержка голосования: ");
        api->c_fmt(ctx, (std::to_string(s.vote_delay_ms) + (en ? " ms" : " мс")).c_str(), KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }
    int val = std::atoi(args.c_str());
    if (val < 0) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a number ≥ 0." : "❌ Укажите число ≥ 0.");
        api->c_edit(ctx, 0);
        return;
    }
    s.vote_delay_ms = val;
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "✅ Voting delay set: " : "✅ Задержка голосования установлена: ");
    api->c_fmt(ctx, (std::to_string(val) + (en ? " ms" : " мс")).c_str(), KOTO_ENT_BOLD);
    api->c_edit(ctx, 0);
}

// ── .mhuman [on|off|status|set ...] ──────────────────────────────────────────
static void cmd_mhuman(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string args = args_ptr ? trim(args_ptr) : "";
    std::stringstream ss(args);
    std::string sub;
    ss >> sub;
    sub = to_lower(sub);

    if (sub.empty() || sub == "status") {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🎭 Live Players Mode\n\n" : "🎭 Режим живых игроков\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? (s.human_mode ? "Status:   ✅ ON\n" : "Status:   ❌ OFF\n")
                            : (s.human_mode ? "Статус:   ✅ ВКЛЮЧЁН\n" : "Статус:   ❌ ВЫКЛЮЧЕН\n"));
        api->c_text(ctx, ((en ? "Instant:  " : "Мгновенно: ") + std::to_string(s.human_instant) + (en ? " acc.\n" : " акк.\n")).c_str());
        api->c_text(ctx, ((en ? "Window:   " : "Окно:      ") + std::to_string(s.human_window_sec) + (en ? " sec\n" : " сек\n")).c_str());
        api->c_text(ctx, ((en ? "Batch:    " : "Пачка:     ") + std::to_string(s.human_batch_min) + "–" +
                          std::to_string(s.human_batch_max) + (en ? " acc.\n\n" : " акк.\n\n")).c_str());
        api->c_text(ctx, en ? "Reg/vote/like/dis commands automatically mimic human players when enabled."
                            : "Команды рег/веш/лайк/диз автоматически имитируют живых игроков, когда режим ВКЛ.");
        api->c_edit(ctx, 0);
        return;
    }

    if (sub == "on") {
        s.human_mode = true;
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "✅ Live players mode " : "✅ Режим живых игроков ");
        api->c_fmt(ctx, en ? "ENABLED" : "ВКЛЮЧЁН", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }
    if (sub == "off") {
        s.human_mode = false;
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Live players mode " : "❌ Режим живых игроков ");
        api->c_fmt(ctx, en ? "DISABLED" : "ВЫКЛЮЧЕН", KOTO_ENT_BOLD);
        api->c_edit(ctx, 0);
        return;
    }
    if (sub == "set") {
        std::string p1, p2, p3;
        ss >> p1 >> p2 >> p3;
        p1 = to_lower(p1);
        if (p1 == "instant") {
            s.human_instant = std::max(0, std::atoi(p2.c_str()));
            save_settings(ctx, api, s);
            api->c_reset(ctx);
            api->c_text(ctx, ((en ? "✅ Instant: " : "✅ Мгновенно: ") + std::to_string(s.human_instant) + (en ? " acc." : " акк.")).c_str());
            api->c_edit(ctx, 0);
            return;
        }
        if (p1 == "window") {
            s.human_window_sec = std::max(1, std::atoi(p2.c_str()));
            save_settings(ctx, api, s);
            api->c_reset(ctx);
            api->c_text(ctx, ((en ? "✅ Window: " : "✅ Окно: ") + std::to_string(s.human_window_sec) + (en ? " sec." : " сек.")).c_str());
            api->c_edit(ctx, 0);
            return;
        }
        if (p1 == "batch") {
            int bmin = std::max(1, std::atoi(p2.c_str()));
            int bmax = std::max(bmin, std::atoi(p3.c_str()));
            s.human_batch_min = bmin;
            s.human_batch_max = bmax;
            save_settings(ctx, api, s);
            api->c_reset(ctx);
            api->c_text(ctx, ((en ? "✅ Batch: " : "✅ Пачка: ") + std::to_string(bmin) + "–" + std::to_string(bmax) + (en ? " acc." : " акк.")).c_str());
            api->c_edit(ctx, 0);
            return;
        }
    }

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "Usage:\n" : "Использование:\n", KOTO_ENT_BOLD);
    api->c_fmt(ctx, en ? ".mhuman on/off\n.mhuman status\n.mhuman set instant <N>\n.mhuman set window <sec>\n.mhuman set batch <min> <max>"
                       : ".mhuman on/off\n.mhuman status\n.mhuman set instant <N>\n.mhuman set window <сек>\n.mhuman set batch <min> <max>", KOTO_ENT_CODE);
    api->c_edit(ctx, 0);
}

static void add_btn(koto_ctx* ctx, const koto_api* api, const std::string& label, const std::string& cb, int new_row, int color) {
    if (api->c_button_ex) api->c_button_ex(ctx, label.c_str(), cb.c_str(), new_row, color, 0);
    else api->c_button(ctx, label.c_str(), cb.c_str(), new_row);
}

static bool call_combat_panel(koto_ctx* ctx, const koto_api* api, const std::string& action,
                              bool& out_running, bool& out_perm);

static void render_msettings(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    bool en = is_en_lang(ctx, api);
    auto accounts = get_all_accounts(ctx, api, s);

    std::string tourney_name = get_chat_title(ctx, api, s.tourney_chat_id);
    std::string arena_name   = get_chat_title(ctx, api, s.arena_id);

    std::string strat = s.combat_mode;
    if (s.combat_mode == "name") strat += " → " + s.combat_target_name;

    api->c_reset(ctx);
    api->c_fmt(ctx, ((en ? "⚙️ Mafia MultiTool v" : "⚙️ Мафия Мульти-Тул v") + std::string(MODULE_VERSION) + "\n\n").c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "Active bot: " : "Активный бот: ");
    api->c_fmt(ctx, (bot_display_label(s.active_bot, en) + "\n").c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, ("Combat:    " + std::string(en ? (s.enabled_combat ? "✅ ON" : "❌ OFF") : (s.enabled_combat ? "✅ ВКЛ" : "❌ ВЫКЛ")) + "\n").c_str());
    api->c_text(ctx, ("TrueMafia: " + std::string(en ? (s.enabled_true ? "✅ ON" : "❌ OFF") : (s.enabled_true ? "✅ ВКЛ" : "❌ ВЫКЛ")) + "\n").c_str());
    api->c_text(ctx, ((en ? "Auto-roles:   " : "Авто-роли:    ") + std::string(en ? (s.auto_role ? "✅ ON" : "❌ OFF") : (s.auto_role ? "✅ ВКЛ" : "❌ ВЫКЛ")) + "\n").c_str());
    auto color_src_label = [&](const std::string& cs) -> std::string {
        if (cs == "main")  return en ? "Main" : "Основа";
        if (cs == "twins") return en ? "Twins" : "Твинки";
        return en ? "Auto" : "Авто";
    };
    api->c_text(ctx, ((en ? "Auto-unknown: " : "Неизвестные:  ") + std::string(en ? (s.auto_unknown ? "✅ ON" : "❌ OFF") : (s.auto_unknown ? "✅ ВКЛ" : "❌ ВЫКЛ")) +
                      " (" + (en ? "color: " : "цвет: ") + color_src_label(s.color_source) +
                      ", " + std::to_string(s.unknown_delay_sec) + (en ? "s, pin: " : "с, закреп: ") +
                      std::string(s.auto_pin_unknown ? "✅" : "❌") + ")\n").c_str());
    api->c_text(ctx, ((en ? "Allies dedup: " : "Антидубль:    ") + std::string(en ? (s.dedup_allies ? "✅ ON" : "❌ OFF") : (s.dedup_allies ? "✅ ВКЛ" : "❌ ВЫКЛ")) + "\n\n").c_str());
    api->c_text(ctx, ((en ? "Strategy:  " : "Стратегия: ") + strat + "\n").c_str());
    api->c_text(ctx, ((en ? "Delay:     " : "Задержка:  ") + std::to_string(s.vote_delay_ms) + (en ? " ms\n\n" : " мс\n\n")).c_str());
    api->c_text(ctx, ((en ? "🎭 Live players: " : "🎭 Живые игроки: ") + std::string(en ? (s.human_mode ? "✅ ON" : "❌ OFF") : (s.human_mode ? "✅ ВКЛ" : "❌ ВЫКЛ")) + "\n").c_str());
    api->c_text(ctx, ((en ? "   Instant: " : "   Мгновенно: ") + std::to_string(s.human_instant) + (en ? " acc. | Window: " : " акк. | Окно: ") +
                      std::to_string(s.human_window_sec) + (en ? " sec\n" : " сек\n")).c_str());
    api->c_text(ctx, ((en ? "   Batch: " : "   Пачка: ") + std::to_string(s.human_batch_min) + "–" +
                      std::to_string(s.human_batch_max) + (en ? " acc.\n\n" : " акк.\n\n")).c_str());
    api->c_text(ctx, ((en ? "Log chat:  " : "Лог-чат:   ") + tourney_name + "\n").c_str());
    api->c_text(ctx, ((en ? "Arena:     " : "Арена:     ") + arena_name + "\n\n").c_str());
    api->c_fmt(ctx, en ? "Accounts:\n" : "Аккаунты:\n", KOTO_ENT_BOLD);
    for (const auto& a : accounts) {
        std::string icon = a.frozen ? "❄️" : (a.online ? "🟢" : "⚪");
        std::string line = "  " + icon + " " + a.name + (a.is_main ? (en ? " (Main)" : " (Основа)") : "") +
                           (a.frozen ? (en ? " [frozen]" : " [заморожен]") : "") + "\n";
        api->c_text(ctx, line.c_str());
    }
    api->c_text(ctx, en ? "\nSelect the active bot below (then .mlike / .mdis / .mrole work without an argument):"
                        : "\nВыбери активного бота ниже (тогда .mlike / .mdis / .mrole работают без аргумента):");

    auto bot_btn = [&](const char* key, const char* label, int new_row) {
        bool sel = (s.active_bot == key);
        std::string txt = sel ? (std::string("✅ ") + label) : std::string(label);
        add_btn(ctx, api, txt, std::string("mcfg:bot:") + key, new_row, sel ? KOTO_BTN_SUCCESS : KOTO_BTN_PRIMARY);
    };
    bot_btn("auto",   en ? "🤖 Auto" : "🤖 Авто",   1);
    bot_btn("combat", "⚔️ Combat", 0);
    bot_btn("true",   "🎩 True",   0);
    bot_btn("baku",   "🏙 Baku",   1);
    bot_btn("koto",   "🐱 Koto",   0);
    bot_btn("oso",    "🕶 Oso",    0);

    add_btn(ctx, api,
            en ? (s.enabled_combat ? "⚔️ Combat: ON" : "⚔️ Combat: OFF")
               : (s.enabled_combat ? "⚔️ Combat: ВКЛ" : "⚔️ Combat: ВЫКЛ"),
            "mcfg:combat", 1,
            s.enabled_combat ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            en ? (s.human_mode ? "🎭 Live: ON" : "🎭 Live: OFF")
               : (s.human_mode ? "🎭 Живые: ВКЛ" : "🎭 Живые: ВЫКЛ"),
            "mcfg:human", 0,
            s.human_mode ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);

    bool panel_on = false;
    bool panel_perm = true;
    call_combat_panel(ctx, api, "state", panel_on, panel_perm);
    add_btn(ctx, api,
            en ? (panel_on ? "🖥️ Mini-Bar: ON" : "🖥️ Mini-Bar: OFF")
               : (panel_on ? "🖥️ Мини-панель: ВКЛ" : "🖥️ Мини-панель: ВЫКЛ"),
            "mcfg:panel", 1,
            panel_on ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            en ? (s.auto_role ? "🕵️ Auto-roles: ON" : "🕵️ Auto-roles: OFF")
               : (s.auto_role ? "🕵️ Авто-роли: ВКЛ" : "🕵️ Авто-роли: ВЫКЛ"),
            "mcfg:autorole", 0,
            s.auto_role ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            en ? (s.auto_unknown ? "❓ Unknowns: ON" : "❓ Unknowns: OFF")
               : (s.auto_unknown ? "❓ Неизвестные: ВКЛ" : "❓ Неизвестные: ВЫКЛ"),
            "mcfg:autounknown", 1,
            s.auto_unknown ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            (en ? "🎨 Color: " : "🎨 Цвет: ") + color_src_label(s.color_source),
            "mcfg:colorsrc", 0,
            KOTO_BTN_PRIMARY);
    add_btn(ctx, api,
            (en ? "⏱ Wait: " : "⏱ Таймер: ") + std::to_string(s.unknown_delay_sec) + (en ? "s" : "с"),
            "mcfg:unkdelay", 0,
            KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            en ? (s.auto_pin_unknown ? "📌 Pin: ON" : "📌 Pin: OFF")
               : (s.auto_pin_unknown ? "📌 Закреп: ВКЛ" : "📌 Закреп: ВЫКЛ"),
            "mcfg:autopin", 1,
            s.auto_pin_unknown ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);
    add_btn(ctx, api,
            en ? (s.dedup_allies ? "🛡 Dedup: ON" : "🛡 Dedup: OFF")
               : (s.dedup_allies ? "🛡 Антидубль: ВКЛ" : "🛡 Антидубль: ВЫКЛ"),
            "mcfg:dedup", 0,
            s.dedup_allies ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT);

    add_btn(ctx, api, en ? "❄️ Freeze" : "❄️ Заморозка", "mcfg:freeze", 1, KOTO_BTN_PRIMARY);
    add_btn(ctx, api, en ? "❌ Close" : "❌ Закрыть", "mcfg:close", 0, KOTO_BTN_DANGER);
}

// ── .msettings ───────────────────────────────────────────────────────────────
static void cmd_msettings(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    Settings s = load_settings(ctx, api);
    render_msettings(ctx, api, s);
    api->c_edit(ctx, 0);
}

static void render_mfreeze(koto_ctx* ctx, const koto_api* api, const Settings& s) {
    bool en = is_en_lang(ctx, api);
    auto accounts = get_all_accounts(ctx, api, s);
    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "❄️ Twin Freeze Manager\n\n" : "❄️ Управление заморозкой твинков\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, en ? "Usage: " : "Использование: ");
    api->c_fmt(ctx, en ? ".mfreeze <name/nick>" : ".mfreeze <имя/ник>", KOTO_ENT_CODE);
    api->c_text(ctx, en ? "\n\nCurrent status:\n" : "\n\nТекущий статус:\n");
    for (const auto& a : accounts) {
        std::string icon = a.frozen ? "❄️" : "🟢";
        std::string st = en ? (a.frozen ? "frozen" : "active") : (a.frozen ? "заморожен" : "активен");
        api->c_text(ctx, ("• " + icon + " " + a.name + " — " + st + "\n").c_str());
    }

    // Инлайн-кнопки управления заморозкой для каждого аккаунта (по UID — компактно и безопасно до 64 байт)
    for (const auto& a : accounts) {
        std::string btn_label = (en ? (a.frozen ? "🟢 Unfreeze: " : "❄️ Freeze: ") : (a.frozen ? "🟢 Разморозить: " : "❄️ Заморозить: ")) + a.name;
        std::string cb = "mfz:toggle:" + (a.uid > 0 ? std::to_string(a.uid) : a.name);
        int color = a.frozen ? KOTO_BTN_SUCCESS : KOTO_BTN_PRIMARY;
        add_btn(ctx, api, btn_label, cb, 1, color);
    }

    add_btn(ctx, api, en ? "⚙️ Settings" : "⚙️ Настройки", "mcfg:open", 1, KOTO_BTN_DEFAULT);
    add_btn(ctx, api, en ? "❌ Close" : "❌ Закрыть", "mfz:close", 0, KOTO_BTN_DANGER);
}

// ── .mfreeze [имя/ник] ───────────────────────────────────────────────────────
static void cmd_mfreeze(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string target = args_ptr ? trim(args_ptr) : "";

    if (target.empty()) {
        render_mfreeze(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (s.frozen_twins.count(target) > 0) {
        s.frozen_twins.erase(target);
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "🟢 Account " : "🟢 Аккаунт ");
        api->c_fmt(ctx, target.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, en ? " unfrozen." : " разморожен.");
        api->c_edit(ctx, 0);
    } else {
        s.frozen_twins.insert(target);
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❄️ Account " : "❄️ Аккаунт ");
        api->c_fmt(ctx, target.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, en ? " frozen (ignores module commands)." : " заморожен (игнорирует команды модуля).");
        api->c_edit(ctx, 0);
    }
}

// ── Управление мини-панелью поверх окон (koto.overlay_bar.v1) ────────────────
static bool call_combat_panel(koto_ctx* ctx, const koto_api* api, const std::string& action,
                              bool& out_running, bool& out_perm) {
    out_running = false;
    out_perm = true;
    if (!api || !api->host_call_json) return false;
    std::string req = std::string("{\"action\":\"") + action + "\","
        "\"module\":\"mafia_multitool\","
        "\"title\":\"KoteLoader · Combat панель\","
        "\"title_en\":\"KoteLoader · Combat Bar\","
        "\"rev_key\":\"combat_state_rev\","
        "\"buttons\":["
            "{\"label\":\"Преласт\",\"label_en\":\"Prelast\",\"color\":\"accent\",\"set\":{\"enabled_combat\":1,\"combat_mode\":\"prelast\"},\"when\":{\"enabled_combat\":1,\"combat_mode\":\"prelast\"}},"
            "{\"label\":\"Ласт\",\"label_en\":\"Last\",\"color\":\"ok\",\"set\":{\"enabled_combat\":1,\"combat_mode\":\"last\"},\"when\":{\"enabled_combat\":1,\"combat_mode\":\"last\"}},"
            "{\"label\":\"Выкл\",\"label_en\":\"Off\",\"color\":\"danger\",\"set\":{\"enabled_combat\":0},\"when\":{\"enabled_combat\":0}}"
        "]}";
    char buf[2048] = {};
    int n = api->host_call_json(ctx, "koto.overlay_bar.v1", req.c_str(), buf, sizeof(buf));
    if (n <= 0) return false;
    std::string resp(buf, static_cast<size_t>(n));
    out_running = json_get_bool(resp, "running");
    out_perm = resp.find("\"permission\":false") == std::string::npos;
    return json_get_bool(resp, "ok");
}

// ── .mpanel [on|off] ─────────────────────────────────────────────────────────
static void cmd_mpanel(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = is_en_lang(ctx, api);
    const char* args_ptr = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    std::string action = "toggle";
    if (arg == "on" || arg == "вкл" || arg == "1") action = "show";
    else if (arg == "off" || arg == "выкл" || arg == "0") action = "hide";
    else if (arg == "status" || arg == "st") action = "state";

    bool running = false;
    bool perm = true;
    bool ok = call_combat_panel(ctx, api, action, running, perm);

    api->c_reset(ctx);
    if (!ok) {
        api->c_text(ctx, en
            ? "❌ Please update KoteLoader APK — host does not support overlay bar (koto.overlay_bar.v1)."
            : "❌ Обновите KoteLoader APK — хост не поддерживает мини-панель (koto.overlay_bar.v1).");
    } else if (!perm) {
        api->c_text(ctx, en
            ? "⚠️ Allow KoteLoader to display over other apps in Android Settings and run "
            : "⚠️ Разрешите KoteLoader «Отображение поверх других окон» в открывшихся настройках Android и повторите ");
        api->c_fmt(ctx, ".mpanel", KOTO_ENT_CODE);
    } else if (running) {
        api->c_text(ctx, en ? "🖥️ Combat mini-bar " : "🖥️ Мини-панель Combat ");
        api->c_fmt(ctx, en ? "ENABLED" : "ВКЛЮЧЕНА", KOTO_ENT_BOLD);
        api->c_text(ctx, en
            ? " (Prelast · Last · Off — drag anywhere on screen)."
            : " (Преласт · Ласт · Выкл — можно двигать по экрану).");
    } else {
        api->c_text(ctx, en ? "🖥️ Combat mini-bar " : "🖥️ Мини-панель Combat ");
        api->c_fmt(ctx, en ? "DISABLED" : "ВЫКЛЮЧЕНА", KOTO_ENT_BOLD);
        api->c_text(ctx, ".");
    }
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);
}

// ── .mcombat <on/off> ────────────────────────────────────────────────────────
static void cmd_mcombat(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";

    if (arg == "on") {
        s.enabled_combat = true;
        save_settings(ctx, api, s);
        auto active = get_active_accounts(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, (en
            ? ("✅ Combat auto-vote ENABLED. Active accounts: " + std::to_string(active.size()))
            : ("✅ Combat авто-голосование ВКЛЮЧЕНО. Активных аккаунтов: " + std::to_string(active.size()))).c_str());
        api->c_edit(ctx, 0);
    } else if (arg == "off") {
        s.enabled_combat = false;
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Combat auto-vote DISABLED." : "❌ Combat авто-голосование ВЫКЛЮЧЕНО.");
        api->c_edit(ctx, 0);
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify on or off: .mcombat on/off" : "❌ Укажите on или off: .mcombat on/off");
        api->c_edit(ctx, 0);
    }
}

// ── .mlast ───────────────────────────────────────────────────────────────────
static void cmd_mlast(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    s.combat_mode = "last";
    s.combat_target_name.clear();
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "🎯 Combat strategy: " : "🎯 Combat стратегия: ");
    api->c_fmt(ctx, en ? "Last enemy" : "Последний враг", KOTO_ENT_BOLD);
    api->c_edit(ctx, 0);
}

// ── .mprelast ────────────────────────────────────────────────────────────────
static void cmd_mprelast(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    s.combat_mode = "prelast";
    s.combat_target_name.clear();
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "🎯 Combat strategy: " : "🎯 Combat стратегия: ");
    api->c_fmt(ctx, en ? "Penultimate enemy" : "Предпоследний враг", KOTO_ENT_BOLD);
    api->c_edit(ctx, 0);
}

// ── .mvesh <имя> ─────────────────────────────────────────────────────────────
static void cmd_mvesh(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    const char* args_ptr = api->cmd_args(ctx);
    std::string target = args_ptr ? trim(args_ptr) : "";
    if (target.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a name: .mvesh <name>" : "❌ Укажите имя: .mvesh <имя>");
        api->c_edit(ctx, 0);
        return;
    }
    s.combat_mode = "name";
    s.combat_target_name = target;
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, en ? "🎯 Combat strategy: " : "🎯 Combat стратегия: ");
    api->c_fmt(ctx, ((en ? "Vote for " : "Голос в ") + target).c_str(), KOTO_ENT_BOLD);
    api->c_edit(ctx, 0);
}

// ── Безопасный резолв бота с повторными попытками ────────────────────────────
static long long safe_resolve_bot(koto_ctx* ctx, const koto_api* api, const std::string& username) {
    if (username.empty()) return 0;
    std::string u = to_lower(username);
    if (u.front() == '@') u = u.substr(1);

    // 1. Сначала пробуем динамический резолв через Telegram MTProto (кеширует access_hash)
    if (api && api->resolve) {
        long long id = api->resolve(ctx, u.c_str());
        if (id > 0) return id;
        id = api->resolve(ctx, username.c_str());
        if (id > 0) return id;
    }

    // 2. Известные fallback ID ботов
    if (u == "combatmafiasobot") return 1634167847LL;
    if (u == "mafiabakublackbot" || u == "mafiabakublack1bot") return 850550410LL;
    if (u == "truemafiablackbot" || u == "truemafiabot") return 731804554LL;
    if (u == "mafiososbot" || u == "mafiozi" || u == "mafioso" || u == "oso") return 5424831786LL;

    // 3. Повторные попытки резолва
    if (api && api->resolve) {
        for (int r = 0; r < 3; ++r) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            long long id = api->resolve(ctx, u.c_str());
            if (id > 0) return id;
        }
    }
    return 0;
}

// ── .mreg <ссылка или параметр> ──────────────────────────────────────────────
static void cmd_mreg(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }

    const char* args_ptr = api->cmd_args(ctx);
    std::string args = args_ptr ? trim(args_ptr) : "";
    if (args.empty()) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_fmt(ctx, en ? "❌ Specify a link or start parameter.\n\n" : "❌ Укажите ссылку или старт-параметр.\n\n", KOTO_ENT_BOLD);
            api->c_text(ctx, en
                ? "Examples:\n"
                  "  .mreg https://t.me/KoteMafiaBot?start=jointeam_-100123_orange\n"
                  "  .mreg https://t.me/CombatMafiaSOBot?start=vsrandom_-100123\n"
                  "  .mreg -1002404766570_1  (→ Baku)"
                : "Примеры:\n"
                  "  .mreg https://t.me/KoteMafiaBot?start=jointeam_-100123_orange\n"
                  "  .mreg https://t.me/CombatMafiaSOBot?start=vsrandom_-100123\n"
                  "  .mreg -1002404766570_1  (→ Baku)");
            api->c_edit(ctx, 0);
        }
        return;
    }

    std::string bot_username = BAKU_BOT;
    std::string start_param = args;

    // Парсим бот и параметр
    size_t qpos = args.find("?start=");
    if (qpos == std::string::npos) qpos = args.find("&start=");
    if (qpos != std::string::npos) {
        start_param = args.substr(qpos + 7);
        size_t bstart = args.rfind('/', qpos);
        if (bstart != std::string::npos) {
            bot_username = args.substr(bstart + 1, qpos - bstart - 1);
        } else {
            size_t astart = args.rfind('@', qpos);
            if (astart != std::string::npos) {
                bot_username = args.substr(astart + 1, qpos - astart - 1);
            } else {
                bot_username = args.substr(0, qpos);
            }
        }
    } else {
        if (args.rfind("jointeam", 0) == 0 || args.rfind("join_", 0) == 0) {
            bot_username = KOTO_BOT;
        } else if (args.find("combat") != std::string::npos || args.find("vsrandom") != std::string::npos || args.find("vsteam") != std::string::npos) {
            bot_username = COMBAT_BOT;
        }
    }

    // Очищаем bot_username от мусора (слеши, @, пробелы, ?)
    while (!bot_username.empty() && (bot_username.front() == '@' || bot_username.front() == '/' || bot_username.front() == ' ')) {
        bot_username.erase(bot_username.begin());
    }
    while (!bot_username.empty() && (bot_username.back() == '/' || bot_username.back() == '?' || bot_username.back() == ' ')) {
        bot_username.pop_back();
    }
    if (bot_username.empty()) bot_username = BAKU_BOT;

    auto accounts = get_active_accounts(ctx, api, s);
    if (accounts.empty()) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "❌ No active accounts (twins) for registration." : "❌ Нет активных аккаунтов (твинов) для регистрации.");
            api->c_edit(ctx, 0);
        }
        return;
    }

    if (!is_twin) {
        if (api->db_set) {
            api->db_set(ctx, "last_registered_bot", bot_username.c_str());
        }
        api->c_reset(ctx);
        api->c_text(ctx, (en
            ? ("⏳ Registering " + std::to_string(accounts.size()) + " accounts in @" + bot_username + " (" + start_param + ")...")
            : ("⏳ Регистрирую " + std::to_string(accounts.size()) + " аккаунтов в @" + bot_username + " (" + start_param + ")...")).c_str());
        api->c_edit(ctx, 0);
    }

    long long bot_peer_id = safe_resolve_bot(ctx, api, bot_username);
    if (bot_peer_id <= 0) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_fmt(ctx, en ? "❌ Registration error:\n" : "❌ Ошибка регистрации:\n", KOTO_ENT_BOLD);
            api->c_text(ctx, (en
                ? ("Failed to resolve bot ID for @" + bot_username + " (ID = 0).\n"
                   "⚠️ Sending cancelled to avoid spamming /start in the tournament chat!\n"
                   "💡 Send any message to @" + bot_username + " in PM and retry .mreg.")
                : ("Не удалось определить ID бота @" + bot_username + " (ID = 0).\n"
                   "⚠️ Отправка отменена, чтобы не спамить /start в турнирный чат!\n"
                   "💡 Напишите боту @" + bot_username + " любое сообщение в ЛС и повторите .mreg.")).c_str());
            api->c_edit(ctx, 0);
        }
        return;
    }

    if (s.human_mode) {
        AccountInfo self_acc;
        if (human_prepare_self_account(ctx, api, s, accounts, self_acc)) {
            std::string cmd = "/start " + start_param;
            api->twin_send(ctx, self_acc.uid, bot_peer_id, cmd.c_str());
        }
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, (en
                ? ("🎭 Live mode: sending /start in batches (" + std::to_string(accounts.size()) + " acc., " + std::to_string(s.human_window_sec) + "s window) → @" + bot_username)
                : ("🎭 Режим живых: /start уходит пачками (" + std::to_string(accounts.size()) + " акк., окно " + std::to_string(s.human_window_sec) + "с) → @" + bot_username)).c_str());
            api->c_edit(ctx, 0);
        }
        return;
    }

    int success_count = 0;
    human_scatter(accounts, s, [&](const AccountInfo& acc) {
        std::string cmd = "/start " + start_param;
        api->twin_send(ctx, acc.uid, bot_peer_id, cmd.c_str());
        success_count++;
    });

    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ /start sent from " + std::to_string(success_count) + " accounts → @" + bot_username)
        : ("✅ /start отправлен с " + std::to_string(success_count) + " аккаунтов → @" + bot_username)).c_str());
    api->c_edit(ctx, 0);
}

// ── .mbvesh <ник или номер> ──────────────────────────────────────────────────
static void cmd_mbvesh(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }

    const char* args_ptr = api->cmd_args(ctx);
    std::string target_raw = args_ptr ? trim(args_ptr) : "";
    if (target_raw.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a nickname or number: .mbvesh <nick/number/UID>" : "❌ Укажите ник или номер: .mbvesh <ник/номер/UID>");
        api->c_edit(ctx, 0);
        return;
    }

    auto accounts = get_active_accounts(ctx, api, s);
    if (accounts.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ No active accounts." : "❌ Нет активных аккаунтов.");
        api->c_edit(ctx, 0);
        return;
    }

    // Определяем целевой UID игрока, если указан прямой ID или имя одного из наших аккаунтов
    long long target_uid = 0;
    if (isdigit((unsigned char)target_raw[0])) {
        char* end_p = nullptr;
        long long parsed_id = std::strtoll(target_raw.c_str(), &end_p, 10);
        if (parsed_id > 1000000LL) target_uid = parsed_id;
    }
    if (target_uid == 0) {
        for (const auto& a : accounts) {
            if (is_same_player(a.name, target_raw)) {
                target_uid = a.uid;
                break;
            }
        }
    }
    std::string target_uid_str = (target_uid > 0) ? std::to_string(target_uid) : "";

    if (!is_twin) {
        api->c_reset(ctx);
        api->c_text(ctx, (en
            ? ("🗳 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku: voting for " + target_raw + " (" + std::to_string(accounts.size()) + " acc.)...")
            : ("🗳 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku: голос за " + target_raw + " (" + std::to_string(accounts.size()) + " акк.)...")).c_str());
        api->c_edit(ctx, 0);
    }

    long long bot_id = safe_resolve_bot(ctx, api, BAKU_BOT);
    if (bot_id <= 0) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_fmt(ctx, en ? "❌ Error: " : "❌ Ошибка: ", KOTO_ENT_BOLD);
            api->c_text(ctx, (en
                ? ("Failed to resolve bot ID for @" + std::string(BAKU_BOT) + ".")
                : ("Не удалось определить ID бота @" + std::string(BAKU_BOT) + ".")).c_str());
            api->c_edit(ctx, 0);
        }
        return;
    }

    std::vector<AccountInfo> run_accounts = accounts;
    if (s.human_mode) {
        AccountInfo self_acc;
        if (!human_prepare_self_account(ctx, api, s, accounts, self_acc)) return;
        run_accounts = { self_acc };
    }

    int voted_count = 0;
    std::string matched_target_name;
    // Извлекаем target_uid из callback вида "a:<game_id>:<target_uid>:vote:1"
    auto extract_baku_vote_uid = [](const std::string& cb) -> std::string {
        // Формат: a:10235144:7275906747:vote:1
        if (cb.find(":vote:") == std::string::npos) return "";
        size_t p1 = cb.find(':');
        if (p1 == std::string::npos) return "";
        size_t p2 = cb.find(':', p1 + 1);
        if (p2 == std::string::npos) return "";
        size_t p3 = cb.find(':', p2 + 1);
        if (p3 == std::string::npos || p3 <= p2 + 1) return "";
        std::string uid_part = cb.substr(p2 + 1, p3 - p2 - 1);
        for (char c : uid_part) if (c < '0' || c > '9') return "";
        return uid_part;
    };
    std::string locked_uid = target_uid_str;

    for (const auto& acc : run_accounts) {
        char hbuf[65536];
        int hlen = api->twin_get_history_json(ctx, acc.uid, bot_id, 0, 30, 0, hbuf, sizeof(hbuf));
        if (hlen <= 0) continue;

        auto msgs = parse_history_json(std::string(hbuf, hlen));
        int target_msg_id = 0;
        std::string target_btn_data;

        for (const auto& m : msgs) {
            if (m.buttons.empty()) continue;

            // В .mbvesh рассматриваем ТОЛЬКО сообщения дневного голосования (кнопки с ":vote:"),
            // чтобы никогда не нажимать старые ночные кнопки (":night:")!
            bool has_vote_btn = false;
            for (const auto& b : m.buttons) {
                if (b.data.find(":vote:") != std::string::npos) { has_vote_btn = true; break; }
            }
            if (!has_vote_btn) continue;

            int best_prio = 0;
            std::string best_data;
            std::string best_text;
            std::string t_norm = normalize_baku_btn(target_raw);

            for (const auto& btn : m.buttons) {
                if (btn.data.find(":vote:") == std::string::npos) continue;

                // Защита: нельзя голосовать за самого себя
                if (!btn.data.empty() && btn.data.find(std::to_string(acc.uid)) != std::string::npos) {
                    continue;
                }
                if (is_same_player(acc.name, btn.text)) {
                    continue;
                }

                int prio = 0;
                std::string cb_uid = extract_baku_vote_uid(btn.data);

                // 1. Точное совпадение по залоченному UID (из аргумента или уже найденному первым аккаунтом!)
                if (!locked_uid.empty() && cb_uid == locked_uid) {
                    prio = 1000;
                }

                // Если UID уже залочен — не голосуем за других игроков по случайному тексту!
                if (locked_uid.empty()) {
                    // 2. Точное совпадение нормализованного текста кнопки
                    std::string btn_norm = normalize_baku_btn(btn.text);
                    if (prio == 0 && !t_norm.empty() && btn_norm == t_norm) {
                        prio = 500;
                    }

                    // 3. Направленное строгое совпадение: ВСЕ токены цели должны быть в кнопке!
                    if (prio == 0 && target_matches_candidate(target_raw, btn.text)) {
                        prio = 300;
                    }

                    // 4. Полное вхождение нормализованной цели как подстроки
                    if (prio == 0 && !t_norm.empty() && btn_norm.find(t_norm) != std::string::npos) {
                        prio = 200;
                    }

                    // 5. Если аргумент — номер позиции в списке (напр. "4" или "4.")
                    if (prio == 0 && isdigit((unsigned char)target_raw[0]) && target_raw.size() <= 2) {
                        std::string pfx1 = target_raw + ".";
                        std::string pfx2 = target_raw + " ";
                        if (btn.text.rfind(pfx1, 0) == 0 || btn.text.rfind(pfx2, 0) == 0 ||
                            btn.text.find(" " + pfx1) != std::string::npos) {
                            prio = 100;
                        }
                    }
                }

                if (prio > best_prio) {
                    best_prio = prio;
                    best_data = btn.data;
                    best_text = btn.text;
                }
            }

            if (best_prio > 0) {
                target_msg_id = m.id;
                target_btn_data = best_data;
                if (locked_uid.empty()) {
                    std::string found_uid = extract_baku_vote_uid(best_data);
                    if (!found_uid.empty()) locked_uid = found_uid;
                }
                if (matched_target_name.empty()) matched_target_name = best_text;
                break;
            }
            // Берём только самое свежее сообщение дневного голосования!
            break;
        }

        if (target_msg_id != 0 && !target_btn_data.empty()) {
            api->twin_click_button(ctx, acc.uid, bot_id, target_msg_id, target_btn_data.c_str());
            voted_count++;
        }
    }

    if (!is_twin) {
        api->c_reset(ctx);
        std::string res_msg;
        if (s.human_mode) {
            res_msg = en
                ? ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku vote (live mode): voting in batches (" + std::to_string(accounts.size()) + " acc., " + std::to_string(s.human_window_sec) + "s)")
                : ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku vesh (режим живых): голосуем пачками (" + std::to_string(accounts.size()) + " акк., окно " + std::to_string(s.human_window_sec) + "с)");
        } else {
            res_msg = en
                ? ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Baku vote: voted from " + std::to_string(voted_count) + " acc.")
                : ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Baku vesh: проголосовало " + std::to_string(voted_count) + " акк.");
        }
        if (!matched_target_name.empty()) {
            res_msg += (en ? "\n🎯 Target: " : "\n🎯 Цель: ") + matched_target_name;
        }
        api->c_text(ctx, res_msg.c_str());
        api->c_edit(ctx, 0);
    }
}

static bool match_confirm_button(const MsgButton& btn, const std::string& target_bot, bool is_like);

// ── .mblike / .mbdis ─────────────────────────────────────────────────────────
static void baku_confirm(koto_ctx* ctx, const koto_api* api, const Settings& s, const std::string& action) {
    bool is_twin = is_running_on_twin(ctx, api);
    bool en = is_en_lang(ctx, api);
    long long arena_id = s.arena_id ? s.arena_id : api->chat_id(ctx);
    auto accounts = get_active_accounts(ctx, api, s);

    int target_msg_id = 0;
    std::string target_btn_data;
    long long rep_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;

    if (rep_id == 0) {
        time_t now = std::time(nullptr);
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (g_lynch_cache.chat_id == arena_id && g_lynch_cache.msg_id > 0 &&
            now >= g_lynch_cache.seen_at && (now - g_lynch_cache.seen_at) <= 60) {
            for (const auto& btn : g_lynch_cache.buttons) {
                if (match_confirm_button(btn, "baku", action == "like")) {
                    target_msg_id = g_lynch_cache.msg_id;
                    target_btn_data = btn.data;
                    break;
                }
            }
        }
    }

    if (target_msg_id == 0) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, ("⏳ Baku " + (action == "like" ? std::string("👍") : std::string("👎")) + "...").c_str());
            api->c_edit(ctx, 0);
        }

        char hbuf[65536];
        int hlen = api->get_history_json ? api->get_history_json(ctx, arena_id, 0, 15, 0, hbuf, sizeof(hbuf)) : 0;
        if (hlen <= 2 && api->twin_get_history_json) {
            auto accs = get_active_accounts(ctx, api, s);
            for (const auto& acc : accs) {
                if (acc.is_main || acc.uid <= 0) continue;
                int tlen = api->twin_get_history_json(ctx, acc.uid, arena_id, 0, 15, 0, hbuf, sizeof(hbuf));
                if (tlen > 2) { hlen = tlen; break; }
            }
        }
        if (hlen > 0) {
            auto msgs = parse_history_json(std::string(hbuf, hlen));
            if (rep_id != 0) {
                for (const auto& m : msgs) {
                    if (m.id == rep_id) {
                        for (const auto& btn : m.buttons) {
                            if (btn.data.rfind(action + ":", 0) == 0 ||
                                (action == "like" && btn.text.find("👍") != std::string::npos) ||
                                (action != "like" && btn.text.find("👎") != std::string::npos)) {
                                target_msg_id = m.id;
                                target_btn_data = btn.data;
                                break;
                            }
                        }
                        break;
                    }
                }
            }

            if (target_msg_id == 0) {
                for (const auto& m : msgs) {
                    for (const auto& btn : m.buttons) {
                        if (btn.data.rfind(action + ":", 0) == 0 ||
                            btn.data.find(action) != std::string::npos ||
                            (action == "like" && btn.text.find("👍") != std::string::npos) ||
                            (action != "like" && btn.text.find("👎") != std::string::npos)) {
                            target_msg_id = m.id;
                            target_btn_data = btn.data;
                            break;
                        }
                    }
                    if (target_msg_id != 0) break;
                }
            }
        }
    }

    if (target_msg_id == 0 || target_btn_data.empty()) {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "❌ Baku vote button not found in the arena." : "❌ Кнопка Baku-голосования не найдена в арене.");
            api->c_edit(ctx, 0);
        }
        return;
    }

    if (s.human_mode) {
        AccountInfo self_acc;
        if (human_prepare_self_account(ctx, api, s, accounts, self_acc)) {
            api->twin_click_button(ctx, self_acc.uid, arena_id, target_msg_id, target_btn_data.c_str());
        }
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, (en
                ? ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku " +
                   (action == "like" ? std::string("lynch 👍") : std::string("spare 👎")) +
                   " (live mode): clicking in batches (" + std::to_string(accounts.size()) + " acc., " + std::to_string(s.human_window_sec) + "s)")
                : ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Baku " +
                   (action == "like" ? std::string("линч 👍") : std::string("отмена 👎")) +
                   " (режим живых): нажимаем пачками (" + std::to_string(accounts.size()) + " акк., окно " + std::to_string(s.human_window_sec) + "с)")).c_str());
            api->c_edit(ctx, 0);
        }
        return;
    }

    for (const auto& acc : accounts) {
        api->twin_click_button(ctx, acc.uid, arena_id, target_msg_id, target_btn_data.c_str());
    }
    int count = (int)accounts.size();

    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Baku " +
           (action == "like" ? std::string("lynch 👍") : std::string("spare 👎")) +
           ": clicked from " + std::to_string(count) + " acc.")
        : ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Baku " +
           (action == "like" ? std::string("линч 👍") : std::string("отмена 👎")) +
           ": нажато с " + std::to_string(count) + " акк.")).c_str());
    api->c_edit(ctx, 0);
}

static void cmd_mblike(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }
    baku_confirm(ctx, api, s, "like");
}

static void cmd_mbdis(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }
    baku_confirm(ctx, api, s, "dislike");
}

struct RoleBotConfig {
    std::string key;
    std::string username;
};

static bool is_allies_text(const std::string& text) {
    if (text.empty()) return false;
    if (text.find("союзник") != std::string::npos ||
        text.find("Союзник") != std::string::npos ||
        text.find("напарник") != std::string::npos ||
        text.find("Напарник") != std::string::npos ||
        text.find("Запомни своих") != std::string::npos ||
        text.find("запомни своих") != std::string::npos ||
        text.find("Команда Мафия") != std::string::npos ||
        text.find("Команда Полиция") != std::string::npos ||
        text.find("Мафия проводит голосование") != std::string::npos ||
        text.find("проводит голосование за") != std::string::npos) {
        return true;
    }
    if (text.find("Команда ") != std::string::npos &&
        (text.find(" — ") != std::string::npos || text.find(" - ") != std::string::npos)) {
        return true;
    }
    return false;
}

static std::string allies_content_key(const std::string& text) {
    std::vector<std::string> items;
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line.find("проводит голосование") != std::string::npos) continue;
        size_t sep = line.rfind(" — ");
        if (sep == std::string::npos) sep = line.rfind(" - ");
        if (sep == std::string::npos || sep == 0) continue;
        std::string norm = normalize_nick(line);
        if (!norm.empty()) items.push_back(norm);
    }
    if (items.empty()) return normalize_nick(text);
    std::sort(items.begin(), items.end());
    std::string key;
    for (const auto& s : items) { key += s; key += '|'; }
    return key;
}

static bool claim_allies_forward_slot(const std::string& text, bool dedup_enabled) {
    if (!dedup_enabled) return true;
    std::string key = allies_content_key(text);
    if (key.empty()) return true;
    time_t now = std::time(nullptr);
    std::lock_guard<std::mutex> lk(g_cache_mu);
    for (auto it = g_allies_dedup_ts.begin(); it != g_allies_dedup_ts.end(); ) {
        if (now - it->second > 900) it = g_allies_dedup_ts.erase(it);
        else ++it;
    }
    auto it = g_allies_dedup_ts.find(key);
    if (it != g_allies_dedup_ts.end() && (now - it->second) < 600) {
        return false; // Такой же состав союза уже переслан в этой игре
    }
    g_allies_dedup_ts[key] = now;
    return true;
}

static void mark_allies_already_in_log(const std::string& text) {
    std::string key = allies_content_key(text);
    if (key.empty()) return;
    std::lock_guard<std::mutex> lk(g_cache_mu);
    g_allies_dedup_ts[key] = std::time(nullptr);
}

static std::string strip_leading_team_color(const std::string& s, std::string& out_color) {
    static const char* TEAM_COLORS[] = {
        "🟠", "🔵", "🟢", "🔴", "🟣", "⚫️", "⚫", "🟡", "🌝", "🌚"
    };
    std::string t = trim(s);
    for (const char* c : TEAM_COLORS) {
        size_t clen = std::strlen(c);
        if (t.rfind(c, 0) == 0) {
            out_color = (std::string(c) == "⚫️") ? "⚫" : std::string(c);
            return trim(t.substr(clen));
        }
    }
    out_color.clear();
    return t;
}

static std::vector<AlivePlayerEntry> parse_alive_players_block(const std::string& text) {
    std::vector<AlivePlayerEntry> res;
    size_t start = text.find("Живые игроки");
    if (start == std::string::npos) return res;
    size_t end = std::string::npos;
    static const char* STOP_MARKERS[] = {
        "Из них", "За мафию", "За мирных", "Одиночки", "Всего:"
    };
    for (const char* mk : STOP_MARKERS) {
        size_t p = text.find(mk, start);
        if (p != std::string::npos && (end == std::string::npos || p < end)) {
            end = p;
        }
    }
    std::string section = (end != std::string::npos && end > start)
                          ? text.substr(start, end - start)
                          : text.substr(start);

    std::stringstream ss(section);
    std::string line;
    bool first_line = true;
    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (first_line) {
            first_line = false;
            if (line.find("Живые игроки") != std::string::npos) continue;
        }

        // Ищем "<число>." в начале строки (до него может быть цвет 🔵 или эмодзи роли 🤵🏻‍♀️)
        size_t scan_lim = std::min<size_t>(line.size(), 32);
        size_t num_start = std::string::npos;
        size_t dot_pos = std::string::npos;
        for (size_t i = 0; i < scan_lim; ++i) {
            if (std::isdigit((unsigned char)line[i])) {
                size_t j = i;
                while (j < line.size() && std::isdigit((unsigned char)line[j]) && (j - i) < 3) j++;
                if (j < line.size() && line[j] == '.') {
                    num_start = i;
                    dot_pos = j;
                    break;
                }
            }
        }
        if (dot_pos == std::string::npos) continue;

        int num = std::atoi(line.substr(num_start, dot_pos - num_start).c_str());
        if (num <= 0 || num > 200) continue;

        std::string pre = trim(line.substr(0, num_start));
        std::string after = trim(line.substr(dot_pos + 1));
        if (after.empty()) continue;

        std::string color;
        // Сначала ищем цвет сразу ПОСЛЕ номера (формат Mafioso: "4. 🟠 𝚖𝚍~ 🔴 ...")
        std::string clean_name = strip_leading_team_color(after, color);
        // Если после номера цвета нет — ищем цвет ДО номера (формат Combat: "🔵 1. ...")
        if (color.empty() && !pre.empty()) {
            strip_leading_team_color(pre, color);
            if (color.empty()) {
                static const char* TEAM_COLORS[] = { "🟠", "🔵", "🟢", "🔴", "🟣", "⚫", "🟡", "🌝", "🌚" };
                for (const char* c : TEAM_COLORS) {
                    if (pre.find(c) != std::string::npos) { color = c; break; }
                }
            }
        }
        if (clean_name.empty()) continue;
        res.push_back({num, color, clean_name});
    }
    return res;
}

static void record_allies_from_text(const std::string& text, time_t now_ts) {
    if (!is_allies_text(text)) return;
    std::stringstream ss(text);
    std::string line;
    std::vector<KnownAllyEntry> parsed;
    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line.find("Команда ") != std::string::npos ||
            line.find("союзник") != std::string::npos ||
            line.find("Союзник") != std::string::npos ||
            line.find("Запомни своих") != std::string::npos ||
            line.find("напарник") != std::string::npos ||
            line.find("проводит голосование") != std::string::npos) {
            continue;
        }
        // Ищем разделитель " — " (em-dash) или " - " с конца строки
        size_t sep = line.rfind(" — ");
        size_t sep_len = 5; // " " (1) + "—" (3 UTF-8 bytes) + " " (1)
        if (sep == std::string::npos) {
            sep = line.rfind(" - ");
            sep_len = 3;
        }
        if (sep == std::string::npos || sep == 0) continue;

        std::string left = trim(line.substr(0, sep));
        std::string role = trim(line.substr(sep + sep_len));
        if (left.empty()) continue;
        std::string dummy_color;
        std::string name = strip_leading_team_color(left, dummy_color);
        if (name.empty()) continue;
        parsed.push_back({name, role, now_ts});
    }
    if (parsed.empty()) return;

    std::lock_guard<std::mutex> lk(g_cache_mu);
    // Чистим устаревшие (>30 мин)
    g_unk.known_allies.erase(
        std::remove_if(g_unk.known_allies.begin(), g_unk.known_allies.end(),
                       [now_ts](const KnownAllyEntry& e) { return now_ts - e.seen_at > 1800; }),
        g_unk.known_allies.end());

    for (const auto& item : parsed) {
        bool exists = false;
        for (auto& ex : g_unk.known_allies) {
            if (is_same_player(ex.name, item.name)) {
                ex.seen_at = now_ts;
                if (!item.role.empty()) ex.role = item.role;
                exists = true;
                break;
            }
        }
        if (!exists) g_unk.known_allies.push_back(item);
    }
}

static std::string extract_role_name(const std::string& text) {
    if (text.empty()) return "";
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        // Mafioso / TrueMafia: "Ты — 👨🏼‍⚕ Доктор!" / "Ты - 🤵🏻 Дон (глава мафии)!"
        const char* pfxs[] = {"Ты — ", "Ты - ", "Ты —", "Ты -"};
        for (const char* pfx : pfxs) {
            size_t plen = std::strlen(pfx);
            if (line.rfind(pfx, 0) == 0) {
                std::string r = trim(line.substr(plen));
                size_t bang = r.find('!');
                if (bang != std::string::npos) r = trim(r.substr(0, bang));
                if (!r.empty() && r.size() <= 80) return r;
            }
        }
        // Combat / Koto / Baku: "Твоя роль в игре: ..." / "Твоя роль: ..."
        size_t rp = line.find("Твоя роль");
        if (rp == std::string::npos) rp = line.find("твоя роль");
        if (rp != std::string::npos) {
            size_t col = line.find(':', rp);
            if (col != std::string::npos) {
                std::string r = trim(line.substr(col + 1));
                size_t bang = r.find('!');
                if (bang != std::string::npos) r = trim(r.substr(0, bang));
                if (!r.empty() && r.size() <= 80) return r;
            }
        }
    }
    return "";
}

static void record_single_role(const std::string& player_name, const std::string& text, time_t now_ts) {
    std::string name = trim(player_name);
    if (name.empty()) return;
    std::string role = extract_role_name(text);
    if (role.empty()) role = "роль открыта";

    std::lock_guard<std::mutex> lk(g_cache_mu);
    g_unk.known_allies.erase(
        std::remove_if(g_unk.known_allies.begin(), g_unk.known_allies.end(),
                       [now_ts](const KnownAllyEntry& e) { return now_ts - e.seen_at > 1800; }),
        g_unk.known_allies.end());

    for (auto& ex : g_unk.known_allies) {
        if (is_same_player(ex.name, name)) {
            ex.seen_at = now_ts;
            if (!role.empty()) ex.role = role;
            return;
        }
    }
    g_unk.known_allies.push_back({name, role, now_ts});
}

static bool is_any_role_text(const std::string& text);

static void scan_tourney_chat_for_roles(koto_ctx* ctx, const koto_api* api,
                                        long long tourney_chat_id, time_t since_ts,
                                        const std::vector<AccountInfo>& accounts) {
    if (tourney_chat_id == 0 || !api->get_history_json) return;
    char hbuf[65536];
    int hlen = api->get_history_json(ctx, tourney_chat_id, 0, 30, 0, hbuf, sizeof(hbuf));
    if (hlen <= 2) return;

    time_t now_ts = std::time(nullptr);
    auto msgs = parse_history_json(std::string(hbuf, hlen));
    for (const auto& m : msgs) {
        if (since_ts > 0 && m.date > 0 && m.date < since_ts) break;
        if (m.text.empty()) continue;

        if (is_allies_text(m.text)) {
            record_allies_from_text(m.text, now_ts);
            continue;
        }
        if (is_any_role_text(m.text)) {
            std::string sender_name;
            if (m.sender_id > 0) {
                for (const auto& a : accounts) {
                    if (a.uid == m.sender_id) { sender_name = a.name; break; }
                }
                if (sender_name.empty() && api->user_name) {
                    char ubuf[256] = {0};
                    if (api->user_name(ctx, m.sender_id, ubuf, sizeof(ubuf)) > 0) {
                        sender_name = trim(ubuf);
                    }
                }
                if (sender_name.empty() && api->user_first_name) {
                    char fbuf[128] = {0}, lbuf[128] = {0};
                    int fl = api->user_first_name(ctx, m.sender_id, fbuf, sizeof(fbuf));
                    int ll = api->user_last_name ? api->user_last_name(ctx, m.sender_id, lbuf, sizeof(lbuf)) : 0;
                    if (fl > 0) {
                        sender_name = std::string(fbuf, fl);
                        if (ll > 0) sender_name += " " + std::string(lbuf, ll);
                        sender_name = trim(sender_name);
                    }
                }
            }
            if (!sender_name.empty()) {
                record_single_role(sender_name, m.text, now_ts);
            }
        }
    }
}

static std::string detect_my_team_color(const std::vector<AlivePlayerEntry>& alive,
                                        const std::vector<AccountInfo>& accounts,
                                        const std::string& color_source = "auto") {
    for (const auto& acc : accounts) {
        if (color_source == "main" && !acc.is_main) continue;
        if (color_source == "twins" && acc.is_main) continue;
        for (const auto& p : alive) {
            if (!p.color.empty() && is_same_player(acc.name, p.name)) {
                return p.color;
            }
        }
    }
    return "";
}

static bool build_unknown_report(koto_ctx* ctx, const koto_api* api, bool en,
                                 const std::vector<AlivePlayerEntry>& alive,
                                 const std::string& my_color,
                                 const std::vector<KnownAllyEntry>& allies,
                                 const std::vector<AccountInfo>& accounts) {
    if (alive.empty()) return false;

    std::vector<AlivePlayerEntry> enemies;
    std::set<std::string> enemy_colors;
    for (const auto& p : alive) {
        if (!my_color.empty()) {
            if (!p.color.empty() && p.color == my_color) continue;
            if (!p.color.empty()) enemy_colors.insert(p.color);
            enemies.push_back(p);
        } else {
            bool is_ours = false;
            for (const auto& acc : accounts) {
                if (is_same_player(acc.name, p.name)) { is_ours = true; break; }
            }
            if (!is_ours) enemies.push_back(p);
        }
    }

    std::vector<AlivePlayerEntry> unknowns;
    std::vector<std::pair<AlivePlayerEntry, std::string>> known_enemies;

    for (const auto& e : enemies) {
        std::string found_role;
        for (const auto& a : allies) {
            if (is_same_player(e.name, a.name)) {
                found_role = a.role;
                break;
            }
        }
        if (!found_role.empty()) {
            known_enemies.push_back({e, found_role});
        } else {
            unknowns.push_back(e);
        }
    }

    api->c_reset(ctx);
    std::string hdr = en
        ? ("❓ Unknown enemies (" + std::to_string(unknowns.size()) + " of " + std::to_string(enemies.size()) + ")\n")
        : ("❓ Неизвестные противники (" + std::to_string(unknowns.size()) + " из " + std::to_string(enemies.size()) + ")\n");
    api->c_fmt(ctx, hdr.c_str(), KOTO_ENT_BOLD);

    if (!my_color.empty()) {
        std::string ec_str;
        for (const auto& c : enemy_colors) {
            if (!ec_str.empty()) ec_str += " ";
            ec_str += c;
        }
        std::string sub = en
            ? (my_color + " Ours | " + (ec_str.empty() ? "?" : ec_str) + " Enemies\n\n")
            : (my_color + " Наши | " + (ec_str.empty() ? "?" : ec_str) + " Противники\n\n");
        api->c_text(ctx, sub.c_str());
    } else {
        api->c_text(ctx, "\n");
    }

    if (unknowns.empty()) {
        api->c_text(ctx, en ? "✅ All enemies are known!\n" : "✅ Все противники известны!\n");
    } else {
        for (const auto& u : unknowns) {
            std::string row = std::to_string(u.num) + ". " + (u.color.empty() ? "" : (u.color + " ")) + u.name + "\n";
            api->c_text(ctx, row.c_str());
        }
    }

    if (!known_enemies.empty()) {
        std::string khdr = en
            ? ("\n✅ Known from allies (" + std::to_string(known_enemies.size()) + "):\n")
            : ("\n✅ Известны из союзов (" + std::to_string(known_enemies.size()) + "):\n");
        api->c_fmt(ctx, khdr.c_str(), KOTO_ENT_BOLD);
        for (const auto& kv : known_enemies) {
            std::string row = "• " + std::to_string(kv.first.num) + ". " + kv.first.name + " — " + kv.second + "\n";
            api->c_text(ctx, row.c_str());
        }
    }
    return true;
}

static bool has_ty_role_line(const std::string& text) {
    bool starts_ty = (text.rfind("Ты - ", 0) == 0 || text.rfind("Ты — ", 0) == 0 ||
                      text.find("\nТы - ") != std::string::npos || text.find("\nТы — ") != std::string::npos);
    if (!starts_ty) return false;
    return text.find('!') != std::string::npos || text.find('\n') != std::string::npos;
}

static bool is_excluded_bot_msg(const std::string& text) {
    if (text.find("присоединился") != std::string::npos) return true;
    if (text.find("Голосование") != std::string::npos) return true;
    if (text.find("голосование") != std::string::npos) return true;
    if (text.find("проголосовал за") != std::string::npos) return true;
    if (text.find("принесла в жертву") != std::string::npos) return true;
    if (text.find("изменены права") != std::string::npos) return true;
    if (text.find("Кого бы хотел убить?") != std::string::npos) return true;
    if (text.find("Живые игроки:") != std::string::npos) return true;
    if (text.find("Итоги голосования") != std::string::npos) return true;
    if (text.find("В игре начался") != std::string::npos) return true;
    if (text.find("Игра началась") != std::string::npos) return true;
    if (text.find("разошлись, не повесив") != std::string::npos) return true;
    return false;
}

static bool is_any_role_text(const std::string& text) {
    if (text.empty()) return false;
    if (is_excluded_bot_msg(text)) return false;
    if (text.find("Твоя роль") != std::string::npos || text.find("твоя роль") != std::string::npos) return true;
    if (has_ty_role_line(text)) return true;
    return false;
}

bool is_role_text(const std::string& text, const std::string& bot_key) {
    if (text.empty()) return false;
    if (is_excluded_bot_msg(text)) return false;

    if (bot_key == "combat" || bot_key == "true") {
        return text.find("Твоя роль в игре:") != std::string::npos || has_ty_role_line(text);
    }
    if (bot_key == "baku") {
        return (text.find("Твоя роль") != std::string::npos ||
                text.find("твоя роль") != std::string::npos);
    }
    if (bot_key == "koto") {
        return text.find("Твоя роль:") != std::string::npos;
    }
    if (bot_key == "oso") {
        return (has_ty_role_line(text) || text.rfind("Ты —", 0) == 0 || text.rfind("Ты -", 0) == 0 ||
                text.find("\nТы —") != std::string::npos || text.find("\nТы -") != std::string::npos);
    }
    return is_any_role_text(text);
}

static bool role_might_have_allies(const std::string& text) {
    if (text.empty()) return false;
    static const char* TEAM_KEYS[] = {
        "Мафия", "мафия", "мафии", "мафию",
        "Дон", "дон", "Босс", "босс",
        "Адвокат", "адвокат", "Якудза", "якудза",
        "Триада", "триада", "Клан", "клан",
        "Любов", "любов", "союз", "Союз",
        "напарник", "Напарник", "команд", "Команд",
        "Mafia", "mafia", "Don"
    };
    for (const char* k : TEAM_KEYS) {
        if (text.find(k) != std::string::npos) return true;
    }
    return false;
}

static bool scan_and_forward_role_for_uid(koto_ctx* ctx, const koto_api* api,
                                          long long uid, long long bot_id,
                                          const std::string& bot_key,
                                          long long dest_chat, time_t now_ts,
                                          bool dedup_allies = true) {
    auto fetch_once = [&](int& role_mid, int& role_date, std::string& role_text,
                          int& allies_mid, std::string& allies_text, bool& has_fresh_start) -> bool {
        char hbuf[65536];
        int hlen = api->twin_get_history_json(ctx, uid, bot_id, 0, 15, 0, hbuf, sizeof(hbuf));
        if (hlen <= 0) return false;

        auto msgs = parse_history_json(std::string(hbuf, hlen));
        role_mid = 0;
        role_date = 0;
        role_text.clear();
        allies_mid = 0;
        allies_text.clear();
        has_fresh_start = false;

        for (const auto& m : msgs) {
            if (m.out) {
                std::string t = trim(m.text);
                if (t.rfind("/start", 0) == 0) {
                    if (m.date > 0 && (now_ts - m.date <= 90)) has_fresh_start = true;
                    break; // Граница текущей игры: строго после последнего /start
                }
                continue;
            }
            if (m.date > 0 && (now_ts - m.date > 7200)) break;
            if (m.date > 0 && (now_ts - m.date <= 90) && m.text.find("присоединился") != std::string::npos) {
                has_fresh_start = true;
            }

            if (role_mid == 0 && is_role_text(m.text, bot_key)) {
                role_mid = m.id;
                role_date = m.date;
                role_text = m.text;
            }
            if (allies_mid == 0 && is_allies_text(m.text)) {
                allies_mid = m.id;
                allies_text = m.text;
                record_allies_from_text(m.text, now_ts);
            }
            if (role_mid != 0 && allies_mid != 0) break;
        }
        return true;
    };

    auto forward_unique = [&](const std::vector<int>& raw_ids) -> int {
        std::vector<int> to_send;
        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            if (g_auto_role_forwarded.size() > 512) g_auto_role_forwarded.clear();
            for (int id : raw_ids) {
                if (id > 0 && g_auto_role_forwarded.insert({uid, id}).second) {
                    to_send.push_back(id);
                }
            }
        }
        if (!to_send.empty()) {
            std::sort(to_send.begin(), to_send.end());
            api->twin_forward_messages(ctx, uid, bot_id, to_send.data(), (int)to_send.size(), dest_chat);
        }
        return (int)to_send.size();
    };

    int role_mid = 0, role_date = 0, allies_mid = 0;
    std::string role_text, allies_text;
    bool has_fresh_start = false;

    if (!fetch_once(role_mid, role_date, role_text, allies_mid, allies_text, has_fresh_start)) {
        return false;
    }

    bool any_found = false;
    std::vector<int> initial_ids;
    if (role_mid != 0) initial_ids.push_back(role_mid);
    if (allies_mid != 0 && claim_allies_forward_slot(allies_text, dedup_allies)) {
        initial_ids.push_back(allies_mid);
    }
    if (!initial_ids.empty()) {
        forward_unique(initial_ids);
        any_found = true;
    }

    // Если пришло только одно из двух сообщений (роль или союз), а второе может прилететь через 1–3 секунды —
    // дожидаемся и досылаем его сразу по мере прихода (работает в обе стороны: роль→союз и союз→роль).
    auto need_wait_second = [&]() -> bool {
        if (role_mid != 0 && allies_mid != 0) return false;
        if (allies_mid != 0 && role_mid == 0) return true; // Союз есть, ждём роль
        if (role_mid != 0 && allies_mid == 0) {
            bool fresh = (role_date == 0 || (std::time(nullptr) - role_date <= 20));
            return fresh && role_might_have_allies(role_text); // Командная роль только пришла, ждём союз
        }
        return has_fresh_start; // Только что нажали /start, бот ещё досылает роль
    };

    if (need_wait_second()) {
        int max_polls = 4; // 4 x 900ms = 3.6s (покрывает задержку 1-3 сек)
        for (int attempt = 0; attempt < max_polls; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            int r2 = 0, rd2 = 0, a2 = 0;
            std::string rt2, at2;
            bool fs2 = false;
            if (!fetch_once(r2, rd2, rt2, a2, at2, fs2)) break;

            std::vector<int> delta;
            if (r2 != 0 && role_mid == 0) {
                role_mid = r2;
                role_date = rd2;
                role_text = rt2;
                delta.push_back(r2);
            }
            if (a2 != 0 && allies_mid == 0) {
                allies_mid = a2;
                allies_text = at2;
                if (claim_allies_forward_slot(at2, dedup_allies)) {
                    delta.push_back(a2);
                }
            }
            if (!delta.empty()) {
                forward_unique(delta);
                any_found = true;
            }
            if (!need_wait_second()) break;
        }
    }

    return any_found;
}

// ── .mautopin [on|off] ───────────────────────────────────────────────────────
static void cmd_mautopin(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "on" || arg == "1" || arg == "вкл") s.auto_pin_unknown = true;
    else if (arg == "off" || arg == "0" || arg == "выкл") s.auto_pin_unknown = false;
    else if (arg.empty()) s.auto_pin_unknown = !s.auto_pin_unknown;
    else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .mautopin [on|off]" : "❌ Использование: .mautopin [on|off]");
        api->c_edit(ctx, 0);
        return;
    }
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, s.auto_pin_unknown
        ? (en ? "📌 Auto-pin for unknown enemies list ENABLED." : "📌 Автозакреп списка неизвестных в лог-чате ВКЛЮЧЁН.")
        : (en ? "❌ Auto-pin for unknown enemies list DISABLED." : "❌ Автозакреп списка неизвестных ВЫКЛЮЧЕН."));
    api->c_edit(ctx, 0);
}

// ── .mallydedup [on|off] ─────────────────────────────────────────────────────
static void cmd_mallydedup(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "on" || arg == "1" || arg == "вкл") s.dedup_allies = true;
    else if (arg == "off" || arg == "0" || arg == "выкл") s.dedup_allies = false;
    else if (arg.empty()) s.dedup_allies = !s.dedup_allies;
    else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .mallydedup [on|off]" : "❌ Использование: .mallydedup [on|off]");
        api->c_edit(ctx, 0);
        return;
    }
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, s.dedup_allies
        ? (en ? "🛡 Allies duplicate blocker ENABLED (identical allies lists won't spam the log chat)."
              : "🛡 Антидубль союзов ВКЛЮЧЁН (одинаковый список союза перешлёт только 1 аккаунт).")
        : (en ? "❌ Allies duplicate blocker DISABLED." : "❌ Антидубль союзов ВЫКЛЮЧЕН."));
    api->c_edit(ctx, 0);
}

// ── .munkdelay <sec> ─────────────────────────────────────────────────────────
static void cmd_munkdelay(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? trim(args_ptr) : "";
    if (arg.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, ((en ? "⏱ Unknowns collection timer: " : "⏱ Таймер сбора ролей для неизвестных: ") +
                          std::to_string(s.unknown_delay_sec) + (en ? " sec.\nUsage: .munkdelay <1-60>" : " сек.\nИспользование: .munkdelay <1-60>")).c_str());
        api->c_edit(ctx, 0);
        return;
    }
    int sec = std::atoi(arg.c_str());
    if (sec < 1 || sec > 60) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a number from 1 to 60 seconds." : "❌ Укажи число от 1 до 60 секунд.");
        api->c_edit(ctx, 0);
        return;
    }
    s.unknown_delay_sec = sec;
    save_settings(ctx, api, s);
    api->c_reset(ctx);
    api->c_text(ctx, ((en ? "✅ Unknowns collection timer set to " : "✅ Таймер сбора ролей для неизвестных: ") +
                      std::to_string(sec) + (en ? " sec." : " сек.")).c_str());
    api->c_edit(ctx, 0);
}

// ── .mcolorsrc [auto|main|twins] ─────────────────────────────────────────────
static void cmd_mcolorsrc(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "main" || arg == "основа") {
        s.color_source = "main";
    } else if (arg == "twins" || arg == "twin" || arg == "твинки" || arg == "твинк") {
        s.color_source = "twins";
    } else if (arg == "auto" || arg == "авто") {
        s.color_source = "auto";
    } else if (arg.empty()) {
        if (s.color_source == "auto") s.color_source = "main";
        else if (s.color_source == "main") s.color_source = "twins";
        else s.color_source = "auto";
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .mcolorsrc [auto|main|twins]" : "❌ Использование: .mcolorsrc [auto|main|twins]");
        api->c_edit(ctx, 0);
        return;
    }
    save_settings(ctx, api, s);

    std::string lbl = (s.color_source == "main") ? (en ? "Main only" : "Только основа")
                    : (s.color_source == "twins") ? (en ? "Twins only" : "Только твинки")
                    : (en ? "Auto (Main + Twins)" : "Авто (Основа + Твинки)");
    api->c_reset(ctx);
    api->c_text(ctx, ((en ? "🎨 Team color detection source: " : "🎨 Поиск своего цвета по: ") + lbl).c_str());
    api->c_edit(ctx, 0);
}

// ── .mautounknown [on|off] ───────────────────────────────────────────────────
static void cmd_mautounknown(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "on" || arg == "1" || arg == "вкл") {
        s.auto_unknown = true;
    } else if (arg == "off" || arg == "0" || arg == "выкл") {
        s.auto_unknown = false;
    } else if (arg.empty()) {
        s.auto_unknown = !s.auto_unknown;
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .mautounknown [on|off]" : "❌ Использование: .mautounknown [on|off]");
        api->c_edit(ctx, 0);
        return;
    }
    save_settings(ctx, api, s);

    api->c_reset(ctx);
    if (s.auto_unknown) {
        std::string msg = en
            ? "✅ Auto-unknown enemies list ENABLED.\nOnce per game (after \"Игра начинается!\") the bot will detect your team color, subtract known allies from all accounts, and post unknown enemy nicknames to the log chat."
            : "✅ Автосписок неизвестных противников ВКЛЮЧЁН.\nОдин раз за игру (после «Игра начинается!») бот определит ваш цвет, вычтет всех известных союзников с основы и твинков и отправит список неизвестных в лог-чат.";
        if (s.tourney_chat_id == 0) {
            msg += en ? "\n⚠️ Set a log chat first: .mset tourney" : "\n⚠️ Сначала задай лог-чат: .mset tourney";
        }
        if (s.arena_id == 0) {
            msg += en ? "\n⚠️ Set an arena first: .mset arena" : "\n⚠️ Сначала задай арену: .mset arena";
        }
        api->c_text(ctx, msg.c_str());
    } else {
        api->c_text(ctx, en ? "❌ Auto-unknown enemies list DISABLED." : "❌ Автосписок неизвестных противников ВЫКЛЮЧЕН.");
    }
    api->c_edit(ctx, 0);
}

// ── .munk / .munknown ────────────────────────────────────────────────────────
static void cmd_munk(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    auto accounts = get_active_accounts(ctx, api, s);

    std::vector<AlivePlayerEntry> alive;
    std::string my_color;
    std::vector<KnownAllyEntry> allies;
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        alive = g_unk.alive_players;
        my_color = g_unk.my_color;
        allies = g_unk.known_allies;
    }

    // Если список живых ещё не поймался в on_watch — подтягиваем последний из арены
    if (alive.empty() && s.arena_id != 0 && api->get_history_json) {
        char hbuf[65536];
        int hlen = api->get_history_json(ctx, s.arena_id, 0, 20, 0, hbuf, sizeof(hbuf));
        if (hlen > 2) {
            auto msgs = parse_history_json(std::string(hbuf, hlen));
            for (const auto& m : msgs) {
                if (m.text.find("Живые игроки") != std::string::npos) {
                    alive = parse_alive_players_block(m.text);
                    if (!alive.empty()) {
                        my_color = detect_my_team_color(alive, accounts, s.color_source);
                        std::lock_guard<std::mutex> lk(g_cache_mu);
                        g_unk.alive_players = alive;
                        g_unk.my_color = my_color;
                        g_unk.alive_captured = true;
                        break;
                    }
                }
            }
        }
    }

    if (alive.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en
            ? "❌ Alive players list not captured yet. Set arena (.mset arena) and wait for a game to start."
            : "❌ Список живых игроков ещё не получен. Укажи арену (.mset arena) и дождись старта игры.");
        api->c_edit(ctx, 0);
        return;
    }

    // Добираем все свежие пересланные роли и союзы из лог-чата (включая игроков вне юзербота)
    time_t since_ts = 0;
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (g_unk.game_started_at > 0) since_ts = g_unk.game_started_at - 10;
    }
    if (s.tourney_chat_id != 0) {
        scan_tourney_chat_for_roles(ctx, api, s.tourney_chat_id, since_ts, accounts);
        std::lock_guard<std::mutex> lk(g_cache_mu);
        allies = g_unk.known_allies;
    }

    // Пересчитываем цвет с учётом актуальной настройки color_source (auto/main/twins)
    std::string detected = detect_my_team_color(alive, accounts, s.color_source);
    if (!detected.empty()) my_color = detected;
    build_unknown_report(ctx, api, en, alive, my_color, allies, accounts);
    api->c_edit(ctx, 0);
}

// ── .mautorole [on|off] ──────────────────────────────────────────────────────
static void cmd_mautorole(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);

    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "on" || arg == "1" || arg == "вкл") {
        s.auto_role = true;
    } else if (arg == "off" || arg == "0" || arg == "выкл") {
        s.auto_role = false;
    } else if (arg.empty()) {
        s.auto_role = !s.auto_role;
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Usage: .mautorole [on|off]" : "❌ Использование: .mautorole [on|off]");
        api->c_edit(ctx, 0);
        return;
    }
    save_settings(ctx, api, s);

    api->c_reset(ctx);
    if (s.auto_role) {
        std::string msg = en
            ? "✅ Auto-role forwarding ENABLED.\nEach account will instantly forward its role and allies from bot PM to the log chat."
            : "✅ Авто-слив ролей ВКЛЮЧЁН.\nКаждый аккаунт сразу перешлёт роль и союзников из ЛС бота в турнирный лог-чат без команды.";
        if (s.tourney_chat_id == 0) {
            msg += en ? "\n⚠️ Set a log chat first: .mset tourney" : "\n⚠️ Сначала задай лог-чат: .mset tourney";
        } else {
            msg += (en ? "\n📍 Log chat: " : "\n📍 Лог-чат: ") + get_chat_title(ctx, api, s.tourney_chat_id);
        }
        api->c_text(ctx, msg.c_str());
    } else {
        api->c_text(ctx, en ? "❌ Auto-role forwarding DISABLED." : "❌ Авто-слив ролей ВЫКЛЮЧЕН.");
    }
    api->c_edit(ctx, 0);
}

// ── .mrole [combat|true|baku|koto|oso] ───────────────────────────────────────
static void cmd_mrole(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }

    const char* args_ptr = api->cmd_args(ctx);
    std::string bot_choice = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (bot_choice.empty() && !s.active_bot.empty() && s.active_bot != "auto") {
        bot_choice = s.active_bot;
    }

    std::string target_bot_username;
    std::string target_bot_key;
    if (bot_choice == "combat") {
        target_bot_username = COMBAT_BOT;
        target_bot_key = "combat";
    } else if (bot_choice == "true") {
        target_bot_username = TRUE_BOT;
        target_bot_key = "true";
    } else if (bot_choice == "baku") {
        target_bot_username = BAKU_BOT;
        target_bot_key = "baku";
    } else if (bot_choice == "koto") {
        target_bot_username = KOTO_BOT;
        target_bot_key = "koto";
    } else if (bot_choice == "oso") {
        target_bot_username = OSO_BOT;
        target_bot_key = "oso";
    } else if (bot_choice.empty()) {
        char reg_bot_buf[128] = {0};
        int rlen = api->db_get ? api->db_get(ctx, "last_registered_bot", reg_bot_buf, sizeof(reg_bot_buf)) : 0;
        std::string reg_bot = (rlen > 0) ? to_lower(trim(reg_bot_buf)) : "";
        if (!reg_bot.empty()) {
            if (reg_bot.find("baku") != std::string::npos) {
                target_bot_username = BAKU_BOT;
                target_bot_key = "baku";
            } else if (reg_bot.find("true") != std::string::npos) {
                target_bot_username = TRUE_BOT;
                target_bot_key = "true";
            } else if (reg_bot.find("koto") != std::string::npos) {
                target_bot_username = KOTO_BOT;
                target_bot_key = "koto";
            } else if (reg_bot.find("oso") != std::string::npos || reg_bot.find("mafioso") != std::string::npos) {
                target_bot_username = OSO_BOT;
                target_bot_key = "oso";
            } else {
                target_bot_username = COMBAT_BOT;
                target_bot_key = "combat";
            }
        } else {
            if (s.enabled_true) {
                target_bot_username = TRUE_BOT;
                target_bot_key = "true";
            } else {
                target_bot_username = COMBAT_BOT;
                target_bot_key = "combat";
            }
        }
    } else {
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "❌ Specify a bot: .mrole [combat|true|baku|koto|oso]" : "❌ Укажите бота: .mrole [combat|true|baku|koto|oso]");
            api->c_edit(ctx, 0);
        }
        return;
    }

    long long cur_chat = api->chat_id(ctx);
    long long cmd_mid = api->msg_id ? api->msg_id(ctx) : 0;
    long long dest_chat = s.tourney_chat_id ? s.tourney_chat_id : cur_chat;
    if (dest_chat == 0) dest_chat = cur_chat;
    long long me_uid = api->get_me ? api->get_me(ctx) : 0;
    auto run_key = std::make_pair(cur_chat, cmd_mid);
    time_t now_ts = std::time(nullptr);

    // Твинки работают параллельно в своих потоках, каждый сканирует СВОЙ ЛС
    if (is_twin) {
        if (me_uid <= 0) return;
        // Проверяем, не заморожен ли этот твинк
        auto accounts = get_active_accounts(ctx, api, s);
        bool is_active = false;
        for (const auto& a : accounts) {
            if (a.uid == me_uid) { is_active = true; break; }
        }
        if (!is_active) return;

        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            auto& st = g_mrole_runs[run_key];
            if (st.created_at == 0) st.created_at = now_ts;
            if (!st.claimed_uids.insert(me_uid).second) return;
        }

        long long bot_id = safe_resolve_bot(ctx, api, target_bot_username);
        bool ok = false;
        if (bot_id > 0) {
            ok = scan_and_forward_role_for_uid(ctx, api, me_uid, bot_id, target_bot_key, dest_chat, now_ts, s.dedup_allies);
        }

        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            auto it = g_mrole_runs.find(run_key);
            if (it != g_mrole_runs.end()) {
                it->second.done_uids.insert(me_uid);
                if (ok) it->second.forwarded_count++;
            }
        }
        return;
    }

    // Основа: запускает свой скан, ждёт параллельные твинки и подхватывает тех, кого нет в этом чате
    auto accounts = get_active_accounts(ctx, api, s);
    api->c_reset(ctx);
    std::string scan_msg = en
        ? ("🕵️ [MultiTool v" + std::string(MODULE_VERSION) + "] Scanning roles from @" + target_bot_username + " PM...")
        : ("🕵️ [MultiTool v" + std::string(MODULE_VERSION) + "] Сканирую роли из ЛС @" + target_bot_username + "...");
    api->c_text(ctx, scan_msg.c_str());
    api->c_edit(ctx, 0);

    long long bot_id = safe_resolve_bot(ctx, api, target_bot_username);
    if (bot_id <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Error: " : "❌ Ошибка: ", KOTO_ENT_BOLD);
        api->c_text(ctx, (en
            ? ("Failed to resolve bot ID for @" + target_bot_username)
            : ("Не удалось определить ID бота @" + target_bot_username)).c_str());
        api->c_edit(ctx, 0);
        return;
    }

    bool main_active = false;
    for (const auto& a : accounts) {
        if (a.uid == me_uid) { main_active = true; break; }
    }

    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        // Чистим устаревшие записи
        for (auto it = g_mrole_runs.begin(); it != g_mrole_runs.end(); ) {
            if (now_ts - it->second.created_at > 60) it = g_mrole_runs.erase(it);
            else ++it;
        }
        auto& st = g_mrole_runs[run_key];
        if (st.created_at == 0) st.created_at = now_ts;
        if (main_active && me_uid > 0) st.claimed_uids.insert(me_uid);
    }

    if (main_active && me_uid > 0) {
        bool ok = scan_and_forward_role_for_uid(ctx, api, me_uid, bot_id, target_bot_key, dest_chat, now_ts, s.dedup_allies);
        std::lock_guard<std::mutex> lk(g_cache_mu);
        auto it = g_mrole_runs.find(run_key);
        if (it != g_mrole_runs.end()) {
            it->second.done_uids.insert(me_uid);
            if (ok) it->second.forwarded_count++;
        }
    }

    // Даём параллельным твинкам в чате завершить пересылку (до 2.5 сек, обычно <0.5 сек)
    if (accounts.size() > 1) {
        auto wait_start = std::chrono::steady_clock::now();
        while (true) {
            auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - wait_start).count();
            bool all_active_done = true;
            bool all_claimed_done = true;
            size_t claimed_sz = 0;
            {
                std::lock_guard<std::mutex> lk(g_cache_mu);
                auto it = g_mrole_runs.find(run_key);
                if (it != g_mrole_runs.end()) {
                    claimed_sz = it->second.claimed_uids.size();
                    for (long long uid : it->second.claimed_uids) {
                        if (!it->second.done_uids.count(uid)) { all_claimed_done = false; break; }
                    }
                    for (const auto& a : accounts) {
                        if (!it->second.done_uids.count(a.uid)) { all_active_done = false; break; }
                    }
                }
            }
            if (all_active_done) break;
            if (elapsed_ms >= 6500) break;
            if (elapsed_ms >= 350 && all_claimed_done && claimed_sz <= 1) break; // Твинков нет в этом чате
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    // Подхватываем оставшихся активных твинков, которые не поймали команду в этом чате
    for (const auto& acc : accounts) {
        bool need_fallback = false;
        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            auto it = g_mrole_runs.find(run_key);
            if (it != g_mrole_runs.end() && it->second.claimed_uids.insert(acc.uid).second) {
                need_fallback = true;
            }
        }
        if (need_fallback) {
            bool ok = scan_and_forward_role_for_uid(ctx, api, acc.uid, bot_id, target_bot_key, dest_chat, now_ts, s.dedup_allies);
            std::lock_guard<std::mutex> lk(g_cache_mu);
            auto it = g_mrole_runs.find(run_key);
            if (it != g_mrole_runs.end()) {
                it->second.done_uids.insert(acc.uid);
                if (ok) it->second.forwarded_count++;
            }
        }
    }

    int forwarded_count = 0;
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        auto it = g_mrole_runs.find(run_key);
        if (it != g_mrole_runs.end()) {
            forwarded_count = it->second.forwarded_count;
            g_mrole_runs.erase(it);
        }
    }

    api->c_reset(ctx);
    if (forwarded_count > 0) {
        std::string res_text = en
            ? ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Roles forwarded from " + std::to_string(forwarded_count) + " acc. (from @" + target_bot_username + ")")
            : ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Роли пересланы с " + std::to_string(forwarded_count) + " акк. (из @" + target_bot_username + ")");
        if (dest_chat != cur_chat) {
            res_text += (en ? "\n📍 Sent to log chat: " : "\n📍 Отправлены в лог-чат: ") + get_chat_title(ctx, api, dest_chat);
        }
        api->c_text(ctx, res_text.c_str());
    } else {
        api->c_text(ctx, (en
            ? ("❌ No recent roles found in @" + target_bot_username + " PM after /start (check if the game has started and roles were dealt).")
            : ("❌ Свежие роли в ЛС @" + target_bot_username + " после /start не найдены (проверьте, началась ли игра и выдана ли роль).")).c_str());
    }
    api->c_edit(ctx, 0);
}

static bool match_confirm_button(const MsgButton& btn, const std::string& target_bot, bool is_like) {
    if (btn.data.empty()) return false;
    bool emoji_match = (is_like && btn.text.find("👍") != std::string::npos) ||
                       (!is_like && btn.text.find("👎") != std::string::npos);
    if (target_bot == "oso") {
        std::string pfx = is_like ? "like_" : "dislike_";
        return btn.data.rfind(pfx, 0) == 0 || emoji_match;
    }
    if (target_bot == "true") {
        std::string sub = is_like ? "yes" : "no";
        return (btn.data.find("lynch_confirm") != std::string::npos && btn.data.find(sub) != std::string::npos) || emoji_match;
    }
    if (target_bot == "koto") {
        std::string suf = is_like ? ":like" : ":dislike";
        return (btn.data.size() >= suf.size() && btn.data.compare(btn.data.size() - suf.size(), suf.size(), suf) == 0) || emoji_match;
    }
    if (target_bot == "baku") {
        std::string pfx = is_like ? "like:" : "dislike:";
        return btn.data.rfind(pfx, 0) == 0 || emoji_match;
    }
    std::string key = is_like ? "like_" : "diss_";
    return btn.data.find(key) != std::string::npos || emoji_match;
}

// ── .mlike / .mdis ───────────────────────────────────────────────────────────
static void combat_or_bot_confirm(koto_ctx* ctx, const koto_api* api, const Settings& s, bool is_like, const std::string& target_bot) {
    bool en = is_en_lang(ctx, api);
    long long arena = s.arena_id ? s.arena_id : api->chat_id(ctx);
    if (arena == 0) arena = api->chat_id(ctx);
    auto accounts = get_active_accounts(ctx, api, s);

    int target_msg_id = 0;
    std::string target_btn_data;
    long long rep_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;

    // Fast-path: если команда без reply и свежее сообщение с кнопками 👍/👎 уже в RAM-кэше арены — жмём сразу (0 сетевых запросов на историю!)
    if (rep_id == 0) {
        time_t now = std::time(nullptr);
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (g_lynch_cache.chat_id == arena && g_lynch_cache.msg_id > 0 &&
            now >= g_lynch_cache.seen_at && (now - g_lynch_cache.seen_at) <= 60) {
            for (const auto& btn : g_lynch_cache.buttons) {
                if (match_confirm_button(btn, target_bot, is_like)) {
                    target_msg_id = g_lynch_cache.msg_id;
                    target_btn_data = btn.data;
                    break;
                }
            }
        }
    }

    if (target_msg_id == 0) {
        if (!is_running_on_twin(ctx, api)) {
            api->c_reset(ctx);
            api->c_text(ctx, ((en ? "⏳ Clicking " : "⏳ Нажимаю ") + (is_like ? std::string("👍") : std::string("👎")) + "...").c_str());
            api->c_edit(ctx, 0);
        }

        // Сканируем последние сообщения арены (основа -> fallback через твинов, если основы нет в чате)
        char hbuf[65536];
        int hlen = api->get_history_json ? api->get_history_json(ctx, arena, 0, 15, 0, hbuf, sizeof(hbuf)) : 0;
        if (hlen <= 2 && api->twin_get_history_json) {
            auto accs = get_active_accounts(ctx, api, s);
            for (const auto& acc : accs) {
                if (acc.is_main || acc.uid <= 0) continue;
                int tlen = api->twin_get_history_json(ctx, acc.uid, arena, 0, 15, 0, hbuf, sizeof(hbuf));
                if (tlen > 2) { hlen = tlen; break; }
            }
        }
        if (hlen > 0) {
            auto msgs = parse_history_json(std::string(hbuf, hlen));

            // Если команда отправлена в ответ на сообщение бота, ищем сначала в нём
            if (rep_id != 0) {
                for (const auto& m : msgs) {
                    if (m.id == rep_id) {
                        for (const auto& btn : m.buttons) {
                            if (match_confirm_button(btn, target_bot, is_like)) {
                                target_msg_id = m.id;
                                target_btn_data = btn.data;
                                break;
                            }
                        }
                        break;
                    }
                }
            }

            // Если не реплай или в реплае кнопки не нашлись, ищем в последних сообщениях
            if (target_msg_id == 0) {
                for (const auto& m : msgs) {
                    for (const auto& btn : m.buttons) {
                        if (match_confirm_button(btn, target_bot, is_like)) {
                            target_msg_id = m.id;
                            target_btn_data = btn.data;
                            break;
                        }
                    }
                    if (target_msg_id != 0) break;
                }
            }
        }
    }

    if (target_msg_id == 0 || target_btn_data.empty()) {
        if (!is_running_on_twin(ctx, api)) {
            api->c_reset(ctx);
            api->c_text(ctx, en
                ? "❌ Vote button not found in the arena.\n(Use this command in reply to the bot's message or retry.)"
                : "❌ Кнопка голосования не найдена в арене.\n(Используйте команду в ответ на сообщение бота или повторите).");
            api->c_edit(ctx, 0);
        }
        return;
    }

    bool is_twin = is_running_on_twin(ctx, api);
    if (s.human_mode) {
        AccountInfo self_acc;
        if (human_prepare_self_account(ctx, api, s, accounts, self_acc)) {
            api->twin_click_button(ctx, self_acc.uid, arena, target_msg_id, target_btn_data.c_str());
        }
        if (!is_twin) {
            api->c_reset(ctx);
            api->c_text(ctx, (en
                ? ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] " + bot_display_label(target_bot, true) +
                   ": clicking " + (is_like ? std::string("👍") : std::string("👎")) +
                   " in batches (" + std::to_string(accounts.size()) + " acc., " + std::to_string(s.human_window_sec) + "s)")
                : ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] " + bot_display_label(target_bot, false) +
                   ": нажимаем " + (is_like ? std::string("👍") : std::string("👎")) +
                   " пачками (" + std::to_string(accounts.size()) + " акк., окно " + std::to_string(s.human_window_sec) + "с)")).c_str());
            api->c_edit(ctx, 0);
        }
        return;
    }

    for (const auto& acc : accounts) {
        api->twin_click_button(ctx, acc.uid, arena, target_msg_id, target_btn_data.c_str());
    }
    int count = (int)accounts.size();

    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] " + bot_display_label(target_bot, true) +
           ": clicked " + (is_like ? std::string("👍") : std::string("👎")) +
           " from " + std::to_string(count) + " acc.")
        : ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] " + bot_display_label(target_bot, false) +
           ": нажато " + (is_like ? std::string("👍") : std::string("👎")) +
           " с " + std::to_string(count) + " акк.")).c_str());
    api->c_edit(ctx, 0);
}

static std::string detect_target_bot(koto_ctx* ctx, const koto_api* api, const Settings& s, const std::string& explicit_arg) {
    if (!explicit_arg.empty()) {
        std::string norm = normalize_bot_key(explicit_arg);
        return norm.empty() ? explicit_arg : norm;
    }
    if (!s.active_bot.empty() && s.active_bot != "auto") {
        return s.active_bot;
    }
    char reg_bot_buf[128] = {0};
    int rlen = api->db_get ? api->db_get(ctx, "last_registered_bot", reg_bot_buf, sizeof(reg_bot_buf)) : 0;
    std::string reg_bot = (rlen > 0) ? to_lower(trim(reg_bot_buf)) : "";
    if (!reg_bot.empty()) {
        if (reg_bot.find("baku") != std::string::npos) return "baku";
        if (reg_bot.find("true") != std::string::npos) return "true";
        if (reg_bot.find("koto") != std::string::npos) return "koto";
        if (reg_bot.find("oso") != std::string::npos || reg_bot.find("mafioso") != std::string::npos) return "oso";
        return "combat";
    }
    return "combat";
}

static void cmd_mlike(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }
    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = detect_target_bot(ctx, api, s, args_ptr ? to_lower(trim(args_ptr)) : "");
    combat_or_bot_confirm(ctx, api, s, true, arg);
}

static void cmd_mdis(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }
    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = detect_target_bot(ctx, api, s, args_ptr ? to_lower(trim(args_ptr)) : "");
    combat_or_bot_confirm(ctx, api, s, false, arg);
}

// ── .mprofile ────────────────────────────────────────────────────────────────
static void cmd_mprofile(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    auto accounts = get_active_accounts(ctx, api, s);

    long long combat_id = safe_resolve_bot(ctx, api, COMBAT_BOT);
    if (combat_id <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Error: " : "❌ Ошибка: ", KOTO_ENT_BOLD);
        api->c_text(ctx, (en
            ? ("Failed to resolve bot ID for @" + std::string(COMBAT_BOT) + ".")
            : ("Не удалось определить ID бота @" + std::string(COMBAT_BOT) + ".")).c_str());
        api->c_edit(ctx, 0);
        return;
    }
    int count = 0;
    for (const auto& a : accounts) {
        api->twin_send(ctx, a.uid, combat_id, "/profile");
        count++;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ /profile sent from " + std::to_string(count) + " acc.")
        : ("✅ /profile отправлено с " + std::to_string(count) + " акк.")).c_str());
    api->c_edit(ctx, 0);
}

// ── .mtrue <on/off> ──────────────────────────────────────────────────────────
static void cmd_mtrue(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    const char* args_ptr = api->cmd_args(ctx);
    std::string arg = args_ptr ? to_lower(trim(args_ptr)) : "";
    if (arg == "on") {
        s.enabled_true = true;
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "✅ TrueMafia mode ENABLED." : "✅ TrueMafia режим ВКЛЮЧЁН.");
        api->c_edit(ctx, 0);
    } else if (arg == "off") {
        s.enabled_true = false;
        save_settings(ctx, api, s);
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ TrueMafia mode DISABLED." : "❌ TrueMafia режим ВЫКЛЮЧЕН.");
        api->c_edit(ctx, 0);
    } else {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify on or off: .mtrue on/off" : "❌ Укажите on или off: .mtrue on/off");
        api->c_edit(ctx, 0);
    }
}

// ── .mtvesh <ник> ────────────────────────────────────────────────────────────
static void cmd_mtvesh(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    const char* args_ptr = api->cmd_args(ctx);
    std::string target_raw = args_ptr ? trim(args_ptr) : "";
    if (target_raw.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a nickname: .mtvesh <nick>" : "❌ Укажите ник: .mtvesh <ник>");
        api->c_edit(ctx, 0);
        return;
    }
    std::string target_norm = normalize_nick_true(target_raw);
    auto accounts = get_active_accounts(ctx, api, s);

    api->c_reset(ctx);
    api->c_text(ctx, ((en ? "🔫 TrueMafia: Voting for " : "🔫 TrueMafia: Голосую за ") + target_raw + "...").c_str());
    api->c_edit(ctx, 0);

    long long bot_id = safe_resolve_bot(ctx, api, TRUE_BOT);
    if (bot_id <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Error: " : "❌ Ошибка: ", KOTO_ENT_BOLD);
        api->c_text(ctx, (en
            ? ("Failed to resolve bot ID for @" + std::string(TRUE_BOT) + ".")
            : ("Не удалось определить ID бота @" + std::string(TRUE_BOT) + ".")).c_str());
        api->c_edit(ctx, 0);
        return;
    }
    int count = 0;
    human_scatter(accounts, s, [&](const AccountInfo& acc) {
        char hbuf[65536];
        int hlen = api->twin_get_history_json(ctx, acc.uid, bot_id, 0, 30, 0, hbuf, sizeof(hbuf));
        if (hlen <= 0) return;
        auto msgs = parse_history_json(std::string(hbuf, hlen));
        for (const auto& m : msgs) {
            for (const auto& btn : m.buttons) {
                if (normalize_nick_true(btn.text).find(target_norm) != std::string::npos) {
                    api->twin_click_button(ctx, acc.uid, bot_id, m.id, btn.data.c_str());
                    count++;
                    return;
                }
            }
        }
    });

    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ TrueMafia: Voted from " + std::to_string(count) + " acc.")
        : ("✅ TrueMafia: Проголосовало " + std::to_string(count) + " акк.")).c_str());
    api->c_edit(ctx, 0);
}

// ── .mkvesh <ник> ────────────────────────────────────────────────────────────
static void cmd_mkvesh(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (!check_tourney(ctx, api, s)) return;
    const char* args_ptr = api->cmd_args(ctx);
    std::string target_raw = args_ptr ? trim(args_ptr) : "";
    if (target_raw.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Specify a nickname: .mkvesh <nick>" : "❌ Укажите ник: .mkvesh <ник>");
        api->c_edit(ctx, 0);
        return;
    }
    std::string target_norm = normalize_nick(target_raw);
    auto accounts = get_active_accounts(ctx, api, s);

    api->c_reset(ctx);
    api->c_text(ctx, ((en ? "🗳 KotoMafia: voting for " : "🗳 KotoMafia: голос за ") + target_raw + "...").c_str());
    api->c_edit(ctx, 0);

    long long bot_id = safe_resolve_bot(ctx, api, KOTO_BOT);
    if (bot_id <= 0) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Error: " : "❌ Ошибка: ", KOTO_ENT_BOLD);
        api->c_text(ctx, (en
            ? ("Failed to resolve bot ID for @" + std::string(KOTO_BOT) + ".")
            : ("Не удалось определить ID бота @" + std::string(KOTO_BOT) + ".")).c_str());
        api->c_edit(ctx, 0);
        return;
    }
    int count = 0;
    human_scatter(accounts, s, [&](const AccountInfo& acc) {
        char hbuf[65536];
        int hlen = api->twin_get_history_json(ctx, acc.uid, bot_id, 0, 30, 0, hbuf, sizeof(hbuf));
        if (hlen <= 0) return;
        auto msgs = parse_history_json(std::string(hbuf, hlen));
        for (const auto& m : msgs) {
            std::string ltxt = to_lower(m.text);
            if (ltxt.find("выгнать") == std::string::npos && ltxt.find("голосов") == std::string::npos) continue;
            for (const auto& btn : m.buttons) {
                if (normalize_nick(btn.text).find(target_norm) != std::string::npos) {
                    api->twin_click_button(ctx, acc.uid, bot_id, m.id, btn.data.c_str());
                    count++;
                    return;
                }
            }
        }
    });

    api->c_reset(ctx);
    api->c_text(ctx, (en
        ? ("✅ KotoMafia vote: voted from " + std::to_string(count) + " acc.")
        : ("✅ KotoMafia vesh: проголосовало " + std::to_string(count) + " акк.")).c_str());
    api->c_edit(ctx, 0);
}

// ── .movesh <ник/номер/UID/callback> ─────────────────────────────────────────
static void cmd_movesh(koto_ctx* ctx, const koto_api* api) {
    bool is_twin = is_running_on_twin(ctx, api);
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    Settings s = load_settings(ctx, api);
    if (is_twin && !s.human_mode) return;
    if (!is_twin) {
        if (!check_tourney(ctx, api, s)) return;
    } else {
        if (s.tourney_chat_id != 0 && api->chat_id(ctx) != s.tourney_chat_id) return;
    }

    const char* args_ptr = api->cmd_args(ctx);
    std::string target_raw = args_ptr ? trim(args_ptr) : "";

    long long target_uid = 0;
    int target_num = 0;
    std::string callback_needle;

    // Поддержка ответа на сообщение (reply)
    if (target_raw.empty()) {
        long long rep_sender = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;
        if (rep_sender > 0) {
            target_uid = rep_sender;
            char nbuf[128] = {0};
            if (api->user_name && api->user_name(ctx, rep_sender, nbuf, sizeof(nbuf)) > 0) {
                target_raw = nbuf;
            } else {
                target_raw = std::to_string(rep_sender);
            }
        }
    }

    if (target_raw.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Specify a voting target for Mafioso:\n\n" : "❌ Укажите цель для голосования в Mafioso:\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en
            ? "Formats:\n"
              "  .movesh <nick>      — by name/nickname (e.g., .movesh Nexus)\n"
              "  .movesh <number>    — by button number (e.g., .movesh 4)\n"
              "  .movesh <UID>       — by player ID (e.g., .movesh 7165828293)\n"
              "  .movesh <callback>  — by callback (e.g., .movesh bpvote_-1002404766570_7165828293)\n"
              "  .movesh (in reply)  — reply to a player's message in chat"
            : "Форматы:\n"
              "  .movesh <ник>       — по имени/нику (например, .movesh Nexus)\n"
              "  .movesh <номер>     — по номеру кнопки (например, .movesh 4)\n"
              "  .movesh <UID>       — по ID игрока (например, .movesh 7165828293)\n"
              "  .movesh <callback>  — по callback (например, .movesh bpvote_-1002404766570_7165828293)\n"
              "  .movesh (в reply)   — ответ на сообщение игрока в чате");
        api->c_edit(ctx, 0);
        return;
    }

    auto accounts = get_active_accounts(ctx, api, s);
    if (accounts.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ No active accounts (twins)." : "❌ Нет активных аккаунтов (твинов).");
        api->c_edit(ctx, 0);
        return;
    }

    // Если передан полный или частичный callback: bpvote_-1002404766570_7165828293
    if (target_raw.find("bpvote_") != std::string::npos) {
        callback_needle = target_raw;
        size_t last_underscore = target_raw.rfind('_');
        if (last_underscore != std::string::npos && last_underscore + 1 < target_raw.size()) {
            char* end_p = nullptr;
            long long parsed_id = std::strtoll(target_raw.c_str() + last_underscore + 1, &end_p, 10);
            if (parsed_id > 1000000LL) target_uid = parsed_id;
        }
    } else if (isdigit((unsigned char)target_raw[0])) {
        char* end_p = nullptr;
        long long parsed_num = std::strtoll(target_raw.c_str(), &end_p, 10);
        if (parsed_num > 1000000LL) {
            target_uid = parsed_num;
        } else if (parsed_num >= 1 && parsed_num <= 50 && target_raw.size() <= 2) {
            target_num = (int)parsed_num;
        }
    }

    // Если указано имя одного из наших аккаунтов
    if (target_uid == 0 && target_num == 0) {
        for (const auto& a : accounts) {
            if (is_same_player(a.name, target_raw)) {
                target_uid = a.uid;
                break;
            }
        }
    }

    std::string target_uid_str = (target_uid > 0) ? std::to_string(target_uid) : "";
    std::string target_norm = normalize_nick(target_raw);
    std::string target_raw_lower = to_lower(target_raw);

    if (!is_twin) {
        api->c_reset(ctx);
        api->c_text(ctx, (en
            ? ("🗳 Mafioso: voting for " + target_raw + " (" + std::to_string(accounts.size()) + " acc.)...")
            : ("🗳 Mafioso: голос за " + target_raw + " (" + std::to_string(accounts.size()) + " акк.)...")).c_str());
        api->c_edit(ctx, 0);
    }

    long long bot_id = safe_resolve_bot(ctx, api, OSO_BOT);
    if (bot_id <= 0) bot_id = 5424831786LL; // Официальный ID бота Mafioso

    std::vector<AccountInfo> run_accounts = accounts;
    if (s.human_mode) {
        AccountInfo self_acc;
        if (!human_prepare_self_account(ctx, api, s, accounts, self_acc)) return;
        run_accounts = { self_acc };
    }

    int count = 0;
    std::string matched_target_name;

    for (const auto& acc : run_accounts) {
        char hbuf[65536];
        int hlen = api->twin_get_history_json(ctx, acc.uid, bot_id, 0, 30, 0, hbuf, sizeof(hbuf));
        if (hlen <= 0) return;
        auto msgs = parse_history_json(std::string(hbuf, hlen));

        int target_msg_id = 0;
        std::string target_btn_data;
        std::string cur_btn_name;

        for (const auto& m : msgs) {
            if (m.buttons.empty()) continue;

            bool is_vote_msg = false;
            std::string ltxt = to_lower(m.text);
            if (ltxt.find("повесить") != std::string::npos ||
                ltxt.find("виноватых") != std::string::npos ||
                ltxt.find("голосован") != std::string::npos ||
                ltxt.find("казн") != std::string::npos) {
                is_vote_msg = true;
            }
            if (!is_vote_msg) {
                for (const auto& btn : m.buttons) {
                    if (btn.data.rfind("bpvote_", 0) == 0 || btn.data.find("bpvote") != std::string::npos) {
                        is_vote_msg = true;
                        break;
                    }
                }
            }
            if (!is_vote_msg) continue;

            int btn_idx = 0;
            for (const auto& btn : m.buttons) {
                if (btn.data.empty()) continue;
                btn_idx++;

                // Защита: нельзя голосовать за себя
                if (!btn.data.empty() && btn.data.find(std::to_string(acc.uid)) != std::string::npos) {
                    continue;
                }
                if (is_same_player(acc.name, btn.text)) {
                    continue;
                }

                bool match = false;

                // 1. Точное совпадение по callback
                if (!callback_needle.empty() && btn.data.find(callback_needle) != std::string::npos) {
                    match = true;
                }

                // 2. Совпадение по целевому UID в callback
                if (!match && !target_uid_str.empty() && btn.data.find(target_uid_str) != std::string::npos) {
                    match = true;
                }

                // 3. Совпадение по порядковому номеру кнопки (например, .movesh 4)
                if (!match && target_num > 0) {
                    if (btn_idx == target_num) {
                        match = true;
                    }
                    std::string pfx1 = std::to_string(target_num) + ".";
                    std::string pfx2 = std::to_string(target_num) + " ";
                    if (btn.text.rfind(pfx1, 0) == 0 || btn.text.rfind(pfx2, 0) == 0 ||
                        btn.text.find(" " + pfx1) != std::string::npos) {
                        match = true;
                    }
                }

                // 4. Нечеткое совпадение по имени игрока (фильтрация клантегов/эмодзи/шрифтов)
                if (!match && is_same_player(target_raw, btn.text)) {
                    match = true;
                }

                // 5. Совпадение по нормализованному нику
                if (!match && !target_norm.empty()) {
                    std::string bnorm = normalize_nick(btn.text);
                    if (bnorm.find(target_norm) != std::string::npos) {
                        match = true;
                    }
                }

                // 6. Подстрока в нижнем регистре
                if (!match && !target_raw_lower.empty()) {
                    std::string bl = to_lower(btn.text);
                    if (bl.find(target_raw_lower) != std::string::npos) {
                        match = true;
                    }
                }

                if (match) {
                    target_msg_id = m.id;
                    target_btn_data = btn.data;
                    cur_btn_name = btn.text;
                    break;
                }
            }

            if (target_msg_id != 0) break;
        }

        if (target_msg_id != 0 && !target_btn_data.empty()) {
            api->twin_click_button(ctx, acc.uid, bot_id, target_msg_id, target_btn_data.c_str());
            count++;
            if (matched_target_name.empty()) {
                matched_target_name = cur_btn_name;
            }
        }
    }

    if (!is_twin) {
        api->c_reset(ctx);
        std::string res_msg;
        if (s.human_mode) {
            res_msg = en
                ? ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Mafioso vote (live mode): voting in batches (" + std::to_string(accounts.size()) + " acc., " + std::to_string(s.human_window_sec) + "s)")
                : ("🎭 [MultiTool v" + std::string(MODULE_VERSION) + "] Mafioso vesh (режим живых): голосуем пачками (" + std::to_string(accounts.size()) + " акк., окно " + std::to_string(s.human_window_sec) + "с)");
        } else {
            res_msg = en
                ? ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Mafioso vote: voted from " + std::to_string(count) + " acc.")
                : ("✅ [MultiTool v" + std::string(MODULE_VERSION) + "] Mafioso vesh: проголосовало " + std::to_string(count) + " акк.");
        }
        if (!matched_target_name.empty()) {
            res_msg += (en ? "\n🎯 Target: " : "\n🎯 Цель: ") + matched_target_name;
        }
        api->c_text(ctx, res_msg.c_str());
        api->c_edit(ctx, 0);
    }
}

// Сбор сообщений вниз от reply_id до текущего момента
static std::vector<HistoryMessage> fetch_history_after(koto_ctx* ctx, const koto_api* api, long long chat_id, long long reply_id, long long trigger_id, int& out_scanned) {
    std::vector<HistoryMessage> result;
    out_scanned = 0;
    if (!api->get_history_json) return result;

    int current_offset_id = 0;
    int total_fetched = 0;
    const int max_to_fetch = 300;
    bool reached_reply = false;
    std::vector<char> hbuf(131072, 0);

    while (total_fetched < max_to_fetch && !reached_reply) {
        int hlen = api->get_history_json(ctx, chat_id, current_offset_id, 100, 0, hbuf.data(), (int)hbuf.size() - 1);
        if (hlen <= 2) break;

        auto chunk = parse_history_json(std::string(hbuf.data(), hlen));
        if (chunk.empty()) break;

        long long oldest_id = 0;
        for (const auto& m : chunk) {
            if (oldest_id == 0 || m.id < oldest_id) {
                oldest_id = m.id;
            }
            if (reply_id > 0 && m.id <= reply_id) {
                reached_reply = true;
                break;
            }
            if (m.id != trigger_id) {
                out_scanned++;
                result.push_back(m);
            }
        }

        if (oldest_id == 0 || oldest_id == current_offset_id) break;
        total_fetched += (int)chunk.size();
        current_offset_id = (int)oldest_id;
    }
    return result;
}

// ── .mkgraf (KotoMafia аналитика не проголосовавших) ──────────────────────────
static void cmd_mkgraf(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    api->delete_msg(ctx);
    long long me_id = api->get_me(ctx);

    long long reply_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    const char* rtext_ptr = api->reply_text(ctx);
    if (reply_id == 0 || !rtext_ptr || !*rtext_ptr) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, "mkgraf:", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? " Use this in reply to the alive players list." : " Используйте в ответ на «Живые котики».");
        api->c_send(ctx, me_id, 0);
        return;
    }

    std::string reply_text = rtext_ptr;
    std::vector<std::string> player_lines;
    std::map<std::string, std::string> players; // norm_name -> orig_line

    std::stringstream pss(reply_text);
    std::string pline;
    while (std::getline(pss, pline)) {
        pline = trim(pline);
        if (pline.empty()) continue;
        size_t dot_p = pline.find('.');
        if (dot_p != std::string::npos && dot_p < 5 && isdigit(pline[0])) {
            std::string name_part = trim(pline.substr(dot_p + 1));
            std::string norm = normalize_nick(name_part);
            if (!norm.empty()) {
                player_lines.push_back(pline);
                players[norm] = pline;
            }
        }
    }

    if (players.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, "mkgraf:", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? " No player lines found." : " Строки игроков не найдены.");
        api->c_send(ctx, me_id, 0);
        return;
    }

    long long chat_id = api->chat_id(ctx);
    long long trigger_id = api->msg_id(ctx);
    int scanned = 0;
    auto msgs = fetch_history_after(ctx, api, chat_id, reply_id, trigger_id, scanned);
    if (msgs.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, "mkgraf:", KOTO_ENT_BOLD);
        std::string err = en
            ? (" No votes found in chat history (scanned " + std::to_string(scanned) + " msgs after the player list).")
            : (" Голоса не найдены в истории чата (проверено " + std::to_string(scanned) + " сообщ. от списка игроков вниз).");
        api->c_text(ctx, err.c_str());
        api->c_send(ctx, me_id, 0);
        return;
    }

    std::set<std::string> voted;
    for (const auto& m : msgs) {
        if (m.text.find("проголосовал за") != std::string::npos) {
            if (m.text.find("Котик проголосовал за: Котика") != std::string::npos) continue; // аноним
            size_t ppos = m.text.find("проголосовал за");
            std::string voter = m.text.substr(0, ppos);
            voted.insert(normalize_nick(voter));
        }
    }

    std::vector<std::string> not_voted;
    for (const auto& [norm_p, orig] : players) {
        bool did_vote = false;
        for (const auto& vn : voted) {
            if (vn.find(norm_p) != std::string::npos || norm_p.find(vn) != std::string::npos) {
                did_vote = true;
                break;
            }
        }
        if (!did_vote) not_voted.push_back(orig);
    }

    api->c_reset(ctx);
    if (!not_voted.empty()) {
        std::string title = get_chat_title(ctx, api, chat_id);
        api->c_fmt(ctx, (en ? ("KotoMafia — Report \"" + title + "\"\n\n") : ("КотоМафия — Отчёт \"" + title + "\"\n\n")).c_str(), KOTO_ENT_BOLD);
        api->c_fmt(ctx, (en ? ("Did not vote (" + std::to_string(not_voted.size()) + "):\n") : ("Не проголосовали (" + std::to_string(not_voted.size()) + "):\n")).c_str(), KOTO_ENT_BOLD);
        for (const auto& l : not_voted) api->c_text(ctx, (l + "\n").c_str());
    } else {
        api->c_text(ctx, "✅ ");
        api->c_fmt(ctx, en ? "mkgraf: Everyone voted!" : "mkgraf: Все проголосовали!", KOTO_ENT_BOLD);
    }
    api->c_send(ctx, me_id, 0);
}

// ── .mbaku (Baku аналитика не проголосовавших) ───────────────────────────────
static void cmd_mbaku(koto_ctx* ctx, const koto_api* api) {
    if (is_running_on_twin(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_TRUSTED)) return;
    bool en = is_en_lang(ctx, api);
    api->delete_msg(ctx);
    long long me_id = api->get_me(ctx);

    long long reply_id = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    const char* rtext_ptr = api->reply_text(ctx);
    if (reply_id == 0 || !rtext_ptr || !*rtext_ptr) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, en ? "BakuSearch Error:\n" : "BakuSearch Ошибка:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "Use this command in reply to the alive players list." : "Эту команду нужно использовать в ответ на список живых игроков.");
        api->c_send(ctx, me_id, 0);
        return;
    }

    std::string reply_text = rtext_ptr;
    std::vector<std::string> player_lines;
    std::vector<std::string> player_identifiers;

    std::stringstream pss(reply_text);
    std::string pline;
    while (std::getline(pss, pline)) {
        pline = trim(pline);
        if (pline.empty()) continue;
        size_t dot_p = pline.find('.');
        if (dot_p != std::string::npos && dot_p < 5 && isdigit(pline[0])) {
            player_lines.push_back(pline);
            player_identifiers.push_back(trim(pline.substr(dot_p + 1)));
        }
    }

    if (player_lines.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, en ? "BakuSearch Error:\n" : "BakuSearch Ошибка:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "No player lines found in the replied message." : "В отвеченном сообщении не найдены строки игроков.");
        api->c_send(ctx, me_id, 0);
        return;
    }

    const char* args_ptr = api->cmd_args(ctx);
    std::string mode = args_ptr ? to_lower(trim(args_ptr)) : "";

    long long chat_id = api->chat_id(ctx);
    long long trigger_id = api->msg_id(ctx);
    int scanned = 0;
    auto msgs = fetch_history_after(ctx, api, chat_id, reply_id, trigger_id, scanned);
    if (msgs.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, "⚠️ ");
        api->c_fmt(ctx, en ? "BakuSearch Error:\n" : "BakuSearch Ошибка:\n", KOTO_ENT_BOLD);
        std::string err = en
            ? ("No votes found in chat history (scanned " + std::to_string(scanned) + " msgs after the player list).")
            : ("Голоса не найдены в истории чата (проверено " + std::to_string(scanned) + " сообщ. от списка игроков вниз).");
        api->c_text(ctx, err.c_str());
        api->c_send(ctx, me_id, 0);
        return;
    }

    std::set<std::string> voted;
    for (const auto& m : msgs) {
        if (m.text.find("голосовал") != std::string::npos) {
            std::stringstream ss(m.text);
            std::string line;
            while (std::getline(ss, line)) {
                line = trim(line);
                if (line.find("голосовал") == std::string::npos) continue;
                if (line.find("Мэр голосовал") != std::string::npos || line.find("Мэр проголосовал") != std::string::npos) {
                    voted.insert(clean_nick_baku("🎖 Мэр"));
                    voted.insert("Мэр");
                    voted.insert("🎖 Мэр");
                    continue;
                }
                size_t prog_pos = line.find("проголосовал");
                size_t gol_pos = line.find("голосовал");
                size_t gpos = (prog_pos != std::string::npos) ? prog_pos : gol_pos;

                std::string nick = line.substr(0, gpos);
                size_t s = nick.find_first_not_of(" \t\r\n");
                if (s != std::string::npos) nick.erase(0, s);
                const std::string ballot_box = "\xF0\x9F\x97\xB3"; // 🗳
                if (nick.rfind(ballot_box, 0) == 0) {
                    nick.erase(0, ballot_box.size());
                }
                std::string cl = clean_nick_baku(nick);
                if (!cl.empty()) voted.insert(cl);
            }
        }
    }

    std::vector<std::string> not_voted;
    for (size_t i = 0; i < player_lines.size(); ++i) {
        std::string cl = clean_nick_baku(player_identifiers[i]);
        bool found = false;
        if (voted.count(cl) > 0) {
            found = true;
        } else {
            std::string lower_id = to_lower(cl);
            for (const auto& vn : voted) {
                if (lower_id == to_lower(vn)) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) not_voted.push_back(player_lines[i]);
    }

    if (mode == "red") {
        std::vector<std::string> fil;
        for (const auto& p : not_voted) if (p.find("🔴") != std::string::npos) fil.push_back(p);
        not_voted = std::move(fil);
    } else if (mode == "blue") {
        std::vector<std::string> fil;
        for (const auto& p : not_voted) if (p.find("🔵") != std::string::npos) fil.push_back(p);
        not_voted = std::move(fil);
    }

    api->c_reset(ctx);
    if (!not_voted.empty()) {
        std::string title = get_chat_title(ctx, api, chat_id);
        api->c_fmt(ctx, (en ? ("Report from chat \"" + title + "\"\n\n") : ("Отчёт из чата \"" + title + "\"\n\n")).c_str(), KOTO_ENT_BOLD);
        api->c_fmt(ctx, en ? "Did not vote:\n" : "Не голосовали:\n", KOTO_ENT_BOLD);
        for (const auto& l : not_voted) api->c_text(ctx, (l + "\n").c_str());
    } else {
        api->c_text(ctx, "✅ ");
        api->c_fmt(ctx, en ? "BakuSearch: Everyone voted" : "BakuSearch: Все проголосовали", KOTO_ENT_BOLD);
    }
    api->c_send(ctx, me_id, 0);
}

// ════════════════════════════════════════════════════════════════════════════
// WATCHER (COMBAT ARENA WATCHER)
// ════════════════════════════════════════════════════════════════════════════

static std::string detect_combat_color(const std::string& s) {
    // 6 новых цветов Combat + 2 старых (⚫ матчит и ⚫, и ⚫️)
    static const char* COLORS[] = {
        "🔵", "🟢", "🔴", "🟣", "⚫", "🟡", "🌝", "🌚"
    };
    for (const char* c : COLORS) {
        if (s.find(c) != std::string::npos) return std::string(c);
    }
    return "";
}

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    const char* txt_ptr = api->msg_text(ctx);
    long long cur_chat = api->chat_id(ctx);
    std::string text = (txt_ptr && *txt_ptr) ? std::string(txt_ptr) : std::string();

    bool is_alive_list  = !text.empty() && text.find("Живые игроки:") != std::string::npos;
    bool is_combat_vote = !text.empty() && text.find("Кого бы хотел убить?") != std::string::npos;

    Settings s = load_settings_fast(ctx, api);
    bool in_arena = (s.arena_id != 0 && cur_chat == s.arena_id);

    // 0a. Сбор ролей и союзников из ЛС ботов (всегда, для .munk и .mautounknown) + мгновенный авто-слив ролей (.mautorole)
    if (cur_chat > 0 && !text.empty() && (!api->is_outgoing || !api->is_outgoing(ctx))) {
        bool is_ally = is_allies_text(text);
        bool is_role = !is_ally && is_any_role_text(text);
        time_t now_pm = std::time(nullptr);
        if (is_ally) {
            record_allies_from_text(text, now_pm);
        } else if (is_role && api->get_me_name) {
            char nbuf[256] = {0};
            if (api->get_me_name(ctx, nbuf, sizeof(nbuf)) > 0) {
                record_single_role(nbuf, text, now_pm);
            }
        }
        if (s.auto_role && s.tourney_chat_id != 0 && (is_ally || is_role)) {
            long long me_uid = api->get_me ? api->get_me(ctx) : 0;
            int mid_i = api->msg_id ? (int)api->msg_id(ctx) : 0;
            if (me_uid > 0 && mid_i > 0) {
                bool frozen = false;
                if (!s.frozen_twins.empty()) {
                    std::string uid_s = std::to_string(me_uid);
                    if (s.frozen_twins.count(uid_s) > 0) {
                        frozen = true;
                    } else if (api->get_me_name) {
                        char nbuf[256] = {0};
                        if (api->get_me_name(ctx, nbuf, sizeof(nbuf)) > 0 && s.frozen_twins.count(nbuf) > 0) {
                            frozen = true;
                        }
                    }
                }
                if (!frozen) {
                    bool should_fwd = false;
                    {
                        std::lock_guard<std::mutex> lk(g_cache_mu);
                        if (g_auto_role_forwarded.size() > 512) g_auto_role_forwarded.clear();
                        should_fwd = g_auto_role_forwarded.insert({me_uid, mid_i}).second;
                    }
                    if (should_fwd) {
                        bool allow_fwd = true;
                        if (is_ally) {
                            allow_fwd = claim_allies_forward_slot(text, s.dedup_allies);
                        }
                        if (allow_fwd) {
                            api->twin_forward_messages(ctx, me_uid, cur_chat, &mid_i, 1, s.tourney_chat_id);
                        }
                    }
                }
            }
        }
    }

    // 0a2. Сбор пересланных ролей и союзов прямо в турнирном лог-чате (включая игроков вне юзербота!) + автозакреп неизвестных
    if (s.tourney_chat_id != 0 && cur_chat == s.tourney_chat_id && !text.empty()) {
        time_t now_tc = std::time(nullptr);
        bool is_out = (api->is_outgoing && api->is_outgoing(ctx));
        if (s.auto_pin_unknown && is_out && api->host_action_json &&
            (text.rfind("❓ Неизвестные", 0) == 0 || text.rfind("❓ Unknown enemies", 0) == 0)) {
            long long pmid = api->msg_id ? api->msg_id(ctx) : 0;
            if (pmid > 0) {
                char pin_req[256];
                std::snprintf(pin_req, sizeof(pin_req),
                              "{\"chat_id\":%lld,\"msg_id\":%lld,\"unpin\":false,\"silent\":true}",
                              s.tourney_chat_id, pmid);
                api->host_action_json(ctx, "telegram.messages.pin.v1", pin_req);
            }
        }
        if (is_allies_text(text)) {
            record_allies_from_text(text, now_tc);
            mark_allies_already_in_log(text);
        } else if (is_any_role_text(text)) {
            std::string sender_name;
            if (api->is_outgoing && api->is_outgoing(ctx)) {
                char nbuf[256] = {0};
                if (api->get_me_name && api->get_me_name(ctx, nbuf, sizeof(nbuf)) > 0) {
                    sender_name = trim(nbuf);
                }
            } else {
                long long sid = api->sender_id ? api->sender_id(ctx) : 0;
                if (sid > 0 && api->user_name) {
                    char ubuf[256] = {0};
                    if (api->user_name(ctx, sid, ubuf, sizeof(ubuf)) > 0) {
                        sender_name = trim(ubuf);
                    }
                }
            }
            if (!sender_name.empty()) {
                record_single_role(sender_name, text, now_tc);
            }
        }
    }

    // 0b. Трекер игры на арене: "Игра начинается!" -> один раз парсим первый "Живые игроки" -> неблокирующий таймер автосписка неизвестных
    if (in_arena && !text.empty()) {
        time_t now_ts = std::time(nullptr);
        if (text.find("Игра начинается") != std::string::npos ||
            text.find("Игра началась") != std::string::npos ||
            text.find("начинает свою игру") != std::string::npos ||
            text.find("Город ветров") != std::string::npos) {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            if (now_ts - g_unk.game_started_at > 5) {
                g_unk.waiting_first_alive = true;
                g_unk.alive_captured = false;
                g_unk.unknown_posted = false;
                g_unk.handling_alive = false;
                g_unk.game_started_at = now_ts;
                g_unk.post_due_at = 0;
                g_unk.alive_msg_id = 0;
                g_unk.my_color.clear();
                g_unk.alive_players.clear();
                g_allies_dedup_ts.clear();
                // Оставляем только сверхсвежие союзы (<=20 сек), пришедшие одновременно со стартом игры
                g_unk.known_allies.erase(
                    std::remove_if(g_unk.known_allies.begin(), g_unk.known_allies.end(),
                                   [now_ts](const KnownAllyEntry& e) { return now_ts - e.seen_at > 20; }),
                    g_unk.known_allies.end());
            }
        } else if (text.find("Живые игроки") != std::string::npos) {
            bool should_capture = false;
            long long mid_w = api->msg_id ? api->msg_id(ctx) : 0;
            {
                std::lock_guard<std::mutex> lk(g_cache_mu);
                if (g_unk.waiting_first_alive && !g_unk.handling_alive && (now_ts - g_unk.game_started_at <= 120)) {
                    g_unk.handling_alive = true;
                    g_unk.waiting_first_alive = false;
                    g_unk.alive_msg_id = mid_w;
                    should_capture = true;
                }
            }

            if (should_capture) {
                auto alive = parse_alive_players_block(text);
                auto accounts = get_active_accounts(ctx, api, s);
                std::string my_color = detect_my_team_color(alive, accounts, s.color_source);
                int wait_sec = s.unknown_delay_sec;
                if (wait_sec < 1) wait_sec = 1;
                if (wait_sec > 60) wait_sec = 60;
                {
                    std::lock_guard<std::mutex> lk(g_cache_mu);
                    g_unk.alive_players = alive;
                    g_unk.my_color = my_color;
                    g_unk.alive_captured = !alive.empty();
                    if (s.auto_unknown && s.tourney_chat_id != 0 && !alive.empty()) {
                        // Неблокирующий таймер: НЕ спим в on_watch, чтобы твинки мгновенно переслали все роли и союзы!
                        g_unk.post_due_at = now_ts + wait_sec;
                    }
                }
            }
        }
    }

    // 0c. Неблокирующая отправка автосписка неизвестных по истечении таймера (post_due_at)
    if (s.auto_unknown && s.tourney_chat_id != 0) {
        time_t now_ts = std::time(nullptr);
        bool due_now = false;
        std::vector<AlivePlayerEntry> alive_snap;
        std::string my_color_snap;
        time_t since_ts = 0;
        bool is_twin_w = is_running_on_twin(ctx, api);
        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            if (g_unk.post_due_at > 0 && !g_unk.unknown_posted && g_unk.alive_captured &&
                now_ts >= g_unk.post_due_at) {
                // Первые 2 секунды отдаём приоритет основе; если основа не триггернулась — отправит любой твинк
                if (!is_twin_w || now_ts >= g_unk.post_due_at + 2) {
                    g_unk.unknown_posted = true;
                    g_unk.post_due_at = 0;
                    alive_snap = g_unk.alive_players;
                    my_color_snap = g_unk.my_color;
                    if (g_unk.game_started_at > 0) since_ts = g_unk.game_started_at - 10;
                    due_now = true;
                }
            }
        }
        if (due_now && !alive_snap.empty()) {
            auto accounts = get_active_accounts(ctx, api, s);
            // Перепроверяем цвет по актуальной настройке color_source (auto/main/twins)
            std::string det = detect_my_team_color(alive_snap, accounts, s.color_source);
            if (!det.empty()) my_color_snap = det;
            // Контрольно добираем все пересланные роли/союзы из лог-чата (включая игроков вне юба)
            scan_tourney_chat_for_roles(ctx, api, s.tourney_chat_id, since_ts, accounts);
            std::vector<KnownAllyEntry> allies_snap;
            {
                std::lock_guard<std::mutex> lk(g_cache_mu);
                allies_snap = g_unk.known_allies;
            }
            bool en = is_en_lang(ctx, api);
            if (build_unknown_report(ctx, api, en, alive_snap, my_color_snap, allies_snap, accounts)) {
                api->c_send(ctx, s.tourney_chat_id, 0);
            }
        }
    }

    // 0. Безопасное кэширование свежих кнопок 👍/👎 (линч) в арене для мгновенного .mlike / .mdis
    if (in_arena && !is_alive_list && !is_combat_vote && api->msg_buttons_json) {
        char bbuf[8192];
        int blen = api->msg_buttons_json(ctx, bbuf, sizeof(bbuf));
        if (blen > 2) {
            auto btns = parse_buttons_json(std::string(bbuf, blen));
            bool has_confirm = false;
            for (const auto& b : btns) {
                if (b.text.find("👍") != std::string::npos || b.text.find("👎") != std::string::npos ||
                    b.data.find("lynch_confirm") != std::string::npos ||
                    b.data.rfind("like_", 0) == 0 || b.data.rfind("diss_", 0) == 0 ||
                    b.data.rfind("like:", 0) == 0 || b.data.rfind("dislike:", 0) == 0) {
                    has_confirm = true;
                    break;
                }
            }
            if (has_confirm) {
                std::lock_guard<std::mutex> lk(g_cache_mu);
                g_lynch_cache = { cur_chat, (int)api->msg_id(ctx), std::time(nullptr), std::move(btns) };
            }
        }
    }

    if (!is_alive_list && !is_combat_vote) return 0;
    if (!s.enabled_combat) return 0;
    // Для групповых чатов проверяем arena_id; для ЛС бота (cur_chat > 0, куда приходит "Кого бы хотел убить?") — пропускаем!
    if (cur_chat < 0 && s.arena_id != 0 && cur_chat != s.arena_id) return 0;

    // 1. Определение своего цвета ("Живые игроки:")
    if (is_alive_list) {
        long long mid = api->msg_id ? api->msg_id(ctx) : 0;
        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            if (mid > 0 && g_last_alive_chat == cur_chat && g_last_alive_msg_id == mid) return 0;
            g_last_alive_chat = cur_chat;
            g_last_alive_msg_id = mid;
        }
        auto accounts = get_active_accounts(ctx, api, s);
        size_t start = text.find("Живые игроки:");
        size_t end = text.find("Из них:");
        if (start != std::string::npos) {
            std::string section = (end != std::string::npos && end > start)
                                  ? text.substr(start, end - start)
                                  : text.substr(start);
            std::stringstream ss(section);
            std::string line;
            while (std::getline(ss, line)) {
                line = trim(line);
                std::string color = detect_combat_color(line);
                if (color.empty()) continue;

                for (const auto& acc : accounts) {
                    if (is_same_player(acc.name, line)) {
                        std::string k = "combat_color_" + std::to_string(acc.uid);
                        api->db_set(ctx, k.c_str(), color.c_str());
                        {
                            std::lock_guard<std::mutex> lk(g_cache_mu);
                            g_cached_colors[acc.uid] = color;
                        }
                        if (acc.is_main) {
                            api->db_set(ctx, "my_combat_color", color.c_str());
                        }
                    }
                }
            }
        }
    }
    // 2. Голосование ("Кого бы хотел убить?")
    else if (is_combat_vote) {
        long long mid = api->msg_id ? api->msg_id(ctx) : 0;
        long long me_uid = api->get_me ? api->get_me(ctx) : 0;
        bool is_pm = (cur_chat > 0);
        {
            std::lock_guard<std::mutex> lk(g_cache_mu);
            if (is_pm) {
                if (mid > 0 && me_uid > 0 && g_last_pm_vote_msg_by_uid[me_uid] == mid) return 0;
                if (me_uid > 0) g_last_pm_vote_msg_by_uid[me_uid] = mid;
            } else {
                if (mid > 0 && g_last_vote_chat == cur_chat && g_last_vote_msg_id == mid) return 0;
                g_last_vote_chat = cur_chat;
                g_last_vote_msg_id = mid;
            }
        }
        char bbuf[16384];
        int blen = api->msg_buttons_json ? api->msg_buttons_json(ctx, bbuf, sizeof(bbuf)) : 0;
        if (blen <= 0) return 0;
        auto buttons = parse_buttons_json(std::string(bbuf, blen));
        if (buttons.empty()) return 0;

        auto accounts = get_active_accounts(ctx, api, s);
        if (is_pm && me_uid > 0) {
            // В ЛС бота сообщение принадлежит конкретному аккаунту (me_uid) — кликаем только им!
            std::vector<AccountInfo> only_me;
            for (const auto& a : accounts) {
                if (a.uid == me_uid) { only_me.push_back(a); break; }
            }
            accounts = std::move(only_me);
        }
        if (accounts.empty()) return 0;

        // Определяем цвет команды каждой кнопки (поддержка всех 6 цветов + 🌝/🌚)
        std::vector<std::string> btn_colors;
        btn_colors.reserve(buttons.size());
        for (const auto& btn : buttons) {
            btn_colors.push_back(detect_combat_color(btn.text));
        }

        // Определяем команду каждого аккаунта (кнопки -> RAM-кэш -> БД fallback)
        std::map<long long, std::string> acc_colors;
        for (const auto& acc : accounts) {
            std::string c;
            std::string uid_str = std::to_string(acc.uid);
            for (size_t i = 0; i < buttons.size(); ++i) {
                const auto& btn = buttons[i];
                if ((!btn.data.empty() && btn.data.find(uid_str) != std::string::npos) ||
                    is_same_player(acc.name, btn.text)) {
                    c = btn_colors[i];
                    break;
                }
            }
            if (c.empty()) {
                std::lock_guard<std::mutex> lk(g_cache_mu);
                auto it = g_cached_colors.find(acc.uid);
                if (it != g_cached_colors.end()) c = it->second;
            }
            if (c.empty()) {
                char cbuf[32] = {0};
                std::string k = "combat_color_" + uid_str;
                int clen = api->db_get(ctx, k.c_str(), cbuf, sizeof(cbuf));
                if (clen > 0) c = std::string(cbuf, clen);
            }
            if (c.empty() && acc.is_main) {
                char cbuf[32] = {0};
                int clen = api->db_get(ctx, "my_combat_color", cbuf, sizeof(cbuf));
                if (clen > 0) c = std::string(cbuf, clen);
            }
            acc_colors[acc.uid] = c;
        }

        if (s.vote_delay_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(s.vote_delay_ms));
        }

        int voted_count = 0;
        for (const auto& acc : accounts) {
            if (acc.uid <= 0) continue;
            std::string my_c = acc_colors[acc.uid];
            std::string uid_str = std::to_string(acc.uid);

            // Враги: все кнопки с другим цветом команды (для 2..6 команд), исключая себя и союзников своего цвета
            std::vector<const MsgButton*> valid_targets;
            for (size_t i = 0; i < buttons.size(); ++i) {
                const auto& btn = buttons[i];
                if (!btn.data.empty() && btn.data.find(uid_str) != std::string::npos) continue;
                if (is_same_player(acc.name, btn.text)) continue;
                if (!my_c.empty() && btn_colors[i] == my_c) continue;
                valid_targets.push_back(&btn);
            }

            if (valid_targets.empty()) continue;

            const MsgButton* target_btn = nullptr;
            if (s.combat_mode == "name" && !s.combat_target_name.empty()) {
                for (const auto* b : valid_targets) {
                    if (is_same_player(s.combat_target_name, b->text)) {
                        target_btn = b;
                        break;
                    }
                }
            }
            if (!target_btn) {
                if (s.combat_mode == "prelast" && valid_targets.size() >= 2) {
                    target_btn = valid_targets[valid_targets.size() - 2];
                } else {
                    target_btn = valid_targets.back();
                }
            }

            if (target_btn && !target_btn->data.empty()) {
                api->twin_click_button(ctx, acc.uid, cur_chat, api->msg_id(ctx), target_btn->data.c_str());
                voted_count++;
            }
        }

        return voted_count > 0 ? 1 : 0;
    }

    return 0;
}

// ── Реестр команд модуля ──────────────────────────────────────────────────────
static const koto_command MAFIA_COMMANDS[] = {
    {"mset",      cmd_mset,      KOTO_LEVEL_TRUSTED, "[ru] Установить лог-чат или арену [en] Set tournament log chat or arena", "<tourney|arena> [id]"},
    {"mdelay",    cmd_mdelay,    KOTO_LEVEL_TRUSTED, "[ru] Задержка голосования (мс) [en] Set voting delay (ms)", "[ms]"},
    {"mhuman",    cmd_mhuman,    KOTO_LEVEL_TRUSTED, "[ru] Режим живых игроков [en] Live players simulation mode", "[on|off|status|set ...]"},
    {"msettings", cmd_msettings, KOTO_LEVEL_TRUSTED, "[ru] Текущие настройки и статус твинков [en] Current settings and twins status", NULL},
    {"mfreeze",   cmd_mfreeze,   KOTO_LEVEL_TRUSTED, "[ru] Заморозить/разморозить твинка [en] Freeze or unfreeze a twin account", "[name]"},
    {"mcombat",   cmd_mcombat,   KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл Combat авто-голосование [en] Toggle Combat auto-voting", "<on|off>"},
    {"mpanel",    cmd_mpanel,    KOTO_LEVEL_OWNER,   "[ru] Вкл/выкл плавающую 3-кнопочную панель Combat поверх окон [en] Toggle floating 3-button Combat overlay bar", "[on|off]"},
    {"mlast",     cmd_mlast,     KOTO_LEVEL_TRUSTED, "[ru] Combat: голос в последнего врага [en] Combat: vote for the last enemy", NULL},
    {"mprelast",  cmd_mprelast,  KOTO_LEVEL_TRUSTED, "[ru] Combat: голос в предпоследнего врага [en] Combat: vote for the penultimate enemy", NULL},
    {"mvesh",     cmd_mvesh,     KOTO_LEVEL_TRUSTED, "[ru] Combat: голос в конкретного игрока [en] Combat: vote for a specific player", "<name>"},
    {"mreg",      cmd_mreg,      KOTO_LEVEL_TRUSTED, "[ru] Регистрация всех аккаунтов в игре [en] Register all accounts in a game", "<link|start_param>"},
    {"mbvesh",    cmd_mbvesh,    KOTO_LEVEL_TRUSTED, "[ru] Baku: голос за игрока через ЛС [en] Baku: vote for a player via PM", "<nick|num|UID>"},
    {"mblike",    cmd_mblike,    KOTO_LEVEL_TRUSTED, "[ru] Baku: подтвердить линч (лайк) [en] Baku: confirm lynch (like)", NULL},
    {"mbdis",     cmd_mbdis,     KOTO_LEVEL_TRUSTED, "[ru] Baku: оправдать (дизлайк) [en] Baku: spare player (dislike)", NULL},
    {"mrole",       cmd_mrole,       KOTO_LEVEL_TRUSTED, "[ru] Скан ролей из ЛС в лог-чат [en] Scan roles from bot PM to log chat", "[combat|true|baku|koto|oso]"},
    {"mautorole",   cmd_mautorole,   KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл авто-слив ролей из ЛС в лог-чат [en] Toggle instant auto-forwarding of roles to log chat", "[on|off]"},
    {"mautounknown",cmd_mautounknown,KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл автосписок неизвестных противников [en] Toggle auto-list of unknown enemies", "[on|off]"},
    {"mcolorsrc",   cmd_mcolorsrc,   KOTO_LEVEL_TRUSTED, "[ru] Источник цвета команды (auto/main/twins) [en] Team color detection source (auto/main/twins)", "[auto|main|twins]"},
    {"munkdelay",   cmd_munkdelay,   KOTO_LEVEL_TRUSTED, "[ru] Таймер сбора ролей для неизвестных (1-60 сек) [en] Unknowns collection timer (1-60 sec)", "[sec]"},
    {"mautopin",    cmd_mautopin,    KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл автозакреп списка неизвестных в лог-чате [en] Toggle auto-pin for unknown enemies list", "[on|off]"},
    {"mallydedup",  cmd_mallydedup,  KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл антидубль пересылки союзов [en] Toggle duplicate blocker for allies forwarding", "[on|off]"},
    {"munk",        cmd_munk,        KOTO_LEVEL_TRUSTED, "[ru] Список неизвестных противников в текущей игре [en] List unknown enemies in the current game", NULL},
    {"munknown",    cmd_munk,        KOTO_LEVEL_TRUSTED, "[ru] Список неизвестных противников (алиас .munk) [en] List unknown enemies (alias for .munk)", NULL},
    {"mlike",     cmd_mlike,     KOTO_LEVEL_TRUSTED, "[ru] Combat/Oso/True/Koto: подтвердить линч [en] Combat/Oso/True/Koto: confirm lynch", "[oso|true|koto]"},
    {"mdis",      cmd_mdis,      KOTO_LEVEL_TRUSTED, "[ru] Combat/Oso/True/Koto: оправдать [en] Combat/Oso/True/Koto: spare player", "[oso|true|koto]"},
    {"mprofile",  cmd_mprofile,  KOTO_LEVEL_TRUSTED, "[ru] Отправить /profile в Combat со всех акк. [en] Send /profile to Combat from all accounts", NULL},
    {"mtrue",     cmd_mtrue,     KOTO_LEVEL_TRUSTED, "[ru] Вкл/выкл TrueMafia режим [en] Toggle TrueMafia mode", "<on|off>"},
    {"mtvesh",    cmd_mtvesh,    KOTO_LEVEL_TRUSTED, "[ru] TrueMafia: голос за игрока [en] TrueMafia: vote for a player", "<nick>"},
    {"mkvesh",    cmd_mkvesh,    KOTO_LEVEL_TRUSTED, "[ru] KotoMafia: голос за игрока через ЛС [en] KotoMafia: vote for a player via PM", "<nick>"},
    {"mkgraf",    cmd_mkgraf,    KOTO_LEVEL_TRUSTED, "[ru] KotoMafia: поиск не проголосовавших [en] KotoMafia: find non-voters", NULL},
    {"mbaku",     cmd_mbaku,     KOTO_LEVEL_TRUSTED, "[ru] Baku: поиск не проголосовавших [en] Baku: find non-voters", "[red|blue]"},
    {"movesh",    cmd_movesh,    KOTO_LEVEL_TRUSTED, "[ru] Mafioso: голос за игрока через ЛС [en] Mafioso: vote for a player via PM", "<nick|num|UID|callback>"},
    {"mosh",      cmd_movesh,    KOTO_LEVEL_TRUSTED, "[ru] Mafioso: голос за игрока (алиас .movesh) [en] Mafioso: vote for a player (alias for .movesh)", "<nick|num|UID|callback>"},
    {"bpvote",    cmd_movesh,    KOTO_LEVEL_TRUSTED, "[ru] Mafioso: голос по callback/UID (алиас .movesh) [en] Mafioso: vote by callback/UID (alias for .movesh)", "<callback|UID|nick>"},
    {"oso",       cmd_movesh,    KOTO_LEVEL_TRUSTED, "[ru] Mafioso: голос за игрока (алиас .movesh) [en] Mafioso: vote for a player (alias for .movesh)", "<nick|num|UID|callback>"}
};

// ── Обработчик нажатий inline-кнопок (on_callback) ───────────────────────────
static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* data_ptr = api->cb_data(ctx);
    if (!data_ptr) return;
    bool is_mfz  = (strncmp(data_ptr, "mfz:", 4) == 0);
    bool is_mcfg = (strncmp(data_ptr, "mcfg:", 5) == 0);
    if (!is_mfz && !is_mcfg) return;

    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
    long long me = api->get_me ? api->get_me(ctx) : 0;

    bool allowed = (me != 0 && sender == me);
    if (!allowed && api->check_permission) {
        allowed = (api->check_permission(ctx, KOTO_LEVEL_TRUSTED) != 0);
    }

    bool en = is_en_lang(ctx, api);
    if (!allowed) {
        api->cb_answer(ctx, en ? "⛔ Owner only!" : "⛔ Эта панель только для владельца!", 1);
        return;
    }
    std::string data = data_ptr;

    if (data == "mfz:close" || data == "mcfg:close") {
        api->cb_answer(ctx, en ? "Closed" : "Закрыто", 0);
        api->delete_msg(ctx);
        return;
    }

    if (data == "mcfg:open") {
        Settings s = load_settings(ctx, api);
        api->cb_answer(ctx, en ? "Settings" : "Настройки", 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:freeze") {
        Settings s = load_settings(ctx, api);
        api->cb_answer(ctx, en ? "Twin freeze" : "Заморозка твинков", 0);
        render_mfreeze(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data.rfind("mcfg:bot:", 0) == 0) {
        std::string key = normalize_bot_key(data.substr(9));
        if (key.empty()) key = "auto";
        Settings s = load_settings(ctx, api);
        s.active_bot = key;
        if (key == "true") s.enabled_true = true;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, ((en ? "Bot: " : "Бот: ") + bot_display_label(key, en)).c_str(), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:combat") {
        Settings s = load_settings(ctx, api);
        s.enabled_combat = !s.enabled_combat;
        save_settings(ctx, api, s);
        api->cb_answer(ctx,
                       en ? (s.enabled_combat ? "Combat auto-vote: ON ✅" : "Combat auto-vote: OFF ❌")
                          : (s.enabled_combat ? "Combat авто-голос: ВКЛ ✅" : "Combat авто-голос: ВЫКЛ ❌"),
                       0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:human") {
        Settings s = load_settings(ctx, api);
        s.human_mode = !s.human_mode;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, en ? (s.human_mode ? "Live mode: ON ✅" : "Live mode: OFF ❌")
                               : (s.human_mode ? "Режим живых: ВКЛ ✅" : "Режим живых: ВЫКЛ ❌"), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:autorole") {
        Settings s = load_settings(ctx, api);
        s.auto_role = !s.auto_role;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, en ? (s.auto_role ? "Auto-roles: ON ✅" : "Auto-roles: OFF ❌")
                               : (s.auto_role ? "Авто-роли: ВКЛ ✅" : "Авто-роли: ВЫКЛ ❌"), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:autounknown") {
        Settings s = load_settings(ctx, api);
        s.auto_unknown = !s.auto_unknown;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, en ? (s.auto_unknown ? "Unknowns list: ON ✅" : "Unknowns list: OFF ❌")
                               : (s.auto_unknown ? "Неизвестные: ВКЛ ✅" : "Неизвестные: ВЫКЛ ❌"), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:colorsrc") {
        Settings s = load_settings(ctx, api);
        if (s.color_source == "auto") s.color_source = "main";
        else if (s.color_source == "main") s.color_source = "twins";
        else s.color_source = "auto";
        save_settings(ctx, api, s);
        std::string lbl = (s.color_source == "main") ? (en ? "Color: Main" : "Цвет: Основа")
                        : (s.color_source == "twins") ? (en ? "Color: Twins" : "Цвет: Твинки")
                        : (en ? "Color: Auto" : "Цвет: Авто");
        api->cb_answer(ctx, lbl.c_str(), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:unkdelay") {
        Settings s = load_settings(ctx, api);
        if (s.unknown_delay_sec < 5) s.unknown_delay_sec = 5;
        else if (s.unknown_delay_sec < 10) s.unknown_delay_sec = 10;
        else if (s.unknown_delay_sec < 15) s.unknown_delay_sec = 15;
        else if (s.unknown_delay_sec < 20) s.unknown_delay_sec = 20;
        else if (s.unknown_delay_sec < 30) s.unknown_delay_sec = 30;
        else s.unknown_delay_sec = 5;
        save_settings(ctx, api, s);
        std::string lbl = (en ? "⏱ Wait: " : "⏱ Таймер: ") + std::to_string(s.unknown_delay_sec) + (en ? "s" : "с");
        api->cb_answer(ctx, lbl.c_str(), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:autopin") {
        Settings s = load_settings(ctx, api);
        s.auto_pin_unknown = !s.auto_pin_unknown;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, en ? (s.auto_pin_unknown ? "📌 Pin: ON ✅" : "📌 Pin: OFF ❌")
                               : (s.auto_pin_unknown ? "📌 Закреп: ВКЛ ✅" : "📌 Закреп: ВЫКЛ ❌"), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:dedup") {
        Settings s = load_settings(ctx, api);
        s.dedup_allies = !s.dedup_allies;
        save_settings(ctx, api, s);
        api->cb_answer(ctx, en ? (s.dedup_allies ? "🛡 Dedup: ON ✅" : "🛡 Dedup: OFF ❌")
                               : (s.dedup_allies ? "🛡 Антидубль: ВКЛ ✅" : "🛡 Антидубль: ВЫКЛ ❌"), 0);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data == "mcfg:panel") {
        bool running = false;
        bool perm = true;
        bool ok = call_combat_panel(ctx, api, "toggle", running, perm);
        if (!ok) {
            api->cb_answer(ctx, en ? "Update APK for mini-bar support" : "Обновите APK для поддержки мини-панели", 1);
        } else if (!perm) {
            api->cb_answer(ctx, en ? "Allow 'Display over other apps'" : "Выдайте разрешение «Поверх других окон»", 1);
        } else {
            api->cb_answer(ctx,
                           en ? (running ? "Mini-bar: ON 🖥️" : "Mini-bar: OFF")
                              : (running ? "Мини-панель: ВКЛ 🖥️" : "Мини-панель: ВЫКЛ"),
                           0);
        }
        Settings s = load_settings(ctx, api);
        render_msettings(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }

    if (data.rfind("mfz:toggle:", 0) == 0) {
        std::string target = data.substr(11);
        Settings s = load_settings(ctx, api);
        auto accounts = get_all_accounts(ctx, api, s);

        std::string display_name = target;
        std::string alt_key;
        for (const auto& a : accounts) {
            std::string uid_s = std::to_string(a.uid);
            if (target == uid_s || target == a.name) {
                display_name = a.name;
                alt_key = (target == uid_s) ? a.name : uid_s;
                break;
            }
        }

        bool was_frozen = (s.frozen_twins.count(target) > 0) ||
                          (!alt_key.empty() && s.frozen_twins.count(alt_key) > 0);
        bool now_frozen = !was_frozen;
        if (was_frozen) {
            s.frozen_twins.erase(target);
            if (!alt_key.empty()) s.frozen_twins.erase(alt_key);
        } else {
            s.frozen_twins.insert(target);
        }
        save_settings(ctx, api, s);

        std::string toast = display_name + (en ? (now_frozen ? " frozen ❄️" : " unfrozen 🟢")
                                               : (now_frozen ? " заморожен ❄️" : " разморожен 🟢"));
        api->cb_answer(ctx, toast.c_str(), 0);

        render_mfreeze(ctx, api, s);
        api->c_edit(ctx, 0);
        return;
    }
}

static const koto_module MAFIA_MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Мафия Мульти-Тул — боевой комбайн для мафиозных ботов (Combat, TrueMafia, Baku, Koto, Mafioso). [en] Mafia MultiTool — assistant for Mafia bots (Combat, TrueMafia, Baku, Koto, Mafioso).",
    MODULE_VERSION,
    28, // min_host_version 28 (0.3.8+)
    KOTO_MOD_TWINS,
    MAFIA_COMMANDS,
    sizeof(MAFIA_COMMANDS) / sizeof(MAFIA_COMMANDS[0]),
    on_watch,
    KOTO_WATCH_ALL,
    on_callback, // on_callback
    nullptr, // settings
    0,
    "https://t.me/KoteModulesMint"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MAFIA_MODULE;
}
