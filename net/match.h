// The rules of a running online match (reference/online/MATCH.md), between the session and the game. Who decides what:
//   a car        its owner: the player's PC, for bots the host. Only he takes health off it and says that it is dead
//   a shot       is announced; every PC flies its own copy, and what counts is what hits on the victim's PC
//   Crazy 8's shocks and Darkside's ram: the shooter's PC
//   pickups, relics, places to come back: the host
// Knows the game only as `Game`; tests/test_match.cpp has one without a game. Everything here runs on the game's thread.
#pragma once
#include "ghost.h"
#include "maps.h"
#include "scores.h"
#include "session.h"

namespace tw::net
{
    enum class Owner : uint8_t { Nobody, Mine, Other, MyBot, HostBot };
    enum class Cause : uint8_t { Ordinary, Shock, Ram }; // of damage; the last two are the shooter's to decide

    class Game
    {
    public:
        virtual ~Game() = default;
        // All eight cars before the level loads (Nobody: loaded, but not in the match); then the game loads it and calls Room::before() and after() in every 1/60 s step.
        struct Car { uint16_t kind = 0; Owner owner = Owner::Nobody; };
        virtual void traffic(bool) {}                // before start(), the host's choice: cars on the road
        virtual void tamed(bool) {}                  // before start(): TMB Online's balance, or the same with its three car patches
        virtual bool start(const std::array<Car, kCars> &cars, int mine, const std::string &map, const std::string &mode) = 0;
        virtual void end() = 0;
        virtual void hold(bool on) = 0;                               // all cars stand still and nobody can do anything; the picture goes on
        virtual void add(int car, uint16_t kind, Owner owner) = 0;    // during the match; always the kind this slot was loaded with
        virtual void remove(int car) = 0;                             // no explosion: it is gone
        virtual void owner(int car, Owner owner) = 0;

        virtual CarState read(int car) = 0;                           // our own car; time and movement are filled in here
        virtual Vec place(int car) = 0;
        virtual float heading(int car) = 0;
        virtual void show(int car, const CarState &s) = 0;            // another one's: buttons, health, weapons, what state he is in; not where he is
        virtual void steer(int car, float heading, float speed) = 0;
        virtual void move(int car, Vec to, float turnBy) = 0;         // a little, every step
        virtual void jump(int car, Vec to, float heading) = 0;        // at once, his movement cleared
        virtual void fresh(int car, Vec to, float heading) = 0;       // a new life
        virtual void blowUp(int car) = 0;
        virtual void hurt(int car, int by, float damage) = 0;         // ours, decided by the other side: nothing is added to it any more
        virtual void heal(int car, float amount) = 0;

        virtual void fire(int car, const Shot &s, bool volley) = 0;   // volley: the first of a new one
        virtual void change(int car, const ShotChange &c) = 0;
        virtual void pickup(int pickup, bool there, int kind) = 0;
        virtual void give(int car, int kind) = 0;
        virtual void relic(int car, int relic) = 0;                   // what he carries, -1: none
        virtual void relicAt(int relic, int state, Vec at, float part) = 0; // to draw; state: Relics::State
        virtual void breakObject(int object) = 0;
    };

    class Match
    {
    public:
        struct Start
        {
            int self = 0;
            std::array<Game::Car, kCars> cars{};     // as Game::start was given them; people may have come and gone while it loaded
            uint8_t botCars = 0;                     // Garage::bots
            uint32_t seed = 0;                       // the same on every PC
            bool late = false;                       // it ran already when we came
            bool relics = true;
            ScoreRules rules;
            Ghost::Way way = Ghost::Way::Smooth;
        };
        Match(Session &session, Game &game, MapData map, Start start, const std::vector<int> &players, uint64_t now);

        void players(const std::vector<int> &slots, uint64_t now); // who is in, as often as one likes
        void take(const Session::Input &in, uint64_t now);
        // Around every 1/60 s step of the game.
        void before(uint64_t now);
        void after(uint64_t now);

        // The game asks. The answer: does it happen here and now?
        bool damage(int victim, int by, float &amount, Cause cause, uint64_t now);
        bool death(int car, uint64_t now);
        bool touch(int car, int pickup, uint64_t now);
        bool shot(int car, Shot &s, uint64_t now);   // s.id is filled in: the game keeps it with the weapon
        void shotChanged(int car, const ShotChange &c, uint64_t now);
        // A relic did something to or with a car of another PC, or knocked ours off (the game does the rest itself).
        void wasHurt(int car, int by, float amount); // health really went down by this
        void relicDid(int relic, int from, int to, float amount, uint64_t now);
        void broke(int object, uint64_t now);
        void dropRelic(uint64_t now);

