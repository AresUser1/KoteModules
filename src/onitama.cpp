// onitama.cpp — Настольная дуэльная стратегическая игра Onitama 5×5 для Kotogram / KoteLoader (C++ ABI 3).
// Портировано из onitama.py (by @H_SunMods / SunnexGB) для Kotogram (by Kote).
// • Все 16 классических карт движения (Tiger, Crab, Monkey, Crane, Dragon, Elephant, Mantis, Boar,
//   Frog, Goose, Horse, Eel, Rabbit, Rooster, Ox, Cobra)
// • Приглашение соперника по реплаю / @username / ID (.ot) с кнопками Принять / Отклонить
// • Инлайн-доска 5×5 с подсветкой выбранной карты (синий) и доступных ходов (зелёный)
// • Наглядные мини-карты ходов прямо в сообщении (обновляются мгновенно без перезагрузки картинок)
// • Победа захватом короля соперника или захватом его трона (Way of the Stone / Way of the Stream)
// • Полная RU / EN локализация

#include "module_abi.h"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using json = nlohmann::json;

constexpr const char* MODULE_NAME    = "onitama";
constexpr const char* MODULE_VERSION = "1.0.1";

struct CardDef {
    const char* id;
    const char* name_en;
    const char* name_ru;
    int grid[5][5]; // 0 = empty, 1 = center piece, 2 = valid target offset
};

static const CardDef CARDS[16] = {
    {"tiger", "Tiger", "Тигр", {
        {0,0,2,0,0},{0,0,0,0,0},{0,0,1,0,0},{0,0,2,0,0},{0,0,0,0,0}
    }},
    {"crab", "Crab", "Краб", {
        {0,0,0,0,0},{0,0,2,0,0},{2,0,1,0,2},{0,0,0,0,0},{0,0,0,0,0}
    }},
    {"monkey", "Monkey", "Обезьяна", {
        {0,0,0,0,0},{0,2,0,2,0},{0,0,1,0,0},{0,2,0,2,0},{0,0,0,0,0}
    }},
    {"crane", "Crane", "Журавль", {
        {0,0,0,0,0},{0,0,2,0,0},{0,0,1,0,0},{0,2,0,2,0},{0,0,0,0,0}
    }},
    {"dragon", "Dragon", "Дракон", {
        {0,0,0,0,0},{2,0,0,0,2},{0,0,1,0,0},{0,2,0,2,0},{0,0,0,0,0}
    }},
    {"elephant", "Elephant", "Слон", {
        {0,0,0,0,0},{0,2,0,2,0},{0,2,1,2,0},{0,0,0,0,0},{0,0,0,0,0}
    }},
    {"mantis", "Mantis", "Богомол", {
        {0,0,0,0,0},{0,2,0,2,0},{0,0,1,0,0},{0,0,2,0,0},{0,0,0,0,0}
    }},
    {"boar", "Boar", "Кабан", {
        {0,0,0,0,0},{0,0,2,0,0},{0,2,1,2,0},{0,0,0,0,0},{0,0,0,0,0}
    }},
    {"frog", "Frog", "Лягушка", {
        {0,0,0,0,0},{0,2,0,0,0},{2,0,1,0,0},{0,0,0,2,0},{0,0,0,0,0}
    }},
    {"goose", "Goose", "Гусь", {
        {0,0,0,0,0},{0,2,0,0,0},{0,2,1,2,0},{0,0,0,2,0},{0,0,0,0,0}
    }},
    {"horse", "Horse", "Конь", {
        {0,0,0,0,0},{0,0,2,0,0},{0,2,1,0,0},{0,0,2,0,0},{0,0,0,0,0}
    }},
    {"eel", "Eel", "Угорь", {
        {0,0,0,0,0},{0,2,0,0,0},{0,0,1,2,0},{0,2,0,0,0},{0,0,0,0,0}
    }},
    {"rabbit", "Rabbit", "Кролик", {
        {0,0,0,0,0},{0,0,0,2,0},{0,0,1,0,2},{0,2,0,0,0},{0,0,0,0,0}
    }},
    {"rooster", "Rooster", "Петух", {
        {0,0,0,0,0},{0,0,0,2,0},{0,2,1,2,0},{0,2,0,0,0},{0,0,0,0,0}
    }},
    {"ox", "Ox", "Бык", {
        {0,0,0,0,0},{0,0,2,0,0},{0,0,1,2,0},{0,0,2,0,0},{0,0,0,0,0}
    }},
    {"cobra", "Cobra", "Кобра", {
        {0,0,0,0,0},{0,0,0,2,0},{0,2,1,0,0},{0,0,0,2,0},{0,0,0,0,0}
    }},
};

