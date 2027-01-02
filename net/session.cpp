#include "session.h"

#include <algorithm>

namespace tw::net
{
    namespace
    {
        enum Type : uint8_t { kCar = 1, kEvents = 2, kAck = 3, kPing = 4, kPong = 5, kWatch = 6 };
        constexpr size_t kWindow = 512, kEarly = 256, kPacket = 1200, kQueue = 4096;
        constexpr uint64_t kSilent = 1000, kWatchEvery = 200, kWatchFresh = 700, kOutvoted = 3000, kHold = 3000;
        // The link's thread may have stamped a packet a moment after the game read its clock: that is no time at all, not 500 million years.
        uint64_t since(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }
        void put(std::vector<uint8_t> &b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
        uint64_t get(const uint8_t *b, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v |= static_cast<uint64_t>(b[i]) << (8 * i); return v; }
    }

    Session::Session(int self, Send send) : Session(self, std::move(send), Rates()) {}
    Session::Session(int self, Send send, Rates rates) : self_(self), send_(std::move(send)), rates_(rates) {}

    void Session::setHost(int slot, uint64_t now)
    {
        std::lock_guard lock(m_);
        newHost(slot, term_ + (slot == self_ || (term_ && slot != host_)), now);
    }
    void Session::setOrder(const std::vector<int> &slots) { std::lock_guard lock(m_); order_ = slots; }
    int Session::place(int slot) const { const auto i = std::find(order_.begin(), order_.end(), slot); return i == order_.end() ? 100 + slot : static_cast<int>(i - order_.begin()); }

    // Holding m_.
    void Session::newHost(int slot, uint32_t term, uint64_t now)
    {
        host_ = slot, term_ = term;
        samples_.clear();
        // The clock goes on as it is when the host changes: everybody has it already.
        if (slot == self_ && !clock_)
            offset_ = 1000 - static_cast<int64_t>(now), clock_ = true;
        pinged_ = 0;
        // What he already said as the host, a moment before we knew.
        if (const auto p = peers_.find(slot); p != peers_.end())
        {
            for (const auto &[at, e] : p->second.early2) if (since(now, at) < kHold) in_.push_back({slot, e}), ++counters_.events;
            p->second.early2.clear();
        }
    }

    // Holding m_. Is the host still there? Nobody decides that for himself: his own line may be the bad one.
    void Session::watch(uint64_t now)
    {
        const auto h = peers_.find(host_);
        if (host_ == self_ || (h != peers_.end() && (!h->second.heard || since(now, h->second.heard) <= kSilent))) return; // never heard: he still loads
        int hear = 0, others = 0;
        for (const auto &[slot, p] : peers_)
            if (slot != host_ && p.watched && since(now, p.watched) < kWatchFresh) ++others, hear += p.hears >> host_ & 1;
        if (h != peers_.end())
        {
            if (!others && peers_.size() > 1) return;       // we hear nobody at all: it is us
            if (hear && !(since(now, h->second.heard) > kOutvoted && hear * 2 < others + 1)) return;
        }
        int next = self_;
        for (const auto &[slot, p] : peers_)
            if (slot != host_ && p.heard && since(now, p.heard) <= kSilent && place(slot) < place(next)) next = slot;
        newHost(next, term_ + 1, now);
    }
    uint64_t Session::alone(uint64_t now) const
    {
        std::lock_guard lock(m_);
        uint64_t last = 0;
        for (const auto &[slot, p] : peers_) last = std::max(last, p.heard);
        return !last || since(now, last) <= kSilent ? 0 : now - last;
    }
    void Session::setPlayer(int slot, bool in, uint64_t now)
    {
        std::lock_guard lock(m_);
        if (slot < 0 || slot >= kCars || slot == self_) return;
        if (in) peers_.try_emplace(slot);
        else { peers_.erase(slot); if (slot == host_) watch(now); }
    }
    void Session::setBots(uint8_t cars) { std::lock_guard lock(m_); bots_ = cars; }

    bool Session::speaksFor(int slot, uint8_t car) const
    {
        const bool bot = bots_ >> car & 1;
        return bot ? slot == host_ : car == slot;
    }

    uint32_t Session::clock(uint64_t now) const { std::lock_guard lock(m_); return static_cast<uint32_t>(static_cast<int64_t>(now) + offset_); }
    bool Session::clockKnown() const { std::lock_guard lock(m_); return clock_; }
    Session::Counters Session::counters() const { std::lock_guard lock(m_); return counters_; }
    bool Session::lost(int slot) const { std::lock_guard lock(m_); const auto p = peers_.find(slot); return p != peers_.end() && p->second.lost; }

