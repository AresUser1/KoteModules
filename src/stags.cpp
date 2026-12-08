// stags.cpp — Модуль Silent Tags ("Тихие теги") для Kotogram (C++ ABI 3).
// Портирован из Python-модуля stags.py (v2.8.5).
// Автор: Kote

#include "module_abi.h"
#include "koto_utils.hpp"
#include <string>
#include <vector>
#include <set>
#include <map>
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <charconv>
#include <limits>
#include "nlohmann/json.hpp"

// ── Кастомные премиум-эмодзи ──────────────────────────────────────────────────
static constexpr long long SUCCESS_EMOJI_ID = 5774022692642492953LL; // ✅
static constexpr long long ERROR_EMOJI_ID   = 5774077015388852135LL; // ❌
static constexpr long long INFO_EMOJI_ID    = 5256230583717079814LL; // 📋 / 📜
static constexpr long long SILENT_EMOJI_ID  = 5289904905434189369LL; // 🤫

// ── Хелперы отправки ──────────────────────────────────────────────────────────
static void send_result(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) {
        api->c_edit(ctx, 0);
    } else {
        api->c_reply(ctx, 0);
    }
}

static std::string trim(const std::string& s) {
    size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, (last - first + 1));
}

// APIs return the full required length, even when the supplied buffer is small.
// Retry bounded reads rather than indexing a fixed array with that full length.
template<class Get> static std::string read_api_string(Get get) {
    std::vector<char> buffer(512,0);
    for (int attempt=0;attempt<4;++attempt) {
        int length=get(buffer.data(),static_cast<int>(buffer.size()));
        if (length<=0) return {};
        if (length<static_cast<int>(buffer.size())) return std::string(buffer.data(),length);
        if (length>1024*1024) return {};
        buffer.assign(static_cast<size_t>(length)+1,0);
    }
    return {};
}
static std::string db_string(koto_ctx* ctx,const koto_api* api,const char* key) {
    return read_api_string([&](char* buf,int size){return api->db_get(ctx,key,buf,size);});
}
static bool parse_id(const std::string& text,long long& id) {
    auto value=trim(text);
    auto parsed=std::from_chars(value.data(),value.data()+value.size(),id);
    return parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && id!=0 && id!=std::numeric_limits<long long>::min();
}
struct Twin {long long uid;std::string name;};
static std::vector<Twin> list_twins(koto_ctx* ctx,const koto_api* api) {
    std::vector<Twin> twins;
    if (api->get_twins_json) {
        auto raw=read_api_string([&](char* buf,int size){return api->get_twins_json(ctx,buf,size);});
        auto json=nlohmann::json::parse(raw,nullptr,false);
        if (json.is_array()) {
            for (const auto& obj:json) {
                if (!obj.is_object()) continue;
                auto uid=obj.find("uid"),main=obj.find("is_main"),name=obj.find("name");
                if (uid==obj.end() || !uid->is_number_integer() || (main!=obj.end() && main->is_boolean() && main->get<bool>())) continue;
                long long id=uid->get<long long>();if(id<=0) continue;
                twins.push_back({id,name!=obj.end() && name->is_string()?name->get<std::string>():"Twin "+std::to_string(id)});
            }
            return twins;
        }
    }
    if (api->twin_list) {
        auto raw=read_api_string([&](char* buf,int size){return api->twin_list(ctx,buf,size);});
        std::istringstream lines(raw);std::string line;
        while(std::getline(lines,line)) {
            auto tab=line.find('\t');if(tab==std::string::npos) continue;
            long long id=0;if(!parse_id(line.substr(0,tab),id) || id<=0) continue;
            auto end=line.find('\t',tab+1);
            twins.push_back({id,line.substr(tab+1,end==std::string::npos?end:end-tab-1)});
        }
    }
    return twins;
}

// KOTO_MOD_TWINS enables watcher delivery AND command dispatch in the host.
// Silent Tags commands belong to the main account; twins only run the watcher.
static bool is_twin_account(koto_ctx* ctx, const koto_api* api) {
    long long uid = api->get_me ? api->get_me(ctx) : 0;
    if (uid <= 0) return false;
    for (const auto& twin : list_twins(ctx, api)) {
        if (twin.uid == uid) return true;
    }
    return false;
}

static std::string ascii_lower(std::string value) {
    for(char& c:value) if(c>='A' && c<='Z') c=char(c-'A'+'a');
    return value;
}
static bool username_char(unsigned char c) {
    return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';
}
static bool mentions_username(const std::string& text,const std::string& username) {
    if(username.empty()) return false;
    auto lower=ascii_lower(text),target="@"+ascii_lower(username);
    for(size_t at=lower.find(target);at!=std::string::npos;at=lower.find(target,at+1)) {
        auto end=at+target.size();
        if((at==0 || (!username_char(lower[at-1]) && lower[at-1]!='@')) &&
           (end==lower.size() || !username_char(lower[end]))) return true;
    }
    return false;
}
static bool mentions_user_link(const std::string& url,long long me) {
    auto lower=ascii_lower(url);const std::string prefix="tg://user?id=";
    if(lower.rfind(prefix,0)!=0) return false;
    auto end=lower.find('&',prefix.size());long long id=0;
    return parse_id(lower.substr(prefix.size(),end==std::string::npos?end:end-prefix.size()),id) && id==me;
}
static std::string preview(const std::string& text) {
    if(text.size()<=500) return text;
    size_t end=500;
    while(end && (static_cast<unsigned char>(text[end])&0xc0)==0x80) --end;
    return text.substr(0,end)+"...";
}
static long long canonical_chat(long long cid,int type) {
    if(!cid || cid==std::numeric_limits<long long>::min()) return 0;
    auto bare=cid<0?-cid:cid;
    if(type==KOTO_CHAT_PRIVATE) return bare;
    if(type==KOTO_CHAT_GROUP) return -bare;
    if(type==KOTO_CHAT_CHANNEL) {
        if(bare>1000000000000LL) bare-=1000000000000LL;
        if(bare>=1000000000000LL) return 0;
        return -1000000000000LL-bare;
    }
    return 0;
}

// ── Конфигурация модуля ───────────────────────────────────────────────────────
struct StagsConfig {
    bool enabled;
    bool silent;
    bool process_bots;
    bool process_pm;
    bool ignore_blocked;
    long long log_group_id;
    long long silent_emoji_id;
    std::string silent_emoji_fallback;
};

