// fonts.cpp — Модуль красивых Unicode-шрифтов для Kotogram / KoteLoader (C++ ABI 3).
// v1.1.0:
// • 28 стилей (20 полноценных для русского текста + 8 латинских):
//   Small Caps (здᴩᴀʙᴄᴛʙуй), Старославянский, Мягкий, Декор, Сердечки, Точки, Рамки,
//   В квадратах (п⃞), В кружках RU (п⃝), Зачёркнутый, Косой, Подчёркнутый, Двойное подч.,
//   Надчёркнутый, Волна, Умляут, Глюк, Разрядка, Заборчик, Перевёрнутый, Зеркало, Литспик и др.
// • .font <стиль> <текст> (или реплаем) — мгновенное преобразование текста
// • .fonts <текст> (или реплаем) — интерактивный выбор шрифта кнопками с пагинацией
// • .autofont [стиль | off] — авто-шрифт с инлайн-панелью переключения шрифтов и кнопкой выключения
// • Поддержка RU / EN локализации
// Автор: Kote

#include "module_abi.h"
#include "koto_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr const char* MODULE_NAME    = "fonts";
constexpr const char* MODULE_VERSION = "1.2.3";
constexpr size_t FONTS_PER_PAGE      = 10;

struct SavedEntity {
    int type = 0;
    int off = 0;
    int len = 0;
    long long docid = 0;
    std::string url;
};

static int utf16_len_of_str(const std::string& s) {
    int units = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { units += 1; i += 1; }
        else if ((c & 0xE0) == 0xC0) { units += 1; i += std::min<size_t>(2, s.size() - i); }
        else if ((c & 0xF0) == 0xE0) { units += 1; i += std::min<size_t>(3, s.size() - i); }
        else if ((c & 0xF8) == 0xF0) { units += 2; i += std::min<size_t>(4, s.size() - i); }
        else { units += 1; i += 1; }
    }
    return units;
}

// ── UTF-8 утилиты ────────────────────────────────────────────────────────────

static uint32_t utf8_next(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; return c; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        i += 2; return cp;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        uint32_t cp = ((c & 0x0F) << 12) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        i += 3; return cp;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        uint32_t cp = ((c & 0x07) << 18) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                      ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        i += 4; return cp;
    }
    ++i;
    return c;
}

static void utf8_append(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

static uint32_t to_lower_cp(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x20;
    if (cp == 0x0401) return 0x0451;
    return cp;
}

static uint32_t to_upper_cp(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0x0430 && cp <= 0x044F) return cp - 0x20;
    if (cp == 0x0451) return 0x0401;
    return cp;
}

static bool is_letter_cp(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 0x0410 && cp <= 0x044F) || cp == 0x0401 || cp == 0x0451;
}

static bool is_space_cp(uint32_t cp) {
    return cp == ' ' || cp == '\n' || cp == '\r' || cp == '\t';
}

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string to_lower_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = utf8_next(s, i);
        utf8_append(out, to_lower_cp(cp));
    }
    return out;
}

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ── Определения шрифтов (сначала 20 лучших для русского!) ────────────────────

struct FontDef {
    const char* id;
    const char* alias;
    const char* title_ru;
    const char* title_en;
    bool cyrillic_friendly;
};

static const FontDef FONTS[] = {
    // ── Кириллические / универсальные (20 стилей) ──
    {"smallcaps", "sc",    "Капитель (SmallCaps)", "Small Caps",       true},
    {"soft",      "greek", "Мягкий (Греч.)",       "Soft Greek",       true},
    {"fancy",     "dec",   "Декоративный",         "Cyrillic Fancy",   true},
    {"oldslav",   "slav",  "Старославянский",      "Old Slavic",       true},
    {"hearts",    "love",  "Сердечки ♡",           "Hearts ♡",         true},
    {"dots",      "dot",   "Точки ·",              "Dotted ·",         true},
    {"brackets",  "jp",    "Рамки 『』",            "Brackets 『』",     true},
    {"box",       "sq",    "В квадратах ⃞",        "Boxed ⃞",          true},
    {"rucirc",    "rc",    "В кружках ⃝",          "Circled ⃝",        true},
    {"vapor",     "wide",  "Разрядка",             "Aesthetic Wide",   true},
    {"strike",    "st",    "Зачёркнутый",          "Strikethrough",    true},
    {"slash",     "sl",    "Косой штрих",          "Slashed",          true},
    {"underline", "ul",    "Подчёркнутый",         "Underline",        true},
    {"double_ul", "dul",   "Двойное подч.",        "Double Underline", true},
    {"overline",  "ol",    "Надчёркнутый",         "Overline",         true},
    {"wave",      "tilde", "Волна ~",              "Wavy ~",           true},
    {"umlaut",    "um",    "Умляут ¨",             "Umlaut ¨",         true},
    {"glitch",    "zalgo", "Глюк (Glitch)",        "Glitch (Zalgo)",   true},
    {"fence",     "alt",   "Заборчик",             "Alternating",      true},
    {"upside",    "flip",  "Перевёрнутый",         "Upside Down",      true},
    {"mirror",    "rev",   "Зеркало",              "Mirror Reverse",   true},
    {"leet",      "1337",  "Литспик (1337)",       "Leetspeak",        true},
    // ── Латинские математические (8 стилей) ──
    {"bold",      "b",     "Жирный (Lat)",         "Bold (Lat)",       false},
    {"italic",    "i",     "Курсив (Lat)",         "Italic (Lat)",     false},
    {"script",    "cur",   "Рукописный (Lat)",     "Script (Lat)",     false},
    {"fraktur",   "goth",  "Готика (Lat)",         "Fraktur (Lat)",    false},
    {"mono",      "code",  "Моно (Lat)",           "Monospace (Lat)",  false},
    {"double",    "bb",    "Двойной (Lat)",        "Double-Struck",    false},
    {"circled",   "circ",  "Кружки (Lat)",         "Circled (Lat)",    false},
    {"super",     "sup",   "Надстрочный (Lat)",    "Superscript",      false},
};

static constexpr size_t NUM_FONTS = sizeof(FONTS) / sizeof(FONTS[0]);