struct Cell {
    int color = 0; // 0 = empty, 1 = white (top), 2 = black (bottom)
    int type  = 0; // 0 = none, 1 = pawn, 2 = king
};

struct Invite {
    std::string id;
    long long owner_id = 0;
    std::string owner_name;
    long long guest_id = 0; // 0 = anyone except owner
    time_t created = 0;
};

struct Game {
    std::string id;
    long long chat_id = 0;
    long long white_id = 0;
    std::string white_name;
    long long black_id = 0;
    std::string black_name;

    Cell board[5][5];
    int white_hand[2] = {0, 1};
    int black_hand[2] = {2, 3};
    int spare_card = 4;

    int turn = 1;           // 1 = white, 2 = black
    int selected_card = -1; // card index 0..15 or -1
    int sel_r = -1, sel_c = -1;
    bool finished = false;
    int winner = 0;         // 1 = white, 2 = black
    time_t last_active = 0;
};

static std::mutex g_mtx;
static int g_seq = 1;
static std::unordered_map<std::string, Invite> g_invites;
static std::unordered_map<std::string, Game> g_games;

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string get_player_name(koto_ctx* ctx, const koto_api* api, long long uid) {
    char buf[128] = {0};
    if (api->user_first_name && api->user_first_name(ctx, uid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::string(buf);
    }
    if (api->user_name && api->user_name(ctx, uid, buf, sizeof(buf) - 1) > 0 && buf[0]) {
        return std::string(buf);
    }
    return std::string(koto_is_lang_en(ctx, api) ? "Player " : "Игрок ") + std::to_string(uid % 10000);
}

static Game create_game(long long cid, long long p1_id, const std::string& p1_name,
                        long long p2_id, const std::string& p2_name) {
    std::random_device rd;
    std::mt19937 rng(rd() ^ static_cast<unsigned int>(time(nullptr)));

    Game g;
    g.id = "ot" + std::to_string(++g_seq);
    g.chat_id = cid;
    g.last_active = time(nullptr);

    if (rng() % 2 == 0) {
        g.white_id = p1_id; g.white_name = p1_name;
        g.black_id = p2_id; g.black_name = p2_name;
    } else {
        g.white_id = p2_id; g.white_name = p2_name;
        g.black_id = p1_id; g.black_name = p1_name;
    }

    for (int r = 0; r < 5; ++r)
        for (int c = 0; c < 5; ++c)
            g.board[r][c] = {0, 0};

    for (int c = 0; c < 5; ++c) {
        int t = (c == 2) ? 2 : 1;
        g.board[0][c] = {1, t}; // White top
        g.board[4][c] = {2, t}; // Black bottom
    }

    std::array<int, 16> deck;
    for (int i = 0; i < 16; ++i) deck[i] = i;
    std::shuffle(deck.begin(), deck.end(), rng);
    g.white_hand[0] = deck[0];
    g.white_hand[1] = deck[1];
    g.black_hand[0] = deck[2];
    g.black_hand[1] = deck[3];
    g.spare_card    = deck[4];
    g.turn = (rng() % 2 == 0) ? 1 : 2;
    return g;
}

static std::vector<std::pair<int, int>> approved_moves(const Game& g, int row, int col, int card_idx, int color) {
    std::vector<std::pair<int, int>> res;
    if (card_idx < 0 || card_idx >= 16) return res;
    const auto& mat = CARDS[card_idx].grid;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            if (mat[r][c] != 2) continue;
            int dr = r - 2;
            int dc = c - 2;
            if (color == 1) { // White moves downward (rotated 180 deg)
                dr = -dr;
                dc = -dc;
            }
            int nr = row + dr;
            int nc = col + dc;
            if (nr < 0 || nr > 4 || nc < 0 || nc > 4) continue;
            if (g.board[nr][nc].color != color) {
                res.emplace_back(nr, nc);
            }
        }
    }
    return res;
}