static StagsConfig load_stags_config(koto_ctx* ctx, const koto_api* api) {
    StagsConfig c;
    c.enabled = false;
    c.silent = false;
    c.process_bots = true;
    c.process_pm = false;
    c.ignore_blocked = false;
    c.log_group_id = 0;
    c.silent_emoji_id = SILENT_EMOJI_ID;
    c.silent_emoji_fallback = "🤫";

    char buf[128];
    if (api->cfg_get && api->cfg_get(ctx, "enabled", buf, sizeof(buf) - 1) > 0) {
        c.enabled = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0 || strcmp(buf, "true") == 0);
    } else if (api->db_get(ctx, "enabled", buf, sizeof(buf) - 1) > 0) {
        c.enabled = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0);
    }

    if (api->cfg_get && api->cfg_get(ctx, "silent", buf, sizeof(buf) - 1) > 0) {
        c.silent = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0 || strcmp(buf, "true") == 0);
    } else if (api->db_get(ctx, "silent", buf, sizeof(buf) - 1) > 0) {
        c.silent = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0);
    }

    if (api->cfg_get && api->cfg_get(ctx, "process_bots", buf, sizeof(buf) - 1) > 0) {
        c.process_bots = (strcmp(buf, "0") != 0 && strcmp(buf, "False") != 0 && strcmp(buf, "false") != 0);
    } else if (api->db_get(ctx, "process_bots", buf, sizeof(buf) - 1) > 0) {
        c.process_bots = (strcmp(buf, "0") != 0 && strcmp(buf, "False") != 0);
    }

    if (api->cfg_get && api->cfg_get(ctx, "process_pm", buf, sizeof(buf) - 1) > 0) {
        c.process_pm = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0 || strcmp(buf, "true") == 0);
    } else if (api->db_get(ctx, "process_pm", buf, sizeof(buf) - 1) > 0) {
        c.process_pm = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0);
    }

    if (api->cfg_get && api->cfg_get(ctx, "ignore_blocked", buf, sizeof(buf) - 1) > 0) {
        c.ignore_blocked = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0 || strcmp(buf, "true") == 0);
    } else if (api->db_get(ctx, "ignore_blocked", buf, sizeof(buf) - 1) > 0) {
        c.ignore_blocked = (strcmp(buf, "1") == 0 || strcmp(buf, "True") == 0);
    }

    if (api->cfg_get && api->cfg_get(ctx, "log_group_id", buf, sizeof(buf) - 1) > 0) {
        c.log_group_id = strtoll(buf, nullptr, 10);
    } else {
        c.log_group_id = api->db_get_int(ctx, "log_group_id", 0);
    }

    c.silent_emoji_id = api->db_get_int(ctx, "silent_emoji_id", SILENT_EMOJI_ID);

    char fbuf[32];
    if (api->db_get(ctx, "silent_emoji_fallback", fbuf, sizeof(fbuf) - 1) > 0) {
        c.silent_emoji_fallback = fbuf;
    }
    return c;
}

static void save_stags_config(koto_ctx* ctx, const koto_api* api, const StagsConfig& c) {
    if (api->cfg_set) {
        api->cfg_set(ctx, "enabled", c.enabled ? "1" : "0");
        api->cfg_set(ctx, "silent", c.silent ? "1" : "0");
        api->cfg_set(ctx, "process_bots", c.process_bots ? "1" : "0");
        api->cfg_set(ctx, "process_pm", c.process_pm ? "1" : "0");
        api->cfg_set(ctx, "ignore_blocked", c.ignore_blocked ? "1" : "0");
        api->cfg_set(ctx, "log_group_id", std::to_string(c.log_group_id).c_str());
    }
    api->db_set(ctx, "enabled", c.enabled ? "1" : "0");
    api->db_set(ctx, "silent", c.silent ? "1" : "0");
    api->db_set(ctx, "process_bots", c.process_bots ? "1" : "0");
    api->db_set(ctx, "process_pm", c.process_pm ? "1" : "0");
    api->db_set(ctx, "ignore_blocked", c.ignore_blocked ? "1" : "0");
    api->db_set_int(ctx, "log_group_id", c.log_group_id);
    api->db_set_int(ctx, "silent_emoji_id", c.silent_emoji_id);
    api->db_set(ctx, "silent_emoji_fallback", c.silent_emoji_fallback.c_str());
}

// ── Черные списки (ignore_users, ignore_chats) ────────────────────────────────
static void save_id_set(koto_ctx* ctx, const koto_api* api, const char* key, const std::set<long long>& s) {
    std::string val;
    for (long long v : s) {
        val += std::to_string(v) + " ";
    }
    api->db_set(ctx, key, val.c_str());
}

static std::set<long long> load_id_set(koto_ctx* ctx, const koto_api* api, const char* key) {
    std::set<long long> out;
    std::istringstream iss(db_string(ctx,api,key));
    std::string token;
    while (iss >> token) {
        long long val=0;
        if (parse_id(token,val)) out.insert(val);
    }

    // Если это ignore_users, автоматически исключаем свой ID (me), если он там был
    if (strcmp(key, "ignore_users") == 0 && api->get_me) {
        long long me = api->get_me(ctx);
        if (me != 0) {
            bool had_me = (out.erase(me) > 0 || out.erase(-me) > 0 || out.erase(std::abs(me)) > 0);
            if (had_me) {
                save_id_set(ctx, api, key, out);
            }
        }
    }
    return out;
}

// ── Режимы твинков (twin_modes) ───────────────────────────────────────────────
// Режимы: "off", "semi", "all"
static std::map<std::string, std::string> load_twin_modes(koto_ctx* ctx, const koto_api* api) {
    std::map<std::string, std::string> out;
    std::istringstream iss(db_string(ctx,api,"twin_modes"));
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        size_t tab = line.find('\t');
        if (tab != std::string::npos) {
            out[line.substr(0, tab)] = line.substr(tab + 1);
        }
    }
    return out;
}

static void save_twin_modes(koto_ctx* ctx, const koto_api* api, const std::map<std::string, std::string>& modes) {
    std::string s;
    for (const auto& kv : modes) {
        s += kv.first + "\t" + kv.second + "\n";
    }
    api->db_set(ctx, "twin_modes", s.c_str());
}

static std::string get_twin_mode_label(const std::string& mode, bool en = false) {
    if (mode == "semi") return "🔁 Semi";
    if (mode == "all") return "🌐 All";
    return en ? "❌ Off" : "❌ Выкл";
}

// ── Получение имен пользователя и чата ────────────────────────────────────────
static std::string get_user_name_str(koto_ctx* ctx, const koto_api* api, long long uid) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    if (!api) return (en ? "User " : "Пользователь ") + std::to_string(uid);
    auto read_name=[&](auto get){return read_api_string([&](char* buf,int size){return get(ctx,uid,buf,size);});};
    if(api->user_first_name) {
        auto first=read_name(api->user_first_name);
        if(!first.empty()) {
            auto last=api->user_last_name?read_name(api->user_last_name):std::string{};
            return first+(last.empty()?std::string{}:" "+last);
        }
    }
    if(api->user_name) {auto name=read_name(api->user_name);if(!name.empty()) return name;}
    if(api->user_username) {auto name=read_name(api->user_username);if(!name.empty()) return "@"+name;}
    return (en ? "User " : "Пользователь ")+std::to_string(uid);
}

