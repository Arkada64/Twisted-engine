#include "bridge.h"
#include "tmb_net_hooks.h"

#include <algorithm>
#include <cmath>

// The second half of the hooks (reference/REVIEW_3.md, part D). Without it this still compiles, and start() refuses.
#ifndef TMB_NET_HOOKS
#define TMB_NET_HOOKS 1
#endif

#if TMB_NET_HOOKS >= 4
namespace tmb::rules { void setTamed(bool on); }     // runtime/tmb_rules.cpp
namespace tmb::level { void setTraffic(bool on); void setOnlineStart(bool on); void reset(); } // runtime/tmb_level_options.cpp
#endif

namespace tw::net
{
    namespace hook = tmb::net;
    namespace
    {
        constexpr int kRoadkillSpecial = 0x11, kMostLevel = 15;
        // Of the car's 18 bytes of buttons (Vehicle +0x584): driving (2 to 12: handbrake, looking, gas, reverse, turbo, brake, steering)
        // and the machine gun (16). Not start, select, the weapon buttons and triangle: what those do is announced or is his own affair.
        constexpr int kDrive = 2, kDrives = 11, kGun = 16;

        hook::Owner of(Owner o)
        {
            switch (o)
            {
            case Owner::Mine: return hook::Owner::Mine;
            case Owner::Other: return hook::Owner::Other;
            case Owner::MyBot: return hook::Owner::MyBot;
            case Owner::HostBot: return hook::Owner::HostBot;
            default: return hook::Owner::None;
            }
        }
        template <class T> uint8_t byte(T v) { return static_cast<uint8_t>(std::clamp<long long>(static_cast<long long>(v), 0, 255)); }
        float turned(float a) { return std::isfinite(a) ? std::remainder(a, 6.2831855f) : 0; }

        Shot read(const hook::Event &e)
        {
            Shot s;
            s.weapon = byte(e.kind), s.mode = byte(e.mode), s.target = static_cast<int8_t>(e.other >= 0 && e.other < kCars ? e.other : -1);
            // Roadkill's damage depends on how far he had charged: only his PC knows that.
            s.level = byte(std::min(e.kind == kRoadkillSpecial ? e.damage : e.level, kMostLevel));
            s.from = {e.x, e.y, e.z}, s.angle = {0, 0, turned(e.angle)}, s.speed = e.speed;
            return s;
        }
    }

    Press press(tmb::multiplayer::Button b)
    {
        switch (b)
        {
        case tmb::multiplayer::Button::Up: return Press::Up;
        case tmb::multiplayer::Button::Down: return Press::Down;
        case tmb::multiplayer::Button::Left: return Press::Left;
        case tmb::multiplayer::Button::Right: return Press::Right;
        case tmb::multiplayer::Button::Ok: return Press::Ok;
        case tmb::multiplayer::Button::Refresh: return Press::Refresh;
        default: return Press::Back;
        }
    }

    bool Bridge::complete() { return TMB_NET_HOOKS >= 2; }

