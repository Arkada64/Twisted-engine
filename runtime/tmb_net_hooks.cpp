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
        constexpr uint32_t kWeaponsCreateWeapon = 0x001b72f0u, kUpdatePickups = 0x00155318u,
                           kChangePickupType = 0x00155a68u, kGameGetStartPoint = 0x00133ed8u,
                           kFodderRespawn = 0x0012b418u, kVehicleInit = 0x001a3ef8u,
                           kVehicleSetToPosition = 0x001a3c68u, kDispatchHit = 0x00142d98u,
                           kGetLockOn = 0x0014ba40u, kUpdateSpecial = 0x0014dae0u,
                           kVehicleResetStrength = 0x001aee40u, kSetCarOnFire = 0x001b0560u;
        constexpr uint32_t kShellPointer = 0x004fad28u;
        constexpr uint32_t kShellPlayerCar = 0x0019da4u, kShellAiCar = 0x0019db4u, kShellNumPlayers = 0x001a360u,
                           kShellNumAiCars = 0x001a368u;
        constexpr uint32_t kVehicleStride = 0x2d00u, kVehicleCount = 0x001b3db4u;
        constexpr uint32_t kPlayerVehicles = 0x001b28b0u, kAiVehicles = 0x001b28c0u, kAiCarListCount = 0x001b3dc4u,
                           kPickupsBase = 0x0019be40u, kWeaponsBase = 0x00190c20u, kOwnerId = 0x20b0u;
        constexpr uint32_t kPickupWeaponMapping = 0x0024c758u, kPickupCountData = 0x0024c710u;
        constexpr uint32_t kPosition = 0x1d0u, kTestPosition = 0x260u, kVelocity = 0x1e0u, kSpeed = 0x2c4u, kAbsSpeed = 0x2d4u,
                           kTurningSpeed = 0x208u, kMaxHealth = 0x3f0u, kHealth = 0x3f4u, kTurbo = 0x410u,
                           kDead = 0x475u, kBlowUpPending = 0x476u, kJumping = 0x47eu, kFrozen = 0x483u,
                           kShieldUp = 0x484u, kCloaked = 0x487u, kState = 0x580u, kInputs = 0x584u, kInputCount = 18u,
                           kAiPointer = 0x2004u, kController = 0x2000u, kCs = 0x2018u, kKind = 0x20a8u, kPlayer = 0x20b4u,
                           kCarSlot = 0x20b8u, kHasCamera = 0x20bcu, kViewIndex = 0x20c0u, kCsPosition = 0x10u,
                           kCsYaw = 0x68u, kLauncherWeapon = 0x2140u, kFlag218c = 0x218cu, kEnergy = 0x2214u,
                           kEnergyMax = 0x2218u, kWeaponVariant = 0x2238u, kWeaponAmmo = 0x22c4u, kSpecialActive = 0x23bcu,
                           kSpecialTimer = 0x23c0u, kSpecialShotDelay = 0x21d8u, kSpecialTarget = 0x2434u,
                           kSpecialRechargeTimer = 0x23b4u, kSpecialRechargeMax = 0x23b8u,
                           kChargerCharge = 0x220cu, kChargerChargeMax = 0x2210u, kMegaGuns = 0x2234u,
                           kShadowCs = 0x201cu, kFlag49e = 0x49eu;
        constexpr uint32_t kPickupSlots = 0x44u, kPickupSlotStride = 0xcu, kPickupSlotCount = 0x2158u,
                           kPickupSlotSuppressed = 0u, kPickupSlotKind = 4u, kPickupSlotCs = 8u;
        constexpr uint32_t kWeaponPool = 0xa0u, kWeaponStride = 0x1c0u, kWeaponCount = 100u;
        constexpr uint32_t kWeaponDamage = 0x8u, kWeaponKind = 0x14u, kWeaponLevel = 0x18u, kWeaponMode = 0x1cu,
                           kWeaponMph = 0x70u, kWeaponHeading = 0xc8u, kWeaponOwner = 0x110u, kWeaponTarget = 0x114u,
                           kWeaponPosition = 0x120u, kWeaponModel = 0x130u;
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
        std::function<bool(int, int, float &)> g_damageCallback;
        std::function<bool(int)> g_deathCallback;
        std::function<bool(int, int, int)> g_pickupCallback;
        std::function<bool(Event &)> g_shotCallback;
        std::function<void(uint64_t)> g_beforeStepCallback;
        std::function<void(uint64_t)> g_afterStepCallback;

        // Online-only special state, keyed by car slot. The retail special code counts frames in the vehicle's own
        // fields; these side counters add the extra TMBO rules without changing offline play.
        struct OnlineSpecial
        {
            bool active = false;
            bool started = false;
            uint32_t elapsed = 0u;
            uint32_t shots = 0u;
            uint32_t shockCount = 0u;
            uint32_t lastShockStep = 0u;
            uint32_t fireballTimer = 0u;
            uint32_t blastStep = 0u;
            uint32_t pendingAmmo = 0u;
        };
        OnlineSpecial g_special[kCarLimit];
        int8_t g_relic[kCarLimit] = {-1, -1, -1, -1, -1, -1, -1, -1};
        float g_relicBaseMax[kCarLimit] = {};
        bool g_assassinHidden[kCarLimit] = {};

        struct Pending
        {
            enum class Type : uint8_t { Fire, Place, PickupKind } type = Type::Fire;
            int32_t car = -1, weapon = 0, level = 0, target = -1, mode = 0, pickup = -1, kind = 0;
            float x = 0.0f, y = 0.0f, z = 0.0f, angle = 0.0f, speed = 0.0f;
        };
        std::deque<Pending> g_pending;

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

        int pickupNumber(uint32_t pickups, uint32_t cs)
        {
            if (g_rdram == nullptr || pickups == 0u || cs == 0u)
                return -1;
            const int count = std::clamp(static_cast<int>(word(g_rdram, pickups + kPickupSlotCount)), 0, 105);
            for (int i = 0; i < count; ++i)
            {
                const uint32_t slot = pickups + kPickupSlots + static_cast<uint32_t>(i) * kPickupSlotStride;
                if (word(g_rdram, slot + kPickupSlotCs) == cs)
                    return i;
            }
            return -1;
        }

        int pickupKind(uint32_t pickups, uint32_t cs)
        {
            const int number = pickupNumber(pickups, cs);
            if (number < 0)
                return -1;
            const uint32_t slot = pickups + kPickupSlots + static_cast<uint32_t>(number) * kPickupSlotStride;
            return static_cast<int>(word(g_rdram, slot + kPickupSlotKind));
        }

        uint32_t pickupSlot(uint32_t pickup)
        {
            if (g_rdram == nullptr || g_game == 0u || pickup > 104u)
                return 0u;
            const uint32_t pickups = g_game + kPickupsBase;
            const uint32_t slot = pickups + kPickupSlots + pickup * kPickupSlotStride;
            return word(g_rdram, slot + kPickupSlotCs) != 0u ? slot : 0u;
        }

        int carByOwnerId(const uint8_t *rdram, uint32_t game, uint32_t ownerId)
        {
            if (game == 0u || ownerId == 0u)
                return -1;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = game + static_cast<uint32_t>(i) * kVehicleStride;
                if (word(rdram, vehicle + kOwnerId) == ownerId)
                    return i;
            }
            return carIndex(rdram, game, ownerId); // some callers pass the vehicle pointer
        }

        uint32_t weaponSlotAddress(uint32_t weapons, int slot)
        {
            return weapons + kWeaponPool + static_cast<uint32_t>(slot) * kWeaponStride;
        }

        int findNewWeapon(uint32_t weapons, const bool before[kWeaponCount])
        {
            if (weapons == 0u)
                return -1;
            for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
            {
                const uint32_t at = weaponSlotAddress(weapons, i);
                if (!before[i] && word(g_rdram, at) != 0u)
                    return i;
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
                g_relic[i] = -1;
                g_relicBaseMax[i] = 0.0f;
                g_assassinHidden[i] = false;
                g_special[i] = OnlineSpecial{};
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
                    g_relic[i] = -1;
                    g_relicBaseMax[i] = 0.0f;
                    g_assassinHidden[i] = false;
                    g_special[i] = OnlineSpecial{};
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

        uint32_t mixRand(uint32_t &state)
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        }

        uint32_t onlineSpecialDuration(uint32_t kind)
        {
            switch (kind)
            {
            case 0xc0u: return 68u;   // Sweet Tooth: 135 -> 68
            case 0x1a0u: return 90u;  // Darkside: 60 -> 90
            case 0x180u: return 180u; // Warthog: 120 -> 180
            case 0x1e0u: return 240u; // Minion: 300 -> 240
            default: return 0u;
            }
        }

        // Make one weapon with Weapons::CreateWeapon at a point (used by Warthog's online fireballs).
        bool spawnWeaponLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int car, int kind, int targetCar,
                               float x, float y, float z)
        {
            const uint32_t vehicle = carAddress(car);
            if (vehicle == 0u || kind < 0 || kind >= 0x24)
                return false;
            const uint32_t weapons = g_game + kWeaponsBase;
            const uint32_t sp = (getRegU32(ctx, 29) - 0x40u) & ~0x0Fu;
            const uint32_t vec = sp + 0x10u;
            setFlt(rdram, vec, x);
            setFlt(rdram, vec + 4u, y);
            setFlt(rdram, vec + 8u, z);
            setFlt(rdram, vec + 12u, 1.0f);
            R5900Context call = *ctx;
            SET_GPR_U32(&call, 29, sp);
            SET_GPR_U32(&call, 4, weapons);
            SET_GPR_U32(&call, 5, static_cast<uint32_t>(kind));
            SET_GPR_U32(&call, 6, vehicle);
            SET_GPR_U32(&call, 7, targetCar >= 0 ? carAddress(targetCar) : 0u);
            SET_GPR_U32(&call, 8, vec);
            tmb::original(CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, &call, runtime);
            return true;
        }

        int maxMachineGunAmmo(int car);
        int maxMissileAmmo(int car);

        // Online-only shot changes: Roadkill's damage table and charge rule, Outlaw's ten-shot cap.
        bool adjustShotOnlineLocked(uint8_t *rdram, uint32_t w, Event &e)
        {
            if (e.car < 0 || e.car >= kCarLimit)
                return true;
            const uint32_t vehicle = carAddress(static_cast<uint32_t>(e.car));
            if (vehicle == 0u)
                return true;
            OnlineSpecial &s = g_special[e.car];
            const uint32_t kind = word(rdram, vehicle + kKind);
            const bool active = word(rdram, vehicle + kSpecialActive) != 0u;
            if (!active)
            {
                s.shots = 0u;
                s.shockCount = 0u;
                return true;
            }
            if (!s.active && !s.started)
            {
                s.started = true;
                s.shots = 0u;
                s.shockCount = 0u;
            }
            if (kind == 0x20u && e.kind == 0x11) // Roadkill
            {
                const uint32_t charge = word(rdram, vehicle + kChargerCharge);
                uint32_t maxCharge = word(rdram, vehicle + kChargerChargeMax);
                if (maxCharge == 0u)
                    maxCharge = 254u;
                const uint32_t total = std::clamp(charge / 20u + 1u, 1u, 6u);
                uint32_t damage = 5u;
                switch (total)
                {
                case 1: damage = 15u; break;
                case 2: damage = 9u; break;
                case 3: damage = 7u; break;
                case 4: damage = 6u; break;
                case 5: damage = s.shots < 2u ? 6u : 5u; break;
                default: damage = 5u; break;
                }
                if (charge + 60u > maxCharge) // TMBO full charge: the last 60 of the charge time
                    damage += 1u;
                e.damage = static_cast<int32_t>(damage);
                setWord(rdram, w + kWeaponDamage, damage);
                ++s.shots;
            }
            else if (kind == 0x60u && e.kind == 0x14) // Outlaw, up to 10 special shots
            {
                if (s.shots >= 10u)
                {
                    const uint32_t model = word(rdram, w + kWeaponModel);
                    if (model != 0u)
                        setByte(rdram, model + 0xcu, 0u);
                    setWord(rdram, w, 0u);
                    ++s.pendingAmmo; // FireSpecial decrements slot 1 after this call; give it back next step
                    return false;
                }
                ++s.shots;
            }
            return true;
        }

        void enforceOnlineAmmoCapsLocked()
        {
            if (g_rdram == nullptr || g_game == 0u)
                return;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = carAddress(i);
                if (vehicle == 0u || word(g_rdram, vehicle + kKind) == 0u)
                    continue;
                const uint32_t mgCap = static_cast<uint32_t>(maxMachineGunAmmo(i));
                const uint32_t missileCap = static_cast<uint32_t>(maxMissileAmmo(i));
                if (word(g_rdram, vehicle + kWeaponAmmo) > mgCap)
                    setWord(g_rdram, vehicle + kWeaponAmmo, mgCap);
                uint32_t total = 0u;
                for (int s = 1; s <= 8; ++s)
                    total += word(g_rdram, vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(s));
                for (int s = 8; s >= 1 && total > missileCap; --s)
                {
                    const uint32_t at = vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(s);
                    const uint32_t have = word(g_rdram, at);
                    const uint32_t cut = std::min(have, total - missileCap);
                    if (cut > 0u)
                    {
                        setWord(g_rdram, at, have - cut);
                        total -= cut;
                    }
                }
            }
        }

        // Each fixed step online: apply TMBO special durations and clear side state when a special ends.
        void updateOnlineSpecialsLocked()
        {
            if (g_rdram == nullptr || g_game == 0u)
                return;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = carAddress(i);
                if (vehicle == 0u)
                    continue;
                OnlineSpecial &s = g_special[i];
                if (s.pendingAmmo > 0u)
                {
                    const uint32_t at = vehicle + kWeaponAmmo + 4u; // Outlaw's special uses weapon slot 1
                    setWord(g_rdram, at, word(g_rdram, at) + s.pendingAmmo);
                    s.pendingAmmo = 0u;
                }
                const uint32_t kind = word(g_rdram, vehicle + kKind);
                if (word(g_rdram, vehicle + kSpecialActive) == 0u)
                {
                    const uint32_t keepAmmo = s.pendingAmmo;
                    s = OnlineSpecial{};
                    s.pendingAmmo = keepAmmo;
                    continue;
                }
                if (!s.active)
                {
                    s.active = true;
                    if (!s.started)
                    {
                        s.shots = 0u;
                        s.shockCount = 0u;
                    }
                    s.elapsed = 0u;
                    s.fireballTimer = 0u;
                    s.started = false;
                    if (kind == 0x1e0u) // Minion: first fireball in 20..65 steps, as TMBO
                    {
                        static uint32_t minionSeed = 0x2468aceu;
                        setWord(g_rdram, vehicle + kSpecialShotDelay, 20u + mixRand(minionSeed) % 46u);
                    }
                }
                const uint32_t duration = onlineSpecialDuration(kind);
                if (duration > 0u)
                {
                    const uint32_t remaining = s.elapsed < duration ? duration - s.elapsed : 1u;
                    setWord(g_rdram, vehicle + kSpecialTimer, remaining);
                }
                ++s.elapsed;
            }
        }

        void reapplyRestorationLocked(int car, bool fresh)
        {
            const uint32_t vehicle = carAddress(car);
            if (vehicle == 0u || g_rdram == nullptr)
                return;
            float base = g_relicBaseMax[car];
            if (base <= 0.0f)
            {
                const float current = flt(g_rdram, vehicle + kMaxHealth);
                base = current > 0.0f ? current : 100.0f;
                g_relicBaseMax[car] = base;
            }
            const float doubled = base * 2.0f;
            setFlt(g_rdram, vehicle + kMaxHealth, doubled);
            float health = flt(g_rdram, vehicle + kHealth);
            if (fresh && health <= base + 0.01f)
                health = doubled;
            setFlt(g_rdram, vehicle + kHealth, std::min(doubled, std::max(0.0f, health)));
        }

        void applyRelicLocked(int car, int relic)
        {
            if (car < 0 || car >= kCarLimit)
                return;
            const int old = g_relic[car];
            if (old == relic)
                return;
            g_relic[car] = static_cast<int8_t>(relic);
            if (!tmb::rules::online())
                return;
            const uint32_t vehicle = carAddress(car);
            if (vehicle == 0u)
                return;
            if (old == 6 && relic != 6)
            {
                const float base = g_relicBaseMax[car] > 0.0f ? g_relicBaseMax[car] : flt(g_rdram, vehicle + kMaxHealth) * 0.5f;
                const float health = flt(g_rdram, vehicle + kHealth) * 0.5f;
                setFlt(g_rdram, vehicle + kMaxHealth, base);
                setFlt(g_rdram, vehicle + kHealth, std::min(base, std::max(0.0f, health)));
                g_relicBaseMax[car] = 0.0f;
            }
            else if (old != 6 && relic == 6)
            {
                const float base = flt(g_rdram, vehicle + kMaxHealth);
                const float useBase = base > 0.0f ? base : 100.0f;
                g_relicBaseMax[car] = useBase;
                const float doubled = useBase * 2.0f;
                setFlt(g_rdram, vehicle + kMaxHealth, doubled);
                const float health = flt(g_rdram, vehicle + kHealth) * 2.0f;
                setFlt(g_rdram, vehicle + kHealth, std::min(doubled, std::max(0.0f, health)));
            }
            if (old == 7 && relic != 7)
                setWord(g_rdram, vehicle + kMegaGuns, 0u);
            if (relic == 7)
                setWord(g_rdram, vehicle + kMegaGuns, 1u);
            if (g_assassinHidden[car] && relic != 9)
            {
                const uint32_t cs = word(g_rdram, vehicle + kCs);
                const uint32_t shadow = word(g_rdram, vehicle + kShadowCs);
                if (cs != 0u)
                    setByte(g_rdram, cs + 0xcu, 1u);
                if (shadow != 0u)
                    setByte(g_rdram, shadow + 0xcu, 1u);
                g_assassinHidden[car] = false;
            }
        }

        // Per fixed step online: relic effects that are not tied to a single hit (Restoration regen, Mega Guns,
        // Assassin visibility, Special Regen turbo and recharge).
        void updateRelicsLocked()
        {
            if (g_rdram == nullptr || g_game == 0u)
                return;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = carAddress(i);
                if (vehicle == 0u)
                    continue;
                const int relic = g_relic[i];
                if (relic < 0)
                    continue;
                const bool dead = byte(g_rdram, vehicle + kDead) != 0u;
                const bool standing = std::fabs(flt(g_rdram, vehicle + kSpeed)) < 0.05f;
                if (relic == 6 && !dead)
                {
                    const float base = g_relicBaseMax[i];
                    if (base > 0.0f && std::fabs(flt(g_rdram, vehicle + kMaxHealth) - base * 2.0f) > 0.01f)
                        reapplyRestorationLocked(i, false);
                    const float maxHealth = flt(g_rdram, vehicle + kMaxHealth);
                    const float health = flt(g_rdram, vehicle + kHealth);
                    const float rate = standing ? 0.00015f : 0.000075f;
                    if (health > 0.0f && health < maxHealth)
                        setFlt(g_rdram, vehicle + kHealth, std::min(maxHealth, health + rate * maxHealth));
                }
                else if (relic == 7)
                {
                    setWord(g_rdram, vehicle + kMegaGuns, 1u);
                }
                else if (relic == 9)
                {
                    const bool hide = !dead && standing;
                    const uint32_t cs = word(g_rdram, vehicle + kCs);
                    const uint32_t shadow = word(g_rdram, vehicle + kShadowCs);
                    if (hide)
                    {
                        // Re-apply every step: respawn or other effects can set drawMe back to 1.
                        if (cs != 0u)
                            setByte(g_rdram, cs + 0xcu, 0u);
                        if (shadow != 0u)
                            setByte(g_rdram, shadow + 0xcu, 0u);
                    }
                    else if (g_assassinHidden[i])
                    {
                        if (cs != 0u)
                            setByte(g_rdram, cs + 0xcu, 1u);
                        if (shadow != 0u)
                            setByte(g_rdram, shadow + 0xcu, 1u);
                    }
                    g_assassinHidden[i] = hide;
                }
                if (relic == 10 && !dead)
                {
                    const float turbo = flt(g_rdram, vehicle + kTurbo);
                    if (turbo < 100.0f)
                        setFlt(g_rdram, vehicle + kTurbo, std::min(100.0f, turbo + (standing ? 0.02f : 0.01f)));
                    const uint32_t timer = word(g_rdram, vehicle + kSpecialRechargeTimer);
                    const uint32_t maxTimer = word(g_rdram, vehicle + kSpecialRechargeMax);
                    if (maxTimer > 0u && timer < maxTimer)
                        setWord(g_rdram, vehicle + kSpecialRechargeTimer, std::min(maxTimer, timer + 1u));
                }
            }
        }

        // Crazy 8's first shock is 16 online instead of 5; Warthog's flame damage is by chance; Darkside's ram hit
        // sends a 15 damage blast at the same point.
        void dispatchHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const int attacker = carByOwnerId(rdram, g_game, getRegU32(ctx, 7));
                const int damage = static_cast<int>(static_cast<int32_t>(getRegU32(ctx, 6)));
                if (attacker >= 0 && attacker < kCarLimit && damage > 0)
                {
                    const uint32_t vehicle = carAddress(static_cast<uint32_t>(attacker));
                    const uint32_t kind = word(rdram, vehicle + kKind);
                    const bool active = word(rdram, vehicle + kSpecialActive) != 0u;
                    OnlineSpecial &s = g_special[attacker];
                    if (active && kind == 0xa0u && damage <= 5)
                    {
                        if (!s.active && !s.started)
                        {
                            s.started = true;
                            s.shockCount = 0u;
                        }
                        if (s.shockCount == 0u)
                        {
                            s.shockCount = 1u;
                            s.lastShockStep = g_ruleStep;
                        }
                        if (g_ruleStep == s.lastShockStep)
                        {
                            if (s.shockCount == 1u) // the first shock (all hits in that step)
                                SET_GPR_U32(ctx, 6, 16u);
                        }
                        else if (g_ruleStep - s.lastShockStep < 12u)
                        {
                            SET_GPR_U32(ctx, 6, 0u); // one shock every 12 steps
                        }
                        else
                        {
                            s.shockCount = 2u;
                            s.lastShockStep = g_ruleStep;
                        }
                    }
                    else if (active && kind == 0x180u && damage <= 1)
                    {
                        static uint32_t seed = 0x1234567u;
                        SET_GPR_U32(ctx, 6, (mixRand(seed) & 3u) == 0u ? 1u : 0u);
                    }
                    else if (active && kind == 0x1a0u && damage == 10 && s.blastStep != g_ruleStep)
                    {
                        s.blastStep = g_ruleStep;
                        R5900Context blast = *ctx;
                        SET_GPR_U32(&blast, 6, 15u);
                        tmb::original(DispatchHit__12InteractivesP8_fvectoriii_0x142d98, rdram, &blast, runtime);
                    }
                }
            }
            tmb::original(DispatchHit__12InteractivesP8_fvectoriii_0x142d98, rdram, ctx, runtime);
        }

        // Warthog: a fireball (weapon 0x1F) every 40 steps while the flame runs.
        void updateSpecialOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicleArg = getRegU32(ctx, 5);
            tmb::original(UpdateSpecial__8LauncherP7Vehicle_0x14dae0, rdram, ctx, runtime);
            if (!tmb::rules::online())
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t vehicle = vehicleArg;
            const int car = carIndex(rdram, g_game, vehicle);
            if (car < 0 || vehicle == 0u)
                return;
            OnlineSpecial &s = g_special[car];
            if ((!s.active && !s.started) || word(rdram, vehicle + kKind) != 0x180u ||
                word(rdram, vehicle + kSpecialActive) == 0u)
                return;
            if (++s.fireballTimer >= 40u)
            {
                s.fireballTimer = 0u;
                const int targetCar = carIndex(rdram, g_game, word(rdram, vehicle + kSpecialTarget));
                const float x = flt(rdram, vehicle + kPosition);
                const float y = flt(rdram, vehicle + kPosition + 4u) + 20.0f;
                const float z = flt(rdram, vehicle + kPosition + 8u);
                spawnWeaponLocked(rdram, ctx, runtime, car, 0x1f, targetCar, x, y, z);
            }
        }

        // Crazy 8's online lock-on cone is 55 degrees (retail 45). Evade and Assassin remove the lock-on at range.
        void getLockOnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t selfArg = getRegU32(ctx, 5);
            const uint32_t targetCellArg = getRegU32(ctx, 6);
            const uint32_t lockCellArg = getRegU32(ctx, 7);
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                if (selfArg != 0u && word(rdram, selfArg + kKind) == 0xa0u &&
                    std::fabs(ctx->f[12] - 45.0f) < 0.01f)
                    ctx->f[12] = 55.0f;
            }
            tmb::original(GetLockOn__8LauncherP7VehiclePP7VehiclePP8_fvectorf_0x14ba40, rdram, ctx, runtime);
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t outCell = targetCellArg;
                if (outCell != 0u && g_game != 0u)
                {
                    const uint32_t targetVehicle = word(rdram, outCell);
                    const int target = carIndex(rdram, g_game, targetVehicle);
                    if (target >= 0)
                    {
                        const int tr = g_relic[target];
                        const uint32_t self = selfArg;
                        const int shooter = carIndex(rdram, g_game, self);
                        const int ar = shooter >= 0 ? g_relic[shooter] : -1;
                        float dist = 0.0f;
                        if (self != 0u && targetVehicle != 0u)
                        {
                            const float dx = flt(rdram, self + kPosition) - flt(rdram, targetVehicle + kPosition);
                            const float dy = flt(rdram, self + kPosition + 4u) - flt(rdram, targetVehicle + kPosition + 4u);
                            const float dz = flt(rdram, self + kPosition + 8u) - flt(rdram, targetVehicle + kPosition + 8u);
                            dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                        }
                        bool block = false;
                        if (tr == 2 && ar != 4 && dist > 200.0f)
                            block = true; // Evade: no lock-on beyond 150..300; 200 is used here
                        if (tr == 9 && dist > 300.0f)
                            block = true; // Assassin: no lock-on beyond 300
                        if (block)
                        {
                            setWord(rdram, outCell, 0u);
                            if (lockCellArg != 0u)
                                setWord(rdram, lockCellArg, 0u);
                            SET_GPR_U32(ctx, 2, 0u);
                        }
                    }
                }
            }
        }

        // Shot event and before-shot callback at Weapons::CreateWeapon (TheGame::CreateWeapon tail-jumps here).
        // The weapon record is filled when the hook runs, so level, angle, speed, target and mode are real values.
        void weaponsCreateWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapons = getRegU32(ctx, 4);
            bool before[kWeaponCount] = {};
            if (weapons != 0u)
                for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                    before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
            tmb::original(CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, ctx, runtime);
            const int slot = findNewWeapon(weapons, before);
            if (slot < 0)
                return;
            const uint32_t w = weaponSlotAddress(weapons, slot);
            const uint32_t model = word(rdram, w + kWeaponModel);
            Event e;
            e.type = EventType::Shot;
            e.car = carIndex(rdram, g_game, word(rdram, w + kWeaponOwner));
            const uint32_t target = word(rdram, w + kWeaponTarget);
            e.other = carIndex(rdram, g_game, target);
            e.targetObject = target;
            e.kind = static_cast<int32_t>(word(rdram, w + kWeaponKind));
            e.level = static_cast<int32_t>(word(rdram, w + kWeaponLevel));
            e.mode = static_cast<int32_t>(word(rdram, w + kWeaponMode));
            e.damage = static_cast<int32_t>(word(rdram, w + kWeaponDamage));
            e.x = flt(rdram, w + kWeaponPosition);
            e.y = flt(rdram, w + kWeaponPosition + 4u);
            e.z = flt(rdram, w + kWeaponPosition + 8u);
            e.speed = flt(rdram, w + kWeaponMph);
            e.angle = flt(rdram, w + kWeaponHeading);
            if (e.angle == 0.0f && model != 0u)
                e.angle = flt(rdram, model + kCsYaw);
            if (tmb::rules::online() && !adjustShotOnlineLocked(rdram, w, e))
                return;
            if (g_shotCallback && !g_shotCallback(e))
            {
                if (model != 0u)
                    setByte(rdram, model + 0xcu, 0u); // hide its model
                setWord(rdram, w, 0u); // free the pool slot
                return;
            }
            setWord(rdram, w + kWeaponLevel, static_cast<uint32_t>(e.level));
            setWord(rdram, w + kWeaponMode, static_cast<uint32_t>(e.mode));
            setWord(rdram, w + kWeaponDamage, static_cast<uint32_t>(std::max(0, e.damage)));
            setFlt(rdram, w + kWeaponMph, e.speed);
            setFlt(rdram, w + kWeaponHeading, e.angle);
            setFlt(rdram, w + kWeaponPosition, e.x);
            setFlt(rdram, w + kWeaponPosition + 4u, e.y);
            setFlt(rdram, w + kWeaponPosition + 8u, e.z);
            if (model != 0u)
            {
                setFlt(rdram, model + kCsPosition, e.x);
                setFlt(rdram, model + kCsPosition + 4u, e.y);
                setFlt(rdram, model + kCsPosition + 8u, e.z);
                setFlt(rdram, model + kCsYaw, e.angle);
            }
            emitLocked(e);
        }

        void vehicleTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int victimIndex = -1;
            int attackerIndex = -1;
            uint32_t victim = 0u;
            float before = 0.0f;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            victim = getRegU32(ctx, 4);
            if (victim != 0u && g_game != 0u)
            {
                victimIndex = carIndex(rdram, g_game, victim);
                attackerIndex = carByOwnerId(rdram, g_game, getRegU32(ctx, 7));
                before = flt(rdram, victim + kHealth);
                x = flt(rdram, victim + kPosition);
                y = flt(rdram, victim + kPosition + 4u);
                z = flt(rdram, victim + kPosition + 8u);
                if (victimIndex >= 0)
                {
                    float damage = static_cast<float>(static_cast<int32_t>(getRegU32(ctx, 6)));
                    if (tmb::rules::online())
                    {
                        const uint32_t kind = word(rdram, victim + kKind);
                        if (word(rdram, victim + kSpecialActive) != 0u)
                        {
                            if (kind == 0x160u)
                                damage *= 0.25f; // Axel's special
                            else if (kind == 0x1a0u)
                                damage *= 0.5f; // Darkside's special
                        }
                        const int victimRelic = g_relic[victimIndex];
                        const int attackerRelic = attackerIndex >= 0 ? g_relic[attackerIndex] : -1;
                        if (attackerRelic == 0 && attackerIndex != victimIndex) // Slayer: damage given x2
                            damage *= 2.0f;
                        if (victimRelic == 1) // Defiance: damage taken x0.42
                            damage *= 0.42f;
                    }
                    if (g_damageCallback)
                    {
                        const bool keep = g_damageCallback(victimIndex, attackerIndex, damage);
                        if (!keep)
                            damage = 0.0f;
                    }
                    damage = std::max(0.0f, damage);
                    SET_GPR_U32(ctx, 6, static_cast<uint32_t>(static_cast<int32_t>(std::lround(damage))));
                }
            }
            tmb::original(vehicleTakeHit__7VehicleP8_fvectorii_0x1ad208, rdram, ctx, runtime);
            if (victimIndex >= 0)
            {
                const float after = flt(rdram, victim + kHealth);
                if (after < before)
                {
                    const float dealt = before - after;
                    if (tmb::rules::online())
                    {
                        if (attackerIndex >= 0 && attackerIndex < kCarLimit && attackerIndex != victimIndex)
                        {
                            const int aRelic = g_relic[attackerIndex];
                            if (aRelic == 8) // Parasite: 70% of damage given comes back as health
                            {
                                const uint32_t av = carAddress(attackerIndex);
                                if (av != 0u && byte(rdram, av + kDead) == 0u)
                                {
                                    const float mh = flt(rdram, av + kMaxHealth);
                                    const float ah = flt(rdram, av + kHealth);
                                    if (ah > 0.0f && ah < mh)
                                        setFlt(rdram, av + kHealth, std::min(mh, ah + 0.7f * dealt));
                                }
                            }
                            if (aRelic == 4 && g_relic[victimIndex] >= 0) // Relic Buster knocks the relic off
                                applyRelicLocked(victimIndex, -1);
                            if (aRelic == 11 && byte(rdram, victim + kDead) == 0u && g_relic[victimIndex] != 1)
                            {
                                R5900Context fire = *ctx;
                                SET_GPR_U32(&fire, 4, victim);
                                tmb::original(SetCarOnFire__7Vehicle_0x1b0560, rdram, &fire, runtime);
                            }
                        }
                        if (g_relic[victimIndex] == 3 && attackerIndex >= 0 && attackerIndex < kCarLimit &&
                            attackerIndex != victimIndex && byte(rdram, victim + kShieldUp) != 0u)
                        {
                            const uint32_t av = carAddress(attackerIndex);
                            if (av != 0u)
                            {
                                const float ah = flt(rdram, av + kHealth);
                                const float reflected = std::min(ah, dealt);
                                if (reflected > 0.0f)
                                {
                                    setFlt(rdram, av + kHealth, std::max(0.0f, ah - reflected));
                                    Event back;
                                    back.type = EventType::Damage;
                                    back.car = attackerIndex;
                                    back.other = victimIndex;
                                    back.value = reflected;
                                    back.x = flt(rdram, av + kPosition);
                                    back.y = flt(rdram, av + kPosition + 4u);
                                    back.z = flt(rdram, av + kPosition + 8u);
                                    emitLocked(back);
                                }
                            }
                        }
                    }
                    Event e;
                    e.type = EventType::Damage;
                    e.car = victimIndex;
                    e.other = attackerIndex;
                    e.value = dealt;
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
            uint32_t vehicle = 0u;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            vehicle = getRegU32(ctx, 4);
            car = carIndex(rdram, g_game, vehicle);
            if (car >= 0)
            {
                x = flt(rdram, vehicle + kPosition);
                y = flt(rdram, vehicle + kPosition + 4u);
                z = flt(rdram, vehicle + kPosition + 8u);
                if (g_deathCallback && !g_deathCallback(car))
                {
                    if (flt(rdram, vehicle + kHealth) <= 0.0f)
                        setFlt(rdram, vehicle + kHealth, 1.0f);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            tmb::original(vehicleBlowUpCar__7Vehicle_0x1ae2f0, rdram, ctx, runtime);
            if (car >= 0)
            {
                if (g_relic[car] >= 0)
                    applyRelicLocked(car, -1);
                Event e;
                e.type = EventType::Death;
                e.car = car;
                e.x = x;
                e.y = y;
                e.z = z;
                emitLocked(e);
            }
        }

        bool givePickupLocked(int car, int kind);

        void pickupsTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            int car = -1, kind = -1, pickup = -1;
            uint32_t cs = 0u;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t pickups = getRegU32(ctx, 4);
            car = carIndex(rdram, g_game, getRegU32(ctx, 5));
            cs = getRegU32(ctx, 6);
            if (car >= 0)
            {
                pickup = pickupNumber(pickups, cs);
                kind = pickupKind(pickups, cs);
                if (cs != 0u)
                {
                    x = flt(rdram, cs + 0x10u);
                    y = flt(rdram, cs + 0x14u);
                    z = flt(rdram, cs + 0x18u);
                }
                if (g_pickupCallback && !g_pickupCallback(car, pickup, kind))
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
                if (kind == 17)
                {
                    // Full health (TMBO) is not a retail pickup type: apply it here and hide the pickup.
                    givePickupLocked(car, 17);
                    if (cs != 0u)
                        setByte(rdram, cs + 0xcu, 0u);
                    Event e;
                    e.type = EventType::Pickup;
                    e.car = car;
                    e.kind = 17;
                    e.pickup = pickup;
                    e.x = x;
                    e.y = y;
                    e.z = z;
                    emitLocked(e);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            tmb::original(TakeHit__7PickupsP7VehicleP3_csb_0x155c10, rdram, ctx, runtime);
            if (car >= 0 && cs != 0u)
            {
                if (byte(rdram, cs + 0xcu) == 0u) // the pickup's cs drawMe cleared: it was taken
                {
                    Event e;
                    e.type = EventType::Pickup;
                    e.car = car;
                    e.kind = kind;
                    e.pickup = pickup;
                    e.x = x;
                    e.y = y;
                    e.z = z;
                    emitLocked(e);
                }
            }
        }

        // Online the host runs pickup respawn timers; the game's own timers stay off.
        void updatePickupsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online())
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(UpdatePickups__7Pickups_0x155318, rdram, ctx, runtime);
        }

        // Online respawns are placed by the host with placeCar(); the game's own placement is off after the match starts.
        void gameGetStartPointOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online() && ruleStep() > 0u)
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(gameGetStartPoint__7TheGameP7Vehiclei_0x133ed8, rdram, ctx, runtime);
        }

        void fodderRespawnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online())
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(fodderRespawn__7Vehicle_0x12b418, rdram, ctx, runtime);
        }

        int defaultPickupCount(int kind)
        {
            switch (kind)
            {
            case 0: return 30;
            case 1: return 2;
            case 2: return 2;
            case 3: return 1;
            case 4: return 1;
            case 5: return 1;
            case 6: return 1;
            case 7: return 100;
            case 8: return 15;
            case 9: return 1;
            case 17: return 100;
            default: return 0;
            }
        }

        int pickupCountFor(uint8_t *rdram, int kind)
        {
            const int fallback = defaultPickupCount(kind);
            if (rdram != nullptr && kind >= 0 && kind < 17)
            {
                const int value = static_cast<int>(word(rdram, kPickupCountData + 4u * static_cast<uint32_t>(kind)));
                if (value > 0 && value < 10000)
                    return value;
            }
            return fallback;
        }

        int pickupWeaponSlot(uint8_t *rdram, int kind)
        {
            if (kind < 0 || kind > 16)
                return -1;
            int slot = kind;
            if (rdram != nullptr)
            {
                const uint32_t value = word(rdram, kPickupWeaponMapping + 4u * static_cast<uint32_t>(kind));
                if (value <= 8u)
                    slot = static_cast<int>(value);
            }
            return slot >= 0 && slot <= 8 ? slot : -1;
        }

        int maxMachineGunAmmo(int car)
        {
            return car >= 0 && car < kCarLimit && g_relic[car] == 5 ? 120 : 60;
        }
        int maxMissileAmmo(int car)
        {
            return car >= 0 && car < kCarLimit && g_relic[car] == 5 ? 45 : 30;
        }

        // Give a pickup's contents directly (PICKUPS.md). Full health (17) stands in for the map pickup.
        bool givePickupLocked(int car, int kind)
        {
            if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
                return false;
            const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
            if (word(g_rdram, vehicle + kDead) != 0u)
                return false;
            const int amount = pickupCountFor(g_rdram, kind) *
                               ((g_relic[car] == 5 && kind != 17 && tmb::rules::online()) ? 2 : 1);
            switch (kind)
            {
            case 0:
            {
                const int old = static_cast<int>(word(g_rdram, vehicle + kWeaponAmmo));
                const int next = std::min(maxMachineGunAmmo(car), old + amount);
                setWord(g_rdram, vehicle + kWeaponAmmo, static_cast<uint32_t>(std::max(0, next)));
                return true;
            }
            case 1:
            case 2:
            case 3:
            case 4:
            case 5:
            case 6:
            case 9:
            {
                if (kind == 3 && (word(g_rdram, vehicle + 0x2354u) != 0u || word(g_rdram, vehicle + 0x2380u) != 0u ||
                                  word(g_rdram, vehicle + 0x2398u) != 0u))
                    return false;
                int total = 0;
                for (int i = 1; i <= 8; ++i)
                    total += static_cast<int>(word(g_rdram, vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(i)));
                const int slot = pickupWeaponSlot(g_rdram, kind);
                if (slot < 1 || slot > 8)
                    return false;
                const int room = maxMissileAmmo(car) - total;
                if (room <= 0)
                    return false;
                const int add = std::min(amount, room);
                const uint32_t at = vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(slot);
                setWord(g_rdram, at, word(g_rdram, at) + static_cast<uint32_t>(add));
                if (total == 0)
                    setWord(g_rdram, vehicle + kLauncherWeapon, static_cast<uint32_t>(slot));
                return true;
            }
            case 7:
            {
                const float turbo = std::min(100.0f, flt(g_rdram, vehicle + kTurbo) + static_cast<float>(amount));
                setFlt(g_rdram, vehicle + kTurbo, turbo);
                return true;
            }
            case 8:
            {
                const float maxHealth = flt(g_rdram, vehicle + kMaxHealth);
                const float health = flt(g_rdram, vehicle + kHealth);
                const float add = maxHealth * static_cast<float>(amount) * 0.01f;
                setFlt(g_rdram, vehicle + kHealth, std::min(maxHealth, health + add));
                return true;
            }
            case 17:
                setFlt(g_rdram, vehicle + kHealth, flt(g_rdram, vehicle + kMaxHealth));
                return true;
            default:
                return false; // 10..16 are story unlockables
            }
        }

        void processPendingLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            while (!g_pending.empty())
            {
                const Pending p = g_pending.front();
                g_pending.pop_front();
                switch (p.type)
                {
                case Pending::Type::Fire:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle == 0u || p.weapon < 0 || p.weapon >= 0x24)
                        break;
                    const uint32_t weapons = g_game + kWeaponsBase;
                    bool before[kWeaponCount] = {};
                    for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                        before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
                    const uint32_t sp = (getRegU32(ctx, 29) - 0x40u) & ~0x0Fu;
                    const uint32_t vec = sp + 0x10u;
                    setFlt(rdram, vec, p.x);
                    setFlt(rdram, vec + 4u, p.y);
                    setFlt(rdram, vec + 8u, p.z);
                    setFlt(rdram, vec + 12u, 1.0f);
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 29, sp);
                    SET_GPR_U32(&call, 4, weapons);
                    SET_GPR_U32(&call, 5, static_cast<uint32_t>(p.weapon));
                    SET_GPR_U32(&call, 6, vehicle);
                    SET_GPR_U32(&call, 7, p.target >= 0 ? carAddress(p.target) : 0u);
                    SET_GPR_U32(&call, 8, vec);
                    tmb::original(CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, &call, runtime);
                    const int slot = findNewWeapon(weapons, before);
                    if (slot >= 0)
                    {
                        const uint32_t w = weaponSlotAddress(weapons, slot);
                        setWord(rdram, w + kWeaponLevel, static_cast<uint32_t>(std::max(0, p.level)));
                        setWord(rdram, w + kWeaponMode, static_cast<uint32_t>(std::max(0, p.mode)));
                        setFlt(rdram, w + kWeaponMph, p.speed);
                        setFlt(rdram, w + kWeaponHeading, p.angle);
                        setFlt(rdram, w + kWeaponPosition, p.x);
                        setFlt(rdram, w + kWeaponPosition + 4u, p.y);
                        setFlt(rdram, w + kWeaponPosition + 8u, p.z);
                        const uint32_t model = word(rdram, w + kWeaponModel);
                        if (model != 0u)
                        {
                            setFlt(rdram, model + kCsPosition, p.x);
                            setFlt(rdram, model + kCsPosition + 4u, p.y);
                            setFlt(rdram, model + kCsPosition + 8u, p.z);
                            setFlt(rdram, model + kCsYaw, p.angle);
                        }
                    }
                    break;
                }
                case Pending::Type::Place:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle == 0u)
                        break;
                    const uint32_t sp = (getRegU32(ctx, 29) - 0x60u) & ~0x0Fu;
                    R5900Context init = *ctx;
                    SET_GPR_U32(&init, 29, sp);
                    SET_GPR_U32(&init, 4, vehicle);
                    tmb::original(vehicleInit__7Vehicle_0x1a3ef8, rdram, &init, runtime);
                    const uint32_t vec = sp + 0x10u;
                    setFlt(rdram, vec, p.x);
                    setFlt(rdram, vec + 4u, p.y + 5.0f);
                    setFlt(rdram, vec + 8u, p.z);
                    setFlt(rdram, vec + 12u, 1.0f);
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 29, sp);
                    SET_GPR_U32(&call, 4, vehicle);
                    SET_GPR_U32(&call, 5, vec);
                    call.f[12] = p.angle;
                    tmb::original(vehicleSetToPosition__7VehicleP8_fvectorf_0x1a3c68, rdram, &call, runtime);
                    break;
                }
                case Pending::Type::PickupKind:
                {
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 4, g_game + kPickupsBase);
                    SET_GPR_U32(&call, 5, static_cast<uint32_t>(p.pickup));
                    SET_GPR_U32(&call, 6, static_cast<uint32_t>(p.kind));
                    tmb::original(ChangePickupType__7Pickupsii_0x155a68, rdram, &call, runtime);
                    break;
                }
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
        state.turningSpeed = flt(g_rdram, vehicle + kTurningSpeed);
        state.health = flt(g_rdram, vehicle + kHealth);
        state.maxHealth = flt(g_rdram, vehicle + kMaxHealth);
        bytes(g_rdram, vehicle + kInputs, state.inputs, kInputCount);
        state.state = word(g_rdram, vehicle + kState);
        state.kind = word(g_rdram, vehicle + kKind);
        state.player = word(g_rdram, vehicle + kPlayer);
        state.specialActive = word(g_rdram, vehicle + kSpecialActive);
        state.specialTimer = word(g_rdram, vehicle + kSpecialTimer);
        state.states = 0u;
        if (state.specialActive != 0u)
        {
            if (state.kind == 0xa0u)
                state.states |= 0x0007u;
            if (state.kind == 0x160u || state.kind == 0x120u)
                state.states |= 0x0100u;
        }
        if (byte(g_rdram, vehicle + kJumping) != 0u)
            state.states |= 0x0008u;
        if (byte(g_rdram, vehicle + kShieldUp) != 0u)
            state.states |= 0x0010u;
        if (byte(g_rdram, vehicle + kFrozen) != 0u)
            state.states |= 0x0020u;
        if (byte(g_rdram, vehicle + kCloaked) != 0u)
            state.states |= 0x0040u;
        if (byte(g_rdram, vehicle + kFlag49e) != 0u)
            state.states |= 0x0080u;
        state.weaponBits = 0u;
        for (int i = 0; i < 9; ++i)
        {
            state.ammo[i] = word(g_rdram, vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(i));
            if (state.ammo[i] != 0u)
                state.weaponBits |= static_cast<uint16_t>(1u << i);
        }
        state.chosenWeapon = static_cast<uint8_t>(std::clamp(word(g_rdram, vehicle + kLauncherWeapon), 0u, 255u));
        state.weaponLevel = state.chosenWeapon < 35u
                                ? word(g_rdram, vehicle + kWeaponVariant + 4u * static_cast<uint32_t>(state.chosenWeapon))
                                : 0u;
        state.turbo = flt(g_rdram, vehicle + kTurbo);
        state.energy = static_cast<float>(word(g_rdram, vehicle + kEnergy));
        state.maxEnergy = static_cast<float>(word(g_rdram, vehicle + kEnergyMax));
        state.dead = byte(g_rdram, vehicle + kDead);
        state.blowUpPending = byte(g_rdram, vehicle + kBlowUpPending);
        state.flags = 0u;
        if (state.specialActive != 0u)
            state.flags |= 0x01u; // special running
        if (cs == 0u || byte(g_rdram, cs + 0xcu) != 0u)
            state.flags |= 0x02u; // visible
        if (state.dead != 0u)
        {
            state.flags |= 0x20u; // dead
            if (byte(g_rdram, vehicle + 0x478u) == 0u)
                state.flags |= 0x08u; // just died
        }
        if (byte(g_rdram, vehicle + kFlag218c) != 0u)
            state.flags |= 0x80u;
        return true;
    }

    bool setCar(int car, const CarState &state)
    {
        if (!setCarPosition(car, state.x, state.y, state.z) || !setCarSpeed(car, state.speed) ||
            !setCarHeading(car, state.heading) || !setCarHealth(car, state.health) || !setCarInputs(car, state.inputs) ||
            !setCarState(car, state.state))
            return false;
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        setFlt(g_rdram, vehicle + kTurningSpeed, state.turningSpeed);
        setByte(g_rdram, vehicle + kJumping, (state.states & 0x0008u) ? 1u : 0u);
        setByte(g_rdram, vehicle + kShieldUp, (state.states & 0x0010u) ? 1u : 0u);
        setByte(g_rdram, vehicle + kFrozen, (state.states & 0x0020u) ? 1u : 0u);
        setByte(g_rdram, vehicle + kCloaked, (state.states & 0x0040u) ? 1u : 0u);
        setByte(g_rdram, vehicle + kFlag49e, (state.states & 0x0080u) ? 1u : 0u);
        for (int i = 0; i < 9; ++i)
            setWord(g_rdram, vehicle + kWeaponAmmo + 4u * static_cast<uint32_t>(i), state.ammo[i]);
        setWord(g_rdram, vehicle + kLauncherWeapon, state.chosenWeapon);
        if (state.chosenWeapon < 35u)
            setWord(g_rdram, vehicle + kWeaponVariant + 4u * static_cast<uint32_t>(state.chosenWeapon), state.weaponLevel);
        uint32_t specialActive = state.specialActive;
        if (state.states & 0x0007u || state.states & 0x0100u)
            specialActive = 1u;
        setWord(g_rdram, vehicle + kSpecialActive, specialActive);
        setWord(g_rdram, vehicle + kSpecialTimer, state.specialTimer);
        setFlt(g_rdram, vehicle + kTurbo, state.turbo);
        setWord(g_rdram, vehicle + kEnergy, static_cast<uint32_t>(std::max(0.0f, state.energy)));
        setWord(g_rdram, vehicle + kEnergyMax, static_cast<uint32_t>(std::max(0.0f, state.maxEnergy)));
        setByte(g_rdram, vehicle + kDead, state.dead);
        setByte(g_rdram, vehicle + kBlowUpPending, state.blowUpPending);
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

    bool setRelic(int car, int relic)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || relic < -1 || relic > 11)
            return false;
        applyRelicLocked(car, relic);
        return true;
    }

    int getRelic(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return -1;
        return g_relic[car];
    }

    void onVehicleInitDynamics(uint8_t *rdram, uint32_t vehicle)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (!tmb::rules::online() || g_game == 0u)
            return;
        const int car = carIndex(rdram, g_game, vehicle);
        if (car >= 0 && g_relic[car] == 6)
            reapplyRestorationLocked(car, true);
    }

    void setEventCallback(std::function<void(const Event &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_callback = std::move(callback);
    }

    void setDamageCallback(std::function<bool(int, int, float &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_damageCallback = std::move(callback);
    }

    void setDeathCallback(std::function<bool(int)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_deathCallback = std::move(callback);
    }

    void setPickupCallback(std::function<bool(int, int, int)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_pickupCallback = std::move(callback);
    }

    void setShotCallback(std::function<bool(Event &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_shotCallback = std::move(callback);
    }

    bool killCar(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        setFlt(g_rdram, vehicle + kHealth, 0.0f);
        setByte(g_rdram, vehicle + kBlowUpPending, 1u);
        return true;
    }

    bool hidePickup(int pickup)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const uint32_t slot = pickupSlot(static_cast<uint32_t>(pickup));
        if (slot == 0u)
            return false;
        const uint32_t cs = word(g_rdram, slot + kPickupSlotCs);
        if (cs == 0u)
            return false;
        setByte(g_rdram, cs + 0xcu, 0u); // drawMe off; keep the pickup state (no KillPickup)
        return true;
    }

    bool showPickup(int pickup)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const uint32_t slot = pickupSlot(static_cast<uint32_t>(pickup));
        if (slot == 0u)
            return false;
        const uint32_t cs = word(g_rdram, slot + kPickupSlotCs);
        if (cs == 0u)
            return false;
        setWord(g_rdram, slot + kPickupSlotSuppressed, 0u);
        setByte(g_rdram, cs + 0xcu, 1u);
        return true;
    }

    bool setPickupKind(int pickup, int kind)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || pickup < 0 || pickup > 104 || kind < 0 || kind > 17)
            return false;
        const uint32_t slot = pickupSlot(static_cast<uint32_t>(pickup));
        if (slot == 0u)
            return false;
        if (kind == 17)
        {
            // Full health is not a retail pickup type: keep the visual node and mark the slot 17 for our TakeHit.
            setWord(g_rdram, slot + kPickupSlotKind, 17u);
            return true;
        }
        Pending p;
        p.type = Pending::Type::PickupKind;
        p.pickup = pickup;
        p.kind = kind;
        g_pending.push_back(p);
        return true;
    }

    bool givePickup(int car, int kind)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        return givePickupLocked(car, kind);
    }

    bool fireWeapon(int car, int weapon, int level, float fromX, float fromY, float fromZ, float angle, int target,
                    float speed, int mode)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || weapon < 0 || weapon >= 0x24 ||
            target < -1 || target >= kCarLimit || !std::isfinite(fromX) || !std::isfinite(fromY) ||
            !std::isfinite(fromZ) || !std::isfinite(angle) || !std::isfinite(speed))
            return false;
        Pending p;
        p.type = Pending::Type::Fire;
        p.car = car;
        p.weapon = weapon;
        p.level = level;
        p.x = fromX;
        p.y = fromY;
        p.z = fromZ;
        p.angle = angle;
        p.target = target;
        p.speed = speed;
        p.mode = mode;
        g_pending.push_back(p);
        return true;
    }

    bool placeCar(int car, float x, float y, float z, float angle)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !std::isfinite(x) ||
            !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(angle))
            return false;
        Pending p;
        p.type = Pending::Type::Place;
        p.car = car;
        p.x = x;
        p.y = y;
        p.z = z;
        p.angle = angle;
        g_pending.push_back(p);
        return true;
    }

    void setBeforeStepCallback(std::function<void(uint64_t)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_beforeStepCallback = std::move(callback);
    }

    void setAfterStepCallback(std::function<void(uint64_t)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_afterStepCallback = std::move(callback);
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

    void vehicleResetStrengthOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t vehicleArg = getRegU32(ctx, 4);
        tmb::original(vehicleResetStrength__7Vehicle_0x1aee40, rdram, ctx, runtime);
        if (!tmb::rules::online())
            return;
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        const int car = carIndex(rdram, g_game, vehicleArg);
        if (car >= 0 && g_relic[car] == 6)
            reapplyRestorationLocked(car, true);
    }

    // Defiance: the car cannot be set on fire.
    void setCarOnFireOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (tmb::rules::online())
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const int car = carIndex(rdram, g_game, getRegU32(ctx, 4));
            if (car >= 0 && g_relic[car] == 1)
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
        }
        tmb::original(SetCarOnFire__7Vehicle_0x1b0560, rdram, ctx, runtime);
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
        runtime.registerFunction(kWeaponsCreateWeapon, &weaponsCreateWeaponOverride);
        runtime.registerFunction(kVehicleTakeHit, &vehicleTakeHitOverride);
        runtime.registerFunction(kVehicleBlowUp, &vehicleBlowUpOverride);
        runtime.registerFunction(kPickupsTakeHit, &pickupsTakeHitOverride);
        runtime.registerFunction(kUpdatePickups, &updatePickupsOverride);
        runtime.registerFunction(kGameGetStartPoint, &gameGetStartPointOverride);
        runtime.registerFunction(kFodderRespawn, &fodderRespawnOverride);
        runtime.registerFunction(kDispatchHit, &dispatchHitOverride);
        runtime.registerFunction(kUpdateSpecial, &updateSpecialOverride);
        runtime.registerFunction(kGetLockOn, &getLockOnOverride);
        runtime.registerFunction(kVehicleResetStrength, &vehicleResetStrengthOverride);
        runtime.registerFunction(kSetCarOnFire, &setCarOnFireOverride);
    }

    void onRuleStep(uint8_t *rdram, uint32_t game)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (game != 0u)
            g_game = game;
        ++g_ruleStep;
        if (tmb::rules::online())
        {
            enforceOnlineAmmoCapsLocked();
            updateOnlineSpecialsLocked();
            updateRelicsLocked();
        }
        if (g_beforeStepCallback)
            g_beforeStepCallback(g_ruleStep);
    }

    void onRuleStepEnd(uint8_t *rdram, uint32_t game)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (game != 0u)
            g_game = game;
        if (g_afterStepCallback)
            g_afterStepCallback(g_ruleStep);
    }

    void onGameUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (g_game == 0u || g_pending.empty())
            return;
        processPendingLocked(rdram, ctx, runtime);
    }
}