static std::string get_chat_title_str(koto_ctx* ctx, const koto_api* api, long long cid) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    if (!api || !api->chat_full_json || cid==std::numeric_limits<long long>::min()) return (en ? "Chat " : "Чат ") + std::to_string(cid);

    long long candidates[] = {
        cid,
        (cid > 0 && cid < 1000000000000LL) ? (-1000000000000LL - cid) : 0,
        cid < 0 ? std::abs(cid) : 0,
        (std::abs(cid) > 1000000000000LL) ? -(std::abs(cid) - 1000000000000LL) : 0
    };

    for (long long c : candidates) {
        if (c == 0) continue;
        auto raw=read_api_string([&](char* buf,int size){return api->chat_full_json(ctx,c,buf,size);});
        auto json=nlohmann::json::parse(raw,nullptr,false);
        if(json.is_object()) {
            auto title=json.find("title");
            if(title!=json.end() && title->is_string() && !title->get_ref<const std::string&>().empty()) return title->get<std::string>();
        }
    }
    return (en ? "Chat " : "Чат ") + std::to_string(cid);
}

// ── Построение ссылки на сообщение в чате ─────────────────────────────────────
static std::string build_chat_message_link(long long chat_id, long long msg_id) {
    auto bare=chat_id<0?-chat_id:chat_id;
    if(bare>1000000000000LL) bare-=1000000000000LL;
    return "https://t.me/c/"+std::to_string(bare)+"/"+std::to_string(msg_id);
}

// ── Построение панели твинков (.sttwins) ──────────────────────────────────────
static void build_sttwins_panel(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    auto modes = load_twin_modes(ctx, api);

    api->c_reset(ctx);
    api->c_emoji(ctx, "🤫", SILENT_EMOJI_ID);
    api->c_fmt(ctx, en ? " Silent Tags — Twin Modes\n\n" : " Silent Tags — Режимы твинков\n\n", KOTO_ENT_BOLD);
    api->c_text(ctx, en
        ? "Select a mode for each twin:\n• ❌ Off — disabled\n• 🔁 Semi — copies main account settings\n• 🌐 All — reads tags in all chats\n\n"
        : "Выберите режим для каждого твинка:\n• ❌ Выкл — не участвует\n• 🔁 Semi — копирует настройки основы\n• 🌐 All — читает теги во всех чатах\n\n");

    // Получаем список твинков из хоста
    auto twins=list_twins(ctx,api);

    if (twins.empty()) {
        api->c_fmt(ctx, en ? "No twins added.\n" : "Нет добавленных твинков.\n", KOTO_ENT_ITALIC);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "❌ Close" : "❌ Закрыть", "close_panel", 1, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", "close_panel", 1);
        }
        return;
    }

    for (const auto& tw : twins) {
        std::string tw_key = std::to_string(tw.uid);
        std::string cur_mode = "off";
        if (modes.find(tw_key) != modes.end()) cur_mode = modes[tw_key];

        std::string header_btn = "👤 " + tw.name + " [" + get_twin_mode_label(cur_mode, en) + "]";
        if (api->c_button_ex) {
            api->c_button_ex(ctx, header_btn.c_str(), "sttwins_noop", 1, KOTO_BTN_DEFAULT, 0);
        } else {
            api->c_button(ctx, header_btn.c_str(), "sttwins_noop", 1);
        }

        // Кнопки режимов: off, semi, all
        std::vector<std::string> m_keys = {"off", "semi", "all"};
        for (size_t mi = 0; mi < m_keys.size(); ++mi) {
            std::string m = m_keys[mi];
            std::string label = (m == cur_mode ? "▶️ " : "") + get_twin_mode_label(m, en);
            std::string cb = "sttwins_set:" + tw_key + ":" + m;
            int new_row = (mi == 0) ? 1 : 0;
            int color = (m == cur_mode) ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT;

            if (api->c_button_ex) {
                api->c_button_ex(ctx, label.c_str(), cb.c_str(), new_row, color, 0);
            } else {
                api->c_button(ctx, label.c_str(), cb.c_str(), new_row);
            }
        }
    }

    if (api->c_button_ex) {
        api->c_button_ex(ctx, en ? "❌ Close" : "❌ Закрыть", "close_panel", 1, KOTO_BTN_DANGER, 0);
    } else {
        api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", "close_panel", 1);
    }
}