    void Bridge::attach(Room &room, Hud &hud) { room_ = &room, hud_ = &hud; }
    void Bridge::want()
    {
#if TMB_NET_HOOKS >= 3
        if (!room_ || !hud_) return;
        if (const Hud::Want w = hud_->wanted(*room_); !(w == wanted_)) wanted_ = w, hook::captureInput(w.pad, w.keyboard);
#endif
    }
    void Bridge::listen()
    {
        Room *const r = room_;
        // frame() may end the match, and the game then forgets this very callback while it runs: nothing of it is used after that.
        hook::setBeforeStepCallback([r](uint64_t) { Room *const room = r; room->frame(Link::now()), room->before(Link::now()); });
        hook::setAfterStepCallback([r](uint64_t) { r->after(Link::now()); });
        hook::setDamageCallback([r](int victim, int by, float &damage)
        {
            Cause cause = Cause::Ordinary;
#if TMB_NET_HOOKS >= 2
            cause = hook::damageCause() == hook::Cause::Shock ? Cause::Shock : hook::damageCause() == hook::Cause::Ram ? Cause::Ram : Cause::Ordinary;
#endif
            return !r->match() || r->match()->damage(victim, by, damage, cause, Link::now());
        });
        hook::setDeathCallback([r](int car) { return !r->match() || r->match()->death(car, Link::now()); });
        hook::setPickupCallback([r](int car, int pickup, int) { return !r->match() || r->match()->touch(car, pickup, Link::now()); });
        hook::setEventCallback([r](const hook::Event &e) { if (e.type == hook::EventType::Damage && r->match()) r->match()->wasHurt(e.car, e.other, e.value); });
        hook::setShotCallback([r](hook::Event &e)
        {
            if (!r->match()) return true;
            Shot s = net::read(e);
            const bool keep = r->match()->shot(e.car, s, Link::now());
#if TMB_NET_HOOKS >= 2
            e.tag = s.id;
#endif
            return keep;
        });
#if TMB_NET_HOOKS >= 2
        hook::setShotChangeCallback([r](const hook::ShotChange &c)
        {
            if (!r->match() || c.tag <= 0 || c.tag > 0xFFFF) return;
            r->match()->shotChanged(c.car, {static_cast<uint16_t>(c.tag), byte(c.what), {c.x, c.y, c.z}, {0, 0, turned(c.angle)}, -1, -1}, Link::now());
        });
        hook::setRelicCallback([r](const hook::RelicEffect &e) { if (r->match()) r->match()->relicDid(e.relic, e.from, e.to, e.amount, Link::now()); });
        hook::setObjectCallback([r](int object) { if (r->match()) r->match()->broke(object, Link::now()); });
#endif
#if TMB_NET_HOOKS >= 3
        // The game keeps a copy of each of these while it runs, so the match may end in one.
        hud_->reset(), wanted_ = {};
        hud_->tell = [](const std::string &s) { hook::showMessage(s); };
        hook::setOverlayCallback([this](std::vector<hook::OverlayText> &out)
        {
            if (!room_ || !hud_) return;
            int stats = 1;
            bool limits = true;
            hook::hudPanels(stats, limits), hud_->panels(stats, limits);
            for (Hud::Text &t : hud_->draw(*room_, Link::now())) out.push_back({t.x, t.y, t.size, t.color, t.align, std::move(t.text), t.side, t.w, t.h});
            want();
        });
        hook::setMenuCallback([this] { if (hud_) hud_->menu(), want(); });
        hook::setMatchInput([this](tmb::multiplayer::Button b) { if (room_ && hud_) hud_->press(*room_, press(b)), want(); },
                            [this](char32_t c) { if (room_ && hud_) hud_->type(*room_, c, Link::now()), want(); });
#endif
    }

    void Bridge::detach()
    {
        room_ = nullptr, hud_ = nullptr;
        hook::setBeforeStepCallback({}), hook::setAfterStepCallback({}), hook::setDamageCallback({}), hook::setDeathCallback({});
        hook::setPickupCallback({}), hook::setShotCallback({}), hook::setEventCallback({});
#if TMB_NET_HOOKS >= 2
        hook::setShotChangeCallback({}), hook::setRelicCallback({}), hook::setObjectCallback({});
#endif
#if TMB_NET_HOOKS >= 3
        hook::setOverlayCallback({}), hook::setMenuCallback({}), hook::setMatchInput({}, {});
#endif
    }

