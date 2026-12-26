// fake_osint.cpp
// Порт Hikka-модуля FakeOSINTUltimate (@hid000) для KoteLoader (C++20 ABI 3).
// Команды:
//   .osint   (reply) — максимальный шуточный текстовый OSINT-пробив (6 блоков)
//   .doxcard (reply) — генерация PNG-карточки досье 1200x750 с аватаркой и штампом
//
// Локализация: 100% RU / EN.

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"
#include "font8x8.hpp"
#include "module_abi.h"
#include "koto_utils.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include <zlib.h>

static std::mt19937_64& rng() {
    static thread_local std::mt19937_64 r{
        static_cast<uint64_t>(std::time(nullptr)) ^ 0x9E3779B97F4A7C15ULL ^ reinterpret_cast<uintptr_t>(&r)
    };
    return r;
}

static int rand_int(int lo, int hi) {
    std::uniform_int_distribution<int> d(lo, hi);
    return d(rng());
}

static long long rand_ll(long long lo, long long hi) {
    std::uniform_int_distribution<long long> d(lo, hi);
    return d(rng());
}

template <size_t N>
static const char* pick(const char* (&arr)[N]) {
    return arr[rand_int(0, (int)N - 1)];
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string to_upper_ascii(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}

static std::string cfg_str(koto_ctx* ctx, const koto_api* api, const char* key, const char* def) {
    if (api && api->cfg_get) {
        char buf[512] = {0};
        int n = api->cfg_get(ctx, key, buf, sizeof(buf) - 1);
        if (n > 0) { buf[n] = '\0'; return trim(buf); }
    }
    return def ? def : "";
}

static void send_reply_or_edit(koto_ctx* ctx, const koto_api* api, int flags = KOTO_NO_LINK_PREVIEW) {
    if (api->is_outgoing && api->is_outgoing(ctx)) api->c_edit(ctx, flags);
    else if (api->c_reply) api->c_reply(ctx, flags);
    else api->c_edit(ctx, flags);
}

// ── Данные для генератора фейкового досье ────────────────────────────────────
static const char* RU_FIRST_M[] = {
    "Александр","Дмитрий","Максим","Артём","Никита","Иван","Кирилл","Егор","Илья","Андрей","Сергей","Алексей","Владислав","Роман","Даниил"
};
static const char* RU_LAST_M[] = {
    "Иванов","Смирнов","Кузнецов","Попов","Васильев","Петров","Соколов","Михайлов","Новиков","Фёдоров","Морозов","Волков","Алексеев","Лебедев","Семёнов"
};
static const char* RU_MID_M[] = {
    "Александрович","Дмитриевич","Сергеевич","Андреевич","Алексеевич","Максимович","Иванович","Николаевич","Владимирович","Павлович"
};
static const char* EN_NAMES[] = {
    "Alex Mercer","Ethan Brooks","Liam Carter","Noah Jenkins","Mason Reed","Lucas Bennett","Owen Hayes","Caleb Foster","Henry Ross","Jack Morgan"
};
static const char* RU_CITIES[] = {
    "Москва","Санкт-Петербург","Казань","Екатеринбург","Новосибирск","Нижний Новгород","Краснодар","Самара","Ростов-на-Дону","Воронеж"
};
static const char* EN_CITIES[] = {
    "Moscow","Saint Petersburg","Kazan","Yekaterinburg","Novosibirsk","Krasnodar","Samara","Voronezh","Sochi","Kaliningrad"
};
static const char* RU_STREETS[] = {
    "ул. Ленина","пр. Мира","ул. Советская","ул. Пушкина","ул. Гагарина","ул. Кирова","ул. Садовая","ул. Молодёжная","ул. Победы"
};
static const char* EN_STREETS[] = {
    "Lenina St","Mira Ave","Sovetskaya St","Pushkina St","Gagarina St","Kirova St","Sadovaya St","Pobedy Ave"
};
static const char* EN_JOBS[] = {
    "Senior Meme Analyst","Night Shift Courier","Junior Excel Wizard","Cloud Architect","Crypto Enthusiast","Professional Procrastinator","System Administrator","Delivery Tester"
};
static const char* CARS[] = { "ваз 2107", "hyundai solaris", "kia rio", "lada priora", "skoda octavia", "volkswagen polo" };
static const char* CARS_EN[] = { "VAZ 2107", "Hyundai Solaris", "Kia Rio", "Lada Priora", "Skoda Octavia", "VW Polo" };
static const char* CAR_LETTERS_RU[] = { "а","в","е","к","м","н","о","р","с","т","у","х" };
static const char* CAR_LETTERS_EN[] = { "A","B","E","K","M","H","O","P","C","T","Y","X" };
static const char* OPS_RU[] = { "мтс", "билайн", "мегафон", "теле2" };
static const char* OPS_EN[] = { "MTS", "Beeline", "MegaFon", "Tele2" };
static const char* ISPS_RU[] = { "ростелеком", "дом.ру", "мгтс", "билайн" };
static const char* ISPS_EN[] = { "Rostelecom", "Dom.ru", "MGTS", "Beeline" };
static const char* DEVICES[] = { "xiaomi redmi note 10", "iphone 11", "samsung galaxy a52", "poco x5 pro", "iphone 13" };

static const char* ROFL_1_RU[] = {
    "заказывал лапшу в 03:40 ночи и плакал над чеком",
    "проиграл депозит в казино на три рубля и оформил кредит на автомойку",
    "пытался зайти в админку через 12345 и получил бан по железу",
    "купил курс успешного успеха у бота в комментариях",
    "три часа спорил с автоответчиком банка",
    "перепутал рабочий чат с перепиской про анализы",
    "скачал читы на калькулятор и словил трояна",
    "сохранил пароль от почты в заметках под именем мама_не_трогай",
    "застрял на кассе самообслуживания с пятью пакетами",
    "попытался оплатить проездной картинкой qr-кода",
    "выиграл спор сам с собой в голосовых",
    "сделал репост фейкового розыгрыша айфона 3gs"
};
static const char* ROFL_2_RU[] = {
    "состоит в 14 закрытых чатах любителей паинта",
    "топ-1 по проигранным дуэлям со стикерами",
    "забанен в боте прогнозов погоды за агрессию",
    "помечен как ненадёжный даже в спам-фильтре",
    "регулярно гуглит как поменять имя в паспорте за 5 минут",
    "в чёрном списке у курьеров местного района",
    "оставил отзыв одной звездой на воздух",
    "пытался задонатить в роблокс бонусами спасибо",
    "имеет почётный статус главный терпила треда",
    "взял рассрочку на шаурму до следующего десятилетия",
    "забыл пароль от аккаунта с нулём часов",
    "просил у бота скидку на бесплатные стикеры"
};
static const char* ROFL_3_RU[] = {
    "задержка ответа на рофлы: 48 часов",
    "уровень самооценки: отрицательный баланс",
    "индекс кринжа: критический",
    "репутация в чате: ниже плинтуса",
    "вероятность слиться с созвона: 99.4%",
    "статус подписки на удачу: истекла",
    "рейтинг доверия у мамы: на проверке",
    "активность в спорах: 100% капс, 0% аргументов",
    "количество выигранных капч: с трудом одна",
    "архив голосовых: 400 минут тяжёлого дыхания"
};

static const char* ROFL_1_EN[] = {
    "ordered noodles at 03:40 AM and cried over the receipt",
    "tried logging into admin panel with 12345 and got HWID banned",
    "bought a 'get rich quick' course from a spam comment bot",
    "argued with a bank voice assistant for three hours",
    "downloaded cheats for Windows Calculator",
    "tried paying for subway with a screenshot of a QR code"
};
static const char* ROFL_2_EN[] = {
    "member of 14 private MS Paint enthusiast chats",
    "top-1 in lost sticker duels",
    "banned from a weather bot for aggression",
    "left a 1-star review on tap water",
    "asked a bot for a discount on free stickers"
};
static const char* ROFL_3_EN[] = {
    "joke response latency: 48 hours",
    "cringe index: critical",
    "chance to skip a voice call: 99.4%",
    "luck subscription status: expired",
    "captchas passed: barely one"
};

static std::string fake_phone() {
    char b[64];
    std::snprintf(b, sizeof(b), "+7 (9%02d) %03d-%02d-%02d",
                  rand_int(10, 99), rand_int(100, 999), rand_int(10, 99), rand_int(10, 99));
    return b;
}

static std::string fake_ipv4() {
    char b[32];
    std::snprintf(b, sizeof(b), "%d.%d.%d.%d",
                  rand_int(31, 213), rand_int(1, 254), rand_int(1, 254), rand_int(2, 253));
    return b;
}

static std::string fake_pass(int len = 10) {
    static const char* chars = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789!@#$";
    int n = (int)std::strlen(chars);
    std::string out;
    out.reserve(len);
    for (int i = 0; i < len; ++i) out.push_back(chars[rand_int(0, n - 1)]);
    return out;
}

struct TargetInfo {
    long long uid = 0;
    std::string first_name = "unknown";
    std::string username;
    bool premium = false;
};

static bool get_target(koto_ctx* ctx, const koto_api* api, TargetInfo& out) {
    long long ruid = api->reply_sender_id ? api->reply_sender_id(ctx) : 0;
    if (ruid == 0) return false;
    out.uid = ruid;

    char buf[256] = {0};
    if (api->user_first_name && api->user_first_name(ctx, ruid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        out.first_name = buf;
    } else if (api->user_name && api->user_name(ctx, ruid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        out.first_name = buf;
    }
    buf[0] = '\0';
    if (api->user_username && api->user_username(ctx, ruid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        out.username = buf;
    }
    if (api->user_full_json) {
        std::vector<char> jbuf(16384, 0);
        int jn = api->user_full_json(ctx, ruid, jbuf.data(), (int)jbuf.size() - 1);
        if (jn > 0) {
            auto j = nlohmann::json::parse(jbuf.data(), nullptr, false);
            if (j.is_object()) {
                out.premium = j.value("premium", false);
                if (out.username.empty() && j.contains("username") && j["username"].is_string()) {
                    out.username = j["username"].get<std::string>();
                }
            }
        }
    }
    return true;
}

// ── .osint (текстовое досье из 6 цитат-блоков) ───────────────────────────────
static void cmd_osint(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    TargetInfo t;
    if (!get_target(ctx, api, t)) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Reply to a user's message!" : "❌ Ответьте на сообщение пользователя!", KOTO_ENT_BOLD);
        send_reply_or_edit(ctx, api);
        return;
    }

    char passport[48], snils[48], inn[32], vin[32], mac[32], bday[32], car[64];
    std::snprintf(passport, sizeof(passport), "%02d%02d №%06d", rand_int(10, 99), rand_int(10, 99), rand_int(100000, 999999));
    std::snprintf(snils, sizeof(snils), "%03d-%03d-%03d %02d", rand_int(100, 999), rand_int(100, 999), rand_int(100, 999), rand_int(10, 99));
    std::snprintf(inn, sizeof(inn), "%lld", rand_ll(770000000000LL, 779999999999LL));
    std::snprintf(vin, sizeof(vin), "XTA%lld", rand_ll(10000000000LL, 99999999999LL));
    std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                  rand_int(0, 255), rand_int(0, 255), rand_int(0, 255), rand_int(0, 255), rand_int(0, 255), rand_int(0, 255));
    std::snprintf(bday, sizeof(bday), "%02d.%02d.%04d", rand_int(1, 28), rand_int(1, 12), rand_int(1982, 2008));
    if (en) {
        std::snprintf(car, sizeof(car), "%s%03d%s%s %d RUS",
                      pick(CAR_LETTERS_EN), rand_int(100, 999), pick(CAR_LETTERS_EN), pick(CAR_LETTERS_EN), rand_int(11, 199));
    } else {
        std::snprintf(car, sizeof(car), "%s%03d%s%s %d rus",
                      pick(CAR_LETTERS_RU), rand_int(100, 999), pick(CAR_LETTERS_RU), pick(CAR_LETTERS_RU), rand_int(11, 199));
    }

    std::string full_name = en
        ? std::string(pick(EN_NAMES))
        : (std::string(pick(RU_LAST_M)) + " " + pick(RU_FIRST_M) + " " + pick(RU_MID_M));
    std::string addr = en
        ? (std::string(pick(EN_CITIES)) + ", " + pick(EN_STREETS) + ", " + std::to_string(rand_int(1, 140)) + ", apt. " + std::to_string(rand_int(1, 250)))
        : (std::string("г. ") + pick(RU_CITIES) + ", " + pick(RU_STREETS) + ", д. " + std::to_string(rand_int(1, 140)) + ", кв. " + std::to_string(rand_int(1, 250)));
    std::string uname_str = t.username.empty() ? (en ? "none" : "отсутствует") : ("@" + t.username);
    std::string uname_base = t.username.empty() ? "user" : t.username;

    std::string b1, b2, b3, b4, b5, b6;
    if (en) {
        b1 = "1. personal data\n"
             "├ full name: " + full_name + "\n"
             "├ birth date: " + bday + "\n"
             "├ passport: " + passport + "\n"
             "├ snils: " + snils + "\n"
             "├ tin: " + inn + "\n"
             "└ mobile: " + fake_phone() + " (" + pick(OPS_EN) + ")";
        b2 = "2. transport & traffic\n"
             "├ model: " + std::string(pick(CARS_EN)) + "\n"
             "├ plate: " + car + "\n"
             "├ vin: " + vin + "\n"
             "└ fines: " + std::to_string(rand_int(1, 14)) + " unpaid (" + std::to_string(rand_int(500, 15000)) + " RUB)";
        b3 = "3. network footprint\n"
             "├ ip: " + fake_ipv4() + " (" + pick(ISPS_EN) + ")\n"
             "├ mac: " + mac + "\n"
             "├ address: " + addr + "\n"
             "└ device: " + pick(DEVICES);
        b4 = "4. finance & leaks\n"
             "├ card 1: T-Bank 2200 **** **** " + std::to_string(rand_int(1000, 9999)) + "\n"
             "├ card 2: Sber 4276 **** **** " + std::to_string(rand_int(1000, 9999)) + " (" + std::to_string(rand_int(-500, 1500)) + " RUB)\n"
             "├ email: " + uname_base + "_" + std::to_string(rand_int(10, 99)) + (rand_int(0, 1) ? "@yandex.ru" : "@mail.ru") + "\n"
             "└ password: " + fake_pass(10);
        b5 = "5. socials & gaming\n"
             "├ steam id: 76561198" + std::to_string(rand_int(10000000, 99999999)) + " (" + std::to_string(rand_int(10, 500)) + "h in CS2)\n"
             "├ vk id: id" + std::to_string(rand_int(10000000, 99999999)) + "\n"
             "└ discord: user_" + std::to_string(rand_int(1000, 9999));
        b6 = "6. kompromat\n"
             "├ record #1: " + std::string(pick(ROFL_1_EN)) + "\n"
             "├ record #2: " + std::string(pick(ROFL_2_EN)) + "\n"
             "├ metric: " + std::string(pick(ROFL_3_EN)) + "\n"
             "└ premium: " + (t.premium ? "yes" : "no");
    } else {
        b1 = "1. персональные данные\n"
             "├ фио: " + full_name + "\n"
             "├ дата рождения: " + bday + "\n"
             "├ паспорт рф: " + passport + "\n"
             "├ снилс: " + snils + "\n"
             "├ инн: " + inn + "\n"
             "└ мобильный: " + fake_phone() + " (" + pick(OPS_RU) + ")";
        b2 = "2. транспорт и гибдд\n"
             "├ модель: " + std::string(pick(CARS)) + "\n"
             "├ гос. знак: " + car + "\n"
             "├ vin-код: " + vin + "\n"
             "└ штрафы: " + std::to_string(rand_int(1, 14)) + " неоплач. (" + std::to_string(rand_int(500, 15000)) + " руб.)";
        b3 = "3. сетевой след\n"
             "├ ip-адрес: " + fake_ipv4() + " (" + pick(ISPS_RU) + ")\n"
             "├ mac-адрес: " + mac + "\n"
             "├ прописка: " + addr + "\n"
             "└ устройство: " + pick(DEVICES);
        b4 = "4. финансы и утечки\n"
             "├ карта 1: т-банк 2200 **** **** " + std::to_string(rand_int(1000, 9999)) + "\n"
             "├ карта 2: сбер 4276 **** **** " + std::to_string(rand_int(1000, 9999)) + " (" + std::to_string(rand_int(-500, 1500)) + "р)\n"
             "├ email: " + uname_base + "_" + std::to_string(rand_int(10, 99)) + (rand_int(0, 1) ? "@yandex.ru" : "@mail.ru") + "\n"
             "└ пароль: " + fake_pass(10);
        b5 = "5. соцсети и игры\n"
             "├ steam id: 76561198" + std::to_string(rand_int(10000000, 99999999)) + " (" + std::to_string(rand_int(10, 500)) + " ч. в cs2)\n"
             "├ vk id: id" + std::to_string(rand_int(10000000, 99999999)) + "\n"
             "└ discord: user_" + std::to_string(rand_int(1000, 9999));
        b6 = "6. компромат\n"
             "├ запись #1: " + std::string(pick(ROFL_1_RU)) + "\n"
             "├ запись #2: " + std::string(pick(ROFL_2_RU)) + "\n"
             "├ метрика: " + std::string(pick(ROFL_3_RU)) + "\n"
             "└ premium: " + (t.premium ? "да" : "нет");
    }

    api->c_reset(ctx);
    api->c_fmt(ctx, en ? "target dossier: " : "досье объекта: ", KOTO_ENT_BOLD);
    api->c_url(ctx, t.first_name.c_str(), ("tg://user?id=" + std::to_string(t.uid)).c_str());
    api->c_text(ctx, "\n");
    api->c_fmt(ctx, "id: ", KOTO_ENT_BOLD);
    api->c_fmt(ctx, std::to_string(t.uid).c_str(), KOTO_ENT_CODE);
    api->c_text(ctx, " | ");
    api->c_fmt(ctx, en ? "usernames: " : "юзернеймы: ", KOTO_ENT_BOLD);
    api->c_text(ctx, (uname_str + "\n\n").c_str());

    auto add_block = [&](const std::string& blk) {
        int m = api->c_mark ? api->c_mark(ctx) : 0;
        api->c_fmt(ctx, blk.c_str(), KOTO_ENT_CODE);
        if (api->c_wrap) api->c_wrap(ctx, m, KOTO_ENT_BLOCKQUOTE, 0);
        api->c_text(ctx, "\n");
    };
    add_block(b1);
    add_block(b2);
    add_block(b3);
    add_block(b4);
    add_block(b5);
    add_block(b6);

    send_reply_or_edit(ctx, api);
}

// ── Минимальный RGBA-холст + рендер шрифта + PNG-энкодер (zlib) ─────────────
struct Canvas {
    int w, h;
    std::vector<uint8_t> px; // RGBA
    Canvas(int W, int H, uint8_t r, uint8_t g, uint8_t b) : w(W), h(H), px(W * H * 4) {
        for (int i = 0; i < W * H; ++i) {
            px[i * 4 + 0] = r; px[i * 4 + 1] = g; px[i * 4 + 2] = b; px[i * 4 + 3] = 255;
        }
    }
    void blend(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || y < 0 || x >= w || y >= h || a == 0) return;
        size_t i = ((size_t)y * w + x) * 4;
        if (a == 255) { px[i] = r; px[i + 1] = g; px[i + 2] = b; px[i + 3] = 255; return; }
        uint32_t ia = 255 - a;
        px[i]     = (uint8_t)((r * a + px[i]     * ia) / 255);
        px[i + 1] = (uint8_t)((g * a + px[i + 1] * ia) / 255);
        px[i + 2] = (uint8_t)((b * a + px[i + 2] * ia) / 255);
        px[i + 3] = 255;
    }
    void fill_rect(int x1, int y1, int x2, int y2, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        for (int y = std::max(0, y1); y <= std::min(h - 1, y2); ++y)
            for (int x = std::max(0, x1); x <= std::min(w - 1, x2); ++x)
                blend(x, y, r, g, b, a);
    }
    void draw_rect(int x1, int y1, int x2, int y2, int thick, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        fill_rect(x1, y1, x2, y1 + thick - 1, r, g, b, a);
        fill_rect(x1, y2 - thick + 1, x2, y2, r, g, b, a);
        fill_rect(x1, y1, x1 + thick - 1, y2, r, g, b, a);
        fill_rect(x2 - thick + 1, y1, x2, y2, r, g, b, a);
    }
    void blit_resized(const uint8_t* src, int sw, int sh, int dx, int dy, int dw, int dh) {
        if (!src || sw <= 0 || sh <= 0) return;
        for (int y = 0; y < dh; ++y) {
            int sy = (int)((long long)y * sh / dh);
            for (int x = 0; x < dw; ++x) {
                int sx = (int)((long long)x * sw / dw);
                size_t si = ((size_t)sy * sw + sx) * 4;
                blend(dx + x, dy + y, src[si], src[si + 1], src[si + 2], src[si + 3]);
            }
        }
    }
};

// Глифы 8x8 для штампа "ВЫЕБАН" (MSB-last как в font8x8_basic)
static const uint8_t* cyr_stamp_glyph(uint32_t cp) {
    static const uint8_t G_V[8] = {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}; // В
    static const uint8_t G_Y[8] = {0x63,0x63,0x63,0x6F,0x73,0x73,0x6F,0x00}; // Ы
    static const uint8_t G_E[8] = {0x7F,0x06,0x06,0x3E,0x06,0x06,0x7F,0x00}; // Е
    static const uint8_t G_B[8] = {0x7F,0x06,0x06,0x3E,0x66,0x66,0x3F,0x00}; // Б
    static const uint8_t G_A[8] = {0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00}; // А
    static const uint8_t G_N[8] = {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}; // Н
    switch (cp) {
        case 0x0412: return G_V;
        case 0x042B: return G_Y;
        case 0x0415: return G_E;
        case 0x0411: return G_B;
        case 0x0410: return G_A;
        case 0x041D: return G_N;
        default: return nullptr;
    }
}

static std::vector<uint32_t> utf8_to_cp(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { out.push_back(c); ++i; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            out.push_back(((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F));
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            out.push_back(((c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) | ((unsigned char)s[i + 2] & 0x3F));
            i += 3;
        } else { ++i; }
    }
    return out;
}

// Простая транслитерация кириллицы в латиницу для ASCII-строк на карточке
static std::string translit_ascii(const std::string& s) {
    static const char* map_lo[33] = {
        "a","b","v","g","d","e","zh","z","i","y","k","l","m","n","o","p","r","s","t","u","f","kh","ts","ch","sh","sch","","y","","e","yu","ya","yo"
    };
    std::string out;
    for (uint32_t cp : utf8_to_cp(s)) {
        if (cp >= 32 && cp < 127) { out.push_back((char)cp); }
        else if (cp >= 0x0410 && cp <= 0x042F) { out += to_upper_ascii(map_lo[cp - 0x0410]); }
        else if (cp >= 0x0430 && cp <= 0x044F) { out += map_lo[cp - 0x0430]; }
        else if (cp == 0x0401) { out += "YO"; }
        else if (cp == 0x0451) { out += "yo"; }
        else if (cp == 0x2588) { out.push_back('#'); }
        else if (cp == 0x2591) { out.push_back('.'); }
    }
    return out;
}

static void draw_text_8x8(Canvas& cv, int x, int y, const std::string& text, int scale,
                          uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    int cx = x;
    for (uint32_t cp : utf8_to_cp(text)) {
        const uint8_t* glyph = nullptr;
        if (cp < 128) glyph = reinterpret_cast<const uint8_t*>(font8x8_basic[cp]);
        else glyph = cyr_stamp_glyph(cp);
        if (glyph) {
            for (int row = 0; row < 8; ++row) {
                uint8_t bits = glyph[row];
                for (int col = 0; col < 8; ++col) {
                    if (bits & (1u << col)) {
                        cv.fill_rect(cx + col * scale, y + row * scale,
                                     cx + (col + 1) * scale - 1, y + (row + 1) * scale - 1,
                                     r, g, b, a);
                    }
                }
            }
        }
        cx += 8 * scale;
    }
}

static void draw_rotated_stamp(Canvas& cv, const std::string& label, double angle_deg) {
    int w = cv.w, h = cv.h;
    int rx1 = 80, ry1 = 220, rx2 = w - 80, ry2 = 400;
    double rad = angle_deg * 3.14159265358979323846 / 180.0;
    double cs = std::cos(rad), sn = std::sin(rad);
    double cx0 = w * 0.5, cy0 = h * 0.5;

    // Рендерим штамп на временном холсте (прозрачный фон), затем поворачиваем
    std::vector<uint8_t> wm(w * h * 4, 0);
    auto set_wm = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        size_t i = ((size_t)y * w + x) * 4;
        wm[i] = r; wm[i + 1] = g; wm[i + 2] = b; wm[i + 3] = a;
    };
    auto rect_wm = [&](int x1, int y1, int x2, int y2, int t, uint8_t a) {
        for (int y = y1; y <= y2; ++y)
            for (int x = x1; x <= x2; ++x)
                if (x < x1 + t || x > x2 - t || y < y1 + t || y > y2 - t)
                    set_wm(x, y, 255, 20, 20, a);
    };
    rect_wm(rx1, ry1, rx2, ry2, 6, 225);

    auto cps = utf8_to_cp(label);
    int scale = 14;
    int tw = (int)cps.size() * 8 * scale;
    int th = 8 * scale;
    int sx = (rx1 + rx2 - tw) / 2;
    int sy = (ry1 + ry2 - th) / 2;
    for (size_t idx = 0; idx < cps.size(); ++idx) {
        uint32_t cp = cps[idx];
        const uint8_t* glyph = (cp < 128) ? reinterpret_cast<const uint8_t*>(font8x8_basic[cp]) : cyr_stamp_glyph(cp);
        if (!glyph) continue;
        int gx = sx + (int)idx * 8 * scale;
        for (int row = 0; row < 8; ++row) {
            for (int col = 0; col < 8; ++col) {
                if (glyph[row] & (1u << col)) {
                    for (int dy = 0; dy < scale; ++dy)
                        for (int dx = 0; dx < scale; ++dx)
                            set_wm(gx + col * scale + dx, sy + row * scale + dy, 255, 18, 18, 230);
                }
            }
        }
    }

    // Обратное отображение для поворота без дырок
    for (int y = 0; y < h; ++y) {
        double dy = y - cy0;
        for (int x = 0; x < w; ++x) {
            double dx = x - cx0;
            int ox = (int)std::lround(dx * cs + dy * sn + cx0);
            int oy = (int)std::lround(-dx * sn + dy * cs + cy0);
            if (ox >= 0 && oy >= 0 && ox < w && oy < h) {
                size_t si = ((size_t)oy * w + ox) * 4;
                if (wm[si + 3] > 0) {
                    cv.blend(x, y, wm[si], wm[si + 1], wm[si + 2], wm[si + 3]);
                }
            }
        }
    }
}

static void png_push_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((uint8_t)((v >> 24) & 0xFF));
    out.push_back((uint8_t)((v >> 16) & 0xFF));
    out.push_back((uint8_t)((v >> 8) & 0xFF));
    out.push_back((uint8_t)(v & 0xFF));
}

