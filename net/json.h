// The little JSON we need: reads what the server says. Anything odd makes the whole answer invalid.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace tw::net
{
    class Json
    {
    public:
        enum class Type { None, Bool, Number, Text, List, Object } type = Type::None;
        double number = 0; // a Bool: 0 or 1
        std::string text;
        std::vector<Json> list;
        std::map<std::string, Json> object;

        static bool parse(const std::string &s, Json &out);
        static std::string quote(const std::string &s);
        const Json &operator[](const char *name) const;
        // A whole number from low to high, else `other`.
        long long whole(long long low, long long high, long long other) const;
        bool yes() const { return type == Type::Bool && number != 0; }
        // Printable text of at most `most` bytes: control characters become spaces.
        std::string words(size_t most) const;
    };
}
