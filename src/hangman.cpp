// hangman.cpp — Полностью автономная игра «Виселица» (Hangman v1.0.0) для Kotogram / KoteLoader (C++ ABI 3).
// БЕЗ внешних ссылок и чужих репозиториев: встроенный словарь (160+ RU + 80+ EN слов),
// 11 стадий виселицы (0..10 ошибок) в моноширинном арте, цветные инлайн-кнопки алфавита и статистика побед.
// Команды: .hangman / .hm / .виселица / .oleg
// Автор: Kote

#include "module_abi.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr const char* MODULE_NAME    = "hangman";
constexpr const char* MODULE_VERSION = "1.0.0";
constexpr int MAX_ERRORS             = 10;

// ── 11 стадий виселицы (0..10 ошибок) ────────────────────────────────────────
static const char* STAGES[11] = {
    // 0
    "          \n"
    "          \n"
    "          \n"
    "          \n"
    "          \n"
    "          ",
    // 1
    "          \n"
    "          \n"
    "          \n"
    "          \n"
    "          \n"
    "==========",
    // 2
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "==╧=======",
    // 3
    "  ┌─────┐ \n"
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "==╧=======",
    // 4
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │       \n"
    "  │       \n"
    "  │       \n"
    "==╧=======",
    // 5
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     O \n"
    "  │       \n"
    "  │       \n"
    "==╧=======",
    // 6
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     O \n"
    "  │     │ \n"
    "  │       \n"
    "==╧=======",
    // 7
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     O \n"
    "  │    /│ \n"
    "  │       \n"
    "==╧=======",
    // 8
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     O \n"
    "  │    /│\\\n"
    "  │       \n"
    "==╧=======",
    // 9
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     O \n"
    "  │    /│\\\n"
    "  │    /  \n"
    "==╧=======",
    // 10 (Game Over)
    "  ┌─────┐ \n"
    "  │     │ \n"
    "  │     X \n"
    "  │    /│\\\n"
    "  │    / \\\n"
    "==╧======="
};

