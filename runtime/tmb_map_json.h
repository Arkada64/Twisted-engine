// SPDX-License-Identifier: MIT
// The small JSON parser of the online map files (runtime/tmb_online_maps.cpp): objects, arrays, numbers, strings,
// booleans and null. Limits against a crafted file (SECURITY_REVIEW S4): nesting depth 32, at most 100000 values,
// finite numbers only, and a file of at most 4 MB. Header-only so a test can compile it alone.
#pragma once

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace tmb::maps::json
{
// A small JSON parser: enough for the map files (objects, arrays, numbers, strings, booleans, null).
struct Json
{
    enum class Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Type::Null;
    bool boolean = false;
    double num = 0.0;
    std::string str;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;

    const Json *get(const char *key) const
    {
        if (type != Type::Obj)
            return nullptr;
        const auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    double number(double fallback = 0.0) const { return type == Type::Num ? num : fallback; }
    int integer(int fallback = 0) const { return type == Type::Num ? static_cast<int>(num) : fallback; }
};

struct Parser
{
    static constexpr int kMaxDepth = 32;      // SECURITY_REVIEW S4: a crafted map file cannot exhaust the stack
    static constexpr size_t kMaxValues = 100000; // or the memory (as net/json.cpp)
    const std::string &text;
    size_t at = 0;
    size_t values = 0;
    explicit Parser(const std::string &s) : text(s) {}
    void space()
    {
        while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
            ++at;
    }
    bool literal(const char *word)
    {
        const size_t n = std::strlen(word);
        if (text.compare(at, n, word) != 0)
            return false;
        at += n;
        return true;
    }
    bool parse(Json &out, int depth = 0)
    {
        if (depth > kMaxDepth || ++values > kMaxValues)
            return false;
        space();
        if (at >= text.size())
            return false;
        const char c = text[at];
        if (c == '{')
            return parseObject(out, depth);
        if (c == '[')
            return parseArray(out, depth);
        if (c == '"')
        {
            out.type = Json::Type::Str;
            return parseString(out.str);
        }
        if (c == 't' && literal("true"))
        {
            out.type = Json::Type::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f' && literal("false"))
        {
            out.type = Json::Type::Bool;
            out.boolean = false;
            return true;
        }
        if (c == 'n' && literal("null"))
        {
            out.type = Json::Type::Null;
            return true;
        }
        return parseNumber(out);
    }
    bool parseString(std::string &out)
    {
        if (text[at] != '"')
            return false;
        ++at;
        out.clear();
        while (at < text.size())
        {
            char c = text[at++];
            if (c == '"')
                return true;
            if (c == '\\' && at < text.size())
            {
                char e = text[at++];
                if (e == 'n') out += '\n';
                else if (e == 't') out += '\t';
                else if (e == 'r') out += '\r';
                else if (e == 'u' && at + 4 <= text.size()) { out += '?'; at += 4; }
                else out += e;
            }
            else
                out += c;
        }
        return false;
    }
    bool parseNumber(Json &out)
    {
        const size_t start = at;
        if (at < text.size() && (text[at] == '-' || text[at] == '+'))
            ++at;
        bool digits = false;
        while (at < text.size() && (std::isdigit(static_cast<unsigned char>(text[at])) || text[at] == '.' ||
                                    text[at] == 'e' || text[at] == 'E' || text[at] == '+' || text[at] == '-'))
        {
            if (std::isdigit(static_cast<unsigned char>(text[at])))
                digits = true;
            ++at;
        }
        if (!digits)
            return false;
        out.type = Json::Type::Num;
        out.num = std::strtod(text.c_str() + start, nullptr);
        return std::isfinite(out.num);
    }
    bool parseArray(Json &out, int depth)
    {
        out.type = Json::Type::Arr;
        ++at;
        space();
        if (at < text.size() && text[at] == ']')
        {
            ++at;
            return true;
        }
        while (at < text.size())
        {
            Json item;
            if (!parse(item, depth + 1))
                return false;
            out.arr.push_back(std::move(item));
            space();
            if (at < text.size() && text[at] == ',')
            {
                ++at;
                continue;
            }
            if (at < text.size() && text[at] == ']')
            {
                ++at;
                return true;
            }
            return false;
        }
        return false;
    }
    bool parseObject(Json &out, int depth)
    {
        out.type = Json::Type::Obj;
        ++at;
        space();
        if (at < text.size() && text[at] == '}')
        {
            ++at;
            return true;
        }
        while (at < text.size())
        {
            space();
            std::string key;
            if (!parseString(key))
                return false;
            space();
            if (at >= text.size() || text[at] != ':')
                return false;
            ++at;
            Json value;
            if (!parse(value, depth + 1))
                return false;
            out.obj[std::move(key)] = std::move(value);
            space();
            if (at < text.size() && text[at] == ',')
            {
                ++at;
                continue;
            }
            if (at < text.size() && text[at] == '}')
            {
                ++at;
                return true;
            }
            return false;
        }
        return false;
    }
};

inline bool readJson(const std::filesystem::path &path, Json &out)
{
    std::error_code sizeError;
    const auto size = std::filesystem::file_size(path, sizeError);
    if (sizeError || size > (4u << 20)) // SECURITY_REVIEW S4: 4 MB is more than any map file needs
        return false;
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    Parser parser(text);
    return parser.parse(out);
}
}
