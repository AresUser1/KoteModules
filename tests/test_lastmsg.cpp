#include "module_abi.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <map>
#include <string>
#include <vector>

using json = nlohmann::json;

struct koto_ctx {
    std::string args;
    std::string composed;
    std::vector<int> composed_entities;
    std::vector<std::string> edit_log;
    std::vector<std::string> reply_log;

    long long origin_chat = -100111222333LL;
    int origin_chat_type = KOTO_CHAT_GROUP;
    long long me = 777LL;
    long long sender = 777LL;
    int outgoing = 1;
    int host_ver = 120;

    int edited = 0;
    int replied = 0;
    int deleted = 0;

    long long sent_file_chat = 0;
    std::string sent_file_name;
    std::string sent_file_content;
    std::string sent_file_caption;
    int sent_file_flags = 0;
    int send_bytes_calls = 0;

    std::vector<long long> history_requested_cids;
    std::vector<std::pair<long long, long long>> search_requests; // (chat_id, from_user_id)
    bool simulate_participants_fallback_bug = false;
    long long now_ts = 0;

    std::map<long long, std::string> chat_full_map;
    std::map<long long, std::string> user_full_map;
    std::map<long long, std::string> history_map;
    std::map<std::pair<long long, long long>, std::string> search_map;
    std::map<long long, std::string> participants_svc_map;
    std::map<std::string, long long> resolve_map;
};

static int checks = 0;
#define CHECK(x) do { \
    ++checks; \
    if (!(x)) { \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
        std::exit(1); \
    } \
} while (0)

static int copy_str(const std::string& src, char* buf, int buflen) {
    if (!buf || buflen <= 0) return 0;
    int n = static_cast<int>(src.size());
    if (n >= buflen) {
        std::memcpy(buf, src.data(), static_cast<size_t>(buflen - 1));
        buf[buflen - 1] = '\0';
        return n;
    }
    std::memcpy(buf, src.data(), static_cast<size_t>(n));
    buf[n] = '\0';
    return n;
}

