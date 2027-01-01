// Kills, deaths, damage and what they are worth. Kept as TMB Online does it (func_00175AA0): for every car its owner counts who killed and
// hurt it, and tells these sums; everybody adds them up himself. So no PC can miss a point, and nobody writes his own.
#pragma once
#include "wire.h"

#include <map>

namespace tw::net
{
    // DogEatDog: the points for kills and assists of Twisted Metal (2012), read from its program (reference/online/SCORING.md). When somebody is
    // blown up, each one's share of the damage since he came back decides what it was worth. The others are TMB Online's own, with its formulas.
    enum class Scoring : uint8_t { Kills, NetKills, Damage, NetDamage, Carnage, DogEatDog };
    enum Grade : uint8_t { None, PoachKill, SoftKill, Kill, StrongKill, SuperKill, SoftAssist, Assist, StrongAssist };
    constexpr std::array<int, 9> kWorth{0, 25, 50, 75, 100, 125, 25, 50, 75};
    constexpr int kSuicideCosts = 125;
    const char *gradeName(uint8_t grade);            // "STRONG KILL", to show
    // damage: what each car did to him in this life. killer -1 or himself: nobody gets anything.
    std::array<uint8_t, kCars> grades(const std::array<float, kCars> &damage, int car, int killer);

    struct ScoreRules
    {
        Scoring scoring = Scoring::Kills;
        int kills = 0, points = 0;                   // limits; 0: none
        uint32_t time = 0;                           // ms; 0: none
        static ScoreRules of(const std::map<std::string, std::string> &options); // the lobby's: scoring, kills, points, minutes
    };
    struct Score { int kills = 0, deaths = 0, suicides = 0, assists = 0; float damage = 0, taken = 0; int points = 0; };

    class Scores
    {
    public:
        explicit Scores(ScoreRules rules) : rules_(rules) {}
        const ScoreRules &rules() const { return rules_; }
        // At the owner's PC, and everywhere when the news of a death comes. killer -1 or himself: his own fault.
        void died(int car, int killer, const std::array<uint8_t, kCars> &grade = {});
        void hurt(int car, int by, float damage);
        const Tally &row(int car) const { return rows_[car]; }
        void take(int car, const Tally &r) { if (ok(car)) rows_[car] = r; }
        // Somebody left for good: what the others got from him stays theirs.
        void left(int car);
        // Somebody new in this slot begins at 0.
        void joined(int car);
        const TallyLeft &base() const { return base_; }
        void take(const TallyLeft &b) { base_ = b; }

        Score of(int car) const;
        // The best first. `in`: which slots play.
        std::vector<int> ranking(uint8_t in) const;
        // The host: is it over? elapsed: ms since the start.
        std::optional<Over> over(uint8_t in, uint32_t elapsed) const;

    private:
        static bool ok(int car) { return car >= 0 && car < kCars; }
        const ScoreRules rules_;
        std::array<Tally, kCars> rows_{};
        TallyLeft base_{};
    };
}