static const FontDef* find_font(const std::string& query) {
    std::string q = to_lower_utf8(trim_str(query));
    if (q.empty()) return nullptr;
    for (const auto& f : FONTS) {
        if (q == f.id || q == f.alias) return &f;
    }
    // Russian + English aliases
    if (q == "капитель" || q == "маленький" || q == "мелкий" || q == "small" || q == "caps" || q == "small_caps") return &FONTS[0];
    if (q == "мягкий" || q == "греческий" || q == "soft_greek") return &FONTS[1];
    if (q == "декор" || q == "красивый" || q == "decorative" || q == "cyrillic") return &FONTS[2];
    if (q == "старославянский" || q == "славянский" || q == "русь" || q == "slavic" || q == "old_slavic") return &FONTS[3];
    if (q == "сердечки" || q == "сердца" || q == "heart") return &FONTS[4];
    if (q == "точки" || q == "dotted") return &FONTS[5];
    if (q == "рамка" || q == "рамки" || q == "bracket" || q == "frame" || q == "frames") return &FONTS[6];
    if (q == "квадрат" || q == "квадраты" || q == "boxed" || q == "square" || q == "squares") return &FONTS[7];
    if (q == "кружки" || q == "кружочки" || q == "circled_ru" || q == "circle_ru") return &FONTS[8];
    if (q == "разрядка" || q == "широкий" || q == "эстетик" || q == "aesthetic" || q == "vaporwave" || q == "fullwidth") return &FONTS[9];
    if (q == "зачеркнутый" || q == "зачёркнутый" || q == "strikethrough" || q == "crossed") return &FONTS[10];
    if (q == "косой" || q == "слэш" || q == "slashed") return &FONTS[11];
    if (q == "подчеркнутый" || q == "подчёркнутый" || q == "underlined") return &FONTS[12];
    if (q == "двойной_подч" || q == "double_underline" || q == "doubleul") return &FONTS[13];
    if (q == "надчеркнутый" || q == "надчёркнутый" || q == "overlined") return &FONTS[14];
    if (q == "волна" || q == "тильда" || q == "wavy") return &FONTS[15];
    if (q == "умляут" || q == "точки_сверху" || q == "diaeresis") return &FONTS[16];
    if (q == "глюк" || q == "залгo" || q == "залго" || q == "cursed") return &FONTS[17];
    if (q == "забор" || q == "заборчик" || q == "alternating" || q == "mock") return &FONTS[18];
    if (q == "перевернутый" || q == "перевёрнутый" || q == "upsidedown" || q == "upside_down" || q == "inverted") return &FONTS[19];
    if (q == "зеркало" || q == "задом" || q == "reverse" || q == "reversed") return &FONTS[20];
    if (q == "лит" || q == "литспик" || q == "leetspeak") return &FONTS[21];
    if (q == "жирный") return &FONTS[22];
    if (q == "курсив") return &FONTS[23];
    if (q == "рукописный" || q == "cursive") return &FONTS[24];
    if (q == "готика" || q == "gothic") return &FONTS[25];
    if (q == "моно" || q == "monospace") return &FONTS[26];
    if (q == "двойной" || q == "doublestruck" || q == "double_struck" || q == "blackboard") return &FONTS[27];
    if (q == "circle" || q == "circles") return &FONTS[28];
    if (q == "надстрочный" || q == "superscript") return &FONTS[29];
    return nullptr;
}

// ── Маппинги глифов ──────────────────────────────────────────────────────────

static const char* map_smallcaps(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 0x0430: return "ᴀ"; case 0x0432: return "ʙ"; case 0x0433: return "ᴦ";
        case 0x0435: return "ᴇ"; case 0x043A: return "ᴋ"; case 0x043B: return "ᴧ";
        case 0x043C: return "ʍ"; case 0x043F: return "ᴨ"; case 0x0440: return "ᴩ";
        case 0x0441: return "ᴄ"; case 0x0442: return "ᴛ"; case 0x0448: return "ɯ";
        case 0x044D: return "϶";
        case 0x0431: return "б"; case 0x0434: return "д"; case 0x0451: return "ё";
        case 0x0436: return "ж"; case 0x0437: return "з"; case 0x0438: return "и";
        case 0x0439: return "й"; case 0x043D: return "н"; case 0x043E: return "о";
        case 0x0443: return "у"; case 0x0444: return "ф"; case 0x0445: return "х";
        case 0x0446: return "ц"; case 0x0447: return "ч"; case 0x0449: return "щ";
        case 0x044A: return "ъ"; case 0x044B: return "ы"; case 0x044C: return "ь";
        case 0x044E: return "ю"; case 0x044F: return "я";
        case 'a': return "ᴀ"; case 'b': return "ʙ"; case 'c': return "ᴄ"; case 'd': return "ᴅ";
        case 'e': return "ᴇ"; case 'f': return "ꜰ"; case 'g': return "ɢ"; case 'h': return "ʜ";
        case 'i': return "ɪ"; case 'j': return "ᴊ"; case 'k': return "ᴋ"; case 'l': return "ʟ";
        case 'm': return "ᴍ"; case 'n': return "ɴ"; case 'o': return "ᴏ"; case 'p': return "ᴘ";
        case 'q': return "ǫ"; case 'r': return "ʀ"; case 's': return "ꜱ"; case 't': return "ᴛ";
        case 'u': return "ᴜ"; case 'v': return "ᴠ"; case 'w': return "ᴡ"; case 'x': return "x";
        case 'y': return "ʏ"; case 'z': return "ᴢ";
        default: return nullptr;
    }
}

static const char* map_soft(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 0x0430: return "α"; case 0x0431: return "δ"; case 0x0432: return "в";
        case 0x0433: return "г"; case 0x0434: return "∂"; case 0x0435: return "ε";
        case 0x0451: return "ё"; case 0x0436: return "ж"; case 0x0437: return "з";
        case 0x0438: return "υ"; case 0x0439: return "ύ"; case 0x043A: return "κ";
        case 0x043B: return "λ"; case 0x043C: return "м"; case 0x043D: return "н";
        case 0x043E: return "σ"; case 0x043F: return "π"; case 0x0440: return "ρ";
        case 0x0441: return "ς"; case 0x0442: return "τ"; case 0x0443: return "γ";
        case 0x0444: return "φ"; case 0x0445: return "χ"; case 0x0446: return "ц";
        case 0x0447: return "ч"; case 0x0448: return "ω"; case 0x0449: return "щ";
        case 0x044D: return "϶"; case 0x044E: return "ю"; case 0x044F: return "я";
        case 'a': return "α"; case 'e': return "ε"; case 'i': return "ι";
        case 'k': return "κ"; case 'n': return "η"; case 'o': return "σ";
        case 'p': return "ρ"; case 's': return "ς"; case 't': return "τ";
        case 'u': return "υ"; case 'w': return "ω"; case 'x': return "χ";
        default: return nullptr;
    }
}