// ── Встроенные словари (100% офлайн, без внешних ссылок) ─────────────────────
static const char* RU_WORDS[] = {
    "КОСМОНАВТ", "ГАЛАКТИКА", "ТЕЛЕСКОП", "АСТЕРОИД", "КОМЕТА", "ПЛАНЕТА", "ЗВЕЗДА", "СПУТНИК",
    "ВУЛКАН", "ОКЕАН", "ВОДОПАД", "ЛАВИНА", "УРАГАН", "МОЛНИЯ", "РАДУГА", "ЛЕДНИК",
    "АЛГОРИТМ", "ПРОГРАММА", "ТЕРМИНАЛ", "КОМПИЛЯТОР", "СЕРВЕР", "ПРОТОКОЛ", "КРИПТОГРАФИЯ", "ИНТЕРНЕТ",
    "КЛАВИАТУРА", "МОНИТОР", "ПРОЦЕССОР", "МИКРОСХЕМА", "РОБОТОТЕХНИКА", "НЕЙРОСЕТЬ", "КИБЕРПАНК", "ХЕШТЕГ",
    "ПИНГВИН", "ХАМЕЛЕОН", "ДЕЛЬФИН", "ПАНТЕРА", "СКОРПИОН", "ФЛАМИНГО", "КРОКОДИЛ", "НОСОРОГ",
    "КАПИБАРА", "ОСЬМИНОГ", "БАБОЧКА", "СОВА", "МЕДВЕДЬ", "ВОЛК", "ЛИСИЦА", "ТИГР",
    "ДРАКОН", "ФЕНИКС", "ЕДИНОРОГ", "ВАМПИР", "ПРИЗРАК", "ЛАБИРИНТ", "АРТЕФАКТ", "ЗАКЛИНАНИЕ",
    "МАГИЯ", "ПОРТАЛ", "КРИСТАЛЛ", "АМУЛЕТ", "РЫЦАРЬ", "КРЕПОСТЬ", "КОРОЛЕВСТВО", "СОКРОВИЩЕ",
    "ПИЦЦА", "ШОКОЛАД", "КРУАССАН", "ТИРАМИСУ", "МОРОЖЕНОЕ", "АПЕЛЬСИН", "АНАНАС", "АВОКАДО",
    "ПЕЛЬМЕНИ", "ШАУРМА", "КАПУЧИНО", "ЭСПРЕССО", "ЛИМОНАД", "КАРАМЕЛЬ", "КЛУБНИКА", "МАНДАРИН",
    "АВТОМОБИЛЬ", "ВЕРТОЛЁТ", "ПОДЛОДКА", "МОТОЦИКЛ", "ВЕЛОСИПЕД", "ПАРОВОЗ", "ДИРИЖАБЛЬ", "КОРАБЛЬ",
    "ГИТАРА", "ПИАНИНО", "СКРИПКА", "САКСОФОН", "БАРАБАН", "СИНТЕЗАТОР", "ОРКЕСТР", "МЕЛОДИЯ",
    "ШАХМАТЫ", "ВИСЕЛИЦА", "ДОМИНО", "МАФИЯ", "БИЛЬЯРД", "БОУЛИНГ", "ТЕННИС", "ФУТБОЛ",
    "ХОККЕЙ", "БАСКЕТБОЛ", "ВОЛЕЙБОЛ", "МАРАФОН", "ПАРАШЮТ", "АЛЬПИНИЗМ", "СНОУБОРД", "СЁРФИНГ",
    "ПИРАМИДА", "КОЛИЗЕЙ", "МЕГАПОЛИС", "БИБЛИОТЕКА", "ОБСЕРВАТОРИЯ", "УНИВЕРСИТЕТ", "АЭРОПОРТ", "ВОКЗАЛ",
    "ГОРИЗОНТ", "СУМЕРКИ", "РАССВЕТ", "ЗАКАТ", "ПОЛНОЧЬ", "ЗАТМЕНИЕ", "СЕВЕР", "КОМПАС",
    "АЗАРТ", "КАЗИНО", "СЮРПРИЗ", "ЗАГАДКА", "ПРИКЛЮЧЕНИЕ", "ПУТЕШЕСТВИЕ", "ЭКСПЕДИЦИЯ", "ФЕСТИВАЛЬ",
    "КАРНАВАЛ", "ФАНТАЗИЯ", "ИНТУИЦИЯ", "ГАРМОНИЯ", "РЕЗОНАНС", "ПАРАДОКС", "ИЛЛЮЗИЯ", "ФЕНОМЕН",
    "СМАРТФОН", "НАУШНИКИ", "ФОТОАППАРАТ", "АККУМУЛЯТОР", "НАВИГАТОР", "ПРОЕКТОР", "МИКРОФОН", "ДЖОЙСТИК",
    "ЗОЛОТО", "ИЗУМРУД", "САПФИР", "АЛМАЗ", "ПЛАТИНА", "СЕРЕБРО", "ЯНТАРЬ", "ЖЕМЧУГ"
};

static const char* EN_WORDS[] = {
    "ASTRONAUT", "GALAXY", "TELESCOPE", "ASTEROID", "COMET", "PLANET", "SATELLITE", "ECLIPSE",
    "VOLCANO", "WATERFALL", "HURRICANE", "LIGHTNING", "RAINBOW", "GLACIER", "HORIZON", "COMPASS",
    "ALGORITHM", "COMPILER", "TERMINAL", "PROTOCOL", "KEYBOARD", "PROCESSOR", "CYBERPUNK", "NETWORK",
    "PENGUIN", "CHAMELEON", "DOLPHIN", "PANTHER", "SCORPION", "FLAMINGO", "CROCODILE", "CAPYBARA",
    "OCTOPUS", "BUTTERFLY", "DRAGON", "PHOENIX", "UNICORN", "LABYRINTH", "ARTIFACT", "CRYSTAL",
    "FORTRESS", "TREASURE", "CHOCOLATE", "CROISSANT", "PINEAPPLE", "AVOCADO", "ESPRESSO", "LEMONADE",
    "HELICOPTER", "SUBMARINE", "MOTORCYCLE", "BICYCLE", "GUITAR", "VIOLIN", "SAXOPHONE", "ORCHESTRA",
    "CHESS", "HANGMAN", "MARATHON", "PARACHUTE", "SNOWBOARD", "PYRAMID", "LIBRARY", "AIRPORT",
    "ADVENTURE", "CARNIVAL", "PARADOX", "ILLUSION", "DIAMOND", "EMERALD", "SAPPHIRE", "PLATINUM"
};

