#include "https.h"
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <cstring>
#include <mutex>

namespace tw::net
{
    namespace
    {
        std::wstring wide(const std::string &s)
        {
            std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)), 0);
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), static_cast<int>(w.size()));
            return w;
        }
        struct Check { const std::array<uint8_t, 32> *want; std::atomic<int> result{0}; }; // 1 ours, -1 not
        bool ours(HINTERNET request, const std::array<uint8_t, 32> &want)
        {
            PCCERT_CONTEXT cert = nullptr;
            DWORD size = sizeof cert;
            if (!WinHttpQueryOption(request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &size) || !cert) return false;
            BYTE hash[32];
            DWORD n = sizeof hash;
            const bool same = CryptHashCertificate2(L"SHA256", 0, nullptr, cert->pbCertEncoded, cert->cbCertEncoded, hash, &n) && n == 32 && !std::memcmp(hash, want.data(), 32);
            CertFreeCertificateContext(cert);
            return same;
        }
        // The connection is up and secure, nothing of the request is sent yet: the one moment to look at the certificate.
        void CALLBACK status(HINTERNET handle, DWORD_PTR context, DWORD what, LPVOID, DWORD)
        {
            auto *c = reinterpret_cast<Check *>(context);
            if (what != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST || !c) return;
            const bool good = ours(handle, *c->want);
            c->result = good ? 1 : -1;
            if (!good) WinHttpCloseHandle(handle); // ends the request before it is sent
        }
    }
    struct Https::Impl
    {
        ServerAddress a;
        HINTERNET session = nullptr, connection = nullptr, running = nullptr;
        std::mutex m;
        bool stop = false;
    };
    Https::Https(ServerAddress a) : p_(new Impl)
    {
        p_->a = std::move(a);
        p_->session = WinHttpOpen(L"TwistedEngine", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
        DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (p_->session && !WinHttpSetOption(p_->session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls)) // before Windows 11
            tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2, WinHttpSetOption(p_->session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls);
        if (p_->session) p_->connection = WinHttpConnect(p_->session, wide(p_->a.host).c_str(), p_->a.port, 0);
    }
    Https::~Https()
    {
        cancel();
        if (p_->connection) WinHttpCloseHandle(p_->connection);
        if (p_->session) WinHttpCloseHandle(p_->session);
    }
    void Https::cancel()
    {
        std::lock_guard lock(p_->m);
        p_->stop = true;
        if (p_->running) WinHttpCloseHandle(p_->running), p_->running = nullptr;
    }
    Answer Https::call(const char *method, const std::string &path, const std::string &token, const std::string &body, int timeoutMs)
    {
        Answer r;
        Check check{&p_->a.certificate};
        HINTERNET q = nullptr;
        {
            std::lock_guard lock(p_->m);
            if (!p_->stop && p_->connection)
                p_->running = q = WinHttpOpenRequest(p_->connection, wide(method).c_str(), wide(path).c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
        }
        if (!q) { r.error = "The connection is closed."; return r; }
        // Windows' own checks are off because ours is stricter: exactly one certificate is good.
        DWORD ignore = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&check);
        const std::wstring head = token.empty() ? std::wstring() : L"Authorization: Bearer " + wide(token);
        bool ok = WinHttpSetOption(q, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof ignore) && WinHttpSetOption(q, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off) &&
                  WinHttpSetOption(q, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context) &&
                  WinHttpSetStatusCallback(q, status, WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0) != WINHTTP_INVALID_STATUS_CALLBACK &&
                  WinHttpSetTimeouts(q, 10000, 10000, 10000, timeoutMs) &&
                  WinHttpSendRequest(q, head.empty() ? nullptr : head.c_str(), static_cast<DWORD>(head.size()), const_cast<char *>(body.data()),
                                     static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), context) &&
                  check.result == 1 && WinHttpReceiveResponse(q, nullptr);
        DWORD code = 0, size = sizeof code;
        ok = ok && WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &size, nullptr);
        char b[8192];
        for (DWORD n = 0; ok; r.body.append(b, n))
            if (!WinHttpReadData(q, b, sizeof b, &n) || r.body.size() + n > kMostAnswer) ok = false;
            else if (!n) break;
        {
            std::lock_guard lock(p_->m);
            if (p_->running == q && check.result >= 0) WinHttpCloseHandle(q); // else it is closed already
            p_->running = nullptr;
        }
        r.stranger = check.result < 0;
        if (ok) r.status = static_cast<int>(code);
        else r.body.clear(), r.error = r.stranger ? "This is not our server: its certificate is another one." : "The server does not answer.";
        return r;
    }
}