static int check_winner(const Game& g) {
    bool white_king = false, black_king = false;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            if (g.board[r][c].color == 1 && g.board[r][c].type == 2) white_king = true;
            if (g.board[r][c].color == 2 && g.board[r][c].type == 2) black_king = true;
        }
    }
    if (!black_king) return 1;
    if (!white_king) return 2;
    // Way of the Stream (capture opponent's temple)
    if (g.board[4][2].color == 1 && g.board[4][2].type == 2) return 1;
    if (g.board[0][2].color == 2 && g.board[0][2].type == 2) return 2;
    return 0;
}

static const char* cell_skin(const Cell& cell) {
    if (cell.color == 0) return "⠀";
    if (cell.color == 1) return (cell.type == 2) ? "🤴🏻" : "👶🏻";
    return (cell.type == 2) ? "🤴🏿" : "👶🏿";
}

// Компактная 3×5 или 5×5 визуализация карты движения в тексте
static std::string render_card_mini(int card_idx, bool rotated) {
    if (card_idx < 0 || card_idx >= 16) return "";
    const auto& mat = CARDS[card_idx].grid;
    std::string out;
    // Находим непустые строки (чтобы карточка была компактной)
    int r_min = 4, r_max = 0;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            int rr = rotated ? (4 - r) : r;
            int cc = rotated ? (4 - c) : c;
            if (mat[rr][cc] != 0) {
                if (r < r_min) r_min = r;
                if (r > r_max) r_max = r;
            }
        }
    }
    for (int r = r_min; r <= r_max; ++r) {
        for (int c = 0; c < 5; ++c) {
            int rr = rotated ? (4 - r) : r;
            int cc = rotated ? (4 - c) : c;
            int v = mat[rr][cc];
            if (v == 1) out += "🟨";
            else if (v == 2) out += "🟧";
            else out += "⬛️";
        }
        if (r < r_max) out += "\n";
    }
    return out;
}