static const char* map_fancy(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 0x0430: return "α"; case 0x0431: return "ҕ"; case 0x0432: return "ʙ";
        case 0x0433: return "ґ"; case 0x0434: return "д"; case 0x0435: return "є";
        case 0x0451: return "ё"; case 0x0436: return "ж"; case 0x0437: return "з";
        case 0x0438: return "и"; case 0x0439: return "й"; case 0x043A: return "ӄ";
        case 0x043B: return "ᴧ"; case 0x043C: return "ʍ"; case 0x043D: return "ң";
        case 0x043E: return "σ"; case 0x043F: return "ᴨ"; case 0x0440: return "ҏ";
        case 0x0441: return "ҫ"; case 0x0442: return "ҭ"; case 0x0443: return "ү";
        case 0x0444: return "ɸ"; case 0x0445: return "ҳ"; case 0x0446: return "ц";
        case 0x0447: return "ҷ"; case 0x0448: return "ɯ"; case 0x0449: return "щ";
        case 0x044D: return "϶"; case 0x044E: return "ю"; case 0x044F: return "я";
        default: return nullptr;
    }
}

static const char* map_oldslav(uint32_t cp) {
    bool up = (cp >= 0x0410 && cp <= 0x042F) || cp == 0x0401;
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 0x0435: return up ? "Ѣ" : "ѣ"; // е -> ять
        case 0x0437: return up ? "Ѕ" : "ѕ"; // з -> зело
        case 0x0438: return up ? "І" : "і"; // и -> и десятеричное
        case 0x043E: return up ? "Ѡ" : "ѡ"; // о -> омега
        case 0x0443: return up ? "Ѹ" : "ѹ"; // у -> ук
        case 0x0444: return up ? "Ѳ" : "ѳ"; // ф -> фита
        case 0x044D: return up ? "Є" : "є"; // э -> е широкое
        case 0x044F: return up ? "Ѧ" : "ѧ"; // я -> юс малый
        case 0x044B: return up ? "Ꙑ" : "ꙑ"; // ы -> еры
        default: return nullptr;
    }
}

static const char* map_leet(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 'a': case 0x0430: return "4";
        case 'e': case 0x0435: return "3";
        case 'i': case 0x0438: return "1";
        case 'o': case 0x043E: return "0";
        case 's': case 0x0441: return "5";
        case 't': case 0x0442: return "7";
        case 'b': case 0x0432: return "8";
        case 'g': case 0x0437: return "3";
        case 0x0447: return "4";
        default: return nullptr;
    }
}

static const char* map_upside(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 'a': return "ɐ"; case 'b': return "q"; case 'c': return "ɔ"; case 'd': return "p";
        case 'e': return "ǝ"; case 'f': return "ɟ"; case 'g': return "ƃ"; case 'h': return "ɥ";
        case 'i': return "ᴉ"; case 'j': return "ɾ"; case 'k': return "ʞ"; case 'l': return "l";
        case 'm': return "ɯ"; case 'n': return "u"; case 'o': return "o"; case 'p': return "d";
        case 'q': return "b"; case 'r': return "ɹ"; case 's': return "s"; case 't': return "ʇ";
        case 'u': return "n"; case 'v': return "ʌ"; case 'w': return "ʍ"; case 'x': return "x";
        case 'y': return "ʎ"; case 'z': return "z";
        case 0x0430: return "ɐ"; case 0x0431: return "ƍ"; case 0x0432: return "ʚ"; case 0x0433: return "ɹ";
        case 0x0434: return "ɓ"; case 0x0435: return "ǝ"; case 0x0451: return "ǝ"; case 0x0436: return "ж";
        case 0x0437: return "ε"; case 0x0438: return "и"; case 0x0439: return "ņ"; case 0x043A: return "ʞ";
        case 0x043B: return "v"; case 0x043C: return "w"; case 0x043D: return "н"; case 0x043E: return "о";
        case 0x043F: return "u"; case 0x0440: return "d"; case 0x0441: return "ɔ"; case 0x0442: return "ɯ";
        case 0x0443: return "ʎ"; case 0x0444: return "ф"; case 0x0445: return "х"; case 0x0446: return "ǹ";
        case 0x0447: return "Һ"; case 0x0448: return "m"; case 0x0449: return "m"; case 0x044A: return "q";
        case 0x044B: return "ıq"; case 0x044C: return "q"; case 0x044D: return "є"; case 0x044E: return "oı";
        case 0x044F: return "ʁ";
        case '?': return "¿"; case '!': return "¡"; case '.': return "˙"; case ',': return "'";
        default: return nullptr;
    }
}

static const char* map_super(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 'a': return "ᵃ"; case 'b': return "ᵇ"; case 'c': return "ᶜ"; case 'd': return "ᵈ";
        case 'e': return "ᵉ"; case 'f': return "ᶠ"; case 'g': return "ᵍ"; case 'h': return "ʰ";
        case 'i': return "ⁱ"; case 'j': return "ʲ"; case 'k': return "ᵏ"; case 'l': return "ˡ";
        case 'm': return "ᵐ"; case 'n': return "ⁿ"; case 'o': return "ᵒ"; case 'p': return "ᵖ";
        case 'q': return "ᵠ"; case 'r': return "ʳ"; case 's': return "ˢ"; case 't': return "ᵗ";
        case 'u': return "ᵘ"; case 'v': return "ᵛ"; case 'w': return "ʷ"; case 'x': return "ˣ";
        case 'y': return "ʸ"; case 'z': return "ᶻ";
        case '0': return "⁰"; case '1': return "¹"; case '2': return "²"; case '3': return "³";
        case '4': return "⁴"; case '5': return "⁵"; case '6': return "⁶"; case '7': return "⁷";
        case '8': return "⁸"; case '9': return "⁹";
        default: return nullptr;
    }
}