static void png_chunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    png_push_u32(out, (uint32_t)len);
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + start, (uInt)(len + 4));
    png_push_u32(out, (uint32_t)crc);
}

static std::vector<uint8_t> encode_png_rgb(const Canvas& cv) {
    // Преобразуем RGBA -> RGB scanlines (filter byte 0 на каждую строку)
    std::vector<uint8_t> raw((size_t)cv.h * (1 + (size_t)cv.w * 3));
    for (int y = 0; y < cv.h; ++y) {
        uint8_t* dst = raw.data() + (size_t)y * (1 + (size_t)cv.w * 3);
        *dst++ = 0;
        const uint8_t* src = cv.px.data() + (size_t)y * cv.w * 4;
        for (int x = 0; x < cv.w; ++x) {
            *dst++ = src[x * 4 + 0];
            *dst++ = src[x * 4 + 1];
            *dst++ = src[x * 4 + 2];
        }
    }
    uLongf zlen = compressBound((uLong)raw.size());
    std::vector<uint8_t> zbuf(zlen);
    if (compress2(zbuf.data(), &zlen, raw.data(), (uLong)raw.size(), Z_BEST_SPEED) != Z_OK) {
        return {};
    }
    zbuf.resize(zlen);

    std::vector<uint8_t> png;
    png.reserve(zlen + 128);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), sig, sig + 8);

    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)((cv.w >> 24) & 0xFF); ihdr[1] = (uint8_t)((cv.w >> 16) & 0xFF);
    ihdr[2] = (uint8_t)((cv.w >> 8) & 0xFF);  ihdr[3] = (uint8_t)(cv.w & 0xFF);
    ihdr[4] = (uint8_t)((cv.h >> 24) & 0xFF); ihdr[5] = (uint8_t)((cv.h >> 16) & 0xFF);
    ihdr[6] = (uint8_t)((cv.h >> 8) & 0xFF);  ihdr[7] = (uint8_t)(cv.h & 0xFF);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0; // 8-bit RGB
    png_chunk(png, "IHDR", ihdr, 13);
    png_chunk(png, "IDAT", zbuf.data(), zbuf.size());
    png_chunk(png, "IEND", nullptr, 0);
    return png;
}