static void render_game(koto_ctx* ctx, const koto_api* api, const Game& g) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);

    if (g.finished) {
        const std::string& wname = (g.winner == 1) ? g.white_name : g.black_name;
        std::string msg = "🏆 " + wname + (en ? " won!" : " победил(а)!");
        api->c_fmt(ctx, msg.c_str(), KOTO_ENT_BOLD);
        return;
    }

    std::string hdr = g.white_name + " VS " + g.black_name + "\n";
    hdr += std::string(g.turn == 1 ? "▸ " : "  ") + "🤴🏻 " + g.white_name + "\n";
    hdr += std::string(g.turn == 2 ? "▸ " : "  ") + "🤴🏿 " + g.black_name + "\n\n";
    api->c_fmt(ctx, hdr.c_str(), KOTO_ENT_BOLD);

    // Показываем карты текущего игрока (или выбранную карту крупно) + запасную
    const auto cname = [&](int idx) -> const char* {
        return en ? CARDS[idx].name_en : CARDS[idx].name_ru;
    };

    if (g.selected_card >= 0) {
        std::string sc = (en ? "🎴 Selected card: " : "🎴 Выбрана карта: ") + std::string(cname(g.selected_card)) + "\n";
        api->c_fmt(ctx, sc.c_str(), KOTO_ENT_BOLD);
        api->c_text(ctx, render_card_mini(g.selected_card, g.turn == 1).c_str());
        api->c_text(ctx, "\n\n");
    } else {
        const int* hand = (g.turn == 1) ? g.white_hand : g.black_hand;
        std::string hline = (en ? "🎴 Your cards:\n" : "🎴 Ваши карты:\n");
        api->c_fmt(ctx, hline.c_str(), KOTO_ENT_BOLD);
        for (int k = 0; k < 2; ++k) {
            api->c_fmt(ctx, cname(hand[k]), KOTO_ENT_CODE);
            api->c_text(ctx, "\n");
            api->c_text(ctx, render_card_mini(hand[k], g.turn == 1).c_str());
            api->c_text(ctx, "\n");
        }
    }
    api->c_text(ctx, en ? "🔄 Spare: " : "🔄 Запасная: ");
    api->c_fmt(ctx, cname(g.spare_card), KOTO_ENT_CODE);

    // Кнопки: ряд 1 — карты Белых
    for (int k = 0; k < 2; ++k) {
        int cidx = g.white_hand[k];
        bool sel = (g.turn == 1 && g.selected_card == cidx);
        std::string lbl = std::string(sel ? "• " : "") + cname(cidx);
        std::string cb = "otc:" + g.id + ":" + std::to_string(cidx);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, lbl.c_str(), cb.c_str(), (k == 0) ? 1 : 0, sel ? KOTO_BTN_PRIMARY : KOTO_BTN_DEFAULT, 0);
        } else {
            api->c_button(ctx, lbl.c_str(), cb.c_str(), (k == 0) ? 1 : 0);
        }
    }

    // Допустимые ходы
    std::vector<std::pair<int, int>> legal;
    if (g.selected_card >= 0 && g.sel_r >= 0 && g.sel_c >= 0) {
        legal = approved_moves(g, g.sel_r, g.sel_c, g.selected_card, g.turn);
    }

    // Ряды 2..6 — доска 5×5
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            bool is_legal = false;
            for (const auto& p : legal) {
                if (p.first == r && p.second == c) { is_legal = true; break; }
            }
            bool is_sel_piece = (g.sel_r == r && g.sel_c == c);
            std::string cb = "otm:" + g.id + ":" + std::to_string(r) + ":" + std::to_string(c);
            const char* skin = cell_skin(g.board[r][c]);
            if (api->c_button_ex) {
                int style = is_legal ? KOTO_BTN_SUCCESS : (is_sel_piece ? KOTO_BTN_PRIMARY : KOTO_BTN_DEFAULT);
                api->c_button_ex(ctx, skin, cb.c_str(), (c == 0) ? 1 : 0, style, 0);
            } else {
                api->c_button(ctx, skin, cb.c_str(), (c == 0) ? 1 : 0);
            }
        }
    }

    // Ряд 7 — карты Чёрных
    for (int k = 0; k < 2; ++k) {
        int cidx = g.black_hand[k];
        bool sel = (g.turn == 2 && g.selected_card == cidx);
        std::string lbl = std::string(sel ? "• " : "") + cname(cidx);
        std::string cb = "otc:" + g.id + ":" + std::to_string(cidx);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, lbl.c_str(), cb.c_str(), (k == 0) ? 1 : 0, sel ? KOTO_BTN_PRIMARY : KOTO_BTN_DEFAULT, 0);
        } else {
            api->c_button(ctx, lbl.c_str(), cb.c_str(), (k == 0) ? 1 : 0);
        }
    }
}

// ── Команды .ot и .othelp ────────────────────────────────────────────────────