static uint32_t map_math_style(const std::string& style, uint32_t cp) {
    if (style == "bold") {
        if (cp >= 'A' && cp <= 'Z') return 0x1D400 + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x1D41A + (cp - 'a');
        if (cp >= '0' && cp <= '9') return 0x1D7CE + (cp - '0');
    } else if (style == "italic") {
        if (cp >= 'A' && cp <= 'Z') return 0x1D434 + (cp - 'A');
        if (cp == 'h') return 0x210E;
        if (cp >= 'a' && cp <= 'z') return 0x1D44E + (cp - 'a');
    } else if (style == "script") {
        if (cp == 'B') return 0x212C; if (cp == 'E') return 0x2130; if (cp == 'F') return 0x2131;
        if (cp == 'H') return 0x210B; if (cp == 'I') return 0x2110; if (cp == 'L') return 0x2112;
        if (cp == 'M') return 0x2133; if (cp == 'R') return 0x211B;
        if (cp == 'e') return 0x212F; if (cp == 'g') return 0x210A; if (cp == 'o') return 0x2134;
        if (cp >= 'A' && cp <= 'Z') return 0x1D49C + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x1D4B6 + (cp - 'a');
    } else if (style == "fraktur") {
        if (cp == 'C') return 0x212D; if (cp == 'H') return 0x210C; if (cp == 'I') return 0x2111;
        if (cp == 'R') return 0x211C; if (cp == 'Z') return 0x2128;
        if (cp >= 'A' && cp <= 'Z') return 0x1D504 + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x1D51E + (cp - 'a');
    } else if (style == "mono") {
        if (cp >= 'A' && cp <= 'Z') return 0x1D670 + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x1D68A + (cp - 'a');
        if (cp >= '0' && cp <= '9') return 0x1D7F6 + (cp - '0');
    } else if (style == "double") {
        if (cp == 'C') return 0x2102; if (cp == 'H') return 0x210D; if (cp == 'N') return 0x2115;
        if (cp == 'P') return 0x2119; if (cp == 'Q') return 0x211A; if (cp == 'R') return 0x211D;
        if (cp == 'Z') return 0x2124;
        if (cp >= 'A' && cp <= 'Z') return 0x1D538 + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x1D552 + (cp - 'a');
        if (cp >= '0' && cp <= '9') return 0x1D7D8 + (cp - '0');
    } else if (style == "circled") {
        if (cp >= 'A' && cp <= 'Z') return 0x24B6 + (cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 0x24D0 + (cp - 'a');
        if (cp >= '1' && cp <= '9') return 0x2460 + (cp - '1');
        if (cp == '0') return 0x24EA;
    }
    return 0;
}

static std::string transform_segment(const std::string& seg, const std::string& style, int& step_idx) {
    if (style == "upside" || style == "mirror") {
        std::vector<std::string> pieces;
        size_t i = 0;
        while (i < seg.size()) {
            uint32_t cp = utf8_next(seg, i);
            const char* m = (style == "upside") ? map_upside(cp) : nullptr;
            if (m) pieces.emplace_back(m);
            else {
                std::string tmp;
                utf8_append(tmp, cp);
                pieces.push_back(std::move(tmp));
            }
        }
        std::string out;
        for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) out += *it;
        return out;
    }

    static const char* GLITCH_UP[]   = {"\xCC\x80", "\xCC\x82", "\xCC\x83", "\xCC\x84", "\xCC\x86", "\xCC\x8A", "\xCC\x8F"};
    static const char* GLITCH_DOWN[] = {"\xCC\x96", "\xCC\x97", "\xCC\x9E", "\xCC\xA3", "\xCC\xA4", "\xCC\xAC", "\xCC\xB0"};

    std::string out;
    out.reserve(seg.size() * 3);
    size_t i = 0;
    bool first_in_seg = true;
    while (i < seg.size()) {
        uint32_t cp = utf8_next(seg, i);

        if (style == "smallcaps") {
            const char* m = map_smallcaps(cp);
            if (m) out += m; else utf8_append(out, cp);
        } else if (style == "soft") {
            const char* m = map_soft(cp);
            if (m) out += m; else utf8_append(out, cp);
        } else if (style == "fancy") {
            const char* m = map_fancy(cp);
            if (m) out += m;
            else { uint32_t mc = map_math_style("script", cp); utf8_append(out, mc ? mc : cp); }
        } else if (style == "oldslav") {
            const char* m = map_oldslav(cp);
            if (m) out += m; else utf8_append(out, cp);
        } else if (style == "hearts") {
            if (!first_in_seg && !is_space_cp(cp)) out += "♡";
            utf8_append(out, cp);
            first_in_seg = is_space_cp(cp);
        } else if (style == "dots") {
            if (!first_in_seg && !is_space_cp(cp)) out += "·";
            utf8_append(out, cp);
            first_in_seg = is_space_cp(cp);
        } else if (style == "brackets") {
            if (!is_space_cp(cp)) { out += "『"; utf8_append(out, cp); out += "』"; }
            else utf8_append(out, cp);
        } else if (style == "box") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xE2\x83\x9E"; // U+20DE
        } else if (style == "rucirc") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xE2\x83\x9D"; // U+20DD
        } else if (style == "vapor") {
            if (cp >= 0x21 && cp <= 0x7E) {
                utf8_append(out, 0xFF00 + (cp - 0x20));
            } else if (cp == ' ') {
                out += "  ";
            } else {
                utf8_append(out, cp);
                if (cp != '\n' && cp != '\r') out.push_back(' ');
            }
        } else if (style == "strike") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\xB6"; // U+0336
        } else if (style == "slash") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\xB7"; // U+0337
        } else if (style == "underline") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\xB2"; // U+0332
        } else if (style == "double_ul") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\xB3"; // U+0333
        } else if (style == "overline") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\x85"; // U+0305
        } else if (style == "wave") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\x83"; // U+0303
        } else if (style == "umlaut") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) out += "\xCC\x88"; // U+0308
        } else if (style == "glitch") {
            utf8_append(out, cp);
            if (!is_space_cp(cp)) {
                out += GLITCH_UP[step_idx % 7];
                out += GLITCH_DOWN[(step_idx * 3) % 7];
                step_idx++;
            }
        } else if (style == "fence") {
            if (is_letter_cp(cp)) {
                utf8_append(out, (step_idx++ % 2 == 0) ? to_upper_cp(cp) : to_lower_cp(cp));
            } else {
                utf8_append(out, cp);
            }
        } else if (style == "leet") {
            const char* m = map_leet(cp);
            if (m) out += m; else utf8_append(out, cp);
        } else if (style == "super") {
            const char* m = map_super(cp);
            if (m) out += m; else utf8_append(out, cp);
        } else {
            uint32_t mc = map_math_style(style, cp);
            utf8_append(out, mc ? mc : cp);
        }
    }
    return out;
}

static bool is_preserved_token(const std::string& tok) {
    if (tok.empty()) return false;
    if (tok[0] == '@' || tok[0] == '#') return tok.size() > 1;
    std::string lo = to_lower_ascii(tok);
    if (lo.rfind("http://", 0) == 0 || lo.rfind("https://", 0) == 0 || lo.rfind("t.me/", 0) == 0) return true;
    return false;
}

