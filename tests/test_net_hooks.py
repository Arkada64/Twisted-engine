"""C tests with a small block of memory and stand-ins for the originals (REVIEW_3.md part C).

The harness compiles the real runtime/tmb_net_hooks.cpp against stub headers for the engine and
scaffolding for the 39 game routines it calls. Run with the other Python tests.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HOOKS_CPP = ROOT / "runtime" / "tmb_net_hooks.cpp"
HOOKS_H = ROOT / "runtime" / "tmb_net_hooks.h"

STUB_PORT = r'''#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <cstddef>
struct R5900Context { uint32_t r[32] = {}; uint32_t pc = 0; float f[32] = {}; };
inline uint32_t getRegU32(const R5900Context *c, int r) { return c->r[r]; }
inline void SET_GPR_U32(R5900Context *c, int r, uint32_t v) { c->r[r] = v; }
struct Runtime {};
using PS2Runtime = Runtime;
using RecompiledFunction = void (*)(uint8_t *, R5900Context *, Runtime *);
namespace tmb
{
    struct Registry
    {
        std::unordered_map<uint32_t, RecompiledFunction> funcs;
        RecompiledFunction find(uint32_t address) const
        {
            auto it = funcs.find(address);
            return it == funcs.end() ? nullptr : it->second;
        }
        void registerFunction(uint32_t address, RecompiledFunction fn) { funcs[address] = fn; }
    };
}
#include "tmb_functions.h"
'''

STUB_NATIVE_BLOCKS = r'''#pragma once
#include <cstdint>
namespace tmb::blocks
{
    inline uint8_t *guestAt(uint8_t *rdram, uint32_t address, uint32_t = 0) { return rdram + (address & 0x1ffffffu); }
    inline const uint8_t *guestAt(const uint8_t *rdram, uint32_t address, uint32_t = 0) { return rdram + (address & 0x1ffffffu); }
}
'''

STUB_ORIGINAL = r'''#pragma once
#include "tmb_port.h"
namespace tmb
{
    inline void original(RecompiledFunction fn, uint8_t *rdram, R5900Context *ctx, Runtime *runtime) { fn(rdram, ctx, runtime); }
}
'''

STUB_RULES = r'''#pragma once
namespace tmb::rules
{
    inline bool &onlineFlag() { static bool online = false; return online; }
    inline bool online() { return onlineFlag(); }
    inline void setOnline(bool value) { onlineFlag() = value; }
}
'''

HARNESS = r'''
#include "tmb_net_hooks.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace net = tmb::net;
using R5900Context = ::R5900Context;

static std::vector<uint8_t> ram(0x2000000u);
static tmb::Registry reg;
static const uint32_t GAME = 0x00100000u;
static const uint32_t SHELL = 0x00300000u;
static const uint32_t STRIDE = 0x2d00u;

static uint32_t veh(int car) { return GAME + static_cast<uint32_t>(car) * STRIDE; }
static uint32_t csOf(int car) { return 0x00480000u + static_cast<uint32_t>(car) * 0x100u; }
static uint32_t W(uint32_t a) { uint32_t v; std::memcpy(&v, ram.data() + (a & 0x1ffffffu), 4); return v; }
static void SW(uint32_t a, uint32_t v) { std::memcpy(ram.data() + (a & 0x1ffffffu), &v, 4); }
static float F(uint32_t a) { float v; std::memcpy(&v, ram.data() + (a & 0x1ffffffu), 4); return v; }
static void SF(uint32_t a, float v) { std::memcpy(ram.data() + (a & 0x1ffffffu), &v, 4); }
static uint8_t B(uint32_t a) { return ram[(a & 0x1ffffffu)]; }
static void SB(uint32_t a, uint8_t v) { ram[(a & 0x1ffffffu)] = v; }

static int failures = 0;
static void check(bool cond, const char *what)
{
    if (!cond)
    {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
static int seenDamageCause = -1;

// Stand-ins for the originals. They are put in the registry before install() so tmb::net keeps them as prior.
static std::function<void(uint8_t *, R5900Context *, Runtime *)> f_takeHit, f_createWeapon, f_lockOn, f_dispatchHit,
    f_updateSpecial, f_collisAxle, f_detonate, f_setFire;
static int priorTakeDamage[8];
static int priorCreateSlot = 0;
static int priorLockCone = 0;
static int priorDispatchDamage = -1;
static int priorDetonateCount = 0;
static int priorSetFireCount = 0;
static float f_takeHealthBefore = 0.0f;
static int priorRelicFxCreates = 0;
static int priorRelicFxKills = 0;
static uint32_t lastRelicFxKind = 0;
static float lastRelicFxX = 0.0f, lastRelicFxY = 0.0f, lastRelicFxZ = 0.0f, lastRelicFxScale = 0.0f;
static bool lastRelicFxArgsOk = false;
static bool forceZeroRelicFx = false;

static void priorTakeHit(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_takeHit) { f_takeHit(r, c, rt); return; }
    uint32_t vehicle = getRegU32(c, 4);
    int damage = static_cast<int>(getRegU32(c, 6));
    if (B(vehicle + 0x484u) != 0) damage = 0;
    priorTakeDamage[static_cast<int>((vehicle - GAME) / STRIDE)] = damage;
    float h = F(vehicle + 0x3f4u) - static_cast<float>(damage);
    if (h < 0.0f) h = 0.0f;
    SF(vehicle + 0x3f4u, h);
}
static void priorCreate(uint8_t *, R5900Context *c, Runtime *)
{
    if (f_createWeapon) { return; }
    uint32_t weapons = getRegU32(c, 4), kind = getRegU32(c, 5), vehicle = getRegU32(c, 6), target = getRegU32(c, 7);
    uint32_t w = weapons + 0xa0u + static_cast<uint32_t>(priorCreateSlot) * 0x1c0u;
    ++priorCreateSlot;
    SW(w, 1u);
    SW(w + 0x14u, kind);
    SW(w + 0x18u, W(vehicle + 0x2238u + 4u * kind)); // InitWeapon: damage = level for Roadkill
    SW(w + 0x8u, W(vehicle + 0x2238u + 4u * kind));
    SW(w + 0x110u, vehicle);
    SW(w + 0x114u, target);
}
static void priorLock(uint8_t *, R5900Context *c, Runtime *)
{
    if (f_lockOn) { f_lockOn(nullptr, c, nullptr); return; }
    priorLockCone = static_cast<int>(c->f[12]);
}
static void priorDispatch(uint8_t *, R5900Context *c, Runtime *)
{
    if (f_dispatchHit) { f_dispatchHit(nullptr, c, nullptr); return; }
    priorDispatchDamage = static_cast<int>(getRegU32(c, 6));
}
static void priorUpdate(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_updateSpecial) f_updateSpecial(r, c, rt);
}
static void priorAxle(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_collisAxle) f_collisAxle(r, c, rt);
}
static void priorDetonate(uint8_t *, R5900Context *, Runtime *)
{
    if (f_detonate) return;
    ++priorDetonateCount;
}
static void priorSetFire(uint8_t *, R5900Context *, Runtime *)
{
    if (f_setFire) return;
    ++priorSetFireCount;
}
static void priorParticleCreateFx(uint8_t *r, R5900Context *c, Runtime *)
{
    ++priorRelicFxCreates;
    const uint32_t pos = getRegU32(c, 4), mat = getRegU32(c, 5), sp = getRegU32(c, 29);
    lastRelicFxKind = getRegU32(c, 6);
    lastRelicFxX = F(pos);
    lastRelicFxY = F(pos + 4u);
    lastRelicFxZ = F(pos + 8u);
    lastRelicFxScale = c->f[12];
    bool matrixOk = true;
    for (uint32_t k = 0; k < 16u; ++k)
        matrixOk = matrixOk && near(F(mat + 4u * k), (k % 5u) == 0u ? 1.0f : 0.0f);
    lastRelicFxArgsOk = matrixOk && (sp & 0xfu) == 0u && getRegU32(c, 7) == 0u && getRegU32(c, 8) == 0u &&
                        getRegU32(c, 9) == 0u && c->f[13] == 0.0f;
    if (forceZeroRelicFx)
    {
        forceZeroRelicFx = false;
        SET_GPR_U32(c, 2, 0u);
        return;
    }
    SET_GPR_U32(c, 2, 0x500u + static_cast<uint32_t>(priorRelicFxCreates));
    (void)r;
}
static void priorParticleKillFx(uint8_t *, R5900Context *c, Runtime *)
{
    ++priorRelicFxKills;
    (void)c;
}

static R5900Context baseCtx()
{
    R5900Context c;
    SET_GPR_U32(&c, 29, 0x001f0000u);
    SET_GPR_U32(&c, 31, 0x00100000u);
    return c;
}

static void setupCar(int car, uint32_t kind, net::Owner owner, float x, float y, float z, uint32_t ownerId)
{
    uint32_t v = veh(car), cs = csOf(car);
    SW(v + 0x20a8u, kind);
    SW(v + 0x580u, 1u);
    SW(v + 0x2018u, cs);
    SW(v + 0x20b0u, ownerId);
    SF(v + 0x3f4u, 100.0f);
    SF(v + 0x3f0u, 100.0f);
    SF(v + 0x1d0u, x); SF(v + 0x1d4u, y); SF(v + 0x1d8u, z);
    SF(cs + 0x10u, x); SF(cs + 0x14u, y); SF(cs + 0x18u, z);
    SF(cs + 0x60u, 0.0f); SF(cs + 0x64u, 0.0f); SF(cs + 0x68u, 0.0f);
    SB(cs + 0xcu, 0);
    SW(v + 0x3f8u, 0u);
    SW(v + 0x3fcu, 0u);
    SW(v + 0x400u, 0u);
    SW(v + 0x404u, 0u);
    SW(v + 0x408u, 0u);
    SW(v + 0x40cu, 0u);
    SW(v + 0x410u, 0u);
    if (owner != net::Owner::None)
        net::setCarOwner(car, owner);
}

static void begin(int count, const uint32_t *kinds = nullptr)
{
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    net::MatchCar cars[8];
    for (int i = 0; i < count; ++i)
    {
        uint32_t kind = kinds ? kinds[i] : (0x20u + 0x20u * static_cast<uint32_t>(i));
        cars[i] = net::MatchCar{true, kind, net::Owner::Other};
    }
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "startMatch");
    net::onRuleStep(ram.data(), GAME);
    SW(GAME + 0x1b3db4u, static_cast<uint32_t>(count));
    SW(0x4fad28u, SHELL);
    SW(SHELL + 0x1a360u, 1u);
    SW(SHELL + 0x1a368u, static_cast<uint32_t>(count > 0 ? count - 1 : 0));
    for (int i = 0; i < 8; ++i)
    {
        priorTakeDamage[i] = 0;
        SW(veh(i) + 0x20b0u, 0x1000u + static_cast<uint32_t>(i));
        if (i < count)
            setupCar(i, kinds ? kinds[i] : (0x20u + 0x20u * static_cast<uint32_t>(i)), net::Owner::Other,
                     0.0f, 0.0f, 0.0f, 0x1000u + static_cast<uint32_t>(i));
    }
    priorCreateSlot = 0;
    priorLockCone = 0;
    priorDispatchDamage = -1;
    priorDetonateCount = 0;
    priorSetFireCount = 0;
}

static void runRule() { net::onRuleStep(ram.data(), GAME); }
static void callHook(uint32_t address, R5900Context &c) { reg.funcs.at(address)(ram.data(), &c, nullptr); }
static R5900Context takeHitCtx(int car, int by, int damage)
{
    R5900Context c = baseCtx();
    uint32_t vec = 0x001e0000u;
    SET_GPR_U32(&c, 4, veh(car));
    SET_GPR_U32(&c, 5, vec);
    SET_GPR_U32(&c, 6, static_cast<uint32_t>(damage));
    SET_GPR_U32(&c, 7, W(veh(by) + 0x20b0u));
    return c;
}

static void testA1()
{
    uint32_t kinds[1] = {0x1a0u}; // Darkside: retail start 60, online 90
    begin(1, kinds);
    setupCar(0, 0x1a0u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    SW(veh(0) + 0x23bcu, 1u);
    SW(veh(0) + 0x23c0u, 60u);
    runRule();
    check(W(veh(0) + 0x23c0u) == 90u, "A1: first step writes the online duration");
    SW(veh(0) + 0x23c0u, 1u);
    runRule();
    check(W(veh(0) + 0x23c0u) == 1u, "A1: the game's early end (timer 1) stays");
    runRule();
    check(W(veh(0) + 0x23c0u) == 1u, "A1: timer 1 stays on later steps");
    net::endMatch();
}

static void testA2()
{
    begin(2);
    setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 0, 0, 0, 0x1001u);
    check(net::setRelic(0, 1), "A2: Defiance applied");
    float cbDamage = -1.0f;
    static int cbCount = 0;
    cbCount = 0;
    net::setDamageCallback([&](int, int, float &damage) { cbDamage = damage; ++cbCount; return true; });
    net::clearEvents();
    for (int i = 0; i < 10; ++i)
    {
        R5900Context c = takeHitCtx(0, 1, 1);
        callHook(0x1ad208u, c);
    }
    int total = 0;
    for (int i = 0; i < 10; ++i) total += priorTakeDamage[i] ? 0 : 0;
    // priorTakeDamage[0] only keeps the last value; health is the exact sum the original took.
    float health = F(veh(0) + 0x3f4u);
    check(near(100.0f - health, 4.0f), "A2: ten hits of 1 with Defiance take 4");
    check(cbCount == 10 && near(cbDamage, 0.42f), "A2: damage callback gets the exact float");
    net::Event ev;
    int damageEvents = 0;
    bool exact = false;
    while (net::pollEvent(ev))
    {
        if (ev.type == net::EventType::Damage && ev.car == 0)
        {
            ++damageEvents;
            if (near(ev.value, 0.42f)) exact = true;
        }
    }
    check(damageEvents == 4 && exact, "A2: Damage events carry the exact float when health moves");
    net::setDamageCallback({});
    net::endMatch();
}

static void testA3()
{
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    SW(veh(0) + 0x484u, 1u); // victim's shield up
    check(net::setRelic(0, 3), "A3: Backlash applied");
    R5900Context c = takeHitCtx(0, 1, 10);
    callHook(0x1ad208u, c);
    check(near(F(veh(0) + 0x3f4u), 100.0f), "A3: shield keeps the victim unharmed");
    check(near(F(veh(1) + 0x3f4u), 90.0f), "A3: shooter takes the full 10 through vehicleTakeHit");
    check(priorSetFireCount == 1, "A3: shooter is set on fire");
    net::endMatch();
}

static void testA4()
{
    begin(2);
    setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
    // Remote Roadkill car (kind 0x20) in slot 0, owned by Other.
    R5900Context c = baseCtx();
    int total = 0;
    for (int i = 0; i < 6; ++i)
    {
        check(net::fireWeapon(0, 0x11, 5, 0, 0, 0, 0, -1, 30.0f, 0), "A4: fireWeapon queued");
        net::onGameUpdate(ram.data(), &c, nullptr);
        uint32_t w = GAME + 0x190c20u + 0xa0u + static_cast<uint32_t>(i) * 0x1c0u;
        total += static_cast<int>(W(w + 0x8u));
    }
    check(total == 30, "A4: six level-5 Roadkill shots do 30");
    net::endMatch();
}

static void testA5()
{
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 0, 100, 30, 0x1001u);
    SW(veh(0) + 0x2140u, 5u); // satellite weapon: upward rule
    R5900Context c = baseCtx();
    SET_GPR_U32(&c, 5, veh(0));
    c.f[12] = 20.0f;
    callHook(0x14ba40u, c);
    check(priorLockCone == 180, "A5: cone is 180 when a car remains");
    SW(veh(1) + 0x580u, 0u);
    c.f[12] = 20.0f;
    callHook(0x14ba40u, c);
    check(priorLockCone == 20, "A5: original cone when no car is left");
    net::endMatch();
}

static void testA6()
{
    // Crazy 8's shock is only active inside UpdateSpecial for that car.
    uint32_t kinds[2] = {0xa0u, 0x40u};
    begin(2, kinds);
    setupCar(0, 0xa0u, net::Owner::Other, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    SW(veh(0) + 0x23bcu, 1u);
    SW(veh(0) + 0x23c0u, 60u);
    R5900Context c = baseCtx();
    SET_GPR_U32(&c, 4, 0x426720u);
    SET_GPR_U32(&c, 5, 0x001e0000u);
    SET_GPR_U32(&c, 6, 2u);
    SET_GPR_U32(&c, 7, W(veh(0) + 0x20b0u));
    callHook(0x142d98u, c);
    check(priorDispatchDamage == 2, "A6: Crazy 8 ordinary hit outside UpdateSpecial stays 2");
    f_updateSpecial = [](uint8_t *r, R5900Context *, Runtime *) {
        R5900Context d = baseCtx();
        SET_GPR_U32(&d, 4, 0x426720u);
        SET_GPR_U32(&d, 5, 0x001e0000u);
        SET_GPR_U32(&d, 6, 2u);
        SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
        reg.funcs.at(0x142d98u)(r, &d, nullptr);
    };
    R5900Context u = baseCtx();
    SET_GPR_U32(&u, 5, veh(0));
    callHook(0x14dae0u, u);
    check(priorDispatchDamage == 16, "A6: Crazy 8 shock inside UpdateSpecial becomes 16");
    f_updateSpecial = {};

    // Axel's 35 -> 45 / 17 -> 22 only inside collisAxleSmash for that car.
    uint32_t ak[2] = {0x160u, 0x40u};
    begin(2, ak);
    setupCar(0, 0x160u, net::Owner::Other, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 5, 0, 0, 0x1001u);
    R5900Context ax = baseCtx();
    SET_GPR_U32(&ax, 4, 0x426720u);
    SET_GPR_U32(&ax, 5, 0x001e0000u);
    SET_GPR_U32(&ax, 6, 35u);
    SET_GPR_U32(&ax, 7, W(veh(0) + 0x20b0u));
    callHook(0x142d98u, ax);
    check(priorDispatchDamage == 35, "A6: Axel 35 outside collisAxleSmash stays 35");
    f_collisAxle = [](uint8_t *r, R5900Context *, Runtime *) {
        R5900Context d = baseCtx();
        SET_GPR_U32(&d, 4, 0x426720u);
        SET_GPR_U32(&d, 5, 0x001e0000u);
        SET_GPR_U32(&d, 6, 35u);
        SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
        reg.funcs.at(0x142d98u)(r, &d, nullptr);
    };
    R5900Context ac = baseCtx();
    SET_GPR_U32(&ac, 4, veh(0));
    callHook(0x11a488u, ac);
    check(priorDispatchDamage == 45, "A6: Axel smash inside collisAxleSmash becomes 45");
    f_collisAxle = {};

    // Darkside's ram/immune-halved hit reports cause Ram and blasts nearby cars.
    uint32_t dk[2] = {0x1a0u, 0x40u};
    begin(2, dk);
    setupCar(0, 0x1a0u, net::Owner::Other, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 5, 0, 0, 0x1001u);
    SW(veh(0) + 0x23bcu, 1u);
    SW(veh(0) + 0x23c0u, 60u);
    SW(GAME + 0x1b3de8u, 0x1000u);
    SW(GAME + 0x1b3decu, 0x1001u);
    seenDamageCause = -1;
    net::setDamageCallback([](int, int, float &) { seenDamageCause = static_cast<int>(net::damageCause()); return true; });
    f_updateSpecial = [](uint8_t *r, R5900Context *c2, Runtime *) {
        net::Cause cause = net::damageCause();
        check(cause == net::Cause::Ordinary, "A6: outside damage callback cause is Ordinary");
        R5900Context d = baseCtx();
        SET_GPR_U32(&d, 4, 0x426720u);
        SET_GPR_U32(&d, 5, 0x001e0000u);
        SET_GPR_U32(&d, 6, 10u);
        SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
        SET_GPR_U32(&d, 8, 0x1001u);
        reg.funcs.at(0x142d98u)(r, &d, nullptr);
        (void)c2;
    };
    R5900Context du = baseCtx();
    SET_GPR_U32(&du, 5, veh(0));
    callHook(0x14dae0u, du);
    check(near(F(veh(1) + 0x3f4u), 85.0f), "A6: Darkside ram blast does 15 to a nearby car");
    check(seenDamageCause == static_cast<int>(net::Cause::Ram), "A6: Darkside blast reports cause Ram");
    f_updateSpecial = {};
    net::setDamageCallback({});
    net::endMatch();
}

static int generatedDetonate = 0;
void DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68(uint8_t *, R5900Context *, Runtime *) { ++generatedDetonate; }

static void testSparse()
{
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    net::MatchCar cars[8];
    cars[2] = net::MatchCar{true, 0xa0u, net::Owner::Mine};
    cars[5] = net::MatchCar{true, 0x40u, net::Owner::Other};
    check(net::startMatch(cars, 2, "SUBURB", "deathmatch"), "sparse: startMatch");
    net::onRuleStep(ram.data(), GAME);
    SW(GAME + 0x1b3db4u, 2u);
    SW(GAME + 0x1b28b0u, veh(0)); // game player vehicle
    SW(GAME + 0x1b28c0u, veh(1)); // game AI list entry 0
    SW(GAME + 0x1b3dc0u, 1u);
    SW(GAME + 0x1b3dc4u, 1u);
    SW(0x4fad28u, SHELL);
    setupCar(0, 0xa0u, net::Owner::Mine, 11, 12, 13, 0x1002u);
    setupCar(1, 0x40u, net::Owner::Other, 21, 22, 23, 0x1005u);
    R5900Context ip = baseCtx();
    SET_GPR_U32(&ip, 4, SHELL);
    callHook(0x15eeb0u, ip);
    float x = 0, y = 0, z = 0;
    check(net::getCarPosition(2, x, y, z) && near(x, 11) && near(y, 12) && near(z, 13),
          "sparse: entry 2 reads game slot 0");
    check(net::getCarPosition(5, x, y, z) && near(x, 21) && near(y, 22) && near(z, 23),
          "sparse: entry 5 reads game slot 1");
    check(net::setCarPosition(5, 31, 32, 33) && near(F(veh(1) + 0x1d0u), 31),
          "sparse: entry 5 writes game slot 1");
    check(net::setCarOwner(2, net::Owner::Mine) && net::getCarOwner(2) == net::Owner::Mine,
          "sparse: owner entry lookup");
    net::clearEvents();
    R5900Context h = takeHitCtx(1, 0, 3);
    callHook(0x1ad208u, h);
    net::Event ev;
    bool got = false;
    while (net::pollEvent(ev))
        if (ev.type == net::EventType::Damage)
        {
            got = true;
            check(ev.car == 5 && ev.other == 2, "sparse: events report entry numbers");
        }
    check(got, "sparse: damage event emitted");
    check(net::addCar(5, 0x40u, net::Owner::HostBot), "sparse: active addCar owner change");
    check(W(veh(1) + 0x580u) == 2u && W(GAME + 0x1b3dc4u) == 1u && W(GAME + 0x1b28c0u) == veh(1),
          "sparse: HostBot added to AI list");
    check(net::removeCar(5), "sparse: removeCar entry 5");
    check(W(GAME + 0x1b3dc4u) == 0u && W(GAME + 0x1b28c0u) == 0u && W(GAME + 0x1b3decu) == 0u,
          "sparse: removeCar clears AI list and interactive id");
    check(net::addCar(5, 0x40u, net::Owner::HostBot), "sparse: addCar after remove");
    check(W(veh(1) + 0x580u) == 2u && W(GAME + 0x1b3dc4u) == 1u && W(GAME + 0x1b3decu) == 0x1005u,
          "sparse: addCar restores AI list and interactive id");
    net::endMatch();
}

static void testD()
{
    // startSpecial / endSpecial: start sets the special up; end is timer 1 and stays 1.
    uint32_t kinds[1] = {0xa0u};
    begin(1, kinds);
    setupCar(0, 0xa0u, net::Owner::Other, 0, 0, 0, 0x1000u);
    check(net::startSpecial(0), "D: startSpecial queued");
    R5900Context upd = baseCtx();
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(W(veh(0) + 0x23bcu) == 1u && W(veh(0) + 0x23c0u) == 90u, "D: startSpecial sets active and duration");
    runRule();
    check(W(veh(0) + 0x23c0u) == 90u, "D: startSpecial timer is not counted down here");
    check(net::endSpecial(0), "D: endSpecial queued");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(W(veh(0) + 0x23c0u) == 1u, "D: endSpecial sets timer 1");
    runRule();
    check(W(veh(0) + 0x23c0u) == 1u, "D: endSpecial timer stays 1");

    // startVolley stamp and hit count.
    check(net::startVolley(0), "D: startVolley");
    uint32_t stamp = W(veh(0) + 0x2504u);
    check(stamp != 0u && W(veh(0) + 0x2508u) == 0u, "D: startVolley sets stamp and 0 hits");
    check(net::startVolley(0) && W(veh(0) + 0x2504u) != stamp, "D: new stamp each volley");

    // D6: a refused remote CreateWeapon returns 0 (not a stale pointer).
    begin(1);
    setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
    R5900Context rc = baseCtx();
    SET_GPR_U32(&rc, 2, 0xdeadbeefu);
    SET_GPR_U32(&rc, 4, GAME + 0x190c20u);
    SET_GPR_U32(&rc, 5, 0x11u);
    SET_GPR_U32(&rc, 6, veh(0));
    callHook(0x1b72f0u, rc);
    check(getRegU32(&rc, 2) == 0u, "D6: refused remote CreateWeapon clears the return value");

    // addCar / removeCar, and MyBot <-> HostBot keeps state 2.
    begin(1);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    check(net::addCar(1, 0x40u, net::Owner::MyBot), "D: addCar");
    check(W(veh(1) + 0x580u) == 2u, "D: MyBot keeps game driver state 2");
    check(net::addCar(1, 0x40u, net::Owner::HostBot), "D: change MyBot to HostBot");
    check(W(veh(1) + 0x580u) == 2u && net::getCarOwner(1) == net::Owner::HostBot, "D: HostBot state 2");
    check(net::removeCar(1), "D: removeCar");
    check(W(veh(1) + 0x580u) == 0u && !net::carValid(1), "D: removeCar hides slot");

    // Relic callback reports 3/4/8 and suppresses local application.
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    net::setRelic(0, 8);
    net::setRelic(1, 5);
    SF(veh(0) + 0x3f4u, 50.0f);
    net::RelicEffect got;
    static int relicCount = 0;
    relicCount = 0;
    net::setRelicCallback([&](const net::RelicEffect &e) { got = e; ++relicCount; });
    R5900Context h = takeHitCtx(1, 0, 10);
    callHook(0x1ad208u, h);
    check(relicCount == 1 && got.relic == 8 && got.from == 0 && got.to == 1 && near(got.amount, 7.0f),
          "D: callback reports Parasite 0.7 of damage");
    check(net::getRelic(1) == 5, "D: callback leaves the victim's relic alone");
    check(near(F(veh(0) + 0x3f4u), 50.0f), "D: callback leaves the attacker's health alone");
    net::setRelic(0, 4);
    R5900Context h2 = takeHitCtx(1, 0, 10);
    callHook(0x1ad208u, h2);
    check(relicCount == 2 && got.relic == 4 && got.from == 0 && got.to == 1, "D: callback reports Relic Buster");
    check(net::getRelic(1) == 5, "D: Relic Buster callback does not remove the relic here");
    net::setRelic(0, 3);
    SW(veh(0) + 0x484u, 1u);
    float beforeBacklash = F(veh(1) + 0x3f4u);
    R5900Context h3 = takeHitCtx(0, 1, 10);
    callHook(0x1ad208u, h3);
    check(relicCount == 3 && got.relic == 3 && got.from == 0 && got.to == 1 && near(got.amount, 10.0f),
          "D: callback reports Backlash from the shield owner to the shooter");
    check(near(F(veh(1) + 0x3f4u), beforeBacklash), "D: Backlash callback does not apply damage here");
    net::setRelicCallback({});

    // Shot tag written by the callback stays on the weapon; changeShot finds it and explodes it.
    begin(1, kinds);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    net::setShotCallback([](net::Event &e) { e.tag = 77; return true; });
    R5900Context sc = baseCtx();
    SET_GPR_U32(&sc, 4, GAME + 0x190c20u);
    SET_GPR_U32(&sc, 5, 0x11u);
    SET_GPR_U32(&sc, 6, veh(0));
    callHook(0x1b72f0u, sc);
    check(priorCreateSlot == 1, "D: CreateWeapon creates a record");
    check(net::changeShot({0, 77, 2, 3.0f, 4.0f, 5.0f, 0.5f}), "D: changeShot finds the tagged shot");
    net::onGameUpdate(ram.data(), &sc, nullptr);
    check(generatedDetonate == 1, "D: changeShot what=2 detonates");
    net::setShotCallback({});

    // hurtCar: shield blocks, final damage ignores relics and does not ask the damage callback.
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    net::setRelic(0, 1); // Defiance must not scale hurtCar
    SW(veh(0) + 0x484u, 1u);
    static int hurtCb = 0;
    hurtCb = 0;
    net::setDamageCallback([](int, int, float &) { ++hurtCb; return true; });
    check(net::hurtCar(0, 1, 50.0f), "D: hurtCar shield queued");
    R5900Context upd2 = baseCtx();
    net::onGameUpdate(ram.data(), &upd2, nullptr);
    check(near(F(veh(0) + 0x3f4u), 100.0f) && hurtCb == 0, "D: hurtCar respects shield and skips callback");
    SW(veh(0) + 0x484u, 0u);
    check(net::hurtCar(0, 1, 50.0f), "D: hurtCar queued");
    net::onGameUpdate(ram.data(), &upd2, nullptr);
    check(near(F(veh(0) + 0x3f4u), 50.0f) && hurtCb == 0, "D: hurtCar does final damage after shield");
    net::setDamageCallback({});
    net::endMatch();
}

static void testShowRelicAndObject()
{
    uint32_t kinds[1] = {0x20u};
    begin(1, kinds);
    priorRelicFxCreates = 0;
    priorRelicFxKills = 0;
    lastRelicFxKind = 0;
    lastRelicFxArgsOk = false;
    forceZeroRelicFx = false;
    R5900Context upd = baseCtx();
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: showRelic accepts valid state");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 1 && lastRelicFxKind == 0x46u, "D: lying relic draws its particle");
    check(near(lastRelicFxX, 1.0f) && near(lastRelicFxY, 2.0f) && near(lastRelicFxZ, 15.0f),
          "D: relic particle sits above the relic position");
    check(near(lastRelicFxScale, 1.0f), "D: lying relic uses full scale");
    check(lastRelicFxArgsOk, "D: relic particle call has identity matrix, zero args and aligned stack");
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: repeated showRelic keeps state");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 1 && priorRelicFxKills == 0, "D: unchanged relic does not recreate its particle");
    for (int i = 0; i < 11; ++i)
        net::onRuleStep(ram.data(), GAME);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 1 && priorRelicFxKills == 0, "D: relic particle refreshes only after 12 steps");
    net::onRuleStep(ram.data(), GAME);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 2 && priorRelicFxKills == 1, "D: relic particle refreshes after 12 steps");
    check(net::showRelic(3, 1, 1, 2, 3, 0.0f), "D: appearing relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 3 && priorRelicFxKills == 2, "D: state change replaces the relic particle");
    check(near(lastRelicFxScale, 0.35f), "D: appearing relic starts small");
    check(net::showRelic(3, 3, 1, 2, 3, 0.0f), "D: leaving relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    const float expectedLeaving = ((net::ruleStep() / 8u) & 1u) != 0u ? 0.90f : 0.55f;
    check(near(lastRelicFxScale, expectedLeaving), "D: leaving relic pulses");
    check(net::showRelic(3, 4, 1, 2, 3, 0.5f), "D: vanishing relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(near(lastRelicFxScale, 0.575f), "D: vanishing relic shrinks with part");
    check(net::showRelic(3, 7, 1, 2, 3, 0.5f), "D: flying relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(near(lastRelicFxScale, 0.70f), "D: flying relic grows with part");
    // Multiple relics draw independently; hiding one keeps the other.
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f) && net::showRelic(4, 2, 5, 0, 0, 0.0f), "D: two relics accepted");
    int createsBefore = priorRelicFxCreates, killsBefore = priorRelicFxKills;
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore + 2 && priorRelicFxKills == killsBefore + 1,
          "D: two relics create their particles");
    check(net::showRelic(3, 5, 1, 2, 3, 0.5f), "D: hide first relic");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxKills == killsBefore + 2 && priorRelicFxCreates == createsBefore + 2,
          "D: hiding one relic keeps the other particle");
    check(net::showRelic(4, 5, 5, 0, 0, 0.0f), "D: hide second relic");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    // A slot that is no longer called hides after the stale window.
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: stale relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    createsBefore = priorRelicFxCreates;
    killsBefore = priorRelicFxKills;
    for (int i = 0; i < 31; ++i)
        net::onRuleStep(ram.data(), GAME);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore && priorRelicFxKills == killsBefore + 1,
          "D: stale relic hides after 30 steps");
    // endMatch and startMatch hide the old particle; the next frame kills it.
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: endMatch relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    createsBefore = priorRelicFxCreates;
    killsBefore = priorRelicFxKills;
    net::endMatch();
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore && priorRelicFxKills == killsBefore + 1,
          "D: endMatch kills the relic particle on the next update");
    begin(1, kinds);
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: startMatch relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    createsBefore = priorRelicFxCreates;
    killsBefore = priorRelicFxKills;
    net::MatchCar cars[8];
    cars[0] = net::MatchCar{true, 0x20u, net::Owner::Other};
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "D: startMatch again");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore && priorRelicFxKills == killsBefore + 1,
          "D: startMatch kills the old relic particle on the next update");
    // A level load resets the particle system; drop the old handle without killing an unrelated effect.
    begin(1, kinds);
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: level load relic accepted");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    createsBefore = priorRelicFxCreates;
    killsBefore = priorRelicFxKills;
    R5900Context load = baseCtx();
    SET_GPR_U32(&load, 4, GAME);
    callHook(0x12f258u, load);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore && priorRelicFxKills == killsBefore,
          "D: level load drops the old relic handle without killing");
    // Handle 0 cannot be killed by particleKillFx; drop it and create the next handle normally.
    begin(1, kinds);
    forceZeroRelicFx = true;
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: zero-handle relic accepted");
    createsBefore = priorRelicFxCreates;
    killsBefore = priorRelicFxKills;
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore + 1 && priorRelicFxKills == killsBefore,
          "D: zero-handle particle is created");
    check(net::showRelic(3, 5, 1, 2, 3, 0.5f), "D: zero-handle relic hidden");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxKills == killsBefore, "D: handle 0 is dropped without a kill call");
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: zero-handle relic shown again");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == createsBefore + 2 && priorRelicFxKills == killsBefore,
          "D: next relic particle uses a killable handle");
    check(!net::showRelic(-1, 2, 0, 0, 0, 0), "D: showRelic rejects relic -1");
    // Object table at 0x426720: entries of type 8 (word +0 == 8), health at +4.
    uint32_t interactive = 0x00490000u;
    SW(0x426720u, interactive);
    SW(interactive, 8u);
    SW(interactive + 4u, 100u);
    SW(0x100000u + 0x1b3db4u, 1u);
    // No scan happened in this synthetic boot; breakObject returns false rather than guessing.
    check(!net::breakObject(0), "D: breakObject without scanned objects returns false");
    net::endMatch();
}

int main()
{
    // Register the stand-ins before install so rememberPrior keeps them.
    reg.registerFunction(0x12f258u, [](uint8_t *, R5900Context *, Runtime *) {});
    reg.registerFunction(0x1ad208u, &priorTakeHit);
    reg.registerFunction(0x1b72f0u, &priorCreate);
    reg.registerFunction(0x1b0560u, &priorSetFire);
    reg.registerFunction(0x14ba40u, &priorLock);
    reg.registerFunction(0x142d98u, &priorDispatch);
    reg.registerFunction(0x14dae0u, &priorUpdate);
    reg.registerFunction(0x11a488u, &priorAxle);
    reg.registerFunction(0x1b9b68u, &priorDetonate);
    reg.registerFunction(0x1e67d0u, &priorParticleCreateFx);
    reg.registerFunction(0x1e70b0u, &priorParticleKillFx);
    net::install(reg);
    testA1();
    testA2();
    testA3();
    testA4();
    testA5();
    testA6();
    testSparse();
    testD();
    testShowRelicAndObject();
    if (generatedDetonate != 1) check(false, "D: generated detonate was called");
    if (failures)
    {
        std::fprintf(stderr, "%d hook checks failed\n", failures);
        return 1;
    }
    std::printf("net hook checks passed\n");
    return 0;
}
'''


def compiler():
    cxx = os.environ.get("CXX") or shutil.which("g++")
    if cxx:
        return cxx
    for candidate in (ROOT.parent / "kit" / "ucrt64" / "bin" / "g++.exe",
                      ROOT.parent / "kit" / "mingw64" / "bin" / "g++.exe"):
        if candidate.exists():
            return str(candidate)
    return None


class NetHookTests(unittest.TestCase):
    def test_hooks_native(self):
        cxx = compiler()
        if not cxx:
            self.skipTest("no C++ compiler found")
        source = HOOKS_CPP.read_text(encoding="utf-8")
        names = sorted(set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*_0x[0-9A-Fa-f]+)\b", source)))
        with tempfile.TemporaryDirectory(prefix="tmb_net_hooks_") as td:
            tmp = Path(td)
            (tmp / "tmb_net_hooks.cpp").write_text(source, encoding="utf-8")
            shutil.copyfile(HOOKS_H, tmp / "tmb_net_hooks.h")
            (tmp / "tmb_port.h").write_text(STUB_PORT, encoding="utf-8")
            (tmp / "tmb_native_blocks.h").write_text(STUB_NATIVE_BLOCKS, encoding="utf-8")
            (tmp / "tmb_original.h").write_text(STUB_ORIGINAL, encoding="utf-8")
            (tmp / "tmb_rules.h").write_text(STUB_RULES, encoding="utf-8")
            (tmp / "tmb_functions.h").write_text(
                "#pragma once\n#include \"tmb_port.h\"\n"
                + "".join(f"void {name}(uint8_t *, R5900Context *, Runtime *);\n" for name in names),
                encoding="utf-8")
            harness_defined = {"DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68"}
            (tmp / "stub_funcs.cpp").write_text(
                "#include \"tmb_port.h\"\n"
                + "".join(f"void {name}(uint8_t *, R5900Context *, Runtime *) {{}}\n"
                          for name in names if name not in harness_defined),
                encoding="utf-8")
            (tmp / "harness.cpp").write_text(HARNESS, encoding="utf-8")
            exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
            cmd = [cxx, "-std=c++20", "-O0", "-w", "-I", str(tmp),
                   str(tmp / "tmb_net_hooks.cpp"), str(tmp / "stub_funcs.cpp"), str(tmp / "harness.cpp"),
                   "-o", str(exe)]
            built = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, f"compile failed\n{built.stdout}\n{built.stderr}")
            ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
            self.assertEqual(ran.returncode, 0, f"hook tests failed\n{ran.stdout}\n{ran.stderr}")
            self.assertIn("net hook checks passed", ran.stdout)


if __name__ == "__main__":
    unittest.main()
