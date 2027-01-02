// The only file of net/ that knows the game: Game (match.h) on top of runtime/tmb_net_hooks.h. Everything on the game's thread.
// Numbers from other PCs have been checked before they come here (wire.cpp, match.cpp); what indexes the game's tables is bounded once more.
#pragma once
#include "hud.h"
#include "tmb_multiplayer.h"

namespace tw::net
{
    Press press(tmb::multiplayer::Button b);

    class Bridge : public Game
    {
    public:
        // Hands the game's questions and steps to the room, from the start of a match to its end (the game forgets them then). One room
        // at a time; detach() before the room is destroyed.
        void attach(Room &room, Hud &hud);
        void detach();
        static bool complete();                      // does the game have all it needs (TMB_NET_HOOKS 2)? If not, start() says no

        void tamed(bool on) override;
        void traffic(bool on) override;
        bool start(const std::array<Car, kCars> &cars, int mine, const std::string &map, const std::string &mode) override;
        void end() override;
        void hold(bool on) override;
        void add(int car, uint16_t kind, Owner owner) override;
        void remove(int car) override;
        void owner(int car, Owner owner) override;
        CarState read(int car) override;
        Vec place(int car) override;
        float heading(int car) override;
        void show(int car, const CarState &s) override;
        void steer(int car, float heading, float speed) override;
        void move(int car, Vec to, float turnBy) override;
        void jump(int car, Vec to, float heading) override;
        void fresh(int car, Vec to, float heading) override;
        void blowUp(int car) override;
        void hurt(int car, int by, float damage) override;
        void heal(int car, float amount) override;
        void fire(int car, const Shot &s, bool volley) override;
        void change(int car, const ShotChange &c) override;
        void pickup(int pickup, bool there, int kind) override;
        void give(int car, int kind) override;
        void relic(int car, int relic) override;
        void relicAt(int relic, int state, Vec at, float part) override;
        void breakObject(int object) override;

    private:
        void listen();
        void want();                                 // tells the game whose buttons and keys are ours now
        Room *room_ = nullptr;
        Hud *hud_ = nullptr;
        Hud::Want wanted_;
        std::array<bool, kCars> special_{};          // another one's special, as started here
    };
}
