// fonts.cpp — Модуль красивых Unicode-шрифтов для Kotogram / KoteLoader (C++ ABI 3).
// • 16 стилей (включая кириллический Small Caps «здᴩᴀʙᴄᴛʙуй», зачёркнутый, подчёркнутый, разрядка, заборчик, готика, рукописный, моно, кружки и др.)
// • .font <стиль> <текст> (или реплаем) — мгновенное преобразование текста
// • .fonts <текст> (или реплаем) — интерактивный предпросмотр и выбор шрифта инлайн-кнопками
// • .autofont <стиль | off> — авто-шрифт для всех новых исходящих сообщений (не ломает #хештеги, @юзернеймы, ссылки и команды)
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
constexpr const char* MODULE_VERSION = "1.0.0";

// ── UTF-8 утилиты ────────────────────────────────────────────────────────────

static uint32_t utf8_next(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        ++i;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        i += 2;
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        uint32_t cp = ((c & 0x0F) << 12) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        i += 3;
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        uint32_t cp = ((c & 0x07) << 18) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                      ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        i += 4;
        return cp;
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
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x20; // А-Я -> а-я
    if (cp == 0x0401) return 0x0451;                    // Ё -> ё
    return cp;
}

static uint32_t to_upper_cp(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0x0430 && cp <= 0x044F) return cp - 0x20; // а-я -> А-Я
    if (cp == 0x0451) return 0x0401;                    // ё -> Ё
    return cp;
}

static bool is_letter_cp(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 0x0410 && cp <= 0x044F) || cp == 0x0401 || cp == 0x0451;
}

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ── Определения шрифтов ──────────────────────────────────────────────────────

struct FontDef {
    const char* id;
    const char* alias;
    const char* title_ru;
    const char* title_en;
    bool cyrillic_friendly;
};

static const FontDef FONTS[] = {
    {"smallcaps", "sc",   "Капитель (Small Caps)", "Small Caps",      true},
    {"fancy",     "slav", "Декоративный",          "Cyrillic Fancy",  true},
    {"vapor",     "wide", "Разрядка (Aesthetic)",  "Aesthetic Wide",  true},
    {"strike",    "st",   "Зачёркнутый",           "Strikethrough",   true},
    {"underline", "ul",   "Подчёркнутый",          "Underline",       true},
    {"fence",     "alt",  "Заборчик",              "Alternating",     true},
    {"upside",    "flip", "Перевёрнутый",          "Upside Down",     true},
    {"leet",      "1337", "Литспик (1337)",        "Leetspeak",       true},
    {"bold",      "b",    "Жирный (Lat)",          "Bold (Lat)",      false},
    {"italic",    "i",    "Курсив (Lat)",          "Italic (Lat)",    false},
    {"script",    "cur",  "Рукописный (Lat)",      "Script (Lat)",    false},
    {"fraktur",   "goth", "Готика (Lat)",          "Fraktur (Lat)",   false},
    {"mono",      "code", "Моноширинный (Lat)",    "Monospace (Lat)", false},
    {"double",    "bb",   "Двойной (Lat)",         "Double-Struck",   false},
    {"circled",   "circ", "В кружках (Lat)",       "Circled (Lat)",   false},
    {"super",     "sup",  "Надстрочный (Lat)",     "Superscript",     false},
};

static constexpr size_t NUM_FONTS = sizeof(FONTS) / sizeof(FONTS[0]);

static const FontDef* find_font(const std::string& query) {
    std::string q = to_lower_ascii(trim_str(query));
    if (q.empty()) return nullptr;
    for (const auto& f : FONTS) {
        if (q == f.id || q == f.alias) return &f;
    }
    // Русские алиасы
    if (q == "капитель" || q == "маленький" || q == "мелкий") return &FONTS[0];
    if (q == "декор" || q == "красивый" || q == "славянский") return &FONTS[1];
    if (q == "разрядка" || q == "широкий" || q == "эстетик") return &FONTS[2];
    if (q == "зачеркнутый" || q == "зачёркнутый") return &FONTS[3];
    if (q == "подчеркнутый" || q == "подчёркнутый") return &FONTS[4];
    if (q == "забор" || q == "заборчик") return &FONTS[5];
    if (q == "перевернутый" || q == "перевёрнутый") return &FONTS[6];
    if (q == "лит" || q == "литспик") return &FONTS[7];
    if (q == "жирный") return &FONTS[8];
    if (q == "курсив") return &FONTS[9];
    if (q == "рукописный" || q == "пропись") return &FONTS[10];
    if (q == "готика") return &FONTS[11];
    if (q == "моно") return &FONTS[12];
    if (q == "двойной") return &FONTS[13];
    if (q == "кружки" || q == "кружочки") return &FONTS[14];
    if (q == "верхний" || q == "надстрочный") return &FONTS[15];
    return nullptr;
}

