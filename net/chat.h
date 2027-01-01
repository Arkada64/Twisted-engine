// The chat of a match, in its lobby and while it runs, with the game's own news (who came, who left, a new host). No drawing:
// the game shows lines() and hands keys in. Texts travel as Say events of the session, straight between the players; our server
// never sees them. A name is never taken from a message: it belongs to the slot, so nobody speaks as another one or as the game.
#pragma once
#include "lobby.h"
#include "session.h"

#include <set>

namespace tw::net
{
    class Chat
    {
    public:
        struct Line { bool news = false; int slot = -1; std::string name, text; uint64_t at = 0; }; // news: the game says it; draw it in another colour

        // Every frame. `members`: the lobby's; `host`, `alone`: the session's (host -1: no session yet).
        void follow(const std::vector<Member> &members, int self, int host, uint64_t alone, uint64_t now);
        void heard(int slot, const Say &s, uint64_t now);
        void clear();                                    // another match

        // The line being written. In the lobby it can always be open. key() is true when the key was for the chat: the game must
        // not use it too. Enter (13) sends, escape (27) closes, 8 deletes. Controllers go on driving.
        void open(bool on) { open_ = on; if (!on) text_.clear(); }
        bool isOpen() const { return open_; }
        const std::string &text() const { return text_; }
        bool key(char32_t c, uint64_t now);
        std::vector<Say> out();                          // to everybody with Session::event

        void mute(int slot, bool on) { if (slot >= 0 && slot < kCars) muted_[slot] = on; }
        bool muted(int slot) const { return slot >= 0 && slot < kCars && muted_[slot]; }
        // The newest lines, oldest first. While the match runs and nobody writes: only those of the last 8 s.
        std::vector<Line> lines(size_t most, bool all, uint64_t now) const;

    private:
        struct Speed { std::array<uint64_t, 5> at{}; size_t next = 0; bool fast(uint64_t now); }; // five lines in five seconds
        void news(const std::string &text, uint64_t now);
        void add(Line l);
        std::deque<Line> lines_;
        std::map<int, std::string> names_;
        std::set<int> lost_;                             // said to have left already, when the host was replaced
        std::array<bool, kCars> muted_{};
        std::array<Speed, kCars> speed_{};
        Speed own_;
        std::vector<Say> out_;
        std::string text_;
        int self_ = -1, host_ = -1;
        bool open_ = false, started_ = false, alone_ = false;
    };
}