        // The start and the end. Held: everybody waits for waiting(), at most a minute; then it begins without them and they come in later.
        bool held() const { return held_; }
        std::vector<int> waiting() const;
        uint32_t elapsed(uint64_t now) const;        // ms since the start
        const std::optional<Over> &over() const { return over_; }
        // What our own player just got for a kill or an assist, to show it. Only with a scoring that has it (DOG EAT DOG).
        struct Reward { uint8_t grade = 0; int points = 0, victim = -1; uint64_t at = 0; };
        std::optional<Reward> reward() { if (rewards_.empty()) return {}; const Reward r = rewards_.front(); rewards_.pop_front(); return r; }
        const ScoreRules &rules() const { return scores_.rules(); }
        Score score(int car) const { return scores_.of(car); }
        std::vector<int> ranking() const { return scores_.ranking(playing()); }
        bool dead(int car) const { return cars_[car].dead; }
        bool here(int car) const { return cars_[car].here; }
        Owner owner(int car) const;
        uint16_t kind(int car) const { return cars_[car].kind; }
        // Who was wrecked, and by whom (-1 or himself: his own fault), for the line on the picture.
        struct Fall { int car = -1, by = -1; };
        std::optional<Fall> fell() { if (falls_.empty()) return {}; const Fall f = falls_.front(); falls_.pop_front(); return f; }
        // The host's bots (Garage::bots: as many as the match's settings say). A player who comes takes the slot of one. Which
        // slots: the same answer on every PC.
        static uint8_t botSlots(const std::vector<int> &players, uint8_t botCars);
        static uint16_t spareKind(uint32_t seed, int slot); // for a slot nobody has chosen a car for
        static constexpr bool isKind(int k) { return k >= 0x20 && k <= 0x1E0 && !(k & 0x1F); }

    private:
        struct Car
        {
            uint16_t kind = 0;
            bool here = false, dead = false, mayDie = false, placed = false;
            Ghost ghost;
            Vec was;                                 // before the step
            uint64_t diedAt = 0, asked = 0, deadSeen = 0, saidDead = 0, heard = 0, removed = 0;
            uint32_t diedClock = 0, removedClock = 0;
            int hitBy = -1; uint64_t hitAt = 0;
            int relic = -1;                          // as the game was told
            uint16_t shotId = 0; uint8_t lastWeapon = 0; uint64_t lastShot = 0;
            bool still = false;                      // heard nothing for a while: buttons let go
            int steps = 0;
        };
        static bool good(int car) { return car >= 0 && car < kCars; }
        bool mine(int car) const { return car == self_ || (session_.isHost() && good(car) && bots_ >> car & 1); }
        int ownerSlot(int car) const { return bots_ >> car & 1 ? session_.host() : car; }
        void tell(const Event &e, uint64_t now) { session_.event({static_cast<uint8_t>(self_), e}, now); }
        void tell(int car, const Event &e, uint64_t now, int to = -1) { session_.event({static_cast<uint8_t>(car), e}, now, to); }
        void record(int car, const CarState &s, uint64_t now);
        void event(int from, int car, const Event &e, uint64_t now);
        void dies(int car, int killer, uint32_t at, const std::array<uint8_t, kCars> &grade, uint64_t now);
        void score(int car, int killer, const std::array<uint8_t, kCars> &grade, uint64_t now);
        uint8_t playing() const;
        void forget(int by) { for (auto &l : life_) l[by] = 0; }
        void startAndEnd(uint64_t now);
        void tellRow(int car, uint64_t now, int to = -1);
        void gone(int car, uint64_t now);
        void lives(int car, Vec at, float heading);
        void bots(uint64_t now);
        void hostChanged(uint64_t now);
        void world(uint64_t now, int to);
        void showPickups();
        void showRelics(uint64_t now);
        void place(int car, uint64_t now);           // asks the host when it is time
        void sendCar(int car, uint64_t now);

        Session &session_;
        Game &game_;
        const MapData map_;
        const int self_;
        const uint32_t seed_;
        const uint8_t botCars_;
        const bool late_;
        const Ghost::Way way_;
        Pickups pickups_;
        Relics relics_;
        Starts starts_;
        std::vector<int> players_;
        uint8_t bots_ = 0;
        uint32_t term_ = 0;
        int host_ = -1;
        std::array<Car, kCars> cars_;
        Scores scores_;
        std::array<std::array<float, kCars>, kCars> life_{}; // [car][by]: damage since he came back
        std::array<float, kCars> had_{};             // his health just before a hit
        std::deque<Reward> rewards_;
        std::deque<Fall> falls_;
        std::array<uint64_t, kCars> rowTold_{};
        uint8_t rowNew_ = 0;                         // bit: to be told
        bool held_ = true, started_ = false, holding_ = false;
        uint32_t goAt_ = 0;
        uint64_t begun_ = 0;
        uint8_t loaded_ = 0;
        std::optional<Over> over_;
        std::vector<int> shown_;                     // what the game was told of each pickup: its kind, -1 hidden, -2 nothing yet
        std::vector<uint64_t> askedPickup_;
        std::array<uint64_t, kRelics> askedRelic_{};
        std::vector<char> broken_;
    };
}