static std::string apply_font(const std::string& text, const std::string& style, bool preserve_tokens = true) {
    int step_idx = 0;
    if (!preserve_tokens || style == "upside" || style == "mirror") {
        return transform_segment(text, style, step_idx);
    }
    std::string out;
    out.reserve(text.size() * 2);
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == ' ' || text[i] == '\n' || text[i] == '\r' || text[i] == '\t') {
            if (style == "vapor" && text[i] == ' ') out += "  ";
            else out.push_back(text[i]);
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n' && text[j] != '\r' && text[j] != '\t') ++j;
        std::string tok = text.substr(i, j - i);
        if (is_preserved_token(tok)) out += tok;
        else out += transform_segment(tok, style, step_idx);
        i = j;
    }
    return out;
}

// Преобразование с сохранением всех сущностей Telegram (теги tg://user?id=..., @mention, ссылки, премиум-эмодзи, код)
static std::string apply_font_with_entities(
    const std::string& text,
    const std::string& style,
    bool preserve_tokens,
    const std::vector<SavedEntity>& in_ents,
    std::vector<SavedEntity>& out_ents
) {
    out_ents.clear();
    if (in_ents.empty()) {
        return apply_font(text, style, preserve_tokens);
    }

    int total_u16 = utf16_len_of_str(text);
    // Помечаем UTF-16 позиции, которые НЕЛЬЗЯ перекрашивать (теги, ссылки, премиум-эмодзи, код)
    std::vector<uint8_t> protected_u16((size_t)total_u16 + 1, 0);
    for (const auto& e : in_ents) {
        if (e.type == KOTO_ENT_URL || e.type == KOTO_ENT_MENTION ||
            e.type == KOTO_ENT_CUSTOM_EMOJI || e.type == KOTO_ENT_CODE || e.type == KOTO_ENT_PRE) {
            int a = std::max(0, e.off);
            int b = std::min(total_u16, e.off + e.len);
            for (int k = a; k < b; ++k) protected_u16[k] = 1;
        }
    }

    std::vector<int> u16_map((size_t)total_u16 + 1, 0);
    std::string out;
    out.reserve(text.size() * 2);

    size_t byte_i = 0;
    int cur_old_u16 = 0;
    int cur_new_u16 = 0;

    while (byte_i < text.size()) {
        bool is_prot = (cur_old_u16 < total_u16) && (protected_u16[cur_old_u16] != 0);
        size_t chunk_byte_start = byte_i;
        int chunk_u16_start = cur_old_u16;

        while (byte_i < text.size()) {
            bool next_prot = (cur_old_u16 < total_u16) && (protected_u16[cur_old_u16] != 0);
            if (next_prot != is_prot) break;
            uint32_t cp = utf8_next(text, byte_i);
            cur_old_u16 += (cp >= 0x10000) ? 2 : 1;
        }

        std::string chunk = text.substr(chunk_byte_start, byte_i - chunk_byte_start);
        int chunk_old_len = cur_old_u16 - chunk_u16_start;

        if (is_prot) {
            for (int k = 0; k < chunk_old_len; ++k) {
                u16_map[chunk_u16_start + k] = cur_new_u16 + k;
            }
            out += chunk;
            cur_new_u16 += chunk_old_len;
        } else {
            std::string tr = apply_font(chunk, style, preserve_tokens);
            int tr_u16 = utf16_len_of_str(tr);
            for (int k = 0; k < chunk_old_len; ++k) {
                int mapped = cur_new_u16 + (chunk_old_len > 0 ? (k * tr_u16) / chunk_old_len : 0);
                u16_map[chunk_u16_start + k] = mapped;
            }
            out += tr;
            cur_new_u16 += tr_u16;
        }
    }
    u16_map[total_u16] = cur_new_u16;

    for (const auto& e : in_ents) {
        int a = std::clamp(e.off, 0, total_u16);
        int b = std::clamp(e.off + e.len, 0, total_u16);
        int na = u16_map[a];
        int nb = u16_map[b];
        if (nb > na) {
            SavedEntity ne = e;
            ne.off = na;
            ne.len = nb - na;
            out_ents.push_back(std::move(ne));
        }
    }
    return out;
}

static std::vector<SavedEntity> read_msg_entities(koto_ctx* ctx, const koto_api* api) {
    std::vector<SavedEntity> ents;
    if (!api || !api->msg_entity_count || !api->msg_entity) return ents;
    int n = api->msg_entity_count(ctx);
    for (int i = 0; i < n; ++i) {
        int type = 0, off = 0, len = 0;
        long long docid = 0;
        char url[1024] = {0};
        if (!api->msg_entity(ctx, i, &type, &off, &len, &docid, url, sizeof(url))) continue;
        if (type == KOTO_ENT_NONE || len <= 0) continue;
        ents.push_back(SavedEntity{type, off, len, docid, url});
    }
    return ents;
}

static std::vector<SavedEntity> read_reply_entities(koto_ctx* ctx, const koto_api* api) {
    std::vector<SavedEntity> ents;
    if (!api || !api->reply_entity_count || !api->reply_entity) return ents;
    int n = api->reply_entity_count(ctx);
    for (int i = 0; i < n; ++i) {
        int type = 0, off = 0, len = 0;
        long long docid = 0;
        char url[1024] = {0};
        if (!api->reply_entity(ctx, i, &type, &off, &len, &docid, url, sizeof(url))) continue;
        if (type == KOTO_ENT_NONE || len <= 0) continue;
        ents.push_back(SavedEntity{type, off, len, docid, url});
    }
    return ents;
}

static std::vector<SavedEntity> slice_entities_for_subtext(const std::string& full_msg, const std::string& sub, const std::vector<SavedEntity>& full_ents) {
    std::vector<SavedEntity> res;
    if (full_ents.empty() || sub.empty()) return res;
    size_t bpos = full_msg.find(sub);
    if (bpos == std::string::npos) return res;
    int start_u16 = utf16_len_of_str(full_msg.substr(0, bpos));
    int len_u16 = utf16_len_of_str(sub);
    int end_u16 = start_u16 + len_u16;
    for (const auto& e : full_ents) {
        int a = std::max(e.off, start_u16);
        int b = std::min(e.off + e.len, end_u16);
        if (b > a) {
            SavedEntity se = e;
            se.off = a - start_u16;
            se.len = b - a;
            res.push_back(std::move(se));
        }
    }
    return res;
}

// ── Сессии выбора (.fonts) и настройки ───────────────────────────────────────

struct PickerSession {
    std::string text;
    long long owner_id = 0;
    time_t created = 0;
};

static std::mutex g_mtx;
static int g_seq = 1;
static std::unordered_map<std::string, PickerSession> g_sessions;

