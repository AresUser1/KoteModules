#include "https.hpp"

#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <climits>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace gweb {

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
std::string trim(std::string_view s) {
    auto white = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && white(s.front())) s.remove_prefix(1);
    while (!s.empty() && white(s.back())) s.remove_suffix(1);
    return std::string(s);
}
std::string encode(std::string_view s) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out += c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
std::string base64_encode(const unsigned char* data, size_t len) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned v = static_cast<unsigned>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<unsigned>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<unsigned>(data[i + 2]);
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += (i + 1 < len) ? table[(v >> 6) & 63] : '=';
        out += (i + 2 < len) ? table[v & 63] : '=';
    }
    return out;
}
std::string base64_encode(std::string_view data) {
    return base64_encode(reinterpret_cast<const unsigned char*>(data.data()), data.size());
}
std::vector<std::string> split_text(std::string_view text, size_t limit) {
    if (limit < 2) throw Error("text", "Лимит сообщения слишком мал.");
    std::vector<std::string> chunks;
    size_t begin = 0;
    while (begin < text.size()) {
        size_t pos = begin, units = 0, preferred = begin;
        while (pos < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[pos]);
            size_t n = c < 128 ? 1 : c < 224 ? 2 : c < 240 ? 3 : 4;
            size_t cost = n == 4 ? 2 : 1;
            if (units + cost > limit) break;
            if (pos + n > text.size()) throw Error("text", "Повреждённый UTF-8 в ответе.");
            pos += n; units += cost;
            if (c == '\n' || c == ' ') preferred = pos;
        }
        if (pos < text.size() && preferred > begin && preferred - begin > (pos - begin) / 2) pos = preferred;
        chunks.emplace_back(text.substr(begin, pos - begin)); begin = pos;
    }
    return chunks;
}
std::string uuid() {
    std::array<unsigned char, 16> bytes{};
    if (RAND_bytes(bytes.data(), bytes.size()) != 1) throw Error("random", "Не удалось получить случайные данные.");
    bytes[6] = (bytes[6] & 15) | 64;
    bytes[8] = (bytes[8] & 63) | 128;
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
        out += hex[bytes[i] >> 4]; out += hex[bytes[i] & 15];
    }
    return out;
}