// ── .doxcard (генерация PNG-карточки досье 1200x750) ─────────────────────────
static void cmd_doxcard(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    TargetInfo t;
    if (!get_target(ctx, api, t)) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ Reply to a user's message!" : "❌ Ответьте на сообщение пользователя!", KOTO_ENT_BOLD);
        send_reply_or_edit(ctx, api);
        return;
    }

    const int W = 1200, H = 750;
    Canvas cv(W, H, 10, 13, 20);

    // 1. Опциональный кастомный фон из .cfg
    std::string bg_url = cfg_str(ctx, api, "custom_bg_url", "");
    if (!bg_url.empty() && api->http_get) {
        std::vector<unsigned char> buf(4 * 1024 * 1024);
        long long n = api->http_get(ctx, bg_url.c_str(), buf.data(), (int)buf.size());
        if (n > 256) {
            int bw = 0, bh = 0, bc = 0;
            unsigned char* bpx = stbi_load_from_memory(buf.data(), (int)n, &bw, &bh, &bc, 4);
            if (bpx) {
                cv.blit_resized(bpx, bw, bh, 0, 0, W, H);
                stbi_image_free(bpx);
                // Лёгкое затемнение для читаемости текста
                cv.fill_rect(0, 0, W - 1, H - 1, 10, 13, 20, 125);
            }
        }
    }

    // 2. Аватарка цели через нативный хост-сервис telegram.peer.avatar.v1 (Host 119+)
    bool drew_avatar = false;
    if (api->host_call_json && api->cache_dir) {
        char cdir[512] = {0};
        if (api->cache_dir(ctx, cdir, sizeof(cdir) - 1) > 0 && cdir[0]) {
            std::string ava_path = std::string(cdir) + "/doxcard_ava_" + std::to_string(t.uid) + ".jpg";
            nlohmann::json req = {{"out_path", ava_path}, {"user_id", t.uid}};
            char rbuf[2048] = {0};
            int rn = api->host_call_json(ctx, "telegram.peer.avatar.v1", req.dump().c_str(), rbuf, sizeof(rbuf) - 1);
            if (rn > 0 && std::strstr(rbuf, "\"ok\":true")) {
                std::ifstream ifs(ava_path, std::ios::binary);
                std::vector<unsigned char> ab((std::istreambuf_iterator<char>(ifs)), {});
                if (ab.size() > 256) {
                    int aw = 0, ah = 0, ac = 0;
                    unsigned char* apx = stbi_load_from_memory(ab.data(), (int)ab.size(), &aw, &ah, &ac, 4);
                    if (apx) {
                        cv.blit_resized(apx, aw, ah, 40, 50, 250, 250);
                        stbi_image_free(apx);
                        drew_avatar = true;
                    }
                }
            }
        }
    }
    if (!drew_avatar) {
        cv.fill_rect(40, 50, 290, 300, 35, 40, 55, 255);
        draw_text_8x8(cv, 100, 165, "NO AVA", 3, 120, 140, 170);
    }

    // 3. Рамки и штрихкод
    cv.draw_rect(15, 15, W - 15, H - 15, 3, 0, 200, 255);
    cv.draw_rect(40, 50, 290, 300, 3, 0, 212, 255);
    for (int x = 40; x < 290; ) {
        int bar_w = rand_int(1, 3);
        cv.fill_rect(x, 320, std::min(290, x + bar_w), 375, 220, 230, 240);
        x += rand_int(4, 9);
    }

    // 4. Заголовок и данные карточки
    std::string disp_name = to_upper_ascii(translit_ascii(t.first_name));
    if (disp_name.empty()) disp_name = "UNKNOWN";
    if (disp_name.size() > 24) disp_name = disp_name.substr(0, 24);
    draw_text_8x8(cv, 330, 42, "TARGET DOSSIER: " + disp_name, 3, 0, 212, 255);
    cv.fill_rect(330, 78, 1150, 80, 0, 180, 216);

    char pass_s[32], car_s[48], card_s[48];
    std::snprintf(pass_s, sizeof(pass_s), "%02d%02d %06d", rand_int(10, 99), rand_int(10, 99), rand_int(100000, 999999));
    std::snprintf(car_s, sizeof(car_s), "%s%03d%s%s %dRUS",
                  pick(CAR_LETTERS_EN), rand_int(100, 999), pick(CAR_LETTERS_EN), pick(CAR_LETTERS_EN), rand_int(11, 199));
    std::snprintf(card_s, sizeof(card_s), "VISA 4276 **** **** %04d", rand_int(1000, 9999));

    std::string uname_card = t.username.empty() ? "NONE" : ("@" + t.username);
    if (uname_card.size() > 32) uname_card = uname_card.substr(0, 32);

    std::vector<std::string> lines = {
        "TELEGRAM ID : " + std::to_string(t.uid),
        "USERNAMES   : " + uname_card,
        "PASSPORT RU : " + std::string(pass_s),
        "PHONE LEAK  : " + fake_phone(),
        "LOCATION    : " + std::string(pick(EN_CITIES)) + " (" + pick(EN_STREETS) + ")",
        "AUTO REG    : " + std::string(car_s),
        "BANK CARD   : " + std::string(card_s),
        "JOB TITLE   : " + std::string(pick(EN_JOBS)),
        "IP ADDRESS  : " + fake_ipv4(),
        "----------------------------------------------",
        "PSYCHE STATE: [####......] UNSTABLE",
        "THREAT LEVEL: [########..] 80% (CLASS B)"
    };

    int y = 100;
    for (const auto& ln : lines) {
        draw_text_8x8(cv, 330, y, ln, 2, 220, 230, 245);
        y += 42;
    }

    // 5. Красный штамп под углом -12°
    draw_rotated_stamp(cv, en ? "EXPOSED" : "ВЫЕБАН", -12.0);

    // 6. Кодируем PNG и отправляем как фото
    auto png = encode_png_rgb(cv);
    if (png.empty()) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "❌ PNG encoding error." : "❌ Ошибка кодирования PNG.", KOTO_ENT_BOLD);
        send_reply_or_edit(ctx, api);
        return;
    }

    api->c_reset(ctx);
    api->c_text(ctx, en ? "dossier on " : "досье на ");
    api->c_url(ctx, t.first_name.c_str(), ("tg://user?id=" + std::to_string(t.uid)).c_str());
    api->c_send_bytes(ctx, api->chat_id(ctx), "dossier.png", png.data(), (int)png.size(), KOTO_SEND_AS_PHOTO);
    if (api->is_outgoing && api->is_outgoing(ctx) && api->delete_msg) {
        api->delete_msg(ctx);
    }
}

