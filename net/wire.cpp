#include "wire.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace tw::net
{
    bool sayable(const std::string &s)
    {
        if (s.empty() || s.size() > 160) return false;
        for (size_t i = 0; i < s.size();)
        {
            const auto at = [&](size_t k) { return k < s.size() ? static_cast<uint8_t>(s[k]) : uint8_t{0}; };
            const uint8_t a = at(i);
            const int n = a < 0x80 ? 1 : a >= 0xC2 && a < 0xE0 ? 2 : a >= 0xE0 && a < 0xF0 ? 3 : a >= 0xF0 && a < 0xF5 ? 4 : 0;
            if (!n) return false;
            uint32_t c = n == 1 ? a : a & (0x7Fu >> n);
            for (int k = 1; k < n; ++k) { if ((at(i + k) & 0xC0) != 0x80) return false; c = c << 6 | (at(i + k) & 63); }
            if (c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || (n == 3 && c < 0x800) || (n == 4 && c < 0x10000) || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) ||
                c == 0x61C || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xFFF0 && c < 0x10000) || c >= 0xE0000 ||
                (c >= 0x300 && c < 0x370)) return false; // loose accents can be piled up over the whole screen
            i += static_cast<size_t>(n);
        }
        return s.find_first_not_of(' ') != std::string::npos;
    }

    namespace
    {
        // One description of each message serves for writing, reading and checking, so they cannot drift apart. A check that
        // fails marks the whole message as bad. The writer runs the same checks: we never send what others would drop.
        struct Io
        {
            const uint8_t *in = nullptr; // reading
            size_t left = 0;
            std::vector<uint8_t> *out = nullptr; // writing
            bool ok = true;

            void bytes(void *p, size_t n)
            {
                if (out) { const auto *b = static_cast<const uint8_t *>(p); out->insert(out->end(), b, b + n); return; }
                if (!ok || left < n) { ok = false; std::memset(p, 0, n); return; }
                std::memcpy(p, in, n), in += n, left -= n;
            }
            template <class T> void raw(T &v)
            {
                uint8_t b[sizeof(T)];
                if (out)
                {
                    using U = std::make_unsigned_t<T>;
                    for (size_t i = 0; i < sizeof(T); ++i) b[i] = static_cast<uint8_t>(static_cast<U>(v) >> (8 * i));
                    bytes(b, sizeof b);
                    return;
                }
                bytes(b, sizeof b);
                uint64_t u = 0;
                for (size_t i = 0; i < sizeof(T); ++i) u |= static_cast<uint64_t>(b[i]) << (8 * i);
                v = static_cast<T>(u);
            }
            template <class T> void num(T &v, int64_t low, int64_t high) { raw(v); if (v < low || v > high) ok = false; }
            void real(float &v, float limit)
            {
                uint32_t u;
                std::memcpy(&u, &v, 4), raw(u), std::memcpy(&v, &u, 4);
                if (!std::isfinite(v) || std::fabs(v) > limit) ok = false;
            }
            void pos(Vec &v) { real(v.x, 50000), real(v.y, 50000), real(v.z, 50000); }
            void angle(Vec &v) { real(v.x, 1000), real(v.y, 1000), real(v.z, 1000); }
            void kind(uint16_t &k) { num(k, 0x20, 0x200); if (k & 0x1F) ok = false; }
            void car(int8_t &c, int low) { num(c, low, kCars - 1); }
            void object(int16_t &o) { num(o, -1, kObjects - 1); }
        };

        void io(Io &f, CarState &s)
        {
            f.pos(s.pos), f.real(s.speed, 1000), f.real(s.heading, 1000), f.real(s.turn, 100), f.real(s.health, 2000);
            f.raw(s.time), f.real(s.moveX, 1000), f.real(s.moveY, 1000);
            f.kind(s.kind), f.num(s.states, 0, 0x1FF), f.num(s.ammo, 0, 0x1FF);
            f.num(s.type, 0, 2), f.num(s.weapon, 0, kWeapons - 1), f.raw(s.level), f.raw(s.flags);
            f.bytes(s.input.data(), s.input.size());
        }
        void io(Io &f, Shot &e)
        {
            f.raw(e.id), f.num(e.weapon, 1, kWeapons - 1), f.raw(e.level), f.raw(e.ammo), f.kind(e.kind), f.car(e.target, -1);
            f.object(e.object), f.raw(e.mode), f.pos(e.from), f.angle(e.angle), f.real(e.speed, 1000);
        }
        void io(Io &f, ShotChange &e) { f.raw(e.id), f.num(e.what, 1, 3), f.pos(e.pos), f.angle(e.angle), f.car(e.target, -1), f.object(e.object); }
        void io(Io &f, ShotEnd &e) { f.raw(e.id); }
        void io(Io &f, SpecialHit &e) { f.car(e.target, 0), f.num(e.weapon, 0, kWeapons - 1), f.raw(e.mode), f.real(e.damage, 1000); if (e.damage < 0) f.ok = false; }
        void io(Io &f, Died &e) { f.car(e.killer, -1), f.pos(e.from), f.raw(e.time); for (uint8_t &g : e.grade) f.num(g, 0, 8); }
        void io(Io &f, Drain &e) { f.real(e.amount, 1000); if (e.amount < 0) f.ok = false; }
        void io(Io &f, PickupAsk &e) { f.num(e.pickup, 0, kPickups - 1); }
        void io(Io &f, PickupTaken &e) { f.num(e.pickup, 0, kPickups - 1), f.car(e.car, -1); }
        void io(Io &f, PickupNo &e) { f.num(e.pickup, 0, kPickups - 1); }
        void io(Io &f, PickupBack &e) { f.num(e.pickup, 0, kPickups - 1); }
        void io(Io &f, FullHealth &e) { f.num(e.place, 0, 1), f.num(e.pickup, 0, kPickups - 1), f.num(e.before, 0, kPickups - 1), f.num(e.kind, 0, 17); }
        void io(Io &f, ObjectGone &e) { f.num(e.object, 0, kObjects - 1); }
        void io(Io &, WorldAsk &) {}
        void io(Io &f, WorldPickups &e) { f.bytes(e.there.data(), e.there.size()); }
        void io(Io &f, WorldObjects &e) { f.bytes(e.gone.data(), e.gone.size()); }
        void io(Io &, RespawnAsk &) {}
        void io(Io &f, Respawn &e) { f.car(e.car, 0), f.pos(e.pos), f.angle(e.angle); }
        void io(Io &f, RelicAsk &e) { f.num(e.relic, 0, kRelics - 1); }
        void io(Io &f, Relic &e) { f.num(e.relic, 0, kRelics - 1), f.car(e.car, -1), f.num(e.place, 0, 99), f.num(e.state, 0, 7); }

        void io(Io &f, RelicDrop &e) { f.num(e.struck, 0, 1), f.pos(e.from); }
        void io(Io &, GarageAsk &) {}
        void io(Io &f, Garage &e) { for (uint16_t &k : e.kinds) { f.kind(k); if (k > 0x1E0) f.ok = false; } f.raw(e.bots); }
        void io(Io &, Loaded &) {}
        void io(Io &f, Go &e) { f.raw(e.at); }
        void sums(Io &f, std::array<uint16_t, kCars> &k, std::array<float, kCars> &d, std::array<uint32_t, kCars> &g, std::array<uint16_t, kCars> &h) { for (uint32_t &x : g) f.num(x, 0, 999990); for (uint16_t &x : h) f.num(x, 0, 999); for (uint16_t &x : k) f.num(x, 0, 999); for (float &x : d) { f.real(x, 999990); if (x < 0) f.ok = false; } }
        void io(Io &f, Tally &e) { sums(f, e.killedBy, e.damageBy, e.given, e.helped); }
        void io(Io &f, TallyLeft &e) { sums(f, e.kills, e.damage, e.given, e.helped); }
        void io(Io &f, Over &e) { f.num(e.why, 0, 2), f.car(e.winner, -1); }
        void io(Io &f, Say &e)
        {
            uint8_t n = static_cast<uint8_t>(std::min<size_t>(e.text.size(), 255));
            f.num(n, 1, 160);
            if (!f.ok) return;
            e.text.resize(n), f.bytes(e.text.data(), n);
            if (!sayable(e.text)) f.ok = false;
        }

        template <size_t I = 0> void readKind(Io &f, size_t kind, Event &e)
        {
            if constexpr (I < std::variant_size_v<Event>)
            {
                if (kind != I) return readKind<I + 1>(f, kind, e);
                std::variant_alternative_t<I, Event> v;
                io(f, v);
                e = v;
            }
            else f.ok = false;
        }
    }

    std::vector<uint8_t> pack(uint8_t car, const CarState &s)
    {
        std::vector<uint8_t> b;
        Io f; f.out = &b;
        CarState copy = s;
        f.num(car, 0, kCars - 1), io(f, copy);
        return f.ok ? b : std::vector<uint8_t>();
    }
    std::vector<uint8_t> pack(const CarEvent &e)
    {
        std::vector<uint8_t> b;
        Io f; f.out = &b;
        CarEvent copy = e;
        uint8_t kind = static_cast<uint8_t>(e.event.index());
        f.num(copy.car, 0, kCars - 1), f.raw(kind);
        std::visit([&](auto &v) { io(f, v); }, copy.event);
        return f.ok ? b : std::vector<uint8_t>();
    }
    std::optional<std::pair<uint8_t, CarState>> unpackCar(const uint8_t *data, size_t size)
    {
        Io f; f.in = data, f.left = size;
        uint8_t car = 0; CarState s;
        f.num(car, 0, kCars - 1), io(f, s);
        if (!f.ok || f.left) return {};
        return std::pair{car, s};
    }
    std::optional<CarEvent> unpackEvent(const uint8_t *data, size_t size)
    {
        Io f; f.in = data, f.left = size;
        CarEvent e; uint8_t kind = 0;
        f.num(e.car, 0, kCars - 1), f.raw(kind), readKind(f, kind, e.event);
        if (!f.ok || f.left) return {};
        return e;
    }
    bool fromHostOnly(const Event &e)
    {
        return std::visit([](const auto &v)
        {
            using T = std::decay_t<decltype(v)>;
            return std::is_same_v<T, PickupTaken> || std::is_same_v<T, PickupNo> || std::is_same_v<T, PickupBack> || std::is_same_v<T, FullHealth> ||
                   std::is_same_v<T, WorldPickups> || std::is_same_v<T, WorldObjects> || std::is_same_v<T, Respawn> || std::is_same_v<T, Relic> || std::is_same_v<T, Garage> || std::is_same_v<T, Go> || std::is_same_v<T, TallyLeft> || std::is_same_v<T, Over>;
        }, e);
    }
}
