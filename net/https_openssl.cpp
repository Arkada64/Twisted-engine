#include "https.h"
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <chrono>
#include <cstring>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace tw::net
{
    struct Https::Impl { ServerAddress a; SSL_CTX *ctx = SSL_CTX_new(TLS_client_method()); std::atomic<bool> stop{false}; };
    Https::Https(ServerAddress a) : p_(new Impl) { p_->a = std::move(a); }
    Https::~Https() { SSL_CTX_free(p_->ctx); }
    void Https::cancel() { p_->stop = true; }
    Answer Https::call(const char *method, const std::string &path, const std::string &token, const std::string &body, int timeoutMs)
    {
        Answer r;
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        addrinfo hint{}, *found = nullptr;
        hint.ai_socktype = SOCK_STREAM, hint.ai_family = AF_INET;
        if (p_->stop || getaddrinfo(p_->a.host.c_str(), std::to_string(p_->a.port).c_str(), &hint, &found)) { r.error = "The server was not found."; return r; }
        const int s = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        connect(s, found->ai_addr, found->ai_addrlen);
        freeaddrinfo(found);
        const auto wait = [&](short what)
        {
            while (!p_->stop && std::chrono::steady_clock::now() < end) { pollfd f{s, what, 0}; if (poll(&f, 1, 50) > 0) return true; }
            return false;
        };
        SSL *ssl = SSL_new(p_->ctx);
        SSL_set_fd(ssl, s);
        const auto run = [&](auto &&f) { for (;;) { const int n = f(); if (n > 0) return n; const int e = SSL_get_error(ssl, n); if (e == SSL_ERROR_ZERO_RETURN) return 0; if ((e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) || !wait(e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT)) return -1; } };
        std::string in;
        int error = 0; socklen_t len = sizeof error;
        if (wait(POLLOUT) && !getsockopt(s, SOL_SOCKET, SO_ERROR, &error, &len) && !error && run([&] { return SSL_connect(ssl); }) > 0)
        {
            X509 *cert = SSL_get1_peer_certificate(ssl);
            unsigned char hash[32]; unsigned n = 0;
            r.stranger = !cert || !X509_digest(cert, EVP_sha256(), hash, &n) || std::memcmp(hash, p_->a.certificate.data(), 32);
            X509_free(cert);
            if (!r.stranger)
            {
                std::string q = std::string(method) + " " + path + " HTTP/1.0\r\nHost: " + p_->a.host + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
                if (!token.empty()) q += "Authorization: Bearer " + token + "\r\n";
                q += "\r\n" + body;
                char b[8192];
                if (run([&] { return SSL_write(ssl, q.data(), static_cast<int>(q.size())); }) > 0)
                    for (int k; in.size() < kMostAnswer && (k = run([&] { return SSL_read(ssl, b, sizeof b); })) > 0;) in.append(b, static_cast<size_t>(k));
            }
        }
        SSL_free(ssl), close(s);
        const size_t head = in.find("\r\n\r\n");
        if (r.stranger) r.error = "This is not our server: its certificate is another one.";
        else if (in.rfind("HTTP/1.", 0) || head == std::string::npos) r.error = "The server does not answer.";
        else r.status = std::atoi(in.c_str() + 9), r.body = in.substr(head + 4);
        return r;
    }
}