static bool get_preserve_tokens(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->cfg_get) return true;
    char buf[32] = {0};
    if (api->cfg_get(ctx, "preserve_tokens", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::strcmp(buf, "0") != 0 && std::strcmp(buf, "false") != 0;
    }
    return true;
}

static std::string get_autofont(koto_ctx* ctx, const koto_api* api) {
    if (!api || !api->db_get) return "";
    char buf[64] = {0};
    if (api->db_get(ctx, "autofont_style", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::string(buf);
    }
    return "";
}

static void send_out(koto_ctx* ctx, const koto_api* api) {
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Построение интерактивных панелей (.fonts и .autofont) ────────────────────

static void render_picker_panel(koto_ctx* ctx, const koto_api* api,
                                const std::string& sid, const std::string& text, int page) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    int total_pages = (int)((NUM_FONTS + FONTS_PER_PAGE - 1) / FONTS_PER_PAGE);
    if (page < 0) page = 0;
    if (page >= total_pages) page = total_pages - 1;

    size_t start = (size_t)page * FONTS_PER_PAGE;
    size_t end = std::min(NUM_FONTS, start + FONTS_PER_PAGE);
    std::string preview_src = (text.size() > 42) ? (text.substr(0, 42) + "…") : text;
    bool preserve = get_preserve_tokens(ctx, api);

    api->c_reset(ctx);
    std::string hdr = (en ? "🔤 Choose a font style (" : "🔤 Выберите стиль шрифта (") +
                      std::to_string(page + 1) + "/" + std::to_string(total_pages) + "):\n\n";
    api->c_fmt(ctx, hdr.c_str(), KOTO_ENT_BOLD);

    for (size_t i = start; i < end; ++i) {
        std::string sample = apply_font(preview_src, FONTS[i].id, preserve);
        api->c_text(ctx, "• ");
        api->c_fmt(ctx, FONTS[i].id, KOTO_ENT_CODE);
        api->c_text(ctx, ": ");
        api->c_text(ctx, sample.c_str());
        api->c_text(ctx, "\n");
    }

    for (size_t i = start; i < end; ++i) {
        int new_row = ((i - start) % 2 == 0) ? 1 : 0;
        std::string label = en ? FONTS[i].title_en : FONTS[i].title_ru;
        std::string cb = "fnt:" + sid + ":" + FONTS[i].id;
        if (api->c_button_ex) {
            api->c_button_ex(ctx, label.c_str(), cb.c_str(), new_row, (i == 0) ? KOTO_BTN_PRIMARY : KOTO_BTN_DEFAULT, 0);
        } else {
            api->c_button(ctx, label.c_str(), cb.c_str(), new_row);
        }
    }

    // Навигация страниц + отмена
    if (total_pages > 1) {
        int prev_p = (page + total_pages - 1) % total_pages;
        int next_p = (page + 1) % total_pages;
        api->c_button(ctx, "◀️", ("fnp:" + sid + ":" + std::to_string(prev_p)).c_str(), 1);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 0, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 0);
        }
        api->c_button(ctx, "▶️", ("fnp:" + sid + ":" + std::to_string(next_p)).c_str(), 0);
    } else {
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 1, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 1);
        }
    }
}

static void render_autofont_panel(koto_ctx* ctx, const koto_api* api, int page) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    int total_pages = (int)((NUM_FONTS + FONTS_PER_PAGE - 1) / FONTS_PER_PAGE);
    if (page < 0) page = 0;
    if (page >= total_pages) page = total_pages - 1;

    std::string cur = get_autofont(ctx, api);
    size_t start = (size_t)page * FONTS_PER_PAGE;
    size_t end = std::min(NUM_FONTS, start + FONTS_PER_PAGE);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🔤 AutoFont Panel\n" : "🔤 Панель авто-шрифта\n", KOTO_ENT_BOLD);

    if (cur.empty()) {
        api->c_text(ctx, en ? "Status: 🔴 OFF\n" : "Статус: 🔴 ВЫКЛЮЧЕН\n");
    } else {
        std::string sample = apply_font(en ? "AutoFont active!" : "Авто-шрифт активен!", cur, false);
        api->c_text(ctx, en ? "Status: 🟢 ON (" : "Статус: 🟢 ВКЛЮЧЁН (");
        api->c_fmt(ctx, cur.c_str(), KOTO_ENT_CODE);
        api->c_text(ctx, ")\n");
        api->c_text(ctx, en ? "Preview: " : "Пример: ");
        api->c_text(ctx, sample.c_str());
        api->c_text(ctx, "\n");
    }

    std::string sub = (en ? "\nChoose style (" : "\nВыберите шрифт (") +
                      std::to_string(page + 1) + "/" + std::to_string(total_pages) + "):\n";
    api->c_text(ctx, sub.c_str());

    for (size_t i = start; i < end; ++i) {
        std::string sm = apply_font(en ? "Hello" : "Привет", FONTS[i].id, false);
        api->c_text(ctx, cur == FONTS[i].id ? "✅ " : "• ");
        api->c_fmt(ctx, FONTS[i].id, KOTO_ENT_CODE);
        api->c_text(ctx, " — ");
        api->c_text(ctx, sm.c_str());
        api->c_text(ctx, "\n");
    }

    for (size_t i = start; i < end; ++i) {
        int new_row = ((i - start) % 2 == 0) ? 1 : 0;
        bool active = (cur == FONTS[i].id);
        std::string label = (active ? "✅ " : "") + std::string(en ? FONTS[i].title_en : FONTS[i].title_ru);
        std::string cb = "fna:set:" + std::string(FONTS[i].id) + ":" + std::to_string(page);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, label.c_str(), cb.c_str(), new_row, active ? KOTO_BTN_SUCCESS : KOTO_BTN_DEFAULT, 0);
        } else {
            api->c_button(ctx, label.c_str(), cb.c_str(), new_row);
        }
    }

    int prev_p = (page + total_pages - 1) % total_pages;
    int next_p = (page + 1) % total_pages;
    api->c_button(ctx, "◀️", ("fna:pg:" + std::to_string(prev_p)).c_str(), 1);
    if (!cur.empty()) {
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "🔴 Turn Off" : "🔴 Выключить", ("fna:off:" + std::to_string(page)).c_str(), 0, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "🔴 Turn Off" : "🔴 Выключить", ("fna:off:" + std::to_string(page)).c_str(), 0);
        }
    } else {
        api->c_button(ctx, en ? "✖️ Close" : "✖️ Закрыть", "fna:close", 0);
    }
    api->c_button(ctx, "▶️", ("fna:pg:" + std::to_string(next_p)).c_str(), 0);
}