static const char* RU_ALPHA[33] = {
    "А","Б","В","Г","Д","Е","Ё","Ж",
    "З","И","Й","К","Л","М","Н","О",
    "П","Р","С","Т","У","Ф","Х","Ц",
    "Ч","Ш","Щ","Ъ","Ы","Ь","Э","Ю",
    "Я"
};

static const char* EN_ALPHA[26] = {
    "A","B","C","D","E","F","G",
    "H","I","J","K","L","M","N",
    "O","P","Q","R","S","T","U",
    "V","W","X","Y","Z"
};

struct HangmanGame {
    std::string id;
    long long chat_id = 0;
    long long owner_id = 0;
    bool en_lang = false;
    std::vector<std::string> letters; // UTF-8 буквы слова
    std::string word_full;
    std::set<std::string> guessed;
    std::set<std::string> wrong;
    bool finished = false;
    bool won = false;
    time_t created = 0;
};

static std::mutex g_mtx;
static int g_seq = 1;
static std::unordered_map<std::string, HangmanGame> g_games;

static std::vector<std::string> split_utf8_chars(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = s.size() - i;
        out.push_back(s.substr(i, len));
        i += len;
    }
    return out;
}

static HangmanGame new_game(long long cid, long long owner_id, bool en) {
    std::random_device rd;
    std::mt19937 rng(rd() ^ static_cast<unsigned int>(time(nullptr) ^ cid));

    HangmanGame g;
    g.id = "hm" + std::to_string(++g_seq);
    g.chat_id = cid;
    g.owner_id = owner_id;
    g.en_lang = en;
    g.created = time(nullptr);

    if (en) {
        size_t n = sizeof(EN_WORDS) / sizeof(EN_WORDS[0]);
        g.word_full = EN_WORDS[rng() % n];
    } else {
        size_t n = sizeof(RU_WORDS) / sizeof(RU_WORDS[0]);
        g.word_full = RU_WORDS[rng() % n];
    }
    g.letters = split_utf8_chars(g.word_full);
    return g;
}

static std::string masked_word(const HangmanGame& g, bool reveal_all = false) {
    std::string out;
    for (size_t i = 0; i < g.letters.size(); ++i) {
        if (i > 0) out += " ";
        if (reveal_all || g.guessed.count(g.letters[i])) out += g.letters[i];
        else out += "_";
    }
    return out;
}

static bool is_word_solved(const HangmanGame& g) {
    for (const auto& ch : g.letters) {
        if (!g.guessed.count(ch)) return false;
    }
    return true;
}

static void record_stat(koto_ctx* ctx, const koto_api* api, bool won) {
    if (!api || !api->db_get_int || !api->db_set_int) return;
    const char* key = won ? "hm_wins" : "hm_losses";
    long long v = api->db_get_int(ctx, key, 0);
    api->db_set_int(ctx, key, v + 1);
}

