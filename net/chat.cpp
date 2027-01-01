#include "chat.h"

namespace tw::net
{
    bool Chat::Speed::fast(uint64_t now)
    {
        if (at[next] && now < at[next] + 5000) return true;
        at[next] = now ? now : 1, next = (next + 1) % at.size();
        return false;
    }
    void Chat::add(Line l) { lines_.push_back(std::move(l)); if (lines_.size() > 100) lines_.pop_front(); }
    void Chat::news(const std::string &text, uint64_t now) { add({true, -1, "", text, now}); }
    void Chat::clear() { *this = Chat(); }

    void Chat::follow(const std::vector<Member> &members, int self, int host, uint64_t alone, uint64_t now)
    {
        self_ = self;
        std::map<int, std::string> in;
        for (const Member &m : members) if (!m.name.empty()) in[m.slot] = m.name;
        if (in.empty()) return;
        for (const auto &[slot, name] : names_)
            if (const auto i = in.find(slot); i == in.end() || i->second != name) { if (!lost_.erase(slot)) news(name + " left the game", now); muted_[slot] = false, speed_[slot] = {}; }
        for (const auto &[slot, name] : in)
            if (const auto i = names_.find(slot); started_ && slot != self && (i == names_.end() || i->second != name)) news(name + " joined the game", now);
        const auto of = [&](int slot) { const auto i = in.find(slot); return i != in.end() ? i->second : names_.count(slot) ? names_[slot] : std::string(); };
        if (host >= 0 && host_ >= 0 && host != host_)
        {
            // The match notices a lost host long before the lobby does. Said once, whichever comes first.
            if (in.count(host_) && names_.count(host_) && host_ != self) news(of(host_) + " left the game", now), lost_.insert(host_);
            news("Host migrating: " + (host == self ? "you are the new host" : of(host) + " is the new host"), now);
        }
        host_ = host;
        names_ = std::move(in), started_ = true;
        if (alone > 3000 && !alone_) alone_ = true, news("Connection lost, trying to come back", now);
        else if (!alone && alone_) alone_ = false, news("Connection is back", now);
    }

    void Chat::heard(int slot, const Say &s, uint64_t now)
    {
        const auto n = names_.find(slot);
        if (n == names_.end() || slot == self_ || muted(slot) || speed_[slot].fast(now)) return;
        if (lost_.erase(slot)) news(n->second + " is back", now);
        add({false, slot, n->second, s.text, now});
    }

    bool Chat::key(char32_t c, uint64_t now)
    {
        if (!open_) return false;
        if (c == 27) open(false);
        else if (c == 8)
        {
            while (!text_.empty() && (static_cast<uint8_t>(text_.back()) & 0xC0) == 0x80) text_.pop_back();
            if (!text_.empty()) text_.pop_back();
        }
        else if (c == 13)
        {
            while (!text_.empty() && text_.back() == ' ') text_.pop_back();
            if (text_.empty()) return false;             // enter without a text is an ordinary enter
            if (own_.fast(now)) { news("Not so fast", now); return true; }
            out_.push_back({text_});
            const auto n = names_.find(self_);
            add({false, self_, n == names_.end() ? "" : n->second, text_, now});
            text_.clear();
        }
        else
        {
            std::string more = text_;
            if (c < 0x80) more += static_cast<char>(c);
            else if (c < 0x800) more += static_cast<char>(0xC0 | c >> 6), more += static_cast<char>(0x80 | (c & 63));
            else if (c < 0x10000) more += static_cast<char>(0xE0 | c >> 12), more += static_cast<char>(0x80 | (c >> 6 & 63)), more += static_cast<char>(0x80 | (c & 63));
            else if (c < 0x110000) more += static_cast<char>(0xF0 | c >> 18), more += static_cast<char>(0x80 | (c >> 12 & 63)), more += static_cast<char>(0x80 | (c >> 6 & 63)), more += static_cast<char>(0x80 | (c & 63));
            if (!(text_.empty() && c == ' ') && sayable(more)) text_ = more;
        }
        return true;
    }
    std::vector<Say> Chat::out() { std::vector<Say> r; r.swap(out_); return r; }

    std::vector<Chat::Line> Chat::lines(size_t most, bool all, uint64_t now) const
    {
        std::vector<Line> r;
        for (auto i = lines_.rbegin(); i != lines_.rend() && r.size() < most; ++i) if (all || open_ || now < i->at + 8000) r.insert(r.begin(), *i);
        return r;
    }
}