static std::string percent_decode(std::string_view s) {
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_val(s[i + 1]), lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

Url Url::parse(const std::string& url) {
    if (url.rfind("https://", 0) != 0 || url.find_first_of("\r\n\t ") != std::string::npos)
        throw Error("url", "Допускаются только корректные HTTPS-адреса.");
    size_t end = url.find_first_of("/?#", 8);
    std::string authority = url.substr(8, end == std::string::npos ? end : end - 8);
    if (authority.empty() || authority.find('@') != std::string::npos)
        throw Error("url", "Некорректное имя HTTPS-сервера.");
    Url result;
    size_t colon = authority.find(':');
    result.host = lower(authority.substr(0, colon));
    if (result.host.empty() || result.host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
        throw Error("url", "Некорректное имя HTTPS-сервера.");
    if (colon != std::string::npos) {
        unsigned port = 0;
        auto p = std::string_view(authority).substr(colon + 1);
        auto [ptr, ec] = std::from_chars(p.data(), p.data() + p.size(), port);
        if (ec != std::errc{} || ptr != p.data() + p.size() || !port || port > 65535)
            throw Error("url", "Некорректный порт HTTPS.");
        result.port = static_cast<unsigned short>(port);
    }
    result.path = end == std::string::npos ? "/" : url.substr(end);
    if (auto fragment = result.path.find('#'); fragment != std::string::npos) result.path.resize(fragment);
    if (result.path.empty() || result.path.front() != '/') result.path.insert(0, "/");
    return result;
}
std::string Url::origin() const {
    return "https://" + host + (port == 443 ? "" : ":" + std::to_string(port));
}

ProxyConfig ProxyConfig::parse(std::string_view input, bool allow_https_mirror) {
    std::string s = trim(input);
    std::string low = lower(s);
    if (s.empty() || low == "off" || low == "none" || low == "disable" || low == "disabled" || low == "false" || low == "0") {
        return {};
    }
    if (s.find_first_of("\r\n\t ") != std::string::npos) {
        throw Error("proxy", "Адрес прокси не должен содержать пробелы или переносы строк.");
    }
    size_t sep = s.find("://");
    if (sep == std::string::npos || sep == 0) {
        throw Error("proxy", "Укажи схему прокси: socks5://[user:pass@]host:port или http://[user:pass@]host:port" +
                             std::string(allow_https_mirror ? " или https://mirror.workers.dev" : "") + ".");
    }
    std::string scheme = lower(s.substr(0, sep));
    if (scheme == "socks4" || scheme == "socks4a") {
        throw Error("proxy", "SOCKS4 не поддерживается. Используй socks5:// (с удалённым DNS) или http://.");
    }
    if (scheme == "https") {
        if (!allow_https_mirror) {
            throw Error("proxy", "Здесь поддерживаются только туннели socks5:// и http:// (HTTPS-зеркало доступно для Gemini API).");
        }
        Url u = Url::parse(s);
        std::string full = u.origin() + (u.path == "/" ? "" : u.path);
        while (full.size() > 8 && full.back() == '/') full.pop_back();
        ProxyConfig cfg;
        cfg.enabled = true;
        cfg.scheme = "https";
        cfg.host = u.host;
        cfg.port = u.port;
        cfg.raw = full;
        return cfg;
    }
    if (scheme == "socks5h") scheme = "socks5";
    if (scheme != "socks5" && scheme != "http") {
        throw Error("proxy", "Неподдерживаемый протокол прокси «" + scheme + "». Используй socks5:// или http://" +
                             std::string(allow_https_mirror ? " или https://" : "") + ".");
    }

    std::string rest = s.substr(sep + 3);
    size_t slash = rest.find('/');
    if (slash != std::string::npos) {
        if (slash + 1 < rest.size()) throw Error("proxy", "Туннельный прокси не должен содержать путь после порта.");
        rest.resize(slash);
    }
    if (rest.empty()) throw Error("proxy", "Не указан хост прокси.");

    ProxyConfig cfg;
    cfg.scheme = scheme;
    cfg.raw = s;

    std::string hostport = rest;
    size_t at = rest.rfind('@');
    if (at != std::string::npos) {
        std::string userinfo = rest.substr(0, at);
        hostport = rest.substr(at + 1);
        size_t colon = userinfo.find(':');
        if (colon == std::string::npos) {
            cfg.user = percent_decode(userinfo);
        } else {
            cfg.user = percent_decode(userinfo.substr(0, colon));
            cfg.pass = percent_decode(userinfo.substr(colon + 1));
        }
        if (cfg.user.find_first_of("\r\n") != std::string::npos || cfg.pass.find_first_of("\r\n") != std::string::npos)
            throw Error("proxy", "Недопустимые символы в логине/пароле прокси.");
    }

    std::string host, port_str;
    if (!hostport.empty() && hostport.front() == '[') {
        size_t close_br = hostport.find(']');
        if (close_br == std::string::npos || close_br + 2 >= hostport.size() || hostport[close_br + 1] != ':')
            throw Error("proxy", "Некорректный IPv6-адрес прокси. Пример: socks5://[::1]:1080");
        host = lower(hostport.substr(1, close_br - 1));
        port_str = hostport.substr(close_br + 2);
        if (host.empty() || host.find_first_not_of("0123456789abcdef:.") != std::string::npos)
            throw Error("proxy", "Некорректный IPv6-хост прокси.");
    } else {
        size_t colon = hostport.rfind(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= hostport.size())
            throw Error("proxy", "Укажи порт прокси. Пример: socks5://user:pass@host:1080");
        host = lower(hostport.substr(0, colon));
        port_str = hostport.substr(colon + 1);
        if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
            throw Error("proxy", "Некорректный хост прокси.");
    }

    unsigned port_val = 0;
    auto [ptr, ec] = std::from_chars(port_str.data(), port_str.data() + port_str.size(), port_val);
    if (ec != std::errc{} || ptr != port_str.data() + port_str.size() || !port_val || port_val > 65535)
        throw Error("proxy", "Некорректный порт прокси (1–65535).");

    if (cfg.scheme == "socks5" && (cfg.user.size() > 255 || cfg.pass.size() > 255))
        throw Error("proxy", "Логин и пароль SOCKS5 не могут превышать 255 байт.");

    cfg.host = std::move(host);
    cfg.port = static_cast<unsigned short>(port_val);
    cfg.enabled = true;
    return cfg;
}

std::string ProxyConfig::display() const {
    if (!enabled) return "выкл";
    if (scheme == "https") return raw;
    std::string h = host.find(':') != std::string::npos ? ("[" + host + "]") : host;
    return scheme + "://" + (user.empty() ? "" : "***@") + h + ":" + std::to_string(port);
}

std::string Response::header(std::string_view name) const {
    for (const auto& [key, value] : headers) if (lower(key) == lower(std::string(name))) return value;
    return {};
}

static size_t number(std::string_view input, int base) {
    size_t value = 0;
    auto [p, ec] = std::from_chars(input.data(), input.data() + input.size(), value, base);
    if (input.empty() || ec != std::errc{} || p != input.data() + input.size() || value > max_response_bytes)
        throw Error("http", "Некорректная или слишком большая длина ответа.");
    return value;
}
void HttpDecoder::append(std::string_view data) {
    if (response_.body.size() + data.size() > max_response_bytes) throw Error("http", "Ответ превышает 24 МиБ.");
    response_.body.append(data);
}
void HttpDecoder::feed(std::string_view data) {
    wire_bytes_ += data.size();
    if (wire_bytes_ > max_response_bytes + 2 * 1024 * 1024) throw Error("http", "Слишком большой HTTP-ответ.");
    if (done_) return;
    buffer_.append(data);
    consume();
}
void HttpDecoder::consume() {
    constexpr size_t max_header_bytes = 131072;
    if (!headers_) {
        size_t end = buffer_.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (buffer_.size() > max_header_bytes) throw Error("http", "Слишком большие HTTP-заголовки.");
            return;
        }
        if (end > max_header_bytes) throw Error("http", "Слишком большие HTTP-заголовки.");
        size_t line = buffer_.find("\r\n");
        if (line < 12 || (buffer_.compare(0, 9, "HTTP/1.1 ") && buffer_.compare(0, 9, "HTTP/1.0 ")))
            throw Error("http", "Сервер вернул некорректный HTTP-ответ.");
        auto status = std::string_view(buffer_).substr(9, 3);
        int code = 0;
        auto [p, ec] = std::from_chars(status.data(), status.data() + status.size(), code);
        if (ec != std::errc{} || p != status.data() + 3 || code < 100 || code > 599)
            throw Error("http", "Некорректный HTTP-статус.");
        response_.status = code;
        size_t pos = line + 2;
        while (pos < end) {
            size_t next = buffer_.find("\r\n", pos);
            std::string_view h(buffer_.data() + pos, next - pos);
            size_t colon = h.find(':');
            if (colon == std::string_view::npos || colon == 0) throw Error("http", "Некорректный HTTP-заголовок.");
            response_.headers.emplace_back(lower(std::string(h.substr(0, colon))), trim(h.substr(colon + 1)));
            pos = next + 2;
        }
        buffer_.erase(0, end + 4);
        if (code >= 100 && code < 200 && code != 101) {
            response_ = {}; consume(); return;
        }
        headers_ = true;
        if (code == 204 || code == 304) { done_ = true; return; }
        std::string te = lower(response_.header("transfer-encoding"));
        if (!te.empty() && te != "chunked") throw Error("http", "Неподдерживаемое HTTP-кодирование.");
        chunked_ = te == "chunked";
        if (!chunked_) {
            std::string length = response_.header("content-length");
            if (length.empty()) until_eof_ = true;
            else {
                remaining_ = number(length, 10);
                for (const auto& [key, value] : response_.headers)
                    if (key == "content-length" && number(value, 10) != remaining_)
                        throw Error("http", "Противоречивые HTTP-длины.");
            }
        }
    }
    if (until_eof_) { append(buffer_); buffer_.clear(); return; }
    if (!chunked_) {
        size_t n = std::min(remaining_, buffer_.size());
        append(std::string_view(buffer_).substr(0, n)); buffer_.erase(0, n); remaining_ -= n;
        done_ = remaining_ == 0;
        return;
    }
    while (!done_) {
        if (trailers_) {
            size_t end = buffer_.find("\r\n");
            if (end == std::string::npos) {
                if (buffer_.size() + trailer_bytes_ > 65536) throw Error("http", "Слишком большие HTTP trailers.");
                return;
            }
            trailer_bytes_ += end + 2;
            if (trailer_bytes_ > 65536) throw Error("http", "Слишком большие HTTP trailers.");
            done_ = end == 0; buffer_.erase(0, end + 2); continue;
        }
        if (chunk_crlf_) {
            if (buffer_.size() < 2) return;
            if (buffer_.compare(0, 2, "\r\n")) throw Error("http", "Повреждённый HTTP chunk.");
            buffer_.erase(0, 2); chunk_crlf_ = false; chunk_size_ = true;
        }
        if (chunk_size_) {
            size_t end = buffer_.find("\r\n");
            if (end == std::string::npos) {
                if (buffer_.size() > 1024) throw Error("http", "Повреждённый заголовок HTTP chunk.");
                return;
            }
            std::string value = trim(std::string_view(buffer_).substr(0, end));
            if (auto ext = value.find(';'); ext != std::string::npos) value.resize(ext);
            remaining_ = number(value, 16); buffer_.erase(0, end + 2); chunk_size_ = false;
            if (!remaining_) { trailers_ = true; continue; }
        }
        size_t n = std::min(buffer_.size(), remaining_);
        append(std::string_view(buffer_).substr(0, n)); buffer_.erase(0, n); remaining_ -= n;
        if (remaining_) return;
        chunk_crlf_ = true;
    }
}
void HttpDecoder::eof() {
    if (headers_ && until_eof_) done_ = true;
    if (!done_) throw Error("http", "Соединение закрыто до получения полного ответа.");
}
Response HttpDecoder::take() {
    if (!done_) throw Error("http", "HTTP-ответ ещё не завершён.");
    std::string encoding = lower(response_.header("content-encoding"));
    if (!encoding.empty() && encoding != "identity" && !response_.body.empty()) {
        if (encoding != "gzip" && encoding != "deflate") throw Error("http", "Неподдерживаемое сжатие ответа.");
        z_stream stream{};
        if (inflateInit2(&stream, encoding == "gzip" ? 31 : 47) != Z_OK) throw Error("http", "Ошибка декомпрессии.");
        struct End { z_stream* s; ~End() { inflateEnd(s); } } end{&stream};
        stream.next_in = reinterpret_cast<Bytef*>(response_.body.data());
        stream.avail_in = static_cast<uInt>(response_.body.size());
        std::string plain;
        std::array<unsigned char, 16384> out{};
        int rc;
        do {
            stream.next_out = out.data(); stream.avail_out = out.size();
            rc = inflate(&stream, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_STREAM_END) throw Error("http", "Повреждённый сжатый ответ.");
            plain.append(reinterpret_cast<char*>(out.data()), out.size() - stream.avail_out);
            if (plain.size() > max_response_bytes) throw Error("http", "Распакованный ответ превышает 24 МиБ.");
        } while (rc != Z_STREAM_END);
        response_.body = std::move(plain);
    }
    return std::move(response_);
}

namespace {
using Clock = std::chrono::steady_clock;
struct Fd {
    int value = -1;
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd() { if (value >= 0) close(value); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
};
void wait_fd(int fd, bool write, Clock::time_point deadline) {
    while (true) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) throw Error("timeout", "Истекло время ожидания HTTPS-ответа.");
        pollfd p{fd, static_cast<short>(write ? POLLOUT : POLLIN), 0};
        int rc = poll(&p, 1, static_cast<int>(std::min<long long>(left, INT_MAX)));
        if (rc > 0) return;
        if (rc < 0 && errno != EINTR) throw Error("socket", "Ошибка ожидания сетевого соединения.");
    }
}
void send_all_fd(int fd, const void* data, size_t len, Clock::time_point deadline) {
    const auto* ptr = static_cast<const unsigned char*>(data);
    size_t sent = 0;
    while (sent < len) {
        wait_fd(fd, true, deadline);
        ssize_t n;
#ifdef GWEB_TESTING
        n = write(fd, ptr + sent, len - sent);
#else
        n = send(fd, ptr + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (n > 0) { sent += static_cast<size_t>(n); continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        throw Error("proxy", "Прокси разорвал соединение при отправке handshake.");
    }
}
void recv_exact_fd(int fd, void* data, size_t len, Clock::time_point deadline) {
    auto* ptr = static_cast<unsigned char*>(data);
    size_t got = 0;
    while (got < len) {
        wait_fd(fd, false, deadline);
        ssize_t n = recv(fd, ptr + got, len - got, 0);
        if (n > 0) { got += static_cast<size_t>(n); continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        throw Error("proxy", "Прокси закрыл соединение во время handshake.");
    }
}
int connect_tcp(const std::string& host, unsigned short port, Clock::time_point deadline, bool is_proxy) {
    addrinfo hints{}; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
    addrinfo* raw = nullptr;
    int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &raw);
    if (rc != 0) throw Error(is_proxy ? "proxy" : "dns",
                             "Не удалось разрешить имя " + host + (is_proxy ? " (прокси)." : ". Проверь VPN, прокси или сеть."));
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses(raw, freeaddrinfo);
    int last_errno = 0;
    for (auto* a = raw; a; a = a->ai_next) {
        Fd fd(socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, a->ai_protocol));
        if (fd.value < 0) { last_errno = errno; continue; }
        rc = connect(fd.value, a->ai_addr, a->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS) {
            // Do not let an unreachable IPv6 route use the entire request budget.
            try { wait_fd(fd.value, true, std::min(deadline, Clock::now() + std::chrono::seconds(6))); }
            catch (const Error&) { last_errno = ETIMEDOUT; continue; }
            int error = 0; socklen_t n = sizeof(error);
            if (getsockopt(fd.value, SOL_SOCKET, SO_ERROR, &error, &n) != 0) error = errno;
            rc = error ? -1 : 0; last_errno = error;
        } else if (rc < 0) last_errno = errno;
        if (rc == 0) { int result = fd.value; fd.value = -1; return result; }
        if (Clock::now() >= deadline) break;
    }
    if (last_errno == EACCES || last_errno == EPERM)
        throw Error("permission", "Android запретил модулю сеть в этом APK.");
    throw Error(is_proxy ? "proxy" : "connect",
                "Не удалось подключиться к " + host + ":" + std::to_string(port) + (is_proxy ? " (прокси)." : ". Проверь VPN, прокси или сеть."));
}

// RFC 1928 + RFC 1929 SOCKS5 with ATYP=0x03 (remote DNS resolution on the proxy).
void socks5_handshake(int fd, const ProxyConfig& proxy, const Url& target, Clock::time_point deadline) {
    if (target.host.size() > 255) throw Error("proxy", "Слишком длинное имя целевого хоста для SOCKS5.");
    std::vector<unsigned char> greeting;
    if (!proxy.user.empty()) greeting = {0x05, 0x02, 0x00, 0x02};
    else greeting = {0x05, 0x01, 0x00};
    send_all_fd(fd, greeting.data(), greeting.size(), deadline);

    unsigned char sel[2]{};
    recv_exact_fd(fd, sel, 2, deadline);
    if (sel[0] != 0x05) throw Error("proxy", "Сервер не является SOCKS5 прокси.");
    if (sel[1] == 0x02) {
        if (proxy.user.empty()) throw Error("proxy", "SOCKS5 прокси требует логин и пароль.");
        std::vector<unsigned char> auth;
        auth.reserve(3 + proxy.user.size() + proxy.pass.size());
        auth.push_back(0x01);
        auth.push_back(static_cast<unsigned char>(proxy.user.size()));
        auth.insert(auth.end(), proxy.user.begin(), proxy.user.end());
        auth.push_back(static_cast<unsigned char>(proxy.pass.size()));
        auth.insert(auth.end(), proxy.pass.begin(), proxy.pass.end());
        send_all_fd(fd, auth.data(), auth.size(), deadline);
        unsigned char ares[2]{};
        recv_exact_fd(fd, ares, 2, deadline);
        if (ares[1] != 0x00) throw Error("proxy", "SOCKS5 прокси отклонил логин или пароль.");
    } else if (sel[1] != 0x00) {
        throw Error("proxy", "SOCKS5 прокси требует неподдерживаемый метод авторизации.");
    }

    std::vector<unsigned char> req;
    req.reserve(7 + target.host.size());
    req.push_back(0x05); // VER
    req.push_back(0x01); // CMD = CONNECT
    req.push_back(0x00); // RSV
    req.push_back(0x03); // ATYP = DOMAINNAME (remote DNS)
    req.push_back(static_cast<unsigned char>(target.host.size()));
    req.insert(req.end(), target.host.begin(), target.host.end());
    req.push_back(static_cast<unsigned char>((target.port >> 8) & 0xFF));
    req.push_back(static_cast<unsigned char>(target.port & 0xFF));
    send_all_fd(fd, req.data(), req.size(), deadline);

    unsigned char hdr[4]{};
    recv_exact_fd(fd, hdr, 4, deadline);
    if (hdr[0] != 0x05) throw Error("proxy", "Некорректный ответ SOCKS5 прокси.");
    if (hdr[1] != 0x00) {
        throw Error("proxy", "SOCKS5 прокси не смог открыть туннель к " + target.host + " (код " + std::to_string(hdr[1]) + ").");
    }
    if (hdr[3] == 0x01) {
        unsigned char rest[6]{}; recv_exact_fd(fd, rest, 6, deadline);
    } else if (hdr[3] == 0x03) {
        unsigned char dlen = 0; recv_exact_fd(fd, &dlen, 1, deadline);
        std::vector<unsigned char> rest(static_cast<size_t>(dlen) + 2);
        recv_exact_fd(fd, rest.data(), rest.size(), deadline);
    } else if (hdr[3] == 0x04) {
        unsigned char rest[18]{}; recv_exact_fd(fd, rest, 18, deadline);
    } else {
        throw Error("proxy", "SOCKS5 прокси вернул неизвестный тип адреса.");
    }
}

void http_connect_handshake(int fd, const ProxyConfig& proxy, const Url& target, Clock::time_point deadline) {
    std::string authority = target.host + ":" + std::to_string(target.port);
    std::string req = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\nProxy-Connection: keep-alive\r\n";
    if (!proxy.user.empty() || !proxy.pass.empty()) {
        req += "Proxy-Authorization: Basic " + base64_encode(proxy.user + ":" + proxy.pass) + "\r\n";
    }
    req += "\r\n";
    send_all_fd(fd, req.data(), req.size(), deadline);

    // Read 1 byte at a time until \r\n\r\n so we never over-read TLS bytes.
    std::string resp;
    resp.reserve(256);
    while (resp.size() < 16384) {
        char ch = 0;
        recv_exact_fd(fd, &ch, 1, deadline);
        resp.push_back(ch);
        if (resp.size() >= 4 && resp.compare(resp.size() - 4, 4, "\r\n\r\n") == 0) break;
    }
    if (resp.size() < 12 || (resp.compare(0, 9, "HTTP/1.1 ") != 0 && resp.compare(0, 9, "HTTP/1.0 ") != 0))
        throw Error("proxy", "HTTP прокси вернул некорректный ответ на CONNECT.");
    int code = 0;
    auto st = std::string_view(resp).substr(9, 3);
    auto [p, ec] = std::from_chars(st.data(), st.data() + st.size(), code);
    if (ec != std::errc{} || p != st.data() + 3)
        throw Error("proxy", "HTTP прокси вернул некорректный код статуса.");
    if (code == 407) throw Error("proxy", "HTTP прокси требует логин и пароль (HTTP 407).");
    if (code < 200 || code >= 300)
        throw Error("proxy", "HTTP прокси отклонил CONNECT (HTTP " + std::to_string(code) + ").");
}

// MSG_NOSIGNAL prevents a disconnected peer from terminating the Android process.
BIO_METHOD* socket_bio_method() {
    static const auto method = [] {
        std::unique_ptr<BIO_METHOD, decltype(&BIO_meth_free)> m(BIO_meth_new(BIO_TYPE_SOURCE_SINK, "gweb socket"), BIO_meth_free);
        if (!m) throw Error("tls", "Не удалось создать TLS BIO.");
        BIO_meth_set_create(m.get(), [](BIO* b) { BIO_set_init(b, 1); return 1; });
        BIO_meth_set_destroy(m.get(), [](BIO*) { return 1; });
        BIO_meth_set_write(m.get(), [](BIO* b, const char* data, int len) {
            BIO_clear_retry_flags(b);
            int fd = static_cast<int>(reinterpret_cast<intptr_t>(BIO_get_data(b)));
            int n;
#ifdef GWEB_TESTING
            // The build sandbox forbids sendto even for socketpair IPC. Tests
            // exclusively supply AF_UNIX socketpairs to connected(). Production
            // always uses MSG_NOSIGNAL on its own TCP connections.
            n = static_cast<int>(write(fd, data, static_cast<size_t>(len)));
#else
            n = static_cast<int>(send(fd, data, static_cast<size_t>(len), MSG_NOSIGNAL));
#endif
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) BIO_set_retry_write(b);
            return n;
        });
        BIO_meth_set_read(m.get(), [](BIO* b, char* data, int len) {
            BIO_clear_retry_flags(b);
            int fd = static_cast<int>(reinterpret_cast<intptr_t>(BIO_get_data(b)));
            int n = static_cast<int>(recv(fd, data, static_cast<size_t>(len), 0));
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) BIO_set_retry_read(b);
            return n;
        });
        BIO_meth_set_ctrl(m.get(), [](BIO*, int cmd, long, void*) -> long { return cmd == BIO_CTRL_FLUSH ? 1 : 0; });
        return m;
    }();
    return method.get();
}

