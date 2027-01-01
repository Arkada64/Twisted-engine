// One request to our server. The server's certificate must be exactly the one we know (its SHA-256); this is checked before
// anything, the log-in included, is sent. No redirects, no proxies, answers of 1 MB at most. https_win.cpp (WinHTTP),
// https_openssl.cpp (tests on Linux).
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace tw::net
{
    struct ServerAddress
    {
        std::string host;
        uint16_t port = 7780;
        std::array<uint8_t, 32> certificate{};
        static bool parse(const std::string &s, ServerAddress &out); // "host:port#<64 hex digits>"
    };
    struct Answer
    {
        int status = 0;    // 0: no answer (see error)
        std::string body, error;
        bool stranger = false; // another certificate than ours
    };
    class Https
    {
    public:
        explicit Https(ServerAddress a);
        ~Https();
        Answer call(const char *method, const std::string &path, const std::string &token, const std::string &body, int timeoutMs);
        void cancel(); // from another thread: the running call ends soon, later ones at once
    private:
        struct Impl;
        std::unique_ptr<Impl> p_;
    };
    constexpr size_t kMostAnswer = 1 << 20;
}
