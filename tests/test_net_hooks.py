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
#include <string>
#include <unordered_map>
#include <vector>
#include <cstddef>
struct R5900Context { uint32_t r[32] = {}; uint32_t pc = 0; float f[32] = {};
    uint64_t cycleLimit = ~0ull; uint32_t noStop = 0, inPlace = 0, stopDue = 0, outcall = 0, leaving = 0; };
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
    inline bool &tamedFlag() { static bool tamed = false; return tamed; }
    inline bool tamed() { return tamedFlag(); }
    inline void setTamed(bool value) { tamedFlag() = value; }
}
'''

HARNESS = r'''
#include "tmb_net_hooks.h"
#include "tmb_rules.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>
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
static void H16(uint32_t a, uint16_t v) { std::memcpy(ram.data() + (a & 0x1ffffffu), &v, 2); }

struct OverlayFontCall
{
    uint32_t r = 0, g = 0, b = 0, a = 0;
    int32_t width = 0, height = 0, x = 0, y = 0;
    std::string text;
};
static std::vector<OverlayFontCall> overlayCalls;
static uint32_t ovR = 0, ovG = 0, ovB = 0;
static int32_t ovW = 0, ovH = 0, ovX = 0, ovY = 0;
static uint8_t lastFontAlpha = 0x80;
static bool overlayAnchorOn = false;
namespace tmb::widescreen
{
    float hudSide() { return 0.0f; }
}
namespace tmb::twod
{
    void setOverlayText(bool on) { overlayAnchorOn = on; }
    void overlayBox(float, float, float, float, uint32_t) {}
}
void fontSetColor__Fiiii_0x1c4258(uint8_t *rdram, R5900Context *c, Runtime *)
{
    check(c->r[4] == 1u, "R6: overlay uses HUD message font 1");
    ovR = c->r[5]; ovG = c->r[6]; ovB = c->r[7];
    rdram[(0x504540u + 32u * c->r[4] + 0x1bu) & 0x1ffffffu] = 0x80; // fontSetColor fixes alpha to 0x80
}
void fontSetColorGifTag__Fi_0x1c4118(uint8_t *rdram, R5900Context *c, Runtime *)
{
    lastFontAlpha = rdram[(0x504540u + 32u * c->r[4] + 0x1bu) & 0x1ffffffu];
}
void fontSetCharSizesInSubPixels__Fiiiii_0x1c4700(uint8_t *, R5900Context *c, Runtime *)
{
    check(c->r[4] == 1u, "R6: overlay sizes font 1");
    ovW = static_cast<int32_t>(c->r[5]); ovH = static_cast<int32_t>(c->r[6]);
    check(static_cast<int32_t>(c->r[7]) == 16 && static_cast<int32_t>(c->r[8]) == 16, "R6: overlay HUD message spacing");
}
void fontSetCursorAtSubPixel__Fiii_0x1c47b8(uint8_t *, R5900Context *c, Runtime *)
{
    check(c->r[4] == 1u, "R6: overlay cursor font 1");
    ovX = static_cast<int32_t>(c->r[5]); ovY = static_cast<int32_t>(c->r[6]);
}
void fontSpritePrint__FiPc_0x1c47d8(uint8_t *rdram, R5900Context *c, Runtime *)
{
    check(c->r[4] == 1u, "R6: overlay print font 1");
    const char *p = reinterpret_cast<const char *>(rdram + (c->r[5] & 0x1ffffffu));
    overlayCalls.push_back(OverlayFontCall{ovR, ovG, ovB, lastFontAlpha, ovW, ovH, ovX, ovY, std::string(p)});
}

// Stand-ins for the originals. They are put in the registry before install() so tmb::net keeps them as prior.
static std::function<void(uint8_t *, R5900Context *, Runtime *)> f_takeHit, f_createWeapon, f_lockOn, f_dispatchHit,
    f_updateSpecial, f_collisAxle, f_detonate, f_setFire;
static int priorTakeDamage[8];
static int priorCreateSlot = 0;
static uint32_t lastCreateTarget = 0u, lastCreatePoint = 0u;
static int priorLockCone = 0;
static int priorDispatchDamage = -1;
static int priorDetonateCount = 0;
static int priorSetFireCount = 0;
static float f_takeHealthBefore = 0.0f;
static int priorRelicFxCreates = 0;
static uint32_t lastRelicFxHandle = 0;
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
    if (B(vehicle + 0x484u) == 1u) damage = 0;
    // Models of the original's pre-frozen rules used by the frozen counter tests.
    uint32_t attackerVehicle = 0u;
    const uint32_t attackerId = getRegU32(c, 7);
    if (attackerId != 0u)
        for (int i = 0; i < 8; ++i)
            if (W(veh(i) + 0x20b0u) == attackerId) { attackerVehicle = veh(i); break; }
    if (attackerVehicle != 0u && W(attackerVehicle + 0x580u) == 2u && W(vehicle + 0x580u) == 2u)
    {
        const uint32_t ai = W(vehicle + 0x2004u);
        if ((ai != 0u && W(ai + 0x598u) == 0u) || W(GAME + 0x150568u) == 0u)
            damage = 0;
        else
            damage /= 2;
    }
    const uint32_t kind = W(vehicle + 0x20a8u);
    const uint32_t level = W(GAME + 0x1b3db0u);
    if (kind == 0x1e0u && W(vehicle + 0x580u) == 2u && level == 0xeu &&
        (static_cast<int32_t>(W(vehicle + 0x3f8u)) > 0 || static_cast<int32_t>(W(vehicle + 0x3fcu)) > 0 ||
         static_cast<int32_t>(W(vehicle + 0x400u)) > 0 || static_cast<int32_t>(W(vehicle + 0x404u)) > 0))
        damage = 0;
    if (kind == 0x220u && level == 0x14u && attackerId == 0u && B(vehicle + 0x475u) == 0u)
        damage = 0;
    priorTakeDamage[static_cast<int>((vehicle - GAME) / STRIDE)] = damage;
    float h = F(vehicle + 0x3f4u) - static_cast<float>(damage);
    if (h < 0.0f) h = 0.0f;
    SF(vehicle + 0x3f4u, h);
}
static void priorCreate(uint8_t *, R5900Context *c, Runtime *)
{
    lastCreateTarget = getRegU32(c, 7);
    lastCreatePoint = getRegU32(c, 8);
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
    SW(w + 0x20u, W(vehicle + 0x2504u)); // InitWeapon copies the owner's salvo stamp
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
static void priorDetonate(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_detonate) { f_detonate(r, c, rt); return; }
    ++priorDetonateCount;
}
static void priorSetFire(uint8_t *, R5900Context *, Runtime *)
{
    if (f_setFire) return;
    ++priorSetFireCount;
}
static int priorAiInputs = 0, priorPauseRT = 0, priorReturnToShell = 0, priorCheckHealth = 0, priorShellPaused = 0,
    priorFilmClutter = 0, priorVehicleUpdate = 0, priorUpdateWeapons = 0, priorResolveCollisions = 0;
static uint32_t lastReturnReason = 0xffffffffu, lastReturnDelay = 0xffffffffu;
static std::function<void(uint8_t *, R5900Context *, Runtime *)> f_playerUpdateInputs;
static std::function<void(uint8_t *, R5900Context *, Runtime *)> f_weaponHD;
static void priorAiInputsFn(uint8_t *, R5900Context *, Runtime *) { ++priorAiInputs; }
static void priorPauseRTFn(uint8_t *, R5900Context *, Runtime *) { ++priorPauseRT; }
static void priorReturnToShellFn(uint8_t *, R5900Context *c, Runtime *)
{
    ++priorReturnToShell;
    lastReturnReason = getRegU32(c, 4);
    lastReturnDelay = getRegU32(c, 5);
}
static void priorCheckHealthFn(uint8_t *, R5900Context *, Runtime *) { ++priorCheckHealth; }
static void priorShellPausedFn(uint8_t *, R5900Context *, Runtime *) { ++priorShellPaused; }
static void priorFilmClutterFn(uint8_t *, R5900Context *, Runtime *) { ++priorFilmClutter; }
static void priorVehicleUpdateFn(uint8_t *, R5900Context *, Runtime *) { ++priorVehicleUpdate; }
static void priorUpdateWeaponsFn(uint8_t *, R5900Context *, Runtime *) { ++priorUpdateWeapons; }
static void priorResolveCollisionsFn(uint8_t *, R5900Context *, Runtime *) { ++priorResolveCollisions; }
static void priorPlayerUpdateInputs(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_playerUpdateInputs)
        f_playerUpdateInputs(r, c, rt);
}
static void priorWeaponHD(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_weaponHD)
        f_weaponHD(r, c, rt);
}
static uint32_t cameraPov = ~0u, cameraView = ~0u;
void SetCameraPOV__6Camerai10_cameraPOV_0x113180(uint8_t *, R5900Context *c, Runtime *)
{
    cameraView = getRegU32(c, 5), cameraPov = getRegU32(c, 6);
}
static uint32_t relicFx(uint32_t handle) { return 0x687f00u + handle * 0x2e80u; }
static void priorParticleCreateFx(uint8_t *r, R5900Context *c, Runtime *)
{
    ++priorRelicFxCreates;
    const uint32_t pos = getRegU32(c, 4), sp = getRegU32(c, 29);
    lastRelicFxKind = getRegU32(c, 5);
    lastRelicFxX = F(pos);
    lastRelicFxY = F(pos + 4u);
    lastRelicFxZ = F(pos + 8u);
    lastRelicFxScale = c->f[12] * 4.0f;
    lastRelicFxArgsOk = (sp & 0xfu) == 0u && getRegU32(c, 6) == 0u && c->f[13] == 0.0f;
    uint32_t handle = forceZeroRelicFx ? 0u : 1u;
    forceZeroRelicFx = false;
    while (handle < 64u && W(relicFx(handle) + 0x2dbcu) != 0u)
        ++handle;
    SW(relicFx(handle) + 0x2dbcu, lastRelicFxKind);
    SET_GPR_U32(c, 2, handle);
    lastRelicFxHandle = handle;
    (void)r;
}
static void priorParticleKillFx(uint8_t *, R5900Context *c, Runtime *)
{
    ++priorRelicFxKills;
    SW(relicFx(getRegU32(c, 4)) + 0x2dbcu, 0u);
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
    check(net::setHold(false), "A8: setHold(false) after startMatch");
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

static std::function<void(uint8_t *, R5900Context *, Runtime *)> f_skillHd, f_initWeapon, f_gasCan;
static bool gasCanMessageDropped = false;
static void priorSkillHd(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_skillHd) f_skillHd(r, c, rt);
}
static void priorInitWeapon(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_initWeapon) { f_initWeapon(r, c, rt); return; }
    const uint32_t weapon = getRegU32(c, 4);
    if (weapon != 0u && W(weapon + 0x14u) == 0x15u)
    {
        const uint32_t target = W(weapon + 0x114u);
        if (target != 0u) { SW(target + 0x24b8u, 1u); SW(target + 0x24bcu, 1u); }
    }
}
static void priorGasCan(uint8_t *r, R5900Context *c, Runtime *rt)
{
    if (f_gasCan) { f_gasCan(r, c, rt); return; }
    const uint32_t weapon = getRegU32(c, 4);
    if (weapon != 0u) SW(weapon + 0x8u, 30u); // GAS_CAN_CHARGEUP_DAMAGE
    R5900Context a = baseCtx();
    SET_GPR_U32(&a, 4, GAME);
    SET_GPR_U32(&a, 5, 0x36u);
    SET_GPR_U32(&a, 6, 1u);
    SET_GPR_U32(&a, 7, 0u);
    SET_GPR_U32(&a, 31, 0x00123500u);
    gasCanMessageDropped = false;
    reg.funcs.at(0x112358u)(r, &a, rt);
    if (a.pc == 0x00123500u) gasCanMessageDropped = true; // AddMessage hook returned to its caller
}