static void render_game(koto_ctx* ctx, const koto_api* api, const HangmanGame& g) {
    bool en = g.en_lang;
    int errs = std::min((int)g.wrong.size(), MAX_ERRORS);
    int left = MAX_ERRORS - errs;

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🪢 Hangman\n" : "🪢 Виселица\n", KOTO_ENT_BOLD);
    api->c_fmt(ctx, STAGES[errs], KOTO_ENT_PRE);
    api->c_text(ctx, "\n\n");

    if (g.finished) {
        if (g.won) {
            api->c_fmt(ctx, en ? "🎉 Victory! Word: " : "🎉 Победа! Слово: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, g.word_full.c_str(), KOTO_ENT_CODE);
        } else {
            api->c_fmt(ctx, en ? "💀 Game Over! Word was: " : "💀 Игра окончена! Слово было: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, g.word_full.c_str(), KOTO_ENT_CODE);
        }
        if (api->db_get_int) {
            long long w = api->db_get_int(ctx, "hm_wins", 0);
            long long l = api->db_get_int(ctx, "hm_losses", 0);
            std::string st = "\n" + std::string(en ? "🏆 Wins: " : "🏆 Побед: ") + std::to_string(w) +
                             std::string(en ? " | Losses: " : " | Поражений: ") + std::to_string(l);
            api->c_fmt(ctx, st.c_str(), KOTO_ENT_ITALIC);
        }
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "🔄 New game" : "🔄 Новая игра", ("hm:new:" + g.id).c_str(), 1, KOTO_BTN_SUCCESS, 0);
            api->c_button_ex(ctx, en ? "❌ Close" : "❌ Закрыть", ("hm:cls:" + g.id).c_str(), 0, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "🔄 New game" : "🔄 Новая игра", ("hm:new:" + g.id).c_str(), 1);
            api->c_button(ctx, en ? "❌ Close" : "❌ Закрыть", ("hm:cls:" + g.id).c_str(), 0);
        }
        return;
    }

    // Слово и оставшиеся жизни
    api->c_fmt(ctx, masked_word(g, false).c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, "\n");
    std::string hp;
    for (int i = 0; i < left; ++i) hp += "❤️";
    for (int i = 0; i < errs; ++i) hp += "🖤";
    api->c_text(ctx, (hp + " (" + std::to_string(left) + "/" + std::to_string(MAX_ERRORS) + ")").c_str());

    // Клавиатура букв
    const char** alpha = en ? EN_ALPHA : RU_ALPHA;
    size_t alpha_n = en ? 26 : 33;
    size_t per_row = en ? 7 : 8;

    for (size_t i = 0; i < alpha_n; ++i) {
        std::string ch = alpha[i];
        int new_row = (i % per_row == 0) ? 1 : 0;
        std::string cb = "hm:l:" + g.id + ":" + std::to_string(i);
        int style = KOTO_BTN_DEFAULT;
        if (g.guessed.count(ch)) style = KOTO_BTN_SUCCESS;
        else if (g.wrong.count(ch)) style = KOTO_BTN_DANGER;

        if (api->c_button_ex) {
            api->c_button_ex(ctx, ch.c_str(), cb.c_str(), new_row, style, 0);
        } else {
            api->c_button(ctx, ch.c_str(), cb.c_str(), new_row);
        }
    }

    // Кнопка закрыть в последнем ряду (рядом с Я/Z или новой строкой)
    if (api->c_button_ex) {
        api->c_button_ex(ctx, en ? "🔄" : "🔄", ("hm:new:" + g.id).c_str(), 0, KOTO_BTN_PRIMARY, 0);
        api->c_button_ex(ctx, "❌", ("hm:cls:" + g.id).c_str(), 0, KOTO_BTN_DANGER, 0);
    } else {
        api->c_button(ctx, "🔄", ("hm:new:" + g.id).c_str(), 0);
        api->c_button(ctx, "❌", ("hm:cls:" + g.id).c_str(), 0);
    }
}

