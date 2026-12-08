// mazegame.cpp
// Модуль "Лабиринт" (Maze Game v5.1) для Kotogram (C++ ABI 3, .so)
// Портировано из MazeGame.py v5.1 (by Killu / @dubai_ip) для Kotogram (by kote).
// • Премиум-эмодзи лабиринта (стена, проход, огонь, лягушка Пепе 🐸, игрок 1 👾, игрок 2 🫥)
// • Одиночный режим и кооператив на двоих (.maze + реплай): второй игрок спавнится рядом с первым
// • Финиш (🐸) на расстоянии >= 7 клеток от обоих игроков, проверка столкновения игроков (occupied)
// • Настройки в .cfg: maze_width, wall_fire_percent, view_size_single (6), view_size_multi (7)
// • Поддержка RU / EN локализации

#include "module_abi.h"
#include "nlohmann/json.hpp"
using json = nlohmann::json;

#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <random>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr const char* VERSION = "5.1.0";

// Кастомные Telegram Premium эмодзи из MazeGame.py v5.1
constexpr long long EMOJI_WALL       = 5231249189907761291LL; // ⬛️
constexpr long long EMOJI_PATH       = 5231229729410943257LL; // ⬜️
constexpr long long EMOJI_FIRE       = 5231269182980525488LL; // 🔥
constexpr long long EMOJI_FROG       = 5424605383463316658LL; // 🐸 (финиш на карте)
constexpr long long EMOJI_P1         = 5424900241558121200LL; // 👾
constexpr long long EMOJI_P2         = 5424662253125278534LL; // 🫥
constexpr long long EMOJI_TITLE_FROG = 5886486492892630446LL; // 🐸 (в заголовке)

enum CellType {
    CELL_WALL   = 0,
    CELL_PATH   = 1,
    CELL_FIRE   = 2,
    CELL_FINISH = 3
};

struct Pos {
    int r = 0;
    int c = 0;
    bool operator==(const Pos& o) const { return r == o.r && c == o.c; }
    bool operator!=(const Pos& o) const { return !(*this == o); }
};

struct MazeConfig {
    int maze_width        = 10; // чётное округляется до нечётного (10 -> 11)
    int wall_fire_percent = 15; // 0..100
    int view_size_single  = 6;
    int view_size_multi   = 7;
};

struct Game {
    std::string id;
    int64_t chat_id = 0;
    int64_t msg_id  = 0;
    int64_t p1_id   = 0;
    int64_t p2_id   = 0;
    std::string p1_name;
    std::string p2_name;

    int rows = 11;
    int cols = 11;
    int wall_fire_percent = 15;
    int view_size = 6;
    std::vector<std::vector<int>> grid; // CellType

    Pos start_pos{1, 1};
    Pos finish_pos{9, 9};
    Pos p1_pos{1, 1};
    Pos p2_pos{1, 3};

    int turn = 1;           // 1 = p1, 2 = p2
    int view_player = 1;    // от чьего лица рисуем viewport
    int steps = 0;          // общий счётчик шагов (как в MazeGame v5.1)

    bool is_multiplayer = false;
    bool is_finished = false;
    bool is_start_screen = true;
    int winner = 0;         // 0 = проигрыш/ничья, 1 = p1, 2 = p2
    std::string last_status;
    std::string end_reason;
    time_t last_active = 0;
};

std::mutex g_mutex;
static int g_game_seq = 100;
std::unordered_map<std::string, Game> g_games_by_id;
std::unordered_map<int64_t, std::string> g_chat_to_game;

inline long long normalize_cid(long long cid) {
    if (cid > 1000000000LL && cid < 1000000000000LL) return -1000000000000LL - cid;
    return cid;
}

inline long long bare_cid(long long cid) {
    if (cid < -1000000000000LL) return -cid - 1000000000000LL;
    return cid;
}