// ── Команда .font ────────────────────────────────────────────────────────────

static void cmd_font(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw ? trim_str(raw) : "";

    if (args.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🔤 Available fonts (30):\n\n" : "🔤 Доступные шрифты (30):\n\n", KOTO_ENT_BOLD);
        for (const auto& f : FONTS) {
            std::string sample = apply_font(en ? "Hello world" : (f.cyrillic_friendly ? "Привет мир" : "Hello world"), f.id, false);
            api->c_fmt(ctx, f.id, KOTO_ENT_CODE);
            api->c_text(ctx, " (");
            api->c_fmt(ctx, f.alias, KOTO_ENT_CODE);
            api->c_text(ctx, ") — ");
            api->c_text(ctx, sample.c_str());
            api->c_text(ctx, "\n");
        }
        api->c_text(ctx, en
            ? "\nUsage:\n• .font sc Hello world (or reply)\n• .fonts Hello world (buttons)\n• .autofont [sc | off] (interactive panel)"
            : "\nИспользование:\n• .font sc Привет мир (или реплаем)\n• .fonts Привет мир (выбор кнопками)\n• .autofont [sc | off] (панель с кнопками)");
        send_out(ctx, api);
        return;
    }

    size_t sp = args.find_first_of(" \t\r\n");
    std::string first_tok = (sp == std::string::npos) ? args : args.substr(0, sp);
    std::string rest = (sp == std::string::npos) ? "" : trim_str(args.substr(sp + 1));

    const FontDef* fd = find_font(first_tok);
    std::string text;
    if (fd) {
        text = rest;
    } else {
        fd = &FONTS[0];
        text = args;
    }

    bool from_reply = false;
    if (text.empty() && api->reply_text) {
        const char* rt = api->reply_text(ctx);
        if (rt && rt[0]) { text = rt; from_reply = true; }
    }

    if (text.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Provide text or reply to a message." : "❌ Укажите текст или ответьте на сообщение.");
        send_out(ctx, api);
        return;
    }

    bool preserve = get_preserve_tokens(ctx, api);
    std::vector<SavedEntity> in_ents;
    if (from_reply) {
        in_ents = read_reply_entities(ctx, api);
    } else if (api->msg_text && api->msg_text(ctx)) {
        in_ents = slice_entities_for_subtext(api->msg_text(ctx), text, read_msg_entities(ctx, api));
    }
    std::vector<SavedEntity> out_ents;
    std::string out = apply_font_with_entities(text, fd->id, preserve, in_ents, out_ents);
    api->c_reset(ctx);
    api->c_text(ctx, out.c_str());
    if (api->c_entity) {
        for (const auto& e : out_ents) {
            api->c_entity(ctx, e.type, e.off, e.len, e.docid, e.url.empty() ? nullptr : e.url.c_str());
        }
    }
    send_out(ctx, api);
}

// ── Команда .fonts ───────────────────────────────────────────────────────────

static void cmd_fonts(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string text = raw ? trim_str(raw) : "";
    if (text.empty() && api->reply_text) {
        const char* rt = api->reply_text(ctx);
        if (rt && rt[0]) text = rt;
    }
    if (text.empty()) {
        cmd_font(ctx, api);
        return;
    }

    std::string sid;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        time_t now = time(nullptr);
        for (auto it = g_sessions.begin(); it != g_sessions.end(); ) {
            if (now - it->second.created > 3600) it = g_sessions.erase(it);
            else ++it;
        }
        sid = "f" + std::to_string(++g_seq);
        g_sessions[sid] = PickerSession{text, api->sender_id ? api->sender_id(ctx) : 0, now};
    }

    render_picker_panel(ctx, api, sid, text, 0);
    send_out(ctx, api);
}

// ── Команда .autofont (с инлайн-панелью переключения!) ───────────────────────

static void cmd_autofont(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw ? to_lower_utf8(trim_str(raw)) : "";

    int target_page = 0;

    if (arg == "off" || arg == "выкл" || arg == "откл" || arg == "disable" || arg == "0" || arg == "none" || arg == "stop") {
        if (api->db_del) api->db_del(ctx, "autofont_style");
        else if (api->db_set) api->db_set(ctx, "autofont_style", "");
    } else if (!arg.empty()) {
        const FontDef* fd = find_font(arg);
        if (!fd) {
            api->c_reset(ctx);
            api->c_text(ctx, en ? "❌ Unknown font. See .font" : "❌ Неизвестный шрифт. Список: .font");
            send_out(ctx, api);
            return;
        }
        if (api->db_set) api->db_set(ctx, "autofont_style", fd->id);
        for (size_t i = 0; i < NUM_FONTS; ++i) {
            if (std::strcmp(FONTS[i].id, fd->id) == 0) {
                target_page = (int)(i / FONTS_PER_PAGE);
                break;
            }
        }
    } else {
        std::string cur = get_autofont(ctx, api);
        for (size_t i = 0; i < NUM_FONTS; ++i) {
            if (cur == FONTS[i].id) {
                target_page = (int)(i / FONTS_PER_PAGE);
                break;
            }
        }
    }

    render_autofont_panel(ctx, api, target_page);
    send_out(ctx, api);
}

