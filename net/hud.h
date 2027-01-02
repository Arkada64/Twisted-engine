// What is written on the picture during a match, and its little menu: who we wait for, the clock and the lead, points just won, chat, the
// table, the result, leaving. No drawing: texts with a place, in a picture of 640 x 480. On the game's thread.
#pragma once
#include "pages.h"
#include "room.h"

namespace tw::net
{
    class Hud
    {
    public:
        // color RRGGBBAA; align 0 left, 1 middle, 2 right; side: in a wide picture it stands at its left edge (-1), its right edge (1) or in
        // the middle. Without text and with w and h: a box behind the words that follow.
        struct Text { float x = 0, y = 0, size = 1; uint32_t color = 0xFFFFFFFF; int align = 0; std::string text; int side = 0; float w = 0, h = 0; };
        struct Want { bool pad = false, keyboard = false; bool operator==(const Want &) const = default; };

        std::function<void()> leave;                 // out of the match
        std::function<void(const std::string &)> tell; // the game's own message line: who was wrecked by whom
        // As TMB Online: its buttons change what stands on the picture. stats 0: nothing, 1: our own numbers, 2: everybody's; limits: the
        // mode and what is left of the time and the limits.
        void panels(int stats, bool limits) { stats_ = stats, limits_ = limits; }
        void reset();                                // a match begins
        std::vector<Text> draw(Room &room, uint64_t now);
        // The game hands on: START, buttons and characters while wanted() says so; otherwise only T and enter come, as type('t') and type(13).
        void menu() { menu_ = !menu_, line_ = 0; }
        void press(Room &room, Press p);
        void type(Room &room, char32_t c, uint64_t now);
        Want wanted(Room &room) const { return {menu_, menu_ || room.chat().isOpen()}; }
        bool menuOpen() const { return menu_; }

    private:
        struct Choice { enum What { Back, Leave } what; const char *text; };
        std::vector<Choice> choices() const;
        void limits(Room &room, std::vector<Text> &out, uint64_t now) const;
        void own(Room &room, std::vector<Text> &out) const;
        void everybody(Room &room, std::vector<Text> &out) const;
        void table(Room &room, std::vector<Text> &out) const;
        bool menu_ = false;
        int line_ = 0, stats_ = 1;
        bool limits_ = true;
        std::optional<Match::Reward> reward_;
        uint64_t rewardAt_ = 0;
    };
}
