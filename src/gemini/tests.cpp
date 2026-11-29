#include "module_abi.h"
#include "nlohmann/json.hpp"
#include "https.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace gemini_mod {
void set_test_transport(gweb::Transport transport);
}

using Json = nlohmann::json;
static unsigned checks = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": " #expr); } while (0)

struct koto_ctx {
    std::map<std::string, std::string> db;
    std::map<std::string, std::string> cfg;
    std::vector<std::string> messages;
    std::vector<std::pair<std::string, std::string>> buttons;
    std::string composed;
    std::string input;
    std::string reply;
    std::string reply_fname;
    std::vector<unsigned char> reply_bytes;
    std::string cb_payload;
    std::string cb_toast;
    long long chat = -1001234567890LL;
    long long msg_id = 77;
    long long reply_uid = 0;
    std::string reply_uname;
    bool outgoing = true;
    int level = KOTO_LEVEL_OWNER;
};

int main() {
    try {
        koto_api api{};
        api.db_get = [](koto_ctx* c, const char* k, char* out, int len) {
            auto it = c->db.find(k); if (it == c->db.end()) return -1;
            int n = static_cast<int>(it->second.size());
            if (len > 0) { int m = std::min(n, len - 1); std::memcpy(out, it->second.data(), static_cast<size_t>(m)); out[m] = 0; }
            return n;
        };
        api.db_set = [](koto_ctx* c, const char* k, const char* v) { c->db[k] = v; };
        api.db_del = [](koto_ctx* c, const char* k) { c->db.erase(k); };
        api.cfg_get = [](koto_ctx* c, const char* k, char* out, int len) {
            auto it = c->cfg.find(k); if (it == c->cfg.end()) return -1;
            int n = static_cast<int>(it->second.size());
            if (len > 0) { int m = std::min(n, len - 1); std::memcpy(out, it->second.data(), static_cast<size_t>(m)); out[m] = 0; }
            return n;
        };
        api.cfg_set = [](koto_ctx* c, const char* k, const char* v) { c->cfg[k] = v; };
        api.setting_get = [](koto_ctx*, const char*, char* out, int len) { if (len > 1) { out[0] = '.'; out[1] = 0; } return 1; };
        api.check_permission = [](koto_ctx* c, int lvl) { return c->level >= lvl ? 1 : 0; };
        api.cmd_args = [](koto_ctx* c) { return c->input.c_str(); };
        api.chat_id = [](koto_ctx* c) { return c->chat; };
        api.msg_id = [](koto_ctx* c) { return c->msg_id; };
        api.is_outgoing = [](koto_ctx* c) { return c->outgoing ? 1 : 0; };
        api.reply_text = [](koto_ctx* c) { return c->reply.c_str(); };
        api.reply_sender_id = [](koto_ctx* c) { return c->reply_uid; };
        api.user_name = [](koto_ctx* c, long long, char* out, int len) {
            int n = static_cast<int>(c->reply_uname.size());
            if (len > 0) { int m = std::min(n, len - 1); std::memcpy(out, c->reply_uname.data(), static_cast<size_t>(m)); out[m] = 0; }
            return n;
        };
        api.reply_file_name = [](koto_ctx* c, char* out, int len) {
            int n = static_cast<int>(c->reply_fname.size());
            if (len > 0) { int m = std::min(n, len - 1); std::memcpy(out, c->reply_fname.data(), static_cast<size_t>(m)); out[m] = 0; }
            return n;
        };
        api.reply_file = [](koto_ctx* c, unsigned char* out, int len) -> long long {
            if (c->reply_bytes.empty()) return -1;
            if (!out || len <= 0) return static_cast<long long>(c->reply_bytes.size());
            int m = std::min(len, static_cast<int>(c->reply_bytes.size()));
            std::memcpy(out, c->reply_bytes.data(), static_cast<size_t>(m));
            return m;
        };
        api.c_reset = [](koto_ctx* c) { c->composed.clear(); c->buttons.clear(); };
        api.c_text = [](koto_ctx* c, const char* t) { c->composed += t; };
        api.c_fmt = [](koto_ctx* c, const char* t, int) { c->composed += t; };
        api.c_emoji = [](koto_ctx* c, const char* fb, long long) { c->composed += fb; };
        api.c_entity = [](koto_ctx*, int, int, int, long long, const char*) {};
        api.c_button = [](koto_ctx* c, const char* label, const char* data, int) { c->buttons.emplace_back(label, data); };
        api.c_edit = [](koto_ctx* c, int) { c->messages.push_back(c->composed); };
        api.c_reply = [](koto_ctx* c, int) { c->messages.push_back(c->composed); };
        api.cb_data = [](koto_ctx* c) { return c->cb_payload.c_str(); };
        api.cb_answer = [](koto_ctx* c, const char* t, int) { c->cb_toast = t ? t : ""; };

        const koto_module* mod = koto_module_register();
        CHECK(mod->abi_version == 3);
        CHECK(std::string(mod->name) == "gemini");
        CHECK(mod->command_count == 14);
        CHECK(mod->settings_count == 9);
        CHECK(mod->on_callback != nullptr);

        koto_ctx ctx;
        auto call = [&](const std::string& name, const std::string& args = "") {
            ctx.input = args; ctx.messages.clear();
            for (int i = 0; i < mod->command_count; ++i) {
                if (name == mod->commands[i].name) { mod->commands[i].handler(&ctx, &api); return; }
            }
            throw std::runtime_error("Missing command: " + name);
        };

        std::string last_url;
        std::string last_api_key_hdr;
        Json last_body;
        int gen_calls = 0;

        gemini_mod::set_test_transport([&](const std::string& url, const gweb::Request& req) -> gweb::Response {
            last_url = url;
            last_api_key_hdr.clear();
            for (const auto& [k, v] : req.headers) if (k == "x-goog-api-key") last_api_key_hdr = v;
            if (url.find("/models?pageSize=") != std::string::npos) {
                Json list = {{"models", Json::array({
                    {{"name", "models/gemini-2.5-flash"}, {"supportedGenerationMethods", Json::array({"generateContent"})}},
                    {{"name", "models/gemini-2.0-flash"}, {"supportedGenerationMethods", Json::array({"generateContent"})}},
                })}};
                return {200, {}, list.dump()};
            }
            ++gen_calls;
            last_body = Json::parse(req.body);
            Json resp = {
                {"candidates", Json::array({{
                    {"finishReason", "STOP"},
                    {"content", {{"parts", Json::array({{{"text", "Ответ #" + std::to_string(gen_calls) + " **готово**"}}})}}},
                    {"groundingMetadata", {{"webSearchQueries", Json::array({"latest news"})}}}
                }})},
                {"usageMetadata", {{"promptTokenCount", 42}, {"candidatesTokenCount", 18}}}
            };
            return {200, {}, resp.dump()};
        });

        // 1. Key, model, prompt, proxy modes
        call("gkey", "AIzaSyTestKey1234567890");
        CHECK(ctx.messages.back().find("AIzaSyTestKey1234567890") == std::string::npos); // never leak raw key!
        CHECK(ctx.messages.back().find("AIza") != std::string::npos);

        call("gprompt", "persona_kote");
        CHECK(ctx.messages.back().find("persona_kote") != std::string::npos);

        call("gproxy", "https://my-gemini-proxy.workers.dev");
        CHECK(ctx.messages.back().find("HTTPS-зеркало") != std::string::npos);

        call("gmodels");
        CHECK(last_url == "https://my-gemini-proxy.workers.dev/v1beta/models?pageSize=100");
        CHECK(last_api_key_hdr == "AIzaSyTestKey1234567890");
        CHECK(ctx.messages.back().find("gemini-2.5-flash") != std::string::npos);

        call("gproxy", "off");
        call("gproxy", "socks5://u:p@127.0.0.1:1080");
        CHECK(ctx.messages.back().find("SOCKS5") != std::string::npos);
        call("gproxy", "off");

        // 2. Multimodal reply (author + text + JPEG photo) + Search grounding + buttons
        ctx.reply_uid = 555;
        ctx.reply_uname = "Klim";
        ctx.reply = "Что это за кот?";
        ctx.reply_fname = "cat.jpg";
        ctx.reply_bytes = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10};
        call("g", "опиши подробно");
        CHECK(last_url == "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent");
        CHECK(last_body.contains("tools") && last_body["tools"][0].contains("google_search"));
        CHECK(last_body.contains("systemInstruction"));
        const auto& parts = last_body["contents"][0]["parts"];
        CHECK(parts.size() == 2);
        CHECK(parts[0]["inline_data"]["mime_type"] == "image/jpeg");
        CHECK(!parts[0]["inline_data"]["data"].get<std::string>().empty());
        CHECK(parts[1]["text"].get<std::string>().find("Klim: «Что это за кот?»") != std::string::npos);
        CHECK(ctx.buttons.size() == 2);
        CHECK(ctx.buttons[0].second == "g_clear:-1001234567890");
        CHECK(ctx.buttons[1].second == "g_regen:-1001234567890:77");

        // 3. Callback regenerate & clear (including negative supergroup chat_id!)
        ctx.messages.clear();
        ctx.cb_payload = "g_regen:-1001234567890:77";
        mod->on_callback(&ctx, &api);
        CHECK(gen_calls == 2);
        CHECK(ctx.messages.back().find("Ответ #2") != std::string::npos);

        ctx.messages.clear();
        ctx.cb_payload = "g_clear:-1001234567890";
        mod->on_callback(&ctx, &api);
        CHECK(ctx.db.find("hist:-1001234567890") == ctx.db.end());

        // 4. Text file inline & unsupported GIF warning
        ctx.reply = ""; ctx.reply_fname = "script.py";
        std::string py = "print('hello world')";
        ctx.reply_bytes.assign(py.begin(), py.end());
        call("g", "разбери код");
        CHECK(last_body["contents"][0]["parts"][0]["text"].get<std::string>().find("print('hello world')") != std::string::npos);

        ctx.reply_fname = "anim.gif";
        ctx.reply_bytes = {'G','I','F','8','9','a', 1, 0, 1, 0};
        call("g", "что тут");
        CHECK(ctx.messages.back().find("image/gif") != std::string::npos);

        // 5. Stats, limits, info, gmem, gsearch, gsaveprompt
        call("gstats");
        CHECK(ctx.messages.back().find("Всего запросов: 4") != std::string::npos);
        call("glimits");
        CHECK(ctx.messages.back().find("gemini-2.5-flash") != std::string::npos);
        call("ginfo");
        CHECK(ctx.messages.back().find("Gemini Info") != std::string::npos);
        call("gmem");
        CHECK(ctx.messages.back().find("отключена") != std::string::npos);
        call("gsearch");
        CHECK(ctx.messages.back().find("выключен") != std::string::npos);
        call("gsaveprompt", "coder | Ты опытный C++ разработчик.");
        call("gprompt", "coder");
        CHECK(ctx.messages.back().find("coder") != std::string::npos);

        std::cout << "gemini.so unit tests: " << checks << " checks passed!\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