static void callHook(uint32_t address, R5900Context &c);

// A configured match with all eight cars loaded by the game: player car in game slot 0, the other seven as the
// game's AI cars (slots 1..7 in AI list order), each with its own driver and AI record. InitPlayers binds them.
static void beginRoles(const net::MatchCar cars[8], int mine)
{
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    check(net::startMatch(cars, mine, "SUBURB", "deathmatch"), "roles: startMatch");
    net::setHold(false);
    net::onRuleStep(ram.data(), GAME);
    SW(GAME + 0x1b3db4u, 8u);
    SW(0x4fad28u, SHELL);
    SW(SHELL + 0x1a360u, 1u);
    SW(SHELL + 0x1a368u, 7u);
    for (int i = 0; i < 8; ++i)
    {
        priorTakeDamage[i] = 0;
        SW(veh(i) + 0x20b0u, 0x1000u + static_cast<uint32_t>(i));
        setupCar(i, cars[i].kind, net::Owner::None, 0.0f, 0.0f, 0.0f, 0x1000u + static_cast<uint32_t>(i));
    }
    SW(GAME + 0x1b28b0u, veh(0)); // game player vehicle
    // The game's AI list, 7 cars, as the match asks for them: bots first, the highest number first, then the rest.
    {
        int n = 0;
        const auto add = [&](int i) { SW(GAME + 0x1b28c0u + 4u * static_cast<uint32_t>(n++), veh(i)); };
        const int self = mine >= 0 ? mine : 0;
        const auto bot = [&](int i) { return cars[i].owner == net::Owner::MyBot || cars[i].owner == net::Owner::HostBot; };
        for (int i = 7; i >= 0; --i) if (i != self && cars[i].used && bot(i)) add(i);
        for (int i = 0; i < 8; ++i) if (i != self && !(cars[i].used && bot(i))) add(i);
    }
    SW(GAME + 0x1b3dc4u, 7u);
    SW(GAME + 0x1b3dc0u, 7u);
    // Loaded roles as SetPlayerCar/SetAICar leave them: player car +0x2000 = combos[0], +0x2004 and +0x2008 = 0;
    // AI car i: +0x2000 = 0, +0x2004 = aiRecords[i-1], +0x2008 = drivers[i-1].
    SW(veh(0) + 0x2000u, GAME + 0x140a00u);
    SW(veh(0) + 0x2004u, 0u);
    SW(veh(0) + 0x2008u, 0u);
    SW(veh(0) + 0x580u, 1u);
    SW(veh(0) + 0x20b4u, 0u);
    SW(veh(0) + 0x20bcu, 1u);
    SW(veh(0) + 0x20c0u, 0u);
    for (int i = 1; i < 8; ++i)
    {
        SW(veh(i) + 0x2000u, 0u);
        SW(veh(i) + 0x2004u, GAME + 0x142990u + static_cast<uint32_t>(i - 1) * 0x620u);
        SW(veh(i) + 0x2008u, GAME + 0x1466d0u + static_cast<uint32_t>(i - 1) * 0x2c0u);
        SW(veh(i) + 0x580u, 2u);
        SW(veh(i) + 0x20b4u, 3u);
        SW(veh(i) + 0x20bcu, 0u);
        SW(veh(i) + 0x20c0u, 3u);
    }
    for (uint32_t off = 0; off < 7u * 0x620u; off += 4u)
        SW(GAME + 0x142990u + off, 0x5a000000u + off); // AI record block pattern: must stay whole
    priorCreateSlot = 0;
    priorLockCone = 0;
    priorDispatchDamage = -1;
    priorDetonateCount = 0;
    priorSetFireCount = 0;
    R5900Context ip = baseCtx();
    SET_GPR_U32(&ip, 4, SHELL);
    callHook(0x15eeb0u, ip);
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
    setupCar(1, 0x40u, net::Owner::None, 0, 0, 0, 0x1001u); // A3: loaded kind must match addCar's kind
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
    check(priorRelicFxCreates == 1 && lastRelicFxKind == 0x30u, "D: lying relic draws its particle");
    check(near(lastRelicFxX, 1.0f) && near(lastRelicFxY, 2.0f) && near(lastRelicFxZ, 15.0f),
          "D: relic particle sits above the relic position");
    check(near(lastRelicFxScale, 1.0f), "D: lying relic uses full scale");
    check(lastRelicFxArgsOk, "D: relic particle call has no matrix, no size and an aligned stack");
    check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: repeated showRelic keeps state");
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 1 && priorRelicFxKills == 0, "D: unchanged relic does not recreate its particle");
    for (int i = 0; i < 100; ++i)
    {
        check(net::showRelic(3, 2, 1, 2, 3, 0.5f), "D: relic told again");
        net::onRuleStep(ram.data(), GAME);
        net::onGameUpdate(ram.data(), &upd, nullptr);
    }
    check(priorRelicFxCreates == 1 && priorRelicFxKills == 0, "D: a lying relic keeps its one effect");
    // Its effect ended by itself and the place went to a missile's trail: that one is left alone.
    SW(relicFx(lastRelicFxHandle) + 0x2dbcu, 2u);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates == 2 && priorRelicFxKills == 0 && W(relicFx(1) + 0x2dbcu) == 2u, "D: another effect in the relic's old place is not stopped");
    const auto shown = [&](int state, float part) { check(net::showRelic(3, state, 1, 2, 3, part), "D: relic state accepted"); net::onGameUpdate(ram.data(), &upd, nullptr); return lastRelicFxScale; };
    check(near(shown(1, 0.0f), 0.5f) && priorRelicFxKills == 1, "D: an appearing relic starts small, in place of the old one");
    check(near(shown(1, 1.0f), 1.0f), "D: and grows");
    check(near(shown(3, 0.0f), 0.75f), "D: a leaving relic is smaller");
    check(near(shown(4, 1.0f), 0.25f), "D: a vanishing one smaller still");
    check(near(shown(7, 0.5f), 0.75f), "D: a flying one by its way");
    shown(5, 0.0f);
    check(priorRelicFxCreates - priorRelicFxKills == 1, "D: hidden: stopped");
    // All twelve: only the four nearest to our car have an effect.
    int before = priorRelicFxCreates - priorRelicFxKills;
    for (int i = 0; i < 12; ++i)
        net::showRelic(i, 2, static_cast<float>(1000 - 50 * i), 0, 0, 0.0f);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates - priorRelicFxKills == before + 4, "D: four of twelve relics shown");
    for (int i = 0; i < 31; ++i)
        net::onRuleStep(ram.data(), GAME);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates - priorRelicFxKills == before, "D: relics not told of for 30 steps are gone");
    net::showRelic(3, 2, 1, 2, 3, 0.5f);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    net::endMatch();
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxCreates - priorRelicFxKills == before, "D: endMatch stops them on the next update");
    // A level load resets the particle system; drop the old handle without stopping an unrelated effect.
    begin(1, kinds);
    net::showRelic(3, 2, 1, 2, 3, 0.5f);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    const int kills = priorRelicFxKills;
    R5900Context load = baseCtx();
    SET_GPR_U32(&load, 4, GAME);
    callHook(0x12f258u, load);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxKills == kills, "D: level load drops the old relic handle without killing");
    // Handle 0: particleKillFx ignores it, so it gets a life that is over.
    begin(1, kinds);
    SW(relicFx(0) + 0x2dbcu, 0u);
    forceZeroRelicFx = true;
    net::showRelic(3, 2, 1, 2, 3, 0.5f);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(lastRelicFxHandle == 0u, "D: effect 0 made");
    net::showRelic(3, 5, 1, 2, 3, 0.5f);
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(priorRelicFxKills == kills && (W(relicFx(0) + 0x2d70u) & 4u) != 0u, "D: effect 0 ends by its life");
    for (uint32_t h = 0; h < 64u; ++h)
        SW(relicFx(h) + 0x2dbcu, 0u);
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

static bool aiRecordsPattern()
{
    for (uint32_t off = 0; off < 7u * 0x620u; off += 4u)
        if (W(GAME + 0x142990u + off) != 0x5a000000u + off)
            return false;
    return true;
}

