#include "https.h"
#include <cctype>

namespace tw::net
{
    namespace { int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; } }
    bool ServerAddress::parse(const std::string &s, ServerAddress &out)
    {
        const size_t hash = s.find('#'), colon = s.rfind(':', hash);
        if (hash == std::string::npos || colon == std::string::npos || !colon || colon > 253 || hash - colon - 1 > 5) return false;
        int port = 0;
        for (size_t i = colon + 1; i < hash; ++i) { if (s[i] < '0' || s[i] > '9') return false; port = port * 10 + (s[i] - '0'); }
        for (size_t i = 0; i < colon; ++i) if (!std::isalnum(static_cast<unsigned char>(s[i])) && s[i] != '.' && s[i] != '-') return false;
        out.host = s.substr(0, colon), out.port = static_cast<uint16_t>(port);
        if (port < 1 || port > 65535 || s.size() - hash - 1 != 2 * out.certificate.size()) return false;
        for (size_t i = 0; i < out.certificate.size(); ++i) { const int a = digit(s[hash + 1 + 2 * i]), b = digit(s[hash + 2 + 2 * i]); if (a < 0 || b < 0) return false; out.certificate[i] = static_cast<uint8_t>(a * 16 + b); }
        return true;
    }
}