static const koto_setting_field SETTINGS[] = {
    {
        "custom_bg_url",
        "[ru] Ссылка на свой фон карточки (.doxcard) [en] Custom background URL (.doxcard)",
        KOTO_FIELD_URL,
        "",
        nullptr
    }
};

static const koto_command COMMANDS[] = {
    {
        "osint",
        &cmd_osint,
        KOTO_LEVEL_TRUSTED,
        "[ru] Максимальный шуточный текстовый OSINT-пробив (reply) [en] Detailed joke text OSINT lookup (reply)",
        "(reply)"
    },
    {
        "doxcard",
        &cmd_doxcard,
        KOTO_LEVEL_TRUSTED,
        "[ru] Генерация PNG-карточки досье с аватаркой (reply) [en] Generate PNG dossier card with avatar (reply)",
        "(reply)"
    }
};

static const koto_module MODULE = {
    .abi_version = KOTO_MODULE_ABI,
    .name = "fake_osint",
    .description = "[ru] Шуточный OSINT-пробив (.osint) и PNG-карточка досье с аватаркой (.doxcard). Порт @hid000. [en] Joke OSINT lookup (.osint) and PNG dossier card with avatar (.doxcard). Port of @hid000.",
    .version = "1.0.0",
    .min_host_version = 119,
    .flags = 0,
    .commands = COMMANDS,
    .command_count = (int)(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    .on_watch = nullptr,
    .watch_flags = 0,
    .on_callback = nullptr,
    .settings = SETTINGS,
    .settings_count = (int)(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    .update_url = "https://raw.githubusercontent.com/AresUser1/KoteModules/main/modules/fake_osint.so"
};

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