static void testR4A1()
{
    // A1: every hook that skips its original returns straight to its caller (pc == ra).
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    SW(GAME + 0x1b28b0u, veh(0));
    SW(GAME + 0x1b28c0u, veh(1));
    SW(GAME + 0x1b3dc0u, 1u);
    SW(GAME + 0x1b3dc4u, 1u);
    {
        R5900Context ip = baseCtx();
        SET_GPR_U32(&ip, 4, SHELL);
        callHook(0x15eeb0u, ip); // InitPlayers: the test match is on, slot 1 is remote
    }
    const uint32_t ra = 0x00123450u;
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 2, 0xdeadbeefu);
        SET_GPR_U32(&c, 4, GAME + 0x190c20u);
        SET_GPR_U32(&c, 5, 0x11u);
        SET_GPR_U32(&c, 6, veh(1));
        callHook(0x1b72f0u, c);
        check(getRegU32(&c, 2) == 0u && c.pc == ra, "A1: D6 refusal returns to the caller (pc == ra)");
    }
    uint8_t in[18];
    for (int i = 0; i < 18; ++i) in[i] = static_cast<uint8_t>(0x30 + i);
    check(net::setCarInputs(1, in), "A1: remote inputs set");
    for (int i = 0; i < 18; ++i) SB(veh(1) + 0x584u + i, 0);
    const uint32_t skipAddrs[3] = {0x1af4c0u, 0x1a90b8u, 0x156810u}; // combos, frozen pad, player inputs
    for (uint32_t addr : skipAddrs)
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 4, veh(1));
        callHook(addr, c);
        check(c.pc == ra, "A1: remote skip hook returns to the caller (pc == ra)");
    }
    bool same = true;
    for (int i = 0; i < 18; ++i) same = same && B(veh(1) + 0x584u + i) == in[i];
    check(same, "A1: remote player inputs copied");
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        callHook(0x155318u, c); // UpdatePickups online
        check(c.pc == ra, "A1: online UpdatePickups skip returns to the caller");
    }
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        callHook(0x133ed8u, c); // gameGetStartPoint after the match started
        check(c.pc == ra, "A1: gameGetStartPoint skip returns to the caller");
    }
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        callHook(0x12b418u, c); // fodderRespawn online
        check(c.pc == ra, "A1: online fodderRespawn skip returns to the caller");
    }
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 7, 3u);
        callHook(0x112358u, c); // AddMessage with view 3 while a remote car exists
        check(c.pc == ra, "A1: remote AddMessage skip returns to the caller");
    }
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 4, GAME + 0x1abe50u + 3u * 0xa00u + 0x7e4u);
        SET_GPR_U32(&c, 5, veh(1));
        callHook(0x1867c0u, c); // good sound for remote view 3
        check(c.pc == ra, "A1: remote good-sound skip returns to the caller");
    }
    check(net::setRelic(0, 1), "A1: Defiance on the local car");
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 4, veh(0));
        callHook(0x1b0560u, c); // SetCarOnFire refused by Defiance
        check(c.pc == ra, "A1: Defiance fire skip returns to the caller");
    }
    net::setRelic(0, -1);
    net::setDeathCallback([](int) { return false; });
    SF(veh(0) + 0x3f4u, 0.0f);
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 4, veh(0));
        callHook(0x1ae2f0u, c); // refused blow-up
        check(c.pc == ra && near(F(veh(0) + 0x3f4u), 1.0f), "A1: refused blow-up returns to the caller");
    }
    net::setDeathCallback({});
    {
        const uint32_t cs = csOf(1);
        SB(cs + 0xcu, 0);
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, ra);
        SET_GPR_U32(&c, 4, GAME + 0x19be40u);
        SET_GPR_U32(&c, 5, veh(1));
        SET_GPR_U32(&c, 6, cs);
        callHook(0x155c10u, c); // hidden pickup
        check(c.pc == ra, "A1: hidden pickup skip returns to the caller");
        SB(cs + 0xcu, 1);
        net::setPickupCallback([](int, int, int) { return false; });
        R5900Context c2 = baseCtx();
        SET_GPR_U32(&c2, 31, ra);
        SET_GPR_U32(&c2, 4, GAME + 0x19be40u);
        SET_GPR_U32(&c2, 5, veh(1));
        SET_GPR_U32(&c2, 6, cs);
        callHook(0x155c10u, c2); // refused pickup
        check(c2.pc == ra, "A1: refused pickup returns to the caller");
        net::setPickupCallback({});
    }
    {
        SW(veh(0) + 0x20a8u, 0x180u); // Warthog while UpdateSpecial runs: flame-miss skip
        SW(veh(0) + 0x23bcu, 1u);
        SW(veh(0) + 0x23c0u, 90u);
        int skipped = 0;
        f_updateSpecial = [&](uint8_t *r, R5900Context *, Runtime *) {
            for (int i = 0; i < 12; ++i)
            {
                R5900Context d = baseCtx();
                SET_GPR_U32(&d, 31, 0x00123470u);
                SET_GPR_U32(&d, 4, 0x426720u);
                SET_GPR_U32(&d, 5, 0x001e0000u);
                SET_GPR_U32(&d, 6, 1u);
                SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
                SET_GPR_U32(&d, 8, 0x1001u);
                reg.funcs.at(0x142d98u)(r, &d, nullptr);
                if (d.pc == 0x00123470u) ++skipped;
            }
        };
        R5900Context du = baseCtx();
        SET_GPR_U32(&du, 5, veh(0));
        callHook(0x14dae0u, du);
        f_updateSpecial = {};
        check(skipped >= 1, "A1: Warthog flame-miss skip returns to the caller");
    }
    {
        SW(veh(0) + 0x20a8u, 0x20u);
        SW(veh(0) + 0x23bcu, 0u);
        SW(GAME + 0x1b3decu, 0x1001u);
        check(net::setRelic(0, 11), "A1: Blitzkrieg on the local car");
        const uint32_t w = GAME + 0x190c20u + 0xa0u + 7u * 0x1c0u;
        SW(w + 0x14u, 0x11u);
        SW(w + 0x110u, veh(0));
        SW(w + 0x8u, 10u);
        SW(w + 0x130u, 0u);
        int directPc = 0;
        priorDispatchDamage = -1;
        f_weaponHD = [&](uint8_t *, R5900Context *, Runtime *) {
            R5900Context d = baseCtx();
            SET_GPR_U32(&d, 31, 0x00123480u);
            SET_GPR_U32(&d, 4, 0x426720u);
            SET_GPR_U32(&d, 5, 0x001e0000u);
            SET_GPR_U32(&d, 6, 10u);
            SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
            SET_GPR_U32(&d, 8, 0x1001u);
            reg.funcs.at(0x142d98u)(ram.data(), &d, nullptr);
            if (d.pc == 0x00123480u) ++directPc;
        };
        R5900Context wc = baseCtx();
        SET_GPR_U32(&wc, 4, w);
        callHook(0x1b45f0u, wc);
        f_weaponHD = {};
        check(directPc == 1 && priorDispatchDamage == -1, "A1: Blitzkrieg direct-hit skip returns to the caller");
        net::setRelic(0, -1);
    }
    net::endMatch();
}

static void testR4A4()
{
    net::MatchCar cars[8];
    const net::Owner owners[8] = {net::Owner::Mine, net::Owner::Other, net::Owner::MyBot, net::Owner::HostBot,
                                  net::Owner::None, net::Owner::None, net::Owner::None, net::Owner::None};
    for (int i = 0; i < 8; ++i)
        cars[i] = net::MatchCar{true, 0x20u + 0x20u * static_cast<uint32_t>(i), owners[i]};
    beginRoles(cars, 0);
    const uint32_t shared = GAME + 0x140a00u + 0x7e4u;
    check(W(veh(0) + 0x580u) == 1u && W(veh(0) + 0x2000u) == GAME + 0x140a00u && W(veh(0) + 0x2004u) == 0u &&
          W(veh(0) + 0x20b4u) == 0u && W(veh(0) + 0x20bcu) == 1u && net::getCarOwner(0) == net::Owner::Mine,
          "A4: local player car keeps combos[0]");
    check(W(veh(1) + 0x580u) == 1u && W(veh(1) + 0x2000u) == shared && W(veh(1) + 0x2004u) == 0u &&
          W(veh(1) + 0x2008u) == 0u && W(veh(1) + 0x20b4u) == 3u && W(veh(1) + 0x20bcu) == 0u &&
          W(veh(1) + 0x20c0u) == 3u && net::getCarOwner(1) == net::Owner::Other,
          "A4: remote car uses the shared controller record");
    check(W(shared + 0x7b4u) == 0xffffffffu && W(shared) == 0u && W(shared + 4u) == 0u,
          "A4: shared controller is zeroed with pad port -1");
    for (int i = 2; i <= 3; ++i)
        check(W(veh(i) + 0x580u) == 2u && W(veh(i) + 0x2000u) == 0u &&
              W(veh(i) + 0x2004u) == GAME + 0x142990u + static_cast<uint32_t>(i - 1) * 0x620u &&
              W(veh(i) + 0x2008u) == GAME + 0x1466d0u + static_cast<uint32_t>(i - 1) * 0x2c0u &&
              W(veh(i) + 0x20b4u) == 3u && W(veh(i) + 0x20bcu) == 0u && W(veh(i) + 0x20c0u) == 3u,
              "A4: bot car keeps its AI and driver records");
    check(aiRecordsPattern(), "A4: all seven AI records stay whole after InitPlayers");
    check(W(GAME + 0x1b3dc4u) == 2u && W(GAME + 0x1b3dc0u) == 2u && W(GAME + 0x1b28c0u) == veh(3) &&
          W(GAME + 0x1b28c4u) == veh(2) && W(GAME + 0x1b28c8u) == 0u, "A4: AI list keeps only the bot cars");
    check(net::getCarOwner(4) == net::Owner::None && W(veh(4) + 0x580u) == 1u && W(veh(4) + 0x2000u) == shared &&
          W(veh(4) + 0x2004u) == 0u && W(veh(4) + 0x2008u) == 0u,
          "A4: owner None car loads as a remote placeholder");

    // A4/B2: remote player -> MyBot/HostBot -> remote player; saved records come back, g_remote follows.
    check(net::setCarOwner(1, net::Owner::MyBot), "A4: remote player car becomes a bot");
    check(W(veh(1) + 0x580u) == 2u && W(veh(1) + 0x2000u) == 0u && W(veh(1) + 0x2008u) == GAME + 0x1466d0u &&
          W(veh(1) + 0x2004u) == GAME + 0x142990u && W(veh(1) + 0x20b4u) == 3u && W(veh(1) + 0x20bcu) == 0u &&
          W(veh(1) + 0x20c0u) == 3u, "A4: bot gets its saved AI record, driver and view back");
    check(W(GAME + 0x1b3dc4u) == 3u && W(GAME + 0x1b28c8u) == veh(1), "A4: bot added to the AI list");
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, 0x00125000u);
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x1af4c0u, c);
        check(c.pc != 0x00125000u, "B2: setCarOwner to MyBot clears g_remote");
    }
    check(net::setCarOwner(1, net::Owner::HostBot), "A4: MyBot -> HostBot");
    check(W(veh(1) + 0x580u) == 2u && W(veh(1) + 0x2000u) == 0u && W(veh(1) + 0x2004u) == GAME + 0x142990u &&
          W(veh(1) + 0x2008u) == GAME + 0x1466d0u && W(GAME + 0x1b3dc4u) == 3u && W(GAME + 0x1b28c8u) == veh(1) &&
          net::getCarOwner(1) == net::Owner::HostBot, "A4: HostBot keeps its AI record, driver and list place");
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, 0x00125000u);
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x1af4c0u, c);
        check(c.pc != 0x00125000u, "B2: setCarOwner to HostBot clears g_remote");
    }
    check(net::setCarOwner(1, net::Owner::Other), "A4: bot becomes a remote player");
    check(W(veh(1) + 0x580u) == 1u && W(veh(1) + 0x2000u) == shared && W(veh(1) + 0x2004u) == 0u &&
          W(veh(1) + 0x2008u) == 0u && W(veh(1) + 0x20b4u) == 3u && W(veh(1) + 0x20bcu) == 0u &&
          W(GAME + 0x1b3dc4u) == 2u && W(GAME + 0x1b28c8u) == 0u,
          "A4: remote player gets the shared controller; AI list drops the car");
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, 0x00125000u);
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x1af4c0u, c);
        check(c.pc == 0x00125000u, "B2: Other is remote again");
    }

    // A2/A3: addCar restores the interactive id for every owner and refuses another kind.
    const net::Owner addOwners[4] = {net::Owner::Other, net::Owner::MyBot, net::Owner::HostBot, net::Owner::Mine};
    const int addEntries[4] = {1, 2, 3, 0};
    for (int k = 0; k < 4; ++k)
    {
        const int entry = addEntries[k];
        const uint32_t kind = cars[entry].kind;
        check(net::removeCar(entry), "A2: removeCar");
        check(W(GAME + 0x1b3de8u + 4u * static_cast<uint32_t>(entry)) == 0u, "A2: removeCar clears the interactive id");
        check(!net::addCar(entry, kind + 0x20u, addOwners[k]), "A3: addCar refuses another kind than the loaded one");
        check(W(veh(entry) + 0x580u) == 0u && W(veh(entry) + 0x20a8u) == kind, "A3: a refused addCar changes nothing");
        check(net::addCar(entry, kind, addOwners[k]), "A2: addCar with the loaded kind");
        check(W(GAME + 0x1b3de8u + 4u * static_cast<uint32_t>(entry)) == 0x1000u + static_cast<uint32_t>(entry),
              "A2: addCar restores the interactive id for every owner");
    }
    check(W(veh(0) + 0x580u) == 1u && W(veh(0) + 0x2000u) == GAME + 0x140a00u && W(veh(0) + 0x2004u) == 0u &&
          W(veh(0) + 0x2008u) == 0u && W(veh(0) + 0x20b4u) == 0u && W(veh(0) + 0x20bcu) == 1u,
          "A4: Mine addCar restores the loaded player role");
    check(!net::addCar(0, 0x40u, net::Owner::Mine), "A3: active addCar with another kind refused");
    check(W(veh(0) + 0x20a8u) == 0x20u && W(veh(0) + 0x580u) == 1u, "A3: active kind stays unchanged");
    check(!net::addCar(1, 0x80u, net::Owner::Other), "A3: active remote addCar with another kind refused");
    check(W(veh(1) + 0x20a8u) == 0x40u && W(veh(1) + 0x580u) == 1u, "A3: remote kind stays unchanged");
    check(aiRecordsPattern(), "A4: AI records still whole after every role change");
    net::endMatch();
}

