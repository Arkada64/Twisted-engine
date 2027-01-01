#include "../json.h"
#include <cstdio>
#include <random>
using tw::net::Json;
int main()
{
    int bad = 0; const auto ok = [&](bool b, const char *w) { if (!b) std::printf("FAIL %s\n", w), ++bad; };
    Json j; const std::string good = R"({"a":[1,2.5,-3e2,true,false,null],"b":{"c":"x\"\\\/\b\f\n\r\t\u00e9\ud83d\ude00"},"d":""})";
    ok(Json::parse(good, j) && j["a"].list.size() == 6 && j["a"].list[2].whole(-500, 0, 1) == -300 && j["b"]["c"].text == "x\"\\/\b\f\n\r\t\xC3\xA9\xF0\x9F\x98\x80" && j["no"]["where"].list.empty(), "good");
    ok(j["b"]["c"].words(9) == "x\"\\/     " && j["b"]["c"].words(10) == "x\"\\/     ", "words");
    for (const char *s : {"", "{", "[1,]", "{\"a\"}", "nul", "1 2", "\"\\q\"", "\"\\ud800\"", "\"a", "--1", "{\"a\":1,}", "\"\n\""}) ok(!Json::parse(s, j), s);
    ok(!Json::parse(std::string(100000, '['), j), "deep");
    std::mt19937 r(3); for (int i = 0; i < 400000; ++i) { std::string s = good; for (unsigned k = r() % 6; k--;) s[r() % s.size()] = static_cast<char>(r()); s.resize(r() % 4 ? s.size() : r() % s.size()); s.shrink_to_fit(); Json::parse(s, j); }
    ok(Json::parse(Json::quote("a\"b\\c\nd"), j) && j.text == "a\"b\\c d", "quote");
    std::puts(bad ? "json FAILED" : "json: all well"); return bad > 0;
}