MazeConfig load_config(koto_ctx* ctx, const koto_api* api) {
    MazeConfig c;
    if (!api || !api->cfg_get) return c;
    char buf[64] = {0};
    if (api->cfg_get(ctx, "maze_width", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        c.maze_width = std::clamp(std::atoi(buf), 7, 25);
    }
    buf[0] = '\0';
    if (api->cfg_get(ctx, "wall_fire_percent", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        c.wall_fire_percent = std::clamp(std::atoi(buf), 0, 100);
    }
    buf[0] = '\0';
    if (api->cfg_get(ctx, "view_size_single", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        c.view_size_single = std::clamp(std::atoi(buf), 3, 11);
    }
    buf[0] = '\0';
    if (api->cfg_get(ctx, "view_size_multi", buf, sizeof(buf) - 1) > 0 && buf[0]) {
        c.view_size_multi = std::clamp(std::atoi(buf), 3, 11);
    }
    return c;
}

void save_maze_game_db(koto_ctx* ctx, const koto_api* api, const Game& g) {
    if (!api || !api->db_set) return;
    try {
        json j;
        j["id"] = g.id;
        j["chat_id"] = g.chat_id;
        j["msg_id"] = g.msg_id;
        j["p1_id"] = g.p1_id;
        j["p1_name"] = g.p1_name;
        j["p2_id"] = g.p2_id;
        j["p2_name"] = g.p2_name;
        j["is_multiplayer"] = g.is_multiplayer;
        j["is_finished"] = g.is_finished;
        j["is_start_screen"] = g.is_start_screen;
        j["turn"] = g.turn;
        j["view_player"] = g.view_player;
        j["winner"] = g.winner;
        j["last_status"] = g.last_status;
        j["end_reason"] = g.end_reason;
        j["rows"] = g.rows;
        j["cols"] = g.cols;
        j["wall_fire_percent"] = g.wall_fire_percent;
        j["view_size"] = g.view_size;
        j["steps"] = g.steps;
        j["start_pos"] = {g.start_pos.r, g.start_pos.c};
        j["finish_pos"] = {g.finish_pos.r, g.finish_pos.c};
        j["p1_pos"] = {g.p1_pos.r, g.p1_pos.c};
        j["p2_pos"] = {g.p2_pos.r, g.p2_pos.c};
        j["grid"] = g.grid;
        std::string s = j.dump();
        api->db_set(ctx, ("mzg_g:" + g.id).c_str(), s.c_str());
        if (g.chat_id != 0) api->db_set(ctx, ("mzg_act:" + std::to_string(g.chat_id)).c_str(), g.id.c_str());
        if (g.p1_id != 0) api->db_set(ctx, ("mzg_act:" + std::to_string(g.p1_id)).c_str(), g.id.c_str());
    } catch (...) {}
}

bool load_maze_game_db(koto_ctx* ctx, const koto_api* api, const std::string& gid, Game& out) {
    if (!api || !api->db_get || gid.empty()) return false;
    std::string buf(32768, '\0');
    int n = api->db_get(ctx, ("mzg_g:" + gid).c_str(), buf.data(), (int)buf.size() - 1);
    if (n <= 0) return false;
    buf.resize(n);
    try {
        json j = json::parse(buf);
        out.id = j.value("id", gid);
        out.chat_id = j.value("chat_id", (int64_t)0);
        out.msg_id = j.value("msg_id", (int64_t)0);
        out.p1_id = j.value("p1_id", (int64_t)0);
        out.p1_name = j.value("p1_name", std::string());
        out.p2_id = j.value("p2_id", (int64_t)0);
        out.p2_name = j.value("p2_name", std::string());
        out.is_multiplayer = j.value("is_multiplayer", false);
        out.is_finished = j.value("is_finished", false);
        out.is_start_screen = j.value("is_start_screen", false);
        out.turn = j.value("turn", 1);
        out.view_player = j.value("view_player", 1);
        out.winner = j.value("winner", 0);
        out.last_status = j.value("last_status", std::string());
        out.end_reason = j.value("end_reason", std::string());
        out.rows = j.value("rows", 11);
        out.cols = j.value("cols", 11);
        out.wall_fire_percent = j.value("wall_fire_percent", 15);
        out.view_size = j.value("view_size", out.is_multiplayer ? 7 : 6);
        out.steps = j.value("steps", 0);
        if (j.contains("start_pos") && j["start_pos"].is_array() && j["start_pos"].size() == 2)
            out.start_pos = {j["start_pos"][0].get<int>(), j["start_pos"][1].get<int>()};
        if (j.contains("finish_pos") && j["finish_pos"].is_array() && j["finish_pos"].size() == 2)
            out.finish_pos = {j["finish_pos"][0].get<int>(), j["finish_pos"][1].get<int>()};
        if (j.contains("p1_pos") && j["p1_pos"].is_array() && j["p1_pos"].size() == 2)
            out.p1_pos = {j["p1_pos"][0].get<int>(), j["p1_pos"][1].get<int>()};
        if (j.contains("p2_pos") && j["p2_pos"].is_array() && j["p2_pos"].size() == 2)
            out.p2_pos = {j["p2_pos"][0].get<int>(), j["p2_pos"][1].get<int>()};
        if (j.contains("grid") && j["grid"].is_array())
            out.grid = j["grid"].get<std::vector<std::vector<int>>>();
        out.last_active = time(nullptr);
        return !out.grid.empty();
    } catch (...) {
        return false;
    }
}

Game* find_maze_game(const std::string& target_id, long long cid, long long sender,
                     koto_ctx* ctx = nullptr, const koto_api* api = nullptr) {
    if (!target_id.empty()) {
        auto it = g_games_by_id.find(target_id);
        if (it != g_games_by_id.end()) return &it->second;
        if (ctx && api) {
            Game loaded;
            if (load_maze_game_db(ctx, api, target_id, loaded)) {
                g_games_by_id[target_id] = loaded;
                return &g_games_by_id[target_id];
            }
        }
    }
    if (cid != 0) {
        for (long long cand : {cid, normalize_cid(cid), bare_cid(cid)}) {
            auto it = g_chat_to_game.find(cand);
            if (it != g_chat_to_game.end()) {
                auto git = g_games_by_id.find(it->second);
                if (git != g_games_by_id.end()) return &git->second;
            }
        }
        if (ctx && api && api->db_get) {
            char buf[64] = {0};
            if (api->db_get(ctx, ("mzg_act:" + std::to_string(cid)).c_str(), buf, sizeof(buf) - 1) > 0 && buf[0]) {
                Game loaded;
                if (load_maze_game_db(ctx, api, buf, loaded)) {
                    g_games_by_id[buf] = loaded;
                    g_chat_to_game[cid] = buf;
                    return &g_games_by_id[buf];
                }
            }
        }
    }
    if (sender != 0) {
        for (long long cand : {sender, normalize_cid(sender), bare_cid(sender)}) {
            auto it = g_chat_to_game.find(cand);
            if (it != g_chat_to_game.end()) {
                auto git = g_games_by_id.find(it->second);
                if (git != g_games_by_id.end()) return &git->second;
            }
        }
    }
    return nullptr;
}

// ── Генератор лабиринта v5.1 (DFS + близкий спавн P2 + далёкий финиш 🐸) ──────

inline bool in_bounds(int r, int c, int rows, int cols) {
    return r >= 0 && r < rows && c >= 0 && c < cols;
}

void carve_passages(std::vector<std::vector<int>>& grid, int r, int c, int rows, int cols, std::mt19937& rng) {
    int dirs[4][2] = {{0, 2}, {2, 0}, {0, -2}, {-2, 0}};
    for (int i = 3; i > 0; --i) {
        std::uniform_int_distribution<int> dist(0, i);
        std::swap(dirs[i], dirs[dist(rng)]);
    }
    for (int i = 0; i < 4; ++i) {
        int nr = r + dirs[i][0];
        int nc = c + dirs[i][1];
        if (in_bounds(nr, nc, rows, cols) && grid[nr][nc] == CELL_WALL) {
            grid[r + dirs[i][0] / 2][c + dirs[i][1] / 2] = CELL_PATH;
            grid[nr][nc] = CELL_PATH;
            carve_passages(grid, nr, nc, rows, cols, rng);
        }
    }
}

int count_passage_neighbors(const std::vector<std::vector<int>>& grid, int r, int c, int rows, int cols) {
    int cnt = 0;
    const int dirs[4][2] = {{0, 2}, {2, 0}, {0, -2}, {-2, 0}};
    for (auto& d : dirs) {
        int nr = r + d[0], nc = c + d[1];
        if (in_bounds(nr, nc, rows, cols) && grid[nr][nc] == CELL_PATH) ++cnt;
    }
    return cnt;
}

bool find_nearby_passage(const std::vector<std::vector<int>>& grid, int rows, int cols,
                         Pos pos, int min_dist, int max_dist, std::mt19937& rng, Pos& out) {
    struct Cand { int d; Pos p; };
    std::vector<Cand> cands;
    for (int dr = -max_dist; dr <= max_dist; ++dr) {
        for (int dc = -max_dist; dc <= max_dist; ++dc) {
            if (dr == 0 && dc == 0) continue;
            int d = std::abs(dr) + std::abs(dc);
            if (d < min_dist || d > max_dist) continue;
            int nr = pos.r + dr, nc = pos.c + dc;
            if (in_bounds(nr, nc, rows, cols) && grid[nr][nc] == CELL_PATH) {
                cands.push_back({d, {nr, nc}});
            }
        }
    }
    if (cands.empty()) return false;
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    int best_d = cands[0].d;
    std::vector<Pos> closest;
    for (const auto& c : cands) {
        if (c.d == best_d) closest.push_back(c.p);
    }
    std::uniform_int_distribution<size_t> dist(0, closest.size() - 1);
    out = closest[dist(rng)];
    return true;
}

Game generate_new_maze(int64_t chat_id, int64_t p1_id, const std::string& p1_name,
                       int64_t p2_id, const std::string& p2_name, const MazeConfig& cfg, int override_size = 0) {
    int size = (override_size > 0) ? override_size : cfg.maze_width;
    if (size < 7) size = 7;
    if (size > 25) size = 25;
    if (size % 2 == 0) size++;

    std::random_device rd;
    std::mt19937 rng(rd() ^ static_cast<unsigned int>(time(nullptr) ^ (chat_id << 4)));

    Game g;
    g.id = "mzg_" + std::to_string(++g_game_seq) + "_" + std::to_string(time(nullptr) % 10000);
    g.chat_id = chat_id;
    g.p1_id = p1_id;
    g.p1_name = p1_name;
    g.p2_id = p2_id;
    g.p2_name = p2_name;
    g.is_multiplayer = (p2_id != 0 && p2_id != p1_id);
    g.rows = size;
    g.cols = size;
    g.wall_fire_percent = cfg.wall_fire_percent;
    g.view_size = g.is_multiplayer ? cfg.view_size_multi : cfg.view_size_single;
    g.last_active = time(nullptr);
    g.grid.assign(size, std::vector<int>(size, CELL_WALL));

    // Случайная нечётная стартовая точка для DFS
    int odd_count = size / 2;
    std::uniform_int_distribution<int> odd_dist(0, odd_count - 1);
    int sr = 1 + odd_dist(rng) * 2;
    int sc = 1 + odd_dist(rng) * 2;
    g.grid[sr][sc] = CELL_PATH;
    carve_passages(g.grid, sr, sc, size, size, rng);

    std::vector<Pos> passages;
    for (int r = 1; r < size; r += 2) {
        for (int c = 1; c < size; c += 2) {
            if (g.grid[r][c] == CELL_PATH) passages.push_back({r, c});
        }
    }

    std::vector<Pos> good_starts;
    for (const auto& p : passages) {
        if (count_passage_neighbors(g.grid, p.r, p.c, size, size) >= 2) good_starts.push_back(p);
    }
    if (!good_starts.empty()) {
        std::uniform_int_distribution<size_t> d(0, good_starts.size() - 1);
        g.start_pos = good_starts[d(rng)];
    } else if (!passages.empty()) {
        std::uniform_int_distribution<size_t> d(0, passages.size() - 1);
        g.start_pos = passages[d(rng)];
    } else {
        g.start_pos = {1, 1};
    }
    g.p1_pos = g.start_pos;

    // Второй игрок спавнится РЯДОМ с первым (как в MazeGame.py v5.1)
    if (g.is_multiplayer) {
        Pos p2p;
        if (find_nearby_passage(g.grid, size, size, g.start_pos, 1, 2, rng, p2p)) {
            g.p2_pos = p2p;
        } else if (find_nearby_passage(g.grid, size, size, g.start_pos, 3, 4, rng, p2p)) {
            g.p2_pos = p2p;
        } else {
            std::vector<Pos> others;
            for (const auto& p : passages) if (p != g.start_pos) others.push_back(p);
            if (!others.empty()) {
                std::uniform_int_distribution<size_t> d(0, others.size() - 1);
                g.p2_pos = others[d(rng)];
            } else {
                g.p2_pos = g.start_pos;
            }
        }
    }

    // Финиш (🐸) на расстоянии >= 7 от обоих игроков
    auto collect_finish = [&](bool check_p2, int min_d) {
        std::vector<Pos> res;
        for (const auto& p : passages) {
            if (p == g.start_pos) continue;
            if (g.is_multiplayer && p == g.p2_pos) continue;
            int d1 = std::abs(p.r - g.start_pos.r) + std::abs(p.c - g.start_pos.c);
            if (d1 < min_d) continue;
            if (check_p2 && g.is_multiplayer) {
                int d2 = std::abs(p.r - g.p2_pos.r) + std::abs(p.c - g.p2_pos.c);
                if (d2 < min_d) continue;
            }
            res.push_back(p);
        }
        return res;
    };

    auto fcands = collect_finish(true, 7);
    if (fcands.empty()) fcands = collect_finish(false, 7);
    if (!fcands.empty()) {
        std::uniform_int_distribution<size_t> d(0, fcands.size() - 1);
        g.finish_pos = fcands[d(rng)];
    } else {
        int max_d = -1;
        Pos best = {size - 2, size - 2};
        for (const auto& p : passages) {
            if (p == g.start_pos) continue;
            if (g.is_multiplayer && p == g.p2_pos) continue;
            int d = std::abs(p.r - g.start_pos.r) + std::abs(p.c - g.start_pos.c);
            if (d > max_d) { max_d = d; best = p; }
        }
        g.finish_pos = best;
    }
    g.grid[g.finish_pos.r][g.finish_pos.c] = CELL_FINISH;

    // Огонь на внутренних стенах (wall_fire_percent %, по умолчанию 15%)
    std::vector<Pos> walls;
    for (int r = 1; r < size - 1; ++r) {
        for (int c = 1; c < size - 1; ++c) {
            if (g.grid[r][c] == CELL_WALL) walls.push_back({r, c});
        }
    }
    std::shuffle(walls.begin(), walls.end(), rng);
    int fire_count = (int)(walls.size() * cfg.wall_fire_percent / 100);
    for (int i = 0; i < fire_count && i < (int)walls.size(); ++i) {
        g.grid[walls[i].r][walls[i].c] = CELL_FIRE;
    }

    return g;
}

// ── Отрисовка поля с кастомными премиум-эмодзи ───────────────────────────────

void append_player_mention(koto_ctx* ctx, const koto_api* api, int64_t uid, const std::string& name) {
    if (uid > 0 && api->c_url) {
        std::string url = "tg://user?id=" + std::to_string(uid);
        api->c_url(ctx, name.c_str(), url.c_str());
    } else {
        api->c_fmt(ctx, name.c_str(), KOTO_ENT_BOLD);
    }
}

void append_maze_grid(koto_ctx* ctx, const koto_api* api, const Game& g) {
    Pos center = (g.view_player == 2 && g.is_multiplayer) ? g.p2_pos : g.p1_pos;
    int vs = std::clamp(g.view_size, 3, 11);
    int half = vs / 2;
    int top, bottom, left, right;
    if (vs % 2 == 1) {
        top = center.r - half;
        bottom = center.r + half;
        left = center.c - half;
        right = center.c + half;
    } else {
        top = center.r - half + 1;
        bottom = center.r + half;
        left = center.c - half + 1;
        right = center.c + half;
    }

    for (int r = top; r <= bottom; ++r) {
        for (int c = left; c <= right; ++c) {
            if (r < 0 || r >= g.rows || c < 0 || c >= g.cols) {
                api->c_emoji(ctx, "⬛️", EMOJI_WALL);
                continue;
            }
            Pos cur{r, c};
            if (cur == g.p1_pos) {
                api->c_emoji(ctx, "👾", EMOJI_P1);
            } else if (g.is_multiplayer && cur == g.p2_pos) {
                api->c_emoji(ctx, "🫥", EMOJI_P2);
            } else if (cur == g.finish_pos) {
                api->c_emoji(ctx, "🐸", EMOJI_FROG);
            } else if (g.grid[r][c] == CELL_FIRE) {
                api->c_emoji(ctx, "🔥", EMOJI_FIRE);
            } else if (g.grid[r][c] == CELL_PATH) {
                api->c_emoji(ctx, "⬜️", EMOJI_PATH);
            } else {
                api->c_emoji(ctx, "⬛️", EMOJI_WALL);
            }
        }
        if (r < bottom) api->c_text(ctx, "\n");
    }
}

void render_game_message(koto_ctx* ctx, const koto_api* api, const Game& g) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    api->c_reset(ctx);

    if (g.is_finished) {
        if (g.winner == 1 || g.winner == 2) {
            api->c_emoji(ctx, "🐸", EMOJI_TITLE_FROG);
            api->c_text(ctx, " ");
            if (g.is_multiplayer) {
                int64_t wid = (g.winner == 1) ? g.p1_id : g.p2_id;
                const std::string& wname = (g.winner == 1) ? g.p1_name : g.p2_name;
                append_player_mention(ctx, api, wid, wname);
                api->c_text(ctx, en ? " saved the frog! Victory!\n" : " спас лягушку! Победа!\n");
                api->c_fmt(ctx, en ? "Total steps: " : "Всего шагов: ", KOTO_ENT_BOLD);
            } else {
                api->c_text(ctx, en ? "You saved the frog! Victory!\n" : "Ты спас лягушку! Победа!\n");
                api->c_fmt(ctx, en ? "Steps: " : "Шагов: ", KOTO_ENT_BOLD);
            }
            api->c_fmt(ctx, std::to_string(g.steps).c_str(), KOTO_ENT_UNDERLINE);
            api->c_text(ctx, "\n\n");
        } else {
            api->c_text(ctx, g.end_reason.c_str());
            api->c_text(ctx, "\n\n");
        }
    } else if (g.is_start_screen) {
        api->c_emoji(ctx, "🐸", EMOJI_TITLE_FROG);
        api->c_text(ctx, " ");
        if (g.is_multiplayer) {
            api->c_fmt(ctx, en ? "Save Pepe the frog together!\n" : "Спасите лягушку Пепе вместе!\n", KOTO_ENT_BOLD);
            append_player_mention(ctx, api, g.p1_id, g.p1_name);
            api->c_text(ctx, en ? " and " : " и ");
            append_player_mention(ctx, api, g.p2_id, g.p2_name);
            api->c_text(ctx, en ? " start nearby\nTurn: " : " начинают рядом\nХод игрока ");
            append_player_mention(ctx, api, g.turn == 1 ? g.p1_id : g.p2_id, g.turn == 1 ? g.p1_name : g.p2_name);
            api->c_text(ctx, (std::string(en ? "\nSteps: " : "\nШагов: ") + std::to_string(g.steps) + "\n").c_str());
        } else {
            api->c_fmt(ctx, en ? "Save Pepe the frog!\n" : "Спаси лягушку Пепе!\n", KOTO_ENT_BOLD);
            api->c_text(ctx, en ? "You play as " : "Ты играешь за ");
            api->c_emoji(ctx, "👾", EMOJI_P1);
            api->c_text(ctx, en ? "\nMove with buttons and avoid " : "\nХоди кнопками и не наступай на ");
            api->c_emoji(ctx, "🔥", EMOJI_FIRE);
            api->c_text(ctx, "\n\n");
            api->c_fmt(ctx, en ? "Steps: " : "Шагов: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, std::to_string(g.steps).c_str(), KOTO_ENT_UNDERLINE);
            api->c_text(ctx, "\n");
        }
        // Легенда (doc из v5.1)
        api->c_text(ctx, "\n");
        api->c_emoji(ctx, "👾", EMOJI_P1);
        api->c_text(ctx, en ? " – player 1\n" : " – игрок 1\n");
        api->c_emoji(ctx, "🫥", EMOJI_P2);
        api->c_text(ctx, en ? " – player 2\n\n" : " – игрок 2\n\n");
        api->c_emoji(ctx, "🔥", EMOJI_FIRE);
        api->c_text(ctx, en ? " – fire (lose)\n" : " – огонь (проигрыш)\n");
        api->c_emoji(ctx, "🐸", EMOJI_FROG);
        api->c_text(ctx, en ? " – finish (win)\n\n" : " – финиш (победа)\n\n");
    } else {
        if (g.is_multiplayer) {
            api->c_text(ctx, en ? "Current turn: " : "Сейчас ходит ");
            append_player_mention(ctx, api, g.turn == 1 ? g.p1_id : g.p2_id, g.turn == 1 ? g.p1_name : g.p2_name);
            api->c_text(ctx, "\n\n");
            api->c_fmt(ctx, en ? "Steps: " : "Шагов: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, std::to_string(g.steps).c_str(), KOTO_ENT_UNDERLINE);
            api->c_text(ctx, "\n\n");
        } else {
            if (!g.last_status.empty()) {
                api->c_fmt(ctx, g.last_status.c_str(), KOTO_ENT_BOLD);
                api->c_text(ctx, "\n\n");
            }
            api->c_fmt(ctx, en ? "Steps: " : "Шагов: ", KOTO_ENT_BOLD);
            api->c_fmt(ctx, std::to_string(g.steps).c_str(), KOTO_ENT_UNDERLINE);
            api->c_text(ctx, "\n\n");
        }
    }

    append_maze_grid(ctx, api, g);

    // Инлайн-кнопки (как в MazeGame.py v5.1 + Сдаться / Новая игра)
    std::string gid = g.id.empty() ? std::to_string(g.chat_id) : g.id;
    if (!g.is_finished) {
        api->c_button(ctx, "🔼", ("mzg:m:-1:0:" + gid).c_str(), 1);
        api->c_button(ctx, "◀️", ("mzg:m:0:-1:" + gid).c_str(), 1);
        api->c_button(ctx, "▶️", ("mzg:m:0:1:" + gid).c_str(), 0);
        api->c_button(ctx, "🔽", ("mzg:m:1:0:" + gid).c_str(), 1);
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "🏳️ Surrender" : "🏳️ Сдаться", ("mzg:s:" + gid).c_str(), 1, KOTO_BTN_DANGER, 0);
        } else {
            api->c_button(ctx, en ? "🏳️ Surrender" : "🏳️ Сдаться", ("mzg:s:" + gid).c_str(), 1);
        }
    } else {
        if (api->c_button_ex) {
            api->c_button_ex(ctx, en ? "🔄 New game" : "🔄 Новая игра", ("mzg:n:" + gid).c_str(), 1, KOTO_BTN_SUCCESS, 0);
        } else {
            api->c_button(ctx, en ? "🔄 New game" : "🔄 Новая игра", ("mzg:n:" + gid).c_str(), 1);
        }
    }
}

// ── Логика движения v5.1 ────────────────────────────────────────────────────

void apply_move(koto_ctx* ctx, const koto_api* api, Game& g, int player_num, int dr, int dc, long long mid) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    Pos& pos = (player_num == 1) ? g.p1_pos : g.p2_pos;
    Pos other_pos = (player_num == 1) ? g.p2_pos : g.p1_pos;
    g.is_start_screen = false;
    g.view_player = player_num;

    int nr = pos.r + dr;
    int nc = pos.c + dc;

    if (nr < 0 || nr >= g.rows || nc < 0 || nc >= g.cols) {
        g.last_status = en ? "You can't move there!" : "Туда нельзя ходить!";
        api->cb_answer(ctx, g.last_status.c_str(), 0);
    } else if (g.grid[nr][nc] == CELL_WALL) {
        g.last_status = en ? "Can't move there, wall!" : "Не можешь походить, стена!";
        api->cb_answer(ctx, g.last_status.c_str(), 0);
    } else if (g.is_multiplayer && nr == other_pos.r && nc == other_pos.c) {
        g.last_status = en ? "Another player is already there!" : "Там уже другой игрок!";
        api->cb_answer(ctx, g.last_status.c_str(), 0);
    } else if (g.grid[nr][nc] == CELL_FIRE) {
        g.is_finished = true;
        g.winner = 0;
        if (g.is_multiplayer) {
            const std::string& pname = (player_num == 1) ? g.p1_name : g.p2_name;
            g.end_reason = en ? (pname + " stepped on fire... you lost...")
                              : (pname + " наступил на огонь... вы проиграли...");
        } else {
            g.end_reason = en ? "👾 stepped on fire... you lost..."
                              : "👾 наступил на огонь... ты проиграл...";
        }
        api->cb_answer(ctx, g.end_reason.c_str(), 1);
    } else if (g.grid[nr][nc] == CELL_FINISH || (nr == g.finish_pos.r && nc == g.finish_pos.c)) {
        g.is_finished = true;
        g.winner = player_num;
        api->cb_answer(ctx, en ? "🐸 Victory!" : "🐸 Победа!", 1);
    } else {
        pos.r = nr;
        pos.c = nc;
        g.steps++;
        if (g.is_multiplayer) {
            g.turn = (g.turn == 1) ? 2 : 1;
        }
        g.last_status = en ? "Move made" : "Ход сделан";
        api->cb_answer(ctx, "", 0);
    }

    save_maze_game_db(ctx, api, g);
    render_game_message(ctx, api, g);
    long long target_chat = (g.chat_id != 0) ? g.chat_id : api->chat_id(ctx);
    long long target_mid = (mid != 0) ? mid : g.msg_id;
    api->c_edit_message(ctx, target_chat, target_mid, 0);
}

// ── Команды .maze / .mg / .mazegame / .лабиринт ─────────────────────────────

void cmd_maze(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id(ctx);
    long long sender = api->sender_id(ctx);
    if (cid == 0) cid = sender;

    int override_size = 0;
    if (api->cmd_args) {
        const char* a = api->cmd_args(ctx);
        if (a && a[0]) {
            int s = std::atoi(a);
            if (s >= 7 && s <= 25) override_size = s;
        }
    }

    char p1_buf[64] = {0};
    if (api->user_first_name && api->user_first_name(ctx, sender, p1_buf, sizeof(p1_buf) - 1) > 0 && p1_buf[0]) {
        // ok
    } else if (api->user_name(ctx, sender, p1_buf, sizeof(p1_buf) - 1) <= 0 || !p1_buf[0]) {
        snprintf(p1_buf, sizeof(p1_buf), en ? "Player %lld" : "Игрок %lld", (sender > 0 ? sender : -sender) % 10000);
    }

    long long p2_id = 0;
    char p2_buf[64] = {0};
    if (api->reply_sender_id) p2_id = api->reply_sender_id(ctx);
    if (p2_id != 0 && p2_id != sender) {
        if (api->user_first_name && api->user_first_name(ctx, p2_id, p2_buf, sizeof(p2_buf) - 1) > 0 && p2_buf[0]) {
            // ok
        } else if (api->user_name(ctx, p2_id, p2_buf, sizeof(p2_buf) - 1) <= 0 || !p2_buf[0]) {
            snprintf(p2_buf, sizeof(p2_buf), en ? "Player %lld" : "Игрок %lld", (p2_id > 0 ? p2_id : -p2_id) % 10000);
        }
    } else {
        p2_id = 0;
    }

    MazeConfig cfg = load_config(ctx, api);
    Game g = generate_new_maze(cid, sender, p1_buf, p2_id, p2_buf, cfg, override_size);

    save_maze_game_db(ctx, api, g);
    render_game_message(ctx, api, g);

    if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
    else api->c_reply(ctx, 0);

    int64_t cmd_mid = api->msg_id(ctx);
    g.msg_id = (cmd_mid > 0) ? (cmd_mid + 1) : 0;

    std::lock_guard<std::mutex> lock(g_mutex);
    save_maze_game_db(ctx, api, g);
    g_games_by_id[g.id] = g;
    g_chat_to_game[cid] = g.id;
    g_chat_to_game[normalize_cid(cid)] = g.id;
    g_chat_to_game[bare_cid(cid)] = g.id;
    if (sender != 0) g_chat_to_game[sender] = g.id;
}

void cmd_mazestop(koto_ctx* ctx, const koto_api* api) {
    bool en = koto_is_lang_en(ctx, api) != 0;
    long long cid = api->chat_id(ctx);
    long long sender = api->sender_id(ctx);
    if (cid == 0) cid = sender;

    std::lock_guard<std::mutex> lock(g_mutex);
    Game* gp = find_maze_game("", cid, sender, ctx, api);
    if (!gp || gp->is_finished) {
        api->c_reset(ctx);
        api->c_fmt(ctx, en ? "⚠️ No active Maze game." : "⚠️ Нет активной игры в Лабиринт.", KOTO_ENT_ITALIC);
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
        return;
    }

    Game& g = *gp;
    g.is_finished = true;
    g.winner = 0;
    g.end_reason = en ? "🏳️ The game was stopped." : "🏳️ Игра была остановлена.";

    save_maze_game_db(ctx, api, g);
    render_game_message(ctx, api, g);

    if (g.msg_id != 0) {
        int64_t target_chat = (g.chat_id != 0 && g.chat_id != cid) ? g.chat_id : 0;
        api->c_edit_message(ctx, target_chat, g.msg_id, 0);
    } else {
        if (api->is_outgoing(ctx)) api->c_edit(ctx, 0);
        else api->c_reply(ctx, 0);
    }
}

// ── Callback Handler для inline-кнопок ─────────────────────────────────────

void on_callback(koto_ctx* ctx, const koto_api* api) {
    const char* raw_data = api->cb_data(ctx);
    if (!raw_data || std::strncmp(raw_data, "mzg:", 4) != 0) return;
    bool en = koto_is_lang_en(ctx, api) != 0;

    std::string data = raw_data;
    long long cid = api->chat_id(ctx);
    long long mid = api->cb_message_id(ctx);
    long long sender = api->sender_id(ctx);

    std::string target_id;
    int move_dr = 0, move_dc = 0;

    if (data.rfind("mzg:m:", 0) == 0) {
        size_t p1 = 6;
        size_t p2 = data.find(':', p1);
        if (p2 != std::string::npos) {
            size_t p3 = data.find(':', p2 + 1);
            if (p3 != std::string::npos) {
                try {
                    move_dr = std::stoi(data.substr(p1, p2 - p1));
                    move_dc = std::stoi(data.substr(p2 + 1, p3 - (p2 + 1)));
                    target_id = data.substr(p3 + 1);
                } catch (...) {}
            }
        }
    } else if (data.rfind("mzg:s:", 0) == 0 || data.rfind("mzg:n:", 0) == 0) {
        target_id = data.substr(6);
    }

    std::unique_lock<std::mutex> lock(g_mutex);
    Game* gp = find_maze_game(target_id, cid, sender, ctx, api);
    if (!gp) {
        api->cb_answer(ctx, en ? "Game not found" : "Игра не найдена", 1);
        return;
    }

    Game& g = *gp;
    if (mid != 0) g.msg_id = mid;

    if (data.rfind("mzg:s:", 0) == 0) {
        if (g.is_finished) {
            api->cb_answer(ctx, en ? "Game already finished" : "Игра уже закончена", 1);
            return;
        }
        if (g.is_multiplayer) {
            if (sender != g.p1_id && sender != g.p2_id) {
                api->cb_answer(ctx, en ? "You are not in this game" : "Ты не участвуешь в этой игре", 1);
                return;
            }
            const std::string& pname = (sender == g.p1_id) ? g.p1_name : g.p2_name;
            g.end_reason = en ? ("🏳️ " + pname + " surrendered.") : ("🏳️ " + pname + " сдался(ась).");
        } else {
            if (sender != g.p1_id && sender != 0) {
                api->cb_answer(ctx, en ? "You are not in this game" : "Ты не участвуешь в этой игре", 1);
                return;
            }
            g.end_reason = en ? "🏳️ You surrendered." : "🏳️ Вы сдались.";
        }
        g.is_finished = true;
        g.winner = 0;
        api->cb_answer(ctx, en ? "🏳️ Surrendered!" : "🏳️ Сдались!", 0);
        save_maze_game_db(ctx, api, g);
        render_game_message(ctx, api, g);
        long long target_chat = (g.chat_id != 0) ? g.chat_id : api->chat_id(ctx);
        long long target_mid = (mid != 0) ? mid : g.msg_id;
        api->c_edit_message(ctx, target_chat, target_mid, 0);
        return;
    }

    if (data.rfind("mzg:n:", 0) == 0) {
        MazeConfig cfg = load_config(ctx, api);
        Game new_g = generate_new_maze(g.chat_id, g.p1_id, g.p1_name, g.p2_id, g.p2_name, cfg, g.rows);
        new_g.msg_id = mid;
        g = new_g;
        g_games_by_id[g.id] = g;
        g_chat_to_game[g.chat_id] = g.id;
        g_chat_to_game[normalize_cid(g.chat_id)] = g.id;
        g_chat_to_game[bare_cid(g.chat_id)] = g.id;
        if (g.p1_id != 0) g_chat_to_game[g.p1_id] = g.id;

        api->cb_answer(ctx, en ? "🔄 Maze rebuilt!" : "🔄 Лабиринт перестроен!", 0);
        save_maze_game_db(ctx, api, g);
        render_game_message(ctx, api, g);
        long long target_chat = (g.chat_id != 0) ? g.chat_id : api->chat_id(ctx);
        long long target_mid = (mid != 0) ? mid : g.msg_id;
        api->c_edit_message(ctx, target_chat, target_mid, 0);
        return;
    }

    if (data.rfind("mzg:m:", 0) == 0) {
        if (g.is_finished) {
            api->cb_answer(ctx, en ? "Game already finished" : "Игра уже закончена", 1);
            return;
        }
        int player_num = 0;
        if (sender == g.p1_id || (!g.is_multiplayer && sender == 0)) player_num = 1;
        else if (g.is_multiplayer && sender == g.p2_id) player_num = 2;

        if (player_num == 0) {
            api->cb_answer(ctx, en ? "You are not in this game" : "Ты не участвуешь в этой игре", 1);
            return;
        }
        if (player_num != g.turn) {
            api->cb_answer(ctx, en ? "Not your turn!" : "Сейчас не твой ход!", 1);
            return;
        }
        apply_move(ctx, api, g, player_num, move_dr, move_dc, mid);
        return;
    }
}

int on_watch(koto_ctx* ctx, const koto_api* api) {
    long long r_mid = api->reply_msg_id ? api->reply_msg_id(ctx) : 0;
    if (r_mid == 0) return 0;

    long long cid = api->chat_id(ctx);
    long long sender = api->sender_id(ctx);

    std::lock_guard<std::mutex> lock(g_mutex);
    Game* gp = find_maze_game("", cid, sender);
    if (gp && !gp->is_finished) {
        if (gp->msg_id == 0 || std::abs(gp->msg_id - r_mid) <= 15) {
            gp->msg_id = r_mid;
        }
    }
    return 0;
}

const koto_setting_field SETTINGS[] = {
    {"maze_width", "[ru] Размер лабиринта (по умолчанию 10, чётное округляется до нечётного) [en] Maze size (default 10, even rounds to odd)", KOTO_FIELD_INT, "10", nullptr},
    {"wall_fire_percent", "[ru] Процент внутренних стен, заменяемых на огонь (0-100) [en] Percent of inner walls replaced with fire (0-100)", KOTO_FIELD_INT, "15", nullptr},
    {"view_size_single", "[ru] Размер видимой области для одного игрока (по умолчанию 6) [en] Viewport size for single player (default 6)", KOTO_FIELD_INT, "6", nullptr},
    {"view_size_multi", "[ru] Размер видимой области для двух игроков (по умолчанию 7) [en] Viewport size for two players (default 7)", KOTO_FIELD_INT, "7", nullptr}
};

const koto_command COMMANDS[] = {
    {"maze", cmd_maze, KOTO_LEVEL_ALL, "[ru] Игра Лабиринт v5.1: одному или реплаем на игрока [en] Maze game v5.1: solo or reply to player", "[размер]"},
    {"mg", cmd_maze, KOTO_LEVEL_ALL, "[ru] Быстрый алиас для .maze [en] Fast alias for .maze", "[размер]"},
    {"mazegame", cmd_maze, KOTO_LEVEL_ALL, "[ru] Быстрый алиас для .maze [en] Fast alias for .maze", "[размер]"},
    {"лабиринт", cmd_maze, KOTO_LEVEL_ALL, "[ru] Быстрый алиас для .maze [en] Fast alias for .maze", "[размер]"},
    {"mazestop", cmd_mazestop, KOTO_LEVEL_ALL, "[ru] Завершить текущую игру в лабиринт [en] Stop active maze game", nullptr}
};

const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "mazegame",
    "[ru] Игра Лабиринт v5.1: спаси лягушку Пепе, огненные ловушки, одиночный режим и кооп на двоих с премиум-эмодзи. [en] Maze game v5.1: save Pepe the frog, fire traps, solo & 2-player co-op with premium emojis.",
    VERSION,
    26,
    0,
    COMMANDS,
    static_cast<int>(sizeof(COMMANDS) / sizeof(COMMANDS[0])),
    on_watch,
    KOTO_WATCH_INCOMING | KOTO_WATCH_OUTGOING,
    on_callback,
    SETTINGS,
    static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])),
    "https://github.com/AresUser1/KoteModules/blob/main/src/mazegame.cpp"
};

} // namespace

extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register() {
    return &MODULE;
}