static void testR4A5()
{
    net::MatchCar cars[8];
    cars[0] = net::MatchCar{true, 0x20u, net::Owner::Mine};
    cars[1] = net::MatchCar{true, 0x40u, net::Owner::HostBot};
    cars[2] = net::MatchCar{true, 0x60u, net::Owner::MyBot};
    for (int i = 3; i < 8; ++i)
        cars[i] = net::MatchCar{true, 0x20u + 0x20u * static_cast<uint32_t>(i), net::Owner::None};
    beginRoles(cars, 0);
    const uint32_t shared = GAME + 0x140a00u + 0x7e4u;
    check(W(veh(1) + 0x580u) == 2u && W(veh(1) + 0x2000u) == 0u && W(veh(1) + 0x2004u) == GAME + 0x142990u &&
          W(veh(1) + 0x2008u) == GAME + 0x1466d0u, "A5: HostBot stays a state 2 AI car with its records");
    check(W(GAME + 0x1b3dc4u) == 2u && W(GAME + 0x1b28c0u) == veh(2) && W(GAME + 0x1b28c4u) == veh(1),
          "A5: HostBot stays in the AI list");
    uint8_t in[18];
    for (int i = 0; i < 18; ++i) in[i] = static_cast<uint8_t>(0x40 + i);
    check(net::setCarInputs(1, in), "A5: inputs set for HostBot");
    for (int i = 0; i < 18; ++i) SB(veh(1) + 0x584u + i, 0);
    int before = priorAiInputs;
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, 0x00126000u);
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x1014a0u, c);
        bool same = true;
        for (int i = 0; i < 18; ++i) same = same && B(veh(1) + 0x584u + i) == in[i];
        check(c.pc == 0x00126000u && same && priorAiInputs == before,
              "A5: HostBot copies the host's inputs and skips the AI");
        check(W(veh(1) + 0x580u) == 2u && W(veh(1) + 0x2004u) == GAME + 0x142990u &&
              W(veh(1) + 0x2008u) == GAME + 0x1466d0u && W(GAME + 0x1b3dc4u) == 2u,
              "A5: HostBot keeps state 2, AI record and list place after the copy");
    }
    check(net::setCarOwner(1, net::Owner::MyBot), "A5: HostBot becomes MyBot");
    for (int i = 0; i < 18; ++i) SB(veh(1) + 0x584u + i, 0);
    {
        int before2 = priorAiInputs;
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x1014a0u, c);
        check(priorAiInputs == before2 + 1 && B(veh(1) + 0x584u) == 0u, "A5: MyBot runs the game's AI again");
    }
    check(net::setCarOwner(1, net::Owner::Other), "A5: bot becomes a remote player");
    check(W(veh(1) + 0x580u) == 1u && W(veh(1) + 0x2000u) == shared && W(veh(1) + 0x2004u) == 0u &&
          W(veh(1) + 0x2008u) == 0u, "A5: remote player gets the shared controller record");
    bool firstRecord = true;
    for (uint32_t off = 0; off < 0x620u; off += 4u)
        firstRecord = firstRecord && W(GAME + 0x142990u + off) == 0x5a000000u + off;
    check(firstRecord, "A4: the first AI record was never overwritten");
    net::endMatch();
}

static void testR4A6()
{
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    R5900Context init = baseCtx();
    SET_GPR_U32(&init, 4, GAME);
    callHook(0x12f258u, init); // initAfterDbLoad: the game pointer is known, no match
    net::MatchCar cars[8];
    cars[0] = net::MatchCar{true, 0x20u, net::Owner::Mine};
    SW(0x4fad28u, SHELL);
    SW(SHELL + 0x1a364u, 5u);
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "A6: startMatch on the multiplayer page");
    check(W(0x4fb3e0u) == 0u && W(0x4fb1a8u) == 1u && W(0x4fafbcu) == 0u, "A6: startMatch starts the game's own shutters, which make uiMain leave and load; no legal movies");
    check(W(SHELL + 0x1a360u) == 1u && W(SHELL + 0x19da4u) == 0x20u && W(SHELL + 0x1a368u) == 0u &&
          W(SHELL + 0x1a35cu) == 6u && W(SHELL + 0x1a364u) == 0u, "A6: shell settings for the load");

    // A8: startMatch turns the hold on by itself; the freeze hooks skip their originals; placeCar works.
    const int vu = priorVehicleUpdate, rcol = priorResolveCollisions, uw = priorUpdateWeapons;
    {
        R5900Context c = baseCtx(); SET_GPR_U32(&c, 31, 0x00124000u); SET_GPR_U32(&c, 4, veh(0)); callHook(0x1a83a8u, c);
        check(c.pc == 0x00124000u, "A8: frozen car frame returns to the caller");
    }
    {
        R5900Context c = baseCtx(); SET_GPR_U32(&c, 31, 0x00124004u); callHook(0x1335c8u, c);
        check(c.pc == 0x00124004u, "A8: collisions/physics pass skipped while held");
    }
    {
        R5900Context c = baseCtx(); SET_GPR_U32(&c, 31, 0x00124008u); callHook(0x1b1120u, c);
        check(c.pc == 0x00124008u, "A8: weapons update skipped while held");
    }
    check(priorVehicleUpdate == vu && priorResolveCollisions == rcol && priorUpdateWeapons == uw, "A8: hold skips the originals");
    {
        const int pc0 = priorCreateSlot;
        R5900Context upd = baseCtx();
        check(net::fireWeapon(0, 0x11, 3, 0, 0, 0, 0, -1, 30.0f, 0), "A8: fireWeapon queued while held");
        net::onGameUpdate(ram.data(), &upd, nullptr);
        check(priorCreateSlot == pc0, "A8: weapons do not fire while held");
        SW(veh(0) + 0x2104u, 5u);
        check(net::placeCar(0, 1.0f, 2.0f, 3.0f, 0.5f), "A8: placeCar queued while held");
        net::onGameUpdate(ram.data(), &upd, nullptr);
        check(W(veh(0) + 0x2104u) == 0u, "A8: placeCar works while held");
    }
    {
        // A computer car that died (its death sequence leaves state 0) comes back as a computer car.
        R5900Context upd = baseCtx();
        check(net::setCarOwner(1, net::Owner::MyBot), "respawn: car 1 is a bot");
        SW(veh(1) + 0x580u, 0u);
        check(net::placeCar(1, 1.0f, 2.0f, 3.0f, 0.5f), "respawn: placeCar for the bot");
        net::onGameUpdate(ram.data(), &upd, nullptr);
        check(W(veh(1) + 0x580u) == 2u, "respawn: the bot is a computer car again");
        check(net::setCarOwner(1, net::Owner::Other), "respawn: car 1 is the other player's again");
        SW(veh(1) + 0x580u, 0u);
        check(net::placeCar(1, 1.0f, 2.0f, 3.0f, 0.5f), "respawn: placeCar for a player");
        net::onGameUpdate(ram.data(), &upd, nullptr);
        check(W(veh(1) + 0x580u) == 1u, "respawn: a player's car is in the game again");
        // Our own camera: a dead driver's goes back only so far, and a new car gets the view he had.
        const uint32_t cam = GAME + 0x14c0d0u; check(net::setCarOwner(0, net::Owner::Mine), "respawn: car 0 is ours");
        SW(veh(0) + 0x20bcu, 1u), SW(veh(0) + 0x20c0u, 0u), SW(veh(0) + 0x580u, 1u), SW(cam, 3u);
        net::onRuleStep(ram.data(), GAME);
        SB(veh(0) + 0x475u, 1u), SW(cam, 6u), SF(cam + 0x4264u, -500.0f), SF(cam + 0x4268u, 250.0f);
        net::onRuleStep(ram.data(), GAME);
        check(near(F(cam + 0x4264u), -48.0f) && near(F(cam + 0x4268u), 24.0f), "respawn: a dead driver's camera stays near");
        cameraPov = ~0u;
        check(net::placeCar(0, 1.0f, 2.0f, 3.0f, 0.5f), "respawn: placeCar for our own car");
        net::onGameUpdate(ram.data(), &upd, nullptr);
        check(cameraPov == 3u && cameraView == 0u, "respawn: our camera has the view it had before");
        SB(veh(0) + 0x475u, 0u), SW(cam, 2u);
    }
    check(net::setHold(false), "A8: setHold(false)");
    {
        R5900Context c = baseCtx(); SET_GPR_U32(&c, 4, veh(0)); callHook(0x1a83a8u, c);
        R5900Context c2 = baseCtx(); callHook(0x1335c8u, c2);
        R5900Context c3 = baseCtx(); callHook(0x1b1120u, c3);
        check(priorVehicleUpdate == vu + 1 && priorResolveCollisions == rcol + 1 && priorUpdateWeapons == uw + 1,
              "A8: setHold(false) runs the originals again");
    }

    // A6: endMatch while the menu load request is pending takes it back.
    const int retLeave = priorReturnToShell;
    net::endMatch();
    check(W(0x4fb3e0u) == 0u && priorReturnToShell == retLeave, "A6: endMatch before the load cancels it");
    check(!net::setHold(true), "A8: setHold outside a match is refused");

    // A6: endMatch while the level loads stops the load without the race return.
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "A6: second startMatch");
    SW(SHELL + 0x1a380u, 1u);
    SW(SHELL + 0x1a384u, 1u);
    net::endMatch();
    check(W(SHELL + 0x1a380u) == 0u && W(SHELL + 0x1a384u) == 0u && W(SHELL + 0x1a364u) == 1u &&
          priorReturnToShell == retLeave, "A6: endMatch while loading stops the load");
    SW(0x4fb144u, 9u); SW(0x4fb148u, 9u); SW(0x4fb14cu, 9u);
    {
        const int fc = priorFilmClutter;
        R5900Context c = baseCtx();
        callHook(0x19a710u, c);
        check(priorFilmClutter == fc + 1 && W(0x4fb144u) == 2u && W(0x4fb148u) == 2u && W(0x4fb14cu) == 2u &&
              W(SHELL + 0x1a364u) == 0u, "A6: uiFilmClutter sends the return to the MULTIPLAYER page");
    }

    // A6: endMatch in the middle of a race leaves with reason 3 and returns to the MULTIPLAYER page.
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "A6: third startMatch");
    net::onRuleStep(ram.data(), GAME);
    SW(SHELL + 0x1a380u, 1u);
    int menu = 0, stepCalls = 0;
    net::setMenuCallback([&] { ++menu; });
    net::setBeforeStepCallback([&](uint64_t) { ++stepCalls; });
    net::endMatch();
    check(priorReturnToShell == retLeave + 1 && lastReturnReason == 3u && lastReturnDelay == 0u,
          "A6: endMatch mid-race uses the game's return with reason 3");
    check(W(SHELL + 0x1a364u) == 1u, "A6: backFromGame set for the return (no intro movie)");
    net::onRuleStep(ram.data(), GAME);
    check(stepCalls == 0, "B4: endMatch forgets the step callbacks");
    {
        const int fc = priorFilmClutter;
        R5900Context c = baseCtx();
        SW(0x4fb144u, 9u); SW(0x4fb148u, 9u); SW(0x4fb14cu, 9u);
        callHook(0x19a710u, c);
        check(priorFilmClutter == fc + 1 && W(0x4fb144u) == 2u && W(0x4fb148u) == 2u && W(0x4fb14cu) == 2u &&
              W(SHELL + 0x1a364u) == 0u, "A6: the front end lands on screen 2 (MULTIPLAYER)");
        SW(0x4fb144u, 5u);
        callHook(0x19a710u, c);
        check(W(0x4fb144u) == 5u, "A6: only the first frame is forced");
    }
    check(net::startMatch(cars, 0, "SUBURB", "deathmatch"), "A6: fourth startMatch");
    {
        R5900Context p = baseCtx();
        callHook(0x15ba28u, p);
        check(menu == 0, "B4: endMatch cleared the menu callback");
    }
    net::endMatch();
}