    void Bridge::tamed([[maybe_unused]] bool on)
    {
#if TMB_NET_HOOKS >= 4
        tmb::rules::setTamed(on);
#endif
    }
    void Bridge::traffic([[maybe_unused]] bool on)
    {
#if TMB_NET_HOOKS >= 4
        tmb::level::setTraffic(on);
#endif
    }
    bool Bridge::start([[maybe_unused]] const std::array<Car, kCars> &cars, [[maybe_unused]] int mine, [[maybe_unused]] const std::string &map, [[maybe_unused]] const std::string &mode)
    {
        special_.fill(false);
#if TMB_NET_HOOKS >= 2
        if (!room_) return false;
        std::array<hook::MatchCar, kCars> c;
        for (int i = 0; i < kCars; ++i) c[i] = {true, cars[i].kind, of(cars[i].owner)};
        std::string big = map;
        for (char &x : big) if (x >= 'a' && x <= 'z') x = static_cast<char>(x - 32);
#if TMB_NET_HOOKS >= 4
        tmb::level::setOnlineStart(true);            // the boat of PRISON SHIP lies at the prison
        if (!hook::startMatch(c.data(), mine, big.c_str(), mode.c_str())) { tmb::level::reset(); return false; }
#else
        if (!hook::startMatch(c.data(), mine, big.c_str(), mode.c_str())) return false;
#endif
        listen();
        return true;
#else
        return false;
#endif
    }
    void Bridge::end()
    {
#if TMB_NET_HOOKS >= 2
        if (room_) hook::endMatch();                 // detached: the program closes, the game is already gone
#endif
#if TMB_NET_HOOKS >= 4
        tmb::level::reset();
#endif
    }
    void Bridge::hold([[maybe_unused]] bool on)
    {
#if TMB_NET_HOOKS >= 2
        hook::setHold(on);
#endif
    }
    void Bridge::add([[maybe_unused]] int car, [[maybe_unused]] uint16_t kind, [[maybe_unused]] Owner o)
    {
        special_[car] = false;
#if TMB_NET_HOOKS >= 2
        hook::addCar(car, kind, of(o));
#endif
    }
    void Bridge::remove([[maybe_unused]] int car)
    {
        special_[car] = false;
#if TMB_NET_HOOKS >= 2
        hook::removeCar(car);
#endif
    }
    void Bridge::owner(int car, Owner o) { hook::setCarOwner(car, of(o)); }

    CarState Bridge::read(int car)
    {
        hook::CarState c;
        CarState s;
        if (!hook::getCar(car, c)) return s;
        s.pos = {c.x, c.y, c.z}, s.speed = c.speed, s.heading = turned(c.heading), s.turn = c.turningSpeed, s.health = std::max(0.0f, c.health);
        s.states = c.states & 0x1FF, s.ammo = c.weaponBits & 0x1FF;
        s.weapon = static_cast<uint8_t>(std::min<int>(c.chosenWeapon, kWeapons - 1)), s.level = byte(std::min<uint32_t>(c.weaponLevel, kMostLevel));
        s.flags = static_cast<uint8_t>((c.flags & (CarState::Special | CarState::Visible | CarState::JustDied)) | (c.states & CarState::Jump ? CarState::Air : 0));
        for (int i = 0; i < kDrives; ++i) s.input[i] = c.inputs[kDrive + i];
        s.input[kDrives] = c.inputs[kGun];
        return s;
    }
    Vec Bridge::place(int car) { Vec v; hook::getCarPosition(car, v.x, v.y, v.z); return v; }
    float Bridge::heading(int car) { float h = 0; hook::getCarHeading(car, h); return h; }

