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
        struct Text { float x = 0, y = 0, size = 1; uint32_t color = 0xFFFFFFFF; int align = 0; std::string text; }; // color RRGGBBAA; align 0 left, 1 middle, 2 right
        struct Want { bool pad = false, keyboard = false; bool operator==(const Want &) const = default; };

        std::function<void()> leave;                 // out of the match
        void reset();                                // a match begins
        std::vector<Text> draw(Room &room, uint64_t now);
        // The game hands on: START, buttons and characters while wanted() says so; otherwise only T and enter come, as type('t') and type(13).
        void menu() { menu_ = !menu_, line_ = 0; }
        void press(Room &room, Press p);
        void type(Room &room, char32_t c, uint64_t now);
        Want wanted(Room &room) const { return {menu_, menu_ || room.chat().isOpen()}; }
        bool menuOpen() const { return menu_; }

    private:
        struct Choice { enum What { Back, Leave, End } what; const char *text; };
        std::vector<Choice> choices(const Room &room) const;
        void table(Room &room, std::vector<Text> &out, float y) const;
        bool menu_ = false;
        int line_ = 0;
        std::optional<Match::Reward> reward_;
        uint64_t rewardAt_ = 0;
    };
}
