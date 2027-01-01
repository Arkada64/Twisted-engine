// What the game's program calls: net::Plug plug(settings) after the game is set up and before its window runs, and it lives until the
// window is closed. It sets the ONLINE and LAN pages (runtime/tmb_multiplayer.h); nothing is opened or sent before one of them is chosen.
#pragma once
#include "online.h"

namespace tw::net
{
    class Plug
    {
    public:
        explicit Plug(Online::Settings settings);
        ~Plug();
        Plug(const Plug &) = delete;
        Plug &operator=(const Plug &) = delete;

    private:
        struct Parts;
        std::unique_ptr<Parts> p_;
    };
}