    void Bridge::show(int car, const CarState &s)
    {
        hook::CarState c;
        if (!hook::getCar(car, c)) return;
        c.turningSpeed = s.turn;
        c.health = std::max(1.0f, s.health);         // he dies when he says so, not when a number reaches 0
        std::fill(std::begin(c.inputs), std::end(c.inputs), uint8_t{0});
        for (int i = 0; i < kDrives; ++i) c.inputs[kDrive + i] = s.input[i];
        c.inputs[kGun] = s.input[kDrives];
        for (int i = 0; i < 9; ++i) c.ammo[i] = s.ammo >> i & 1 ? std::max<uint32_t>(c.ammo[i], 1) : 0;
        c.chosenWeapon = std::min<uint8_t>(s.weapon, 8), c.weaponLevel = std::min<uint32_t>(s.level, kMostLevel);
        c.turbo = 100;                               // he knows when he has none: then he does not press it
        const bool special = s.flags & CarState::Special;
#if TMB_NET_HOOKS >= 2
        c.states = s.states & 0x78;                  // the special is started as the game does it, not by writing its flag
        hook::setCar(car, c);
        if (special != special_[car]) { if (special) hook::startSpecial(car); else hook::endSpecial(car); }
#else
        c.states = s.states, c.specialActive = special;
        hook::setCar(car, c);
#endif
        special_[car] = special;
    }
    void Bridge::steer(int car, float heading, float speed) { hook::setCarHeading(car, heading), hook::setCarSpeed(car, speed); }
    void Bridge::move(int car, Vec to, float turnBy)
    {
        hook::setCarPosition(car, to.x, to.y, to.z);
        if (turnBy != 0) hook::setCarHeading(car, turned(heading(car) + turnBy));
    }
    void Bridge::jump(int car, Vec to, float heading) { hook::setCarPosition(car, to.x, to.y, to.z), hook::setCarHeading(car, heading); }
    void Bridge::fresh(int car, Vec to, float heading) { special_[car] = false, hook::placeCar(car, to.x, to.y, to.z, heading); }
    void Bridge::blowUp(int car) { special_[car] = false, hook::killCar(car); }

    void Bridge::hurt(int car, [[maybe_unused]] int by, float damage)
    {
#if TMB_NET_HOOKS >= 2
        hook::hurtCar(car, by, damage);
#else
        hook::CarState c;
        if (!hook::getCar(car, c) || c.states & CarState::Shield) return;
        if (c.health > damage) hook::setCarHealth(car, c.health - damage); else hook::killCar(car);
#endif
    }
    void Bridge::heal(int car, float amount) { float h = 0; if (hook::getCarHealth(car, h) && h > 0) hook::setCarHealth(car, h + amount); }

    void Bridge::fire(int car, const Shot &s, [[maybe_unused]] bool volley)
    {
        const int level = std::min<int>(s.level, kMostLevel);
#if TMB_NET_HOOKS >= 2
        if (volley) hook::startVolley(car);
        hook::fireWeapon(car, s.weapon, level, s.from.x, s.from.y, s.from.z, s.angle.z, s.target, s.speed, s.mode, s.id);
#else
        hook::fireWeapon(car, s.weapon, level, s.from.x, s.from.y, s.from.z, s.angle.z, s.target, s.speed, s.mode);
#endif
    }
    void Bridge::change([[maybe_unused]] int car, [[maybe_unused]] const ShotChange &c)
    {
#if TMB_NET_HOOKS >= 2
        hook::changeShot({car, c.id, c.what, c.pos.x, c.pos.y, c.pos.z, c.angle.z});
#endif
    }
    void Bridge::pickup(int pickup, bool there, int kind)
    {
        if (!there) { hook::hidePickup(pickup); return; }
        hook::setPickupKind(pickup, kind), hook::showPickup(pickup);
    }
    void Bridge::give(int car, int kind) { hook::givePickup(car, kind); }
    void Bridge::relic(int car, int relic) { hook::setRelic(car, relic); }
    void Bridge::relicAt([[maybe_unused]] int relic, [[maybe_unused]] int state, [[maybe_unused]] Vec at, [[maybe_unused]] float part)
    {
#if TMB_NET_HOOKS >= 2
        hook::showRelic(relic, state, at.x, at.y, at.z, part);
#endif
    }
    void Bridge::breakObject([[maybe_unused]] int object)
    {
#if TMB_NET_HOOKS >= 2
        hook::breakObject(object);
#endif
    }
}