static void testR4A7()
{
    begin(2);
    setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
    int menu = 0;
    net::setMenuCallback([&] { ++menu; });
    const int pauseBefore = priorPauseRT, retBefore = priorReturnToShell;
    {
        R5900Context p = baseCtx();
        SET_GPR_U32(&p, 31, 0x00123000u);
        callHook(0x15ba28u, p);
        check(menu == 1 && p.pc == 0x00123000u && priorPauseRT == pauseBefore && priorReturnToShell == retBefore,
              "A7: START calls the menu callback and nothing else");
    }
    const uint32_t reasons[3] = {1u, 2u, 6u};
    for (uint32_t reason : reasons)
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 31, 0x00123010u);
        SET_GPR_U32(&c, 2, 0xdeadbeefu);
        SET_GPR_U32(&c, 4, reason);
        SET_GPR_U32(&c, 5, reason == 1u ? 1u : 0u);
        callHook(0x15bb58u, c);
        check(getRegU32(&c, 2) == 0u && c.pc == 0x00123010u && priorReturnToShell == retBefore,
              "A7: the game's own return to the shell is swallowed");
    }
    check(menu == 1, "A7: swallowed returns do not call the menu callback by themselves");
    {
        R5900Context hc = baseCtx();
        SET_GPR_U32(&hc, 31, 0x00123020u);
        callHook(0x133360u, hc);
        check(hc.pc == 0x00123020u && priorCheckHealth == 0, "A7: gameCheckPlayerHealth does not end the match");
    }
    {
        R5900Context sc = baseCtx();
        SET_GPR_U32(&sc, 31, 0x00123030u);
        callHook(0x168148u, sc);
        check(sc.pc == 0x00123030u && priorShellPaused == 0, "A7: lost pad path does not mark a pause");
    }
    auto lostController = [](uint8_t *r, R5900Context *, Runtime *) {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, 6u);
        SET_GPR_U32(&c, 5, 0u);
        reg.funcs.at(0x15bb58u)(r, &c, nullptr);
    };
    auto callPlayerInputs = [&] {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, veh(0));
        callHook(0x156810u, c);
    };
    f_playerUpdateInputs = lostController;
    callPlayerInputs();
    check(menu == 2 && priorReturnToShell == retBefore, "A7: lost controller calls the menu callback once, no leave");
    callPlayerInputs();
    check(menu == 2, "A7: lost controller does not repeat the callback while still lost");
    f_playerUpdateInputs = {};
    callPlayerInputs();
    f_playerUpdateInputs = lostController;
    callPlayerInputs();
    check(menu == 3, "A7: a later lost controller calls the menu callback again");
    f_playerUpdateInputs = {};
    net::endMatch();
    {
        R5900Context p = baseCtx();
        callHook(0x15ba28u, p);
        check(priorPauseRT == pauseBefore + 1, "A7: outside a match from startMatch START pauses as before");
        R5900Context r = baseCtx();
        SET_GPR_U32(&r, 4, 1u);
        SET_GPR_U32(&r, 5, 1u);
        callHook(0x15bb58u, r);
        check(priorReturnToShell == retBefore + 1 && lastReturnReason == 1u && lastReturnDelay == 1u,
              "A7: outside a match from startMatch rtReturnToShell runs as before");
        R5900Context c = baseCtx();
        callHook(0x133360u, c);
        check(priorCheckHealth == 1, "A7: outside a match gameCheckPlayerHealth runs as before");
    }
    net::endMatch();
}

static void testR4B1()
{
    uint32_t kinds[3] = {0x1a0u, 0x40u, 0x60u};
    begin(3, kinds);
    setupCar(0, 0x1a0u, net::Owner::Other, 0, 0, 0, 0x1000u);
    setupCar(1, 0x40u, net::Owner::Other, 5, 0, 0, 0x1001u);
    setupCar(2, 0x60u, net::Owner::Other, 12, 0, 0, 0x1002u);
    SW(veh(0) + 0x23bcu, 1u);
    SW(veh(0) + 0x23c0u, 60u);
    SW(GAME + 0x1b3de8u, 0x1000u);
    SW(GAME + 0x1b3decu, 0x1001u);
    SW(GAME + 0x1b3df0u, 0x1002u);
    static int directRam[2];
    static int directCount;
    directRam[0] = directRam[1] = -1;
    directCount = 0;
    f_dispatchHit = [](uint8_t *, R5900Context *c, Runtime *) {
        const uint32_t handle = getRegU32(c, 8);
        if (directCount < 2) directRam[directCount] = static_cast<int>(net::damageCause());
        ++directCount;
        if (handle == 0x1001u)
        {
            R5900Context h = takeHitCtx(1, 0, 10);
            reg.funcs.at(0x1ad208u)(ram.data(), &h, nullptr);
        }
    };
    f_updateSpecial = [](uint8_t *r, R5900Context *, Runtime *) {
        for (int i = 0; i < 2; ++i)
        {
            R5900Context d = baseCtx();
            SET_GPR_U32(&d, 4, 0x426720u);
            SET_GPR_U32(&d, 5, 0x001e0000u);
            SET_GPR_U32(&d, 6, 10u);
            SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
            SET_GPR_U32(&d, 8, 0x1001u);
            reg.funcs.at(0x142d98u)(r, &d, nullptr);
        }
    };
    R5900Context du = baseCtx();
    SET_GPR_U32(&du, 5, veh(0));
    callHook(0x14dae0u, du);
    f_updateSpecial = {};
    f_dispatchHit = {};
    check(directCount == 2 && directRam[0] == static_cast<int>(net::Cause::Ram) &&
          directRam[1] == static_cast<int>(net::Cause::Ram), "B1: both Darkside hits in the same step have cause Ram");
    check(near(F(veh(2) + 0x3f4u), 85.0f), "B1: the second hit in the same step does not blast again");
    check(near(F(veh(1) + 0x3f4u), 65.0f), "B1: target takes two 10 hits and one 15 blast");
    net::endMatch();
}

static void testR4B3()
{
    net::MatchCar cars[8];
    for (int i = 0; i < 8; ++i)
    {
        net::Owner o = net::Owner::None;
        if (i == 0) o = net::Owner::Mine;
        else if (i == 1) o = net::Owner::Other;
        else if (i == 2) o = net::Owner::MyBot;
        cars[i] = net::MatchCar{true, 0x20u + 0x20u * static_cast<uint32_t>(i), o};
    }
    beginRoles(cars, 0);
    R5900Context upd = baseCtx();
    uint8_t in[18];
    for (int i = 0; i < 18; ++i) in[i] = static_cast<uint8_t>(0x20 + i);
    // A player's car (entry 1, slot 1, Other): remove, add, hit it, drive it, shoot with it.
    check(net::removeCar(1), "B3: remove player car");
    check(!net::carValid(1) && W(veh(1) + 0x580u) == 0u && W(GAME + 0x1b3decu) == 0u, "B3: removed player car is out");
    check(net::addCar(1, 0x40u, net::Owner::Other), "B3: add player car");
    check(net::carValid(1) && W(veh(1) + 0x580u) == 1u && W(GAME + 0x1b3decu) == 0x1001u &&
          W(veh(1) + 0x2000u) == GAME + 0x140a00u + 0x7e4u && W(veh(1) + 0x2004u) == 0u &&
          W(veh(1) + 0x2008u) == 0u, "B3: player car back as remote with its interactive id");
    {
        R5900Context h = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, h);
        check(near(F(veh(1) + 0x3f4u), 90.0f), "B3: player car takes a hit after add");
    }
    check(net::setCarInputs(1, in), "B3: player car inputs set");
    for (int i = 0; i < 18; ++i) SB(veh(1) + 0x584u + i, 0);
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x156810u, c);
        bool same = true;
        for (int i = 0; i < 18; ++i) same = same && B(veh(1) + 0x584u + i) == in[i];
        check(same, "B3: player car takes its set inputs after add");
    }
    {
        check(net::fireWeapon(1, 0x11, 3, 0, 0, 0, 0, -1, 30.0f, 0), "B3: player car fireWeapon queued");
        const int before = priorCreateSlot;
        net::onGameUpdate(ram.data(), &upd, nullptr);
        const uint32_t w = GAME + 0x190c20u + 0xa0u + static_cast<uint32_t>(before) * 0x1c0u;
        check(priorCreateSlot == before + 1 && W(w) == 1u && W(w + 0x14u) == 0x11u && W(w + 0x110u) == veh(1),
              "B3: player car shoots after add");
    }
    // A bot (entry 2, slot 2, MyBot): remove, add, hit it, drive it, shoot with it.
    check(net::removeCar(2), "B3: remove bot car");
    check(!net::carValid(2) && W(veh(2) + 0x580u) == 0u && W(GAME + 0x1b3dc4u) == 0u, "B3: removed bot car is out");
    check(net::addCar(2, 0x60u, net::Owner::MyBot), "B3: add bot car");
    check(net::carValid(2) && W(veh(2) + 0x580u) == 2u && W(GAME + 0x1b3df0u) == 0x1002u &&
          W(veh(2) + 0x2000u) == 0u && W(veh(2) + 0x2004u) == GAME + 0x142990u + 0x620u &&
          W(veh(2) + 0x2008u) == GAME + 0x1466d0u + 0x2c0u && W(GAME + 0x1b3dc4u) == 1u &&
          W(GAME + 0x1b28c0u) == veh(2), "B3: bot car back with AI record, driver, list place and interactive id");
    {
        R5900Context h = takeHitCtx(2, 0, 10);
        callHook(0x1ad208u, h);
        check(near(F(veh(2) + 0x3f4u), 90.0f), "B3: bot car takes a hit after add");
    }
    {
        const int before = priorAiInputs;
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, veh(2));
        callHook(0x1014a0u, c);
        check(priorAiInputs == before + 1 && W(veh(2) + 0x2004u) == GAME + 0x142990u + 0x620u,
              "B3: bot drives with its AI record after add");
    }
    {
        check(net::fireWeapon(2, 0x11, 3, 0, 0, 0, 0, -1, 30.0f, 0), "B3: bot fireWeapon queued");
        const int before = priorCreateSlot;
        net::onGameUpdate(ram.data(), &upd, nullptr);
        const uint32_t w = GAME + 0x190c20u + 0xa0u + static_cast<uint32_t>(before) * 0x1c0u;
        check(priorCreateSlot == before + 1 && W(w) == 1u && W(w + 0x14u) == 0x11u && W(w + 0x110u) == veh(2),
              "B3: bot shoots after add");
    }
    net::endMatch();
}

