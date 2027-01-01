// Network hooks (docs/NET_HOOKS.md): per-car read/write functions over the game's 8 vehicle slots, event listeners
// at the game's weapon/damage/death/pickup functions, and the 8-slot player test match (TMB_TEST_MATCH=1).
//
// Vehicle offsets are from decomp/src/records/Vehicle.h: +0x1d0 position, +0x2c4 speed, cs +0x68 yaw heading,
// +0x3f4 health / +0x3f0 max health, +0x580 state, +0x584..+0x595 the 18 input bytes, +0x20a8 kind, +0x20b4 player,
// +0x2018 model cs, +0x20b8 car slot. TheGame::vehicles[8] starts at TheGame + 0 and each Vehicle is 0x2d00 bytes.
#include "tmb_net_hooks.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"
#include "tmb_rules.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

namespace tmb::net
{
    namespace
    {
        constexpr uint32_t kInitAfterDbLoad = 0x0012f258u, kPlayerUpdateInputs = 0x00156810u;
        constexpr uint32_t kCreateWeapon = 0x001515b8u, kVehicleTakeHit = 0x001ad208u,
                           kVehicleBlowUp = 0x001ae2f0u, kPickupsTakeHit = 0x00155c10u;
        constexpr uint32_t kSelectAICars = 0x0015ea48u, kInitPlayers = 0x0015eeb0u;
        constexpr uint32_t kVehicleCheckForCombos = 0x001af4c0u, kVehicleUpdateFrozen = 0x001a90b8u;
        constexpr uint32_t kShellPointer = 0x004fad28u;
        constexpr uint32_t kShellPlayerCar = 0x0019da4u, kShellAiCar = 0x0019db4u, kShellNumPlayers = 0x001a360u,
                           kShellNumAiCars = 0x001a368u;
        constexpr uint32_t kVehicleStride = 0x2d00u, kVehicleCount = 0x001b3db4u;
        constexpr uint32_t kPlayerVehicles = 0x001b28b0u, kAiVehicles = 0x001b28c0u, kAiCarListCount = 0x001b3dc4u;
        constexpr uint32_t kPosition = 0x1d0u, kTestPosition = 0x260u, kVelocity = 0x1e0u, kSpeed = 0x2c4u, kAbsSpeed = 0x2d4u,
                           kMaxHealth = 0x3f0u, kHealth = 0x3f4u, kState = 0x580u, kInputs = 0x584u, kInputCount = 18u,
                           kAiPointer = 0x2004u, kController = 0x2000u, kCs = 0x2018u, kKind = 0x20a8u, kPlayer = 0x20b4u,
                           kCarSlot = 0x20b8u, kHasCamera = 0x20bcu, kViewIndex = 0x20c0u, kCsPosition = 0x10u,
                           kCsYaw = 0x68u;
        constexpr uint32_t kPickupSlots = 0x44u, kPickupSlotStride = 0xcu, kPickupSlotCount = 0x2158u,
                           kPickupSlotKind = 4u, kPickupSlotCs = 8u;
        constexpr int kCarLimit = 8;

        std::recursive_mutex g_mutex;
        uint8_t *g_rdram = nullptr;
        uint32_t g_game = 0u;
        bool g_testMatch = false;
        bool g_testEnabled = false;
        uint64_t g_ruleStep = 0;
        uint8_t g_testInputs[kCarLimit][kInputCount] = {};
        bool g_remote[kCarLimit] = {}; // test match slots 1..7 converted from AI cars
        Owner g_owner[kCarLimit] = {};
        std::deque<Event> g_events;
        std::function<void(const Event &)> g_callback;

