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
    void hitVehicleAtLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle,
                            float x, float y, float z, uint32_t damage, uint32_t attackerOwnerId);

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
                           kGetLockOn = 0x0014ba40u, kGetClosestCar = 0x0014bea0u,
                           kUpdateSpecial = 0x0014dae0u, kFireSpecial = 0x00149718u,
                           kMathfManhatDist2D = 0x001dbbf0u, kMathfRand = 0x001dc248u,
                           kMathfMulTransVec = 0x001da298u, kHdHatTest = 0x001cec90u,
                           kHdPntSphereTest = 0x001c4e70u,
                           kVehicleResetStrength = 0x001aee40u, kSetCarOnFire = 0x001b0560u,
                           kVehicleUpdate = 0x001a83a8u, kAddMessage = 0x00112358u,
                           kPlayUniversalYouDidGoodSound = 0x001867c0u, kCollisInitFirstFrame = 0x00115b48u,
                           kHdReparentCsGrid = 0x001c89e8u, kHierSetCameraVehiclePos = 0x001d5028u,
                           kMathfCopyVector = 0x001daf88u, kMathfCopyMatrix = 0x001daff8u,
                           kMathfUnitMatrix = 0x001db098u, kMathfSetFVector = 0x001dc008u,
                           kHierSetSwitch = 0x001d4ff8u, kShadow2ndOnOff = 0x0015e598u,
                           kPlayCloakingSound = 0x0016cc70u, kParticleCreateFx = 0x001e67d0u,
                           kParticleKillFx = 0x001e70b0u, kVehicleInitJump = 0x001abd80u,
                           kAnimationGetHandle = 0x001bdc20u, kAnimationStart = 0x001bde30u,
                           kDetonateWeapon = 0x001b9b68u, kHalHD = 0x001b65e0u, kRockHD = 0x001b6bf0u,
                           kUpdateRockTrans = 0x001b3e28u, kSpikeHD = 0x001b6388u, kSkillHD = 0x001b5678u,
                           kKillWeapon = 0x001b9550u;
        constexpr uint32_t kPlayerPos = 0x004fc430u, kCameraViewFlags = 0x001504d4u, kHudsBase = 0x001abe50u,
                           kHudStride = 0xa00u, kGoodSoundOffset = 0x7e4u, kAiRecordsBase = 0x00142990u,
                           kComboStride = 0x7e4u, kRemoteViewIndex = 3u; 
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
                           kCsYaw = 0x68u, kCsPitch = 0x60u, kCsRoll = 0x64u, kLauncherWeapon = 0x2140u, kFlag218c = 0x218cu,
                           kLauncherBackward = 0x2144u, kMuzzle = 0x2760u, kEnergy = 0x2214u,
                           kEnergyMax = 0x2218u, kWeaponVariant = 0x2238u, kWeaponAmmo = 0x22c4u,                            kSpecialActive = 0x23bcu, kSpecialTimer = 0x23c0u, kSpecialPhase = 0x23c4u,
                           kSpecialShotDelay = 0x21d8u, kSpecialTarget = 0x2434u,
                           kSpecialAimCs = 0x2438u, kAssassinFlag = 0x49bu, kFakeCsOffset = 0x1b3f00u,
                           kSpecialRechargeTimer = 0x23b4u, kSpecialRechargeMax = 0x23b8u,
                           kChargerCharge = 0x220cu, kChargerChargeMax = 0x2210u, kMegaGuns = 0x2234u,
                           kShadowCs = 0x201cu, kFlag49e = 0x49eu, kShieldTime = 0x454u, kCloakTime = 0x458u,
                           kUncloakCountdown = 0x45cu, kFrozenTime = 0x448u, kFreezeFrame = 0x44cu,
                           kFrozenHits = 0x450u, kDriftSlipLimit = 0x424u, kIceChopArmed = 0x486u,
                           kShieldSwitch = 0x204cu, kShieldSwitch2 = 0x2050u, kFreezeSwitch = 0x2044u,
                           kFreezeSwitch2 = 0x2048u, kFlags488Byte3 = 0x48bu, kSpecialFx = 0x27fcu,
                           kSpecialHitFx = 0x2800u, kCloakFx = 0x2b10u, kCarId = 0x20a4u, kCarAge = 0x20a0u,
                           kTestPosition2 = 0x270u, kMatrixD0 = 0xd0u, kMatrix50 = 0x50u, kMatrix90 = 0x90u,
                           kMatrix190 = 0x190u, kVec1e0 = 0x1e0u, kVec1f0 = 0x1f0u, kVec220 = 0x220u,
                           kVec280 = 0x280u, kAirborne = 0x1ef8u, kSalvoStamp = 0x2504u, kSalvoHits = 0x2508u,
                           kCanJump = 0x47fu, kFieldsSinceSpawn = 0x2104u; 
        constexpr uint32_t kPickupSlots = 0x44u, kPickupSlotStride = 0xcu, kPickupSlotCount = 0x2158u,
                           kPickupSlotSuppressed = 0u, kPickupSlotKind = 4u, kPickupSlotCs = 8u;
        constexpr uint32_t kWeaponPool = 0xa0u, kWeaponStride = 0x1c0u, kWeaponCount = 100u;
        constexpr uint32_t kWeaponDamage = 0x8u, kWeaponKind = 0x14u, kWeaponLevel = 0x18u, kWeaponMode = 0x1cu,
                           kWeaponOwnAngles = 0x3cu, kWeaponOwnerId = 0x44u, kWeaponMph = 0x70u, kWeaponHitStart = 0x80u,
                           kWeaponVelocityZ = 0x98u, kWeaponHeading = 0xc8u, kWeaponOwner = 0x110u,
                           kWeaponTarget = 0x114u, kWeaponPosition = 0x120u, kWeaponModel = 0x130u;
        constexpr uint32_t kWeaponAge = 4u, kWeaponKindOffset = 0x14u, kWeaponDropped = 0x1cu, kWeaponStateKind = 0x20u;
        constexpr int kPickupFullHealthCount = 105;
        constexpr int kCarLimit = 8;

        std::recursive_mutex g_mutex;
        uint8_t *g_rdram = nullptr;
        uint32_t g_game = 0u;
        bool g_testMatch = false;
        bool g_testEnabled = false;
        uint64_t g_ruleStep = 0;
        std::atomic<bool> g_matchStarted{false};
        bool g_skillMessageAdjust = false;
        bool g_tankcarReach = false;
        bool g_tankcarFlameMiss = false;
        bool g_tankcarFlameHit = false;
        bool g_rockSlopeAdjust = false;
        bool g_deathApproved[kCarLimit] = {};
        uint8_t g_pickupFullHealth[kPickupFullHealthCount] = {};
        uint8_t g_halLanded[kWeaponCount] = {};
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
            uint64_t roadkillStep = ~0ull;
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
            enum class Type : uint8_t { Fire, Place, PickupKind, Jump, ShieldOn, ShieldOff, FreezeOn, FreezeOff, CloakOn, CloakOff } type = Type::Fire;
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

        void invokeAt(uint8_t *rdram, PS2Runtime *runtime, const R5900Context *base, uint32_t sp, RecompiledFunction fn,
                      uint32_t a0, uint32_t a1 = 0u, uint32_t a2 = 0u, uint32_t a3 = 0u, uint32_t t0 = 0u, uint32_t t1 = 0u,
                      float f12 = 0.0f, float f13 = 0.0f, float f14 = 0.0f)
        {
            R5900Context call = *base;
            SET_GPR_U32(&call, 29, sp);
            SET_GPR_U32(&call, 4, a0);
            SET_GPR_U32(&call, 5, a1);
            SET_GPR_U32(&call, 6, a2);
            SET_GPR_U32(&call, 7, a3);
            SET_GPR_U32(&call, 8, t0);
            SET_GPR_U32(&call, 9, t1);
            call.f[12] = f12;
            call.f[13] = f13;
            call.f[14] = f14;
            tmb::original(fn, rdram, &call, runtime);
        }

        float manhattanDist(const uint8_t *rdram, uint32_t a, uint32_t b)
        {
            float v[3] = {std::fabs(flt(rdram, a) - flt(rdram, b)),
                          std::fabs(flt(rdram, a + 4u) - flt(rdram, b + 4u)),
                          std::fabs(flt(rdram, a + 8u) - flt(rdram, b + 8u))};
            if (v[0] < v[1]) std::swap(v[0], v[1]);
            if (v[0] < v[2]) std::swap(v[0], v[2]);
            if (v[1] < v[2]) std::swap(v[1], v[2]);
            return v[0] + v[1] * (11.0f / 32.0f) + v[2] * 0.25f;
        }

        float manhattanDistPoint(const uint8_t *rdram, uint32_t b, float ax, float ay, float az)
        {
            float v[3] = {std::fabs(ax - flt(rdram, b)), std::fabs(ay - flt(rdram, b + 4u)),
                          std::fabs(az - flt(rdram, b + 8u))};
            if (v[0] < v[1]) std::swap(v[0], v[1]);
            if (v[0] < v[2]) std::swap(v[0], v[2]);
            if (v[1] < v[2]) std::swap(v[1], v[2]);
            return v[0] + v[1] * (11.0f / 32.0f) + v[2] * 0.25f;
        }

        int weaponIndex(uint32_t weapon)
        {
            if (g_game == 0u || weapon == 0u)
                return -1;
            const uint32_t base = g_game + kWeaponsBase + kWeaponPool;
            if (weapon < base || weapon >= base + kWeaponCount * kWeaponStride)
                return -1;
            const uint32_t off = weapon - base;
            if (off % kWeaponStride != 0u)
                return -1;
            const uint32_t i = off / kWeaponStride;
            return i < kWeaponCount ? static_cast<int>(i) : -1;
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
            if (g_pickupFullHealth[number] != 0u)
                return 17;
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
                const uint32_t vehicle = carAddress(i);
                if (vehicle != 0u)
                    setByte(rdram, vehicle + kAssassinFlag, 0u);
                g_deathApproved[i] = false;
                g_special[i] = OnlineSpecial{};
                std::memset(g_testInputs[i], 0, kInputCount);
            }
            std::memset(g_pickupFullHealth, 0, sizeof(g_pickupFullHealth));
            std::memset(g_halLanded, 0, sizeof(g_halLanded));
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
                setWord(rdram, vehicle + kPlayer, kRemoteViewIndex); // sentinel: arrays are 0..3, slot 3 has no local player
                setWord(rdram, vehicle + kHasCamera, 0u);   // remote cars have no camera
                setWord(rdram, vehicle + kViewIndex, kRemoteViewIndex); // sentinel; AddMessage/good sound drop it
                setWord(rdram, vehicle + kAiPointer, 0u);
                // Seven 0x7e4-byte controller records packed into the 0x3d40-byte AI record block (0x142990..0x1466d0):
                // 7 * 0x7e4 = 0x374c fits without touching drivers[0].
                const uint32_t record = game + kAiRecordsBase + static_cast<uint32_t>(remoteCount) * kComboStride;
                for (uint32_t off = 0; off < kComboStride; off += 4u)
                    setWord(rdram, record + off, 0u);
                setWord(rdram, record + 0x7b4u, 0xffffffffu); // padPort = -1 (unused AI record memory)
                setWord(rdram, vehicle + kController, record);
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
                    g_deathApproved[i] = false;
                    g_special[i] = OnlineSpecial{};
                    std::memset(g_testInputs[i], 0, kInputCount);
                }
                std::memset(g_pickupFullHealth, 0, sizeof(g_pickupFullHealth));
                std::memset(g_halLanded, 0, sizeof(g_halLanded));
                g_ruleStep = 0;
                g_matchStarted.store(false);
                g_pending.clear();
                g_events.clear();
            }
        }

        // The blow-up can be pending at the top of vehicleUpdate. Ask the death callback there, before the update
        // clears the pending byte and calls VehicleBlowUpCar; an approval is remembered so the blow-up hook does not
        // ask a second time for the same death.
        void vehicleUpdateOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t vehicle = getRegU32(ctx, 4);
                const int car = carIndex(rdram, g_game, vehicle);
                if (car >= 0 && g_deathCallback && byte(rdram, vehicle + kBlowUpPending) != 0u &&
                    word(rdram, vehicle + kAirborne) == 0u)
                {
                    if (!g_deathCallback(car))
                    {
                        setByte(rdram, vehicle + kBlowUpPending, 0u);
                        if (flt(rdram, vehicle + kHealth) <= 0.0f)
                            setFlt(rdram, vehicle + kHealth, 1.0f);
                    }
                    else
                    {
                        g_deathApproved[car] = true;
                    }
                }
            }
            tmb::original(vehicleUpdate__7Vehicle_0x1a83a8, rdram, ctx, runtime);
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

        bool adjustShotOnlineLocked(uint8_t *rdram, uint32_t w, Event &e);

        // Run the before-shot callback and emit the Shot event for one new weapon record (the online writeback
        // rules of the Shot event). Returns false when the callback cancels the shot.
        bool dispatchShotLocked(uint8_t *rdram, uint32_t w, Event &e)
        {
            const uint32_t model = word(rdram, w + kWeaponModel);
            const bool ownAngles = word(rdram, w + kWeaponOwnAngles) != 0u;
            if (g_shotCallback)
            {
                const int32_t beforeLevel = e.level, beforeMode = e.mode, beforeDamage = e.damage;
                const float beforeX = e.x, beforeY = e.y, beforeZ = e.z, beforeAngle = e.angle, beforeSpeed = e.speed;
                const bool keep = g_shotCallback(e);
                if (tmb::rules::online() && !keep)
                {
                    if (model != 0u)
                        setByte(rdram, model + 0xcu, 0u); // hide its model
                    setWord(rdram, w, 0u); // free the pool slot
                    return false;
                }
                if (!tmb::rules::online())
                {
                    emitLocked(e);
                    return true;
                }
                if (e.level != beforeLevel)
                    setWord(rdram, w + kWeaponLevel, static_cast<uint32_t>(std::max(0, e.level)));
                if (e.mode != beforeMode)
                    setWord(rdram, w + kWeaponMode, static_cast<uint32_t>(std::max(0, e.mode)));
                if (e.damage != beforeDamage)
                    setWord(rdram, w + kWeaponDamage, static_cast<uint32_t>(std::max(0, e.damage)));
                if (e.speed != beforeSpeed)
                    setFlt(rdram, w + kWeaponMph, e.speed);
                if (e.angle != beforeAngle)
                {
                    if (ownAngles)
                        setFlt(rdram, w + kWeaponHeading, e.angle);
                    else if (model != 0u)
                        setFlt(rdram, model + kCsYaw, e.angle);
                }
                if (e.x != beforeX || e.y != beforeY || e.z != beforeZ)
                {
                    if (model != 0u)
                    {
                        setFlt(rdram, model + kCsPosition, e.x);
                        setFlt(rdram, model + kCsPosition + 4u, e.y);
                        setFlt(rdram, model + kCsPosition + 8u, e.z);
                    }
                    setFlt(rdram, w + kWeaponHitStart, e.x);
                    setFlt(rdram, w + kWeaponHitStart + 4u, e.y);
                    setFlt(rdram, w + kWeaponHitStart + 8u, e.z);
                }
            }
            emitLocked(e);
            return true;
        }

        // Create a weapon through the game's Weapons::CreateWeapon. Level and mode are put in the car fields
        // CreateWeapon/InitWeapon read (+0x2238[kind] and +0x2144 backward), heading in the car model's angles, and
        // the muzzle point in +0x2760; the four are put back afterwards. The game then sets the weapon's model,
        // position, +0x80, matrices and level itself. Only speed is set afterwards. The 5th argument (targetPoint)
        // is always 0: target is the 4th argument. `notify` runs the Shot callback/event for local spawns that bypass
        // weaponsCreateWeaponOverride (Warthog's fireballs); remote replays must not notify.
        bool createWeaponLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int car, int kind, int level,
                                int targetCar, int mode, float x, float y, float z, float angle, float speed,
                                bool setSpeed, bool notify = false)
        {
            const uint32_t vehicle = carAddress(car);
            if (vehicle == 0u || kind < 0 || kind >= 0x24)
                return false;
            const uint32_t cs = carCs(vehicle);
            const uint32_t muzzle = vehicle + kMuzzle;
            const float oldMx = flt(rdram, muzzle), oldMy = flt(rdram, muzzle + 4u), oldMz = flt(rdram, muzzle + 8u);
            const uint32_t variantAddr = vehicle + kWeaponVariant + 4u * static_cast<uint32_t>(kind);
            const uint32_t oldVariant = word(rdram, variantAddr);
            const uint32_t oldBackward = word(rdram, vehicle + kLauncherBackward);
            const float oldPitch = cs != 0u ? flt(rdram, cs + kCsPitch) : 0.0f;
            const float oldRoll = cs != 0u ? flt(rdram, cs + kCsRoll) : 0.0f;
            const float oldYaw = cs != 0u ? flt(rdram, cs + kCsYaw) : 0.0f;
            setFlt(rdram, muzzle, x);
            setFlt(rdram, muzzle + 4u, y);
            setFlt(rdram, muzzle + 8u, z);
            setWord(rdram, variantAddr, static_cast<uint32_t>(std::max(0, level)));
            setWord(rdram, vehicle + kLauncherBackward, mode != 0 ? 1u : 0u);
            if (cs != 0u)
            {
                setFlt(rdram, cs + kCsPitch, 0.0f);
                setFlt(rdram, cs + kCsRoll, 0.0f);
                setFlt(rdram, cs + kCsYaw, angle);
            }
            const uint32_t weapons = g_game + kWeaponsBase;
            bool before[kWeaponCount] = {};
            for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
            const uint32_t sp = (getRegU32(ctx, 29) - 0x60u) & ~0x0Fu;
            R5900Context call = *ctx;
            SET_GPR_U32(&call, 29, sp);
            SET_GPR_U32(&call, 4, weapons);
            SET_GPR_U32(&call, 5, static_cast<uint32_t>(kind));
            SET_GPR_U32(&call, 6, vehicle);
            SET_GPR_U32(&call, 7, targetCar >= 0 ? carAddress(targetCar) : 0u);
            SET_GPR_U32(&call, 8, 0u); // targetPoint: 0 (target is arg a3)
            tmb::original(CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, &call, runtime);
            setFlt(rdram, muzzle, oldMx);
            setFlt(rdram, muzzle + 4u, oldMy);
            setFlt(rdram, muzzle + 8u, oldMz);
            setWord(rdram, variantAddr, oldVariant);
            setWord(rdram, vehicle + kLauncherBackward, oldBackward);
            if (cs != 0u)
            {
                setFlt(rdram, cs + kCsPitch, oldPitch);
                setFlt(rdram, cs + kCsRoll, oldRoll);
                setFlt(rdram, cs + kCsYaw, oldYaw);
            }
            const int slot = findNewWeapon(weapons, before);
            if (slot < 0)
                return false;
            const uint32_t w = weaponSlotAddress(weapons, slot);
            if (tmb::rules::online())
            {
                Event e{};
                e.type = EventType::Shot;
                e.car = car;
                const uint32_t target = word(rdram, w + kWeaponTarget);
                e.other = carIndex(rdram, g_game, target);
                e.targetObject = target;
                e.kind = static_cast<int32_t>(word(rdram, w + kWeaponKind));
                e.level = static_cast<int32_t>(word(rdram, w + kWeaponLevel));
                e.mode = static_cast<int32_t>(word(rdram, w + kWeaponMode));
                e.damage = static_cast<int32_t>(word(rdram, w + kWeaponDamage));
                e.speed = flt(rdram, w + kWeaponMph);
                if (!adjustShotOnlineLocked(rdram, w, e))
                    return false;
                if (notify && !dispatchShotLocked(rdram, w, e))
                    return false;
            }
            if (setSpeed)
                setFlt(rdram, w + kWeaponMph, speed);
            return true;
        }

        // Make one weapon with Weapons::CreateWeapon (used by Warthog's online fireballs).
        bool spawnWeaponLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int car, int kind, int targetCar,
                               float x, float y, float z)
        {
            const uint32_t vehicle = carAddress(car);
            if (vehicle == 0u)
                return false;
            const uint32_t cs = carCs(vehicle);
            const float angle = cs != 0u ? flt(rdram, cs + kCsYaw) : 0.0f;
            return createWeaponLocked(rdram, ctx, runtime, car, kind, 0, targetCar, 0, x, y, z, angle, 0.0f, false, true);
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
            if (e.kind == 0x1f) // fire ball (Warthog, Minion): 5 online
            {
                e.damage = 5;
                setWord(rdram, w + kWeaponDamage, 5u);
            }
            else if (e.kind == 0x0d && e.level == 1) // zoomie launched as kind 1: 5 online
            {
                e.damage = 5;
                setWord(rdram, w + kWeaponDamage, 5u);
            }
            OnlineSpecial &s = g_special[e.car];
            const uint32_t kind = word(rdram, vehicle + kKind);
            if (kind == 0x20u && e.kind == 0x11) // Roadkill: one volley per FireSpecial call
            {
                if (s.roadkillStep != g_ruleStep)
                {
                    s.roadkillStep = g_ruleStep;
                    s.shots = 0u;
                }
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
                return true;
            }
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
            if (kind == 0x60u && e.kind == 0x14) // Outlaw, up to 10 special shots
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
                    s.fireballTimer = kind == 0x180u ? 30u : 0u; // TMBO Warthog: first fireball after 30 steps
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
                setByte(g_rdram, vehicle + kAssassinFlag, 0u);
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
                    setByte(g_rdram, vehicle + kAssassinFlag, hide ? 1u : 0u);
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

        void jumpVehicleLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle,
                               uint32_t type);
        void vehicleTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void getLockOnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

        // Crazy 8's first shock is 16 online instead of 5; Warthog's flame damage is by chance; Darkside's ram hit
        // sends a 15 damage blast around 87 that throws cars up (type 3); Axel's rings do 45 / 22.
        void dispatchHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            bool skipTankcarMiss = false;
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
                    if (kind == 0x160u && (damage == 35 || damage == 17)) // Axel rings: 45 / computer 22
                    {
                        SET_GPR_U32(ctx, 6, damage == 35 ? 45u : 22u);
                    }
                    else if (active && kind == 0xa0u && damage >= 2 && damage <= 5) // shocks only, not the machine gun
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
                    else if (g_tankcarReach && kind == 0x180u && damage <= 1) // the aimed tankcar flame hit only
                    {
                        g_tankcarFlameHit = true; // a car is in the flame: the fireball timer pauses this step
                        static uint32_t seed = 0x1234567u;
                        if ((mixRand(seed) & 1u) != 0u) // one in two checks
                        {
                            g_tankcarFlameMiss = true;
                            skipTankcarMiss = true;
                        }
                    }
                    else if (active && kind == 0x1a0u && damage == 10 && s.blastStep != g_ruleStep)
                    {
                        s.blastStep = g_ruleStep;
                        const uint32_t ownerId = getRegU32(ctx, 7);
                        const uint32_t hitHandle = getRegU32(ctx, 8);
                        uint32_t sp = (getRegU32(ctx, 29) - 0x180u) & ~0x0Fu;
                        const uint32_t vec = sp + 0x40u;
                        uint32_t centerCar = 0u;
                        for (int i = 0; i < kCarLimit; ++i)
                        {
                            const uint32_t c = carAddress(i);
                            if (c != 0u && word(rdram, c + kOwnerId) == hitHandle)
                            {
                                centerCar = c;
                                break;
                            }
                        }
                        if (centerCar != 0u)
                        {
                            setFlt(rdram, vec, flt(rdram, centerCar + kPosition));
                            setFlt(rdram, vec + 4u, flt(rdram, centerCar + kPosition + 4u));
                            setFlt(rdram, vec + 8u, flt(rdram, centerCar + kPosition + 8u));
                            for (int i = 0; i < kCarLimit; ++i)
                            {
                                const uint32_t target = carAddress(i);
                                if (target == 0u || i == attacker || word(rdram, target + kState) == 0u ||
                                    byte(rdram, target + kDead) != 0u)
                                    continue;
                                if (manhattanDist(rdram, vec, target + kPosition) > 87.0f)
                                    continue;
                                R5900Context hit = *ctx;
                                SET_GPR_U32(&hit, 29, sp);
                                SET_GPR_U32(&hit, 4, target);
                                SET_GPR_U32(&hit, 5, vec);
                                SET_GPR_U32(&hit, 6, 15u);
                                SET_GPR_U32(&hit, 7, ownerId);
                                vehicleTakeHitOverride(rdram, &hit, runtime);
                                if (byte(rdram, target + kDead) == 0u)
                                    jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                            }
                        }
                    }
                }
            }
            if (skipTankcarMiss)
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            tmb::original(DispatchHit__12InteractivesP8_fvectoriii_0x142d98, rdram, ctx, runtime);
        }

        constexpr float kPi = 3.14159265358979323846f;

        float boundAngle(float value)
        {
            if (!std::isfinite(value))
                return 0.0f;
            if (value > 1.0e6f || value < -1.0e6f)
                return 0.0f; // BoundFAngle returns 0 for far-out values
            return std::remainder(value, 2.0f * kPi);
        }

        // PICKUPS.md "Evade and Assassin, exactly": a hidden car is skipped inside the loop, so the next best
        // target is taken. The caller sets state 0 around the original function and restores it afterwards.
        bool hideForLock(uint8_t *rdram, uint32_t target, uint32_t shooter, bool closest, float dist)
        {
            if (g_game == 0u || shooter == 0u || target == 0u)
                return false;
            const int idx = carIndex(rdram, g_game, target);
            if (idx < 0 || idx >= kCarLimit)
                return false;
            const int shooterIdx = carIndex(rdram, g_game, shooter);
            const int shooterRelic = shooterIdx >= 0 ? g_relic[shooterIdx] : -1;
            if (word(rdram, shooter + kKind) == 0x60u && word(rdram, shooter + kLauncherWeapon) == 1u &&
                dist >= 900.0f)
                return true; // Outlaw's special: only cars closer than 900
            const int relic = g_relic[idx];
            if (relic == 2) // Evade: skipped beyond 150; Relic Buster sees through it
                return shooterRelic != 4 && dist > 150.0f;
            if (relic == 9 &&
                (g_assassinHidden[idx] || byte(rdram, target + kAssassinFlag) != 0u) && dist > 300.0f)
            {
                if (!closest && shooterRelic == 4)
                    return false; // Relic Buster sees through Assassin in GetLockOn only
                const float speed = flt(rdram, target + kSpeed);
                return closest ? std::fabs(speed) < 1.8333f : speed == 0.0f;
            }
            return false;
        }

        // Minion: with no target, a fake aim CS 200 ahead gives the flame a forward direction. 200 stays under the
        // 250 aim limit even after mathfManhatDist (at most about 1.086 times the straight distance).
        bool writeMinionFakeAimLocked(uint8_t *rdram, uint32_t vehicle)
        {
            const uint32_t cs = carCs(vehicle);
            if (cs == 0u || g_game == 0u)
                return false;
            const uint32_t fakeCs = g_game + kFakeCsOffset;
            float fx = flt(rdram, cs + 0x30u);
            float fy = flt(rdram, cs + 0x34u);
            float fz = flt(rdram, cs + 0x38u);
            const float len = std::sqrt(fx * fx + fy * fy + fz * fz);
            if (len > 1.0e-4f)
            {
                fx /= len;
                fy /= len;
                fz /= len;
            }
            setFlt(rdram, fakeCs + 0x10u, flt(rdram, vehicle + kPosition) + fx * 200.0f);
            setFlt(rdram, fakeCs + 0x14u, flt(rdram, vehicle + kPosition + 4u) + fy * 200.0f);
            setFlt(rdram, fakeCs + 0x18u, flt(rdram, vehicle + kPosition + 8u) + fz * 200.0f);
            setWord(rdram, vehicle + kSpecialAimCs, fakeCs);
            return true;
        }

        // Minion's FireSpecial gives the flame its direction from specialAimCs. Seed the fake aim before the
        // original runs, so a Minion with no target still enters the flame branch and sets specialPhase = 1;
        // a real target or a level-20 arena point found by the original overwrites it.
        void fireSpecialOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            bool minion = false;
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t vehicle = getRegU32(ctx, 5);
                if (vehicle != 0u && g_game != 0u && word(rdram, vehicle + kKind) == 0x1e0u &&
                    word(rdram, vehicle + kSpecialActive) == 0u)
                    minion = writeMinionFakeAimLocked(rdram, vehicle);
            }
            tmb::original(FireSpecial__8LauncherP7Vehicle_0x149718, rdram, ctx, runtime);
            if (minion)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t vehicle = getRegU32(ctx, 5);
                if (vehicle != 0u && word(rdram, vehicle + kSpecialActive) != 0u &&
                    word(rdram, vehicle + kSpecialAimCs) == g_game + kFakeCsOffset &&
                    word(rdram, vehicle + kSpecialPhase) == 0u)
                    setWord(rdram, vehicle + kSpecialPhase, 1u);
            }
        }

        // Warthog's flame cone sweep (online): every live car other than Warthog inside the 18 degree flame cone
        // within 350 is hit with 1 damage on one in four checks. The aimed flame hit itself is one in two checks.
        void warthogConeSweepLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            const uint32_t cs = carCs(vehicle);
            if (cs == 0u)
                return;
            const uint32_t ownerId = word(rdram, vehicle + kOwnerId);
            const bool backward = word(rdram, vehicle + kLauncherBackward) != 0u;
            const float yaw = flt(rdram, cs + kCsYaw) + (backward ? kPi : 0.0f);
            const float pitch = flt(rdram, cs + kCsPitch);
            const float sx = flt(rdram, vehicle + kPosition);
            const float sy = flt(rdram, vehicle + kPosition + 4u);
            const float sz = flt(rdram, vehicle + kPosition + 8u);
            const float coneRad = 18.0f * kPi / 180.0f;
            static uint32_t seed = 0x5bd1e995u;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t target = carAddress(i);
                if (target == 0u || target == vehicle || word(rdram, target + kState) == 0u ||
                    word(rdram, target + kState) == 3u || byte(rdram, target + kDead) != 0u)
                    continue;
                const uint32_t tcs = carCs(target);
                if (tcs == 0u)
                    continue;
                const float tx = flt(rdram, tcs + kCsPosition);
                const float ty = flt(rdram, tcs + kCsPosition + 4u);
                const float tz = flt(rdram, tcs + kCsPosition + 8u);
                const float dist = manhattanDist(rdram, vehicle + kPosition, tcs + kCsPosition);
                if (dist <= 0.0f || dist >= 350.0f)
                    continue;
                const float dx = tx - sx;
                const float dy = ty - sy;
                const float dz = tz - sz;
                const float heading = boundAngle(std::atan2(dx, dy == 0.0f ? 0.01f : dy) - yaw);
                const float relPitch = boundAngle(std::atan2(dz, dist) - pitch);
                if (std::fabs(heading) >= coneRad || std::fabs(relPitch) >= coneRad)
                    continue;
                // Line of sight from Warthog to the car: a wall or another car in between blocks the sweep hit.
                {
                    const uint32_t losSp = (getRegU32(base, 29) - 0x200u) & ~0x0Fu;
                    const uint32_t from = losSp + 0x20u, to = losSp + 0x30u, result = losSp + 0x40u;
                    setFlt(rdram, from, sx);
                    setFlt(rdram, from + 4u, sy);
                    setFlt(rdram, from + 8u, sz);
                    setFlt(rdram, from + 12u, 0.0f);
                    setFlt(rdram, to, tx);
                    setFlt(rdram, to + 4u, ty);
                    setFlt(rdram, to + 8u, tz);
                    setFlt(rdram, to + 12u, 0.0f);
                    invokeAt(rdram, runtime, base, losSp, hdLosCsTest__FP8_fvectorT0P9_hdResultii_0x1d0288, from,
                             to, result, ownerId, 0u);
                    if (byte(rdram, result + 0x30u) != 0u)
                    {
                        const uint32_t hitHandle = word(rdram, result + 0x2cu) & 0xffffu;
                        const uint32_t hitCs = word(rdram, result + 0x20u);
                        if (hitHandle != word(rdram, target + kOwnerId) && hitCs != tcs)
                            continue;
                    }
                }
                if ((mixRand(seed) & 3u) != 0u) // one in four checks
                    continue;
                hitVehicleAtLocked(rdram, base, runtime, target, tx, ty, tz, 1u, ownerId);
                if (word(rdram, target + kState) != 0u && byte(rdram, target + kDead) == 0u && g_relic[i] != 1)
                {
                    R5900Context fire = *base;
                    SET_GPR_U32(&fire, 4, target);
                    SET_GPR_U32(&fire, 5, vehicle);
                    tmb::original(SetCarOnFire__7Vehicle_0x1b0560, rdram, &fire, runtime);
                }
            }
        }

        // Retail's tankcar damage check is mathfRand(0, 3); force that one call open so the 1-in-2 check is ours.
        // The first mathfRand(0, 3) in the tankcar branch (return site 0x14f350) is the flame effect roll and stays.
        void mathfRandOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            tmb::original(mathfRand__Fii_0x1dc248, rdram, ctx, runtime);
            if (g_tankcarReach && getRegU32(ctx, 31) == 0x0014f390u)
                SET_GPR_U32(ctx, 2, 0u);
        }

        // Warthog: a fireball (weapon 0x1F) after 30 steps without a flame hit, then every 40 steps; the 16 degree
        // lock is checked again every step the timer runs. Any car in the flame cone pauses the timer. Online the
        // flame reaches 350 instead of 250: the flame endpoint and the lock range check are scaled while
        // UpdateSpecial runs.
        // Minion: with no target, a fake aim CS 200 ahead gives the flame a forward direction.
        void updateSpecialOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicleArg = getRegU32(ctx, 5);
            const bool online = tmb::rules::online();
            bool tankcar = false;
            if (online)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                if (vehicleArg != 0u && g_game != 0u)
                {
                    const uint32_t kind = word(rdram, vehicleArg + kKind);
                    const bool active = word(rdram, vehicleArg + kSpecialActive) != 0u;
                    if (kind == 0x180u && active)
                        tankcar = true;
                    if (kind == 0x1e0u && active)
                    {
                        const uint32_t fakeCs = g_game + kFakeCsOffset;
                        const uint32_t aimCs = word(rdram, vehicleArg + kSpecialAimCs);
                        if ((aimCs == 0u || aimCs == fakeCs) && writeMinionFakeAimLocked(rdram, vehicleArg) &&
                            word(rdram, vehicleArg + kSpecialPhase) == 0u)
                            setWord(rdram, vehicleArg + kSpecialPhase, 1u);
                    }
                }
            }
            bool tankFlameHit = false;
            if (tankcar)
            {
                g_tankcarFlameMiss = false;
                g_tankcarFlameHit = false;
                g_tankcarReach = true;
            }
            tmb::original(UpdateSpecial__8LauncherP7Vehicle_0x14dae0, rdram, ctx, runtime);
            if (tankcar)
            {
                g_tankcarFlameMiss = false;
                tankFlameHit = g_tankcarFlameHit;
                g_tankcarFlameHit = false;
                if (online && g_game != 0u && vehicleArg != 0u)
                {
                    std::lock_guard<std::recursive_mutex> lock(g_mutex);
                    g_rdram = rdram;
                    warthogConeSweepLocked(rdram, ctx, runtime, vehicleArg);
                }
                g_tankcarReach = false;
            }
            if (!online)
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
            if (!tankFlameHit)
            {
                int targetCar = -1;
                {
                    const uint32_t lockSp = (getRegU32(ctx, 29) - 0x140u) & ~0x0Fu;
                    const uint32_t targetOut = lockSp + 0x100u;
                    const uint32_t pointOut = lockSp + 0x104u;
                    setWord(rdram, targetOut, 0u);
                    setWord(rdram, pointOut, 0u);
                    R5900Context lc = *ctx;
                    SET_GPR_U32(&lc, 29, lockSp);
                    SET_GPR_U32(&lc, 4, vehicle + kLauncherWeapon);
                    SET_GPR_U32(&lc, 5, vehicle);
                    SET_GPR_U32(&lc, 6, targetOut);
                    SET_GPR_U32(&lc, 7, pointOut);
                    lc.f[12] = 16.0f; // Warthog fireball lock-on
                    getLockOnOverride(rdram, &lc, runtime);
                    targetCar = carIndex(rdram, g_game, word(rdram, targetOut));
                }
                if (s.fireballTimer > 0u)
                    --s.fireballTimer;
                if (s.fireballTimer == 0u)
                {
                    s.fireballTimer = 40u;
                    const float x = flt(rdram, vehicle + kPosition);
                    const float y = flt(rdram, vehicle + kPosition + 4u) + 20.0f;
                    const float z = flt(rdram, vehicle + kPosition + 8u);
                    spawnWeaponLocked(rdram, ctx, runtime, car, 0x1f, targetCar, x, y, z);
                }
            }
        }

        // Online lock-on: Crazy 8's cone 55; Warthog's fireball 16; Outlaw closer than 900; Roadkill and
        // Sweet Tooth specials allow 20 degrees more upwards. Evade/Assassin are skipped inside the loop.
        void getLockOnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool online = tmb::rules::online();
            uint32_t hiddenAddr[kCarLimit] = {};
            uint32_t hiddenState[kCarLimit] = {};
            int hiddenCount = 0;
            if (online)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t selfArg = getRegU32(ctx, 5);
                if (selfArg != 0u && g_game != 0u)
                {
                    const uint32_t kind = word(rdram, selfArg + kKind);
                    if (kind == 0xa0u && std::fabs(ctx->f[12] - 45.0f) < 0.01f)
                        ctx->f[12] = 55.0f;
                    const float originalCone = ctx->f[12];
                    const uint32_t selected = word(rdram, selfArg + kLauncherWeapon);
                    const bool upward = selected == 5u || // the satellite weapon slot
                                        (selected == 1u && (kind == 0x20u || kind == 0xc0u)); // special slot
                    if (upward)
                    {
                        const uint32_t selfCs = carCs(selfArg);
                        if (selfCs != 0u)
                        {
                            const float coneRad = originalCone * kPi / 180.0f;
                            const bool backward = word(rdram, selfArg + kLauncherBackward) != 0u;
                            const uint32_t selfPos = selfArg + kPosition;
                            const float sx = flt(rdram, selfPos);
                            const float sy = flt(rdram, selfPos + 4u);
                            const float sz = flt(rdram, selfPos + 8u);
                            const float yaw = flt(rdram, selfCs + kCsYaw) + (backward ? kPi : 0.0f);
                            const float pitch = flt(rdram, selfCs + kCsPitch);
                            for (int i = 0; i < kCarLimit; ++i)
                            {
                                const uint32_t target = carAddress(i);
                                if (target == 0u || word(rdram, target + kState) == 0u)
                                    continue;
                                const uint32_t tcs = carCs(target);
                                if (tcs == 0u)
                                    continue;
                                const float dx = flt(rdram, tcs + kCsPosition) - sx;
                                const float dy = flt(rdram, tcs + kCsPosition + 4u) - sy;
                                const float dz = flt(rdram, tcs + kCsPosition + 8u) - sz;
                                const float man = manhattanDist(rdram, selfPos, tcs + kCsPosition);
                                const float heading = boundAngle(std::atan2(dx, dy == 0.0f ? 0.01f : dy) - yaw);
                                const float relPitch = boundAngle(
                                    std::atan2(dz, man == 0.0f ? 0.01f : man) - pitch);
                                // Sideways stays at the original cone; upward is cone + 20; anything below
                                // is allowed. Setting the cone to 180 here lets all remaining pitches pass.
                                if (std::fabs(heading) >= coneRad ||
                                    relPitch > coneRad + 20.0f * kPi / 180.0f)
                                {
                                    hiddenAddr[hiddenCount] = target + kState;
                                    hiddenState[hiddenCount] = word(rdram, target + kState);
                                    ++hiddenCount;
                                    setWord(rdram, target + kState, 0u);
                                }
                            }
                        }
                        ctx->f[12] = 180.0f;
                    }
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        const uint32_t target = carAddress(i);
                        if (target == 0u || word(rdram, target + kState) == 0u)
                            continue;
                        const uint32_t tcs = carCs(target);
                        if (tcs == 0u)
                            continue;
                        const float dist = manhattanDist(rdram, selfArg + kPosition, tcs + kCsPosition);
                        if (hideForLock(rdram, target, selfArg, false, dist))
                        {
                            hiddenAddr[hiddenCount] = target + kState;
                            hiddenState[hiddenCount] = word(rdram, target + kState);
                            ++hiddenCount;
                            setWord(rdram, target + kState, 0u);
                        }
                    }
                }
            }
            tmb::original(GetLockOn__8LauncherP7VehiclePP7VehiclePP8_fvectorf_0x14ba40, rdram, ctx, runtime);
            if (hiddenCount > 0)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                for (int i = 0; i < hiddenCount; ++i)
                    setWord(rdram, hiddenAddr[i], hiddenState[i]);
            }
        }

        // Launcher::GetClosestCar: Evade/Assassin skip and Outlaw's 900 limit, same as GetLockOn but Buster only
        // sees through Evade and Assassin's speed test is under 1.8333.
        void getClosestCarOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool online = tmb::rules::online();
            uint32_t hiddenAddr[kCarLimit] = {};
            uint32_t hiddenState[kCarLimit] = {};
            int hiddenCount = 0;
            if (online)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t launcher = getRegU32(ctx, 4);
                const uint32_t position = getRegU32(ctx, 5);
                if (launcher != 0u && position != 0u && g_game != 0u)
                {
                    uint32_t shooter = 0u;
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        const uint32_t vehicle = carAddress(i);
                        if (vehicle != 0u && vehicle + kLauncherWeapon == launcher)
                        {
                            shooter = vehicle;
                            break;
                        }
                    }
                    if (shooter != 0u)
                    {
                        for (int i = 0; i < kCarLimit; ++i)
                        {
                            const uint32_t target = carAddress(i);
                            if (target == 0u || word(rdram, target + kState) == 0u)
                                continue;
                            const float dist = manhattanDist(rdram, position, target + kPosition);
                            if (hideForLock(rdram, target, shooter, true, dist))
                            {
                                hiddenAddr[hiddenCount] = target + kState;
                                hiddenState[hiddenCount] = word(rdram, target + kState);
                                ++hiddenCount;
                                setWord(rdram, target + kState, 0u);
                            }
                        }
                    }
                }
            }
            tmb::original(GetClosestCar__8LauncherP8_fvectorP7Vehicle_0x14bea0, rdram, ctx, runtime);
            if (hiddenCount > 0)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                for (int i = 0; i < hiddenCount; ++i)
                    setWord(rdram, hiddenAddr[i], hiddenState[i]);
            }
        }

        // Warthog's flame vector is (0, 250, roll) locally; online the forward component is 350.
        void mathfMulTransVecOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_tankcarReach)
            {
                const uint32_t src = getRegU32(ctx, 5);
                const uint32_t dst = getRegU32(ctx, 6);
                if (src != 0u && dst != 0u && std::fabs(flt(rdram, src)) < 0.001f &&
                    std::fabs(flt(rdram, src + 4u) - 250.0f) < 0.01f)
                {
                    const uint32_t temp = (getRegU32(ctx, 29) - 0x20u) & ~0x0Fu;
                    setFlt(rdram, temp, flt(rdram, src));
                    setFlt(rdram, temp + 4u, 350.0f);
                    setFlt(rdram, temp + 8u, flt(rdram, src + 8u));
                    setFlt(rdram, temp + 12u, 0.0f);
                    SET_GPR_U32(ctx, 5, temp);
                    tmb::original(mathfMulTransVec__FPA3_A3_fP8_fvectorT1_0x1da298, rdram, ctx, runtime);
                    SET_GPR_U32(ctx, 5, src);
                    return;
                }
            }
            tmb::original(mathfMulTransVec__FPA3_A3_fP8_fvectorT1_0x1da298, rdram, ctx, runtime);
        }

        // Warthog's 250 range check: scale the result so actual 350 compares as retail 250.
        void mathfManhatDist2DOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            tmb::original(mathfManhatDist2D__FP8_fvectorT0_0x1dbbf0, rdram, ctx, runtime);
            if (g_tankcarReach)
                ctx->f[0] *= 250.0f / 350.0f;
        }

        // Manslaughter's rocks break over 55 degrees online (retail 45): raise the normal z that the game tests
        // against 0.707 by 0.707 / cos(55) so only normals below cos(55) still fail. Active only inside the two
        // rock routines, and only for their ground probes. The argument pointers are saved before the calls.
        constexpr float kRockSlopeScale = 0.70710678f / 0.57357644f;

        void hdHatTestOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t normal = getRegU32(ctx, 5);
            tmb::original(hdHatTest__FP8_fvectorT0P14ColorUnionType_0x1cec90, rdram, ctx, runtime);
            if (g_rockSlopeAdjust && normal != 0u)
                setFlt(rdram, normal + 8u, flt(rdram, normal + 8u) * kRockSlopeScale);
        }

        void hdPntSphereTestOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t result = getRegU32(ctx, 6);
            tmb::original(hdPntSphereTest__FP8_fvectorT0P9_hdResultUi_0x1c4e70, rdram, ctx, runtime);
            if (g_rockSlopeAdjust && result != 0u)
                setFlt(rdram, result + 0x18u, flt(rdram, result + 0x18u) * kRockSlopeScale);
        }

        // Shot event and before-shot callback at Weapons::CreateWeapon (TheGame::CreateWeapon tail-jumps here).
        // The weapon record is filled when the hook runs, so level, angle, speed, target and mode are real values.
        void weaponsCreateWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapons = getRegU32(ctx, 4);
            // Mr. Grimm's scythe (kind 0x1a): TMBO looks for a target in 13 degrees before creating it.
            const uint32_t createKind = getRegU32(ctx, 5);
            const uint32_t createOwner = getRegU32(ctx, 6);
            if (tmb::rules::online() && g_game != 0u && createKind == 0x1au && createOwner != 0u &&
                getRegU32(ctx, 7) == 0u && word(rdram, createOwner + kKind) == 0x140u)
            {
                const uint32_t lockSp = (getRegU32(ctx, 29) - 0x180u) & ~0x0Fu;
                const uint32_t targetOut = lockSp + 0x100u;
                const uint32_t pointOut = lockSp + 0x104u;
                setWord(rdram, targetOut, 0u);
                setWord(rdram, pointOut, 0u);
                R5900Context lc = *ctx;
                SET_GPR_U32(&lc, 29, lockSp);
                SET_GPR_U32(&lc, 4, createOwner + kLauncherWeapon);
                SET_GPR_U32(&lc, 5, createOwner);
                SET_GPR_U32(&lc, 6, targetOut);
                SET_GPR_U32(&lc, 7, pointOut);
                lc.f[12] = 13.0f; // Mr. Grimm scythe lock-on
                getLockOnOverride(rdram, &lc, runtime);
                const uint32_t lockTarget = word(rdram, targetOut);
                const uint32_t lockPoint = word(rdram, pointOut);
                if (lockTarget != 0u || lockPoint != 0u)
                {
                    SET_GPR_U32(ctx, 7, lockTarget);
                    SET_GPR_U32(ctx, 8, lockPoint);
                }
            }
            bool before[kWeaponCount] = {};
            if (weapons != 0u)
                for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                    before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
            tmb::original(CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, ctx, runtime);
            const int slot = findNewWeapon(weapons, before);
            if (slot < 0)
                return;
            if (slot < static_cast<int>(kWeaponCount))
                g_halLanded[slot] = 0;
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
            e.x = model != 0u ? flt(rdram, model + kCsPosition) : flt(rdram, w + kWeaponPosition);
            e.y = model != 0u ? flt(rdram, model + kCsPosition + 4u) : flt(rdram, w + kWeaponPosition + 4u);
            e.z = model != 0u ? flt(rdram, model + kCsPosition + 8u) : flt(rdram, w + kWeaponPosition + 8u);
            e.speed = flt(rdram, w + kWeaponMph);
            const bool ownAngles = word(rdram, w + kWeaponOwnAngles) != 0u;
            e.angle = ownAngles ? flt(rdram, w + kWeaponHeading)
                                : (model != 0u ? flt(rdram, model + kCsYaw) : flt(rdram, w + kWeaponHeading));
            if (tmb::rules::online() && !adjustShotOnlineLocked(rdram, w, e))
                return;
            if (g_shotCallback)
            {
                // Snapshot the event after online balance, before the callback; only fields the callback changes
                // are written back, and only online. Offline callbacks see the event but change nothing.
                const int32_t beforeLevel = e.level, beforeMode = e.mode, beforeDamage = e.damage;
                const float beforeX = e.x, beforeY = e.y, beforeZ = e.z, beforeAngle = e.angle, beforeSpeed = e.speed;
                const bool keep = g_shotCallback(e);
                if (tmb::rules::online() && !keep)
                {
                    if (model != 0u)
                        setByte(rdram, model + 0xcu, 0u); // hide its model
                    setWord(rdram, w, 0u); // free the pool slot
                    return;
                }
                if (!tmb::rules::online())
                {
                    emitLocked(e);
                    return;
                }
                if (e.level != beforeLevel)
                    setWord(rdram, w + kWeaponLevel, static_cast<uint32_t>(std::max(0, e.level)));
                if (e.mode != beforeMode)
                    setWord(rdram, w + kWeaponMode, static_cast<uint32_t>(std::max(0, e.mode)));
                if (e.damage != beforeDamage)
                    setWord(rdram, w + kWeaponDamage, static_cast<uint32_t>(std::max(0, e.damage)));
                if (e.speed != beforeSpeed)
                    setFlt(rdram, w + kWeaponMph, e.speed);
                if (e.angle != beforeAngle)
                {
                    if (ownAngles)
                        setFlt(rdram, w + kWeaponHeading, e.angle);
                    else if (model != 0u)
                        setFlt(rdram, model + kCsYaw, e.angle);
                }
                if (e.x != beforeX || e.y != beforeY || e.z != beforeZ)
                {
                    if (model != 0u)
                    {
                        setFlt(rdram, model + kCsPosition, e.x);
                        setFlt(rdram, model + kCsPosition + 4u, e.y);
                        setFlt(rdram, model + kCsPosition + 8u, e.z);
                    }
                    setFlt(rdram, w + kWeaponHitStart, e.x);
                    setFlt(rdram, w + kWeaponHitStart + 4u, e.y);
                    setFlt(rdram, w + kWeaponHitStart + 8u, e.z);
                }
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
                if (g_deathApproved[car])
                {
                    g_deathApproved[car] = false; // already approved at the top of vehicleUpdate
                }
                else if (g_deathCallback && !g_deathCallback(car))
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
            const bool force = getRegU32(ctx, 7) != 0u;
            if (car >= 0)
            {
                // The original refuses a hidden pickup first (unless forced); check before the callback so a hidden
                // pickup (including full health) does not ask net/ at every step.
                if (cs != 0u && byte(rdram, cs + 0xcu) == 0u && !force)
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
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
                    if (!givePickupLocked(car, 17))
                    {
                        ctx->pc = getRegU32(ctx, 31);
                        return;
                    }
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
            if (tmb::rules::online() && g_matchStarted.load())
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
            if (byte(g_rdram, vehicle + kDead) != 0u)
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

        // The tail of gameGetStartPoint for a car with its own start point: collision, the tested/260/270 positions,
        // playerPos, zeroed speeds/vectors, matrices from the cs, reparented cs and the camera reset.
        void placeCarTailLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            const uint32_t sp = (getRegU32(base, 29) - 0x500u) & ~0x0Fu;
            const uint32_t cs = carCs(vehicle);
            setWord(rdram, vehicle + kFieldsSinceSpawn, 0u);
            invokeAt(rdram, runtime, base, sp, collisInitFirstFrame__7Vehicle_0x115b48, vehicle);
            invokeAt(rdram, runtime, base, sp, mathfCopyVector__FP8_fvectorT0_0x1daf88, vehicle + kTestPosition,
                     vehicle + kPosition);
            setFlt(rdram, vehicle + kTestPosition + 8u, flt(rdram, vehicle + kPosition + 8u) + 2.0f);
            invokeAt(rdram, runtime, base, sp, mathfCopyVector__FP8_fvectorT0_0x1daf88, vehicle + kTestPosition2,
                     vehicle + kPosition);
            setFlt(rdram, vehicle + kTestPosition + 8u, flt(rdram, vehicle + kPosition + 8u) + 5.0f);
            invokeAt(rdram, runtime, base, sp, mathfCopyVector__FP8_fvectorT0_0x1daf88, kPlayerPos, vehicle + kPosition);
            setFlt(rdram, vehicle + kSpeed, 0.0f);
            setFlt(rdram, vehicle + kAbsSpeed, 0.0f);
            invokeAt(rdram, runtime, base, sp, mathfSetFVector__FP8_fvectorfff_0x1dc008, vehicle + kVec1f0);
            invokeAt(rdram, runtime, base, sp, mathfSetFVector__FP8_fvectorfff_0x1dc008, vehicle + kVec1e0);
            if (cs != 0u)
                invokeAt(rdram, runtime, base, sp, mathfCopyMatrix__FPA3_fT0_0x1daff8, vehicle + kMatrixD0, cs + 0x20u);
            invokeAt(rdram, runtime, base, sp, mathfCopyMatrix__FPA3_fT0_0x1daff8, vehicle + kMatrix50, vehicle + kMatrixD0);
            invokeAt(rdram, runtime, base, sp, mathfCopyMatrix__FPA3_fT0_0x1daff8, vehicle + kMatrix90, vehicle + kMatrixD0);
            invokeAt(rdram, runtime, base, sp, mathfSetFVector__FP8_fvectorfff_0x1dc008, vehicle + kVec220);
            invokeAt(rdram, runtime, base, sp, mathfUnitMatrix__FPA3_f_0x1db098, vehicle + kMatrix190);
            invokeAt(rdram, runtime, base, sp, mathfSetFVector__FP8_fvectorfff_0x1dc008, vehicle + kVec280, 0u, 0u, 0u,
                     0u, 0u, 0.0f, 1.0f, 0.0f);
            if (cs != 0u)
            {
                invokeAt(rdram, runtime, base, sp, mathfCopyVector__FP8_fvectorT0_0x1daf88, cs + 0x10u, vehicle + kPosition);
                invokeAt(rdram, runtime, base, sp, mathfCopyMatrix__FPA3_fT0_0x1daff8, cs + 0x20u, vehicle + kMatrixD0);
                invokeAt(rdram, runtime, base, sp, hdReparentCsGrid__FP3_cs_0x1c89e8, cs);
            }
            if (g_game != 0u && word(rdram, vehicle + kHasCamera) != 0u)
            {
                const uint32_t view = word(rdram, vehicle + kViewIndex);
                if (view < 4u)
                {
                    setWord(rdram, g_game + kCameraViewFlags + 4u * view, 1u);
                    invokeAt(rdram, runtime, base, sp, hierSetCameraVehiclePos__FP8_fvectori_0x1d5028,
                             vehicle + kPosition, view, 1u);
                }
            }
        }

        void applyShieldOnLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            if (byte(rdram, vehicle + kShieldUp) != 0u)
                return;
            const uint32_t sp = (getRegU32(base, 29) - 0x200u) & ~0x0Fu;
            const uint32_t sw = word(rdram, vehicle + kShieldSwitch);
            const uint32_t sw2 = word(rdram, vehicle + kShieldSwitch2);
            if (sw != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, sw, 1u);
            if (sw2 != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, sw2, 1u);
            setByte(rdram, vehicle + kFlags488Byte3, 0u);
            setByte(rdram, vehicle + kShieldUp, 1u);
            setWord(rdram, vehicle + kShieldTime, 0u);
        }

        void applyFreezeOnLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            if (byte(rdram, vehicle + kFrozen) != 0u || byte(rdram, vehicle + kShieldUp) != 0u ||
                byte(rdram, vehicle + kDead) != 0u)
                return;
            setByte(rdram, vehicle + kFrozen, 1u);
            setByte(rdram, vehicle + kIceChopArmed, 1u);
            setWord(rdram, vehicle + kFrozenHits, 0u);
            setWord(rdram, vehicle + kFreezeFrame, 0u);
            setWord(rdram, vehicle + kFrozenTime, 0u);
            setFlt(rdram, vehicle + kDriftSlipLimit, 0.0f);
            const uint32_t sp = (getRegU32(base, 29) - 0x300u) & ~0x0Fu;
            const uint32_t handle = sp + 0x100u;
            const uint32_t cs = carCs(vehicle);
            const uint32_t shadow = word(rdram, vehicle + kShadowCs);
            const uint32_t kind = word(rdram, vehicle + kKind) + 0xeu;
            const uint32_t carId = word(rdram, vehicle + kCarId);
            const uint32_t fsw = word(rdram, vehicle + kFreezeSwitch);
            const uint32_t fsw2 = word(rdram, vehicle + kFreezeSwitch2);
            if (cs != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, cs, 1u);
            if (fsw != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, fsw, 1u);
            if (fsw2 != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, fsw2, 1u);
            invokeAt(rdram, runtime, base, sp, animationGetHandle__FP11_animHandleUiUiUi_0x1bdc20, handle, kind, carId, 0u);
            invokeAt(rdram, runtime, base, sp, animationStart__FR11_animHandleb_0x1bde30, handle, 1u);
            if (shadow != 0u)
            {
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, shadow, 1u);
                invokeAt(rdram, runtime, base, sp, animationGetHandle__FP11_animHandleUiUiUi_0x1bdc20, handle, kind,
                         word(rdram, vehicle + kCarAge), 1u);
                invokeAt(rdram, runtime, base, sp, animationStart__FR11_animHandleb_0x1bde30, handle, 1u);
            }
            if (word(rdram, vehicle + kSpecialActive) != 0u)
            {
                setWord(rdram, vehicle + kSpecialTimer, 1u);
                setWord(rdram, vehicle + kChargerCharge, 0u);
                const uint32_t fx1 = word(rdram, vehicle + kSpecialFx);
                const uint32_t fx2 = word(rdram, vehicle + kSpecialHitFx);
                invokeAt(rdram, runtime, base, sp, particleKillFx__Fi_0x1e70b0, fx1);
                invokeAt(rdram, runtime, base, sp, particleKillFx__Fi_0x1e70b0, fx2);
                setWord(rdram, vehicle + kSpecialFx, 0xffffffffu);
                setWord(rdram, vehicle + kSpecialHitFx, 0xffffffffu);
            }
        }

        void applyCloakOnLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            if (byte(rdram, vehicle + kCloaked) != 0u)
                return;
            const uint32_t sp = (getRegU32(base, 29) - 0x300u) & ~0x0Fu;
            const uint32_t cs = carCs(vehicle);
            const uint32_t shadow = word(rdram, vehicle + kShadowCs);
            setByte(rdram, vehicle + kCloaked, 1u);
            setWord(rdram, vehicle + kUncloakCountdown, 60u);
            setWord(rdram, vehicle + kCloakTime, 0u);
            if (cs != 0u)
                setByte(rdram, cs + 0xcu, 0u);
            if (shadow != 0u)
                setByte(rdram, shadow + 0xcu, 0u);
            invokeAt(rdram, runtime, base, sp, shadow2ndOnOff__7Vehiclei_0x15e598, vehicle, 0u);
            uint32_t fx = 0xffffffffu;
            if (cs != 0u)
            {
                R5900Context call = *base;
                SET_GPR_U32(&call, 29, sp);
                SET_GPR_U32(&call, 4, vehicle + kPosition);
                SET_GPR_U32(&call, 5, cs + 0x20u);
                SET_GPR_U32(&call, 6, 0x4bu);
                SET_GPR_U32(&call, 7, 0u);
                SET_GPR_U32(&call, 8, 0u);
                SET_GPR_U32(&call, 9, 0u);
                call.f[12] = 1.0f;
                call.f[13] = 0.0f;
                tmb::original(particleCreateFx__FP8_fvectorPA3_fifT0T1bf_0x1e67d0, rdram, &call, runtime);
                fx = getRegU32(&call, 2);
            }
            setWord(rdram, vehicle + kCloakFx, fx);
            invokeAt(rdram, runtime, base, sp, playCloakingSound__12VehicleSound_0x16cc70, vehicle + 0x2b20u);
        }

        void jumpVehicleLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle,
                               uint32_t type)
        {
            setByte(rdram, vehicle + kCanJump, 1u);
            const uint32_t sp = (getRegU32(base, 29) - 0x200u) & ~0x0Fu;
            invokeAt(rdram, runtime, base, sp, vehicleInitJump__7Vehicle9_jumpType_0x1abd80, vehicle, type);
        }

        void applyJumpLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle)
        {
            jumpVehicleLocked(rdram, base, runtime, vehicle, 1u);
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
                    createWeaponLocked(rdram, ctx, runtime, p.car, p.weapon, p.level, p.target, p.mode, p.x, p.y, p.z,
                                       p.angle, p.speed, true);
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
                    setFlt(rdram, vec + 4u, p.y);
                    setFlt(rdram, vec + 8u, p.z + 5.0f);
                    setFlt(rdram, vec + 12u, 1.0f);
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 29, sp);
                    SET_GPR_U32(&call, 4, vehicle);
                    SET_GPR_U32(&call, 5, vec);
                    call.f[12] = p.angle;
                    tmb::original(vehicleSetToPosition__7VehicleP8_fvectorf_0x1a3c68, rdram, &call, runtime);
                    placeCarTailLocked(rdram, ctx, runtime, vehicle);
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
                case Pending::Type::ShieldOn:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                        applyShieldOnLocked(rdram, ctx, runtime, vehicle);
                    break;
                }
                case Pending::Type::ShieldOff:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u && byte(rdram, vehicle + kShieldUp) != 0u)
                        setWord(rdram, vehicle + kShieldTime, 181u);
                    break;
                }
                case Pending::Type::FreezeOn:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                        applyFreezeOnLocked(rdram, ctx, runtime, vehicle);
                    break;
                }
                case Pending::Type::FreezeOff:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u && byte(rdram, vehicle + kFrozen) != 0u)
                        setWord(rdram, vehicle + kFreezeFrame, 241u);
                    break;
                }
                case Pending::Type::CloakOn:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                        applyCloakOnLocked(rdram, ctx, runtime, vehicle);
                    break;
                }
                case Pending::Type::CloakOff:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u && byte(rdram, vehicle + kCloaked) != 0u)
                        setWord(rdram, vehicle + kCloakTime, 421u);
                    break;
                }
                case Pending::Type::Jump:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                        applyJumpLocked(rdram, ctx, runtime, vehicle);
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
        // Do not write the state bytes directly: queue the game's own action for each transition.
        const bool oldJumping = byte(g_rdram, vehicle + kJumping) != 0u;
        const bool oldShield = byte(g_rdram, vehicle + kShieldUp) != 0u;
        const bool oldFrozen = byte(g_rdram, vehicle + kFrozen) != 0u;
        const bool oldCloaked = byte(g_rdram, vehicle + kCloaked) != 0u;
        const bool newJumping = (state.states & 0x0008u) != 0u;
        const bool newShield = (state.states & 0x0010u) != 0u;
        const bool newFrozen = (state.states & 0x0020u) != 0u;
        const bool newCloaked = (state.states & 0x0040u) != 0u;
        auto queueState = [&](Pending::Type type) {
            Pending p;
            p.type = type;
            p.car = car;
            g_pending.push_back(p);
        };
        if (newJumping && !oldJumping)
            queueState(Pending::Type::Jump);
        if (newShield != oldShield)
            queueState(newShield ? Pending::Type::ShieldOn : Pending::Type::ShieldOff);
        if (newFrozen != oldFrozen)
            queueState(newFrozen ? Pending::Type::FreezeOn : Pending::Type::FreezeOff);
        if (newCloaked != oldCloaked)
            queueState(newCloaked ? Pending::Type::CloakOn : Pending::Type::CloakOff);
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
            // Full health is not a retail pickup type: keep the slot's real kind (the game's word stays untouched)
            // and remember 17 in our side table; pickupKind() reports 17.
            g_pickupFullHealth[pickup] = 1u;
            return true;
        }
        g_pickupFullHealth[pickup] = 0u;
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

    bool startShield(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        Pending p;
        p.type = Pending::Type::ShieldOn;
        p.car = car;
        g_pending.push_back(p);
        return true;
    }

    bool freeze(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        Pending p;
        p.type = Pending::Type::FreezeOn;
        p.car = car;
        g_pending.push_back(p);
        return true;
    }

    bool cloak(int car, bool on)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        Pending p;
        p.type = on ? Pending::Type::CloakOn : Pending::Type::CloakOff;
        p.car = car;
        g_pending.push_back(p);
        return true;
    }

    bool jump(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        Pending p;
        p.type = Pending::Type::Jump;
        p.car = car;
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
            if (g_tankcarFlameMiss) // the online Warthog flame chance failed: no fire either
            {
                g_tankcarFlameMiss = false;
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            const int car = carIndex(rdram, g_game, getRegU32(ctx, 4));
            if (car >= 0 && g_relic[car] == 1)
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
        }
        tmb::original(SetCarOnFire__7Vehicle_0x1b0560, rdram, ctx, runtime);
    }

        void hitVehicleAtLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle,
                                float x, float y, float z, uint32_t damage, uint32_t attackerOwnerId)
        {
            const uint32_t sp = (getRegU32(base, 29) - 0x140u) & ~0x0Fu;
            const uint32_t vec = sp + 0x40u;
            setFlt(rdram, vec, x);
            setFlt(rdram, vec + 4u, y);
            setFlt(rdram, vec + 8u, z);
            R5900Context hit = *base;
            SET_GPR_U32(&hit, 29, sp);
            SET_GPR_U32(&hit, 4, vehicle);
            SET_GPR_U32(&hit, 5, vec);
            SET_GPR_U32(&hit, 6, damage);
            SET_GPR_U32(&hit, 7, attackerOwnerId);
            vehicleTakeHitOverride(rdram, &hit, runtime);
        }

        // Online (TMBO) second-pass blast rules: Shadow's blast leaves Shadow out; Wrecking ball and satellite
        // blasts throw the cars in range up (vehicleInitJump type 3).
        void detonateWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 5);
            const bool online = tmb::rules::online();
            uint32_t kind = 0u, ownerVehicle = 0u, savedState = 0u;
            bool hideOwner = false;
            bool blitz = false;
            float fireX = 0.0f, fireY = 0.0f, fireZ = 0.0f;
            uint32_t jumpCars[kCarLimit] = {};
            int jumpCount = 0;
            if (online && g_game != 0u && weapon != 0u)
            {
                kind = word(rdram, weapon + kWeaponKindOffset);
                ownerVehicle = word(rdram, weapon + kWeaponOwner);
                const int ownerIdx = carIndex(rdram, g_game, ownerVehicle);
                if (ownerIdx >= 0 && g_relic[ownerIdx] == 11) // Blitzkrieg: blast range 200
                {
                    blitz = true;
                    const uint32_t model = word(rdram, weapon + kWeaponModel);
                    const uint32_t src = model != 0u ? model + 0x10u : weapon + kWeaponPosition;
                    fireX = flt(rdram, src);
                    fireY = flt(rdram, src + 4u);
                    fireZ = flt(rdram, src + 8u);
                    // DetonateWeapon doubles the range in level 20 game modes 1 and 4; halve the input so the
                    // effective damage range stays 200, matching the 200 fire radius below.
                    bool doubled = false;
                    if (word(rdram, g_game + 0x1b3db0u) == 0x14u)
                    {
                        const uint32_t mode = word(rdram, g_game + 0x1ae650u);
                        doubled = mode == 1u || mode == 4u;
                    }
                    ctx->f[12] = doubled ? 100.0f : 200.0f;
                }
                if (kind == 0x19u && ownerVehicle != 0u && word(rdram, ownerVehicle + kState) != 0u)
                {
                    savedState = word(rdram, ownerVehicle + kState);
                    setWord(rdram, ownerVehicle + kState, 0u); // skip Shadow himself in the blast
                    hideOwner = true;
                }
                if (kind == 0x18u || kind == 0x0cu)
                {
                    const uint32_t model = word(rdram, weapon + kWeaponModel);
                    const uint32_t src = model != 0u ? model + 0x10u : weapon + kWeaponPosition;
                    float range = ctx->f[12];
                    if (word(rdram, g_game + 0x1b3db0u) == 0x14u)
                    {
                        const uint32_t mode = word(rdram, g_game + 0x1ae650u);
                        if (mode == 1u || mode == 4u)
                            range *= 2.0f;
                    }
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        const uint32_t target = carAddress(i);
                        if (target == 0u || target == ownerVehicle || word(rdram, target + kState) == 0u ||
                            byte(rdram, target + kDead) != 0u)
                            continue;
                        if (manhattanDist(rdram, src, target + kPosition) <= range)
                            jumpCars[jumpCount++] = target;
                    }
                }
            }
            tmb::original(DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68, rdram, ctx, runtime);
            if (hideOwner)
                setWord(rdram, ownerVehicle + kState, savedState);
            if (online)
            {
                if (blitz)
                {
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        const uint32_t target = carAddress(i);
                        if (target == 0u || target == ownerVehicle || word(rdram, target + kState) == 0u ||
                            byte(rdram, target + kDead) != 0u || g_relic[i] == 1)
                            continue;
                        if (manhattanDistPoint(rdram, target + kPosition, fireX, fireY, fireZ) <= 200.0f)
                        {
                            R5900Context fire = *ctx;
                            SET_GPR_U32(&fire, 4, target);
                            setCarOnFireOverride(rdram, &fire, runtime);
                        }
                    }
                }
                for (int i = 0; i < jumpCount; ++i)
                {
                    const uint32_t target = jumpCars[i];
                    if (word(rdram, target + kState) != 0u && byte(rdram, target + kDead) == 0u)
                        jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                }
            }
        }

        // Brimstone's HAL: 12 damage when it lands on a car; the 25 blow-up stays in UpdateHalTrans.
        void halHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            tmb::original(HalHD__6Weapon_0x1b65e0, rdram, ctx, runtime);
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u ||
                word(rdram, weapon + kWeaponKindOffset) != 0x17u || word(rdram, weapon + kWeaponStateKind) != 1u)
                return;
            const int slot = weaponIndex(weapon);
            if (slot < 0 || g_halLanded[slot])
                return;
            const uint32_t target = word(rdram, weapon + kWeaponTarget);
            if (target == 0u || carIndex(rdram, g_game, target) < 0 || word(rdram, target + kState) == 0u ||
                byte(rdram, target + kDead) != 0u)
                return;
            g_halLanded[slot] = 1u;
            const uint32_t model = word(rdram, weapon + kWeaponModel);
            const float x = model != 0u ? flt(rdram, model + 0x10u) : flt(rdram, target + kPosition);
            const float y = model != 0u ? flt(rdram, model + 0x14u) : flt(rdram, target + kPosition + 4u);
            const float z = model != 0u ? flt(rdram, model + 0x18u) : flt(rdram, target + kPosition + 8u);
            hitVehicleAtLocked(rdram, ctx, runtime, target, x, y, z, 12u, word(rdram, weapon + kWeaponOwnerId));
        }

        // Yellow Jacket: every spike that hits a car does damage online (retail only the first one).
        void spikeHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            uint32_t owner = 0u, saved = 0u;
            bool tweak = false;
            if (tmb::rules::online() && g_game != 0u && weapon != 0u &&
                word(rdram, weapon + kWeaponKindOffset) == 0x12u)
            {
                owner = word(rdram, weapon + kWeaponOwner);
                if (carIndex(rdram, g_game, owner) >= 0)
                {
                    saved = word(rdram, owner + kSalvoHits);
                    if (saved != 0u)
                    {
                        tweak = true;
                        setWord(rdram, owner + kSalvoHits, 0u);
                    }
                }
            }
            tmb::original(SpikeHD__6Weapon_0x1b6388, rdram, ctx, runtime);
            if (tweak)
            {
                const uint32_t post = word(rdram, owner + kSalvoHits);
                setWord(rdram, owner + kSalvoHits, post != 0u ? saved + 1u : saved);
            }
        }

        // Sweet Tooth's zoomie bonus: online the hit counter is tested for 10 before the hit is added (retail adds
        // then tests), so his 10-missile special does not give the bonus.
        void skillHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            uint32_t owner = 0u, saved = 0u;
            bool tweak = false;
            if (tmb::rules::online() && g_game != 0u && weapon != 0u &&
                word(rdram, weapon + kWeaponKindOffset) == 0x0du)
            {
                owner = word(rdram, weapon + kWeaponOwner);
                if (carIndex(rdram, g_game, owner) >= 0)
                {
                    saved = word(rdram, owner + kSalvoHits);
                    if (saved >= 1u)
                    {
                        tweak = true;
                        setWord(rdram, owner + kSalvoHits, saved - 1u);
                    }
                }
            }
            g_skillMessageAdjust = tweak;
            tmb::original(SkillHD__6Weapon_0x1b5678, rdram, ctx, runtime);
            g_skillMessageAdjust = false;
            if (tweak)
            {
                const uint32_t post = word(rdram, owner + kSalvoHits);
                setWord(rdram, owner + kSalvoHits, post == saved ? saved + 1u : saved);
            }
        }

        // Manslaughter's rocks: damage 8 + age / 30; up to 5 rocks of a throw do damage (retail 3); bounce capped at
        // 0.4; slope break 55 degrees online (see the ground-probe hooks); also damage a car within 40
        // (UpdateRockTrans).
        void rockHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            const bool online = tmb::rules::online();
            uint32_t owner = 0u, saved = 0u, pre = 0u;
            bool tweak = false;
            if (online && g_game != 0u && weapon != 0u &&
                word(rdram, weapon + kWeaponKindOffset) == 0x1cu)
            {
                setWord(rdram, weapon + kWeaponDamage, 8u + word(rdram, weapon + kWeaponAge) / 30u);
                owner = word(rdram, weapon + kWeaponOwner);
                if (carIndex(rdram, g_game, owner) >= 0 && word(rdram, owner + kSalvoStamp) != 0u)
                {
                    saved = word(rdram, owner + kSalvoHits);
                    if (saved >= 3u) // retail stops at 4 hits in the counter; online at 6
                    {
                        tweak = true;
                        pre = saved - 2u;
                        setWord(rdram, owner + kSalvoHits, pre);
                    }
                }
            }
            const bool rockSlope = online && g_game != 0u && weapon != 0u &&
                                   word(rdram, weapon + kWeaponKindOffset) == 0x1cu;
            if (rockSlope)
                g_rockSlopeAdjust = true;
            tmb::original(RockHD__6Weapon_0x1b6bf0, rdram, ctx, runtime);
            if (rockSlope)
                g_rockSlopeAdjust = false;
            if (tweak)
            {
                const uint32_t post = word(rdram, owner + kSalvoHits);
                setWord(rdram, owner + kSalvoHits, post == pre + 1u ? saved + 1u : saved);
            }
            if (online && g_game != 0u && weapon != 0u &&
                word(rdram, weapon + kWeaponKindOffset) == 0x1cu && word(rdram, weapon + kWeaponDropped) == 0u &&
                std::fabs(flt(rdram, weapon + kWeaponMph) - 150.0f) < 0.01f &&
                flt(rdram, weapon + kWeaponVelocityZ) > 0.4f)
                setFlt(rdram, weapon + kWeaponVelocityZ, 0.4f);
        }

        void updateRockTransOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            const bool rockSlope = tmb::rules::online() && g_game != 0u && weapon != 0u &&
                                   word(rdram, weapon + kWeaponKindOffset) == 0x1cu;
            if (rockSlope)
                g_rockSlopeAdjust = true;
            tmb::original(UpdateRockTrans__6Weapon_0x1b3e28, rdram, ctx, runtime);
            if (rockSlope)
                g_rockSlopeAdjust = false;
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u || word(rdram, weapon) == 0u ||
                word(rdram, weapon + kWeaponKindOffset) != 0x1cu)
                return;
            if (word(rdram, weapon + kWeaponDropped) == 0u &&
                std::fabs(flt(rdram, weapon + kWeaponMph) - 150.0f) < 0.01f &&
                flt(rdram, weapon + kWeaponVelocityZ) > 0.4f)
                setFlt(rdram, weapon + kWeaponVelocityZ, 0.4f);
            const uint32_t model = word(rdram, weapon + kWeaponModel);
            if (model == 0u)
                return;
            const uint32_t pos = model + 0x10u;
            const uint32_t owner = word(rdram, weapon + kWeaponOwner);
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t target = carAddress(i);
                if (target == 0u || target == owner || word(rdram, target + kState) == 0u ||
                    byte(rdram, target + kDead) != 0u)
                    continue;
                if (manhattanDist(rdram, pos, target + kPosition) > 40.0f)
                    continue;
                if (carIndex(rdram, g_game, owner) >= 0 && word(rdram, owner + kSalvoStamp) != 0u)
                {
                    const uint32_t hits = word(rdram, owner + kSalvoHits);
                    if (hits < 5u)
                    {
                        setWord(rdram, owner + kSalvoHits, hits + 1u);
                        const uint32_t damage = 8u + word(rdram, weapon + kWeaponAge) / 30u;
                        hitVehicleAtLocked(rdram, ctx, runtime, target, flt(rdram, pos), flt(rdram, pos + 4u),
                                           flt(rdram, pos + 8u), damage, word(rdram, weapon + kWeaponOwnerId));
                    }
                }
                const uint32_t sp = (getRegU32(ctx, 29) - 0x200u) & ~0x0Fu;
                invokeAt(rdram, runtime, ctx, sp, KillWeapon__6Weapon_0x1b9550, weapon);
                break;
            }
        }

        // Remote cars use viewIndex 3 (the game's arrays have 4 slots; 3 has no local player). Drop their messages
        // and their "you did good" sound instead of touching HUD/player slot 3.
        void addMessageOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online() && getRegU32(ctx, 7) == kRemoteViewIndex)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                for (int i = 0; i < kCarLimit; ++i)
                {
                    if (g_remote[i])
                    {
                        ctx->pc = getRegU32(ctx, 31);
                        return;
                    }
                }
            }
            if (tmb::rules::online() && g_skillMessageAdjust)
            {
                // SkillHD's message id is the pre-hit salvo count; the online pre-decrement shifted it by one.
                const uint32_t savedA1 = getRegU32(ctx, 5);
                SET_GPR_U32(ctx, 5, savedA1 + 1u);
                tmb::original(AddMessage__7TheGameiiii_0x112358, rdram, ctx, runtime);
                SET_GPR_U32(ctx, 5, savedA1);
                return;
            }
            tmb::original(AddMessage__7TheGameiiii_0x112358, rdram, ctx, runtime);
        }

        void playUniversalYouDidGoodSoundOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const uint32_t hud = getRegU32(ctx, 4);
                const uint32_t vehicle = getRegU32(ctx, 5);
                bool drop = g_game != 0u &&
                            hud == g_game + kHudsBase + kRemoteViewIndex * kHudStride + kGoodSoundOffset;
                const int slot = carIndex(rdram, g_game, vehicle);
                if (slot >= 0 && g_remote[slot])
                    drop = true;
                if (drop)
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            tmb::original(playUniversalYouDidGoodSound__8HudSoundP7Vehicle_0x1867c0, rdram, ctx, runtime);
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
        runtime.registerFunction(kVehicleUpdate, &vehicleUpdateOverride);
        runtime.registerFunction(kAddMessage, &addMessageOverride);
        runtime.registerFunction(kPlayUniversalYouDidGoodSound, &playUniversalYouDidGoodSoundOverride);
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
        runtime.registerFunction(kFireSpecial, &fireSpecialOverride);
        runtime.registerFunction(kMathfRand, &mathfRandOverride);
        runtime.registerFunction(kGetLockOn, &getLockOnOverride);
        runtime.registerFunction(kGetClosestCar, &getClosestCarOverride);
        runtime.registerFunction(kMathfMulTransVec, &mathfMulTransVecOverride);
        runtime.registerFunction(kMathfManhatDist2D, &mathfManhatDist2DOverride);
        runtime.registerFunction(kHdHatTest, &hdHatTestOverride);
        runtime.registerFunction(kHdPntSphereTest, &hdPntSphereTestOverride);
        runtime.registerFunction(kVehicleResetStrength, &vehicleResetStrengthOverride);
        runtime.registerFunction(kSetCarOnFire, &setCarOnFireOverride);
        runtime.registerFunction(kDetonateWeapon, &detonateWeaponOverride);
        runtime.registerFunction(kHalHD, &halHdOverride);
        runtime.registerFunction(kSpikeHD, &spikeHdOverride);
        runtime.registerFunction(kSkillHD, &skillHdOverride);
        runtime.registerFunction(kRockHD, &rockHdOverride);
        runtime.registerFunction(kUpdateRockTrans, &updateRockTransOverride);
    }

    void onRuleStep(uint8_t *rdram, uint32_t game)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (game != 0u)
            g_game = game;
        ++g_ruleStep;
        g_matchStarted.store(true);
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
