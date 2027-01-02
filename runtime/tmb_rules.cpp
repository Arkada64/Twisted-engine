// The one balance switch. Online and LAN matches use TMBO's values from BALANCE.md; offline modes (story, split
// screen, endurance, challenge) use retail's. The three community patches (TAMED) are added only when setTamed(true)
// is called before an online/LAN match.
//
// Weapon and special tunables are the SmallData fields the retail code reads (decomp/src/smalldata.h); the retail
// values are copied once before the first change and put back when the switch goes off. Car values are applied when
// vehicleInitDynamics runs (it writes +0x300 acceleration, +0x310 top speed, +0x340 turn rate, +0x3f0 max health and
// +0x3f4 health), then the per-frame derived values vehicleRecomputeDeltas would make from them are written too.
#include "tmb_rules.h"
#include "tmb_native_blocks.h"
#include "tmb_net_hooks.h"
#include "tmb_original.h"
#include "bozo/app/frame_pacer.h"
#include "bozo/net/rules.h"

#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tmb::rules
{
    namespace
    {
        constexpr uint32_t kVehicleInitDynamics = 0x001a4238u;
        constexpr uint32_t kPauseAllSoundsInGroup = 0x1bba08u;
        constexpr uint32_t kVehicleKind = 0x20a8u, kAccelBase = 0x300u, kAccel = 0x304u, kAccelTimes4 = 0x308u,
                           kAccelTimes8 = 0x30cu, kTopSpeedBase = 0x310u, kTopSpeed = 0x314u, kPeelOutSpeed = 0x318u,
                           kTurboTopSpeed = 0x320u, kYawDeadZoneBase = 0x330u, kYawDeadZoneStep = 0x334u,
                           kYawDeadZone = 0x338u, kYawRate = 0x33cu, kYawRateBase = 0x340u, kDeltaScale = 0x3e8u,
                           kMaxHealth = 0x3f0u, kHealth = 0x3f4u;
        constexpr float kTurnScale = 0.0244444f, kTurnBoost = 1.05f, kTurboScale = 1.25f;

        std::atomic<bool> g_online{false};
        std::atomic<bool> g_tamed{false};

        uint32_t word(const uint8_t *rdram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), 4);
            return value;
        }
        void setWord(uint8_t *rdram, uint32_t address, uint32_t value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), &value, 4);
        }
        float flt(const uint8_t *rdram, uint32_t address) { return std::bit_cast<float>(word(rdram, address)); }
        void setFlt(uint8_t *rdram, uint32_t address, float value) { setWord(rdram, address, std::bit_cast<uint32_t>(value)); }

        struct Tunable
        {
            uint32_t address;
            uint32_t online; // raw guest word (IEEE bits for a float field, integer for an int field)
            uint32_t retail = 0u;
            bool saved = false;
        };

        constexpr uint32_t bits(float value) { return std::bit_cast<uint32_t>(value); }

        // BALANCE.md's weapon and special table. HAL_DAMAGE's new value 12 and the new HAL_MAX_HOMING_CHANGE_* fields
        // are new TMBO behaviour, not retail values, so only the named shared values are set.
        Tunable g_tunables[] = {
            {0x4fb578u, bits(110.0f)},          // SAT_RANGE 70 -> 110
            {0x4fb5b4u, bits(110.0f)},          // GAS_CAN_RANGE 100 -> 110
            {0x4fb5dcu, bits(0.06f)},           // FREEZE_MISSILE_HOMING_FACTOR 0.045 -> 0.06
            {0x4fb5f0u, 28u},                   // SPECTRE_MISSILE_DAMAGE 30 -> 28
            {0x4fb614u, 25u},                   // HAL_DAMAGE 23 -> 25
            {0x4fb618u, 3u},                    // HAL_DURATION 2 -> 3
            {0x4fb61cu, bits(0.09f)},           // HAL_TRANS_FACTOR 0.08 -> 0.09
            {0x4fb620u, bits(0.25f)},           // HAL_HOMING_FACTOR 0.1 -> 0.25
            {0x4fb624u, bits(300.0f)},          // HAL_MPH 270 -> 300
            {0x4fb630u, bits(400.0f)},          // HAL_HOMING_RADIUS 300 -> 400
            {0x4fb634u, 11u},                   // SPIKE_DAMAGE 9 -> 11
            {0x4fb638u, 13u},                   // SPIKE_RAM_DAMAGE 20 -> 13
            {0x4fb63cu, 15u},                   // SPIKE_TURBO_DAMAGE 27 -> 15
            {0x4fb648u, bits(0.125f)},          // SPIKE_HOMING_FACTOR 0.1 -> 0.125
            {0x4fb650u, 5u},                    // SAW_BLADE_DAMAGE 6 -> 5
            {0x4fb67cu, bits(1.5f)},            // TRACER_TRANS_FACTOR 1 -> 1.5
            {0x4fb680u, bits(0.14f)},           // TRACER_HOMING_FACTOR 0 -> 0.14
            {0x4fb688u, 2u},                    // COPSUV_MISSILE_DAMAGE 1 -> 2
            {0x4fb694u, bits(0.15f)},           // COPSUV_MISSILE_HOMING_FACTOR 0.12 -> 0.15
            {0x4fb69cu, 22u},                   // AXLE_SHOCK_WAVE_DAMAGE 13 -> 22
            {0x4fb6a0u, bits(300.0f)},          // AXLE_SHOCK_WAVE_RANGE 200 -> 300
            {0x4fb6b4u, bits(180.0f)},          // AXLE_SHOCK_WAVE_FINAL_RADIUS 120 -> 180
            {0x4fb6ccu, bits(150.0f)},          // WRECKING_BALL_RANGE 120 -> 150
            {0x4fb6d0u, 8u},                    // ROCK_DAMAGE 14 -> 8
            {0x4fb6f4u, bits(0.045f)},          // SCYTHE_HOMING_FACTOR 0 -> 0.045
            {0x4fb6fcu, 33u},                   // SHADOW_DAMAGE 25 -> 33
            {0x4fb710u, bits(150.0f)},          // SHADOW_RANGE 70 -> 150
            {0x4faba8u, bits(500.0f)},          // DERBY_ARC_DIST 300 -> 500
            {0x4fabacu, 180u},                  // DERBY_ARC_DURATION 150 -> 180
            {0x4fabf8u, bits(12.0f)},           // CHARGER_MISSILE_LOCK_ANGLE 11.5 -> 12
            {0x4fabfcu, bits(16.0f)},           // TAXI_SPIKE_LOCK_ANGLE 15 -> 16
            {0x4fac00u, bits(180.0f)},          // COPSUV_MISSILE_LOCK_ANGLE 20 -> 180
            {0x4fac08u, bits(13.0f)},           // HAL_LOCK_ANGLE 5 -> 13
            {0x4fac0cu, bits(24.5f)},           // SWEETTOOTH_ZOOMIE_LOCK_ANGLE 22.5 -> 24.5
            {0x4fa978u, 50u},                   // SEMI_TURBO_RAM_DAMAGE 40 -> 50 (collisCheckTires)
            {0x4fa974u, 38u},                   // SEMI_RAM_DAMAGE 25 -> 38
            {0x4fb4c4u, 350u},                  // FREEZE_ENERGY 525 -> 350
        };

        // BALANCE.md's car table: only the changed cars and values; 0 means unchanged.
        struct CarChange
        {
            uint32_t kind;
            float accel, topSpeed, turnRate, health;
        };
        constexpr CarChange kCars[] = {
            {0x0c0u, 0.05365f, 175.0f, 0.0f, 145.0f}, // Sweet Tooth
            {0x0e0u, 0.0f, 0.0f, 0.0f, 105.0f},       // Brimstone
            {0x100u, 0.0f, 0.0f, 0.0f, 135.0f},       // Junkyard Dog
            {0x160u, 0.0f, 185.0f, 0.0f, 116.0f},     // Axel
            {0x180u, 0.0f, 0.0f, 0.043f, 145.0f},     // Warthog
            {0x1a0u, 0.05287f, 175.0f, 0.0f, 150.0f}, // Darkside
            {0x1c0u, 0.0517f, 172.0f, 0.0f, 155.0f},  // Manslaughter
            {0x1e0u, 0.0f, 170.0f, 0.0f, 160.0f},     // Minion
        };

        const CarChange *carChange(uint32_t kind)
        {
            for (const CarChange &car : kCars)
                if (car.kind == kind)
                    return &car;
            return nullptr;
        }

        void applyCar(uint8_t *rdram, uint32_t vehicle)
        {
            if (vehicle == 0u)
                return;
            const CarChange *car = carChange(word(rdram, vehicle + kVehicleKind));
            if (!car)
                return;
            if (car->accel != 0.0f)
                setFlt(rdram, vehicle + kAccelBase, car->accel);
            if (car->topSpeed != 0.0f)
                setFlt(rdram, vehicle + kTopSpeedBase, car->topSpeed);
            if (car->turnRate != 0.0f)
                setFlt(rdram, vehicle + kYawRateBase, car->turnRate);
            if (car->health != 0.0f)
            {
                setFlt(rdram, vehicle + kMaxHealth, car->health);
                // vehicleInitDynamics has just run; its health copy is the reset value, so it starts full.
                setFlt(rdram, vehicle + kHealth, car->health);
            }
            // The values vehicleRecomputeDeltas derives from +0x300 / +0x310 / +0x340 / +0x330.
            const float delta = flt(rdram, vehicle + kDeltaScale);
            const float accel = flt(rdram, vehicle + kAccelBase);
            const float top = flt(rdram, vehicle + kTopSpeedBase) * kTurnScale;
            const float yaw = flt(rdram, vehicle + kYawRateBase);
            const float dead = flt(rdram, vehicle + kYawDeadZoneBase);
            setFlt(rdram, vehicle + kAccel, accel);
            setFlt(rdram, vehicle + kAccelTimes4, accel * 4.0f * delta);
            setFlt(rdram, vehicle + kAccelTimes8, accel * 8.0f * delta);
            const float scaledTop = top * delta;
            setFlt(rdram, vehicle + kTopSpeed, scaledTop);
            setFlt(rdram, vehicle + kPeelOutSpeed, scaledTop * kTurnBoost);
            setFlt(rdram, vehicle + kTurboTopSpeed, scaledTop * kTurboScale);
            setFlt(rdram, vehicle + kYawDeadZoneStep, dead);
            setFlt(rdram, vehicle + kYawDeadZone, dead * 4.0f * delta);
            setFlt(rdram, vehicle + kYawRate, yaw);
        }

        void vehicleInitDynamicsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicle = getRegU32(ctx, 4);
            tmb::originalWhole(vehicleInitDynamics__7Vehicle_0x1a4238, rdram, ctx, runtime);
            if (g_online.load(std::memory_order_relaxed) && vehicle != 0u)
            {
                applyCar(rdram, vehicle);
                tmb::net::onVehicleInitDynamics(rdram, vehicle);
            }
        }

        // The game's pause dialog silences every sound (sndPauseAllSoundsInGroup(-1), sound command 0x16). In an
        // online or LAN match the match goes on behind the pause menu, so its sound must go on too.
        void pauseAllSoundsInGroupOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_online.load(std::memory_order_relaxed))
            {
                setReturnS32(ctx, 0);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(snd_PauseAllSoundsInGroup_0x1bba08, rdram, ctx, runtime);
        }
    }

    void setOnline(bool on)
    {
        const bool was = g_online.exchange(on, std::memory_order_relaxed);
        // Engine-level online guards (BozoEngine frame pacer, window keys, settings tabs): no pause, fast forward,
        // frame stepping, cheats tab or unlimited frame rate while the online rules run.
        bozo::net::setLive(on);
        if (on)
        {
            // Leave no pause or fast-forward state from before the match active.
            bozo::app::FramePacer::userPause().store(false, std::memory_order_release);
            bozo::app::FramePacer::pauseSteps().store(0u, std::memory_order_release);
            bozo::app::FramePacer::speedPercent().store(100u, std::memory_order_release);
            if (!was)
                std::fprintf(stderr, "[tmb:rules] online: pause, fast forward, frame stepping, save-state load and cheats are off\n");
        }
    }
    bool online() { return g_online.load(std::memory_order_relaxed); }

    void setTamed(bool on) { g_tamed.store(on, std::memory_order_relaxed); }
    bool tamed() { return g_tamed.load(std::memory_order_relaxed); }

    void apply(uint8_t *rdram)
    {
        const bool on = online();
        for (Tunable &t : g_tunables)
        {
            if (!t.saved)
            {
                t.retail = word(rdram, t.address);
                t.saved = true;
            }
            const uint32_t want = on ? t.online : t.retail;
            if (word(rdram, t.address) != want)
                setWord(rdram, t.address, want);
        }
    }

    void install(tmb::Registry &runtime)
    {
        const char *env = std::getenv("TMB_ONLINE");
        if (env && *env && std::strcmp(env, "0") != 0)
            setOnline(true);
        runtime.registerFunction(kVehicleInitDynamics, &vehicleInitDynamicsOverride);
        runtime.registerFunction(kPauseAllSoundsInGroup, &pauseAllSoundsInGroupOverride);
    }
}