        uint32_t word(const uint8_t *rdram, uint32_t address)
        {
            uint32_t value = 0;
            std::memcpy(&value, tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), 4);
            return value;
        }
        void setWord(uint8_t *rdram, uint32_t address, uint32_t value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), &value, 4);
        }
        float flt(const uint8_t *rdram, uint32_t address)
        {
            return std::bit_cast<float>(word(rdram, address));
        }
        void setFlt(uint8_t *rdram, uint32_t address, float value)
        {
            setWord(rdram, address, std::bit_cast<uint32_t>(value));
        }
        uint8_t byte(const uint8_t *rdram, uint32_t address)
        {
            return *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1);
        }
        void setByte(uint8_t *rdram, uint32_t address, uint8_t value)
        {
            *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1) = value;
        }
        void bytes(uint8_t *rdram, uint32_t address, void *out, size_t count)
        {
            std::memcpy(out, tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, static_cast<uint32_t>(count)), count);
        }

        int carIndex(const uint8_t *rdram, uint32_t game, uint32_t vehicle)
        {
            if (game == 0u || vehicle < game || vehicle >= game + kCarLimit * kVehicleStride)
                return -1;
            const uint32_t offset = vehicle - game;
            if (offset % kVehicleStride != 0u)
                return -1;
            const uint32_t slot = offset / kVehicleStride;
            return slot < kCarLimit ? static_cast<int>(slot) : -1;
        }
        uint32_t carAddress(uint32_t car)
        {
            return g_game != 0u && car >= 0 && car < kCarLimit ? g_game + static_cast<uint32_t>(car) * kVehicleStride : 0u;
        }
        uint32_t carCs(uint32_t vehicle)
        {
            return vehicle != 0u ? word(g_rdram, vehicle + kCs) : 0u;
        }

        void emitLocked(Event event)
        {
            event.step = g_ruleStep;
            if (g_callback)
            {
                g_callback(event);
                return;
            }
            if (g_events.size() >= 256u)
                g_events.pop_front();
            g_events.push_back(event);
        }

        int pickupKind(uint32_t pickups, uint32_t cs)
        {
            if (g_rdram == nullptr || pickups == 0u || cs == 0u)
                return -1;
            const int count = std::clamp(static_cast<int>(word(g_rdram, pickups + kPickupSlotCount)), 0, 105);
            for (int i = 0; i < count; ++i)
            {
                const uint32_t slot = pickups + kPickupSlots + static_cast<uint32_t>(i) * kPickupSlotStride;
                if (word(g_rdram, slot + kPickupSlotCs) == cs)
                    return static_cast<int>(word(g_rdram, slot + kPickupSlotKind));
            }
            return -1;
        }

        // Test match, part 1: before LoadCarsDB reads the shell's match settings, select one player car and seven
        // computer cars of different kinds. The game then loads eight real Vehicle records with their own models.
        void selectAICarsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            tmb::original(SelectAICars__5Shell_0x15ea48, rdram, ctx, runtime);
            if (!g_testEnabled)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t shell = word(rdram, kShellPointer);
            if (shell != 0u)
            {
                static constexpr uint32_t kTestCars[kCarLimit] = {0x20u, 0x40u, 0x60u, 0x80u, 0xa0u, 0xc0u, 0xe0u, 0x100u};
                setWord(rdram, shell + kShellNumPlayers, 1u);
                setWord(rdram, shell + kShellNumAiCars, 7u);
                for (int i = 0; i < 4; ++i)
                    setWord(rdram, shell + kShellPlayerCar + 4u * static_cast<uint32_t>(i), i == 0 ? kTestCars[0] : 0u);
                for (int i = 0; i < 10; ++i)
                    setWord(rdram, shell + kShellAiCar + 4u * static_cast<uint32_t>(i), i < 7 ? kTestCars[i + 1] : 0u);
            }
            g_testMatch = true;
            tmb::rules::setOnline(true); // also makes online map loading and balance active for this match
            std::fprintf(stderr, "[tmb:net] test match: shell set to 1 player and 7 computer cars\n");
        }

        // Test match, part 2: after Shell::InitPlayers bound the eight loaded cars, turn cars 1..7 into remote
        // player slots. They keep their own models but get no camera, no HUD and no pad; the owner table says Other.
        void initPlayersOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            tmb::original(InitPlayers__5Shell_0x15eeb0, rdram, ctx, runtime);
            if (!g_testEnabled)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            if (g_game == 0u)
                return;
            const uint32_t game = g_game;
            for (int i = 0; i < kCarLimit; ++i)
            {
                g_remote[i] = false;
                g_owner[i] = Owner::None;
                std::memset(g_testInputs[i], 0, kInputCount);
            }
            const uint32_t playerVehicle = word(rdram, game + kPlayerVehicles);
            const int playerSlot = carIndex(rdram, game, playerVehicle);
            if (playerSlot >= 0)
            {
                g_owner[playerSlot] = Owner::Mine;
                setWord(rdram, playerVehicle + kState, 1u);
            }
            int remoteCount = 0;
            for (int i = 0; i < kCarLimit - 1; ++i)
            {
                const uint32_t vehicle = word(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(i));
                const int slot = carIndex(rdram, game, vehicle);
                if (slot < 0 || slot == playerSlot)
                    continue;
                g_remote[slot] = true;
                g_owner[slot] = Owner::Other;
                setWord(rdram, vehicle + kState, 1u);       // player-update path, not AI
                setWord(rdram, vehicle + kPlayer, 0u);      // keep the game's 0..3 player index valid
                setWord(rdram, vehicle + kHasCamera, 0u);   // remote cars have no camera
                setWord(rdram, vehicle + kViewIndex, 0u);   // and no HUD/message view
                setWord(rdram, vehicle + kAiPointer, 0u);
                for (uint32_t b = 0; b < kInputCount; ++b)
                    setByte(rdram, vehicle + kInputs + b, 0u);
                ++remoteCount;
            }
            // The cars are no longer in the AI list; only the local player stays in playerCount/playerVehicles.
            for (int i = 0; i < 10; ++i)
                setWord(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(i), 0u);
            setWord(rdram, game + kAiCarListCount, 0u);
            setWord(rdram, game + kAiCarListCount - 4u, 0u); // aiCarCount +0x1b3dc0
            g_testMatch = true;
            std::fprintf(stderr, "[tmb:net] test match: %d remote car slots, slot 0 local\n", remoteCount);
        }

        void initAfterDbLoadOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t game = getRegU32(ctx, 4);
            tmb::original(InitAfterDbLoad__7TheGame_0x12f258, rdram, ctx, runtime);
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_game = game;
                for (int i = 0; i < kCarLimit; ++i)
                {
                    g_remote[i] = false;
                    g_owner[i] = Owner::None;
                    std::memset(g_testInputs[i], 0, kInputCount);
                }
            }
        }

        // Remote player cars have no controller/Combo record; skip the combo and frozen-pad paths for them.
        void vehicleCheckForCombosOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int slot = carIndex(rdram, g_game, getRegU32(ctx, 4));
            if (g_testMatch && slot >= 0 && g_remote[slot])
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(vehicleCheckForCombos__7Vehicle_0x1af4c0, rdram, ctx, runtime);
        }

        void vehicleUpdateFrozenOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int slot = carIndex(rdram, g_game, getRegU32(ctx, 4));
            if (g_testMatch && slot >= 0 && g_remote[slot])
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(vehicleUpdateFrozenPlayer__7Vehicle_0x1a90b8, rdram, ctx, runtime);
        }

        // Local player input: the original reads the pad. In the test match slots 1..7 get the set inputs instead.
        void playerUpdateInputsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t vehicle = getRegU32(ctx, 4);
            const int slot = carIndex(rdram, g_game, vehicle);
            if (g_testMatch && slot >= 0 && g_remote[slot])
            {
                for (uint32_t b = 0; b < kInputCount; ++b)
                    setByte(rdram, vehicle + kInputs + b, g_testInputs[slot][b]);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(playerUpdateInputs__7Vehicle_0x156810, rdram, ctx, runtime);
        }

        void createWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                Event e;
                e.type = EventType::Shot;
                e.kind = static_cast<int32_t>(getRegU32(ctx, 5));
                e.car = carIndex(rdram, g_game, getRegU32(ctx, 6));
                e.other = carIndex(rdram, g_game, getRegU32(ctx, 7));
                const uint32_t point = getRegU32(ctx, 8);
                if (point != 0u)
                {
                    e.x = flt(rdram, point);
                    e.y = flt(rdram, point + 4u);
                    e.z = flt(rdram, point + 8u);
                }
                emitLocked(e);
            }
            tmb::original(CreateWeapon__7TheGameiP7VehicleT2P8_fvector_0x1515b8, rdram, ctx, runtime);
        }

        void vehicleTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int victimIndex = -1;
            int attackerIndex = -1;
            uint32_t victim = 0u;
            float before = 0.0f;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                victim = getRegU32(ctx, 4);
                if (victim != 0u && g_game != 0u)
                {
                    victimIndex = carIndex(rdram, g_game, victim);
                    attackerIndex = carIndex(rdram, g_game, getRegU32(ctx, 7));
                    before = flt(rdram, victim + kHealth);
                    x = flt(rdram, victim + kPosition);
                    y = flt(rdram, victim + kPosition + 4u);
                    z = flt(rdram, victim + kPosition + 8u);
                }
            }
            tmb::original(vehicleTakeHit__7VehicleP8_fvectorii_0x1ad208, rdram, ctx, runtime);
            if (victimIndex >= 0)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                const float after = flt(rdram, victim + kHealth);
                if (after < before)
                {
                    Event e;
                    e.type = EventType::Damage;
                    e.car = victimIndex;
                    e.other = attackerIndex;
                    e.value = before - after;
                    e.x = x;
                    e.y = y;
                    e.z = z;
                    emitLocked(e);
                }
            }
        }

        void vehicleBlowUpOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int car = -1;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t vehicle = getRegU32(ctx, 4);
                car = carIndex(rdram, g_game, vehicle);
                if (car >= 0)
                {
                    x = flt(rdram, vehicle + kPosition);
                    y = flt(rdram, vehicle + kPosition + 4u);
                    z = flt(rdram, vehicle + kPosition + 8u);
                }
            }
            tmb::original(vehicleBlowUpCar__7Vehicle_0x1ae2f0, rdram, ctx, runtime);
            if (car >= 0)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                Event e;
                e.type = EventType::Death;
                e.car = car;
                e.x = x;
                e.y = y;
                e.z = z;
                emitLocked(e);
            }
        }

        void pickupsTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int car = -1, kind = -1;
            uint32_t cs = 0u;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t pickups = getRegU32(ctx, 4);
                car = carIndex(rdram, g_game, getRegU32(ctx, 5));
                cs = getRegU32(ctx, 6);
                if (car >= 0)
                {
                    kind = pickupKind(pickups, cs);
                    if (cs != 0u)
                    {
                        x = flt(rdram, cs + 0x10u);
                        y = flt(rdram, cs + 0x14u);
                        z = flt(rdram, cs + 0x18u);
                    }
                }
            }
            tmb::original(TakeHit__7PickupsP7VehicleP3_csb_0x155c10, rdram, ctx, runtime);
            if (car >= 0 && cs != 0u)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                if (byte(rdram, cs + 0xcu) == 0u) // the pickup's cs drawMe cleared: it was taken
                {
                    Event e;
                    e.type = EventType::Pickup;
                    e.car = car;
                    e.kind = kind;
                    e.x = x;
                    e.y = y;
                    e.z = z;
                    emitLocked(e);
                }
            }
        }

    }

    bool testMatch() { return g_testMatch; }
    bool attached() { return g_rdram != nullptr && g_game != 0u; }

    int carCount()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u)
            return 0;
        return std::clamp(static_cast<int>(word(g_rdram, g_game + kVehicleCount)), 0, kCarLimit);
    }

    bool carValid(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        return g_rdram != nullptr && car >= 0 && car < carCount();
    }

    bool getCar(int car, CarState &state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        state.x = flt(g_rdram, vehicle + kPosition);
        state.y = flt(g_rdram, vehicle + kPosition + 4u);
        state.z = flt(g_rdram, vehicle + kPosition + 8u);
        state.speed = flt(g_rdram, vehicle + kSpeed);
        const uint32_t cs = carCs(vehicle);
        state.heading = cs != 0u ? flt(g_rdram, cs + kCsYaw) : 0.0f;
        state.health = flt(g_rdram, vehicle + kHealth);
        state.maxHealth = flt(g_rdram, vehicle + kMaxHealth);
        bytes(g_rdram, vehicle + kInputs, state.inputs, kInputCount);
        state.state = word(g_rdram, vehicle + kState);
        state.kind = word(g_rdram, vehicle + kKind);
        state.player = word(g_rdram, vehicle + kPlayer);
        return true;
    }

    bool setCar(int car, const CarState &state)
    {
        if (!setCarPosition(car, state.x, state.y, state.z) || !setCarSpeed(car, state.speed) ||
            !setCarHeading(car, state.heading) || !setCarHealth(car, state.health) || !setCarInputs(car, state.inputs) ||
            !setCarState(car, state.state))
            return false;
        return true;
    }

    bool getCarPosition(int car, float &x, float &y, float &z)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        x = flt(g_rdram, vehicle + kPosition);
        y = flt(g_rdram, vehicle + kPosition + 4u);
        z = flt(g_rdram, vehicle + kPosition + 8u);
        return true;
    }

    bool setCarPosition(int car, float x, float y, float z)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        setFlt(g_rdram, vehicle + kPosition, x);
        setFlt(g_rdram, vehicle + kPosition + 4u, y);
        setFlt(g_rdram, vehicle + kPosition + 8u, z);
        setFlt(g_rdram, vehicle + kTestPosition, x);
        setFlt(g_rdram, vehicle + kTestPosition + 4u, y);
        setFlt(g_rdram, vehicle + kTestPosition + 8u, z);
        const uint32_t cs = carCs(vehicle);
        if (cs != 0u)
        {
            setFlt(g_rdram, cs + kCsPosition, x);
            setFlt(g_rdram, cs + kCsPosition + 4u, y);
            setFlt(g_rdram, cs + kCsPosition + 8u, z);
        }
        return true;
    }

    bool getCarSpeed(int car, float &speed)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        speed = flt(g_rdram, carAddress(static_cast<uint32_t>(car)) + kSpeed);
        return true;
    }

    bool setCarSpeed(int car, float speed)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        setFlt(g_rdram, vehicle + kSpeed, speed);
        setFlt(g_rdram, vehicle + kAbsSpeed, std::abs(speed));
        return true;
    }

    bool getCarHeading(int car, float &heading)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t cs = carCs(carAddress(static_cast<uint32_t>(car)));
        heading = cs != 0u ? flt(g_rdram, cs + kCsYaw) : 0.0f;
        return true;
    }

    bool setCarHeading(int car, float heading)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t cs = carCs(carAddress(static_cast<uint32_t>(car)));
        if (cs != 0u)
            setFlt(g_rdram, cs + kCsYaw, heading);
        return true;
    }

    bool getCarHealth(int car, float &health, float *maxHealth)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        health = flt(g_rdram, vehicle + kHealth);
        if (maxHealth)
            *maxHealth = flt(g_rdram, vehicle + kMaxHealth);
        return true;
    }

    bool setCarHealth(int car, float health)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        const float maxHealth = flt(g_rdram, vehicle + kMaxHealth);
        setFlt(g_rdram, vehicle + kHealth, maxHealth > 0.0f ? std::clamp(health, 0.0f, maxHealth) : health);
        return true;
    }

    bool getCarInputs(int car, uint8_t out[kInputCount])
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || out == nullptr)
            return false;
        bytes(g_rdram, carAddress(static_cast<uint32_t>(car)) + kInputs, out, kInputCount);
        return true;
    }

    bool setCarInputs(int car, const uint8_t inputs[kInputCount])
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || inputs == nullptr)
            return false;
        std::memcpy(g_testInputs[car], inputs, kInputCount);
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        for (uint32_t b = 0; b < kInputCount; ++b)
            setByte(g_rdram, vehicle + kInputs + b, inputs[b]);
        return true;
    }

    bool getCarState(int car, uint32_t &state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        state = word(g_rdram, carAddress(static_cast<uint32_t>(car)) + kState);
        return true;
    }

    bool setCarState(int car, uint32_t state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        setWord(g_rdram, carAddress(static_cast<uint32_t>(car)) + kState, state);
        return true;
    }

    bool setCarOwner(int car, Owner owner)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        switch (owner)
        {
        case Owner::None:
        case Owner::Mine:
        case Owner::Other:
        case Owner::MyBot:
        case Owner::HostBot:
        case Owner::Watching:
            g_owner[car] = owner;
            return true;
        }
        return false;
    }

    Owner getCarOwner(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return Owner::None;
        return g_owner[car];
    }

    void setEventCallback(std::function<void(const Event &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_callback = std::move(callback);
    }

    bool pollEvent(Event &event)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_events.empty())
            return false;
        event = g_events.front();
        g_events.pop_front();
        return true;
    }

    void clearEvents()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_events.clear();
    }

    uint64_t ruleStep()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        return g_ruleStep;
    }

    void install(tmb::Registry &runtime)
    {
        const char *env = std::getenv("TMB_TEST_MATCH");
        g_testEnabled = env && *env && std::strcmp(env, "0") != 0;
        runtime.registerFunction(kSelectAICars, &selectAICarsOverride);
        runtime.registerFunction(kInitAfterDbLoad, &initAfterDbLoadOverride);
        runtime.registerFunction(kInitPlayers, &initPlayersOverride);
        runtime.registerFunction(kVehicleCheckForCombos, &vehicleCheckForCombosOverride);
        runtime.registerFunction(kVehicleUpdateFrozen, &vehicleUpdateFrozenOverride);
        runtime.registerFunction(kPlayerUpdateInputs, &playerUpdateInputsOverride);
        runtime.registerFunction(kCreateWeapon, &createWeaponOverride);
        runtime.registerFunction(kVehicleTakeHit, &vehicleTakeHitOverride);
        runtime.registerFunction(kVehicleBlowUp, &vehicleBlowUpOverride);
        runtime.registerFunction(kPickupsTakeHit, &pickupsTakeHitOverride);
    }

    void onRuleStep(uint8_t *rdram, uint32_t game)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (game != 0u)
            g_game = game;
        ++g_ruleStep;
    }
}
