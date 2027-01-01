#include "scores.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace { constexpr int kMostKills = 999, kKillWorth = 30; constexpr float kMostDamage = 999990; }

    ScoreRules ScoreRules::of(const std::map<std::string, std::string> &options)
    {
        const auto number = [&](const char *name, int most)
        {
            const auto i = options.find(name);
            if (i == options.end() || i->second.empty() || i->second.size() > 6) return 0;
            int v = 0;
            for (const char c : i->second) { if (c < '0' || c > '9') return 0; v = v * 10 + (c - '0'); }
            return std::min(v, most);
        };
        ScoreRules r;
        const auto s = options.find("scoring");
        const std::string n = s == options.end() ? "" : s->second;
        r.scoring = n == "dogeatdog" ? Scoring::DogEatDog : n == "netkills" ? Scoring::NetKills : n == "damage" ? Scoring::Damage : n == "netdamage" ? Scoring::NetDamage : n == "carnage" ? Scoring::Carnage : Scoring::Kills;
        r.kills = number("kills", kMostKills), r.points = number("points", 999990), r.time = static_cast<uint32_t>(number("minutes", 600)) * 60000;
        return r;
    }

    const char *gradeName(uint8_t g)
    {
        static constexpr const char *names[] = {"", "POACH KILL", "SOFT KILL", "KILL", "STRONG KILL", "SUPER KILL", "SOFT ASSIST", "ASSIST", "STRONG ASSIST"};
        return g < 9 ? names[g] : "";
    }

    std::array<uint8_t, kCars> grades(const std::array<float, kCars> &damage, int car, int killer)
    {
        std::array<uint8_t, kCars> r{};
        float all = 0;
        for (int c = 0; c < kCars; ++c) if (c != car) all += damage[c];
        if (killer < 0 || killer >= kCars || killer == car) return r;
        for (int c = 0; c < kCars; ++c)
        {
            if (c == car) continue;
            const float part = all > 0 ? damage[c] / all : 0;
            if (c == killer) r[c] = part > 0.995f ? SuperKill : part >= 0.75f ? StrongKill : part >= 0.5f ? Kill : part >= 0.2f ? SoftKill : PoachKill;
            else r[c] = part >= 0.75f ? StrongAssist : part >= 0.5f ? Assist : part >= 0.2f ? SoftAssist : None;
        }
        return r;
    }

    void Scores::died(int car, int killer, const std::array<uint8_t, kCars> &grade)
    {
        if (!ok(car)) return;
        for (int c = 0; c < kCars; ++c)
            if (c != car && grade[c] && grade[c] < kWorth.size())
            {
                rows_[car].given[c] = std::min<uint32_t>(rows_[car].given[c] + static_cast<uint32_t>(kWorth[grade[c]]), 999990);
                if (grade[c] >= SoftAssist) rows_[car].helped[c] = static_cast<uint16_t>(std::min<int>(rows_[car].helped[c] + 1, kMostKills));
            }
        uint16_t &n = rows_[car].killedBy[ok(killer) ? killer : car];
        n = static_cast<uint16_t>(std::min<int>(n + 1, kMostKills));
    }
    void Scores::hurt(int car, int by, float damage)
    {
        if (ok(car) && ok(by) && by != car && std::isfinite(damage) && damage > 0) rows_[car].damageBy[by] = std::min(rows_[car].damageBy[by] + damage, kMostDamage);
    }
    void Scores::left(int car)
    {
        if (!ok(car)) return;
        for (int c = 0; c < kCars; ++c)
            if (c != car)
                base_.kills[c] = static_cast<uint16_t>(std::min(base_.kills[c] + rows_[car].killedBy[c], kMostKills)), base_.damage[c] = std::min(base_.damage[c] + rows_[car].damageBy[c], kMostDamage),
                base_.given[c] = std::min<uint32_t>(base_.given[c] + rows_[car].given[c], 999990), base_.helped[c] = static_cast<uint16_t>(std::min(base_.helped[c] + rows_[car].helped[c], kMostKills));
        rows_[car] = {};
    }
    void Scores::joined(int car)
    {
        if (!ok(car)) return;
        rows_[car] = {}, base_.kills[car] = 0, base_.damage[car] = 0, base_.given[car] = 0, base_.helped[car] = 0;
        for (int c = 0; c < kCars; ++c) rows_[c].killedBy[car] = 0, rows_[c].damageBy[car] = 0, rows_[c].given[car] = 0, rows_[c].helped[car] = 0;
    }

    Score Scores::of(int car) const
    {
        Score s;
        if (!ok(car)) return s;
        s.kills = base_.kills[car], s.damage = base_.damage[car], s.suicides = rows_[car].killedBy[car], s.assists = base_.helped[car];
        int given2012 = static_cast<int>(base_.given[car]);
        for (int c = 0; c < kCars; ++c)
        {
            s.deaths += rows_[car].killedBy[c], s.taken += rows_[car].damageBy[c];
            if (c != car) s.kills += rows_[c].killedBy[car], s.damage += rows_[c].damageBy[car], s.assists += rows_[c].helped[car], given2012 += static_cast<int>(rows_[c].given[car]);
        }
        s.kills = std::min(s.kills, kMostKills), s.deaths = std::min(s.deaths, kMostKills);
        const int given = static_cast<int>(std::min(s.damage, kMostDamage)), got = static_cast<int>(std::min(s.taken, kMostDamage));
        switch (rules_.scoring)
        {
        case Scoring::DogEatDog: s.points = std::min(given2012, 999990) - s.suicides * kSuicideCosts; break;
        case Scoring::Kills: s.points = s.kills - s.suicides; break;
        case Scoring::NetKills: s.points = s.kills - (s.suicides + s.deaths); break; // deaths has the suicides in it: they count twice, as in the original
        case Scoring::Damage: s.points = given; break;
        case Scoring::NetDamage: s.points = given - got; break;
        case Scoring::Carnage: s.points = given + (s.kills - s.suicides) * kKillWorth; break;
        }
        return s;
    }

    std::vector<int> Scores::ranking(uint8_t in) const
    {
        std::vector<int> r;
        for (int c = 0; c < kCars; ++c) if (in >> c & 1) r.push_back(c);
        std::stable_sort(r.begin(), r.end(), [this](int a, int b) { return of(a).points > of(b).points; });
        return r;
    }

    std::optional<Over> Scores::over(uint8_t in, uint32_t elapsed) const
    {
        const std::vector<int> r = ranking(in);
        if (r.empty()) return {};
        Over o;
        const bool draw = r.size() > 1 && of(r[0]).points == of(r[1]).points;
        o.winner = static_cast<int8_t>(draw ? -1 : r[0]);
        for (const int c : r)
        {
            const Score s = of(c);
            if (rules_.kills && s.kills >= rules_.kills) { o.why = Over::Kills; return o; }
            if (rules_.points && s.points >= rules_.points) { o.why = Over::Points; return o; }
        }
        if (rules_.time && elapsed >= rules_.time) { o.why = Over::Time; return o; }
        return {};
    }
}
