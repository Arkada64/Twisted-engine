#include "json.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace tw::net
{
    namespace
    {
        struct Reader
        {
            const char *p, *end;
            size_t values = 0;
            void space() { while (p < end && std::strchr(" \t\r\n", *p) && *p) ++p; }
            bool is(char c) { space(); if (p < end && *p == c) return ++p, true; return false; }
            bool word(const char *w) { const size_t n = std::strlen(w); if (static_cast<size_t>(end - p) < n || std::memcmp(p, w, n)) return false; p += n; return true; }
            bool hex(unsigned &u) { u = 0; if (end - p < 4) return false; for (int i = 0; i < 4; ++i) { const char c = *p++; u = u * 16 + static_cast<unsigned>(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 1000); if (u > 0xFFFF) return false; } return true; }
            bool string(std::string &s)
            {
                while (p < end && *p != '"')
                {
                    if (static_cast<unsigned char>(*p) < 0x20) return false;
                    if (*p != '\\') { s += *p++; continue; }
                    if (++p >= end) return false;
                    const char c = *p++;
                    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
                    if (const char *f = c ? std::strchr(from, c) : nullptr) { s += to[f - from]; continue; }
                    unsigned u;
                    if (c != 'u' || !hex(u)) return false;
                    if (u >= 0xD800 && u < 0xDC00) { unsigned v; if (!word("\\u") || !hex(v) || v < 0xDC00 || v > 0xDFFF) return false; u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00); }
                    else if (u >= 0xDC00 && u < 0xE000) return false;
                    if (u < 0x80) s += static_cast<char>(u);
                    else if (u < 0x800) s += static_cast<char>(0xC0 | u >> 6), s += static_cast<char>(0x80 | (u & 63));
                    else if (u < 0x10000) s += static_cast<char>(0xE0 | u >> 12), s += static_cast<char>(0x80 | (u >> 6 & 63)), s += static_cast<char>(0x80 | (u & 63));
                    else s += static_cast<char>(0xF0 | u >> 18), s += static_cast<char>(0x80 | (u >> 12 & 63)), s += static_cast<char>(0x80 | (u >> 6 & 63)), s += static_cast<char>(0x80 | (u & 63));
                }
                return p < end && *p++ == '"';
            }
            bool value(Json &j, int depth)
            {
                if (depth > 16 || ++values > 100000) return false;
                space();
                if (p >= end) return false;
                if (is('"')) { j.type = Json::Type::Text; return string(j.text); }
                if (is('['))
                {
                    j.type = Json::Type::List;
                    if (is(']')) return true;
                    do { j.list.emplace_back(); if (!value(j.list.back(), depth + 1)) return false; } while (is(','));
                    return is(']');
                }
                if (is('{'))
                {
                    j.type = Json::Type::Object;
                    if (is('}')) return true;
                    do { std::string k; if (!is('"') || !string(k) || !is(':') || !value(j.object[k], depth + 1)) return false; } while (is(','));
                    return is('}');
                }
                if (word("true")) { j.type = Json::Type::Bool, j.number = 1; return true; }
                if (word("false")) { j.type = Json::Type::Bool; return true; }
                if (word("null")) return true;
                const char *from = p;
                while (p < end && *p && std::strchr("+-0123456789.eE", *p)) ++p;
                const std::string n(from, p);
                char *stop = nullptr;
                j.type = Json::Type::Number, j.number = std::strtod(n.c_str(), &stop);
                return !n.empty() && n.size() < 40 && !*stop && std::isfinite(j.number);
            }
        };
    }
    bool Json::parse(const std::string &s, Json &out)
    {
        Reader r{s.data(), s.data() + s.size()};
        out = {};
        if (!r.value(out, 0)) return false;
        r.space();
        return r.p == r.end;
    }
    std::string Json::quote(const std::string &s)
    {
        std::string o = "\"";
        for (const char c : s)
            if (c == '"' || c == '\\') o += '\\', o += c;
            else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
            else o += c;
        return o + '"';
    }
    const Json &Json::operator[](const char *name) const { static const Json none; const auto i = object.find(name); return i == object.end() ? none : i->second; }
    long long Json::whole(long long low, long long high, long long other) const
    {
        return type == Type::Number && number == std::floor(number) && number >= static_cast<double>(low) && number <= static_cast<double>(high) ? static_cast<long long>(number) : other;
    }
    std::string Json::words(size_t most) const
    {
        std::string o = text.substr(0, most);
        while (o.size() < text.size() && !o.empty() && (static_cast<unsigned char>(text[o.size()]) & 0xC0) == 0x80) o.pop_back(); // not half a letter
        for (char &c : o) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
        return o;
    }
}