bool load_ca_directory(SSL_CTX* ctx, const std::string& path) {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(path.c_str()), closedir);
    if (!dir) return false;
    bool found = false;
    while (auto* entry = readdir(dir.get())) {
        if (entry->d_name[0] == '.') continue;
        std::string file = path + "/" + entry->d_name;
        std::unique_ptr<FILE, decltype(&fclose)> pem(fopen(file.c_str(), "r"), fclose);
        if (!pem) continue;
        std::unique_ptr<X509, decltype(&X509_free)> cert(PEM_read_X509(pem.get(), nullptr, nullptr, nullptr), X509_free);
        if (cert && X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), cert.get()) == 1) found = true;
        ERR_clear_error();
    }
    return found;
}

Response exchange(const Url& url, const Request& request, int fd,
                  Clock::time_point deadline, const std::string& ca_file = {}) {
    using Ctx = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
    using Tls = std::unique_ptr<SSL, decltype(&SSL_free)>;
    ERR_clear_error();
    Ctx ctx(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
    if (!ctx) throw Error("tls", "Не удалось создать TLS-клиент.");
    SSL_CTX_set_min_proto_version(ctx.get(), TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER, nullptr);
    bool trust = false;
    if (!ca_file.empty()) {
        struct stat info{};
        if (stat(ca_file.c_str(), &info) == 0 && S_ISDIR(info.st_mode)) trust = load_ca_directory(ctx.get(), ca_file);
        else trust = SSL_CTX_load_verify_locations(ctx.get(), ca_file.c_str(), nullptr) == 1;
    }
    else {
#ifdef __ANDROID__
        // Android filenames can use OpenSSL's *old* subject hash. Load the PEM
        // certificates explicitly instead of relying on OpenSSL 3's CApath hash.
        // Android 14+ moved the active system store into Conscrypt's APEX.
        for (const char* path : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
            trust = load_ca_directory(ctx.get(), path);
            if (trust) break; // Use the active APEX store when it is available.
        }
#else
        trust = SSL_CTX_set_default_verify_paths(ctx.get()) == 1;
#endif
    }
    if (!trust) throw Error("certificates", "Не удалось открыть системные корневые сертификаты. TLS-проверка не отключалась.");
    Tls ssl(SSL_new(ctx.get()), SSL_free);
    if (!ssl || SSL_set_tlsext_host_name(ssl.get(), url.host.c_str()) != 1 || SSL_set1_host(ssl.get(), url.host.c_str()) != 1)
        throw Error("tls", "Ошибка настройки проверки имени TLS-сервера.");
    SSL_set_hostflags(ssl.get(), X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    constexpr unsigned char alpn[] = {8, 'h','t','t','p','/','1','.','1'};
    SSL_set_alpn_protos(ssl.get(), alpn, sizeof(alpn));
    BIO* bio = BIO_new(socket_bio_method());
    if (!bio) throw Error("tls", "Не удалось создать TLS-соединение.");
    BIO_set_data(bio, reinterpret_cast<void*>(static_cast<intptr_t>(fd)));
    SSL_set_bio(ssl.get(), bio, bio);
    auto retry = [&](int result, const char* stage) {
        int error = SSL_get_error(ssl.get(), result);
        if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) {
            wait_fd(fd, error == SSL_ERROR_WANT_WRITE, deadline); return;
        }
        if (SSL_get_verify_result(ssl.get()) != X509_V_OK)
            throw Error("certificate", "Сертификат HTTPS-сервера не прошёл проверку. Проверь дату телефона и VPN.");
#ifdef GWEB_TESTING
        fprintf(stderr, "TLS test failure: stage=%s result=%d ssl_error=%d errno=%d (%s)\n", stage, result, error, errno, strerror(errno));
        ERR_print_errors_fp(stderr);
#endif
        throw Error(stage, "TLS-соединение прервано или отклонено сервером.");
    };
    int rc;
    while ((rc = SSL_connect(ssl.get())) != 1) retry(rc, "handshake");
    std::string wire = request.method + " " + url.path + " HTTP/1.1\r\nHost: " + url.host;
    if (url.port != 443) wire += ":" + std::to_string(url.port);
    wire += "\r\nConnection: close\r\nAccept-Encoding: gzip, deflate\r\n";
    for (const auto& [name, value] : request.headers) {
        if (name.empty() || name.find_first_of("\r\n: ") != std::string::npos || value.find_first_of("\r\n") != std::string::npos)
            throw Error("http", "Недопустимый HTTP-заголовок.");
        std::string key = lower(name);
        if (key == "host" || key == "connection" || key == "content-length" || key == "transfer-encoding" || key == "accept-encoding")
            throw Error("http", "Попытка переопределить служебный HTTP-заголовок.");
        wire += name + ": " + value + "\r\n";
    }
    if (request.method != "GET" || !request.body.empty()) wire += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";
    wire += "\r\n"; wire += request.body;
    size_t sent = 0;
    while (sent < wire.size()) {
        if (Clock::now() >= deadline) throw Error("timeout", "Истекло время отправки HTTPS-запроса.");
        rc = SSL_write(ssl.get(), wire.data() + sent, static_cast<int>(std::min<size_t>(wire.size() - sent, 16384)));
        if (rc > 0) sent += static_cast<size_t>(rc); else retry(rc, "send");
    }
    HttpDecoder decoder;
    std::array<char, 16384> buffer{};
    while (!decoder.done()) {
        if (Clock::now() >= deadline) throw Error("timeout", "Сервер не завершил ответ за отведённое время.");
        rc = SSL_read(ssl.get(), buffer.data(), buffer.size());
        if (rc > 0) decoder.feed(std::string_view(buffer.data(), static_cast<size_t>(rc)));
        else if (SSL_get_error(ssl.get(), rc) == SSL_ERROR_ZERO_RETURN) { decoder.eof(); break; }
        else retry(rc, "receive");
    }
    return decoder.take();
}
} // namespace