// ── Преобразование одиночных кодовых точек ───────────────────────────────────

static const char* map_smallcaps(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    // Кириллица — точно как в примере: здᴩᴀʙᴄᴛʙуй. ᴛы ʙ бᴇзоᴨᴀᴄноʍ ʍᴇᴄᴛᴇ.
    switch (lo) {
        case 0x0430: return "ᴀ"; // а
        case 0x0432: return "ʙ"; // в
        case 0x0433: return "ᴦ"; // г
        case 0x0435: return "ᴇ"; // е
        case 0x043A: return "ᴋ"; // к
        case 0x043B: return "ᴧ"; // л
        case 0x043C: return "ʍ"; // м
        case 0x043F: return "ᴨ"; // п
        case 0x0440: return "ᴩ"; // р
        case 0x0441: return "ᴄ"; // с
        case 0x0442: return "ᴛ"; // т
        case 0x0448: return "ɯ"; // ш
        case 0x044D: return "϶"; // э
        // Остальная кириллица приводится к строчным, чтобы ровно сидеть в линии капители
        case 0x0431: return "б";
        case 0x0434: return "д";
        case 0x0451: return "ё";
        case 0x0436: return "ж";
        case 0x0437: return "з";
        case 0x0438: return "и";
        case 0x0439: return "й";
        case 0x043D: return "н";
        case 0x043E: return "о";
        case 0x0443: return "у";
        case 0x0444: return "ф";
        case 0x0445: return "х";
        case 0x0446: return "ц";
        case 0x0447: return "ч";
        case 0x0449: return "щ";
        case 0x044A: return "ъ";
        case 0x044B: return "ы";
        case 0x044C: return "ь";
        case 0x044E: return "ю";
        case 0x044F: return "я";
        // Латиница Small Caps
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

static const char* map_fancy(uint32_t cp) {
    uint32_t lo = to_lower_cp(cp);
    switch (lo) {
        case 0x0430: return "α"; // а
        case 0x0431: return "ҕ"; // б
        case 0x0432: return "ʙ"; // в
        case 0x0433: return "ґ"; // г
        case 0x0434: return "д"; // д
        case 0x0435: return "є"; // е
        case 0x0451: return "ё"; // ё
        case 0x0436: return "ж"; // ж
        case 0x0437: return "з"; // з
        case 0x0438: return "и"; // и
        case 0x0439: return "й"; // й
        case 0x043A: return "ӄ"; // к
        case 0x043B: return "ᴧ"; // л
        case 0x043C: return "ʍ"; // м
        case 0x043D: return "ң"; // н
        case 0x043E: return "σ"; // о
        case 0x043F: return "ᴨ"; // п
        case 0x0440: return "ҏ"; // р
        case 0x0441: return "ҫ"; // с
        case 0x0442: return "ҭ"; // т
        case 0x0443: return "ү"; // у
        case 0x0444: return "ɸ"; // ф
        case 0x0445: return "ҳ"; // х
        case 0x0446: return "ц"; // ц
        case 0x0447: return "ҷ"; // ч
        case 0x0448: return "ɯ"; // ш
        case 0x0449: return "щ"; // щ
        case 0x044D: return "϶"; // э
        case 0x044E: return "ю"; // ю
        case 0x044F: return "я"; // я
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

static std::string transform_segment(const std::string& seg, const std::string& style, int& fence_idx) {
    if (style == "upside") {
        std::vector<std::string> pieces;
        size_t i = 0;
        while (i < seg.size()) {
            uint32_t cp = utf8_next(seg, i);
            const char* m = map_upside(cp);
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

    std::string out;
    out.reserve(seg.size() * 2);
    size_t i = 0;
    while (i < seg.size()) {
        uint32_t cp = utf8_next(seg, i);

        if (style == "smallcaps") {
            const char* m = map_smallcaps(cp);
            if (m) out += m;
            else utf8_append(out, cp);
        } else if (style == "fancy") {
            const char* m = map_fancy(cp);
            if (m) out += m;
            else {
                uint32_t mc = map_math_style("script", cp);
                utf8_append(out, mc ? mc : cp);
            }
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
            if (cp != ' ' && cp != '\n' && cp != '\r' && cp != '\t') out += "\xCC\xB6"; // U+0336
        } else if (style == "underline") {
            utf8_append(out, cp);
            if (cp != ' ' && cp != '\n' && cp != '\r' && cp != '\t') out += "\xCC\xB2"; // U+0332
        } else if (style == "fence") {
            if (is_letter_cp(cp)) {
                utf8_append(out, (fence_idx++ % 2 == 0) ? to_upper_cp(cp) : to_lower_cp(cp));
            } else {
                utf8_append(out, cp);
            }
        } else if (style == "leet") {
            const char* m = map_leet(cp);
            if (m) out += m;
            else utf8_append(out, cp);
        } else if (style == "super") {
            const char* m = map_super(cp);
            if (m) out += m;
            else utf8_append(out, cp);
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
    int fence_idx = 0;
    if (!preserve_tokens || style == "upside") {
        return transform_segment(text, style, fence_idx);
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
        if (is_preserved_token(tok)) {
            out += tok;
        } else {
            out += transform_segment(tok, style, fence_idx);
        }
        i = j;
    }
    return out;
}

// ── Хранение сессий интерактивного выбора (.fonts) ──────────────────────────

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

// ── Команда .font ────────────────────────────────────────────────────────────

static void cmd_font(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string args = raw ? trim_str(raw) : "";

    if (args.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "🔤 Available fonts:\n\n" : "🔤 Доступные шрифты:\n\n", KOTO_ENT_BOLD);
        for (const auto& f : FONTS) {
            std::string sample = apply_font(en ? "Hello world" : "Привет мир", f.id, false);
            api->c_fmt(ctx, f.id, KOTO_ENT_CODE);
            api->c_text(ctx, " (");
            api->c_fmt(ctx, f.alias, KOTO_ENT_CODE);
            api->c_text(ctx, ") — ");
            api->c_text(ctx, sample.c_str());
            api->c_text(ctx, "\n");
        }
        api->c_text(ctx, en
            ? "\nUsage:\n• .font sc Hello world (or reply)\n• .fonts Hello world (interactive picker)\n• .autofont sc | off"
            : "\nИспользование:\n• .font sc Привет мир (или реплаем)\n• .fonts Привет мир (выбор кнопками)\n• .autofont sc | off");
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
        // Если стиль не указан — по умолчанию smallcaps (самый востребованный!)
        fd = &FONTS[0];
        text = args;
    }

    if (text.empty() && api->reply_text) {
        const char* rt = api->reply_text(ctx);
        if (rt && rt[0]) text = rt;
    }

    if (text.empty()) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Provide text or reply to a message." : "❌ Укажите текст или ответьте на сообщение.");
        send_out(ctx, api);
        return;
    }

    bool preserve = get_preserve_tokens(ctx, api);
    std::string out = apply_font(text, fd->id, preserve);
    api->c_reset(ctx);
    api->c_text(ctx, out.c_str());
    send_out(ctx, api);
}

// ── Команда .fonts (интерактивный выбор шрифта кнопками) ─────────────────────

static void cmd_fonts(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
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
        // Очистка старых сессий (>1 час)
        time_t now = time(nullptr);
        for (auto it = g_sessions.begin(); it != g_sessions.end(); ) {
            if (now - it->second.created > 3600) it = g_sessions.erase(it);
            else ++it;
        }
        sid = "f" + std::to_string(++g_seq);
        g_sessions[sid] = PickerSession{text, api->sender_id ? api->sender_id(ctx) : 0, now};
    }

    std::string preview_src = (text.size() > 48) ? (text.substr(0, 48) + "…") : text;
    bool preserve = get_preserve_tokens(ctx, api);

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "🔤 Choose a font style:\n\n" : "🔤 Выберите стиль шрифта:\n\n", KOTO_ENT_BOLD);
    for (size_t i = 0; i < 8 && i < NUM_FONTS; ++i) {
        std::string sample = apply_font(preview_src, FONTS[i].id, preserve);
        api->c_text(ctx, "• ");
        api->c_fmt(ctx, FONTS[i].id, KOTO_ENT_CODE);
        api->c_text(ctx, ": ");
        api->c_text(ctx, sample.c_str());
        api->c_text(ctx, "\n");
    }

    for (size_t i = 0; i < NUM_FONTS; ++i) {
        int new_row = (i % 2 == 0) ? 1 : 0;
        std::string label = en ? FONTS[i].title_en : FONTS[i].title_ru;
        std::string cb = "fnt:" + sid + ":" + FONTS[i].id;
        if (api->c_button_ex) {
            int color = (i == 0) ? KOTO_BTN_PRIMARY : KOTO_BTN_DEFAULT;
            api->c_button_ex(ctx, label.c_str(), cb.c_str(), new_row, color, 0);
        } else {
            api->c_button(ctx, label.c_str(), cb.c_str(), new_row);
        }
    }
    if (api->c_button_ex) {
        api->c_button_ex(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 1, KOTO_BTN_DANGER, 0);
    } else {
        api->c_button(ctx, en ? "❌ Cancel" : "❌ Отмена", ("fnt:" + sid + ":cancel").c_str(), 1);
    }

    send_out(ctx, api);
}

// ── Команда .autofont ────────────────────────────────────────────────────────

static void cmd_autofont(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    const char* raw = api->cmd_args ? api->cmd_args(ctx) : nullptr;
    std::string arg = raw ? to_lower_ascii(trim_str(raw)) : "";

    if (arg.empty()) {
        std::string cur = get_autofont(ctx, api);
        api->c_reset(ctx);
        if (cur.empty()) {
            api->c_text(ctx, en ? "🔤 AutoFont is OFF.\nEnable: .autofont sc" : "🔤 Авто-шрифт ВЫКЛЮЧЕН.\nВключить: .autofont sc");
        } else {
            api->c_text(ctx, en ? "🔤 AutoFont is ON: " : "🔤 Авто-шрифт ВКЛЮЧЁН: ");
            api->c_fmt(ctx, cur.c_str(), KOTO_ENT_CODE);
            api->c_text(ctx, en ? "\nDisable: .autofont off" : "\nВыключить: .autofont off");
        }
        send_out(ctx, api);
        return;
    }

    if (arg == "off" || arg == "выкл" || arg == "0" || arg == "none" || arg == "stop") {
        if (api->db_del) api->db_del(ctx, "autofont_style");
        else if (api->db_set) api->db_set(ctx, "autofont_style", "");
        api->c_reset(ctx);
        api->c_text(ctx, en ? "✅ AutoFont disabled." : "✅ Авто-шрифт отключён.");
        send_out(ctx, api);
        return;
    }

    const FontDef* fd = find_font(arg);
    if (!fd) {
        api->c_reset(ctx);
        api->c_text(ctx, en ? "❌ Unknown font. See .font" : "❌ Неизвестный шрифт. Список: .font");
        send_out(ctx, api);
        return;
    }

    if (api->db_set) api->db_set(ctx, "autofont_style", fd->id);
    std::string preview = apply_font(en ? "AutoFont enabled!" : "Авто-шрифт включён!", fd->id, false);
    api->c_reset(ctx);
    api->c_text(ctx, "✅ ");
    api->c_text(ctx, preview.c_str());
    api->c_text(ctx, " (");
    api->c_fmt(ctx, fd->id, KOTO_ENT_CODE);
    api->c_text(ctx, ")");
    send_out(ctx, api);
}

// ── Callback инлайн-кнопок (.fonts) ──────────────────────────────────────────

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw || std::strncmp(raw, "fnt:", 4) != 0) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    std::string data(raw);
    size_t p1 = 4;
    size_t p2 = data.find(':', p1);
    if (p2 == std::string::npos) return;
    std::string sid = data.substr(p1, p2 - p1);
    std::string style = data.substr(p2 + 1);

    long long sender = api->sender_id ? api->sender_id(ctx) : 0;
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

    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;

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

// ── Watcher для авто-шрифта исходящих сообщений ──────────────────────────────

static int on_watch(koto_ctx* ctx, const koto_api* api) {
    if (!api->is_outgoing || !api->is_outgoing(ctx)) return 0;
    std::string style = get_autofont(ctx, api);
    if (style.empty()) return 0;

    const char* raw = api->msg_text ? api->msg_text(ctx) : nullptr;
    if (!raw || !raw[0]) return 0;
    std::string text(raw);

    // Не трогаем команды (начинающиеся с ., /, !)
    if (text[0] == '.' || text[0] == '/' || text[0] == '!') return 0;

    bool preserve = get_preserve_tokens(ctx, api);
    std::string transformed = apply_font(text, style, preserve);
    if (transformed == text) return 0;

    api->c_reset(ctx);
    api->c_text(ctx, transformed.c_str());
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
    {"font",     &cmd_font,     KOTO_LEVEL_TRUSTED, "[ru] Применить шрифт к тексту (или показать список шрифтов) [en] Apply a font style to text (or list fonts)", "[style] [text]"},
    {"fonts",    &cmd_fonts,    KOTO_LEVEL_TRUSTED, "[ru] Интерактивный выбор шрифта кнопками [en] Interactive font style picker with buttons", "[text]"},
    {"autofont", &cmd_autofont, KOTO_LEVEL_OWNER,   "[ru] Включить/выключить авто-шрифт для всех новых сообщений [en] Enable/disable auto-font for all outgoing messages", "<style | off>"},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Unicode-шрифты для текста (Small Caps «здᴩᴀʙᴄᴛʙуй», декор, разрядка, зачёркнутый и др.), выбор кнопками и авто-шрифт. [en] Unicode text fonts (Small Caps, fancy, aesthetic, strikethrough, etc.), inline picker & auto-font.",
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