// ── .stags <on/off> ─────────────────────────────────────────────────────────
static void cmd_stags(koto_ctx* ctx, const koto_api* api) {
    if (is_twin_account(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw = api->cmd_args(ctx);
    std::string arg = raw ? trim(raw) : "";
    for (auto& c : arg) c = (char)std::tolower((unsigned char)c);

    auto cfg = load_stags_config(ctx, api);

    if (arg != "on" && arg != "off") {
        api->c_reset(ctx);
        api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
        api->c_fmt(ctx, en ? " Usage: .stags <on/off>" : " Использование: .stags <on/off>", KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }

    bool new_state = (arg == "on");
    if (cfg.enabled == new_state) {
        api->c_reset(ctx);
        api->c_emoji(ctx, "📋", INFO_EMOJI_ID);
        api->c_fmt(ctx, new_state
            ? (en ? " Silent Tags are already ENABLED." : " Silent Tags уже ВКЛЮЧЕНЫ.")
            : (en ? " Silent Tags are already DISABLED." : " Silent Tags уже ВЫКЛЮЧЕНЫ."), KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }

    cfg.enabled = new_state;
    save_stags_config(ctx, api, cfg);

    api->c_reset(ctx);
    api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
    api->c_fmt(ctx, new_state
        ? (en ? " Silent Tags have been ENABLED." : " Silent Tags были ВКЛЮЧЕНЫ.")
        : (en ? " Silent Tags have been DISABLED." : " Silent Tags были ВЫКЛЮЧЕНЫ."), KOTO_ENT_BOLD);

    if (new_state && !cfg.silent) {
        api->c_text(ctx, "\n");
        api->c_emoji(ctx, "📋", INFO_EMOJI_ID);
        api->c_text(ctx, en ? " Temporary chat notification mode is set (not silent)." : " Установлен режим временного уведомления в чате (не silent).");
    }
    send_result(ctx, api);
}

// ── .stconfig ───────────────────────────────────────────────────────────────
static void cmd_stconfig(koto_ctx* ctx, const koto_api* api) {
    if (is_twin_account(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    const char* raw = api->cmd_args(ctx);
    std::string args_str = raw ? trim(raw) : "";

    auto cfg = load_stags_config(ctx, api);

    // 1. HELP MENU
    if (args_str == "help") {
        api->c_reset(ctx);
        api->c_emoji(ctx, "📋", INFO_EMOJI_ID);
        api->c_fmt(ctx, en ? " Silent Tags — Available Commands:\n\n" : " Silent Tags — Доступные команды:\n\n", KOTO_ENT_BOLD);

        api->c_fmt(ctx, en ? "Module Control:\n" : "Управление модулем:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "• .stags <on/off> — Enable/disable Silent Tags\n" : "• .stags <on/off> — Включить/выключить Silent Tags\n");
        api->c_text(ctx, en ? "• .stconfig — Show current configuration\n" : "• .stconfig — Показать текущую конфигурацию\n");
        api->c_text(ctx, en ? "• .stconfig help — Show this help\n\n" : "• .stconfig help — Показать эту справку\n\n");

        api->c_fmt(ctx, en ? "General Settings (on/off):\n" : "Основные настройки (on/off):\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "• .stconfig silent <on/off> — Silent mode (no temporary chat messages)\n" : "• .stconfig silent <on/off> — Тихий режим (без временных сообщений)\n");
        api->c_text(ctx, en ? "• .stconfig process_bots <on/off> — Read tags from bots\n" : "• .stconfig process_bots <on/off> — Читать теги ботов\n");
        api->c_text(ctx, en ? "• .stconfig process_pm <on/off> — Read tags in PMs (default: off)\n" : "• .stconfig process_pm <on/off> — Читать теги в ЛС (по умолчанию: выкл)\n");
        api->c_text(ctx, en ? "• .stconfig ignore_blocked <on/off> — Ignore blocked users\n\n" : "• .stconfig ignore_blocked <on/off> — Игнор заблокированных\n\n");

        api->c_fmt(ctx, en ? "Ignore Lists:\n" : "Списки игнорирования:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, "• .stconfig ignore_users <add/del/clear> [ID | reply]\n");
        api->c_text(ctx, "• .stconfig ignore_chats <add/del/clear> [ID | this]\n\n");

        api->c_fmt(ctx, en ? "Additional:\n" : "Дополнительно:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, en ? "• .stconfig set_log_group [ID] — Set log group\n" : "• .stconfig set_log_group [ID] — Установить группу логов\n");
        api->c_text(ctx, en ? "• .stconfig set_emoji <ID> | <FALLBACK> — Change emoji\n" : "• .stconfig set_emoji <ID> | <FALLBACK> — Сменить эмодзи\n");
        api->c_text(ctx, en ? "• .sttwins — Twin management panel\n" : "• .sttwins — Панель управления твинками\n");

        send_result(ctx, api);
        return;
    }

    // 2. SHOW CONFIG (если аргументов нет)
    if (args_str.empty()) {
        auto ignore_users = load_id_set(ctx, api, "ignore_users");
        auto ignore_chats = load_id_set(ctx, api, "ignore_chats");

        api->c_reset(ctx);
        api->c_emoji(ctx, cfg.silent_emoji_fallback.c_str(), cfg.silent_emoji_id);
        api->c_fmt(ctx, en ? " Silent Tags Configuration\n\n" : " Silent Tags Конфигурация\n\n", KOTO_ENT_BOLD);

        const char* on_lbl = en ? "✅ Enabled" : "✅ Включено";
        const char* off_lbl = en ? "❌ Disabled" : "❌ Выключено";

        int mark1 = api->c_mark(ctx);
        api->c_fmt(ctx, en ? "General Settings:\n" : "Основные настройки:\n", KOTO_ENT_BOLD);
        api->c_text(ctx, (std::string(en ? "• Silent Mode: " : "• Режим Silent: ") + (cfg.silent ? on_lbl : off_lbl) + "\n").c_str());
        api->c_text(ctx, (std::string(en ? "• Read Bot Tags: " : "• Читать Теги Ботов: ") + (cfg.process_bots ? on_lbl : off_lbl) + "\n").c_str());
        api->c_text(ctx, (std::string(en ? "• Read PM Tags: " : "• Читать Теги в ЛС: ") + (cfg.process_pm ? on_lbl : off_lbl) + "\n").c_str());
        api->c_text(ctx, (std::string(en ? "• Ignore Blocked: " : "• Игнор Заблокированных: ") + (cfg.ignore_blocked ? on_lbl : off_lbl) + "\n").c_str());
        api->c_wrap(ctx, mark1, KOTO_ENT_BLOCKQUOTE, 1);

        api->c_text(ctx, "\n\n");

        int mark2 = api->c_mark(ctx);
        api->c_fmt(ctx, en ? "Ignore Lists (Black Lists):\n" : "Списки игнорирования (Black Lists):\n", KOTO_ENT_BOLD);
        api->c_text(ctx, (std::string(en ? "• Ignored Users: " : "• Игнор Пользователи: ") + std::to_string(ignore_users.size()) + (en ? " users\n" : " чел.\n")).c_str());
        api->c_text(ctx, (std::string(en ? "• Ignored Chats: " : "• Игнор Чаты: ") + std::to_string(ignore_chats.size()) + (en ? " chats\n" : " чатов\n")).c_str());
        api->c_wrap(ctx, mark2, KOTO_ENT_BLOCKQUOTE, 1);

        api->c_text(ctx, "\n\n");

        int mark3 = api->c_mark(ctx);
        api->c_fmt(ctx, en ? "Additional:\n" : "Дополнительно:\n", KOTO_ENT_BOLD);
        if (cfg.log_group_id != 0) {
            std::string log_name = get_chat_title_str(ctx, api, cfg.log_group_id);
            api->c_text(ctx, (std::string(en ? "• Log Group: " : "• Группа Лога: ") + log_name + " (" + std::to_string(cfg.log_group_id) + ")\n").c_str());
        } else {
            api->c_text(ctx, en ? "• Log Group: Not set\n" : "• Группа Лога: Не установлена\n");
        }
        api->c_text(ctx, (std::string(en ? "• Silent Emoji ID: " : "• Silent Эмодзи ID: ") + std::to_string(cfg.silent_emoji_id) + "\n").c_str());
        api->c_text(ctx, ("• Fallback: " + cfg.silent_emoji_fallback + "\n").c_str());
        api->c_wrap(ctx, mark3, KOTO_ENT_BLOCKQUOTE, 1);

        send_result(ctx, api);
        return;
    }

    // 3. CHANGE CONFIG
    std::istringstream iss(args_str);
    std::string key, val;
    iss >> key;
    std::string rest;
    std::getline(iss, rest);
    val = trim(rest);

    for (auto& c : key) c = (char)std::tolower((unsigned char)c);
    if (key == "ignore_bots") key = "process_bots";
    if (key == "pm") key = "process_pm";

    // Булевы параметры
    if (key == "silent" || key == "process_bots" || key == "process_pm" || key == "ignore_blocked") {
        if (val.empty()) {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
            api->c_fmt(ctx, (std::string(en ? " Specify a value (on/off) for " : " Укажите значение (on/off) для ") + key).c_str(), KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }
        auto boolean=ascii_lower(val);
        if(boolean!="on" && boolean!="off" && boolean!="true" && boolean!="false" && boolean!="1" && boolean!="0") {
            api->c_reset(ctx);api->c_text(ctx, en ? "❌ Specify on or off." : "❌ Укажите on или off.");send_result(ctx,api);return;
        }
        bool b_val = (boolean == "on" || boolean == "true" || boolean == "1");
        if (key == "silent") cfg.silent = b_val;
        else if (key == "process_bots") cfg.process_bots = b_val;
        else if (key == "process_pm") cfg.process_pm = b_val;
        else if (key == "ignore_blocked") cfg.ignore_blocked = b_val;
        save_stags_config(ctx, api, cfg);

        api->c_reset(ctx);
        api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
        api->c_fmt(ctx, (std::string(en ? " Setting " : " Параметр ") + key + (en ? " set to: " : " установлен: ") + (b_val ? (en ? "ON" : "ВКЛ") : (en ? "OFF" : "ВЫКЛ"))).c_str(), KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }

    // Черные списки (ignore_users, ignore_chats)
    if (key == "ignore_users" || key == "ignore_chats") {
        std::istringstream viss(val);
        std::string action, target_str;
        viss >> action >> target_str;
        for (auto& c : action) c = (char)std::tolower((unsigned char)c);

        // Если действие не указано или запрошен список: показываем текущее содержимое списка
        if (action.empty() || action == "list" || action == "ls" || action == "show") {
            auto current_set = load_id_set(ctx, api, key.c_str());
            api->c_reset(ctx);
            api->c_emoji(ctx, "📋", INFO_EMOJI_ID);
            if (key == "ignore_chats") {
                api->c_fmt(ctx, en ? " Ignored chats list (ignore_chats):\n\n" : " Список игнорируемых чатов (ignore_chats):\n\n", KOTO_ENT_BOLD);
                if (current_set.empty()) {
                    api->c_text(ctx, en ? "List is empty.\n\n" : "Список пуст.\n\n");
                } else {
                    int mark = api->c_mark(ctx);
                    int idx = 1;
                    for (auto cid : current_set) {
                        std::string title = get_chat_title_str(ctx, api, cid);
                        api->c_text(ctx, (std::to_string(idx++) + ". " + title + " (").c_str());
                        api->c_fmt(ctx, std::to_string(cid).c_str(), KOTO_ENT_CODE);
                        api->c_text(ctx, ")\n");
                    }
                    api->c_wrap(ctx, mark, KOTO_ENT_BLOCKQUOTE, 1);
                    api->c_text(ctx, "\n\n");
                }
                api->c_fmt(ctx, en ? "Management commands:\n" : "Команды управления:\n", KOTO_ENT_BOLD);
                api->c_text(ctx, "• .stconfig ignore_chats add [ID | this]\n• .stconfig ignore_chats del [ID | this]\n• .stconfig ignore_chats clear");
            } else {
                api->c_fmt(ctx, en ? " Ignored users list (ignore_users):\n\n" : " Список игнорируемых пользователей (ignore_users):\n\n", KOTO_ENT_BOLD);
                if (current_set.empty()) {
                    api->c_text(ctx, en ? "List is empty.\n\n" : "Список пуст.\n\n");
                } else {
                    int mark = api->c_mark(ctx);
                    int idx = 1;
                    for (auto uid : current_set) {
                        std::string uname = get_user_name_str(ctx, api, uid);
                        api->c_text(ctx, (std::to_string(idx++) + ". " + uname + " (").c_str());
                        api->c_fmt(ctx, std::to_string(uid).c_str(), KOTO_ENT_CODE);
                        api->c_text(ctx, ")\n");
                    }
                    api->c_wrap(ctx, mark, KOTO_ENT_BLOCKQUOTE, 1);
                    api->c_text(ctx, "\n\n");
                }
                api->c_fmt(ctx, en ? "Management commands:\n" : "Команды управления:\n", KOTO_ENT_BOLD);
                api->c_text(ctx, "• .stconfig ignore_users add [ID | reply]\n• .stconfig ignore_users del [ID | reply]\n• .stconfig ignore_users clear");
            }
            send_result(ctx, api);
            return;
        }

        if (action == "clear" || action == "cl") {
            save_id_set(ctx, api, key.c_str(), {});
            api->c_reset(ctx);
            api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
            api->c_fmt(ctx, (std::string(en ? " List " : " Список ") + key + (en ? " cleared successfully." : " успешно очищен.")).c_str(), KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }

        if (action != "add" && action != "del") {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
            api->c_fmt(ctx, (std::string(en ? " Unknown action: \"" : " Неизвестное действие: \"") + action + (en ? "\". Use: add, del, clear, or list." : "\". Используйте: add, del, clear или list.")).c_str(), KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }

        long long target_id = 0;
        if (!target_str.empty()) {
            if (target_str == "this" && key == "ignore_chats") {
                target_id = canonical_chat(api->chat_id(ctx),api->chat_type(ctx));
            } else {
                if(!parse_id(target_str,target_id)) target_id=0;
            }
        } else {
            if (key == "ignore_chats") {
                target_id = canonical_chat(api->chat_id(ctx),api->chat_type(ctx));
            } else {
                target_id = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;
            }
        }

        if (target_id == 0) {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
            if (key == "ignore_chats") {
                api->c_fmt(ctx, en ? " Specify a chat ID or use 'this': .stconfig ignore_chats <add/del> [ID | this]" : " Укажите ID чата или используйте 'this': .stconfig ignore_chats <add/del> [ID | this]", KOTO_ENT_BOLD);
            } else {
                api->c_fmt(ctx, en ? " Specify a user ID or reply to their message: .stconfig ignore_users <add/del> [ID | reply]" : " Укажите ID пользователя или ответьте на его сообщение: .stconfig ignore_users <add/del> [ID | reply]", KOTO_ENT_BOLD);
            }
            send_result(ctx, api);
            return;
        }

        long long me = api->get_me ? api->get_me(ctx) : 0;
        if (key == "ignore_users" && action == "add" && me != 0 && (target_id == me || std::abs(target_id) == std::abs(me))) {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
            api->c_fmt(ctx, en ? " You cannot add yourself to the ignore list." : " Нельзя добавить самого себя в список игнорирования.", KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }

        auto current_set = load_id_set(ctx, api, key.c_str());
        if (action == "add") {
            current_set.insert(target_id);
            save_id_set(ctx, api, key.c_str(), current_set);
            api->c_reset(ctx);
            api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
            if (key == "ignore_chats") {
                std::string chat_name = get_chat_title_str(ctx, api, target_id);
                api->c_text(ctx, en ? " Chat " : " Чат ");
                api->c_fmt(ctx, chat_name.c_str(), KOTO_ENT_BOLD);
                api->c_text(ctx, " (");
                api->c_fmt(ctx, std::to_string(target_id).c_str(), KOTO_ENT_CODE);
                api->c_text(ctx, en ? ") added to " : ") добавлен в ");
                api->c_fmt(ctx, "ignore_chats", KOTO_ENT_CODE);
                api->c_text(ctx, ".");
            } else {
                std::string user_name = get_user_name_str(ctx, api, target_id);
                api->c_text(ctx, en ? " User " : " Пользователь ");
                std::string ulink = "tg://user?id=" + std::to_string(target_id);
                api->c_url(ctx, user_name.c_str(), ulink.c_str());
                api->c_text(ctx, " (");
                api->c_fmt(ctx, std::to_string(target_id).c_str(), KOTO_ENT_CODE);
                api->c_text(ctx, en ? ") added to " : ") добавлен в ");
                api->c_fmt(ctx, "ignore_users", KOTO_ENT_CODE);
                api->c_text(ctx, ".");
            }
            send_result(ctx, api);
            return;
        } else if (action == "del") {
            if(key=="ignore_chats" && (target_str.empty() || target_str=="this")) {
                auto raw=api->chat_id(ctx);
                current_set.erase(raw);current_set.erase(-raw);
            }
            current_set.erase(target_id);
            current_set.erase(-target_id);
            current_set.erase(std::abs(target_id));
            save_id_set(ctx, api, key.c_str(), current_set);
            api->c_reset(ctx);
            api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
            if (key == "ignore_chats") {
                std::string chat_name = get_chat_title_str(ctx, api, target_id);
                api->c_text(ctx, en ? " Chat " : " Чат ");
                api->c_fmt(ctx, chat_name.c_str(), KOTO_ENT_BOLD);
                api->c_text(ctx, " (");
                api->c_fmt(ctx, std::to_string(target_id).c_str(), KOTO_ENT_CODE);
                api->c_text(ctx, en ? ") removed from " : ") удален из ");
                api->c_fmt(ctx, "ignore_chats", KOTO_ENT_CODE);
                api->c_text(ctx, ".");
            } else {
                std::string user_name = get_user_name_str(ctx, api, target_id);
                api->c_text(ctx, en ? " User " : " Пользователь ");
                std::string ulink = "tg://user?id=" + std::to_string(target_id);
                api->c_url(ctx, user_name.c_str(), ulink.c_str());
                api->c_text(ctx, " (");
                api->c_fmt(ctx, std::to_string(target_id).c_str(), KOTO_ENT_CODE);
                api->c_text(ctx, en ? ") removed from " : ") удален из ");
                api->c_fmt(ctx, "ignore_users", KOTO_ENT_CODE);
                api->c_text(ctx, ".");
            }
            send_result(ctx, api);
            return;
        }
    }

    // set_log_group
    if (key == "set_log_group") {
        long long gid = canonical_chat(api->chat_id(ctx),api->chat_type(ctx));
        if (!val.empty()) {
            long long maybe_id=0;
            if(!parse_id(val,maybe_id)) {
                api->c_reset(ctx);api->c_text(ctx, en ? "❌ Specify a valid log group ID." : "❌ Укажите корректный ID группы логов.");send_result(ctx,api);return;
            }
            gid=maybe_id;
        }
        cfg.log_group_id = gid;
        save_stags_config(ctx, api, cfg);

        std::string gtitle = get_chat_title_str(ctx, api, gid);
        api->c_reset(ctx);
        api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
        api->c_fmt(ctx, (std::string(en ? " Log group set: " : " Группа логов установлена: ") + gtitle + " (" + std::to_string(gid) + ")").c_str(), KOTO_ENT_BOLD);
        send_result(ctx, api);
        return;
    }

    // set_emoji <ID> | <FALLBACK>
    if (key == "set_emoji") {
        size_t pipe = val.find('|');
        if (pipe == std::string::npos) {
            api->c_reset(ctx);
            api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
            api->c_fmt(ctx, en ? " Format: .stconfig set_emoji <ID> | <FALLBACK>" : " Формат: .stconfig set_emoji <ID> | <FALLBACK>", KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }
        std::string eid_str = trim(val.substr(0, pipe));
        std::string fall_str = trim(val.substr(pipe + 1));
        long long eid = strtoll(eid_str.c_str(), nullptr, 10);

        if (eid != 0 && !fall_str.empty()) {
            cfg.silent_emoji_id = eid;
            cfg.silent_emoji_fallback = fall_str;
            save_stags_config(ctx, api, cfg);

            api->c_reset(ctx);
            api->c_emoji(ctx, "✅", SUCCESS_EMOJI_ID);
            api->c_fmt(ctx, en ? " Silent Emoji updated successfully." : " Silent Эмодзи успешно обновлен.", KOTO_ENT_BOLD);
            send_result(ctx, api);
            return;
        }
    }

    api->c_reset(ctx);
    api->c_emoji(ctx, "❌", ERROR_EMOJI_ID);
    api->c_fmt(ctx, (std::string(en ? " Unknown key or command: " : " Неизвестный ключ или команда: ") + key).c_str(), KOTO_ENT_BOLD);
    send_result(ctx, api);
}

// ── .sttwins ───────────────────────────────────────────────────────────────
static void cmd_sttwins(koto_ctx* ctx, const koto_api* api) {
    if (is_twin_account(ctx, api)) return;
    if (!api->check_permission(ctx, KOTO_LEVEL_OWNER)) return;
    build_sttwins_panel(ctx, api);
    send_result(ctx, api);
}

// ── Watcher: перехват упоминаний и закреплений ──────────────────────────────
static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) return 0;

    auto cfg = load_stags_config(ctx, api);
    if (!cfg.enabled) return 0;

    long long cid = api->chat_id(ctx);
    long long sid = api->sender_id(ctx);
    long long me = api->get_me ? api->get_me(ctx) : 0;
    if (sid == me) return 0;

    // Match the complete numeric UID, independent of JSON whitespace/key order.
    if(me<=0) return 0;
    auto twins=list_twins(ctx,api);
    auto twin=std::find_if(twins.begin(),twins.end(),[&](const Twin& item){return item.uid==me;});
    bool is_twin=twin!=twins.end();
    std::string twin_name=is_twin?twin->name:std::string{};

    std::string tw_mode = "off";
    if (is_twin) {
        auto modes = load_twin_modes(ctx, api);
        auto it = modes.find(std::to_string(me));
        if (it != modes.end()) tw_mode = it->second;
        // Если твинк выключен в Silent Tags — не обрабатываем:
        if (tw_mode != "semi" && tw_mode != "all") return 0;
    }

    int type = api->chat_type(ctx);
    if (type == KOTO_CHAT_UNKNOWN) return 0;
    bool is_pm = type == KOTO_CHAT_PRIVATE;

    if (is_pm) {
        // Твинк в режиме "all" читает ВСЕ чаты (включая ЛС), независимо от настроек основы.
        // Для основы (или твинка в режиме "semi") проверяем тумблер cfg.process_pm:
        if (!is_twin && !cfg.process_pm) {
            return 0;
        }
        if (is_twin && tw_mode == "semi" && !cfg.process_pm) {
            return 0;
        }
    }

    // 1. Проверяем триггер упоминания или закрепления
    bool is_mention_of_me = false;
    bool is_pin_action = false;

    // Нативные флаги хоста (v0.3.22 / ABI Section 31)
    if (api->msg_is_pinned && api->msg_is_pinned(ctx)) {
        is_pin_action = true;
    }
    if (api->msg_is_mentioned && api->msg_is_mentioned(ctx)) {
        is_mention_of_me = true;
    }

    // Проверяем ответ на мое сообщение (reply)
    if (!is_mention_of_me && api->reply_sender_id) {
        if (api->reply_sender_id(ctx) == me) {
            is_mention_of_me = true;
        }
    }

    // Проверяем entities (KOTO_ENT_URL tg://user?id=me или KOTO_ENT_MENTION)
    if (!is_mention_of_me && api->msg_entity_count) {
        int cnt = api->msg_entity_count(ctx);
        for (int i = 0; i < cnt; ++i) {
            int etype = 0, eoff = 0, elen = 0;
            long long docid = 0;
            char url[512] = {0};
            if (api->msg_entity(ctx, i, &etype, &eoff, &elen, &docid, url, sizeof(url))) {
                if (etype == KOTO_ENT_URL && url[0]) {
                    if (mentions_user_link(url,me)) {
                        is_mention_of_me = true;
                        break;
                    }
                }
            }
        }
    }

    // Проверяем текст сообщения на @username
    if (!is_mention_of_me && api->user_username && api->msg_text) {
        char un_buf[128] = {0};
        if (api->user_username(ctx, me, un_buf, sizeof(un_buf)) > 0 && un_buf[0]) {
            const char* txt = api->msg_text(ctx);
            if (txt) {
                if (mentions_username(txt,un_buf)) {
                    is_mention_of_me = true;
                }
            }
        }
    }

    if (!is_mention_of_me && !is_pin_action) return 0;

    // 2. Проверяем черные списки (ignore_users, ignore_chats)
    if (!is_pin_action) {
        auto ignore_users = load_id_set(ctx, api, "ignore_users");
        if (ignore_users.find(sid) != ignore_users.end() ||
            ignore_users.find(std::abs(sid)) != ignore_users.end()) return 0;
    }

    bool is_bot=false;
    if(api->user_full_json && sid>0) {
        auto raw=read_api_string([&](char* buf,int size){return api->user_full_json(ctx,sid,buf,size);});
        auto json=nlohmann::json::parse(raw,nullptr,false);
        if(json.is_object()) {
            auto bot=json.find("is_bot");
            if(bot!=json.end() && bot->is_boolean()) is_bot=bot->get<bool>();
        }
    }

    // Если отправитель — бот, а чтение тегов ботов выключено
    if (is_bot && !cfg.process_bots) return 0;

    auto ignore_chats = load_id_set(ctx, api, "ignore_chats");
    auto canonical=canonical_chat(cid,type);
    bool chat_ignored=ignore_chats.count(canonical) || ignore_chats.count(cid);
    // Preserve legacy positive raw IDs, without stripping a textual 100 prefix.
    if(canonical && type!=KOTO_CHAT_PRIVATE) {
        auto bare=type==KOTO_CHAT_CHANNEL?-canonical-1000000000000LL:-canonical;
        chat_ignored |= ignore_chats.count(bare)!=0;
    }
    if (chat_ignored) {
        // Твинк в режиме "all" игнорирует список ignore_chats и читает ВСЕ чаты!
        if (is_twin && tw_mode == "all") {
            // Разрешено!
        } else {
            // В игнорируемом чате читаем тег ТОЛЬКО если это бот и включено process_bots
            if (!(is_bot && cfg.process_bots)) {
                return 0;
            }
        }
    }

    auto queue_reads=[&] {
        long long mid=api->msg_id?api->msg_id(ctx):0;
        if(api->read_mentions) api->read_mentions(ctx,cid);
        if(api->read_history) api->read_history(ctx,cid,mid);
    };
    bool en = koto_is_lang_en(ctx, api) != 0;
    // 4. Обработка уведомления (если не silent; только для основы)
    if (!cfg.silent && !is_twin) {
        api->c_reset(ctx);
        api->c_emoji(ctx, cfg.silent_emoji_fallback.c_str(), cfg.silent_emoji_id);
        std::string action_str = is_pin_action ? (en ? "Pin received." : "Закрепление получено.") : (en ? "Tag received." : "Тег получен.");
        api->c_text(ctx, (" " + action_str + (en ? " Silent Tags active..." : " Silent Tags активен...")).c_str());
        api->c_send(ctx, cid, 0);
    }

    // 5. Отправка подробного лога в группу логов (только для основы; твинки лишь тихо читают)
    if (!is_twin && cfg.log_group_id != 0) {
        long long mid = api->msg_id ? api->msg_id(ctx) : 0;
        std::string chat_link = build_chat_message_link(cid, mid);
        std::string sender_name = get_user_name_str(ctx, api, sid);
        std::string chat_name = get_chat_title_str(ctx, api, cid);

        api->c_reset(ctx);
        api->c_emoji(ctx, cfg.silent_emoji_fallback.c_str(), cfg.silent_emoji_id);
        if (is_pin_action) {
            api->c_text(ctx, en ? " Silent Tags: Pin in chat " : " Silent Tags: Закрепление в чате ");
            api->c_fmt(ctx, chat_name.c_str(), KOTO_ENT_BOLD);
            api->c_fmt(ctx, (" (" + std::to_string(cid) + ")").c_str(), KOTO_ENT_CODE);
            if (is_twin) {
                api->c_text(ctx, " [");
                api->c_text(ctx, (std::string(en ? "👤 Twin: " : "👤 Твинк: ") + (twin_name.empty() ? std::to_string(me) : twin_name)).c_str());
                api->c_text(ctx, "]");
            }
        } else {
            api->c_text(ctx, en ? " You were mentioned in " : " Вас упомянули в ");
            api->c_fmt(ctx, chat_name.c_str(), KOTO_ENT_BOLD);
            api->c_text(ctx, en ? " by " : " пользователем ");
            std::string user_link = "tg://user?id=" + std::to_string(sid);
            api->c_url(ctx, sender_name.c_str(), user_link.c_str());
            if (is_twin) {
                api->c_text(ctx, " [");
                api->c_text(ctx, (std::string(en ? "👤 Twin: " : "👤 Твинк: ") + (twin_name.empty() ? std::to_string(me) : twin_name)).c_str());
                api->c_text(ctx, "]");
            }
        }
        api->c_text(ctx, "\n\n");

        const char* raw_txt = api->msg_text ? api->msg_text(ctx) : "";
        std::string preview_text = preview(raw_txt ? raw_txt : "");

        int qmark = api->c_mark(ctx);
        api->c_fmt(ctx, en ? "Message:" : "Сообщение:", KOTO_ENT_BOLD);
        api->c_fmt(ctx, ("\n" + preview_text).c_str(), KOTO_ENT_CODE);
        api->c_wrap(ctx, qmark, KOTO_ENT_BLOCKQUOTE, 1);

        api->c_text(ctx, "\n\n");
        api->c_url(ctx, en ? "➡️ Go to message" : "➡️ Перейти к сообщению", chat_link.c_str());

        api->c_send(ctx, cfg.log_group_id, 0);
    }

    // The host may stop processing later intents after a failed read RPC.
    // Queue the independent log first so that failure cannot discard it.
    queue_reads();
    return 0;
}

// ── Колбэки инлайн-панели (с защитой владельца) ─────────────────────────────
static void on_callback(koto_ctx* ctx, const koto_api* api) {
    if (is_twin_account(ctx, api)) return;
    const char* raw_data = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw_data || (strncmp(raw_data, "sttwins_", 8) != 0 && strncmp(raw_data, "stag_", 5) != 0 && strcmp(raw_data, "close_panel") != 0)) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
    long long me = api->get_me ? api->get_me(ctx) : 0;

    bool allowed = (me != 0 && sender == me);
    if (!allowed && api->check_permission) {
        allowed = (api->check_permission(ctx, KOTO_LEVEL_OWNER) != 0);
    }

    if (!allowed) {
        if (api->cb_answer) api->cb_answer(ctx, en ? "⛔ This panel is for the owner only!" : "⛔ Эта панель только для владельца!", 1);
        return;
    }

    std::string data(raw_data);

    if (data == "close_panel") {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "Panel closed." : "Панель закрыта.", KOTO_ENT_ITALIC);
        api->c_edit_message(ctx, api->chat_id(ctx), api->cb_message_id(ctx), 0);
        if (api->cb_answer) api->cb_answer(ctx, en ? "Panel closed." : "Панель закрыта.", 0);
        return;
    }

    if (data == "sttwins_noop") {
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        return;
    }

    // sttwins_set:<twin_key>:<mode>
    if (data.rfind("sttwins_set:", 0) == 0) {
        std::string payload = data.substr(12);
        size_t colon = payload.find(':');
        if (colon != std::string::npos) {
            std::string tw_key = payload.substr(0, colon);
            std::string new_mode = payload.substr(colon + 1);

            long long uid=0;auto twins=list_twins(ctx,api);
            bool known=parse_id(tw_key,uid) && std::any_of(twins.begin(),twins.end(),[&](const Twin& item){return item.uid==uid;});
            if(!known || (new_mode!="off" && new_mode!="semi" && new_mode!="all")) {
                if(api->cb_answer) api->cb_answer(ctx, en ? "❌ Twin or mode not found." : "❌ Твин или режим не найден.",1);
                return;
            }
            auto modes = load_twin_modes(ctx, api);
            modes[std::to_string(uid)] = new_mode;
            save_twin_modes(ctx, api, modes);

            build_sttwins_panel(ctx, api);
            api->c_edit_message(ctx, api->chat_id(ctx), api->cb_message_id(ctx), 0);
            if (api->cb_answer) api->cb_answer(ctx, (std::string(en ? "Mode updated: " : "Режим обновлен: ") + get_twin_mode_label(new_mode, en)).c_str(), 0);
        }
        return;
    }
}

// ── Список команд ────────────────────────────────────────────────────────────
static const koto_command COMMANDS[] = {
    {
        "stags",
        &cmd_stags,
        KOTO_LEVEL_OWNER,
        "[ru] Включить или выключить модуль Silent Tags. [en] Enable or disable Silent Tags.",
        "<on/off>"
    },
    {
        "stconfig",
        &cmd_stconfig,
        KOTO_LEVEL_OWNER,
        "[ru] Просмотр и детальная настройка модуля Silent Tags. [en] View and configure Silent Tags settings.",
        "[help/key] [value]"
    },
    {
        "sttwins",
        &cmd_sttwins,
        KOTO_LEVEL_OWNER,
        "[ru] Инлайн-панель управления режимами твинков для Silent Tags. [en] Inline panel to manage twin modes for Silent Tags.",
        nullptr
    }
};

static const koto_setting_field SETTINGS[] = {
    {
        "enabled",
        "[ru] Включить Silent Tags [en] Enable Silent Tags",
        KOTO_FIELD_BOOL,
        "0",
        nullptr
    },
    {
        "silent",
        "[ru] Тихий режим (без временного сообщения в чате) [en] Silent mode (no temporary message in chat)",
        KOTO_FIELD_BOOL,
        "0",
        nullptr
    },
    {
        "process_bots",
        "[ru] Обрабатывать упоминания от ботов [en] Process mentions from bots",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    },
    {
        "process_pm",
        "[ru] Обрабатывать теги в личных сообщениях (ЛС) [en] Process tags in private messages (PM)",
        KOTO_FIELD_BOOL,
        "0",
        nullptr
    },
    {
        "ignore_blocked",
        "[ru] Игнорировать заблокированных пользователей [en] Ignore blocked users",
        KOTO_FIELD_BOOL,
        "0",
        nullptr
    },
    {
        "log_group_id",
        "[ru] ID группы для логов упоминаний [en] Log group ID for mentions",
        KOTO_FIELD_STR,
        "0",
        nullptr
    }
};

#ifndef KOTO_MOD_TWINS
#define KOTO_MOD_TWINS (1 << 2)
#endif

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "stags",
    "[ru] Модуль Silent Tags (Тихие теги): перехват упоминаний и закреплений с отправкой логов и поддержкой твинков (C++ ABI 3). [en] Silent Tags: intercept mentions and pins with log forwarding and twin support (C++ ABI 3).",
    "2.10.1", 60,
    KOTO_MOD_TWINS,
    COMMANDS,
    sizeof(COMMANDS) / sizeof(COMMANDS[0]),
    &on_watch,
    KOTO_WATCH_INCOMING,
    &on_callback,
    SETTINGS,
    sizeof(SETTINGS) / sizeof(SETTINGS[0]),
    "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/stags.so"
};

extern "C" const koto_module* koto_module_register(void) {
    return &MODULE;
}