static void cmd_othelp(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);
    if (en) {
        api->c_fmt(ctx, "🥋 Onitama — Rules\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx,
            "• 5×5 board: each player has 1 Master (🤴🏻/🤴🏿) and 4 Students (👶🏻/👶🏿).\n"
            "• Each player holds 2 movement cards; 1 spare card sits on the side.\n"
            "• On your turn: pick a card (blue), tap your piece, then tap a green square.\n"
            "• After moving, your played card swaps with the spare card.\n"
            "• Win by capturing the enemy Master OR moving your Master onto the enemy's center throne!\n\n"
            "Start: .ot (or reply / @username / ID)");
    } else {
        api->c_fmt(ctx, "🥋 Onitama — Правила игры\n\n", KOTO_ENT_BOLD);
        api->c_text(ctx,
            "• Поле 5×5: у каждого игрока 1 Мастер (🤴🏻/🤴🏿) и 4 Ученика (👶🏻/👶🏿).\n"
            "• На руках по 2 карты ходов, ещё 1 запасная карта лежит сбоку.\n"
            "• В свой ход выберите карту (подсветится синим), нажмите на свою фигуру, затем на зелёную клетку.\n"
            "• После хода сыгранная карта меняется местами с запасной.\n"
            "• Победа: захватить Мастера соперника ИЛИ зайти своим Мастером на центральный трон соперника!\n\n"
            "Старт: .ot (или реплаем / @username / ID)");
    }
    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

static void cmd_ot(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long owner_id = api->sender_id ? api->sender_id(ctx) : 0;
    std::string owner_name = get_player_name(ctx, api, owner_id);

    long long guest_id = 0;
    if (api->reply_sender_id) {
        long long rid = api->reply_sender_id(ctx);
        if (rid > 0) guest_id = rid;
    }
    if (guest_id == 0 && api->cmd_args) {
        const char* raw = api->cmd_args(ctx);
        std::string arg = raw ? trim_str(raw) : "";
        if (!arg.empty()) {
            if (koto::services::available(ctx, api, 121)) {
                std::string res = koto::services::peer_resolve(ctx, api, arg);
                auto j = json::parse(res, nullptr, false);
                if (j.is_object() && j.value("ok", false) && j.value("id", 0LL) > 0) {
                    guest_id = j.value("id", 0LL);
                } else {
                    api->c_reset(ctx);
                    api->c_text(ctx, en ? "❌ Could not find that user." : "❌ Не удалось найти этого пользователя.");
                    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
                    else api->c_reply(ctx, 0);
                    return;
                }
            } else {
                long long parsed = std::atoll(arg.c_str());
                if (parsed > 0) guest_id = parsed;
            }
        }
    }

    std::string inv_id;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        inv_id = "i" + std::to_string(++g_seq);
        g_invites[inv_id] = Invite{inv_id, owner_id, owner_name, guest_id, time(nullptr)};
    }

    api->c_reset(ctx);
    api->c_fmt(ctx, owner_name.c_str(), KOTO_ENT_BOLD);
    api->c_text(ctx, en ? " invites you to play Onitama!\nAccept the challenge?" : " приглашает тебя сыграть в Онитаму!\nПринять вызов?");
    if (api->c_button_ex) {
        api->c_button_ex(ctx, en ? "✅ Accept" : "✅ Принять", ("ota:" + inv_id).c_str(), 1, KOTO_BTN_SUCCESS, 0);
        api->c_button_ex(ctx, en ? "❌ Decline" : "❌ Отклонить", ("otd:" + inv_id).c_str(), 0, KOTO_BTN_DANGER, 0);
    } else {
        api->c_button(ctx, en ? "✅ Accept" : "✅ Принять", ("ota:" + inv_id).c_str(), 1);
        api->c_button(ctx, en ? "❌ Decline" : "❌ Отклонить", ("otd:" + inv_id).c_str(), 0);
    }

    if (api->is_outgoing(ctx)) api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    else api->c_reply(ctx, KOTO_NO_LINK_PREVIEW);
}

// ── Callback обработчик ──────────────────────────────────────────────────────