static void testR4C()
{
    // C: TMB_TEST_MATCH=1 path (no startMatch): SelectAICars and Shell::InitPlayers only.
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    SW(0x4fad28u, SHELL);
    {
        R5900Context ia = baseCtx();
        SET_GPR_U32(&ia, 4, GAME);
        callHook(0x12f258u, ia);
    }
    static constexpr uint32_t kTestKinds[8] = {0x20u, 0x40u, 0x60u, 0x80u, 0xa0u, 0xc0u, 0xe0u, 0x100u};
    for (int i = 0; i < 8; ++i)
    {
        SW(veh(i) + 0x20b0u, 0x1000u + static_cast<uint32_t>(i));
        SW(veh(i) + 0x20a8u, kTestKinds[i]);
        SW(veh(i) + 0x580u, i == 0 ? 1u : 2u);
        SF(veh(i) + 0x3f4u, 100.0f);
        SW(veh(i) + 0x2018u, csOf(i));
    }
    SW(veh(0) + 0x2000u, GAME + 0x140a00u);
    SW(veh(0) + 0x2004u, 0u);
    SW(veh(0) + 0x2008u, 0u);
    SW(veh(0) + 0x20b4u, 0u);
    SW(veh(0) + 0x20bcu, 1u);
    SW(veh(0) + 0x20c0u, 0u);
    for (int i = 1; i < 8; ++i)
    {
        SW(veh(i) + 0x2000u, 0u);
        SW(veh(i) + 0x2004u, GAME + 0x142990u + static_cast<uint32_t>(i - 1) * 0x620u);
        SW(veh(i) + 0x2008u, GAME + 0x1466d0u + static_cast<uint32_t>(i - 1) * 0x2c0u);
        SW(veh(i) + 0x20b4u, 3u);
        SW(veh(i) + 0x20bcu, 0u);
        SW(veh(i) + 0x20c0u, 3u);
    }
    for (uint32_t off = 0; off < 7u * 0x620u; off += 4u)
        SW(GAME + 0x142990u + off, 0x5a000000u + off);
    SW(GAME + 0x1b28b0u, veh(0));
    for (uint32_t i = 0; i < 7u; ++i)
        SW(GAME + 0x1b28c0u + 4u * i, veh(static_cast<int>(i + 1u)));
    SW(GAME + 0x1b3dc4u, 7u);
    SW(GAME + 0x1b3dc0u, 7u);
    {
        R5900Context sa = baseCtx();
        callHook(0x15ea48u, sa); // SelectAICars: the test match shell settings
    }
    check(net::testMatch() && W(SHELL + 0x1a360u) == 1u && W(SHELL + 0x1a368u) == 7u &&
          W(SHELL + 0x19da4u) == 0x20u && W(SHELL + 0x19db4u) == 0x40u && W(SHELL + 0x19db4u + 24u) == 0x100u &&
          W(SHELL + 0x19db4u + 28u) == 0u, "C: SelectAICars sets the test match shell (one player car, seven computer cars)");
    {
        R5900Context ip = baseCtx();
        SET_GPR_U32(&ip, 4, SHELL);
        callHook(0x15eeb0u, ip); // InitPlayers: cars 1..7 become remote player slots
    }
    const uint32_t shared = GAME + 0x140a00u + 0x7e4u;
    check(net::testMatch() && net::getCarOwner(0) == net::Owner::Mine && net::getCarOwner(1) == net::Owner::Other &&
          net::getCarOwner(7) == net::Owner::Other, "C: test match keeps the player car and remote cars 1..7");
    bool ok = true;
    for (int i = 1; i < 8; ++i)
        ok = ok && W(veh(i) + 0x580u) == 1u && W(veh(i) + 0x2000u) == shared && W(veh(i) + 0x2004u) == 0u &&
             W(veh(i) + 0x2008u) == 0u && W(veh(i) + 0x20b4u) == 3u && W(veh(i) + 0x20bcu) == 0u &&
             W(veh(i) + 0x20c0u) == 3u &&
             W(GAME + 0x1b3de8u + 4u * static_cast<uint32_t>(i)) == 0x1000u + static_cast<uint32_t>(i);
    check(ok, "C: remote cars 1..7 share the idle controller record and keep their interactive ids");
    check(W(shared + 0x7b4u) == 0xffffffffu, "C: shared controller pad port is -1");
    check(W(GAME + 0x1b3dc4u) == 0u && W(GAME + 0x1b3dc0u) == 0u && W(GAME + 0x1b28c0u) == 0u,
          "C: test match empties the AI list");
    check(aiRecordsPattern(), "C: test match leaves the seven AI records whole");
    uint8_t in[18];
    for (int i = 0; i < 18; ++i) in[i] = static_cast<uint8_t>(0x10 + i);
    check(net::setCarInputs(1, in), "C: setCarInputs on a test match remote car");
    for (int i = 0; i < 18; ++i) SB(veh(1) + 0x584u + i, 0);
    {
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, veh(1));
        callHook(0x156810u, c);
        bool same = true;
        for (int i = 0; i < 18; ++i) same = same && B(veh(1) + 0x584u + i) == in[i];
        check(same, "C: test match remote car uses setCarInputs");
    }
    net::endMatch();
}

static void testR6()
{
    overlayCalls.clear();
    overlayAnchorOn = false;
    lastFontAlpha = 0x80;
    uint32_t kinds[1] = {0x20u};
    begin(1, kinds);
    ram[(0x504540u + 32u + 0x1bu) & 0x1ffffffu] = 0x80;
    SW(0x4fad28u, SHELL);
    SW(SHELL + 0x1a360u, 1u);
    SW(SHELL + 0x1a364u, 0u);
    SW(SHELL + 0x1a380u, 0u);
    SW(SHELL + 0x1a384u, 0u);
    SW(0x4fb3e0u, 0u);
    SW(0x4fb144u, 2u);
    net::setMatchInput({}, {});
    net::captureInput(false, false);
    int overlayCount = 0;
    net::setOverlayCallback([&](std::vector<net::OverlayText> &texts) {
        ++overlayCount;
        net::OverlayText a;
        a.x = 0; a.y = 0; a.size = 1; a.color = 0x11223344; a.align = 0; a.text = std::string("A") + "\x01\x80" + "B";
        texts.push_back(a);
        net::OverlayText b;
        b.x = 320; b.y = 240; b.size = 1; b.color = 0xAABBCCDD; b.align = 1; b.text = "AB";
        texts.push_back(b);
        for (int i = 0; i < 140; ++i)
        {
            net::OverlayText t;
            t.text = std::string(100, 'a');
            texts.push_back(t);
        }
    });
    R5900Context frame = baseCtx();
    SET_GPR_U32(&frame, 28, 0x004f0000u);
    SW(0x004f0000u - 0x3228u, 0u);
    SW(0x4dfcd0u + 4u, 0x004e0000u);
    H16(0x004e0000u + 4u, 853u);
    H16(0x004e0000u + 6u, 224u);
    net::onFrameDraw(ram.data(), &frame, nullptr);
    check(overlayCount == 1 && overlayCalls.size() == 128, "R6: overlay draws at most 128 texts");
    check(overlayAnchorOn == false, "R6: overlay anchor is turned off after the frame");
    check(lastFontAlpha == 0x80 && B(0x504540u + 32u + 0x1bu) == 0x80,
          "R6: overlay restores the HUD font record and colour tag");
    if (overlayCalls.size() == 64)
    {
        const OverlayFontCall &a = overlayCalls[0];
        check(a.text == "AB" && a.r == 0x11u && a.g == 0x22u && a.b == 0x33u && a.a == 0x44u,
              "R6: overlay text is sanitised and colour is RRGGBBAA");
        check(a.width == 153 && a.height == 96, "R6: overlay size 1 is the HUD message size");
        check(a.x == 1704 && a.y == 0, "R6: overlay left text in the middle 4:3 part of a wide view");
        const OverlayFontCall &b = overlayCalls[1];
        check(b.text == "AB" && b.r == 0xAAu && b.g == 0xBBu && b.b == 0xCCu && b.a == 0xDDu,
              "R6: overlay second colour");
        check(b.x == 6663 && b.y == 1792, "R6: overlay middle text at 320 x 240");
        check(overlayCalls[2].text.size() == 80, "R6: overlay text is cut to 80 characters");
    }
    // The overlay is drawn while held too.
    check(net::setHold(true), "R6: hold on for overlay");
    net::onFrameDraw(ram.data(), &frame, nullptr);
    check(overlayCount == 2, "R6: overlay callback runs while held");
    check(net::setHold(false), "R6: hold off for overlay");

    // Match input comes on the game thread in order, and its callback runs with no game lock held.
    std::vector<int> events;
    bool otherThreadDone = false;
    net::setMatchInput([&](tmb::multiplayer::Button button) {
        events.push_back(static_cast<int>(button));
        std::thread other([&] { otherThreadDone = net::setHold(false); });
        other.join();
    }, [&](char32_t code) { events.push_back(1000 + static_cast<int>(code)); });
    check(net::matchInputOpen(), "R6: match input is open with callbacks");
    net::captureInput(true, false);
    check(net::matchCapturePad() && !net::matchCaptureKeyboard(), "R6: only the pad is captured");
    net::captureInput(false, true);
    check(!net::matchCapturePad() && net::matchCaptureKeyboard(), "R6: only the keyboard is captured");
    check(net::setHold(true), "R6: hold on for match input");
    net::matchButton(tmb::multiplayer::Button::Ok);
    net::matchText(U'x');
    net::matchText(13);
    net::matchText(27);
    R5900Context upd = baseCtx();
    net::onGameUpdate(ram.data(), &upd, nullptr);
    check(otherThreadDone, "R6: match input callback runs with no game lock held");
    check(events.size() == 4 && events[0] == static_cast<int>(tmb::multiplayer::Button::Ok) && events[1] == 1000 + 'x' &&
          events[2] == 1013 && events[3] == 1027, "R6: match input order, Enter 13 and Escape 27");
    check(!net::matchInputOpen() == false, "R6: input stays open until endMatch");

    // endMatch forgets the overlay, the input callbacks and the capture flags.
    const int beforeEnd = overlayCount;
    net::endMatch();
    check(!net::matchInputOpen() && !net::matchCapturePad() && !net::matchCaptureKeyboard(), "R6: endMatch clears match input");
    events.clear();
    net::matchButton(tmb::multiplayer::Button::Back);
    net::matchText(U'z');
    net::onGameUpdate(ram.data(), &upd, nullptr);
    net::onFrameDraw(ram.data(), &frame, nullptr);
    check(events.empty() && overlayCount == beforeEnd, "R6: endMatch forgets callbacks and capture");
    net::setOverlayCallback(nullptr);
    net::setMatchInput({}, {});
}

