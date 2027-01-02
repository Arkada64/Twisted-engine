#include "login.h"
#include "json.h"
#include "sha256.h"

#include <chrono>
#include <map>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace tw::net
{
    namespace
    {
#ifdef _WIN32
        using Sock = SOCKET;
        constexpr Sock kNone = INVALID_SOCKET;
        void shut(Sock s) { closesocket(s); }
        int ready(Sock s, int ms) { WSAPOLLFD p{s, POLLRDNORM, 0}; return WSAPoll(&p, 1, ms); }
#else
        using Sock = int;
        constexpr Sock kNone = -1;
        void shut(Sock s) { close(s); }
        int ready(Sock s, int ms) { pollfd p{s, POLLIN, 0}; return poll(&p, 1, ms); }
#endif
        // From the system's generator for secrets, never from a guessable one.
        bool secret(uint8_t *d, size_t n)
        {
#ifdef _WIN32
            return BCryptGenRandom(nullptr, d, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#else
            return getrandom(d, n, 0) == static_cast<ssize_t>(n);
#endif
        }
        // Somebody in our name must not listen there, and nobody outside this PC is heard.
        Sock listenHere(uint16_t port)
        {
#ifdef _WIN32
            static const bool once = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
            (void)once;
#endif
            const Sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == kNone) return kNone;
            const int yes = 1;
#ifdef _WIN32
            setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&yes), sizeof yes);
#else
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
            sockaddr_in a{};
            a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) || listen(s, 8)) { shut(s); return kNone; }
            return s;
        }
        std::string unurl(const std::string &s)
        {
            const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
            std::string r;
            for (size_t i = 0; i < s.size(); ++i)
                if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) r += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2])), i += 2;
                else r += s[i] == '+' ? ' ' : s[i];
            return r;
        }
        bool same(const std::string &a, const std::string &b)
        {
            unsigned d = a.size() != b.size();
            for (size_t i = 0; i < a.size() && i < b.size(); ++i) d |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
            return !d;
        }
        void say(Sock s, const char *status, const char *text)
        {
            const std::string page = std::string("<!doctype html><meta charset=utf-8><title>Twisted Engine</title><body style=\"background:#111;color:#ddd;font:20px sans-serif;text-align:center;padding-top:20vh\">") + text;
            const std::string a = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + std::to_string(page.size()) +
                                  "\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'none'; style-src 'unsafe-inline'\r\n\r\n" + page;
            send(s, a.data(), static_cast<int>(a.size()), 0);
#ifdef _WIN32
            shutdown(s, SD_SEND);
#else
            shutdown(s, SHUT_WR);
#endif
        }
    }

    std::string urlText(const std::string &s)
    {
        static const char *const h = "0123456789ABCDEF";
        std::string r;
        for (const char c : s)
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') r += c;
            else r += '%', r += h[static_cast<unsigned char>(c) >> 4], r += h[c & 15];
        return r;
    }
    std::string base64url(const uint8_t *d, size_t n)
    {
        static const char *const k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string r;
        for (size_t i = 0; i < n; i += 3)
        {
            const uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
            r += k[v >> 18], r += k[v >> 12 & 63];
            if (i + 1 < n) r += k[v >> 6 & 63];
            if (i + 2 < n) r += k[v & 63];
        }
        return r;
    }

    Login::Login(Options o) : o_(std::move(o)), https_(o_.server), token_(o_.kept), worker_([this] { work(); }) { add([this] { look(); }); }
    Login::~Login()
    {
        stop_ = cancel_ = true;
        https_.cancel();
        { std::lock_guard l(m_); jobs_.clear(); }
        wake_.notify_all();
        worker_.join();
    }
    void Login::add(std::function<void()> j) { { std::lock_guard l(m_); if (jobs_.size() < 16) jobs_.push_back(std::move(j)); } wake_.notify_all(); }
    void Login::work()
    {
        for (;;)
        {
            std::function<void()> j;
            {
                std::unique_lock l(m_);
                wake_.wait(l, [&] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                j = std::move(jobs_.front()), jobs_.pop_front();
            }
            j();
        }
    }
    Login::State Login::state() const { std::lock_guard l(m_); return state_; }
    void Login::set(Where w, const std::string &notice) { std::lock_guard l(m_); state_.where = w, state_.notice = notice; if (w != Where::In) state_.name.clear(); }

    bool Login::fetch(const char *method, const char *path, const std::string &token, const std::string &body, Json &out, std::string &code)
    {
        const Answer a = https_.call(method, path, token, body, 30000); // the server itself has to ask Discord
        code = "offline";
        std::string text = a.error;
        if (a.status && !Json::parse(a.body, out)) text = "The server's answer makes no sense.";
        else if (a.status >= 200 && a.status < 300) { code.clear(); return true; }
        else if (a.status) code = out["error"]["code"].words(40), text = out["error"]["message"].words(300);
        std::lock_guard l(m_);
        state_.notice = text;
        return false;
    }

    // Is the kept log-in still good?
    void Login::look()
    {
        set(Where::Checking);
        Json j;
        std::string code;
        if (!fetch("GET", "/v1/info", "", "", j, code)) return set(Where::Offline, state().notice);
        { const std::string in = j["discord"]["invite"].words(100); std::lock_guard l(m_); state_.invite = in.rfind("https://discord.gg/", 0) == 0 ? in : ""; }
        if (j["api"].whole(1, 1000, 0) != 1 || j["login"].text != "discord") return set(Where::Offline, "The server needs another version of the launcher.");
        if (token_.empty()) return set(Where::Out);
        if (fetch("GET", "/v1/me", token_, "", j, code))
        {
            std::lock_guard l(m_);
            state_.where = Where::In, state_.name = j["name"].words(24), state_.notice.clear();
        }
        else if (code == "login_needed") { token_.clear(); if (o_.keep) o_.keep(""); set(Where::Out, "Please log in again."); } // over, or banned
        else set(Where::Offline, state().notice);
    }
    void Login::retry() { add([this] { const Where w = state().where; if (w == Where::Offline || w == Where::Out) look(); }); }
    void Login::cancel() { cancel_ = true; }
    void Login::start()
    {
        cancel_ = false;
        add([this] { if (const Where w = state().where; w == Where::Out || w == Where::Offline) go(); });
    }
    void Login::logout()
    {
        add([this]
        {
            if (token_.empty()) return;
            Json j;
            std::string code;
            fetch("POST", "/v1/logout", token_, "{}", j, code);
            token_.clear();
            if (o_.keep) o_.keep("");
            set(Where::Out);
        });
    }
    void Login::askPass()
    {
        { std::lock_guard l(m_); pass_.clear(); if (state_.where != Where::In || state_.passing) return; state_.passing = true; }
        add([this]
        {
            Json j;
            std::string code;
            const bool ok = fetch("POST", "/v1/game", token_, "{}", j, code);
            if (code == "login_needed") { token_.clear(); if (o_.keep) o_.keep(""); set(Where::Out, "Please log in again."); }
            std::lock_guard l(m_);
            state_.passing = false;
            if (ok) pass_ = j["pass"].words(200), state_.name = j["name"].words(24), state_.news = j["news"].words(4000), state_.notice.clear();
        });
    }
    bool Login::takePass(std::string &pass)
    {
        std::lock_guard l(m_);
        if (pass_.empty()) return false;
        pass = std::move(pass_), pass_.clear();
        return true;
    }

    void Login::go()
    {
        set(Where::Checking);
        Json j;
        std::string code;
        if (!fetch("GET", "/v1/info", "", "", j, code)) return set(Where::Offline, state().notice);
        const std::string client = j["discord"]["client_id"].text, scope = j["discord"]["scope"].text;
        if (client.empty() || client.size() > 20 || client.find_first_not_of("0123456789") != std::string::npos) return set(Where::Offline, "The server needs another version of the launcher.");
        // The first of the agreed doors that is free on this PC.
        Sock door = kNone;
        std::string back, host;
        for (const Json &b : j["discord"]["back"].list)
        {
            const std::string start = "http://127.0.0.1:", end = "/discord";
            if (door != kNone || b.text.rfind(start, 0) || b.text.size() > 40 || b.text.size() < start.size() + end.size() + 1 || b.text.substr(b.text.size() - end.size()) != end) continue;
            const std::string port = b.text.substr(start.size(), b.text.size() - start.size() - end.size());
            if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos || std::stoi(port) < 1024 || std::stoi(port) > 65535) continue;
            if ((door = listenHere(static_cast<uint16_t>(std::stoi(port)))) != kNone) back = b.text, host = "127.0.0.1:" + port;
        }
        if (door == kNone) return set(Where::Out, "Another program is in the way of the log-in. Close other launchers and try again.");
        uint8_t raw[64];
        if (!secret(raw, sizeof raw)) { shut(door); return set(Where::Out, "Windows gave no random numbers."); }
        const std::string mark = base64url(raw, 32), proof = base64url(raw + 32, 32);
        Sha256 h;
        h.add(proof.data(), proof.size());
        const auto sum = h.done();
        set(Where::Browser);
        if (o_.browser)
            o_.browser(o_.discord + "?response_type=code&client_id=" + client + "&scope=" + urlText(scope) + "&redirect_uri=" + urlText(back) + "&state=" + mark +
                       "&code_challenge=" + base64url(sum.data(), sum.size()) + "&code_challenge_method=S256");

        std::string got, why = "The log-in took too long.";
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(o_.waitSeconds);
        while (got.empty() && !cancel_ && std::chrono::steady_clock::now() < end)
        {
            if (ready(door, 100) <= 0) continue;
            const Sock c = accept(door, nullptr, nullptr);
            if (c == kNone) continue;
            std::string in;
            const auto soon = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (in.size() < 8192 && in.find("\r\n\r\n") == std::string::npos && !cancel_ && std::chrono::steady_clock::now() < soon)
            {
                char b[2048];
                if (ready(c, 100) <= 0) continue;
                const auto n = recv(c, b, sizeof b, 0);
                if (n <= 0) break;
                in.append(b, static_cast<size_t>(n));
            }
            // Only the one address, called by this name (no other site pretending to be this PC), and only with our own state. Everything else
            // is sent away and the waiting goes on, so nobody can end or replace the log-in from outside.
            std::map<std::string, std::string> v;
            const size_t line = in.find("\r\n");
            const bool ours = in.rfind("GET /discord?", 0) == 0 && in.find("\r\n\r\n") != std::string::npos && line != std::string::npos && in.find("\r\nHost: " + host + "\r\n") != std::string::npos;
            if (ours)
            {
                const std::string q = in.substr(13, in.find(' ', 13) - 13);
                for (size_t at = 0; at <= q.size() && v.size() < 16;)
                {
                    const size_t next = std::min(q.find('&', at), q.size()), is = q.find('=', at);
                    if (is != std::string::npos && is < next) v.emplace(unurl(q.substr(at, is - at)), unurl(q.substr(is + 1, next - is - 1)));
                    at = next + 1;
                }
            }
            if (!ours || !same(v["state"], mark) || (v.count("iss") && v["iss"] != "https://discord.com")) say(c, "404 Not Found", "Nothing here.");
            else if (!v["code"].empty()) got = v["code"], say(c, "200 OK", "Done. You can close this page and go back to the launcher.");
            else { say(c, "200 OK", "You are not logged in. You can close this page."); why = v["error"] == "access_denied" ? "You said no at Discord." : "Discord did not let you in. Please try again."; shut(c); break; }
            shut(c);
        }
        shut(door);
        if (got.empty()) return set(Where::Out, cancel_ ? "" : why);
        set(Where::Checking);
        if (!fetch("POST", "/v1/discord", "", "{\"code\":" + Json::quote(got) + ",\"verifier\":" + Json::quote(proof) + ",\"back\":" + Json::quote(back) + "}", j, code))
            return set(code == "offline" ? Where::Offline : Where::Out, state().notice);
        const std::string token = j["token"].words(200), name = j["name"].words(24);
        if (token.empty() || name.empty()) return set(Where::Out, "The server's answer makes no sense.");
        token_ = token;
        if (o_.keep) o_.keep(token_);
        std::lock_guard l(m_);
        state_.where = Where::In, state_.name = name, state_.notice.clear();
    }
}