static void reset_run(koto_ctx& ctx) {
    ctx.composed.clear();
    ctx.composed_entities.clear();
    ctx.edit_log.clear();
    ctx.reply_log.clear();
    ctx.edited = 0;
    ctx.replied = 0;
    ctx.deleted = 0;
    ctx.sent_file_chat = 0;
    ctx.sent_file_name.clear();
    ctx.sent_file_content.clear();
    ctx.sent_file_caption.clear();
    ctx.sent_file_flags = 0;
    ctx.send_bytes_calls = 0;
    ctx.history_requested_cids.clear();
    ctx.search_requests.clear();
    ctx.simulate_participants_fallback_bug = false;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }

    auto reg = reinterpret_cast<const koto_module*(*)()>(dlsym(lib, "koto_module_register"));
    CHECK(reg != nullptr);
    const koto_module* mod = reg();
    CHECK(mod != nullptr);

    // 1. Metadata & commands
    CHECK(mod->abi_version == KOTO_MODULE_ABI);
    CHECK(std::string(mod->name) == "lastmsg");
    CHECK(std::string(mod->version) == "1.1.0");
    CHECK(mod->min_host_version == 60);
    CHECK(mod->command_count == 2);
    CHECK(std::string(mod->commands[0].name) == "lastmsg");
    CHECK(mod->commands[0].min_level == KOTO_LEVEL_TRUSTED);
    CHECK(std::string(mod->commands[1].name) == "stoplastmsg");
    CHECK(std::string(mod->update_url) == "https://t.me/KoteModulesMint");

    auto cmd_lastmsg = mod->commands[0].handler;
    auto cmd_stoplastmsg = mod->commands[1].handler;

    koto_api api{};
    api.cmd_args = [](koto_ctx* c) -> const char* { return c->args.c_str(); };
    api.is_outgoing = [](koto_ctx* c) -> int { return c->outgoing; };
    api.check_permission = [](koto_ctx*, int) -> int { return 1; };
    api.chat_id = [](koto_ctx* c) -> long long { return c->origin_chat; };
    api.chat_type = [](koto_ctx* c) -> int { return c->origin_chat_type; };
    api.get_me = [](koto_ctx* c) -> long long { return c->me; };
    api.sender_id = [](koto_ctx* c) -> long long { return c->sender; };
    api.host_version = [](koto_ctx* c) -> int { return c->host_ver; };
    api.setting_get = [](koto_ctx*, const char* key, char* buf, int buflen) -> int {
        if (key && std::string(key) == "lang") return copy_str("ru", buf, buflen);
        if (key && std::string(key) == "prefix") return copy_str(".", buf, buflen);
        return 0;
    };

    api.c_reset = [](koto_ctx* c) {
        c->composed.clear();
        c->composed_entities.clear();
    };
    api.c_text = [](koto_ctx* c, const char* s) {
        if (s) c->composed += s;
    };
    api.c_fmt = [](koto_ctx* c, const char* s, int ent) {
        if (s) c->composed += s;
        c->composed_entities.push_back(ent);
    };
    api.c_edit = [](koto_ctx* c, int) {
        c->edited++;
        c->edit_log.push_back(c->composed);
    };
    api.c_reply = [](koto_ctx* c, int) {
        c->replied++;
        c->reply_log.push_back(c->composed);
    };
    api.delete_msg = [](koto_ctx* c) {
        c->deleted++;
    };
    api.c_send_bytes = [](koto_ctx* c, long long cid, const char* fname,
                          const unsigned char* data, int len, int flags) {
        c->send_bytes_calls++;
        c->sent_file_chat = cid;
        c->sent_file_name = fname ? fname : "";
        c->sent_file_flags = flags;
        c->sent_file_caption = c->composed;
        if (data && len > 0) {
            c->sent_file_content.assign(reinterpret_cast<const char*>(data), static_cast<size_t>(len));
        } else {
            c->sent_file_content.clear();
        }
    };

    api.resolve = [](koto_ctx* c, const char* username) -> long long {
        if (!username) return 0;
        auto it = c->resolve_map.find(username);
        return it == c->resolve_map.end() ? 0 : it->second;
    };

    api.chat_full_json = [](koto_ctx* c, long long cid, char* buf, int buflen) -> int {
        auto it = c->chat_full_map.find(cid);
        if (it == c->chat_full_map.end()) return 0;
        return copy_str(it->second, buf, buflen);
    };

    api.user_full_json = [](koto_ctx* c, long long uid, char* buf, int buflen) -> int {
        auto it = c->user_full_map.find(uid);
        if (it == c->user_full_map.end()) return 0;
        return copy_str(it->second, buf, buflen);
    };

    api.get_history_json = [](koto_ctx* c, long long cid, int offset_id, int, int,
                              char* buf, int buflen) -> int {
        c->history_requested_cids.push_back(cid);
        if (offset_id > 0) return copy_str("[]", buf, buflen);
        auto it = c->history_map.find(cid);
        if (it == c->history_map.end()) return copy_str("[]", buf, buflen);
        return copy_str(it->second, buf, buflen);
    };

    api.host_call_json = [](koto_ctx* c, const char* method, const char* req_json,
                            char* buf, int buflen) -> int {
        std::string m = method ? method : "";
        auto req = json::parse(req_json ? req_json : "{}", nullptr, false);
        if (m == "telegram.dialogs.v1") {
            return copy_str(R"({"schema":1,"ok":true,"dialogs":[],"complete":true})", buf, buflen);
        }
        if (m == "telegram.chat.participants.v1") {
            long long cid = req.value("chat_id", 0LL);
            int offset = req.value("offset", 0);
            if (offset > 0) {
                return copy_str(R"({"schema":1,"ok":true,"count":0,"participants":[]})", buf, buflen);
            }
            if (c->simulate_participants_fallback_bug) {
                // Симулируем баг хоста, когда сервис вернул участников origin_chat вместо target_cid
                cid = c->origin_chat;
            }
            auto it = c->participants_svc_map.find(cid);
            if (it == c->participants_svc_map.end()) {
                return copy_str(R"({"schema":1,"ok":false,"error":"participants_unavailable"})", buf, buflen);
            }
            return copy_str(it->second, buf, buflen);
        }
        if (m == "telegram.messages.search.v1") {
            long long cid = req.value("chat_id", 0LL);
            long long fuid = req.value("from_user_id", 0LL);
            c->search_requests.push_back({cid, fuid});
            auto it = c->search_map.find({cid, fuid});
            std::string msgs = (it == c->search_map.end()) ? "[]" : it->second;
            std::string resp = std::string(R"({"schema":1,"ok":true,"count":1,"messages":)") + msgs + "}";
            return copy_str(resp, buf, buflen);
        }
        if (m == "telegram.history.v1") {
            int offset = req.value("offset_id", 0);
            if (offset > 0) {
                return copy_str(R"({"schema":1,"ok":true,"messages":[]})", buf, buflen);
            }
            long long peer_id = 0;
            if (req.contains("peer") && req["peer"].is_object()) {
                std::string ptype = req["peer"].value("type", "");
                long long raw_id = req["peer"].value("id", 0LL);
                peer_id = (ptype == "channel") ? (-1000000000000LL - raw_id) : -raw_id;
            }
            c->history_requested_cids.push_back(peer_id);
            auto it = c->history_map.find(peer_id);
            std::string msgs = (it == c->history_map.end()) ? "[]" : it->second;
            std::string resp = std::string(R"({"schema":1,"ok":true,"messages":)") + msgs + "}";
            return copy_str(resp, buf, buflen);
        }
        return copy_str(R"({"schema":1,"ok":false,"error":"unsupported"})", buf, buflen);
    };

    koto_ctx ctx;
    ctx.now_ts = static_cast<long long>(std::time(nullptr));

    // Наполняем тестовые данные
    const long long GROUP_A = -100111222333LL;
    const long long REMOTE_BARE = 2230340915LL;
    const long long GROUP_B = -1002230340915LL;
    const long long HUGE_GROUP = -100999888777LL;
    const long long HIDDEN_GROUP = -100444555666LL;
    const long long NEWS_CHAN_BARE = 555666777LL;
    const long long PM_ORIGIN = 1877549535LL;

    ctx.resolve_map["remote_chat"] = REMOTE_BARE;
    ctx.resolve_map["news_channel"] = NEWS_CHAN_BARE;
    ctx.resolve_map["some_person"] = 999111222LL;

    // Group A (current chat test)
    ctx.chat_full_map[GROUP_A] = json{
        {"id", GROUP_A},
        {"title", "Test Supergroup"},
        {"is_group", true},
        {"is_channel", false},
        {"participants_count", 6},
        {"participant_ids", {101, 102, 103, 104, 105, 106}},
        {"bot_ids", {105}}
    }.dump();

    ctx.participants_svc_map[GROUP_A] = json{
        {"schema", 1}, {"ok", true}, {"count", 6},
        {"participants", {
            {{"user_id", 101}, {"name", "Alice"}, {"username", "alice"}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 102}, {"name", "Bob"}, {"username", ""}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 103}, {"name", "Charlie Smith"}, {"username", "charlie"}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 104}, {"name", "Silent"}, {"username", "silent"}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 105}, {"name", "HelperBot"}, {"username", "helper_bot"}, {"is_bot", true}, {"deleted", false}},
            {{"user_id", 106}, {"name", ""}, {"username", ""}, {"is_bot", false}, {"deleted", true}},
            {{"user_id", 777}, {"name", "MeOwner"}, {"username", "kote"}, {"is_bot", false}, {"deleted", false}}
        }}
    }.dump();

    // Timestamps relative to now:
    // 101: 20s ago -> Только что
    // 102: 2d 3h 15m 10s ago -> 2д. 3ч. 15м.
    // 103: (365 + 30 + 7 + 3) days + 1h + 5m ago = 405d 1h 5m -> 1г. 1м. 1н. 3д. 1ч. 5м.
    // 777: 500s ago -> 8м.
    // 104: no messages -> Сообщений не найдено
    ctx.history_map[GROUP_A] = json::array({
        {{"id", 500}, {"sender_id", 101}, {"date", ctx.now_ts - 20}, {"is_service", false}},
        {{"id", 499}, {"sender_id", 104}, {"date", ctx.now_ts - 10}, {"is_service", true}}, // service msg ignored!
        {{"id", 498}, {"sender_id", 777}, {"date", ctx.now_ts - 500}, {"is_service", false}},
        {{"id", 497}, {"sender_id", 102}, {"date", ctx.now_ts - (2 * 86400 + 3 * 3600 + 15 * 60 + 10)}, {"is_service", false}},
        {{"id", 496}, {"sender_id", 103}, {"date", ctx.now_ts - (405LL * 86400 + 3600 + 5 * 60 + 10)}, {"is_service", false}}
    }).dump();

    // Group B (remote target chat — accessible by both bare ID and -100... ID, like jni_bridge.cpp)
    std::string group_b_full = json{
        {"id", GROUP_B},
        {"title", "Remote Chat"},
        {"is_group", true},
        {"is_channel", false},
        {"participants_count", 3},
        {"participant_ids", {777, 201, 202}},
        {"bot_ids", json::array()}
    }.dump();
    ctx.chat_full_map[GROUP_B] = group_b_full;
    ctx.chat_full_map[REMOTE_BARE] = group_b_full;

    ctx.participants_svc_map[GROUP_B] = json{
        {"schema", 1}, {"ok", true}, {"count", 3},
        {"participants", {
            {{"user_id", 777}, {"name", "MeOwner"}, {"username", "kote"}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 201}, {"name", "RemoteFast"}, {"username", "rfast"}, {"is_bot", false}, {"deleted", false}},
            {{"user_id", 202}, {"name", "RemoteDead"}, {"username", "rdead"}, {"is_bot", false}, {"deleted", false}}
        }}
    }.dump();
    ctx.user_full_map[777] = json{{"first_name", "MeOwner"}, {"username", "kote"}, {"is_bot", false}}.dump();
    ctx.user_full_map[201] = json{{"first_name", "RemoteFast"}, {"username", "rfast"}, {"is_bot", false}}.dump();
    ctx.user_full_map[202] = json{{"first_name", "RemoteDead"}, {"username", "rdead"}, {"is_bot", false}}.dump();

    ctx.history_map[GROUP_B] = json::array({
        {{"id", 900}, {"sender_id", 201}, {"date", ctx.now_ts - 15}, {"is_service", false}},
        {{"id", 899}, {"sender_id", 777}, {"date", ctx.now_ts - 3600}, {"is_service", false}}
    }).dump();

    // Broadcast channel
    ctx.chat_full_map[NEWS_CHAN_BARE] = json{
        {"id", -1000000000000LL - NEWS_CHAN_BARE},
        {"title", "News Channel"},
        {"is_group", false},
        {"is_channel", true}
    }.dump();

    // Huge remote group (80 members -> report > 4000 chars -> .txt file)
    {
        json pids = json::array();
        json sparts = json::array();
        json hmsgs = json::array();
        for (int i = 1; i <= 80; ++i) {
            long long uid = 10000 + i;
            pids.push_back(uid);
            sparts.push_back({
                {"user_id", uid},
                {"name", "Member Number " + std::to_string(i)},
                {"username", "member_" + std::to_string(i)},
                {"is_bot", false},
                {"deleted", false}
            });
            hmsgs.push_back({
                {"id", 1000 - i},
                {"sender_id", uid},
                {"date", ctx.now_ts - i * 3600},
                {"is_service", false}
            });
        }
        ctx.chat_full_map[HUGE_GROUP] = json{
            {"id", HUGE_GROUP},
            {"title", "Huge Remote Chat"},
            {"is_group", true},
            {"is_channel", false},
            {"participants_count", 80},
            {"participant_ids", pids},
            {"bot_ids", json::array()}
        }.dump();
        ctx.participants_svc_map[HUGE_GROUP] = json{
            {"schema", 1}, {"ok", true}, {"count", 80}, {"participants", sparts}
        }.dump();
        ctx.history_map[HUGE_GROUP] = hmsgs.dump();
    }

    // Hidden participants group
    ctx.chat_full_map[HIDDEN_GROUP] = json{
        {"id", HIDDEN_GROUP},
        {"title", "Secret Club"},
        {"is_group", true},
        {"is_channel", false},
        {"participants_hidden", true},
        {"can_view_participants", false},
        {"participants_count", 25},
        {"participant_ids", json::array()},
        {"bot_ids", {302}}
    }.dump();
    ctx.user_full_map[301] = json{{"first_name", "HiddenAuthor"}, {"username", "hauthor"}, {"is_bot", false}}.dump();
    ctx.user_full_map[302] = json{{"first_name", "HiddenBot"}, {"username", "hbot"}, {"is_bot", true}}.dump();
    ctx.history_map[HIDDEN_GROUP] = json::array({
        {{"id", 50}, {"sender_id", 301}, {"date", ctx.now_ts - 120}, {"is_service", false}},
        {{"id", 49}, {"sender_id", 302}, {"date", ctx.now_ts - 10}, {"is_service", false}}
    }).dump();

    // ── Test 2: PM with no target arg ───────────────────────────────────────
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("Работает только в группах") != std::string::npos);
    CHECK(ctx.history_requested_cids.empty());
    CHECK(ctx.send_bytes_calls == 0);

    // ── Test 3: Invite link rejected cleanly ────────────────────────────────
    reset_run(ctx);
    ctx.args = "https://t.me/+AbCdEf12345";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("invite-ссылки") != std::string::npos);
    CHECK(ctx.history_requested_cids.empty());

    // ── Test 4: Broadcast channel rejected ──────────────────────────────────
    reset_run(ctx);
    ctx.args = "@news_channel";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("обычные каналы не поддерживаются") != std::string::npos);

    // ── Test 5: User @username rejected ─────────────────────────────────────
    reset_run(ctx);
    ctx.args = "@some_person";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("не является группой") != std::string::npos);

    // ── Test 6: Current group scan, sorting, duration formatting, filtering ─
    reset_run(ctx);
    ctx.origin_chat = GROUP_A;
    ctx.origin_chat_type = KOTO_CHAT_GROUP;
    ctx.args = "";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.send_bytes_calls == 0);
    CHECK(ctx.deleted == 0);
    CHECK(ctx.edited >= 2); // initial status + final report
    CHECK(!ctx.composed_entities.empty() && ctx.composed_entities.back() == KOTO_ENT_CODE);
    CHECK(ctx.composed.find("📊 Отчет активности для чата: Test Supergroup") != std::string::npos);
    CHECK(ctx.composed.find("👤 Alice (@alice) [ID: 101]\n   ⏳ Отсутствовал: Только что") != std::string::npos);
    CHECK(ctx.composed.find("👤 Bob (No Username) [ID: 102]\n   ⏳ Отсутствовал: 2д. 3ч. 15м.") != std::string::npos);
    CHECK(ctx.composed.find("👤 Charlie Smith (@charlie) [ID: 103]\n   ⏳ Отсутствовал: 1г. 1м. 1н. 3д. 1ч. 5м.") != std::string::npos);
    CHECK(ctx.composed.find("👤 Silent (@silent) [ID: 104]\n   ⏳ Отсутствовал: Сообщений не найдено") != std::string::npos);
    // Bots & deleted MUST NOT appear
    CHECK(ctx.composed.find("HelperBot") == std::string::npos);
    CHECK(ctx.composed.find("ID: 105") == std::string::npos);
    CHECK(ctx.composed.find("ID: 106") == std::string::npos);
    // Strict active-first ordering: Alice < MeOwner < Bob < Charlie < Silent
    size_t pos_alice = ctx.composed.find("Alice");
    size_t pos_me = ctx.composed.find("MeOwner");
    size_t pos_bob = ctx.composed.find("Bob");
    size_t pos_charlie = ctx.composed.find("Charlie Smith");
    size_t pos_silent = ctx.composed.find("Silent");
    CHECK(pos_alice < pos_me && pos_me < pos_bob && pos_bob < pos_charlie && pos_charlie < pos_silent);

    // ── Test 7a: Remote target from PM via https://t.me/remote_chat ─────────
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "https://t.me/remote_chat";
    cmd_lastmsg(&ctx, &api);
    CHECK(!ctx.history_requested_cids.empty());
    CHECK(ctx.history_requested_cids[0] == GROUP_B);
    CHECK(ctx.composed.find("📊 Отчет активности для чата: Remote Chat") != std::string::npos);
    CHECK(ctx.composed.find("RemoteFast (@rfast)") != std::string::npos);
    CHECK(ctx.composed.find("RemoteDead (@rdead)") != std::string::npos);
    CHECK(ctx.composed.find("RemoteFast") < ctx.composed.find("MeOwner"));
    CHECK(ctx.composed.find("MeOwner") < ctx.composed.find("RemoteDead"));
    // Status + result edited in origin chat (PM)
    CHECK(ctx.edited >= 2);
    CHECK(ctx.edit_log[0].find("Чат: Remote Chat") != std::string::npos);

    // ── Test 7b: Remote target from PM via t.me/c/<bare_id>/999 + limit ─────
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "https://t.me/c/2230340915/999 500";
    cmd_lastmsg(&ctx, &api);
    CHECK(!ctx.history_requested_cids.empty() && ctx.history_requested_cids[0] == GROUP_B);
    CHECK(ctx.composed.find("Remote Chat") != std::string::npos);

    // ── Test 7c: Remote target from PM via numeric ID -100... ───────────────
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "-1002230340915";
    cmd_lastmsg(&ctx, &api);
    CHECK(!ctx.history_requested_cids.empty() && ctx.history_requested_cids[0] == GROUP_B);
    CHECK(ctx.composed.find("Remote Chat") != std::string::npos);

    // ── Test 8: Anti-leak guard when participants service silently falls back ─
    reset_run(ctx);
    ctx.origin_chat = GROUP_A;
    ctx.origin_chat_type = KOTO_CHAT_GROUP;
    ctx.simulate_participants_fallback_bug = true;
    ctx.args = "-1002230340915";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("Remote Chat") != std::string::npos);
    CHECK(ctx.composed.find("RemoteFast") != std::string::npos);
    CHECK(ctx.composed.find("RemoteDead") != std::string::npos);
    // Group A members MUST NOT leak into Group B's report even though user 777 is in both!
    CHECK(ctx.composed.find("Alice") == std::string::npos);
    CHECK(ctx.composed.find("Bob") == std::string::npos);
    CHECK(ctx.composed.find("Charlie Smith") == std::string::npos);

    // ── Test 9: Large report (>= 4000 UTF-16) from PM -> .txt to origin_cid ─
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "-100999888777";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.send_bytes_calls == 1);
    CHECK(ctx.sent_file_chat == PM_ORIGIN); // STRICTLY origin chat, NOT target chat!
    CHECK(ctx.sent_file_name == "activity_report_-100999888777.txt");
    CHECK(ctx.sent_file_flags == (KOTO_SEND_AS_FILE | KOTO_NO_REPLY));
    CHECK(ctx.deleted == 1);
    CHECK(ctx.sent_file_caption.find("Проверка завершена!") != std::string::npos);
    CHECK(ctx.sent_file_caption.find("Чат: Huge Remote Chat") != std::string::npos);
    CHECK(ctx.sent_file_caption.find("Обработано пользователей: 80") != std::string::npos);
    CHECK(ctx.sent_file_content.find("Member Number 1 (@member_1)") != std::string::npos);
    CHECK(ctx.sent_file_content.find("Member Number 80 (@member_80)") != std::string::npos);
    CHECK(ctx.sent_file_content.find("Member Number 1 ") < ctx.sent_file_content.find("Member Number 80 "));

    // ── Test 10: Trusted non-owner user -> c_reply, no delete_msg, no KOTO_NO_REPLY ─
    reset_run(ctx);
    ctx.outgoing = 0;
    ctx.sender = 555555LL;
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "-100999888777";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.send_bytes_calls == 1);
    CHECK(ctx.sent_file_chat == PM_ORIGIN);
    CHECK(ctx.sent_file_flags == KOTO_SEND_AS_FILE); // no KOTO_NO_REPLY for non-owner!
    CHECK(ctx.deleted == 0);
    CHECK(ctx.edited == 0);

    reset_run(ctx);
    ctx.outgoing = 0;
    ctx.sender = 555555LL;
    ctx.origin_chat = GROUP_A;
    ctx.origin_chat_type = KOTO_CHAT_GROUP;
    ctx.args = "";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.replied == 1);
    CHECK(ctx.edited == 0);
    ctx.outgoing = 1;
    ctx.sender = ctx.me;

    // ── Test 11: Hidden participants fallback ───────────────────────────────
    reset_run(ctx);
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.args = "-100444555666";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.composed.find("Список участников скрыт") != std::string::npos);
    CHECK(ctx.composed.find("HiddenAuthor (@hauthor)") != std::string::npos);
    CHECK(ctx.composed.find("HiddenBot") == std::string::npos);

    // ── Test 12: Host 121 direct telegram.messages.search.v1 (no history scan!) ─
    reset_run(ctx);
    ctx.host_ver = 121;
    ctx.origin_chat = PM_ORIGIN;
    ctx.origin_chat_type = KOTO_CHAT_PRIVATE;
    ctx.search_map[{GROUP_B, 201}] = json::array({
        {{"id", 900}, {"sender_id", 201}, {"date", ctx.now_ts - 15}, {"is_service", false}}
    }).dump();
    ctx.search_map[{GROUP_B, 777}] = json::array({
        {{"id", 5}, {"sender_id", 777}, {"date", ctx.now_ts - 800LL * 86400}, {"is_service", false}}
    }).dump();
    // 202 has only a service message -> should be treated as no real messages
    ctx.search_map[{GROUP_B, 202}] = json::array({
        {{"id", 1}, {"sender_id", 202}, {"date", ctx.now_ts - 5}, {"is_service", true}}
    }).dump();
    ctx.args = "https://t.me/remote_chat";
    cmd_lastmsg(&ctx, &api);
    CHECK(ctx.history_requested_cids.empty()); // MUST NOT scan full chat history!
    CHECK(ctx.search_requests.size() == 3);    // Exactly 1 search RPC per non-bot member
    CHECK(ctx.composed.find("RemoteFast (@rfast) [ID: 201]\n   ⏳ Отсутствовал: Только что") != std::string::npos);
    CHECK(ctx.composed.find("MeOwner (@kote) [ID: 777]\n   ⏳ Отсутствовал: 2г. 2м. 1н. 3д.") != std::string::npos);
    CHECK(ctx.composed.find("RemoteDead (@rdead) [ID: 202]\n   ⏳ Отсутствовал: Сообщений не найдено") != std::string::npos);
    CHECK(ctx.composed.find("RemoteFast") < ctx.composed.find("MeOwner"));
    CHECK(ctx.composed.find("MeOwner") < ctx.composed.find("RemoteDead"));
    ctx.host_ver = 120;

    // ── Test 13: .stoplastmsg when idle ─────────────────────────────────────
    reset_run(ctx);
    ctx.args = "";
    cmd_stoplastmsg(&ctx, &api);
    CHECK(ctx.composed.find("не запущено") != std::string::npos);

    dlclose(lib);
    std::printf("lastmsg tests: %d checks passed successfully!\n", checks);
    return 0;
}