static void testR7()
{
    const uint32_t kinds2[2] = {0x20u, 0x40u};

    // Frozen car: full damage online, still counts +0x450, sets +0x44c = 240 past 10, stays frozen.
    {
        begin(2, kinds2);
        setupCar(1, 0x40u, net::Owner::Other, 0, 0, 0, 0x1001u);
        SB(veh(1) + 0x483u, 1u);
        SW(veh(1) + 0x450u, 0u);
        SW(veh(1) + 0x44cu, 0u);
        R5900Context c = takeHitCtx(1, 0, 7);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 93.0f), "R7: frozen car takes full 7 damage online");
        check(B(veh(1) + 0x483u) == 1u, "R7: frozen stays on");
        check(W(veh(1) + 0x450u) == 7u && W(veh(1) + 0x44cu) == 0u, "R7: frozen count 7, no freeze end yet");
        c = takeHitCtx(1, 0, 5);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 88.0f), "R7: frozen car takes full 5 more online");
        check(W(veh(1) + 0x450u) == 12u && W(veh(1) + 0x44cu) == 240u, "R7: frozen past 10 sets 240 and counts");
        c = takeHitCtx(1, 0, 4);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 84.0f) && W(veh(1) + 0x450u) == 16u &&
              W(veh(1) + 0x44cu) == 240u, "R7: frozen car still takes full damage past 10");
        net::endMatch();
    }

    // Frozen counter uses the damage the original applies: AI-vs-AI half/zero, shield, Minion shields, tanker.
    {
        begin(2, kinds2);
        setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 0, 0, 0, 0x1001u);
        SW(veh(0) + 0x580u, 2u);
        SW(veh(1) + 0x580u, 2u);
        SW(veh(1) + 0x2004u, 0x001e0000u);
        SW(0x001e0000u + 0x598u, 1u);
        SW(GAME + 0x150568u, 1u);
        SB(veh(1) + 0x483u, 1u);
        SW(veh(1) + 0x450u, 0u);
        SW(veh(1) + 0x44cu, 0u);
        R5900Context c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 95.0f), "R7: frozen AI-vs-AI hit takes half (5)");
        check(W(veh(1) + 0x450u) == 5u && W(veh(1) + 0x44cu) == 0u,
              "R7: frozen AI-vs-AI count is the applied 5");
        SW(0x001e0000u + 0x598u, 0u);
        c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 95.0f) && W(veh(1) + 0x450u) == 5u,
              "R7: frozen AI-vs-AI not facing counts 0");
        SW(0x001e0000u + 0x598u, 1u);
        SB(veh(1) + 0x484u, 1u);
        c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 95.0f) && W(veh(1) + 0x450u) == 5u,
              "R7: frozen shield hit counts 0");
        SB(veh(1) + 0x484u, 0u);

        SW(veh(0) + 0x580u, 1u);
        SW(veh(0) + 0x20a8u, 0x20u);
        SW(veh(1) + 0x20a8u, 0x1e0u);
        SW(veh(1) + 0x3f8u, 1u);
        SW(veh(1) + 0x450u, 0u);
        SW(veh(1) + 0x44cu, 0u);
        SF(veh(1) + 0x3f4u, 100.0f);
        SW(GAME + 0x1b3db0u, 0xeu);
        c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 100.0f) && W(veh(1) + 0x450u) == 0u &&
              W(veh(1) + 0x44cu) == 0u && B(veh(1) + 0x483u) == 1u,
              "R7: frozen Minion with a shield up is not counted or damaged");
        SW(veh(1) + 0x3f8u, 0u);
        SW(GAME + 0x1b3db0u, 0x14u);
        SW(veh(1) + 0x20a8u, 0x220u);
        SW(veh(1) + 0x450u, 0u);
        SW(veh(1) + 0x44cu, 0u);
        R5900Context t = baseCtx();
        SET_GPR_U32(&t, 4, veh(1));
        SET_GPR_U32(&t, 5, 0x001e0000u);
        SET_GPR_U32(&t, 6, 10u);
        SET_GPR_U32(&t, 7, 0u);
        callHook(0x1ad208u, t);
        check(near(F(veh(1) + 0x3f4u), 100.0f) && W(veh(1) + 0x450u) == 0u &&
              W(veh(1) + 0x44cu) == 0u && B(veh(1) + 0x483u) == 1u,
              "R7: frozen tanker with no attacker is not counted or damaged");
        net::endMatch();
    }

    // TAMED: Axel takes full damage during his special.
    {
        uint32_t kinds[2] = {0x20u, 0x160u};
        begin(2, kinds);
        setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x160u, net::Owner::Other, 0, 0, 0, 0x1001u);
        SW(veh(1) + 0x23bcu, 1u);
        R5900Context c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 98.0f), "R7: Axel special takes a quarter without TAMED");
        tmb::rules::setTamed(true);
        SF(veh(1) + 0x3f4u, 100.0f);
        c = takeHitCtx(1, 0, 10);
        callHook(0x1ad208u, c);
        check(near(F(veh(1) + 0x3f4u), 90.0f), "R7: TAMED Axel takes full damage during special");
        net::endMatch();
        check(!tmb::rules::tamed(), "R7: endMatch clears TAMED");
    }

    // TAMED: Crazy 8's first shock is 0 instead of 16.
    {
        uint32_t kinds[2] = {0xa0u, 0x40u};
        begin(2, kinds);
        setupCar(0, 0xa0u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x23bcu, 1u);
        SW(veh(0) + 0x23c0u, 60u);
        tmb::rules::setTamed(true);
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
        check(priorDispatchDamage == 0, "R7: TAMED Crazy 8 first shock is 0");
        f_updateSpecial = {};
        net::endMatch();
    }

    // TAMED: Warthog's special fires no fireballs.
    {
        uint32_t kinds[2] = {0x180u, 0x40u};
        begin(2, kinds);
        setupCar(0, 0x180u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 100000, 0, 0, 0x1001u);
        SW(veh(0) + 0x23bcu, 1u);
        SW(veh(0) + 0x23c0u, 60u);
        runRule();
        tmb::rules::setTamed(true);
        R5900Context u = baseCtx();
        SET_GPR_U32(&u, 5, veh(0));
        for (int i = 0; i < 32; ++i)
        {
            R5900Context t = u;
            callHook(0x14dae0u, t);
        }
        bool any = false;
        for (int i = 0; i < 100; ++i)
            if (W(GAME + 0x190c20u + 0xa0u + static_cast<uint32_t>(i) * 0x1c0u) != 0u) any = true;
        check(!any, "R7: TAMED Warthog special fires no fireballs");
        tmb::rules::setTamed(false);
        for (int i = 0; i < 45; ++i)
        {
            R5900Context t = u;
            callHook(0x14dae0u, t);
        }
        bool fireball = false;
        for (int i = 0; i < 100; ++i)
        {
            const uint32_t w = GAME + 0x190c20u + 0xa0u + static_cast<uint32_t>(i) * 0x1c0u;
            if (W(w) != 0u && W(w + 0x14u) == 0x1fu) fireball = true;
        }
        check(fireball, "R7: Warthog special fires again without TAMED");
        net::endMatch();
    }

    // Spectre: InitWeapon does not set lockedOn; UpdateWeapons clears a dying missile's mark.
    {
        begin(2, kinds2);
        setupCar(1, 0x40u, net::Owner::Other, 0, 0, 0, 0x1001u);
        const uint32_t w = GAME + 0x190c20u + 0xa0u;
        SW(w, 1u);
        SW(w + 0x14u, 0x15u);
        SW(w + 0x114u, veh(1));
        SW(veh(1) + 0x24b8u, 0u);
        SW(veh(1) + 0x24bcu, 0u);
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, w);
        callHook(0x1b77d0u, c);
        check(W(veh(1) + 0x24b8u) == 0u, "R7: InitWeapon does not set Spectre lockedOn online");
        check(W(veh(1) + 0x24bcu) == 1u, "R7: InitWeapon targeted mark stays");
        SW(veh(1) + 0x24b8u, 1u);
        SW(veh(1) + 0x24bcu, 1u);
        R5900Context u = baseCtx();
        SET_GPR_U32(&u, 4, GAME + 0x190c20u);
        callHook(0x1b1120u, u);
        check(W(veh(1) + 0x24b8u) == 0u, "R7: UpdateWeapons clears dying Spectre lockedOn online");
        net::endMatch();
    }

    // Gas can: bull's-eye off online (damage stays 11, message 0x36 dropped); offline retail stays.
    {
        begin(1);
        const uint32_t w = GAME + 0x190c20u + 0xa0u;
        SW(w, 1u);
        SW(w + 0x14u, 4u);
        SW(w + 8u, 11u);
        SW(0x4fb59cu, 11u);
        gasCanMessageDropped = false;
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, w);
        callHook(0x1b2c40u, c);
        check(W(w + 8u) == 11u, "R7: gas can stays at 11 damage online");
        check(gasCanMessageDropped, "R7: gas can bull's-eye message 0x36 dropped online");
        net::endMatch();
        gasCanMessageDropped = false;
        SW(w + 8u, 11u);
        R5900Context o = baseCtx();
        SET_GPR_U32(&o, 4, w);
        callHook(0x1b2c40u, o);
        check(W(w + 8u) == 30u, "R7: gas can charged damage stays offline");
        check(!gasCanMessageDropped, "R7: gas can message stays offline");
    }

    // Shadow's blast (weapon kind 0x19) leaves Shadow out while it runs, and she is back in the match after it.
    {
        uint32_t kinds[2] = {0x120u, 0x40u};
        begin(2, kinds);
        setupCar(0, 0x120u, net::Owner::Mine, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x580u, 1u);
        const uint32_t w = GAME + 0x190c20u + 0xa0u, first = W(veh(0));
        SW(w, 1u);
        SW(w + 0x14u, 0x19u);
        SW(w + 0x110u, veh(0));
        static uint32_t during;
        during = 99u;
        f_detonate = [](uint8_t *, R5900Context *, Runtime *) { during = W(veh(0) + 0x580u); };
        R5900Context c = baseCtx();
        SET_GPR_U32(&c, 4, GAME + 0x190c20u);
        SET_GPR_U32(&c, 5, w);
        callHook(0x1b9b68u, c);
        check(during == 0u, "Shadow stays out of her own blast");
        check(W(veh(0) + 0x580u) == 1u && W(veh(0)) == first, "Shadow is back in the match after her blast");
        f_detonate = {};
        net::endMatch();
    }

    // Minion fireballs from a player-driven Minion start without a target or target point.
    {
        uint32_t kinds[2] = {0x1e0u, 0x40u};
        begin(2, kinds);
        setupCar(0, 0x1e0u, net::Owner::Mine, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x580u, 1u);
        lastCreateTarget = 0xdeadu;
        lastCreatePoint = 0xbeefu;
        f_createWeapon = [](uint8_t *, R5900Context *, Runtime *) {};
        R5900Context mc = baseCtx();
        SET_GPR_U32(&mc, 4, GAME + 0x190c20u);
        SET_GPR_U32(&mc, 5, 0x1fu);
        SET_GPR_U32(&mc, 6, veh(0));
        SET_GPR_U32(&mc, 7, veh(1));
        SET_GPR_U32(&mc, 8, 0x00123456u);
        callHook(0x1b72f0u, mc);
        check(lastCreateTarget == 0u && lastCreatePoint == 0u, "R7: Minion fireballs start straight without a target");
        f_createWeapon = {};
        net::endMatch();
    }

    // SkillHD: one counter per car life across hits and mixed weapons, bonus on the 11th, once; no +0x2504/+0x2508.
    {
        f_skillHd = [](uint8_t *r, R5900Context *, Runtime *) {
            R5900Context d = baseCtx();
            SET_GPR_U32(&d, 4, 0x426720u);
            SET_GPR_U32(&d, 5, 0x001e0000u);
            SET_GPR_U32(&d, 6, 4u);
            SET_GPR_U32(&d, 7, W(veh(0) + 0x20b0u));
            SET_GPR_U32(&d, 8, 0x1001u);
            reg.funcs.at(0x142d98u)(r, &d, nullptr);
        };
        auto skillHit = [](uint32_t w) {
            R5900Context c = baseCtx();
            SET_GPR_U32(&c, 4, w);
            callHook(0x1b5678u, c);
        };
        auto setSkillWeapon = [](uint32_t w, uint32_t kind) {
            SW(w, 1u);
            SW(w + 0x14u, kind);
            SW(w + 0x20u, W(veh(0) + 0x2504u));
            SW(w + 0x8u, 4u);
            SW(w + 0x110u, veh(0));
            SW(w + 0x114u, veh(1));
        };

        begin(2, kinds2);
        setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        uint32_t w = GAME + 0x190c20u + 0xa0u;
        SW(veh(0) + 0x2504u, 7u);
        SW(veh(0) + 0x2508u, 0u);
        setSkillWeapon(w, 0x0du);
        for (int i = 0; i < 10; ++i)
        {
            skillHit(w);
            check(priorDispatchDamage == 4, "R7: SkillHD hit before 10 stays 4");
        }
        check(W(veh(0) + 0x2508u) == 0u && W(veh(0) + 0x2504u) == 7u,
              "R7: SkillHD never uses +0x2504/+0x2508");
        check(W(w + 0x20u) == 7u && W(w) == 1u, "R7: SkillHD restores the weapon stamp and keeps it");
        priorDispatchDamage = -1;
        skillHit(w);
        check(priorDispatchDamage == 15, "R7: 11th SkillHD hit kind 0x0D does 15");
        check(B(veh(1) + 0x47fu) == 1u, "R7: SkillHD bonus jumps the target");
        priorDispatchDamage = -1;
        skillHit(w);
        check(priorDispatchDamage == 4, "R7: SkillHD bonus comes once");
        net::endMatch();

        // Mixed kinds, and a later launch moves the car's stamp: the hit still counts in the one number.
        begin(2, kinds2);
        setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x2504u, 7u);
        setSkillWeapon(w, 0x0du);
        for (int i = 0; i < 10; ++i)
        {
            SW(w + 0x14u, (i & 1) ? 0x0bu : 0x0du);
            if (i == 5) SW(veh(0) + 0x2504u, 8u); // a later launch; the weapon keeps stamp 7
            skillHit(w);
            check(priorDispatchDamage == 4, "R7: mixed SkillHD hits before 10 stay 4");
        }
        SW(w + 0x14u, 0x0bu);
        priorDispatchDamage = -1;
        skillHit(w);
        check(priorDispatchDamage == 5, "R7: 11th mixed SkillHD hit kind 0x0B does 5");
        check(B(veh(1) + 0x47fu) == 1u, "R7: mixed SkillHD bonus jumps the target");
        net::endMatch();

        // Frozen target at 10: no bonus, count goes past 10 anyway.
        begin(2, kinds2);
        setupCar(0, 0x20u, net::Owner::Other, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x2504u, 7u);
        setSkillWeapon(w, 0x0du);
        for (int i = 0; i < 10; ++i) skillHit(w);
        SB(veh(1) + 0x483u, 1u);
        priorDispatchDamage = -1;
        skillHit(w);
        check(priorDispatchDamage == 4, "R7: frozen target at 10 gets no SkillHD bonus");
        check(B(veh(1) + 0x47fu) == 0u, "R7: frozen target is not jumped");
        SB(veh(1) + 0x483u, 0u);
        priorDispatchDamage = -1;
        skillHit(w);
        check(priorDispatchDamage == 4, "R7: SkillHD bonus does not come after the count passed 10");
        net::endMatch();

        // A rock (kind 0x1C) and a spike (kind 0x12) start their own salvo and set the counter to 0.
        begin(2, kinds2);
        setupCar(0, 0x20u, net::Owner::Mine, 0, 0, 0, 0x1000u);
        setupCar(1, 0x40u, net::Owner::Other, 10, 0, 0, 0x1001u);
        SW(veh(0) + 0x2504u, 7u);
        setSkillWeapon(w, 0x0du);
        for (int i = 0; i < 3; ++i) skillHit(w);
        SW(veh(0) + 0x2504u, 9u);
        priorCreateSlot = 1;
        R5900Context rc = baseCtx();
        SET_GPR_U32(&rc, 4, GAME + 0x190c20u);
        SET_GPR_U32(&rc, 5, 0x1cu);
        SET_GPR_U32(&rc, 6, veh(0));
        SET_GPR_U32(&rc, 7, 0u);
        SET_GPR_U32(&rc, 8, 0u);
        callHook(0x1b72f0u, rc);
        const uint32_t wr = GAME + 0x190c20u + 0xa0u + 0x1c0u;
        check(W(wr) != 0u && W(wr + 0x14u) == 0x1cu, "R7: rock weapon created");
        setSkillWeapon(wr, 0x0du);
        for (int i = 0; i < 10; ++i)
        {
            skillHit(wr);
            check(priorDispatchDamage == 4, "R7: SkillHD hits after rock stay 4 until 10");
        }
        priorDispatchDamage = -1;
        skillHit(wr);
        check(priorDispatchDamage == 15, "R7: rock resets the SkillHD counter to 0");
        SW(veh(0) + 0x2504u, 10u);
        priorCreateSlot = 2;
        R5900Context sc = baseCtx();
        SET_GPR_U32(&sc, 4, GAME + 0x190c20u);
        SET_GPR_U32(&sc, 5, 0x12u);
        SET_GPR_U32(&sc, 6, veh(0));
        SET_GPR_U32(&sc, 7, 0u);
        SET_GPR_U32(&sc, 8, 0u);
        callHook(0x1b72f0u, sc);
        const uint32_t ws = GAME + 0x190c20u + 0xa0u + 2u * 0x1c0u;
        check(W(ws) != 0u && W(ws + 0x14u) == 0x12u, "R7: spike weapon created");
        setSkillWeapon(ws, 0x0du);
        for (int i = 0; i < 10; ++i)
        {
            skillHit(ws);
            check(priorDispatchDamage == 4, "R7: SkillHD hits after spike stay 4 until 10");
        }
        priorDispatchDamage = -1;
        skillHit(ws);
        check(priorDispatchDamage == 15, "R7: spike resets the SkillHD counter to 0");
        f_skillHd = {};
        net::endMatch();
    }
}