static void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw = api->cb_data ? api->cb_data(ctx) : nullptr;
    if (!raw) return;
    std::string data(raw);
    if (data.rfind("ot", 0) != 0) return;

    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id ? api->chat_id(ctx) : 0;
    long long mid = api->cb_message_id ? api->cb_message_id(ctx) : 0;
    long long uid = api->sender_id ? api->sender_id(ctx) : 0;

    // Принять приглашение: ota:<inv_id>
    if (data.rfind("ota:", 0) == 0) {
        std::string inv_id = data.substr(4);
        Invite inv;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            auto it = g_invites.find(inv_id);
            if (it == g_invites.end()) {
                api->cb_answer(ctx, en ? "Invite expired" : "Приглашение устарело", 1);
                return;
            }
            if (uid == it->second.owner_id) {
                api->cb_answer(ctx, en ? "You can't play against yourself!" : "Сам с собой что ли играть собрался? Давай уж в другой раз", 1);
                return;
            }
            if (it->second.guest_id != 0 && uid != it->second.guest_id) {
                api->cb_answer(ctx, en ? "This invite is not for you" : "Это приглашение не для тебя", 1);
                return;
            }
            inv = it->second;
            g_invites.erase(it);
        }

        std::string opp_name = get_player_name(ctx, api, uid);
        Game g = create_game(cid, inv.owner_id, inv.owner_name, uid, opp_name);
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_games[g.id] = g;
        }
        api->cb_answer(ctx, "", 0);
        render_game(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Отклонить приглашение: otd:<inv_id>
    if (data.rfind("otd:", 0) == 0) {
        std::string inv_id = data.substr(4);
        bool is_owner = false;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            auto it = g_invites.find(inv_id);
            if (it == g_invites.end()) {
                api->cb_answer(ctx, en ? "Invite expired" : "Приглашение устарело", 1);
                return;
            }
            if (uid == it->second.owner_id) {
                is_owner = true;
            } else if (it->second.guest_id != 0 && uid != it->second.guest_id) {
                api->cb_answer(ctx, en ? "This invite is not for you" : "Это приглашение не для тебя", 1);
                return;
            }
            g_invites.erase(it);
        }
        api->cb_answer(ctx, "", 0);
        api->c_reset(ctx);
        api->c_text(ctx, is_owner ? (en ? "Invite cancelled" : "Приглашение отменено")
                                  : (en ? "Invite declined" : "Приглашение отклонено"));
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Выбор карты: otc:<gid>:<card_idx>
    if (data.rfind("otc:", 0) == 0) {
        size_t p2 = data.find(':', 4);
        if (p2 == std::string::npos) return;
        std::string gid = data.substr(4, p2 - 4);
        int card_idx = std::atoi(data.c_str() + p2 + 1);

        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_games.find(gid);
        if (it == g_games.end() || it->second.finished) {
            api->cb_answer(ctx, en ? "This game is already over" : "Эта игра уже мертва", 1);
            return;
        }
        Game& g = it->second;
        long long active_uid = (g.turn == 1) ? g.white_id : g.black_id;
        if (uid != active_uid) {
            api->cb_answer(ctx, en ? "Not your turn" : "Сейчас не твой ход", 1);
            return;
        }
        const int* hand = (g.turn == 1) ? g.white_hand : g.black_hand;
        if (card_idx != hand[0] && card_idx != hand[1]) {
            api->cb_answer(ctx, en ? "That's not your card!" : "Это не твоя карта!", 1);
            return;
        }
        g.selected_card = (g.selected_card == card_idx) ? -1 : card_idx;
        g.sel_r = -1; g.sel_c = -1;
        api->cb_answer(ctx, "", 0);
        render_game(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
        return;
    }

    // Нажатие клетки: otm:<gid>:<r>:<c>
    if (data.rfind("otm:", 0) == 0) {
        size_t p2 = data.find(':', 4);
        if (p2 == std::string::npos) return;
        size_t p3 = data.find(':', p2 + 1);
        if (p3 == std::string::npos) return;
        std::string gid = data.substr(4, p2 - 4);
        int row = std::atoi(data.c_str() + p2 + 1);
        int col = std::atoi(data.c_str() + p3 + 1);
        if (row < 0 || row > 4 || col < 0 || col > 4) return;

        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_games.find(gid);
        if (it == g_games.end() || it->second.finished) {
            api->cb_answer(ctx, en ? "This game is already over" : "Эта игра уже мертва", 1);
            return;
        }
        Game& g = it->second;
        long long active_uid = (g.turn == 1) ? g.white_id : g.black_id;
        if (uid != active_uid) {
            api->cb_answer(ctx, en ? "Not your turn" : "Сейчас не твой ход", 1);
            return;
        }
        if (g.selected_card < 0) {
            api->cb_answer(ctx, en ? "Select a card first" : "Сначала выбери карту", 1);
            return;
        }

        const Cell& clicked = g.board[row][col];
        if (g.sel_r < 0) {
            if (clicked.color != g.turn) {
                api->cb_answer(ctx, en ? "Select one of your pieces" : "Выбери одну из своих фигур", 1);
                return;
            }
            g.sel_r = row; g.sel_c = col;
            api->cb_answer(ctx, "", 0);
            render_game(ctx, api, g);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }

        if (row == g.sel_r && col == g.sel_c) {
            g.sel_r = -1; g.sel_c = -1;
            api->cb_answer(ctx, "", 0);
            render_game(ctx, api, g);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }

        if (clicked.color == g.turn) {
            g.sel_r = row; g.sel_c = col;
            api->cb_answer(ctx, "", 0);
            render_game(ctx, api, g);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            return;
        }

        auto legal = approved_moves(g, g.sel_r, g.sel_c, g.selected_card, g.turn);
        bool ok = false;
        for (const auto& p : legal) {
            if (p.first == row && p.second == col) { ok = true; break; }
        }
        if (!ok) {
            api->cb_answer(ctx, en ? "Illegal move for this card" : "Ты не можешь сделать ход на эту клетку.", 1);
            return;
        }

        // Выполняем ход и меняем карту с запасной
        g.board[row][col] = g.board[g.sel_r][g.sel_c];
        g.board[g.sel_r][g.sel_c] = {0, 0};
        int* hand = (g.turn == 1) ? g.white_hand : g.black_hand;
        int played = g.selected_card;
        if (hand[0] == played) hand[0] = g.spare_card;
        else if (hand[1] == played) hand[1] = g.spare_card;
        g.spare_card = played;

        g.selected_card = -1;
        g.sel_r = -1; g.sel_c = -1;

        int w = check_winner(g);
        if (w != 0) {
            g.finished = true;
            g.winner = w;
            api->cb_answer(ctx, en ? "🏆 Victory!" : "🏆 Победа!", 1);
            render_game(ctx, api, g);
            api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
            g_games.erase(it);
            return;
        }

        g.turn = (g.turn == 1) ? 2 : 1;
        api->cb_answer(ctx, "", 0);
        render_game(ctx, api, g);
        api->c_edit_message(ctx, cid, mid, KOTO_NO_LINK_PREVIEW);
    }
}

static const koto_command COMMANDS[] = {
    {"ot",     &cmd_ot,     KOTO_LEVEL_ALL, "[ru] Начать дуэль в Onitama (реплай / @username / ID) [en] Start an Onitama duel (reply / @username / ID)", "[@user | id]"},
    {"othelp", &cmd_othelp, KOTO_LEVEL_ALL, "[ru] Показать правила игры Onitama [en] Show Onitama rules", nullptr},
};

static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    MODULE_NAME,
    "[ru] Onitama — дуэльная стратегия 5×5 с 16 картами ходов и инлайн-полем. [en] Onitama — 2-player 5×5 strategy board game with 16 movement cards.",
    MODULE_VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    nullptr, 0,
    &on_callback,
    nullptr, 0,
    "https://github.com/AresUser1/KoteModules/blob/main/src/onitama.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void) {
    return &MODULE;
}