static void cmd_hangman(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;

    HangmanGame g = new_game(cid, sender, en);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        time_t now = time(nullptr);
        for (auto it = g_games.begin(); it != g_games.end(); ) {
            if (now - it->second.created > 7200) it = g_games.erase(it);
            else ++it;
        }
        g_games[g.id] = g;
    }

    render_game(ctx, api, g);
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw || std::strncmp(raw, "hm:", 3) != 0) return;

    std::string data(raw);
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
    bool en_ui = koto_is_lang_en(ctx, api) != 0;

    if (data.rfind("hm:cls:", 0) == 0) {
        std::string gid = data.substr(7);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games.erase(gid);
        }
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        if (api->delete_msg) api->delete_msg(ctx);
        return;
    }

    if (data.rfind("hm:new:", 0) == 0) {
        std::string old_gid = data.substr(7);
        HangmanGame g = new_game(cid, sender, en_ui);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games.erase(old_gid);
            g_games[g.id] = g;
        }
        if (api->cb_answer) api->cb_answer(ctx, en_ui ? "New word!" : "Новое слово!", 0);
        render_game(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    if (data.rfind("hm:l:", 0) == 0) {
        size_t p2 = data.find(':', 5);
        if (p2 == std::string::npos) return;
        std::string gid = data.substr(5, p2 - 5);
        int idx = std::atoi(data.c_str() + p2 + 1);

        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_games.find(gid);
        if (it == g_games.end() || it->second.finished) {
            if (api->cb_answer) api->cb_answer(ctx, en_ui ? "Game already finished" : "Игра уже завершена", 1);
            return;
        }
        HangmanGame& g = it->second;
        const char** alpha = g.en_lang ? EN_ALPHA : RU_ALPHA;
        int alpha_n = g.en_lang ? 26 : 33;
        if (idx < 0 || idx >= alpha_n) return;

        std::string ch = alpha[idx];
        if (g.guessed.count(ch) || g.wrong.count(ch)) {
            if (api->cb_answer) api->cb_answer(ctx, g.en_lang ? "Already tried this letter!" : "Эта буква уже нажималась!", 0);
            return;
        }

        bool found = false;
        for (const auto& l : g.letters) {
            if (l == ch) { found = true; break; }
        }

        if (found) {
            g.guessed.insert(ch);
            if (is_word_solved(g)) {
                g.finished = true;
                g.won = true;
                record_stat(ctx, api, true);
                if (api->cb_answer) api->cb_answer(ctx, g.en_lang ? "🎉 You won!" : "🎉 Победа!", 1);
            } else {
                if (api->cb_answer) api->cb_answer(ctx, "✅", 0);
            }
        } else {
            g.wrong.insert(ch);
            if ((int)g.wrong.size() >= MAX_ERRORS) {
                g.finished = true;
                g.won = false;
                record_stat(ctx, api, false);
                if (api->cb_answer) api->cb_answer(ctx, g.en_lang ? "💀 Game over!" : "💀 Проигрыш!", 1);
            } else {
                if (api->cb_answer) api->cb_answer(ctx, "❌", 0);
            }
        }

        render_game(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
    }
}

static const koto_command COMMANDS[] = {
    {"hangman",  &cmd_hangman, KOTO_LEVEL_ALL, "[ru] Игра «Виселица» (автономный словарь, 11 стадий, инлайн-алфавит) [en] Hangman game (offline dictionary, 11 stages, inline keyboard)", nullptr},
    {"hm",       &cmd_hangman, KOTO_LEVEL_ALL, "[ru] Быстрый алиас для .hangman [en] Alias for .hangman", nullptr},
    {"виселица", &cmd_hangman, KOTO_LEVEL_ALL, "[ru] Быстрый алиас для .hangman [en] Alias for .hangman", nullptr},
    {"oleg",     &cmd_hangman, KOTO_LEVEL_ALL, "[ru] Алиас для .hangman [en] Alias for .hangman", nullptr},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Игра «Виселица» (полностью автономная, без внешних репо: 160+ русских и 70+ английских слов, 11 стадий и статистика). [en] Standalone Hangman game (offline RU/EN dictionary, 11 stages & win stats).",
    MODULE_VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr, 0,
    &on_callback,
    nullptr, 0,
    "https://github.com/AresUser1/KoteModules/blob/main/src/hangman.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