    void Session::car(uint8_t car, const CarState &s, uint64_t now, bool urgent)
    {
        std::vector<uint8_t> b;
        std::vector<int> to;
        {
            std::lock_guard lock(m_);
            if (car >= kCars || !speaksFor(self_, car) || (!urgent && since(now, sentCar_[car]) < rates_.car && sentCar_[car])) return;
            b = pack(car, s);
            if (b.empty()) return;
            sentCar_[car] = now;
            for (const auto &p : peers_) to.push_back(p.first);
        }
        b.insert(b.begin(), kCar);
        for (const int slot : to) send_(slot, b.data(), b.size());
    }

    bool Session::event(const CarEvent &e, uint64_t, int to)
    {
        const std::vector<uint8_t> b = pack(e);
        std::lock_guard lock(m_);
        if (b.empty() || !speaksFor(self_, e.car) || (fromHostOnly(e.event) && host_ != self_)) return false;
        if (to == self_) { in_.push_back({self_, e}); return true; } // the host asks himself
        for (auto &[slot, p] : peers_)
            if ((to < 0 || to == slot) && !p.lost)
            {
                if (p.out.size() >= kQueue) { p.lost = true, p.out.clear(); continue; }
                p.out.push_back({p.next++, b});
            }
        return true;
    }

    void Session::receive(int slot, const uint8_t *data, size_t size, uint64_t now)
    {
        std::vector<uint8_t> answer;
        {
            std::lock_guard lock(m_);
            const auto at = peers_.find(slot);
            if (at == peers_.end() || size < 1) return drop();
            Peer &p = at->second;
            const uint8_t type = data[0];
            ++data, --size;
            p.heard = now;
            if (type == kCar)
            {
                const auto c = unpackCar(data, size);
                if (!c || !speaksFor(slot, c->first)) return drop();
                // A time far from the clock would throw his car about; an older state is of no use any more.
                const int32_t ahead = static_cast<int32_t>(c->second.time - static_cast<uint32_t>(static_cast<int64_t>(now) + offset_));
                if (clock_ && (ahead > 2000 || ahead < -10000)) return drop();
                if (p.seen[c->first] && static_cast<int32_t>(c->second.time - p.time[c->first]) <= 0) return;
                p.seen[c->first] = true, p.time[c->first] = c->second.time;
                if (in_.size() < kQueue) in_.push_back({slot, *c}), ++counters_.cars;
            }
            else if (type == kEvents)
            {
                // number (4), then: length (2), message; each one number higher
                if (size < 4) return drop();
                uint32_t number = static_cast<uint32_t>(get(data, 4));
                data += 4, size -= 4;
                p.ack = true;
                while (size)
                {
                    if (size < 2) return drop();
                    const size_t n = get(data, 2);
                    data += 2, size -= 2;
                    if (n < 2 || n > size) return drop();
                    if (number == p.expected)
                    {
                        take(slot, data, n, now), ++p.expected;
                        for (auto e = p.early.find(p.expected); e != p.early.end(); e = p.early.find(p.expected))
                            take(slot, e->second.data(), e->second.size(), now), p.early.erase(e), ++p.expected;
                    }
                    else if (number - p.expected < kWindow && p.early.size() < kEarly)
                        p.early.try_emplace(number, data, data + n);
                    data += n, size -= n, ++number;
                }
            }
            else if (type == kAck)
            {
                if (size != 4) return drop();
                const uint32_t upTo = static_cast<uint32_t>(get(data, 4)); // the next one he waits for
                if (upTo - 1 >= p.next) return drop(); // more than we ever sent
                while (!p.out.empty() && static_cast<int32_t>(p.out.front().number - upTo) < 0) p.out.pop_front();
            }
            else if (type == kPing)
            {
                if (size != 8) return drop();
                if (host_ != self_ || !clock_) return;
                answer.push_back(kPong), answer.insert(answer.end(), data, data + 8);
                put(answer, static_cast<uint64_t>(static_cast<int64_t>(now) + offset_), 8);
            }
            else if (type == kPong)
            {
                if (size != 16 || slot != host_) return drop();
                const uint64_t sent = get(data, 8), his = get(data + 8, 8);
                if (sent > now || now - sent > 5000 || his > 0xFFFFFFFFull) return drop(); // a match clock of more than 49 days
                const uint64_t rtt = now - sent;
                samples_.push_back({rtt, static_cast<int64_t>(his + rtt / 2) - static_cast<int64_t>(now)});
                if (samples_.size() > 8) samples_.pop_front();
                // The quickest answer of the last eight tells the time best.
                offset_ = std::min_element(samples_.begin(), samples_.end(), [](const Sample &a, const Sample &b) { return a.rtt < b.rtt; })->offset;
                clock_ = true;
            }
            else if (type == kWatch)
            {
                // whom he hears (1), who he says is the host (1), since how many changes (4)
                if (size != 6 || data[1] >= kCars) return drop();
                const uint32_t term = static_cast<uint32_t>(get(data + 2, 4));
                p.hears = data[0], p.watched = now;
                const int host = data[1];
                const bool newer = term > term_ && (!term_ || term - term_ < 64), tie = term == term_ && term && host != host_ && place(host) < place(host_);
                if ((newer || tie) && (host == self_ || peers_.count(host))) newHost(host, term, now);
            }
            else return drop();
        }
        if (!answer.empty()) send_(slot, answer.data(), answer.size());
    }