// ── Callback инлайн-кнопок (.fonts и .autofont) ──────────────────────────────

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw) return;
    std::string data(raw);
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;
    long long sender = api->sender_id ? api->sender_id(ctx) : 0;

    // 1. Панель авто-шрифта: fna:set:<id>:<page> | fna:pg:<page> | fna:off:<page> | fna:close
    if (data.rfind("fna:", 0) == 0) {
        if (api->check_permission && !api->check_permission(ctx, KOTO_LEVEL_OWNER)) {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Owner only" : "Только для владельца", 1);
            return;
        }
        if (data == "fna:close") {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Closed" : "Закрыто", 0);
            if (api->delete_msg) api->delete_msg(ctx);
            return;
        }
        if (data.rfind("fna:pg:", 0) == 0) {
            int pg = std::atoi(data.c_str() + 7);
            if (api->cb_answer) api->cb_answer(ctx, "", 0);
            render_autofont_panel(ctx, api, pg);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }
        if (data.rfind("fna:off:", 0) == 0) {
            int pg = std::atoi(data.c_str() + 8);
            if (api->db_del) api->db_del(ctx, "autofont_style");
            else if (api->db_set) api->db_set(ctx, "autofont_style", "");
            if (api->cb_answer) api->cb_answer(ctx, en ? "AutoFont OFF" : "Авто-шрифт выключен", 0);
            render_autofont_panel(ctx, api, pg);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }
        if (data.rfind("fna:set:", 0) == 0) {
            std::string rest = data.substr(8);
            size_t colon = rest.find(':');
            std::string style = (colon == std::string::npos) ? rest : rest.substr(0, colon);
            int pg = (colon == std::string::npos) ? 0 : std::atoi(rest.c_str() + colon + 1);
            const FontDef* fd = find_font(style);
            if (!fd) return;
            if (api->db_set) api->db_set(ctx, "autofont_style", fd->id);
            std::string toast = (en ? "AutoFont: " : "Авто-шрифт: ") + std::string(en ? fd->title_en : fd->title_ru);
            if (api->cb_answer) api->cb_answer(ctx, toast.c_str(), 0);
            render_autofont_panel(ctx, api, pg);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }
        return;
    }

    // 2. Пагинация .fonts: fnp:<sid>:<page>
    if (data.rfind("fnp:", 0) == 0) {
        size_t p2 = data.find(':', 4);
        if (p2 == std::string::npos) return;
        std::string sid = data.substr(4, p2 - 4);
        int pg = std::atoi(data.c_str() + p2 + 1);
        std::string text;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            auto it = g_sessions.find(sid);
            if (it == g_sessions.end()) {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Session expired" : "Сессия устарела", 1);
                return;
            }
            if (it->second.owner_id != 0 && sender != 0 && sender != it->second.owner_id) {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Not your menu" : "Это не ваше меню", 1);
                return;
            }
            text = it->second.text;
        }
        if (api->cb_answer) api->cb_answer(ctx, "", 0);
        render_picker_panel(ctx, api, sid, text, pg);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // 3. Выбор стиля в .fonts: fnt:<sid>:<style|cancel>
    if (data.rfind("fnt:", 0) == 0) {
        size_t p2 = data.find(':', 4);
        if (p2 == std::string::npos) return;
        std::string sid = data.substr(4, p2 - 4);
        std::string style = data.substr(p2 + 1);

        std::string text;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            auto it = g_sessions.find(sid);
            if (it == g_sessions.end()) {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Session expired" : "Сессия устарела", 1);
                return;
            }
            if (it->second.owner_id != 0 && sender != 0 && sender != it->second.owner_id) {
                if (api->cb_answer) api->cb_answer(ctx, en ? "Not your menu" : "Это не ваше меню", 1);
                return;
            }
            text = it->second.text;
            g_sessions.erase(it);
        }

        if (style == "cancel") {
            if (api->cb_answer) api->cb_answer(ctx, en ? "Cancelled" : "Отменено", 0);
            if (api->delete_msg) api->delete_msg(ctx);
            return;
        }

        const FontDef* fd = find_font(style);
        if (!fd) return;
        bool preserve = get_preserve_tokens(ctx, api);
        std::string out = apply_font(text, fd->id, preserve);

        if (api->cb_answer) api->cb_answer(ctx, en ? "Applied!" : "Применено!", 0);
        api->c_reset(ctx);
        api->c_text(ctx, out.c_str());
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
    }
}

// ── Watcher для авто-шрифта исходящих сообщений ──────────────────────────────

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!api->is_outgoing || !api->is_outgoing(ctx)) return 0;
    std::string style = get_autofont(ctx, api);
    if (style.empty()) return 0;

    // Не трогаем пересланные сообщения, сообщения от инлайн-ботов, сервисные и уже отредактированные сообщения:
    // Telegram запрещает редактировать пересланные, из-за чего раньше c_edit делал фоллбэк-дубль в чат.
    if (api->host_call_json) {
        std::vector<char> buf(32768, 0);
        int n = api->host_call_json(ctx, "koto.msg_meta.v1", "{}", buf.data(), static_cast<int>(buf.size()) - 1);
        if (n > 0) {
            std::string meta(buf.data(), static_cast<size_t>(std::min<int>(n, static_cast<int>(buf.size()) - 1)));
            if (meta.find("\"fwd_from\"") != std::string::npos ||
                meta.find("\"via_bot_id\"") != std::string::npos ||
                meta.find("\"is_service\":true") != std::string::npos ||
                meta.find("\"is_edit\":true") != std::string::npos ||
                meta.find("\"has_rich_message\":true") != std::string::npos) {
                return 0;
            }
        }
    }

    const char* raw = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw || !raw[0]) return 0;
    std::string text(raw);
    if (text[0] == '.' || text[0] == '/' || text[0] == '!') return 0;

    bool preserve = get_preserve_tokens(ctx, api);
    auto in_ents = read_msg_entities(ctx, api);
    std::vector<SavedEntity> out_ents;
    std::string transformed = apply_font_with_entities(text, style, preserve, in_ents, out_ents);
    if (transformed == text) return 0;

    api->c_reset(ctx);
    api->c_text(ctx, transformed.c_str());
    if (api->c_entity) {
        for (const auto& e : out_ents) {
            api->c_entity(ctx, e.type, e.off, e.len, e.docid, e.url.empty() ? nullptr : e.url.c_str());
        }
    }
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    return 1;
}

// ── Регистрация модуля ──────────────────────────────────────────────────────

static const koto_setting_field SETTINGS[] = {
    {
        "preserve_tokens",
        "[ru] Не изменять #хештеги, @юзернеймы и ссылки [en] Preserve #hashtags, @usernames, and links",
        KOTO_FIELD_BOOL,
        "1",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {"font",     &cmd_font,     KOTO_LEVEL_TRUSTED, "[ru] Применить шрифт к тексту (или показать список 30 шрифтов) [en] Apply a font style to text (or list 30 fonts)", "[style] [text]"},
    {"fonts",    &cmd_fonts,    KOTO_LEVEL_TRUSTED, "[ru] Интерактивный выбор шрифта кнопками с пагинацией [en] Interactive paginated font style picker", "[text]"},
    {"autofont", &cmd_autofont, KOTO_LEVEL_OWNER,   "[ru] Панель авто-шрифта с инлайн-кнопками переключения и выключения [en] Auto-font panel with inline buttons to switch or disable", "[style | off]"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] 30 Unicode-шрифтов (22 для русского: Small Caps, старославянский, мягкий, сердечки, рамки, квадраты, кружки, глюк и др.), выбор кнопками и интерактивный .autofont. [en] 30 Unicode text fonts (22 Cyrillic-friendly), inline picker & interactive .autofont panel.",
    MODULE_VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    &on_watch,
    KOTO_WATCH_OUTGOING,
    &on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/fonts.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