// The game's InitPlayers left in the middle (an event due): the cars are not all set yet. Ours waits for the next hook.
static bool initPlayersLeaves = false;
static void priorInitPlayers(uint8_t *, R5900Context *c, Runtime *)
{
    if (initPlayersLeaves)
        c->leaving = 1;
}
static void testLeftInTheMiddle()
{
    net::endMatch();
    std::fill(ram.begin(), ram.end(), 0);
    net::MatchCar cars[8];
    cars[0] = net::MatchCar{true, 0x20u, net::Owner::Mine};
    cars[1] = net::MatchCar{true, 0x40u, net::Owner::MyBot};
    beginRoles(cars, 0);
    SW(GAME + 0x1b28c0u, 0u), SW(GAME + 0x1b3dc4u, 0u); // the computer car is not there yet
    SW(GAME + 0x1ae650u, 6u);
    initPlayersLeaves = true;
    R5900Context ip = baseCtx();
    callHook(0x15eeb0u, ip);
    initPlayersLeaves = false;
    SW(veh(1) + 0x580u, 2u), SW(GAME + 0x1b28c0u, veh(1)), SW(GAME + 0x1b3dc4u, 1u); // the game goes on without us
    R5900Context rv = baseCtx();
    SET_GPR_U32(&rv, 4, GAME);
    callHook(0x135580u, rv);
    check(W(GAME + 0x1ae650u) == 6u, "leaving: the mode is the match's again after the views");
    check(net::setCarOwner(1, net::Owner::Other) && W(veh(1) + 0x580u) == 1u, "leaving: the computer car is known after all");
    SW(GAME + 0x1b4028u, 1u);
    net::onRuleStep(ram.data(), GAME);
    check(W(GAME + 0x1b4028u) == 0u, "the game never goes back to the shell by itself");
    net::endMatch();
}

int main()
{
#ifdef _WIN32
    _putenv("TMB_TEST_MATCH=1");
#else
    setenv("TMB_TEST_MATCH", "1", 1);
#endif
    // Register the stand-ins before install so rememberPrior keeps them.
    reg.registerFunction(0x1014a0u, &priorAiInputsFn);
    reg.registerFunction(0x15ba28u, &priorPauseRTFn);
    reg.registerFunction(0x15bb58u, &priorReturnToShellFn);
    reg.registerFunction(0x133360u, &priorCheckHealthFn);
    reg.registerFunction(0x168148u, &priorShellPausedFn);
    reg.registerFunction(0x19a710u, &priorFilmClutterFn);
    reg.registerFunction(0x156810u, &priorPlayerUpdateInputs);
    reg.registerFunction(0x1a83a8u, &priorVehicleUpdateFn);
    reg.registerFunction(0x1b1120u, &priorUpdateWeaponsFn);
    reg.registerFunction(0x1335c8u, &priorResolveCollisionsFn);
    reg.registerFunction(0x1b45f0u, &priorWeaponHD);
    reg.registerFunction(0x12f258u, [](uint8_t *, R5900Context *, Runtime *) {});
    reg.registerFunction(0x15eeb0u, &priorInitPlayers);
    reg.registerFunction(0x1ad208u, &priorTakeHit);
    reg.registerFunction(0x1b72f0u, &priorCreate);
    reg.registerFunction(0x1b0560u, &priorSetFire);
    reg.registerFunction(0x14ba40u, &priorLock);
    reg.registerFunction(0x142d98u, &priorDispatch);
    reg.registerFunction(0x14dae0u, &priorUpdate);
    reg.registerFunction(0x11a488u, &priorAxle);
    reg.registerFunction(0x1b9b68u, &priorDetonate);
    reg.registerFunction(0x1e6610u, &priorParticleCreateFx);
    reg.registerFunction(0x1e70b0u, &priorParticleKillFx);
    reg.registerFunction(0x1b5678u, &priorSkillHd);
    reg.registerFunction(0x1b77d0u, &priorInitWeapon);
    reg.registerFunction(0x1b2c40u, &priorGasCan);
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
    testR4A1();
    testR4A4();
    testR4A5();
    testR4A6();
    testR4A7();
    testR4B1();
    testR4B3();
    testR4C();
    testR6();
    testR7();
    testLeftInTheMiddle();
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
    def test_review7_sources(self):
        rules = (ROOT / "runtime" / "tmb_rules.cpp").read_text(encoding="utf-8")
        hooks = (ROOT / "runtime" / "tmb_net_hooks.cpp").read_text(encoding="utf-8")
        header = (ROOT / "runtime" / "tmb_net_hooks.h").read_text(encoding="utf-8")
        state = (ROOT / "runtime" / "tmb_state.cpp").read_text(encoding="utf-8")
        cheats = (ROOT / "runtime" / "tmb_cheats.cpp").read_text(encoding="utf-8")
        menu = (ROOT / "runtime" / "tmb_menu.cpp").read_text(encoding="utf-8")
        window = (ROOT / "bozo" / "tmb_window.cpp").read_text(encoding="utf-8")
        headless = (ROOT / "bozo" / "tmb_headless.cpp").read_text(encoding="utf-8")
        self.assertIn("#define TMB_NET_HOOKS 4", header)
        self.assertIn("{0x4fb4c4u, 350u}", rules)  # FREEZE_ENERGY
        self.assertIn("{0x4fa974u, 38u}", rules)  # SEMI_RAM_DAMAGE
        self.assertIn("void setTamed(bool on)", rules)
        self.assertIn("tmb::rules::setTamed(false)", hooks)  # endMatch
        self.assertIn("bozo::net::setLive(on)", rules)
        self.assertIn("constexpr bool kGasCanBullsEye = false", hooks)
        self.assertIn("constexpr uint32_t kLockedOn = 0x24b8u", hooks)
        self.assertIn("void initWeaponOverride", hooks)
        self.assertIn("void updateGasCanTransOverride", hooks)
        self.assertIn("bool allowLoad(const std::string &path) override", state)
        self.assertIn("installLoadGuard(host)", window)
        self.assertIn("installLoadGuard(host)", headless)
        self.assertIn("void syncOnline(", cheats)
        self.assertIn("online match: cheats off for the match", cheats)
        self.assertIn("online match over: cheats restored", cheats)
        self.assertIn("tmb::rules::online() || bozo::net::live()", cheats)
        self.assertIn("tmb::rules::online() || bozo::net::live()", menu)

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
            shutil.copyfile(ROOT / "runtime" / "tmb_multiplayer.h", tmp / "tmb_multiplayer.h")
            (tmp / "tmb_port.h").write_text(STUB_PORT, encoding="utf-8")
            (tmp / "tmb_native_blocks.h").write_text(STUB_NATIVE_BLOCKS, encoding="utf-8")
            (tmp / "tmb_original.h").write_text(STUB_ORIGINAL, encoding="utf-8")
            (tmp / "tmb_rules.h").write_text(STUB_RULES, encoding="utf-8")
            (tmp / "tmb_functions.h").write_text(
                "#pragma once\n#include \"tmb_port.h\"\n"
                + "".join(f"void {name}(uint8_t *, R5900Context *, Runtime *);\n" for name in names),
                encoding="utf-8")
            harness_defined = {"SetCameraPOV__6Camerai10_cameraPOV_0x113180", "DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68",
                               "fontSetColor__Fiiii_0x1c4258", "fontSetColorGifTag__Fi_0x1c4118",
                               "fontSetCharSizesInSubPixels__Fiiiii_0x1c4700",
                               "fontSetCursorAtSubPixel__Fiii_0x1c47b8", "fontSpritePrint__FiPc_0x1c47d8"}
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
