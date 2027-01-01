#include "hud.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace
    {
        constexpr uint32_t kWhite = 0xE8E0D0FF, kGrey = 0x9A9082FF, kRed = 0xD84030FF, kGold = 0xF0C040FF, kGreen = 0x70C060FF;
        constexpr float kChar = 169.0f / 16;         // a character at size 1, as the HUD's messages have it
        constexpr float kLeft = 24, kRight = 616, kChatSize = 0.75f, kChatLine = 14;

        std::string nameOf(const Room &room, int car)
        {
            for (const Member &m : room.lobby().match.members) if (m.slot == car) return m.name;
            return "BOT";
        }
        std::string clock(uint32_t ms) { const uint32_t s = ms / 1000; std::string r = std::to_string(s / 60) + ":"; return r + (s % 60 < 10 ? "0" : "") + std::to_string(s % 60); }
        std::string cut(const std::string &s, size_t n) { return s.size() > n ? s.substr(0, n) : s; }
        // Into lines at blanks; a word too long is cut.
        std::vector<std::string> wrap(std::string s, size_t n)
        {
            std::vector<std::string> r;
            while (s.size() > n) { size_t at = s.rfind(' ', n); if (at == std::string::npos || at < n / 2) at = n; r.push_back(s.substr(0, at)); s.erase(0, at + (at < s.size() && s[at] == ' ')); }
            r.push_back(s);
            return r;
        }
        const char *unit(Scoring s) { return s == Scoring::Kills || s == Scoring::NetKills ? "KILLS" : "POINTS"; }
    }

    void Hud::reset() { menu_ = false, line_ = 0, reward_.reset(), rewardAt_ = 0; }

    std::vector<Hud::Choice> Hud::choices(const Room &room) const
    {
        std::vector<Choice> r{{Choice::Back, "BACK TO THE MATCH"}, {Choice::Leave, "LEAVE"}};
        if (room.lobby().match.isHost()) r.push_back({Choice::End, "END THE MATCH FOR ALL"});
        return r;
    }

    void Hud::press(Room &room, Press p)
    {
        if (!menu_) return;
        const auto all = choices(room);
        const int n = static_cast<int>(all.size());
        line_ = std::clamp(line_, 0, n - 1);
        if (p == Press::Up) line_ = (line_ + n - 1) % n;
        else if (p == Press::Down) line_ = (line_ + 1) % n;
        else if (p == Press::Back) menu_ = false;
        else if (p == Press::Ok)
        {
            menu_ = false;
            if (all[line_].what == Choice::Leave) { if (leave) leave(); }
            else if (all[line_].what == Choice::End) room.stopMatch();
        }
    }
    void Hud::type(Room &room, char32_t c, uint64_t now)
    {
        Chat &chat = room.chat();
        if (menu_) { if (c == 13) press(room, Press::Ok); else if (c == 27) press(room, Press::Back); return; }
        if (!chat.isOpen()) { if (c == 't' || c == 13) chat.open(true); return; }
        chat.key(c, now);
        if (c == 13) chat.open(false);
    }

    void Hud::table(Room &room, std::vector<Text> &out, float y) const
    {
        const Match &m = *room.match();
        const ScoreRules &rules = m.rules();
        const bool points = rules.scoring != Scoring::Kills;
        const int self = room.lobby().match.slot;
        const auto line = [&](uint32_t color, const std::string &name, const std::string &a, const std::string &b, const std::string &c)
        {
            out.push_back({120, y, 1, color, 0, name}), out.push_back({380, y, 1, color, 2, a}), out.push_back({450, y, 1, color, 2, b});
            if (points) out.push_back({530, y, 1, color, 2, c});
            y += 18;
        };
        line(kGrey, "", "KILLS", "DIED", "SCORE");
        for (const int car : m.ranking())
        {
            const Score s = m.score(car);
            line(car == self ? kGold : kWhite, cut(nameOf(room, car), 16), std::to_string(s.kills), std::to_string(s.deaths), std::to_string(s.points));
        }
    }

    std::vector<Hud::Text> Hud::draw(Room &room, uint64_t now)
    {
        std::vector<Text> out;
        Match *const match = room.match();
        if (!match) return out;
        const Match &m = *match;
        const int self = room.lobby().match.slot;
        const bool over = m.over().has_value();

        if (over)
        {
            const int w = m.over()->winner;
            out.push_back({320, 90, 1.8f, kGold, 1, w < 0 ? "DRAW" : w == self ? "YOU WIN" : cut(nameOf(room, w), 16) + " WINS"});
            table(room, out, 135);
        }
        else if (m.held())
        {
            out.push_back({320, 130, 1.3f, kWhite, 1, "WAITING FOR PLAYERS"});
            float y = 165;
            for (const int c : m.waiting()) out.push_back({320, y, 1, kGrey, 1, cut(nameOf(room, c), 16)}), y += 18;
        }
        else
        {
            const ScoreRules &rules = m.rules();
            const uint32_t gone = m.elapsed(now);
            out.push_back({320, 12, 1, rules.time && rules.time - std::min(gone, rules.time) < 30000 ? kRed : kWhite, 1, clock(rules.time ? rules.time - std::min(gone, rules.time) : gone)});
            const auto best = m.ranking();
            const auto worth = [&](int c) { const Score s = m.score(c); return rules.scoring == Scoring::Kills ? s.kills - s.suicides : s.points; };
            if (!best.empty())
            {
                const auto i = std::find(best.begin(), best.end(), self);
                const int lead = best[0] == self && best.size() > 1 ? best[1] : best[0];
                out.push_back({320, 28, 0.8f, kGrey, 1, (i == best.end() ? "" : "YOU " + std::to_string(worth(self)) + "   ") + cut(nameOf(room, lead), 16) + " " + std::to_string(worth(lead)) + "   " + unit(rules.scoring)});
            }
            if (menu_ || m.dead(self)) table(room, out, 215);
        }

        if (!reward_ || now > rewardAt_ + 1800) { reward_ = match->reward(); rewardAt_ = now; }
        if (reward_ && !over)
        {
            out.push_back({320, 62, 1.2f, kGold, 1, std::string(gradeName(reward_->grade)) + "  +" + std::to_string(reward_->points)});
            if (reward_->victim >= 0) out.push_back({320, 82, 0.8f, kGrey, 1, cut(nameOf(room, reward_->victim), 16)});
        }

        if (menu_)
        {
            const auto all = choices(room);
            float y = over ? 360.0f : 110.0f;
            for (size_t k = 0; k < all.size(); ++k, y += 26) out.push_back({320, y, 1.3f, static_cast<int>(k) == std::min(line_, static_cast<int>(all.size()) - 1) ? kGold : kGrey, 1, all[k].text});
        }

        // The newest at the bottom, above the line being written.
        const Chat &chat = room.chat();
        const size_t wide = static_cast<size_t>((kRight - kLeft) / (kChar * kChatSize));
        std::vector<Text> lines;
        for (const Chat::Line &l : chat.lines(6, false, now))
            for (const std::string &s : wrap(l.news ? l.text : cut(l.name, 16) + ": " + l.text, wide)) lines.push_back({kLeft, 0, kChatSize, l.news ? kGrey : l.slot == self ? kGreen : kWhite, 0, s});
        if (chat.isOpen())
        {
            const auto own = wrap("SAY: " + chat.text() + "_", wide);
            for (size_t k = own.size() > 2 ? own.size() - 2 : 0; k < own.size(); ++k) lines.push_back({kLeft, 0, kChatSize, kGold, 0, own[k]});
        }
        if (lines.size() > 9) lines.erase(lines.begin(), lines.end() - 9);
        float y = 400 - kChatLine * static_cast<float>(lines.size());
        for (Text &t : lines) t.y = y, y += kChatLine, out.push_back(std::move(t));
        return out;
    }
}