    void Session::take(int slot, const uint8_t *data, size_t size, uint64_t now)
    {
        const auto e = unpackEvent(data, size);
        if (!e || (e->car != slot && !(bots_ >> e->car & 1))) return drop();
        // A new host may speak before we know that he is one. Kept for a moment; then it was nothing.
        if (slot != host_ && (fromHostOnly(e->event) || !speaksFor(slot, e->car)))
        {
            auto &held = peers_.at(slot).early2;
            std::erase_if(held, [&](const auto &x) { return since(now, x.first) >= kHold && (drop(), true); });
            if (held.size() < 256) held.emplace_back(now, *e); else drop();
            return;
        }
        if (!speaksFor(slot, e->car)) return drop();
        if (in_.size() < kQueue * 2) in_.push_back({slot, *e}), ++counters_.events;
    }

    std::vector<Session::Input> Session::poll(uint64_t now)
    {
        std::vector<std::pair<int, std::vector<uint8_t>>> packets;
        std::vector<Input> in;
        {
            std::lock_guard lock(m_);
            watch(now);
            in.swap(in_);
            if (term_ && (!watched_ || since(now, watched_) >= kWatchEvery))
            {
                watched_ = now;
                uint8_t hears = static_cast<uint8_t>(1 << self_);
                for (const auto &[slot, p] : peers_) if (p.heard && since(now, p.heard) <= kSilent) hears |= static_cast<uint8_t>(1 << slot);
                std::vector<uint8_t> b{kWatch, hears, static_cast<uint8_t>(host_)};
                put(b, term_, 4);
                for (const auto &[slot, p] : peers_) packets.emplace_back(slot, b);
            }
            for (auto &[slot, p] : peers_)
            {
                if (p.ack)
                {
                    std::vector<uint8_t> b{kAck};
                    put(b, p.expected, 4), packets.emplace_back(slot, std::move(b)), p.ack = false;
                }
                // Everything that is new or unconfirmed for too long, as many together as fit in a packet.
                std::vector<uint8_t> b;
                uint32_t follow = 0;
                size_t i = 0;
                for (auto &o : p.out)
                {
                    if (++i > kWindow / 2) break;
                    const uint64_t wait = std::min<uint64_t>(static_cast<uint64_t>(rates_.resend) << std::clamp(o.tries - 1, 0, 4), 1000);
                    if (o.tries && since(now, o.sent) < wait) continue;
                    if (o.tries > 30) { p.lost = true; break; } // nothing confirmed for half a minute
                    if (o.tries) ++counters_.resent;
                    if (!b.empty() && (o.number != follow || b.size() + 2 + o.data.size() > kPacket)) packets.emplace_back(slot, std::move(b)), b.clear();
                    if (b.empty()) b.push_back(kEvents), put(b, o.number, 4);
                    put(b, o.data.size(), 2), b.insert(b.end(), o.data.begin(), o.data.end());
                    follow = o.number + 1, o.sent = now, ++o.tries;
                }
                if (!b.empty()) packets.emplace_back(slot, std::move(b));
                if (p.lost) p.out.clear();
            }
            if (host_ != self_ && peers_.count(host_) && (!pinged_ || since(now, pinged_) > (samples_.size() < 8 ? 250u : 2000u)))
            {
                std::vector<uint8_t> b{kPing};
                put(b, now, 8), packets.emplace_back(host_, std::move(b)), pinged_ = now;
            }
        }
        for (const auto &[slot, b] : packets) send_(slot, b.data(), b.size());
        return in;
    }
}