Response HttpsTransport::operator()(const std::string& target, const Request& request) const {
    Url url = Url::parse(target);
    auto deadline = Clock::now() + std::chrono::seconds(std::clamp(request.timeout_seconds, 5, 300));
    if (proxy.enabled && (proxy.scheme == "socks5" || proxy.scheme == "http")) {
        Fd fd(connect_tcp(proxy.host, proxy.port, deadline, true));
        if (proxy.scheme == "socks5") socks5_handshake(fd.value, proxy, url, deadline);
        else http_connect_handshake(fd.value, proxy, url, deadline);
        return exchange(url, request, fd.value, deadline);
    }
    Fd fd(connect_tcp(url.host, url.port, deadline, false));
    return exchange(url, request, fd.value, deadline);
}
#ifdef GWEB_TESTING
Response HttpsTransport::connected(const std::string& target, const Request& request,
                                  int owned_fd, const std::string& trusted_ca_file) const {
    Fd fd(owned_fd);
    int flags = fcntl(fd.value, F_GETFL, 0);
    if (flags < 0 || fcntl(fd.value, F_SETFL, flags | O_NONBLOCK) < 0) throw Error("socket", "fcntl failed");
    return exchange(Url::parse(target), request, fd.value,
                    Clock::now() + std::chrono::seconds(request.timeout_seconds), trusted_ca_file);
}
Response HttpsTransport::connected_proxy(const std::string& target, const Request& request,
                                        int owned_fd, const std::string& trusted_ca_file) const {
    Fd fd(owned_fd);
    int flags = fcntl(fd.value, F_GETFL, 0);
    if (flags < 0 || fcntl(fd.value, F_SETFL, flags | O_NONBLOCK) < 0) throw Error("socket", "fcntl failed");
    Url url = Url::parse(target);
    auto deadline = Clock::now() + std::chrono::seconds(request.timeout_seconds);
    if (proxy.scheme == "socks5") socks5_handshake(fd.value, proxy, url, deadline);
    else if (proxy.scheme == "http") http_connect_handshake(fd.value, proxy, url, deadline);
    else throw Error("proxy", "Unsupported test proxy scheme");
    return exchange(url, request, fd.value, deadline, trusted_ca_file);
}
#endif
} // namespace gweb
