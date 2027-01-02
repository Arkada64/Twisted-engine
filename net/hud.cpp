#include "hud.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace
    {
        // The places, sizes, colours and words are TMB Online's (its Hud::Update, 0x147C00 to 0x148F80, and the picture of who waits to come
        // back, 0x18C7D0 to 0x18D250 of SCUS_971.96): its picture has 640 x 224, ours 640 x 480.
        constexpr uint32_t kWhite = 0xE8E0D0FF, kGrey = 0xDCDCDCFF, kRed = 0xA03636FF, kGold = 0xF0C040FF, kGreen = 0x8CA000FF, kWarn = 0xB02018FF, kBack = 0x00000070;
        constexpr float kLine = 480.0f / 224, kBig = 4.0f / 3, kHead = 7.0f / 6; // one of its lines; its two larger letters
        constexpr float kChar = 169.0f / 16;         // a character at size 1, as the HUD's messages have it
        constexpr float kLeft = 24, kRight = 616, kChatSize = 0.75f, kChatLine = 14;

        // Hud::GetIdColor: every car has its own.
        uint32_t colorOf(uint16_t kind)
        {
            constexpr uint32_t k[] = {0xFFFFFF, 0x315B01, 0xDDBF28, 0x3442FF, 0x5FAABA, 0x84471B, 0xD08FCD, 0xCCB9E1, 0x7A643D, 0x753DB4, 0xA41F26, 0x4E4499, 0x7FA15C, 0x4BE947, 0x865C00, 0xFF6000};
            uint32_t c = k[kind >> 5 < 16 ? kind >> 5 : 0], most = std::max({c >> 16, c >> 8 & 0xFF, c & 0xFF});
            if (most < 0xC0) c = (c >> 16) * 0xC0 / most << 16 | (c >> 8 & 0xFF) * 0xC0 / most << 8 | (c & 0xFF) * 0xC0 / most; // the dark ones cannot be read
            return c << 8 | 0xFF;
        }
        const char *carName(uint16_t kind)
        {
            static const char *const k[] = {"BOT", "ROADKILL", "YELLOW-J", "OUTLAW", "SPECTRE", "CRAZY 8", "S-TOOTH", "BRIMSTONE", "JUNK-DOG", "SHADOW", "MR.GRIMM", "AXEL", "WARTHOG", "DARKSIDE", "M-SLAUGHT", "MINION"};
            return k[kind >> 5 < 16 ? kind >> 5 : 0];
        }
        std::string nameOf(const Room &room, int car)
        {
            for (const Member &m : room.lobby().match.members) if (m.slot == car) return m.name;
            const Match *const m = const_cast<Room &>(room).match();
            return m ? carName(m->kind(car)) : "BOT"; // a bot is called like its car
        }
        // %6d and the like.
        std::string pad(std::string s, size_t n) { return s.size() < n ? std::string(n - s.size(), ' ') + s : s; }
        std::string num(long long v, size_t n) { return pad(std::to_string(v), n); }
        // Which numbers stand beside the points: kills, deaths and suicides; kills, damage done and taken; kills, suicides and damage.
        enum class Show { Deaths, Damage, Carnage };
        Show shown(Scoring s) { return s == Scoring::Kills || s == Scoring::NetKills ? Show::Deaths : s == Scoring::Carnage ? Show::Carnage : Show::Damage; }
        int worth(const Match &m, int car) { const Score s = m.score(car); return m.rules().scoring == Scoring::Kills ? s.kills - s.suicides : s.points; }
        const char *scoringName(Scoring s) { switch (s) { case Scoring::Kills: return "KILLS"; case Scoring::NetKills: return "NET KILLS"; case Scoring::Damage: return "DAMAGE"; case Scoring::NetDamage: return "NETDAMAGE"; case Scoring::Carnage: return "CARNAGE"; default: return "DOGEATDOG"; } }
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
    }

    void Hud::reset() { menu_ = false, line_ = 0, reward_.reset(), rewardAt_ = 0; }

    std::vector<Hud::Choice> Hud::choices() const
    {
        return {{Choice::Back, "BACK TO THE MATCH"}, {Choice::Leave, "LEAVE"}}; // nobody ends the match for the others
    }

    void Hud::press(Room &, Press p)
    {
        if (!menu_) return;
        const auto all = choices();
        const int n = static_cast<int>(all.size());
        line_ = std::clamp(line_, 0, n - 1);
        if (p == Press::Up) line_ = (line_ + n - 1) % n;
        else if (p == Press::Down) line_ = (line_ + 1) % n;
        else if (p == Press::Back) menu_ = false;
        else if (p == Press::Ok)
        {
            menu_ = false;
            if (all[line_].what == Choice::Leave) { if (leave) leave(); }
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

    void Hud::limits(Room &room, std::vector<Text> &out, uint64_t now) const
    {
        const Match &m = *room.match();
        const ScoreRules &rules = m.rules();
        const Score self = m.score(room.lobby().match.slot);
        std::vector<std::pair<uint32_t, std::string>> l{{kRed, "D.MATCH"}, {kGreen, scoringName(rules.scoring)}};
        if (rules.time) { const uint32_t t = (rules.time - std::min(m.elapsed(now), rules.time)) / 1000; l.push_back({kGreen, " T:" + num(t / 60, 3) + ":" + (t % 60 < 10 ? "0" : "") + std::to_string(t % 60)}); }
        if (rules.points) l.push_back({kGreen, "SL:" + num(rules.points, 6)});
        if (rules.kills) l.push_back({kGreen, " K:   " + num(std::max(0, rules.kills - self.kills), 3)});
        out.push_back({529, 12 * kLine, 1, kBack, 0, "", 1, 111, (6 * static_cast<float>(l.size()) + 5) * kLine});
        for (size_t i = 0; i < l.size(); ++i) out.push_back({535, (15 + 6 * static_cast<float>(i)) * kLine, 1, l[i].first, 0, l[i].second, 1});
    }

    void Hud::own(Room &room, std::vector<Text> &out) const
    {
        const Match &m = *room.match();
        const int self = room.lobby().match.slot;
        const auto best = m.ranking();
        const auto at = std::find(best.begin(), best.end(), self);
        if (at == best.end()) return;
        // The lead over the next one, or what is missing to the first.
        const int place = static_cast<int>(at - best.begin()), other = place ? best[0] : best.size() > 1 ? best[1] : self, apart = std::abs(worth(m, self) - worth(m, other));
        const Score s = m.score(self);
        std::vector<std::string> l{"Ldr:" + pad(cut(nameOf(room, best[0]), 6), 6), "Rnk:" + pad(std::to_string(place + 1) + (apart > 999 ? "/>999" : (place ? "/-" : "/+") + std::to_string(apart)), 6), "Pts:" + num(worth(m, self), 6), "Kls:" + num(s.kills, 6)};
        const auto deaths = [&] { l.push_back("Dts:" + num(s.deaths, 6)); };
        const auto suicides = [&] { l.push_back("Sui:" + num(s.suicides, 6)); };
        const auto damage = [&](const char *what, float v) { l.push_back(what + num(std::lround(v), 6)); };
        switch (shown(m.rules().scoring))
        {
        case Show::Deaths: deaths(), suicides(); break;
        case Show::Damage: damage("DmD:", s.damage), damage("DmR:", s.taken); break;
        case Show::Carnage: suicides(), damage("Dam:", s.damage); break;
        }
        out.push_back({406, 177 * kLine, 1, kBack, 0, "", 1, 120, 42 * kLine});
        for (size_t i = 0; i < l.size(); ++i) out.push_back({412, (180 + 6 * static_cast<float>(i)) * kLine, 1, colorOf(m.kind(self)), 0, l[i], 1});
    }

    // H: the host, *: we, X: wrecked.
    void Hud::everybody(Room &room, std::vector<Text> &out) const
    {
        const Match &m = *room.match();
        const int self = room.lobby().match.slot, host = room.lobby().match.host;
        const auto best = m.ranking();
        const Show show = shown(m.rules().scoring);
        float y = 210 - 6 * static_cast<float>(best.size());
        out.push_back({8, (y - 3) * kLine, 1, kBack, 0, "", -1, 392, (6 * static_cast<float>(best.size()) + 11) * kLine});
        const auto put = [&](float x, uint32_t color, const std::string &s) { out.push_back({x, y * kLine, 1, color, 0, s, -1}); };
        put(24, kGrey, "PLAYER"), put(360, kGrey, "PTS");
        if (show == Show::Deaths) put(223, kGrey, "K"), put(272, kGrey, "D"), put(321, kGrey, "S");
        else if (show == Show::Damage) put(227, kGrey, "DD"), put(296, kGrey, "DR");
        else put(205, kGrey, "K"), put(239, kGrey, "S"), put(295, kGrey, "DD");
        for (const int car : best)
        {
            y += 6;
            const Score s = m.score(car);
            const uint32_t c = colorOf(m.kind(car));
            if (const char *mark = car == host ? "H" : car == self ? "*" : m.dead(car) ? "X" : nullptr) put(14, m.dead(car) ? kRed : kGreen, mark);
            put(24, c, cut(nameOf(room, car), 15));
            if (show == Show::Deaths) put(203, c, num(s.kills, 3)), put(252, c, num(s.deaths, 3)), put(301, c, num(s.suicides, 3));
            else if (show == Show::Damage) put(185, c, num(std::lround(s.damage), 6)), put(254, c, num(std::lround(s.taken), 6));
            else put(185, c, num(s.kills, 3)), put(219, c, num(s.suicides, 3)), put(253, c, num(std::lround(s.damage), 6));
            put(319, c, num(worth(m, car), 7));
        }
    }

    // The large one of who waits: before the start, until he comes back, at the end.
    void Hud::table(Room &room, std::vector<Text> &out) const
    {
        const Match &m = *room.match();
        const int self = room.lobby().match.slot, host = room.lobby().match.host;
        const auto best = m.ranking();
        const Show show = shown(m.rules().scoring);
        out.push_back({12, 32 * kLine, 1, kBack, 0, "", 0, 618, (24 + 10 * static_cast<float>(best.size())) * kLine});
        const auto head = [&](float x, float y, const char *s) { out.push_back({x, y * kLine, kHead, kGrey, 0, s}); };
        head(35, 45, "PLAYER"), head(525, 45, "POINTS"), head(210, 45, "KILLS");
        if (show == Show::Deaths) head(291, 45, "DEATHS"), head(389, 45, "SUICIDES");
        else if (show == Show::Damage) head(291, 35, "DAMAGE"), head(291, 45, " DONE"), head(389, 35, " DAMAGE"), head(389, 45, "RECEIVED");
        else head(291, 45, "SUICIDES"), head(415, 35, "DAMAGE"), head(415, 45, " DONE");
        float y = 55;
        for (const int car : best)
        {
            const Score s = m.score(car);
            const uint32_t c = colorOf(m.kind(car));
            const auto put = [&](float x, const std::string &t, uint32_t color) { out.push_back({x, y * kLine, 1, color, 0, t}); };
            if (const char *mark = car == host ? "H" : car == self ? "*" : m.dead(car) ? "X" : nullptr) put(22, mark, m.dead(car) ? kRed : kGreen);
            put(35, cut(nameOf(room, car), 17), c), put(230, num(s.kills, 3), c);
            if (show == Show::Deaths) put(318, num(s.deaths, 3), c), put(433, num(s.suicides, 3), c);
            else if (show == Show::Damage) put(304, num(std::lround(s.damage), 6), c), put(416, num(std::lround(s.taken), 6), c);
            else put(334, num(s.suicides, 3), c), put(426, num(std::lround(s.damage), 6), c);
            put(531, num(worth(m, car), 7), c);
            y += 10;
        }
    }

    std::vector<Hud::Text> Hud::draw(Room &room, uint64_t now)
    {
        std::vector<Text> out;
        Match *const match = room.match();
        if (!match) return out;
        const Match &m = *match;
        const int self = room.lobby().match.slot;
        const bool over = m.over().has_value(), dead = m.dead(self);

        while (const auto f = match->fell())
            if (tell) tell(cut(nameOf(room, f->car), 16) + (f->by < 0 || f->by == f->car ? " COMMITTED SUICIDE" : " KILLED BY " + cut(nameOf(room, f->by), 16)));

        const auto title = [&](uint32_t color, const std::string &s) { out.push_back({320, 20 * kLine, kBig, color, 1, s}); };
        if (over)
        {
            const Over &o = *m.over();
            title(kWarn, o.why == Over::Kills ? "GAME OVER: KILL LIMIT REACHED" : o.why == Over::Points ? "GAME OVER: SCORE LIMIT REACHED" : o.why == Over::Time ? "GAME OVER: TIME EXPIRED" : "GAME OVER");
            const int w = o.winner;
            out.push_back({320, 170 * kLine, 1.8f, kGold, 1, w < 0 ? "DRAW" : w == self ? "YOU WIN" : cut(nameOf(room, w), 16) + " WINS"});
        }
        else if (m.held())
        {
            title(kWarn, "WAITING FOR GAME TO START");
            std::string who;
            for (const int c : m.waiting()) who += (who.empty() ? "" : ", ") + cut(nameOf(room, c), 16);
            if (!who.empty()) out.push_back({320, 170 * kLine, 1, kGrey, 1, cut("WAITING FOR " + who, 58)});
        }
        else if (dead) title(kWarn, "PREPARING TO RE-ENTER GAME ...");
        if (over || m.held() || dead || menu_) table(room, out);
        else
        {
            if (limits_) limits(room, out, now);
            if (stats_ == 1) own(room, out);
            else if (stats_ == 2) everybody(room, out);
        }

        if (!reward_ || now > rewardAt_ + 1800) { reward_ = match->reward(); rewardAt_ = now; }
        if (reward_ && !over)
        {
            out.push_back({320, 62, 1.2f, kGold, 1, std::string(gradeName(reward_->grade)) + "  +" + std::to_string(reward_->points)});
            if (reward_->victim >= 0) out.push_back({320, 82, 0.8f, kGrey, 1, cut(nameOf(room, reward_->victim), 16)});
        }

        if (menu_)
        {
            const auto all = choices();
            float y = 330;
            for (size_t k = 0; k < all.size(); ++k, y += 26) out.push_back({320, y, 1.3f, static_cast<int>(k) == std::min(line_, static_cast<int>(all.size()) - 1) ? kGold : kGrey, 1, all[k].text});
        }

        // The newest at the bottom, above the line being written.
        const Chat &chat = room.chat();
        const size_t wide = static_cast<size_t>((kRight - kLeft) / (kChar * kChatSize));
        std::vector<Text> lines;
        for (const Chat::Line &l : chat.lines(6, false, now))
            for (const std::string &s : wrap(l.news ? l.text : cut(l.name, 16) + ": " + l.text, wide)) lines.push_back({kLeft, 0, kChatSize, l.news ? kGrey : l.slot == self ? kGold : kWhite, 0, s});
        if (chat.isOpen())
        {
            const auto own = wrap("SAY: " + chat.text() + "_", wide);
            for (size_t k = own.size() > 2 ? own.size() - 2 : 0; k < own.size(); ++k) lines.push_back({kLeft, 0, kChatSize, kGold, 0, own[k]});
        }
        const bool tabled = over || m.held() || dead || menu_; // below the table, which may have eight rows, and above the menu
        const size_t most = menu_ ? 2 : 9;
        if (lines.size() > most) lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(most));
        float y = (tabled && !menu_ ? 420.0f : 326.0f) - kChatLine * static_cast<float>(lines.size());
        for (Text &t : lines) t.y = y, y += kChatLine, out.push_back(std::move(t));
        return out;
    }
}
