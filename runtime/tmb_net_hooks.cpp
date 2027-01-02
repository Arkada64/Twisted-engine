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
#include <cctype>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tmb::widescreen
{
    float hudSide(); // tmb_widescreen.cpp
}

namespace tmb::twod
{
    void setOverlayText(bool on);
    void overlayBox(float x0, float y0, float x1, float y1, uint32_t rgba); // tmb_2d.cpp
}

namespace tmb::net
{
    void hitVehicleAtLocked(uint8_t *rdram, const R5900Context *base, PS2Runtime *runtime, uint32_t vehicle,
                            float x, float y, float z, uint32_t damage, uint32_t attackerOwnerId);

    namespace
    {
        constexpr uint32_t kInitAfterDbLoad = 0x0012f258u, kPlayerUpdateInputs = 0x00156810u;
        constexpr uint32_t kRtPauseRT = 0x0015ba28u, kRtReturnToShell = 0x0015bb58u,
                           kShellSetPlayerThatPaused = 0x00168148u, kGameCheckPlayerHealth = 0x00133360u,
                           kAiUpdateInputs = 0x001014a0u, kUiFilmClutter = 0x0019a710u,
                           kGameResolveCollisions = 0x001335c8u, kUpdateWeapons = 0x001b1120u;
        constexpr uint32_t kInitBeforeDbLoad = 0x0012eaa8u, kReestablishViews = 0x00135580u;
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
                           kPlayCloakingSound = 0x0016cc70u, kParticleCreateFxAt = 0x001e6610u,
                           kParticleKillFx = 0x001e70b0u, kVehicleInitJump = 0x001abd80u,
                           kAnimationGetHandle = 0x001bdc20u, kAnimationStart = 0x001bde30u,
                           kDetonateWeapon = 0x001b9b68u, kHalHD = 0x001b65e0u, kRockHD = 0x001b6bf0u,
                           kUpdateRockTrans = 0x001b3e28u, kSpikeHD = 0x001b6388u, kSkillHD = 0x001b5678u,
                           kKillWeapon = 0x001b9550u, kInitWeapon = 0x001b77d0u,
                           kUpdateGasCanTrans = 0x001b2c40u,
                           kCollisAxleSmash = 0x0011a488u, kShadowUpdate = 0x0015df38u,
                           kWeaponHD = 0x001b45f0u, kRicoHD = 0x001b50f0u, kDropMineHD = 0x001b5fb8u,
                           kChargerHD = 0x001b61a8u, kCopHD = 0x001b6840u, kSpectreHD = 0x001b69d8u,
                           kComputeReflection = 0x001b7200u;
        constexpr uint32_t kPlayerPos = 0x004fc430u, kCameraViewFlags = 0x001504d4u, kHudsBase = 0x001abe50u,
                           kHudStride = 0xa00u, kGoodSoundOffset = 0x7e4u, kCombosBase = 0x00140a00u,
                           kComboStride = 0x7e4u, kRemoteViewIndex = 3u; 
        // TheGame::combos[1]: free controller record (combos[0] belongs to the one local player), shared by all
        // remote cars because nothing in it differs from car to car while their input and combo paths are skipped.
        // TheGame::camera: a word per view for the kind of view (0 hood, 1..4 behind, 5 and 6 loose), and its extra offset.
        constexpr uint32_t kCamera = 0x0014c0d0u, kCameraPullBack = 0x4260u;
        constexpr uint32_t kSharedController = kCombosBase + kComboStride;
        constexpr uint32_t kShellPointer = 0x004fad28u;
        constexpr uint32_t kShellPlayerCar = 0x0019da4u, kShellAiCar = 0x0019db4u, kShellNumPlayers = 0x001a360u,
                           kShellNumAiCars = 0x001a368u, kShellBackFromGame = 0x001a364u, kShellGameRunning = 0x001a380u,
                           kShellStayInGame = 0x001a384u;
        constexpr uint32_t kSdataPlayLegalMovies = 0x004fafbcu, kSdataExitUi = 0x004fb3e0u, kSdataLoadBarCount = 0x004fb1a8u,
                           kSdataScreen = 0x004fb144u, kSdataNextScreen = 0x004fb148u, kSdataOldScreen = 0x004fb14cu,
                           kPauseSelectBase = 0x00255b00u, kGameViewCount = 0x001504b0u;
        constexpr uint32_t kLockedOn = 0x24b8u;
        constexpr uint32_t kSdataGasCanDamage = 0x004fb59cu; // GAS_CAN_DAMAGE
        // REVIEW_7 part 1: Gas can bull's-eye bonus (GAS_CAN_CHARGEUP_DAMAGE 30 + message) is off until our net code
        // has proved itself; false keeps damage at GAS_CAN_DAMAGE (11) and drops the message online.
        constexpr bool kGasCanBullsEye = false;
        constexpr uint32_t kVehicleStride = 0x2d00u, kVehicleCount = 0x001b3db4u;
        constexpr uint32_t kPlayerVehicles = 0x001b28b0u, kAiVehicles = 0x001b28c0u, kAiCarListCount = 0x001b3dc4u,
                           kPickupsBase = 0x0019be40u, kWeaponsBase = 0x00190c20u, kOwnerId = 0x20b0u;
        constexpr uint32_t kPickupWeaponMapping = 0x0024c758u, kPickupCountData = 0x0024c710u;
        constexpr uint32_t kPosition = 0x1d0u, kTestPosition = 0x260u, kVelocity = 0x1e0u, kSpeed = 0x2c4u, kAbsSpeed = 0x2d4u,
                           kTurningSpeed = 0x208u, kMaxHealth = 0x3f0u, kHealth = 0x3f4u, kTurbo = 0x410u,
                           kDead = 0x475u, kBlowUpPending = 0x476u, kJumping = 0x47eu, kFrozen = 0x483u,
                           kShieldUp = 0x484u, kCloaked = 0x487u, kState = 0x580u, kInputs = 0x584u, kInputCount = 18u,
                           kController = 0x2000u, kAiPointer = 0x2004u, kDriver = 0x2008u, kCs = 0x2018u,
                           kKind = 0x20a8u, kPlayer = 0x20b4u,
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
                           kCanJump = 0x47fu, kFieldsSinceSpawn = 0x2104u,
                           kSweetToothArmed = 0x243cu, kFreezeTransitionAnim = 0x2a50u,
                           kMapWeaponFlag = 0x23a0u, kVehicleInteractiveIds = 0x1b3de8u,
                           kShellLevel = 0x1a354u, kShellGameMode = 0x1a35cu,
                           kGameLevel = 0x1b3db0u, kGameMode = 0x1ae650u, kInteractivesAddress = 0x426720u,
                           kAiFacedByTarget = 0x598u, kHitInfoByWeapon = 0x150568u, kMinionShield = 0x3f8u;
        constexpr uint32_t kUpdateCounters = 0x0013b880u, kAliveAiCount = 0x1b3dd0u;
        constexpr uint32_t kReturningToShell = 0x1b4028u; // TheGame::returningToShell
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
        bool g_matchConfigured = false;
        MatchCar g_matchCars[kCarLimit] = {};
        int g_mySlot = -1;
        std::string g_matchMap;
        int g_matchMode = 0;
        int g_matchLevel = -1;
        int g_matchEntryForSlot[kCarLimit] = {-1, -1, -1, -1, -1, -1, -1, -1};
        int g_entryToSlot[kCarLimit] = {0, 1, 2, 3, 4, 5, 6, 7};
        bool g_slotActive[kCarLimit] = {true, true, true, true, true, true, true, true};
        int slotForEntry(int entry)
        {
            return entry >= 0 && entry < kCarLimit ? g_entryToSlot[entry] : -1;
        }
        int entryForSlot(int slot)
        {
            if (slot < 0 || slot >= kCarLimit)
                return -1;
            return g_matchEntryForSlot[slot] >= 0 || g_matchConfigured ? g_matchEntryForSlot[slot] : slot;
        }
        uint32_t g_volleyStamp = 0u;
        uint64_t g_ruleStep = 0;
        Cause g_damageCause = Cause::Ordinary;
        bool g_hurtActive = false;
        bool g_suppressObjectCallback = false;
        std::string g_matchModeName;
        struct WeaponTagState
        {
            int tag = 0;
            int car = -1;
            uint8_t lastDropped = 0;
            bool dropReported = false;
            bool explodeReported = false;
        };
        std::unordered_map<uint32_t, WeaponTagState> g_weaponTags;
        struct RelicVisual
        {
            bool active = false;
            int state = 0;
            float x = 0.0f, y = 0.0f, z = 0.0f, part = 0.0f;
            uint32_t fx = 0xffffffffu;
            float shownX = 0.0f, shownY = 0.0f, shownZ = 0.0f, shownScale = 0.0f;
            uint64_t seenStep = 0;
        };
        RelicVisual g_relicVisual[12];
        constexpr uint32_t kRelicVisualNoFx = 0xffffffffu;
        // Glitter that goes on until it is stopped (a stand-in until the artist's relics come). Not 0x46, the fire of a burning
        // man: its particles start at a burning man's limbs, so without one nothing was seen, and its light lay at the middle
        // of the map.
        constexpr uint32_t kRelicFxKind = 0x30u;
        constexpr float kRelicFxLift = 20.0f, kRelicFxLyingLift = 12.0f;
        constexpr int kRelicFxStaleSteps = 30;
        // The game has 64 effects for everything, missiles' trails among them: only the relics nearest to our car get one.
        constexpr int kRelicFxShown = 4;
        constexpr uint32_t kFxBase = 0x00687f00u, kFxStride = 0x2e80u, kFxSlots = 64u, kFxType = 0x2dbcu, kFxPlace = 0x2cf0u;

        uint32_t g_viewBeforeDeath = 2u; // our own camera's view (0 hood, 1..4 behind the car), the last one alive

        void hideRelicVisualsLocked()
        {
            for (int vi = 0; vi < 12; ++vi)
            {
                // Keep a previous particle handle so the next frame kills it; mark the slot hidden.
                g_relicVisual[vi].active = false;
                g_relicVisual[vi].state = 5;
                g_relicVisual[vi].seenStep = 0;
            }
        }

        void resetRelicVisualsForLevelLoadLocked()
        {
            // A new level calls particleInit and resets the fx list, so old handles are no longer valid.
            hideRelicVisualsLocked();
            for (int vi = 0; vi < 12; ++vi)
                g_relicVisual[vi].fx = kRelicVisualNoFx;
        }
        int16_t g_objectInteractive[1500] = {};
        int16_t g_interactiveObject[2048] = {};
        int g_objectCount = 0;
        uint8_t g_brokenObject[1500] = {};
        std::atomic<bool> g_matchStarted{false};
        // Online SkillHD missile counter per car slot (REVIEW_7 part 1); never stored in +0x2504/+0x2508.
        uint32_t g_skillHits[kCarLimit] = {};
        uint32_t g_skillStamp[kCarLimit] = {};
        bool g_skillStampValid[kCarLimit] = {};
        bool g_skillHdActive = false;
        uint32_t g_skillHdWeapon = 0u;
        int g_skillHdOwnerCar = -1;
        uint32_t g_skillHdPreCount = 0u;
        int g_skillHdBonusTarget = -1;
        bool g_gasCanUpdate = false;
        bool g_tankcarReach = false;
        bool g_tankcarFlameMiss = false;
        bool g_tankcarFlameHit = false;
        bool g_rockSlopeAdjust = false;
        bool g_crazy8Reach = false;
        bool g_darksideReach = false;
        bool g_axleReach = false;
        float g_damageRest[kCarLimit] = {};
        float g_nextDamageOverride = -1.0f;
        int g_backlashDepth = 0;
        bool g_fakeAimChecked = false;
        int g_weaponHitDepth = 0;
        uint32_t g_weaponHitWeapon = 0u, g_weaponHitKind = 0u, g_weaponHitOwner = 0u, g_weaponHitDamage = 0u;
        float g_weaponHitX = 0.0f, g_weaponHitY = 0.0f, g_weaponHitZ = 0.0f;
        bool g_blitzHandled = false;
        bool g_ricoReflected = false;
        bool g_blitzBlastActive = false;
        float g_blitzBlastX = 0.0f, g_blitzBlastY = 0.0f, g_blitzBlastZ = 0.0f;
        uint32_t g_blitzBlastOwner = 0u;
        bool g_inFireWeaponCreate = false;
        std::unordered_map<uint32_t, RecompiledFunction> g_prior;
        bool g_deathApproved[kCarLimit] = {};
        uint8_t g_pickupFullHealth[kPickupFullHealthCount] = {};
        uint8_t g_halLanded[kWeaponCount] = {};
        uint8_t g_testInputs[kCarLimit][kInputCount] = {};
        bool g_remote[kCarLimit] = {}; // remote player-state cars: inputs are copied, combo/frozen/pad paths skipped
        // Role of every loaded car at InitPlayers (A4): bots get these back when they become bots again; the AI
        // records behind +0x2004 (7 x 0x620 at game + 0x142990) and the driver records (+0x2008, 7 x 0x2c0 at
        // game + 0x1466d0) are never written for anything else. SetAICar leaves +0x2000 = 0, +0x2004 = AI record,
        // +0x2008 = driver record; SetPlayerCar leaves +0x2000 = combo record (game + 0x140a00 + player * 0x7e4),
        // +0x2004 and +0x2008 = 0.
        uint32_t g_savedController[kCarLimit] = {}; // +0x2000: combo record (player car) or 0 (AI car)
        uint32_t g_savedAi[kCarLimit] = {};         // +0x2004: AI record (AI car), 0 for the player car
        uint32_t g_savedDriver[kCarLimit] = {};     // +0x2008: driver record (AI car), 0 for the player car
        uint32_t g_savedPlayer[kCarLimit] = {};     // +0x20b4
        uint32_t g_savedHasCamera[kCarLimit] = {};  // +0x20bc
        uint32_t g_savedView[kCarLimit] = {};       // +0x20c0
        bool g_savedValid[kCarLimit] = {};
        bool g_hold = false;                 // setHold: simulation frozen until setHold(false) or endMatch
        bool g_forceMultiplayerPage = false; // endMatch mid-race: uiFilmClutter sends the front end to screen 2
        bool g_lostPadSeen = false;          // rtReturnToShell(6, ...) was called during the current playerUpdateInputs
        bool g_lostPadNotified = false;      // the menu callback already told about the lost controller
        PS2Runtime *g_runtime = nullptr;     // live runtime, kept for calls made outside a hook (endMatch)
        Owner g_owner[kCarLimit] = {};
        std::deque<Event> g_events;
        std::function<void(const Event &)> g_callback;
        std::function<bool(int, int, float &)> g_damageCallback;
        std::function<bool(int)> g_deathCallback;
        std::function<bool(int, int, int)> g_pickupCallback;
        std::function<bool(Event &)> g_shotCallback;
        std::function<void(uint64_t)> g_beforeStepCallback;
        std::function<void(uint64_t)> g_afterStepCallback;
        std::function<void(const RelicEffect &)> g_relicCallback;
        std::function<void(const ShotChange &)> g_shotChangeCallback;
        std::function<void(int)> g_objectCallback;
        std::function<void()> g_menuCallback;
        std::function<void(std::vector<OverlayText> &)> g_overlayCallback;
        std::function<void(tmb::multiplayer::Button)> g_matchButtonCallback;
        std::function<void(char32_t)> g_matchTypeCallback;
        struct MatchInputEvent
        {
            bool button = true;
            tmb::multiplayer::Button value = tmb::multiplayer::Button::Up;
            char32_t character = 0;
        };
        std::mutex g_matchInputMutex;
        std::deque<MatchInputEvent> g_matchInputQueue;
        constexpr size_t kMaxQueuedMatchInput = 256;
        std::atomic<bool> g_matchActive{false};
        std::atomic<bool> g_matchInputOpen{false};
        std::atomic<bool> g_capturePad{false};
        std::atomic<bool> g_captureKeyboard{false};

        void refreshMatchInputOpenLocked()
        {
            g_matchInputOpen.store(g_matchActive.load(std::memory_order_relaxed) &&
                                       (g_matchButtonCallback || g_matchTypeCallback),
                                   std::memory_order_release);
        }
        void clearMatchInputQueue()
        {
            std::lock_guard<std::mutex> lock(g_matchInputMutex);
            g_matchInputQueue.clear();
        }
        void drainMatchInput()
        {
            std::deque<MatchInputEvent> events;
            {
                std::lock_guard<std::mutex> lock(g_matchInputMutex);
                events.swap(g_matchInputQueue);
            }
            if (events.empty())
                return;
            std::function<void(tmb::multiplayer::Button)> button;
            std::function<void(char32_t)> type;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                button = g_matchButtonCallback;
                type = g_matchTypeCallback;
            }
            for (const MatchInputEvent &event : events)
            {
                if (event.button)
                {
                    if (button)
                        button(event.value);
                }
                else if (type)
                {
                    type(event.character);
                }
            }
        }

        // Online-only special state, keyed by car slot. The retail special code counts frames in the vehicle's own
        // fields; these side counters add the extra TMBO rules without changing offline play.
        struct OnlineSpecial
        {
            bool active = false;
            bool started = false;
            bool timerApplied = false;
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
            enum class Type : uint8_t { Fire, Place, PickupKind, Jump, ShieldOn, ShieldOff, FreezeOn, FreezeOff, CloakOn, CloakOff,
                                         SpecialOn, SpecialOff, Hurt, BreakObject, Detonate, PickupSound } type = Type::Fire;
            int32_t car = -1, weapon = 0, level = 0, target = -1, mode = 0, pickup = -1, kind = 0, by = -1, object = -1, tag = 0;
            uint32_t address = 0u;
            float x = 0.0f, y = 0.0f, z = 0.0f, angle = 0.0f, speed = 0.0f, damage = 0.0f;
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

        // For an override that does nothing after it: on the thread's own context the game's function may be left in the
        // middle (an event due at a checkpoint) and goes on later without us. An override with code after it uses callWhole.
        void callPrior(uint32_t address, RecompiledFunction fallback, uint8_t *rdram, R5900Context *ctx,
                       PS2Runtime *runtime)
        {
            const auto it = g_prior.find(address);
            if (it != g_prior.end() && it->second != nullptr)
                tmb::original(it->second, rdram, ctx, runtime);
            else
                tmb::original(fallback, rdram, ctx, runtime);
        }
        // The game's function run to its end before the override goes on: on a context of our own, which never leaves
        // (BozoEngine kernel.md 3b), as decomp/src/install.cpp runs an original. Only for functions that never wait.
        void callWhole(uint32_t address, RecompiledFunction fallback, uint8_t *rdram, R5900Context *ctx,
                       PS2Runtime *runtime)
        {
            R5900Context copy(*ctx);
            copy.cycleLimit = ~0ull;
            copy.leaving = 0;
            callPrior(address, fallback, rdram, &copy, runtime);
            const uint64_t limit = ctx->cycleLimit;
            const uint32_t outcall = ctx->outcall, noStop = ctx->noStop, inPlace = ctx->inPlace,
                           stopDue = ctx->stopDue, leaving = ctx->leaving;
            *ctx = copy;
            ctx->cycleLimit = limit;
            ctx->outcall = outcall;
            ctx->noStop = noStop;
            ctx->inPlace = inPlace;
            ctx->stopDue = stopDue;
            ctx->leaving = leaving;
        }

        void clearFakeAimLocked(uint8_t *rdram)
        {
            if (g_game == 0u)
                return;
            for (uint32_t off = 0; off < 0x40u; off += 4u)
                setWord(rdram, g_game + kFakeCsOffset + off, 0u);
            g_fakeAimChecked = false;
        }

        uint32_t specialStartTimer(uint8_t *rdram, uint32_t kind)
        {
            switch (kind)
            {
            case 0xc0u: return 135u; // Sweet Tooth retail start 0x87
            case 0x1a0u: return 60u; // Darkside retail start 0x3c
            case 0x180u: // Warthog: SmallData TANKCAR_FLAME_DURATION * 60 (retail 2 -> 120)
            {
                const uint32_t seconds = word(rdram, 0x004fabdcu);
                return (seconds > 0u && seconds < 1000u ? seconds : 2u) * 60u;
            }
            case 0x1e0u: return 300u; // Minion retail start 0x12c
            default: return 0u;
            }
        }

        bool isBlitzOrdinaryKind(uint32_t kind)
        {
            switch (kind)
            {
            case 0x02u: case 0x03u: case 0x06u: case 0x07u: case 0x0du: case 0x0fu:
            case 0x11u: case 0x12u: case 0x14u: case 0x15u: case 0x16u: case 0x17u:
            case 0x1cu: case 0x1fu: case 0x22u:
                return true;
            default:
                return false;
            }
        }

        int blitzFalloffDamage(uint32_t kind, int baseDamage, float distance)
        {
            if (kind == 0x1cu) // rocks always 6
                return 6;
            if (distance > 50.0f && distance < 200.0f && baseDamage >= 4)
                return static_cast<int>(baseDamage * (1.3333334f - distance * 0.006666667f));
            return baseDamage;
        }

        int carByOwnerId(const uint8_t *rdram, uint32_t game, uint32_t ownerId);

        // Where our cars stand in the game's vehicle list (TheGame + i * 0x2d00, up to 0x72). Not always 0..7: a level's
        // own traffic (kinds from 2000 on) is loaded before the cars. Car i here is the i-th vehicle of a car's kind.
        constexpr uint32_t kVehicleSlots = 0x72u, kVehicleKindAt = 0x20a8u, kFirstOtherKind = 0x400u;
        int g_carPlace[kCarLimit] = {0, 1, 2, 3, 4, 5, 6, 7};
        int g_carPlaces = kCarLimit;
        uint32_t carOf(uint32_t game, int car)
        {
            return game != 0u && car >= 0 && car < kCarLimit && g_carPlace[car] >= 0 ? game + static_cast<uint32_t>(g_carPlace[car]) * kVehicleStride : 0u;
        }
        void refreshCarPlacesLocked(const uint8_t *rdram, uint32_t game)
        {
            int found = 0, places[kCarLimit];
            const uint32_t count = game != 0u ? std::min(word(rdram, game + kVehicleCount), kVehicleSlots) : 0u;
            for (uint32_t i = 0; i < count && found < kCarLimit; ++i)
                if (const uint32_t kind = word(rdram, game + i * kVehicleStride + kVehicleKindAt); kind != 0u && kind < kFirstOtherKind)
                    places[found++] = static_cast<int>(i);
            g_carPlaces = found > 0 ? found : kCarLimit;
            for (int i = 0; i < kCarLimit; ++i)
                g_carPlace[i] = found == 0 ? i : i < found ? places[i] : -1;
        }

        int carByInteractiveId(const uint8_t *rdram, uint32_t interactiveId)
        {
            if (g_game == 0u || interactiveId == 0u)
                return -1;
            const int count = std::clamp(static_cast<int>(word(rdram, g_game + kVehicleCount)), 0, static_cast<int>(kVehicleSlots));
            for (int i = 0; i < kCarLimit; ++i)
            {
                if (g_carPlace[i] >= 0 && g_carPlace[i] < count &&
                    word(rdram, g_game + kVehicleInteractiveIds + 4u * static_cast<uint32_t>(g_carPlace[i])) == interactiveId)
                    return i;
            }
            return carByOwnerId(rdram, g_game, interactiveId);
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
            if (game == 0u || vehicle < game || vehicle >= game + kVehicleSlots * kVehicleStride)
                return -1;
            const uint32_t offset = vehicle - game;
            if (offset % kVehicleStride != 0u)
                return -1;
            const int place = static_cast<int>(offset / kVehicleStride);
            for (int i = 0; i < kCarLimit; ++i)
                if (g_carPlace[i] == place)
                    return i;
            return -1;
        }
        uint32_t carAddress(uint32_t car)
        {
            return carOf(g_game, static_cast<int>(car));
        }
        void resetSkillHitsLocked(int car)
        {
            if (car >= 0 && car < kCarLimit)
            {
                g_skillHits[car] = 0u;
                g_skillStamp[car] = 0u;
                g_skillStampValid[car] = false;
            }
        }
        // REVIEW_7 part 1: rocks (kind 0x1C) and spikes (kind 0x12) start a salvo of their own and set the car's
        // skill hit counter to 0; a new salvo stamp is what marks that start.
        void noteSkillSalvoResetLocked(const uint8_t *rdram, uint32_t weapon)
        {
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u)
                return;
            const uint32_t kind = word(rdram, weapon + kWeaponKindOffset);
            if (kind != 0x12u && kind != 0x1cu)
                return;
            const int car = carIndex(rdram, g_game, word(rdram, weapon + kWeaponOwner));
            if (car < 0)
                return;
            const uint32_t stamp = word(rdram, weapon + kWeaponStateKind);
            if (!g_skillStampValid[car] || g_skillStamp[car] != stamp)
            {
                g_skillStampValid[car] = true;
                g_skillStamp[car] = stamp;
                g_skillHits[car] = 0u;
            }
        }
        uint32_t carCs(uint32_t vehicle)
        {
            return vehicle != 0u ? word(g_rdram, vehicle + kCs) : 0u;
        }

        void resetSavedRolesLocked()
        {
            for (int i = 0; i < kCarLimit; ++i)
            {
                g_savedController[i] = 0u;
                g_savedAi[i] = 0u;
                g_savedDriver[i] = 0u;
                g_savedPlayer[i] = 0u;
                g_savedHasCamera[i] = 0u;
                g_savedView[i] = 0u;
                g_savedValid[i] = false;
            }
        }

        // Save the role fields of every loaded car (state 1 or 2) after the game's InitPlayers bound them (SetAICar /
        // SetPlayerCar), before we change their roles.
        void saveRolesLocked(uint8_t *rdram, uint32_t game)
        {
            resetSavedRolesLocked();
            if (game == 0u)
                return;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = carOf(game, i);
                if (vehicle == 0u || word(rdram, vehicle + kState) == 0u)
                    continue;
                g_savedController[i] = word(rdram, vehicle + kController);
                g_savedAi[i] = word(rdram, vehicle + kAiPointer);
                g_savedDriver[i] = word(rdram, vehicle + kDriver);
                g_savedPlayer[i] = word(rdram, vehicle + kPlayer);
                g_savedHasCamera[i] = word(rdram, vehicle + kHasCamera);
                g_savedView[i] = word(rdram, vehicle + kViewIndex);
                g_savedValid[i] = true;
            }
        }

        void initSharedControllerLocked(uint8_t *rdram, uint32_t game)
        {
            if (game == 0u || rdram == nullptr)
                return;
            const uint32_t record = game + kSharedController;
            for (uint32_t off = 0; off < kComboStride; off += 4u)
                setWord(rdram, record + off, 0u);
            setWord(rdram, record + 0x7b4u, 0xffffffffu); // padPort = -1: readers of the record stay inert
        }

        void aiListAddLocked(uint8_t *rdram, uint32_t game, uint32_t vehicle)
        {
            if (game == 0u || vehicle == 0u)
                return;
            uint32_t count = word(rdram, game + kAiCarListCount);
            for (uint32_t i = 0; i < count && i < 10u; ++i)
                if (word(rdram, game + kAiVehicles + 4u * i) == vehicle)
                    return;
            if (count < 10u)
            {
                setWord(rdram, game + kAiVehicles + 4u * count, vehicle);
                ++count;
                setWord(rdram, game + kAiCarListCount, count);
                setWord(rdram, game + kAiCarListCount - 4u, count);
            }
        }

        void aiListRemoveLocked(uint8_t *rdram, uint32_t game, uint32_t vehicle)
        {
            if (game == 0u || vehicle == 0u)
                return;
            for (int i = 0; i < 10; ++i)
            {
                const uint32_t at = game + kAiVehicles + 4u * static_cast<uint32_t>(i);
                if (word(rdram, at) == vehicle)
                {
                    for (int j = i + 1; j < 10; ++j)
                        setWord(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(j - 1),
                                word(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(j)));
                    setWord(rdram, game + kAiVehicles + 36u, 0u);
                    uint32_t count = word(rdram, game + kAiCarListCount);
                    if (count > 0u)
                        --count;
                    setWord(rdram, game + kAiCarListCount, count);
                    setWord(rdram, game + kAiCarListCount - 4u, count);
                    break;
                }
            }
        }

        // Put a loaded car into the role its owner asks for (A4, B2): bots get their loaded controller (+0x2000, 0 for
        // an AI car), AI record (+0x2004), driver record (+0x2008), player index, camera and view back; remote cars
        // share the idle combo record and have no AI or driver record; our own car gets its loaded combo record back
        // and no AI or driver record. The interactive id (+0x20b0) is put back for every owner (A2).
        void applyRoleLocked(uint8_t *rdram, uint32_t game, int slot, Owner owner, bool manageAiList)
        {
            if (rdram == nullptr || game == 0u || slot < 0 || slot >= kCarLimit)
                return;
            const uint32_t vehicle = carOf(game, slot);
            if (vehicle == 0u)
                return;
            if (owner == Owner::MyBot || owner == Owner::HostBot)
            {
                g_remote[slot] = false;
                if (g_savedValid[slot])
                {
                    setWord(rdram, vehicle + kController, g_savedController[slot]);
                    setWord(rdram, vehicle + kAiPointer, g_savedAi[slot]);
                    setWord(rdram, vehicle + kDriver, g_savedDriver[slot]);
                    setWord(rdram, vehicle + kPlayer, g_savedPlayer[slot]);
                    setWord(rdram, vehicle + kHasCamera, g_savedHasCamera[slot]);
                    setWord(rdram, vehicle + kViewIndex, g_savedView[slot]);
                }
                setWord(rdram, vehicle + kState, 2u);
                if (manageAiList)
                    aiListAddLocked(rdram, game, vehicle);
            }
            else if (owner == Owner::Mine)
            {
                g_remote[slot] = false;
                setWord(rdram, vehicle + kState, 1u);
                setWord(rdram, vehicle + kController,
                        g_savedValid[slot] && g_savedController[slot] != 0u ? g_savedController[slot]
                                                                            : game + kCombosBase);
                setWord(rdram, vehicle + kAiPointer, 0u);
                setWord(rdram, vehicle + kDriver, 0u);
                if (g_savedValid[slot])
                {
                    setWord(rdram, vehicle + kPlayer, g_savedPlayer[slot]);
                    setWord(rdram, vehicle + kHasCamera, g_savedHasCamera[slot]);
                    setWord(rdram, vehicle + kViewIndex, g_savedView[slot]);
                }
                if (manageAiList)
                    aiListRemoveLocked(rdram, game, vehicle);
            }
            else // Other, Watching, None: remote player-state car with the shared idle controller record
            {
                g_remote[slot] = true;
                setWord(rdram, vehicle + kState, 1u);
                setWord(rdram, vehicle + kPlayer, kRemoteViewIndex);
                setWord(rdram, vehicle + kHasCamera, 0u);
                setWord(rdram, vehicle + kViewIndex, kRemoteViewIndex);
                setWord(rdram, vehicle + kAiPointer, 0u);
                setWord(rdram, vehicle + kDriver, 0u);
                setWord(rdram, vehicle + kController, game + kSharedController);
                for (uint32_t b = 0; b < kInputCount; ++b)
                    setByte(rdram, vehicle + kInputs + b, 0u);
                if (manageAiList)
                    aiListRemoveLocked(rdram, game, vehicle);
            }
            setWord(rdram, game + kVehicleInteractiveIds + 4u * static_cast<uint32_t>(g_carPlace[slot]), word(rdram, vehicle + kOwnerId));
        }

        void emitLocked(Event event)
        {
            // Public car numbers are match-entry slots; internal hooks use game vehicle slots.
            if (event.car >= 0 && event.car < kCarLimit)
                event.car = entryForSlot(event.car);
            if (event.other >= 0 && event.other < kCarLimit)
                event.other = entryForSlot(event.other);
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
                const uint32_t vehicle = carOf(game, i);
                if (vehicle != 0u && word(rdram, vehicle + kOwnerId) == ownerId)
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

        int mapLevelIndex(const std::string &name)
        {
            static const char *const kNames[] = {
                "SUBURB", "JUNKYARD", "FREEWAY", "PRISON", "ROOFTOP", "CITY", "LOOP", "DEATH1", "DEATH2",
                "DEATH3", "DEATH4", "DEATH5", "DEATH6", "ROOFTOP2", "STADIUM", "SHIP", "ASYLUM", "MINICITY",
                "MINIBURB", "JUNK2", "ROOFBOSS"};
            std::string lower = name;
            for (char &c : lower)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (int i = 0; i < 21; ++i)
            {
                std::string candidate = kNames[i];
                for (char &c : candidate)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (lower == candidate)
                    return i;
            }
            return -1;
        }

        int matchModeIndex(const std::string &name)
        {
            std::string lower = name;
            for (char &c : lower)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower.empty() || lower == "deathmatch" || lower == "death match" || lower == "dm")
                return 6; // the shell's multiplayer deathmatch play kind
            if (lower == "lastman" || lower == "last man standing" || lower == "lastmanstanding" || lower == "lms")
                return 7;
            if (lower == "coop" || lower == "co-op" || lower == "cooperative")
                return 4;
            bool digits = !lower.empty();
            for (char c : lower)
                if (!std::isdigit(static_cast<unsigned char>(c)))
                    digits = false;
            if (digits)
            {
                const long value = std::strtol(lower.c_str(), nullptr, 10);
                if (value >= 0 && value <= 9)
                    return static_cast<int>(value);
            }
            return -1;
        }

        // Destructible objects: type 8 entries in the game's Interactives table, numbered in table order.
        void scanObjectsLocked(uint8_t *rdram)
        {
            for (int i = 0; i < 1500; ++i)
                g_objectInteractive[i] = -1;
            for (int i = 0; i < 2048; ++i)
                g_interactiveObject[i] = -1;
            std::memset(g_brokenObject, 0, sizeof(g_brokenObject));
            g_objectCount = 0;
            if (word(rdram, kInteractivesAddress + 0x4000u) == 0u)
                return;
            const uint32_t count = std::min<uint32_t>(word(rdram, kInteractivesAddress + 0x4000u), 2048u);
            for (uint32_t i = 1u; i < count && g_objectCount < 1500; ++i)
            {
                if (word(rdram, kInteractivesAddress + 0x2000u + i * 4u) == 8u)
                {
                    g_objectInteractive[g_objectCount] = static_cast<int16_t>(i);
                    g_interactiveObject[i] = static_cast<int16_t>(g_objectCount);
                    ++g_objectCount;
                }
            }
        }

        // The cars of a match in the order the game loads them: our own, then the bots, the highest number first, then the
        // rest. The bots must be the first computer cars: the game keeps its AI records by their place in the AI list
        // (gameUpdateAIFlags: record i belongs to car i). A player takes the lowest free number, so the bot that makes room
        // for one is the last of the list.
        int matchOrder(int localEntry, int (&order)[kCarLimit])
        {
            int n = 0;
            const auto bot = [](int i) { return g_matchCars[i].owner == Owner::MyBot || g_matchCars[i].owner == Owner::HostBot; };
            if (localEntry >= 0)
                order[n++] = localEntry;
            for (int i = kCarLimit - 1; i >= 0; --i)
                if (i != localEntry && g_matchCars[i].used && bot(i))
                    order[n++] = i;
            for (int i = 0; i < kCarLimit; ++i)
                if (i != localEntry && g_matchCars[i].used && !bot(i))
                    order[n++] = i;
            return n;
        }

        void applyMatchShellLocked(uint8_t *rdram, uint32_t shell)
        {
            int localEntry = -1;
            if (g_mySlot >= 0 && g_mySlot < kCarLimit && g_matchCars[g_mySlot].used)
                localEntry = g_mySlot;
            else
            {
                for (int i = 0; i < kCarLimit; ++i)
                    if (g_matchCars[i].used) { localEntry = i; break; }
            }
            if (localEntry < 0 || shell == 0u)
                return;
            setWord(rdram, shell + kShellNumPlayers, 1u);
            int aiCount = 0;
            for (int i = 0; i < 4; ++i)
                setWord(rdram, shell + kShellPlayerCar + 4u * static_cast<uint32_t>(i),
                        i == 0 ? g_matchCars[localEntry].kind : 0u);
            for (int i = 0; i < 10; ++i)
                setWord(rdram, shell + kShellAiCar + 4u * static_cast<uint32_t>(i), 0u);
            int order[kCarLimit] = {};
            for (int i = 1, n = matchOrder(localEntry, order); i < n; ++i)
                setWord(rdram, shell + kShellAiCar + 4u * static_cast<uint32_t>(aiCount++), g_matchCars[order[i]].kind);
            setWord(rdram, shell + kShellNumAiCars, static_cast<uint32_t>(aiCount));
            if (g_matchLevel >= 0)
                setWord(rdram, shell + kShellLevel, static_cast<uint32_t>(g_matchLevel));
            if (g_matchMode >= 0)
                setWord(rdram, shell + kShellGameMode, static_cast<uint32_t>(g_matchMode));
        }

        // Test match, part 1: before LoadCarsDB reads the shell's match settings, select one player car and seven
        // computer cars of different kinds. The game then loads eight real Vehicle records with their own models.
        void selectAICarsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            callWhole(kSelectAICars, SelectAICars__5Shell_0x15ea48, rdram, ctx, runtime);
            if (!g_testEnabled && !g_matchConfigured)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t shell = word(rdram, kShellPointer);
            if (shell != 0u)
            {
                if (g_matchConfigured)
                {
                    applyMatchShellLocked(rdram, shell);
                }
                else
                {
                    static constexpr uint32_t kTestCars[kCarLimit] = {0x20u, 0x40u, 0x60u, 0x80u, 0xa0u, 0xc0u, 0xe0u, 0x100u};
                    setWord(rdram, shell + kShellNumPlayers, 1u);
                    setWord(rdram, shell + kShellNumAiCars, 7u);
                    for (int i = 0; i < 4; ++i)
                        setWord(rdram, shell + kShellPlayerCar + 4u * static_cast<uint32_t>(i), i == 0 ? kTestCars[0] : 0u);
                    for (int i = 0; i < 10; ++i)
                        setWord(rdram, shell + kShellAiCar + 4u * static_cast<uint32_t>(i), i < 7 ? kTestCars[i + 1] : 0u);
                }
            }
            g_testMatch = true;
            g_matchActive.store(true, std::memory_order_release);
            refreshMatchInputOpenLocked();
            tmb::rules::setOnline(true); // also makes online map loading and balance active for this match
            std::fprintf(stderr, "[tmb:net] %s match: shell set up (%s)\n",
                         g_matchConfigured ? "configured" : "test", g_matchMap.c_str());
        }

        // Match load, part 2: after Shell::InitPlayers bound the loaded cars. Configured matches keep the
        // game's driver for MyBot/HostBot cars (state 2) and turn other remote players into state 1 slots with
        // no camera, HUD or pad; the TMB_TEST_MATCH path turns cars 1..7 into remote player slots the old way.
        // Runs once InitPlayers is through (finishSetupLocked).
        void playersReadyLocked(uint8_t *rdram)
        {
            if ((!g_testEnabled && !g_matchConfigured) || g_game == 0u)
                return;
            refreshCarPlacesLocked(rdram, g_game);
            resetRelicVisualsForLevelLoadLocked();
            const uint32_t game = g_game;
            for (int i = 0; i < kCarLimit; ++i)
            {
                g_remote[i] = false;
                g_owner[i] = Owner::None;
                g_relic[i] = -1;
                g_relicBaseMax[i] = 0.0f;
                g_assassinHidden[i] = false;
                g_deathApproved[i] = false;
                g_special[i] = OnlineSpecial{};
                g_slotActive[i] = false;
                g_matchEntryForSlot[i] = -1;
                g_entryToSlot[i] = -1;
                std::memset(g_testInputs[i], 0, kInputCount);
                const uint32_t vehicle = carAddress(i);
                if (vehicle != 0u)
                    setByte(rdram, vehicle + kAssassinFlag, 0u);
            }
            std::memset(g_pickupFullHealth, 0, sizeof(g_pickupFullHealth));
            std::memset(g_halLanded, 0, sizeof(g_halLanded));
            saveRolesLocked(rdram, game);
            initSharedControllerLocked(rdram, game);
            const uint32_t playerVehicle = word(rdram, game + kPlayerVehicles);
            const int playerSlot = carIndex(rdram, game, playerVehicle);
            // Loaded AI vehicle slots in their original list order (before the list is changed).
            uint32_t aiPtrs[10] = {};
            int aiSlots[10] = {};
            int aiCount = 0;
            for (int i = 0; i < 10; ++i)
            {
                const uint32_t ptr = word(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(i));
                const int slot = carIndex(rdram, game, ptr);
                if (slot >= 0 && slot != playerSlot)
                {
                    aiPtrs[aiCount] = ptr;
                    aiSlots[aiCount] = slot;
                    ++aiCount;
                }
            }
            int remoteCount = 0, botCount = 0;
            uint32_t botPtrs[10] = {};
            if (g_matchConfigured)
            {
                int order[kCarLimit] = {};
                int orderCount = 0;
                int localEntry = (g_mySlot >= 0 && g_mySlot < kCarLimit && g_matchCars[g_mySlot].used) ? g_mySlot : -1;
                if (localEntry < 0)
                    for (int i = 0; i < kCarLimit; ++i)
                        if (g_matchCars[i].used) { localEntry = i; break; }
                orderCount = matchOrder(localEntry, order);
                if (playerSlot >= 0 && playerVehicle != 0u)
                {
                    g_slotActive[playerSlot] = true;
                    g_matchEntryForSlot[playerSlot] = orderCount > 0 ? order[0] : -1;
                    if (orderCount > 0 && order[0] >= 0)
                        g_entryToSlot[order[0]] = playerSlot;
                    Owner owner = orderCount > 0 ? g_matchCars[order[0]].owner : Owner::Mine;
                    if (g_mySlot < 0)
                    {
                        // Watching: the game's player car is still a remote car.
                        g_owner[playerSlot] = owner;
                        applyRoleLocked(rdram, game, playerSlot, owner == Owner::Mine ? Owner::Other : owner, false);
                    }
                    else
                    {
                        if (owner != Owner::Mine)
                            owner = Owner::Mine;
                        g_owner[playerSlot] = owner;
                        applyRoleLocked(rdram, game, playerSlot, owner, false);
                    }
                    if (g_remote[playerSlot])
                        ++remoteCount;
                    else if (g_owner[playerSlot] == Owner::MyBot || g_owner[playerSlot] == Owner::HostBot)
                        ++botCount;
                }
                int nextEntry = 1;
                for (int i = 0; i < aiCount; ++i)
                {
                    const uint32_t vehicle = aiPtrs[i];
                    const int slot = aiSlots[i];
                    Owner owner = Owner::Other;
                    int entry = -1;
                    if (nextEntry < orderCount)
                    {
                        entry = order[nextEntry++];
                        owner = g_matchCars[entry].owner;
                        if (owner == Owner::Mine)
                            owner = Owner::Other;
                    }
                    g_slotActive[slot] = true;
                    g_matchEntryForSlot[slot] = entry;
                    if (entry >= 0)
                        g_entryToSlot[entry] = slot;
                    g_owner[slot] = owner;
                    setByte(rdram, vehicle + kAssassinFlag, 0u);
                    applyRoleLocked(rdram, game, slot, owner, false);
                    if (g_remote[slot])
                        ++remoteCount;
                    else if (owner == Owner::MyBot || owner == Owner::HostBot)
                        botPtrs[botCount++] = vehicle;
                }
                // Keep only the bot vehicles in the AI list.
                for (int i = 0; i < 10; ++i)
                    setWord(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(i), i < botCount ? botPtrs[i] : 0u);
                setWord(rdram, game + kAiCarListCount, static_cast<uint32_t>(botCount));
                setWord(rdram, game + kAiCarListCount - 4u, static_cast<uint32_t>(botCount));
            }
            else
            {
                if (playerSlot >= 0)
                {
                    g_owner[playerSlot] = Owner::Mine;
                    g_slotActive[playerSlot] = true;
                    applyRoleLocked(rdram, game, playerSlot, Owner::Mine, false);
                }
                for (int i = 0; i < aiCount; ++i)
                {
                    const int slot = aiSlots[i];
                    g_owner[slot] = Owner::Other;
                    g_slotActive[slot] = true;
                    applyRoleLocked(rdram, game, slot, Owner::Other, false);
                    ++remoteCount;
                }
                // The cars are no longer in the AI list; only the local player stays in playerCount/playerVehicles.
                for (int i = 0; i < 10; ++i)
                    setWord(rdram, game + kAiVehicles + 4u * static_cast<uint32_t>(i), 0u);
                setWord(rdram, game + kAiCarListCount, 0u);
                setWord(rdram, game + kAiCarListCount - 4u, 0u); // aiCarCount +0x1b3dc0
            }
            if (!g_matchConfigured)
                for (int i = 0; i < kCarLimit; ++i)
                {
                    g_entryToSlot[i] = i;
                    g_matchEntryForSlot[i] = i;
                }
            clearFakeAimLocked(rdram);
            scanObjectsLocked(rdram);
            g_fakeAimChecked = false;
            g_testMatch = true;
            g_matchActive.store(true, std::memory_order_release);
            refreshMatchInputOpenLocked();
            std::fprintf(stderr, "[tmb:net] match loaded: %d remote car slots, %d bot slots, local slot %d, first car at place %d of %u vehicles\n",
                         remoteCount, botCount, playerSlot, g_carPlace[0], word(rdram, game + kVehicleCount));
        }

        // Our part after one of the game's set-up functions. They load and may be left in the middle (an event due),
        // so our part waits for the next hook of the set-up when that happened: main calls InitBeforeDbLoad,
        // LoadLevelFiles, InitAfterDbLoad, InitPlayers and gameReestablishViews one after the other.
        bool g_afterLoadDue = false, g_playersDue = false;
        uint32_t g_modeGame = 0u, g_modeBack = 0u; // the game whose mode is changed for its views, and its own mode
        void levelReadyLocked(uint8_t *rdram, uint32_t game);
        void finishSetupLocked(uint8_t *rdram)
        {
            g_rdram = rdram;
            if (g_modeGame != 0u)
                setWord(rdram, g_modeGame + kGameMode, g_modeBack), g_modeGame = 0u;
            if (g_afterLoadDue)
                g_afterLoadDue = false, levelReadyLocked(rdram, g_game);
            if (g_playersDue)
                g_playersDue = false, playersReadyLocked(rdram);
        }
        void initPlayersOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                finishSetupLocked(rdram);
                g_playersDue = true;
            }
            callPrior(kInitPlayers, InitPlayers__5Shell_0x15eeb0, rdram, ctx, runtime);
            if (ctx->leaving != 0u)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            finishSetupLocked(rdram);
        }

        // The views and the camera of a match of ours: one, over the whole screen. The game's deathmatch (mode 6) is a
        // split-screen mode and always sets up two or four, so these two see a mode with one view (5).
        void withOneView(uint32_t address, RecompiledFunction fallback, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                finishSetupLocked(rdram);
                const uint32_t game = getRegU32(ctx, 4);
                if (g_matchConfigured && game != 0u)
                {
                    g_modeGame = game, g_modeBack = word(rdram, game + kGameMode);
                    setWord(rdram, game + kGameMode, 5u);
                }
            }
            callPrior(address, fallback, rdram, ctx, runtime);
            if (ctx->leaving != 0u)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            finishSetupLocked(rdram);
        }
        void initBeforeDbLoadOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            withOneView(kInitBeforeDbLoad, InitBeforeDbLoad__7TheGame_0x12eaa8, rdram, ctx, runtime);
        }
        void reestablishViewsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            withOneView(kReestablishViews, gameReestablishViews__7TheGame_0x135580, rdram, ctx, runtime);
        }

        void initAfterDbLoadOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                finishSetupLocked(rdram);
                g_game = getRegU32(ctx, 4);
                g_afterLoadDue = true;
            }
            callPrior(kInitAfterDbLoad, InitAfterDbLoad__7TheGame_0x12f258, rdram, ctx, runtime);
            if (ctx->leaving != 0u)
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            finishSetupLocked(rdram);
        }
        void levelReadyLocked(uint8_t *rdram, uint32_t game)
        {
            {
                refreshCarPlacesLocked(rdram, game);
                resetRelicVisualsForLevelLoadLocked();
                if (g_matchConfigured)
                {
                    if (g_matchLevel >= 0)
                        setWord(rdram, game + kGameLevel, static_cast<uint32_t>(g_matchLevel));
                    if (g_matchMode >= 0)
                        setWord(rdram, game + kGameMode, static_cast<uint32_t>(g_matchMode));
                }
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
                resetSavedRolesLocked();
                clearFakeAimLocked(rdram);
                std::memset(g_damageRest, 0, sizeof(g_damageRest));
                g_fakeAimChecked = false;
                for (int i = 0; i < kCarLimit; ++i)
                    g_slotActive[i] = true;
                g_volleyStamp = 0u;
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
                g_runtime = runtime;
                if (g_hold)
                {
                    // A8: the car's whole frame is frozen while the match holds.
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
                const uint32_t vehicle = getRegU32(ctx, 4);
                const int car = carIndex(rdram, g_game, vehicle);
                if (car >= 0 && g_deathCallback && byte(rdram, vehicle + kBlowUpPending) != 0u &&
                    word(rdram, vehicle + kAirborne) == 0u)
                {
                    if (!g_deathCallback(entryForSlot(car)))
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
            callPrior(kVehicleUpdate, vehicleUpdate__7Vehicle_0x1a83a8, rdram, ctx, runtime);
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
            callPrior(kVehicleCheckForCombos, vehicleCheckForCombos__7Vehicle_0x1af4c0, rdram, ctx, runtime);
        }

        void vehicleUpdateFrozenOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int slot = carIndex(rdram, g_game, getRegU32(ctx, 4));
            if (g_testMatch && slot >= 0 && g_remote[slot])
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            callPrior(kVehicleUpdateFrozen, vehicleUpdateFrozenPlayer__7Vehicle_0x1a90b8, rdram, ctx, runtime);
        }

        // The game's texts of messages 0x10 to 0x12 (Kill 1, 2, 3 Enemies to Advance: never said in a match of ours) are
        // the room for one line of our own. Put back when the match ends.
        constexpr uint32_t kHuds = 0x001abe50u, kMessageNumber = 0x10u, kMessageText = 0x004e5920u, kMessageRoom = 0x58u;
        uint8_t g_messageKept[kMessageRoom] = {};
        bool g_messageIsKept = false;
        void keepMessageLocked(uint8_t *rdram)
        {
            if (!g_messageIsKept)
                for (uint32_t i = 0; i < kMessageRoom; ++i)
                    g_messageKept[i] = byte(rdram, kMessageText + i);
            g_messageIsKept = true;
        }
        void putBackMessageLocked(uint8_t *rdram)
        {
            if (g_messageIsKept && rdram != nullptr)
                for (uint32_t i = 0; i < kMessageRoom; ++i)
                    setByte(rdram, kMessageText + i, g_messageKept[i]);
            g_messageIsKept = false;
        }

        // Hud::AddMessage for the one player's HUD: shown now, or after the one shown when that has the lower number.
        void addMessageLocked(uint8_t *rdram, uint32_t message, int32_t priority)
        {
            const uint32_t hud = g_game + kHuds;
            const bool wait = static_cast<int32_t>(word(rdram, hud + 0x9d8u)) < priority;
            setWord(rdram, hud + (wait ? 0x9dcu : 0x9ccu), message);
            setWord(rdram, hud + (wait ? 0x9e0u : 0x9d0u), 0u);
            setWord(rdram, hud + (wait ? 0x9e4u : 0x9d8u), static_cast<uint32_t>(priority));
            if (!wait)
                setWord(rdram, hud + 0x9d4u, 180u);
        }

        // Hud::updateCounters: the dial of the enemies left. In a deathmatch it counts the players of the split screen, and a
        // match of ours has one; so it is shown everybody else who is alive, bots too, as against computer cars.
        void updateCountersOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            const uint32_t shell = word(rdram, kShellPointer);
            if (!g_matchConfigured || g_game == 0u || shell == 0u)
            {
                callPrior(kUpdateCounters, updateCounters__3Hud_0x13b880, rdram, ctx, runtime);
                return;
            }
            uint32_t alive = 0;
            for (int i = 0; i < kCarLimit; ++i)
                if (const uint32_t v = carAddress(static_cast<uint32_t>(i)); v != 0u && g_slotActive[i] && g_owner[i] != Owner::Mine &&
                    word(rdram, v + kState) != 0u && byte(rdram, v + kDead) == 0u && flt(rdram, v + kHealth) > 0.0f)
                    ++alive;
            const uint32_t mode = word(rdram, shell + kShellGameMode), counted = word(rdram, g_game + kAliveAiCount);
            setWord(rdram, shell + kShellGameMode, 1u);
            setWord(rdram, g_game + kAliveAiCount, alive);
            callWhole(kUpdateCounters, updateCounters__3Hud_0x13b880, rdram, ctx, runtime);
            setWord(rdram, shell + kShellGameMode, mode);
            setWord(rdram, g_game + kAliveAiCount, counted);
        }

        // TMB Online's buttons for its numbers on the picture (its playerUpdateInputs, 0x17CB5C to 0x17CC70): with the
        // vehicle's byte +0x595 (the shoulder button of the weapon display) held, LEFT goes on to the next kind of numbers
        // and UP shows or hides the mode and the limits.
        int g_panelStats = 1;
        bool g_panelLimits = true, g_panelLatch = false;
        void panelButtonsLocked(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime, uint32_t vehicle)
        {
            if (g_capturePad.load(std::memory_order_acquire))
                return;
            const uint32_t sp = (getRegU32(ctx, 29) - 0x80u) & ~0x0Fu;
            R5900Context padCall = *ctx;
            SET_GPR_U32(&padCall, 29, sp);
            SET_GPR_U32(&padCall, 4, 0u);
            tmb::original(inputGetPlayerPad__Fi_0x1d8658, rdram, &padCall, runtime);
            const uint32_t pad = getRegU32(&padCall, 2);
            const auto held = [&](uint32_t button)
            {
                R5900Context call = *ctx;
                SET_GPR_U32(&call, 29, sp);
                SET_GPR_U32(&call, 4, button);
                SET_GPR_U32(&call, 5, pad);
                tmb::original(inputGetInput__Fii_0x1d8770, rdram, &call, runtime);
                return getRegU32(&call, 2) != 0u;
            };
            const bool left = held(0x80u), up = held(0x10u);
            if (!left && !up)
                g_panelLatch = false;
            else if (!g_panelLatch && byte(rdram, vehicle + 0x595u) != 0u)
            {
                g_panelLatch = true;
                if (left)
                    g_panelStats = (g_panelStats + 1) % 3;
                else
                    g_panelLimits = !g_panelLimits;
            }
        }

        // Local player input: the original reads the pad. In the test match slots 1..7 get the set inputs instead.
        // In a match from startMatch a lost controller asks the menu callback once instead of leaving the race (A7).
        void playerUpdateInputsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::function<void()> menu;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                const uint32_t vehicle = getRegU32(ctx, 4);
                const int slot = carIndex(rdram, g_game, vehicle);
                if (g_testMatch && slot >= 0 && g_remote[slot])
                {
                    for (uint32_t b = 0; b < kInputCount; ++b)
                        setByte(rdram, vehicle + kInputs + b, g_testInputs[slot][b]);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
                if (g_matchConfigured && slot >= 0)
                {
                    g_lostPadSeen = false;
                    callWhole(kPlayerUpdateInputs, playerUpdateInputs__7Vehicle_0x156810, rdram, ctx, runtime);
                    if (slot == g_entryToSlot[g_mySlot >= 0 ? g_mySlot : 0])
                        panelButtonsLocked(rdram, ctx, runtime, vehicle);
                    if (g_lostPadSeen)
                    {
                        g_lostPadSeen = false;
                        if (!g_lostPadNotified)
                        {
                            g_lostPadNotified = true;
                            menu = g_menuCallback;
                        }
                    }
                    else
                    {
                        g_lostPadNotified = false;
                    }
                }
                else
                {
                    callWhole(kPlayerUpdateInputs, playerUpdateInputs__7Vehicle_0x156810, rdram, ctx, runtime);
                    return;
                }
            }
            if (menu)
                menu();
        }

        // A5: a HostBot runs the host's inputs, like playerUpdateInputs does for another player, and nothing else.
        // State 2, its AI record and its place in the AI list stay, so MyBot <-> HostBot needs no more than the owner.
        void aiUpdateInputsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                const uint32_t vehicle = getRegU32(ctx, 4);
                const int slot = carIndex(rdram, g_game, vehicle);
                if (g_testMatch && slot >= 0 && g_owner[slot] == Owner::HostBot)
                {
                    for (uint32_t b = 0; b < kInputCount; ++b)
                        setByte(rdram, vehicle + kInputs + b, g_testInputs[slot][b]);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callPrior(kAiUpdateInputs, aiUpdateInputs__7Vehicle_0x1014a0, rdram, ctx, runtime);
        }

        // A7: START during a match from startMatch calls the menu callback and nothing else (no pause, no leave).
        // The game's pause latch (pauseSelect, cleared when START is up) keeps one press to one call.
        void rtPauseRTOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_runtime = runtime;
            std::function<void()> menu;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                if (!g_matchConfigured)
                {
                    callPrior(kRtPauseRT, rtPauseRT__Fv_0x15ba28, rdram, ctx, runtime);
                    return;
                }
                ctx->pc = getRegU32(ctx, 31);
                bool pressed = true;
                if (runtime != nullptr && rdram != nullptr && g_game != 0u)
                {
                    pressed = false;
                    const uint32_t rawViews = word(rdram, g_game + kGameViewCount);
                    const uint32_t views = rawViews < 4u ? rawViews : 4u; // 0 views: the original does nothing
                    const uint32_t sp = (getRegU32(ctx, 29) - 0x80u) & ~0x0Fu;
                    for (uint32_t i = 0; i < views; ++i)
                    {
                        R5900Context padCall = *ctx;
                        SET_GPR_U32(&padCall, 29, sp);
                        SET_GPR_U32(&padCall, 4, i);
                        tmb::original(inputGetPlayerPad__Fi_0x1d8658, rdram, &padCall, runtime);
                        const uint32_t pad = getRegU32(&padCall, 2);
                        R5900Context inputCall = *ctx;
                        SET_GPR_U32(&inputCall, 29, sp);
                        SET_GPR_U32(&inputCall, 4, 8u); // START
                        SET_GPR_U32(&inputCall, 5, pad);
                        tmb::original(inputGetInput__Fii_0x1d8770, rdram, &inputCall, runtime);
                        const uint32_t at = kPauseSelectBase + 4u * i;
                        if (getRegU32(&inputCall, 2) == 0u)
                        {
                            setWord(rdram, at, 0u);
                            continue;
                        }
                        if (word(rdram, at) == 0u)
                        {
                            setWord(rdram, at, 1u);
                            pressed = true;
                        }
                    }
                }
                if (pressed)
                    menu = g_menuCallback;
            }
            if (menu)
                menu();
        }

        // A7/A6: while a match from startMatch runs, the game's own returns to the shell do nothing (pause, lost
        // pad, kills reached, one left, everybody dead). endMatch uses the original directly with reason 3.
        void rtReturnToShellOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_runtime = runtime;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            if (g_matchConfigured)
            {
                if (getRegU32(ctx, 4) == 6u)
                    g_lostPadSeen = true;
                SET_GPR_U32(ctx, 2, 0u);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            callPrior(kRtReturnToShell, rtReturnToShell__F14RtReturnReasoni_0x15bb58, rdram, ctx, runtime);
        }

        // A7: the lost-controller path calls shellSetPlayerThatPaused after its swallowed return; do nothing else.
        void shellSetPlayerThatPausedOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                if (g_matchConfigured)
                {
                    SET_GPR_U32(ctx, 2, 0u);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callPrior(kShellSetPlayerThatPaused, shellSetPlayerThatPaused__Fi_0x168148, rdram, ctx, runtime);
        }

        // A7: our death must not count as the end of a match from startMatch (the host ends it).
        void gameCheckPlayerHealthOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                if (g_matchConfigured)
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callPrior(kGameCheckPlayerHealth, gameCheckPlayerHealth__7TheGame_0x133360, rdram, ctx, runtime);
        }

        // A6: after endMatch left a running match, the first front-end frame goes to the MULTIPLAYER page (screen 2).
        void uiFilmClutterOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_runtime = runtime;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                if (g_forceMultiplayerPage && rdram != nullptr)
                {
                    g_forceMultiplayerPage = false;
                    setWord(rdram, kSdataScreen, 2u);
                    setWord(rdram, kSdataNextScreen, 2u);
                    setWord(rdram, kSdataOldScreen, 2u);
                    const uint32_t shell = word(rdram, kShellPointer);
                    if (shell != 0u)
                        setWord(rdram, shell + kShellBackFromGame, 0u); // uiMain read it at entry; do not keep it
                    // The title screen waits for its first film, which only runs when uiMain begins there, and it is the one
                    // who starts the music. We begin at screen 2: say that the film was there, and start the music ourselves.
                    setWord(rdram, 0x004fb270u, 1u); // startedIntroMovie
                    if (shell != 0u)
                    {
                        R5900Context call = *ctx;
                        call.cycleLimit = ~0ull, call.leaving = 0;
                        SET_GPR_U32(&call, 29, (getRegU32(ctx, 29) - 0x100u) & ~0x0Fu);
                        SET_GPR_U32(&call, 4, shell + 0x1a144u);
                        tmb::original(startShellMusic__10ShellSound_0x1795e0, rdram, &call, runtime);
                    }
                }
            }
            callPrior(kUiFilmClutter, uiFilmClutter__FP8_fvectorT0_0x19a710, rdram, ctx, runtime);
        }

        // A8: while the match holds, weapons do not move or hit and the collisions/physics pass does not run.
        void updateWeaponsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool online = tmb::rules::online();
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                if (g_hold)
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callWhole(kUpdateWeapons, UpdateWeapons__7Weapons_0x1b1120, rdram, ctx, runtime);
            // REVIEW_7 part 1: no Spectre warning mark online. A dying Spectre missile (kind 0x15) sets its
            // target's +0x24b8 (+ lockedOn) to 1; InitWeapon also sets it and initWeaponOverride clears it there.
            if (online && g_game != 0u)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                for (int i = 0; i < kCarLimit; ++i)
                {
                    const uint32_t vehicle = carAddress(static_cast<uint32_t>(i));
                    if (vehicle != 0u)
                        setWord(rdram, vehicle + kLockedOn, 0u);
                }
            }
        }

        void gameResolveCollisionsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                if (g_hold)
                {
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callPrior(kGameResolveCollisions, gameResolveCollisions__7TheGame_0x1335c8, rdram, ctx, runtime);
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

        bool adjustShotOnlineLocked(uint8_t *rdram, uint32_t w, Event &e, bool fromFireWeapon);
        void setWeaponTagLocked(uint8_t *rdram, uint32_t weapon, int car, int tag);
        void checkWeaponDropLocked(uint8_t *rdram, uint32_t weapon);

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
                const int32_t slotCar = e.car, slotOther = e.other;
                e.car = slotCar >= 0 ? entryForSlot(slotCar) : -1;
                e.other = slotOther >= 0 ? entryForSlot(slotOther) : -1;
                const bool keep = g_shotCallback(e);
                e.car = slotCar;
                e.other = slotOther;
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
                                bool setSpeed, bool notify = false, bool fromFireWeapon = false, int tag = 0)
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
            const float oldYaw = cs != 0u ? flt(rdram, cs + kCsYaw) : 0.0f;
            setFlt(rdram, muzzle, x);
            setFlt(rdram, muzzle + 4u, y);
            setFlt(rdram, muzzle + 8u, z);
            setWord(rdram, variantAddr, static_cast<uint32_t>(std::max(0, level)));
            setWord(rdram, vehicle + kLauncherBackward, mode != 0 ? 1u : 0u);
            if (cs != 0u)
                setFlt(rdram, cs + kCsYaw, angle); // leave the car's own pitch and roll
            const uint32_t weapons = g_game + kWeaponsBase;
            bool before[kWeaponCount] = {};
            for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
            const uint32_t sp = (getRegU32(ctx, 29) - 0x60u) & ~0x0Fu;
            R5900Context call = *ctx;
            SET_GPR_U32(&call, 29, sp);
            // Minion's fireballs fly straight when a player drives him: start them without a target.
            const bool straightMinion = tmb::rules::online() && kind == 0x1f && word(rdram, vehicle + kKind) == 0x1e0u &&
                                        word(rdram, vehicle + kState) == 1u;
            SET_GPR_U32(&call, 4, weapons);
            SET_GPR_U32(&call, 5, static_cast<uint32_t>(kind));
            SET_GPR_U32(&call, 6, vehicle);
            SET_GPR_U32(&call, 7, straightMinion ? 0u : (targetCar >= 0 ? carAddress(targetCar) : 0u));
            SET_GPR_U32(&call, 8, 0u); // targetPoint: 0 (target is arg a3)
            const bool oldInFire = g_inFireWeaponCreate;
            g_inFireWeaponCreate = fromFireWeapon;
            callPrior(kWeaponsCreateWeapon, CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, &call, runtime);
            g_inFireWeaponCreate = oldInFire;
            setFlt(rdram, muzzle, oldMx);
            setFlt(rdram, muzzle + 4u, oldMy);
            setFlt(rdram, muzzle + 8u, oldMz);
            setWord(rdram, variantAddr, oldVariant);
            setWord(rdram, vehicle + kLauncherBackward, oldBackward);
            if (cs != 0u)
                setFlt(rdram, cs + kCsYaw, oldYaw);
            const int slot = findNewWeapon(weapons, before);
            if (slot < 0)
                return false;
            const uint32_t w = weaponSlotAddress(weapons, slot);
            noteSkillSalvoResetLocked(rdram, w);
            g_weaponTags.erase(w);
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
                if (!adjustShotOnlineLocked(rdram, w, e, fromFireWeapon))
                    return false;
                if (notify && !dispatchShotLocked(rdram, w, e))
                    return false;
            }
            if (setSpeed)
                setFlt(rdram, w + kWeaponMph, speed);
            if (tag > 0)
                setWeaponTagLocked(rdram, w, car, tag);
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
        bool adjustShotOnlineLocked(uint8_t *rdram, uint32_t w, Event &e, bool fromFireWeapon)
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
            if (e.kind == 0x11)
            {
                if (fromFireWeapon)
                {
                    // Remote fireWeapon: the owner already put the damage in level; never use our charge.
                    const uint32_t damage = static_cast<uint32_t>(std::max(0, e.level));
                    e.damage = static_cast<int32_t>(damage);
                    setWord(rdram, w + kWeaponDamage, damage);
                    return true;
                }
                const Owner owner = g_owner[e.car];
                if (kind == 0x20u && (owner == Owner::Mine || owner == Owner::MyBot))
                {
                    // Roadkill own car: one volley per FireSpecial call, damage from the barrel charge.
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
                    e.level = static_cast<int32_t>(damage);
                    e.damage = static_cast<int32_t>(damage);
                    setWord(rdram, w + kWeaponLevel, damage);
                    setWord(rdram, w + kWeaponDamage, damage);
                    ++s.shots;
                    return true;
                }
                // Other cars: TMBO carries the damage in the weapon level.
                const uint32_t damage = static_cast<uint32_t>(std::max(0, e.level > 0 ? e.level : e.damage));
                e.damage = static_cast<int32_t>(damage);
                setWord(rdram, w + kWeaponDamage, damage);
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
                if (fromFireWeapon)
                    return true;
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
                    s.timerApplied = false;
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
                if (duration > 0u && !s.timerApplied)
                {
                    s.timerApplied = true;
                    // Write the online duration once, and only if the game still has its retail start value.
                    // After this the game counts down and may end the special early (timer 1).
                    const uint32_t start = specialStartTimer(g_rdram, kind);
                    if (start != 0u && word(g_rdram, vehicle + kSpecialTimer) == start)
                        setWord(g_rdram, vehicle + kSpecialTimer, duration);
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
        void setCarOnFireOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void vehicleInitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void collisAxleSmashOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void shadowUpdateOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void weaponHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void ricoHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void dropMineHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void chargerHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void copHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void spectreHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void computeReflectionOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void blitzBlastLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, float bx, float by, float bz,
                              uint32_t ownerVehicle, uint32_t kind, int baseDamage, int directCar);

        // Crazy 8's first shock is 16 online instead of 5; Warthog's flame damage is by chance; Darkside's ram hit
        // sends a 15 damage blast around 87 that throws cars up (type 3); Axel's rings do 45 / 22.
        void dispatchHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            bool skipTankcarMiss = false;
            int causeKind = 0;
            uint32_t destructiblePtr = 0u;
            int destructibleObject = -1;
            uint32_t destructibleHealthBefore = 0u;
            if (tmb::rules::online())
            {
                const uint32_t interactives = getRegU32(ctx, 4);
                const uint32_t index = getRegU32(ctx, 8);
                if (interactives == kInteractivesAddress && index > 0u && index < 2048u &&
                    word(rdram, interactives + 0x2000u + index * 4u) == 8u && g_interactiveObject[index] >= 0)
                {
                    destructiblePtr = word(rdram, interactives + index * 4u);
                    destructibleObject = g_interactiveObject[index];
                    if (destructiblePtr != 0u)
                        destructibleHealthBefore = word(rdram, destructiblePtr + 4u);
                }
            }
            if (tmb::rules::online())
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                // REVIEW_7 part 1: the online SkillHD missile bonus uses our own counter per shooter: the hit that
                // finds it at exactly 10 on a non-frozen car gets 15 (kind 0x0D) or 5, then the count goes past 10.
                if (g_skillHdActive && g_skillHdWeapon != 0u && g_skillHdOwnerCar >= 0 &&
                    g_weaponHitWeapon == g_skillHdWeapon)
                {
                    const int targetCar = carByInteractiveId(rdram, getRegU32(ctx, 8));
                    if (targetCar >= 0 && targetCar < kCarLimit)
                    {
                        const uint32_t targetVehicle = carAddress(static_cast<uint32_t>(targetCar));
                        const bool frozen = targetVehicle != 0u && byte(rdram, targetVehicle + kFrozen) != 0u;
                        if (g_skillHdPreCount == 10u && !frozen)
                        {
                            const uint32_t kind = word(rdram, g_skillHdWeapon + kWeaponKindOffset);
                            SET_GPR_U32(ctx, 6, kind == 0x0du ? 15u : 5u);
                            g_skillHdBonusTarget = targetCar;
                        }
                        g_skillHits[g_skillHdOwnerCar] = g_skillHdPreCount + 1u;
                    }
                }
                const int attacker = carByOwnerId(rdram, g_game, getRegU32(ctx, 7));
                const int damage = static_cast<int>(static_cast<int32_t>(getRegU32(ctx, 6)));
                if (attacker >= 0 && attacker < kCarLimit && damage > 0)
                {
                    const uint32_t vehicle = carAddress(static_cast<uint32_t>(attacker));
                    const uint32_t kind = word(rdram, vehicle + kKind);
                    const bool active = word(rdram, vehicle + kSpecialActive) != 0u;
                    OnlineSpecial &s = g_special[attacker];
                    // A8: a Blitzkrieg carrier's ordinary weapons make a 200 blast instead of the direct car hit.
                    if (g_weaponHitDepth > 0 && g_weaponHitWeapon != 0u && isBlitzOrdinaryKind(g_weaponHitKind) &&
                        g_relic[attacker] == 11 && g_game != 0u)
                    {
                        const uint32_t hitPtr = getRegU32(ctx, 5);
                        const float bx = hitPtr != 0u ? flt(rdram, hitPtr) : flt(rdram, vehicle + kPosition);
                        const float by = hitPtr != 0u ? flt(rdram, hitPtr + 4u) : flt(rdram, vehicle + kPosition + 4u);
                        const float bz = hitPtr != 0u ? flt(rdram, hitPtr + 8u) : flt(rdram, vehicle + kPosition + 8u);
                        const int direct = carByInteractiveId(rdram, getRegU32(ctx, 8));
                        const int base = g_weaponHitKind == 0x1cu ? 6
                                          : static_cast<int>(word(rdram, g_weaponHitWeapon + kWeaponDamage));
                        blitzBlastLocked(rdram, ctx, runtime, bx, by, bz, g_weaponHitOwner != 0u ? g_weaponHitOwner : vehicle,
                                         g_weaponHitKind, base > 0 ? base : damage, direct);
                        g_blitzHandled = true;
                        if (direct >= 0)
                        {
                            ctx->pc = getRegU32(ctx, 31);
                            return;
                        }
                        // Not a car: the interactive still takes the ordinary direct hit.
                        callWhole(kDispatchHit, DispatchHit__12InteractivesP8_fvectoriii_0x142d98, rdram, ctx, runtime);
                        return;
                    }
                    if (g_axleReach && kind == 0x160u && (damage == 35 || damage == 17)) // Axel rings: 45 / computer 22
                    {
                        SET_GPR_U32(ctx, 6, damage == 35 ? 45u : 22u);
                    }
                    else if (g_crazy8Reach && active && kind == 0xa0u && damage >= 2 && damage <= 5) // shocks only
                    {
                        causeKind = 1;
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
                                SET_GPR_U32(ctx, 6, tmb::rules::tamed() ? 0u : 16u);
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
                    else if (g_darksideReach && active && kind == 0x1a0u && damage == 10)
                    {
                        // B1: every ram hit in the step is cause Ram; the blast itself runs once per step.
                        causeKind = 2;
                        if (s.blastStep != g_ruleStep) // second hit in the same step: cause Ram, no second blast
                        {
                        s.blastStep = g_ruleStep;
                        const uint32_t ownerId = getRegU32(ctx, 7);
                        const uint32_t hitHandle = getRegU32(ctx, 8);
                        uint32_t sp = (getRegU32(ctx, 29) - 0x180u) & ~0x0Fu;
                        const uint32_t vec = sp + 0x40u;
                        uint32_t centerCar = 0u;
                        const int centerIndex = carByInteractiveId(rdram, hitHandle);
                        if (centerIndex >= 0)
                            centerCar = carAddress(static_cast<uint32_t>(centerIndex));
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
                                const Cause savedCause = g_damageCause;
                                g_damageCause = Cause::Ram;
                                vehicleTakeHitOverride(rdram, &hit, runtime);
                                g_damageCause = savedCause;
                                if (byte(rdram, target + kDead) == 0u)
                                    jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                            }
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
            const Cause savedCause = g_damageCause;
            if (causeKind == 1)
                g_damageCause = Cause::Shock;
            else if (causeKind == 2)
                g_damageCause = Cause::Ram;
            callWhole(kDispatchHit, DispatchHit__12InteractivesP8_fvectoriii_0x142d98, rdram, ctx, runtime);
            g_damageCause = savedCause;
            if (destructibleObject >= 0 && destructiblePtr != 0u && destructibleHealthBefore > 0u &&
                word(rdram, destructiblePtr + 4u) == 0u && !g_suppressObjectCallback)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                if (!g_brokenObject[destructibleObject])
                {
                    g_brokenObject[destructibleObject] = 1u;
                    if (g_objectCallback)
                        g_objectCallback(destructibleObject);
                }
            }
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
            if (!g_fakeAimChecked)
            {
                g_fakeAimChecked = true;
                bool nonzero = false;
                for (uint32_t off = 0; off < 0x40u; off += 4u)
                    if (word(rdram, fakeCs + off) != 0u)
                        nonzero = true;
                if (nonzero)
                    std::fprintf(stderr, "[tmb:net] warning: Minion fake aim memory at game+0x1b3f00 was not 0 before first use\n");
            }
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
            callWhole(kFireSpecial, FireSpecial__8LauncherP7Vehicle_0x149718, rdram, ctx, runtime);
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
                    callPrior(kSetCarOnFire, SetCarOnFire__7Vehicle_0x1b0560, rdram, &fire, runtime);
                }
            }
        }

        // Retail's tankcar damage check is mathfRand(0, 3); force that one call open so the 1-in-2 check is ours.
        // The first mathfRand(0, 3) in the tankcar branch (return site 0x14f350) is the flame effect roll and stays.
        void mathfRandOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            callWhole(kMathfRand, mathfRand__Fii_0x1dc248, rdram, ctx, runtime);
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
            bool tankcar = false, crazy8 = false, darkside = false;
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
                    if (kind == 0xa0u && active)
                        crazy8 = true;
                    if (kind == 0x1a0u && active)
                        darkside = true;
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
            }
            // A6: source-scoped flags for Crazy 8 shocks and Darkside's ram/explosion.
            if (crazy8)
                g_crazy8Reach = true;
            if (darkside)
                g_darksideReach = true;
            if (tankcar)
                g_tankcarReach = true;
            callWhole(kUpdateSpecial, UpdateSpecial__8LauncherP7Vehicle_0x14dae0, rdram, ctx, runtime);
            g_crazy8Reach = false;
            g_darksideReach = false;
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
                    if (!tmb::rules::tamed()) // TAMED: Warthog's special fires no fireballs
                    {
                        const uint32_t muzzle = vehicle + kMuzzle;
                        const float x = flt(rdram, muzzle);
                        const float y = flt(rdram, muzzle + 4u);
                        const float z = flt(rdram, muzzle + 8u);
                        spawnWeaponLocked(rdram, ctx, runtime, car, 0x1f, targetCar, x, y, z);
                    }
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
                            int remaining = 0;
                            for (int i = 0; i < kCarLimit; ++i)
                            {
                                const uint32_t target = carAddress(i);
                                if (target != 0u && target != selfArg && word(rdram, target + kState) != 0u)
                                    ++remaining;
                            }
                            // A5: only widen to 180 when at least one car is left; otherwise keep the original cone
                            // so the original does not pick interactive points behind the car.
                            ctx->f[12] = remaining > 0 ? 180.0f : originalCone;
                        }
                        else
                            ctx->f[12] = originalCone;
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
            callWhole(kGetLockOn, GetLockOn__8LauncherP7VehiclePP7VehiclePP8_fvectorf_0x14ba40, rdram, ctx, runtime);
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
            callWhole(kGetClosestCar, GetClosestCar__8LauncherP8_fvectorP7Vehicle_0x14bea0, rdram, ctx, runtime);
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
                    callPrior(kMathfMulTransVec, mathfMulTransVec__FPA3_A3_fP8_fvectorT1_0x1da298, rdram, ctx, runtime);
                    SET_GPR_U32(ctx, 5, src);
                    return;
                }
            }
            callPrior(kMathfMulTransVec, mathfMulTransVec__FPA3_A3_fP8_fvectorT1_0x1da298, rdram, ctx, runtime);
        }

        // Warthog's 250 range check: scale the result so actual 350 compares as retail 250.
        void mathfManhatDist2DOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            callPrior(kMathfManhatDist2D, mathfManhatDist2D__FP8_fvectorT0_0x1dbbf0, rdram, ctx, runtime);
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
            callWhole(kHdHatTest, hdHatTest__FP8_fvectorT0P14ColorUnionType_0x1cec90, rdram, ctx, runtime);
            if (g_rockSlopeAdjust && normal != 0u)
                setFlt(rdram, normal + 8u, flt(rdram, normal + 8u) * kRockSlopeScale);
        }

        void hdPntSphereTestOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t result = getRegU32(ctx, 6);
            callWhole(kHdPntSphereTest, hdPntSphereTest__FP8_fvectorT0P9_hdResultUi_0x1c4e70, rdram, ctx, runtime);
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
            const uint32_t createKind = getRegU32(ctx, 5);
            const uint32_t createOwner = getRegU32(ctx, 6);
            // D6: remote cars may fire their buttons only for machine guns; everything else comes from fireWeapon.
            if (tmb::rules::online() && !g_inFireWeaponCreate && g_game != 0u && createOwner != 0u)
            {
                const int ownerSlot = carIndex(rdram, g_game, createOwner);
                if (ownerSlot >= 0 && (g_remote[ownerSlot] || g_owner[ownerSlot] == Owner::HostBot) &&
                    createKind != 0x00u && createKind != 0x09u)
                {
                    SET_GPR_U32(ctx, 2, 0u);
                    ctx->pc = getRegU32(ctx, 31); // A1: return to the caller, not back into CreateWeapon
                    return;
                }
            }
            // Mr. Grimm's scythe (kind 0x1a): TMBO looks for a target in 13 degrees before creating it.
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
            // Minion's fireballs fly straight when a player drives him (kind 0x1E0, state 1): start them without a
            // target (a3) or target point (t0).
            if (tmb::rules::online() && g_game != 0u && createKind == 0x1fu && createOwner != 0u &&
                word(rdram, createOwner + kKind) == 0x1e0u && word(rdram, createOwner + kState) == 1u)
            {
                SET_GPR_U32(ctx, 7, 0u);
                SET_GPR_U32(ctx, 8, 0u);
            }
            bool before[kWeaponCount] = {};
            if (weapons != 0u)
                for (int i = 0; i < static_cast<int>(kWeaponCount); ++i)
                    before[i] = word(rdram, weaponSlotAddress(weapons, i)) != 0u;
            callWhole(kWeaponsCreateWeapon, CreateWeapon__7WeaponsiP7VehicleT2P8_fvector_0x1b72f0, rdram, ctx, runtime);
            const int slot = findNewWeapon(weapons, before);
            if (slot < 0)
            {
                SET_GPR_U32(ctx, 2, 0u);
                return;
            }
            if (slot < static_cast<int>(kWeaponCount))
                g_halLanded[slot] = 0;
            const uint32_t w = weaponSlotAddress(weapons, slot);
            noteSkillSalvoResetLocked(rdram, w);
            g_weaponTags.erase(w);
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
            if (tmb::rules::online() && !adjustShotOnlineLocked(rdram, w, e, false))
            {
                SET_GPR_U32(ctx, 2, 0u);
                return;
            }
            if (g_shotCallback)
            {
                // Snapshot the event after online balance, before the callback; only fields the callback changes
                // are written back, and only online. Offline callbacks see the event but change nothing.
                const int32_t beforeLevel = e.level, beforeMode = e.mode, beforeDamage = e.damage;
                const float beforeX = e.x, beforeY = e.y, beforeZ = e.z, beforeAngle = e.angle, beforeSpeed = e.speed;
                const int32_t slotCar = e.car, slotOther = e.other;
                e.car = slotCar >= 0 ? entryForSlot(slotCar) : -1;
                e.other = slotOther >= 0 ? entryForSlot(slotOther) : -1;
                const bool keep = g_shotCallback(e);
                e.car = slotCar;
                e.other = slotOther;
                if (tmb::rules::online() && !keep)
                {
                    if (model != 0u)
                        setByte(rdram, model + 0xcu, 0u); // hide its model
                    setWord(rdram, w, 0u); // free the pool slot
                    g_weaponTags.erase(w);
                    SET_GPR_U32(ctx, 2, 0u);
                    return;
                }
                if (e.tag > 0)
                    setWeaponTagLocked(rdram, w, e.car, e.tag);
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
            float exactDamage = 0.0f;
            bool frozenHit = false;
            uint32_t frozenOldHits = 0u, frozenApplied = 0u;
            float incoming = g_nextDamageOverride;
            g_nextDamageOverride = -1.0f;
            bool reflectedBacklash = false;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            victim = getRegU32(ctx, 4);
            if (incoming < 0.0f)
                incoming = static_cast<float>(static_cast<int32_t>(getRegU32(ctx, 6)));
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
                    float damage = incoming;
                    if (g_hurtActive)
                    {
                        damage = std::max(0.0f, damage);
                        exactDamage = damage;
                        float &rest = g_damageRest[victimIndex];
                        rest += exactDamage;
                        const float wholeFloat = std::floor(rest);
                        rest -= wholeFloat;
                        if (rest < 0.0f)
                            rest = 0.0f;
                        SET_GPR_U32(ctx, 6, static_cast<uint32_t>(static_cast<int>(wholeFloat)));
                    }
                    else
                    {
                    if (tmb::rules::online())
                    {
                        // Blitzkrieg big blasts: 200 radius with the same falling damage as ordinary weapons.
                        if (g_blitzBlastActive && attackerIndex >= 0 && attackerIndex < kCarLimit &&
                            g_relic[attackerIndex] == 11 && byte(rdram, victim + kDead) == 0u)
                        {
                            const float dist = manhattanDistPoint(rdram, victim + kPosition, g_blitzBlastX,
                                                                  g_blitzBlastY, g_blitzBlastZ);
                            if (dist > 50.0f && dist < 200.0f && damage >= 4.0f)
                                damage = static_cast<float>(static_cast<int>(damage *
                                    (1.3333334f - dist * 0.006666667f)));
                        }
                        const uint32_t kind = word(rdram, victim + kKind);
                        if (word(rdram, victim + kSpecialActive) != 0u)
                        {
                            if (kind == 0x160u && !tmb::rules::tamed())
                                damage *= 0.25f; // Axel's special (TAMED: full damage)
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
                        const bool keep = g_damageCallback(entryForSlot(victimIndex),
                                                             attackerIndex >= 0 ? entryForSlot(attackerIndex) : -1, damage);
                        if (!keep)
                            damage = 0.0f;
                    }
                    damage = std::max(0.0f, damage);
                    exactDamage = damage;
                    // A3: Backlash is decided before the original, using the requested damage. Retail's shield
                    // will zero the hit on this car; the full damage goes through the shooter's normal hit path.
                    if (tmb::rules::online() && g_backlashDepth == 0 && g_relic[victimIndex] == 3 &&
                        attackerIndex >= 0 && attackerIndex < kCarLimit && attackerIndex != victimIndex &&
                        byte(rdram, victim + kShieldUp) != 0u && exactDamage > 0.0f)
                    {
                        const uint32_t shooter = carAddress(static_cast<uint32_t>(attackerIndex));
                        if (shooter != 0u)
                        {
                            const uint32_t victimOwnerId = word(rdram, victim + kOwnerId);
                            const Owner victimOwner = g_owner[victimIndex];
                            if (g_relicCallback)
                            {
                                RelicEffect re;
                                re.relic = 3;
                                re.from = entryForSlot(victimIndex);
                                re.to = entryForSlot(attackerIndex);
                                re.amount = exactDamage;
                                g_relicCallback(re);
                            }
                            else if (victimOwner == Owner::Mine || victimOwner == Owner::MyBot)
                            {
                                ++g_backlashDepth;
                                g_nextDamageOverride = exactDamage;
                                R5900Context back = *ctx;
                                SET_GPR_U32(&back, 4, shooter);
                                SET_GPR_U32(&back, 6, 1u);
                                SET_GPR_U32(&back, 7, victimOwnerId);
                                vehicleTakeHitOverride(rdram, &back, runtime);
                                g_nextDamageOverride = -1.0f;
                                --g_backlashDepth;
                                if (byte(rdram, shooter + kDead) == 0u)
                                {
                                    R5900Context fire = *ctx;
                                    SET_GPR_U32(&fire, 4, shooter);
                                    SET_GPR_U32(&fire, 5, victim);
                                    setCarOnFireOverride(rdram, &fire, runtime);
                                    if (byte(rdram, shooter + kDead) == 0u)
                                        jumpVehicleLocked(rdram, ctx, runtime, shooter, 3u);
                                }
                            }
                            else
                            {
                                Event rel;
                                rel.type = EventType::RelicEffect;
                                rel.kind = 3;
                                rel.car = victimIndex;
                                rel.other = attackerIndex;
                                rel.value = exactDamage;
                                rel.x = x; rel.y = y; rel.z = z;
                                emitLocked(rel);
                            }
                            reflectedBacklash = true;
                        }
                    }
                    // A2: keep the fraction for this victim; the game takes a whole number.
                    float &rest = g_damageRest[victimIndex];
                    rest += exactDamage;
                    const float wholeFloat = std::floor(rest);
                    rest -= wholeFloat;
                    if (rest < 0.0f)
                        rest = 0.0f;
                    const int whole = static_cast<int>(wholeFloat);
                    SET_GPR_U32(ctx, 6, static_cast<uint32_t>(whole));
                    }
                }
            }
            // REVIEW_7 part 1: a frozen car takes full damage online. Retail's vehicleTakeHit counts the damage in
            // +0x450, limits or stops the damage past 10 and sets +0x44c = 240; TMBO counts and sets +0x44c = 240,
            // but leaves the damage alone. Call the original with the frozen byte clear (full damage, with its own AI
            // halving, Minion shields and tanker handling), put the frozen byte back, and count the damage the
            // original counted at its frozen branch (after shield and AI-vs-AI rules, before its AI clamp).
            if (tmb::rules::online() && victimIndex >= 0 && victim != 0u && byte(rdram, victim + kFrozen) != 0u &&
                word(rdram, victim + kState) != 0u)
            {
                frozenHit = true;
                frozenOldHits = word(rdram, victim + kFrozenHits);
                uint32_t applied = static_cast<uint32_t>(std::max(0, static_cast<int32_t>(getRegU32(ctx, 6))));
                if (byte(rdram, victim + kShieldUp) == 1u)
                    applied = 0u;
                else if (attackerIndex >= 0 && attackerIndex < kCarLimit && g_game != 0u)
                {
                    const uint32_t attackerVehicle = carAddress(static_cast<uint32_t>(attackerIndex));
                    if (attackerVehicle != 0u && word(rdram, attackerVehicle + kState) == 2u &&
                        word(rdram, victim + kState) == 2u)
                    {
                        const uint32_t ai = word(rdram, victim + kAiPointer);
                        if ((ai != 0u && word(rdram, ai + kAiFacedByTarget) == 0u) ||
                            word(rdram, g_game + kHitInfoByWeapon) == 0u)
                            applied = 0u; // AI-vs-AI rule: no damage
                        else
                            applied = (applied + (applied >> 31)) >> 1; // AI-vs-AI rule: half damage
                    }
                }
                frozenApplied = applied;
                setByte(rdram, victim + kFrozen, 0u);
            }
            callWhole(kVehicleTakeHit, vehicleTakeHit__7VehicleP8_fvectorii_0x1ad208, rdram, ctx, runtime);
            if (frozenHit)
            {
                setByte(rdram, victim + kFrozen, 1u);
                bool counted = true;
                if (g_game != 0u)
                {
                    const uint32_t kind = word(rdram, victim + kKind);
                    const uint32_t level = word(rdram, g_game + kGameLevel);
                    if (kind == 0x220u && level == 0x14u && getRegU32(ctx, 7) == 0u &&
                        byte(rdram, victim + kDead) == 0u)
                        counted = false; // tankerHit early exit: no frozen count, no damage
                    else if (kind == 0x1e0u && word(rdram, victim + kState) == 2u && level == 0xeu &&
                             (static_cast<int32_t>(word(rdram, victim + kMinionShield)) > 0 ||
                              static_cast<int32_t>(word(rdram, victim + kMinionShield + 4u)) > 0 ||
                              static_cast<int32_t>(word(rdram, victim + kMinionShield + 8u)) > 0 ||
                              static_cast<int32_t>(word(rdram, victim + kMinionShield + 12u)) > 0))
                        counted = false; // MinionTakeHit stopped the hit (a shield still has strength)
                }
                if (counted)
                {
                    const uint32_t newHits = frozenOldHits + frozenApplied;
                    setWord(rdram, victim + kFrozenHits, newHits);
                    if (newHits >= 11u)
                        setWord(rdram, victim + kFreezeFrame, 240u);
                }
            }
            if (victimIndex >= 0)
            {
                const float after = flt(rdram, victim + kHealth);
                if (after < before)
                {
                    const float dealt = before - after;
                    if (tmb::rules::online() && !g_hurtActive)
                    {
                        if (attackerIndex >= 0 && attackerIndex < kCarLimit && attackerIndex != victimIndex)
                        {
                            const int aRelic = g_relic[attackerIndex];
                            if (aRelic == 8) // Parasite: 70% of damage given comes back as health
                            {
                                const float amount = 0.7f * exactDamage;
                                if (g_relicCallback)
                                {
                                    RelicEffect re;
                                    re.relic = 8;
                                    re.from = entryForSlot(attackerIndex);
                                    re.to = entryForSlot(victimIndex);
                                    re.amount = amount;
                                    g_relicCallback(re);
                                }
                                // D5: only our own car applies it at once; otherwise report it.
                                else if (g_owner[attackerIndex] == Owner::Mine || g_owner[attackerIndex] == Owner::MyBot)
                                {
                                    const uint32_t av = carAddress(attackerIndex);
                                    if (av != 0u && byte(rdram, av + kDead) == 0u)
                                    {
                                        const float mh = flt(rdram, av + kMaxHealth);
                                        const float ah = flt(rdram, av + kHealth);
                                        if (ah > 0.0f && ah < mh)
                                            setFlt(rdram, av + kHealth, std::min(mh, ah + amount));
                                    }
                                }
                                else
                                {
                                    Event rel;
                                    rel.type = EventType::RelicEffect;
                                    rel.kind = 8;
                                    rel.car = attackerIndex;
                                    rel.other = victimIndex;
                                    rel.value = amount;
                                    rel.x = x; rel.y = y; rel.z = z;
                                    emitLocked(rel);
                                }
                            }
                            if (aRelic == 4 && g_relic[victimIndex] >= 0) // Relic Buster knocks the relic off
                            {
                                if (g_relicCallback)
                                {
                                    RelicEffect re;
                                    re.relic = 4;
                                    re.from = entryForSlot(attackerIndex);
                                    re.to = entryForSlot(victimIndex);
                                    re.amount = 0.0f;
                                    g_relicCallback(re);
                                }
                                else if (g_owner[attackerIndex] == Owner::Mine || g_owner[attackerIndex] == Owner::MyBot)
                                    applyRelicLocked(victimIndex, -1);
                                else
                                {
                                    Event rel;
                                    rel.type = EventType::RelicEffect;
                                    rel.kind = 4;
                                    rel.car = attackerIndex;
                                    rel.other = victimIndex;
                                    rel.value = static_cast<float>(g_relic[victimIndex]);
                                    rel.x = x; rel.y = y; rel.z = z;
                                    emitLocked(rel);
                                }
                            }
                            if (aRelic == 11 && byte(rdram, victim + kDead) == 0u && g_relic[victimIndex] != 1)
                            {
                                R5900Context fire = *ctx;
                                SET_GPR_U32(&fire, 4, victim);
                                setCarOnFireOverride(rdram, &fire, runtime);
                            }
                        }
                    }
                    Event e;
                    e.type = EventType::Damage;
                    e.car = victimIndex;
                    e.other = attackerIndex;
                    e.value = exactDamage;
                    e.x = x;
                    e.y = y;
                    e.z = z;
                    emitLocked(e);
                }
            }
            (void)reflectedBacklash;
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
                else if (g_deathCallback && !g_deathCallback(entryForSlot(car)))
                {
                    if (flt(rdram, vehicle + kHealth) <= 0.0f)
                        setFlt(rdram, vehicle + kHealth, 1.0f);
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            callWhole(kVehicleBlowUp, vehicleBlowUpCar__7Vehicle_0x1ae2f0, rdram, ctx, runtime);
            if (car >= 0)
            {
                if (g_relic[car] >= 0)
                    applyRelicLocked(car, -1);
                resetSkillHitsLocked(car);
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
        void pickupToldLocked(int car, int kind, bool given);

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
                if (g_pickupCallback && !g_pickupCallback(entryForSlot(car), pickup, kind))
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
                    pickupToldLocked(car, 17, true);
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
            callWhole(kPickupsTakeHit, TakeHit__7PickupsP7VehicleP3_csb_0x155c10, rdram, ctx, runtime);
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
            callPrior(kUpdatePickups, UpdatePickups__7Pickups_0x155318, rdram, ctx, runtime);
        }

        // Online respawns are placed by the host with placeCar(); the game's own placement is off after the match starts.
        void gameGetStartPointOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online() && g_matchStarted.load())
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            callPrior(kGameGetStartPoint, gameGetStartPoint__7TheGameP7Vehiclei_0x133ed8, rdram, ctx, runtime);
        }

        void fodderRespawnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (tmb::rules::online())
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            callPrior(kFodderRespawn, fodderRespawn__7Vehicle_0x12b418, rdram, ctx, runtime);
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

        // What Pickups::TakeHit does besides the giving: the sound, and the line on our own player's picture.
        void pickupToldLocked(int car, int kind, bool given)
        {
            if (car < 0 || car >= kCarLimit || g_rdram == nullptr || g_game == 0u)
                return;
            const uint32_t as = kind == 17 ? 8u : static_cast<uint32_t>(kind);
            if (as >= 10u)
                return;
            if (g_owner[car] == Owner::Mine)
                addMessageLocked(g_rdram, given ? 0xabu + as : 0xa6u, 1);
            if (!given)
                return;
            Pending p;
            p.type = Pending::Type::PickupSound;
            p.car = car;
            p.kind = static_cast<int32_t>(as);
            g_pending.push_back(p);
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
                    // A dead car's camera moves away from it a step each frame (Camera::UpdateDeathPullBack), and a fall sets its
                    // view to 6, circling above. Retail's match is over then, so nothing takes either back: the view he had.
                    invokeAt(rdram, runtime, base, sp, SetCameraPOV__6Camerai10_cameraPOV_0x113180, g_game + kCamera, view, g_viewBeforeDeath);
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
            const uint32_t kindValue = word(rdram, vehicle + kKind);
            const uint32_t animKind = kindValue + 0xeu;
            const uint32_t carId = word(rdram, vehicle + kCarId);
            const uint32_t fsw = word(rdram, vehicle + kFreezeSwitch);
            const uint32_t fsw2 = word(rdram, vehicle + kFreezeSwitch2);
            const bool sweetToothArmed = kindValue == 0xc0u && word(rdram, vehicle + kSweetToothArmed) != 0u;
            if (fsw != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, fsw,
                         sweetToothArmed ? 2u : 1u);
            if (fsw2 != 0u)
                invokeAt(rdram, runtime, base, sp, hierSetSwitch__FP11_hierswitchi_0x1d4ff8, fsw2, 1u);
            invokeAt(rdram, runtime, base, sp, animationGetHandle__FP11_animHandleUiUiUi_0x1bdc20, handle, animKind,
                     carId, 0u);
            invokeAt(rdram, runtime, base, sp, animationStart__FR11_animHandleb_0x1bde30, handle, 1u);
            if (fsw2 != 0u)
            {
                invokeAt(rdram, runtime, base, sp, animationGetHandle__FP11_animHandleUiUiUi_0x1bdc20, handle, animKind,
                         carId, 1u);
                invokeAt(rdram, runtime, base, sp, animationStart__FR11_animHandleb_0x1bde30, handle, 1u);
            }
            if (word(rdram, vehicle + kSpecialActive) != 0u)
            {
                if (kindValue != 0x100u) // Junkyard Dog's special does not end
                    setWord(rdram, vehicle + kSpecialTimer, 1u);
                if (kindValue == 0x120u)
                    invokeAt(rdram, runtime, base, sp, animationTransitionIntoAtPercent__FR11_animHandleff_0x1bd8a0,
                             vehicle + kFreezeTransitionAnim, 0u, 0u, 0u, 0u, 0u, 0.9f, 0.1f);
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
                if (g_hold)
                {
                    // A8: no weapons, no specials, no jump and no health change while the match holds; placeCar,
                    // pickup kinds, breakObject and the state switches still go through.
                    switch (p.type)
                    {
                    case Pending::Type::Fire:
                    case Pending::Type::SpecialOn:
                    case Pending::Type::Jump:
                    case Pending::Type::Hurt:
                    case Pending::Type::Detonate:
                        continue;
                    default:
                        break;
                    }
                }
                switch (p.type)
                {
                case Pending::Type::Fire:
                {
                    createWeaponLocked(rdram, ctx, runtime, p.car, p.weapon, p.level, p.target, p.mode, p.x, p.y, p.z,
                                       p.angle, p.speed, true, false, true, p.tag);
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
                    // The end of every death sequence sets the car's state to 0 (not in the game any more). A car that comes
                    // back gets the state of its owner again, and a computer car also its records and its place in the list
                    // of computer cars; then it begins as at the start of the level (aiInit: vehicleInit, its driver, its aim).
                    const bool bot = g_owner[p.car] == Owner::MyBot || g_owner[p.car] == Owner::HostBot;
                    if (bot)
                        applyRoleLocked(rdram, g_game, p.car, g_owner[p.car], true);
                    else if (word(rdram, vehicle + kState) == 0u)
                        setWord(rdram, vehicle + kState, 1u);
                    if (bot && word(rdram, vehicle + kAiPointer) != 0u && word(rdram, vehicle + kDriver) != 0u)
                    {
                        const float most = flt(rdram, vehicle + kMaxHealth);
                        init.cycleLimit = ~0ull, init.leaving = 0; // whole: what follows needs it done
                        tmb::original(aiInit__7Vehicle_0x1000c0, rdram, &init, runtime);
                        setFlt(rdram, vehicle + kMaxHealth, most); // aiInit raises it by the difficulty, each time
                        setFlt(rdram, vehicle + kHealth, most);
                    }
                    else
                        callPrior(kVehicleInit, vehicleInit__7Vehicle_0x1a3ef8, rdram, &init, runtime);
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
                case Pending::Type::PickupSound:
                {
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 29, (getRegU32(ctx, 29) - 0x60u) & ~0x0Fu);
                    SET_GPR_U32(&call, 4, carAddress(p.car));
                    SET_GPR_U32(&call, 5, static_cast<uint32_t>(p.kind));
                    if (carAddress(p.car) != 0u)
                        tmb::original(soundPlayPickupSound__FP7Vehiclei_0x186920, rdram, &call, runtime);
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
                case Pending::Type::SpecialOn:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                    {
                        const uint32_t kind = word(rdram, vehicle + kKind);
                        uint32_t start = specialStartTimer(rdram, kind);
                        if (start == 0u)
                            start = 90u;
                        g_special[p.car] = OnlineSpecial{};
                        setWord(rdram, vehicle + kSpecialActive, 1u);
                        setWord(rdram, vehicle + kSpecialTimer, start);
                        setWord(rdram, vehicle + kSpecialPhase, 0u);
                        setWord(rdram, vehicle + kSpecialAimCs, 0u);
                        setWord(rdram, vehicle + kSpecialFx, 0xffffffffu);
                        if (kind == 0xc0u)
                            setWord(rdram, vehicle + kSweetToothArmed, 0u);
                    }
                    break;
                }
                case Pending::Type::SpecialOff:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u && word(rdram, vehicle + kSpecialActive) != 0u)
                    {
                        // The game ends a special by seeing timer 1; do not let the online rules write it again.
                        g_special[p.car].timerApplied = true;
                        setWord(rdram, vehicle + kSpecialTimer, 1u);
                    }
                    break;
                }
                case Pending::Type::Hurt:
                {
                    const uint32_t vehicle = carAddress(p.car);
                    if (vehicle != 0u)
                    {
                        const uint32_t sp = (getRegU32(ctx, 29) - 0x180u) & ~0x0Fu;
                        const uint32_t vec = sp + 0x40u;
                        setFlt(rdram, vec, flt(rdram, vehicle + kPosition));
                        setFlt(rdram, vec + 4u, flt(rdram, vehicle + kPosition + 4u));
                        setFlt(rdram, vec + 8u, flt(rdram, vehicle + kPosition + 8u));
                        uint32_t ownerId = 0u;
                        if (p.by >= 0 && p.by < kCarLimit)
                            ownerId = word(rdram, carAddress(p.by) + kOwnerId);
                        R5900Context hit = *ctx;
                        SET_GPR_U32(&hit, 29, sp);
                        SET_GPR_U32(&hit, 4, vehicle);
                        SET_GPR_U32(&hit, 5, vec);
                        SET_GPR_U32(&hit, 6, 1u);
                        SET_GPR_U32(&hit, 7, ownerId);
                        g_nextDamageOverride = p.damage;
                        g_hurtActive = true;
                        vehicleTakeHitOverride(rdram, &hit, runtime);
                        g_hurtActive = false;
                        g_nextDamageOverride = -1.0f;
                    }
                    break;
                }
                case Pending::Type::BreakObject:
                {
                    if (p.object >= 0 && p.object < g_objectCount && g_objectInteractive[p.object] >= 0)
                    {
                        const uint32_t index = static_cast<uint32_t>(g_objectInteractive[p.object]);
                        const uint32_t destructible = word(rdram, kInteractivesAddress + index * 4u);
                        if (destructible != 0u && word(rdram, destructible + 4u) != 0u)
                        {
                            g_brokenObject[p.object] = 1u;
                            const uint32_t sp = (getRegU32(ctx, 29) - 0x180u) & ~0x0Fu;
                            const uint32_t vec = sp + 0x40u;
                            const uint32_t pos = destructible + 0x20u;
                            setFlt(rdram, vec, flt(rdram, pos));
                            setFlt(rdram, vec + 4u, flt(rdram, pos + 4u));
                            setFlt(rdram, vec + 8u, flt(rdram, pos + 8u));
                            R5900Context hit = *ctx;
                            SET_GPR_U32(&hit, 29, sp);
                            SET_GPR_U32(&hit, 4, kInteractivesAddress);
                            SET_GPR_U32(&hit, 5, vec);
                            SET_GPR_U32(&hit, 6, 100000u);
                            SET_GPR_U32(&hit, 7, 0u);
                            SET_GPR_U32(&hit, 8, index);
                            g_suppressObjectCallback = true;
                            dispatchHitOverride(rdram, &hit, runtime);
                            g_suppressObjectCallback = false;
                        }
                    }
                    break;
                }
                case Pending::Type::Detonate:
                {
                    if (p.address != 0u && word(rdram, p.address) != 0u)
                    {
                        const uint32_t sp = (getRegU32(ctx, 29) - 0x200u) & ~0x0Fu;
                        invokeAt(rdram, runtime, ctx, sp, DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68,
                                 g_game + kWeaponsBase, p.address, 0u, 0u, 0u, 0u, 100.0f);
                    }
                    break;
                }
                }
            }
        }

        constexpr uint32_t kOverlayFont = 1u; // the HUD messages' font (Hud::UpdateMessage normal paths)
        constexpr uint32_t kOverlayFontInfo = 0x00504540u; // fontInfo records, 32 bytes each
        constexpr uint32_t kOverlayFontSetColor = 0x001c4258u, kOverlayFontSetColorGifTag = 0x001c4118u,
                           kOverlayFontSetSizes = 0x001c4700u, kOverlayFontSetCursor = 0x001c47b8u,
                           kOverlayFontPrint = 0x001c47d8u;
        constexpr uint32_t kOverlayGpCurView = 0xffffcdd8u; // gp - 0x3228
        constexpr uint32_t kOverlayViews = 0x004dfcd0u;
        constexpr size_t kOverlayMaxTexts = 128u, kOverlayMaxChars = 80u;
        constexpr int32_t kOverlayGpFontOffsets[] = {-0x3034, -0x3630, -0x303c, -0x3038, -0x3030, -0x302c};

        // Same font characters as the pages: space, 0x21..0x60 and a-z; everything else is dropped.
        std::string overlayFontChars(const std::string &raw)
        {
            std::string out;
            out.reserve(raw.size());
            for (const char ch : raw)
            {
                const unsigned char c = static_cast<unsigned char>(ch);
                if (c == 0x20u || (c >= 0x21u && c <= 0x60u) || (c >= 0x61u && c <= 0x7Au))
                    out.push_back(ch);
            }
            return out;
        }
        // HUD message size: font 1 default, size 12 and spacing 1: char width 12 * 64 / 5 = 153, height 12 * 8 = 96,
        // advance 153 + 16 = 169 sub-pixels. Other sizes scale these.
        int32_t overlayFontWidth(float k) { return static_cast<int32_t>(153.0f * k + 0.5f); }
        int32_t overlayFontHeight(float k) { return static_cast<int32_t>(96.0f * k + 0.5f); }
        int32_t overlayFontSpacing(float k) { return static_cast<int32_t>(16.0f * k + 0.5f); }
        uint16_t overlayHalf(const uint8_t *rdram, uint32_t address)
        {
            uint16_t value;
            std::memcpy(&value, rdram + (address & 0x1FFFFFFu), 2);
            return value;
        }
        struct OverlayGuest
        {
            uint8_t *rdram;
            PS2Runtime *rt;
            R5900Context copy;
            uint32_t text = 0u;
            OverlayGuest(uint8_t *memory, const R5900Context *ctx, PS2Runtime *runtime)
                : rdram(memory), rt(runtime), copy(*ctx)
            {
                const uint32_t sp = getRegU32(ctx, 29);
                const uint32_t frame = sp >= 0x400u ? ((sp - 0x200u) & ~0x0Fu) : 0x001ff000u;
                SET_GPR_U32(&copy, 29, frame);
                text = (frame + 0x20u) & 0x1FFFFFFu;
            }
            void call(void (*fn)(uint8_t *, R5900Context *, Runtime *), uint32_t address,
                      std::initializer_list<uint32_t> args)
            {
                static constexpr int kArgs[] = {4, 5, 6, 7, 8};
                int i = 0;
                for (const uint32_t a : args)
                    SET_GPR_U32(&copy, kArgs[i++], a);
                copy.pc = address;
                tmb::original(fn, rdram, &copy, rt);
            }
            uint32_t string(const std::string &s)
            {
                const size_t n = s.size() < 255u ? s.size() : 255u;
                std::memcpy(tmb::blocks::guestAt(rdram, text, static_cast<uint32_t>(n)), s.data(), n);
                *tmb::blocks::guestAt(rdram, text + n, 1) = 0;
                return text;
            }
            void color(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
            {
                call(&fontSetColor__Fiiii_0x1c4258, kOverlayFontSetColor, {kOverlayFont, r, g, b});
                // fontSetColor fixes alpha to 0x80; put the requested alpha into the record and rebuild its GIF colour.
                *tmb::blocks::guestAt(rdram, kOverlayFontInfo + kOverlayFont * 0x20u + 0x1bu, 1) = static_cast<uint8_t>(a);
                call(&fontSetColorGifTag__Fi_0x1c4118, kOverlayFontSetColorGifTag, {kOverlayFont});
            }
            void sizes(float k)
            {
                const uint32_t width = static_cast<uint32_t>(overlayFontWidth(k));
                const uint32_t height = static_cast<uint32_t>(overlayFontHeight(k));
                const uint32_t spacing = static_cast<uint32_t>(overlayFontSpacing(k));
                call(&fontSetCharSizesInSubPixels__Fiiiii_0x1c4700, kOverlayFontSetSizes,
                     {kOverlayFont, width, height, spacing, spacing});
            }
            void printAt(int32_t x, int32_t y, const std::string &s)
            {
                call(&fontSetCursorAtSubPixel__Fiii_0x1c47b8, kOverlayFontSetCursor,
                     {kOverlayFont, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
                call(&fontSpritePrint__FiPc_0x1c47d8, kOverlayFontPrint, {kOverlayFont, string(s)});
            }
        };
    }

    namespace
    {
        void setShutters(uint8_t *rdram, uint32_t shell, bool keep);
    }

    bool startMatch(const MatchCar cars[8], int mine, const char *map, const char *mode)
    {
        if (cars == nullptr || mine < -1 || mine >= kCarLimit)
            return false;
        int used = 0;
        for (int i = 0; i < kCarLimit; ++i)
        {
            if (!cars[i].used)
                continue;
            if (cars[i].kind == 0u)
                return false;
            ++used;
        }
        if (used == 0)
            return false;
        if (mine >= 0 && !cars[mine].used)
            return false;
        const std::string mapName = map != nullptr ? map : "";
        if (!mapName.empty() && mapLevelIndex(mapName) < 0)
            return false;
        const int modeIndex = matchModeIndex(mode != nullptr ? mode : "");
        if (modeIndex < 0)
            return false;
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        for (int i = 0; i < kCarLimit; ++i)
            g_matchCars[i] = cars[i];
        g_mySlot = mine;
        g_matchMap = mapName;
        g_matchMode = modeIndex;
        g_matchModeName = mode != nullptr ? mode : "";
        g_matchLevel = g_matchMap.empty() ? -1 : mapLevelIndex(g_matchMap);
        g_weaponTags.clear();
        hideRelicVisualsLocked();
        std::memset(g_brokenObject, 0, sizeof(g_brokenObject));
        for (int i = 0; i < 1500; ++i)
            g_objectInteractive[i] = -1;
        for (int i = 0; i < 2048; ++i)
            g_interactiveObject[i] = -1;
        g_objectCount = 0;
        g_matchConfigured = true;
        g_testMatch = false;
        g_matchActive.store(true, std::memory_order_release);
        refreshMatchInputOpenLocked();
        clearMatchInputQueue();
        g_matchStarted.store(false);
        g_panelStats = 1, g_panelLimits = true, g_panelLatch = false;
        g_hold = true; // A8: hold everybody from startMatch until net/ calls setHold(false)
        g_forceMultiplayerPage = false;
        g_afterLoadDue = g_playersDue = false;
        g_modeGame = 0u;
        g_lostPadSeen = false;
        g_lostPadNotified = false;
        resetSavedRolesLocked();
        g_pending.clear();
        g_events.clear();
        for (int i = 0; i < kCarLimit; ++i)
        {
            g_slotActive[i] = cars[i].used;
            g_owner[i] = Owner::None;
            g_relic[i] = -1;
            g_relicBaseMax[i] = 0.0f;
            g_assassinHidden[i] = false;
            g_remote[i] = false;
            g_special[i] = OnlineSpecial{};
            g_matchEntryForSlot[i] = i;
            g_entryToSlot[i] = i;
            g_damageRest[i] = 0.0f;
            resetSkillHitsLocked(i);
        }
        tmb::rules::setOnline(true);
        // A6: on the MULTIPLAYER page, go on to the level load by itself as uiGameModes_MP does after its last
        // choice: uiMain exits (exitUi, no legal movies; no car/level choice and no waiting for a second pad) and
        // the main loop loads the level with the shell settings. SelectAICars applies them again before the load.
        if (g_rdram != nullptr)
        {
            const uint32_t shell = word(g_rdram, kShellPointer);
            if (shell != 0u)
            {
                applyMatchShellLocked(g_rdram, shell);
                // The game's own way out of the menus: LoadingBarBackground slides the shutters together (30 frames, with
                // their slam) and sets exitUi itself. uiMain calls it every frame once its counter is not 0.
                setWord(g_rdram, kSdataPlayLegalMovies, 0u);
                setWord(g_rdram, kSdataLoadBarCount, 1u);
                setShutters(g_rdram, shell, true);
                setWord(g_rdram, shell + kShellBackFromGame, 0u);
            }
        }
        return true;
    }

    namespace
    {
        // The two halves of the shutter (entry cs pointers, x +0x10, z +0x18): kept where startMatch found them, for a
        // match taken back while they close.
        constexpr uint32_t kShutters[2] = {0x17230u + 0x20u, 0x17170u + 0x20u};
        float g_shutterAt[2][2] = {};
        void setShutters(uint8_t *rdram, uint32_t shell, bool keep)
        {
            for (int i = 0; i < 2; ++i)
            {
                const uint32_t cs = word(rdram, shell + kShutters[i]);
                if (cs == 0u)
                    continue;
                if (keep)
                    g_shutterAt[i][0] = flt(rdram, cs + 0x10u), g_shutterAt[i][1] = flt(rdram, cs + 0x18u);
                else
                    setFlt(rdram, cs + 0x10u, g_shutterAt[i][0]), setFlt(rdram, cs + 0x18u, g_shutterAt[i][1]);
            }
        }
    }

    void endMatch()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        tmb::rules::setOnline(false);
        tmb::rules::setTamed(false); // REVIEW_7 part 2: endMatch clears TAMED
        g_forceMultiplayerPage = false;
        // A6: in the middle of a match, leave the race and come back to the MULTIPLAYER page. The return uses
        // the game's own reason 3 path (EvaluateMultiPlayerBattleStatus clears stayInGame and gameRunning
        // silently); backFromGame makes uiMain come back without the intro, and uiFilmClutter sends that first
        // frame to screen 2. A level still loading is stopped with stayInGame/gameRunning cleared; a startMatch
        // still waiting in uiMain takes its exitUi request back.
        if (g_matchConfigured && g_rdram != nullptr)
        {
            const uint32_t shell = word(g_rdram, kShellPointer);
            if (shell != 0u)
            {
                const uint32_t gameRunning = word(g_rdram, shell + kShellGameRunning);
                if (gameRunning != 0u)
                {
                    setWord(g_rdram, shell + kShellBackFromGame, 1u);
                    if (g_game != 0u && g_matchStarted.load())
                    {
                        R5900Context ctx{};
                        SET_GPR_U32(&ctx, 4, 3u); // reason 3
                        SET_GPR_U32(&ctx, 5, 0u);
                        SET_GPR_U32(&ctx, 29, 0x001ff000u);
                        callPrior(kRtReturnToShell, rtReturnToShell__F14RtReturnReasoni_0x15bb58, g_rdram, &ctx, g_runtime);
                    }
                    else
                    {
                        setWord(g_rdram, shell + kShellStayInGame, 0u);
                        setWord(g_rdram, shell + kShellGameRunning, 0u);
                    }
                    g_forceMultiplayerPage = true;
                }
                else if (word(g_rdram, kSdataExitUi) != 0u || word(g_rdram, kSdataLoadBarCount) != 0u)
                {
                    setWord(g_rdram, kSdataExitUi, 0u);
                    setWord(g_rdram, kSdataLoadBarCount, 0u);
                    setShutters(g_rdram, shell, false);
                }
            }
        }
        if (g_rdram != nullptr && g_game != 0u)
        {
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t vehicle = carAddress(static_cast<uint32_t>(i));
                if (vehicle != 0u && g_assassinHidden[i])
                {
                    const uint32_t cs = word(g_rdram, vehicle + kCs);
                    const uint32_t shadow = word(g_rdram, vehicle + kShadowCs);
                    if (cs != 0u)
                        setByte(g_rdram, cs + 0xcu, 1u);
                    if (shadow != 0u)
                        setByte(g_rdram, shadow + 0xcu, 1u);
                }
            }
        }
        putBackMessageLocked(g_rdram);
        g_matchConfigured = false;
        g_testMatch = false;
        g_matchActive.store(false, std::memory_order_release);
        g_matchInputOpen.store(false, std::memory_order_release);
        g_capturePad.store(false, std::memory_order_release);
        g_captureKeyboard.store(false, std::memory_order_release);
        clearMatchInputQueue();
        g_mySlot = -1;
        g_matchMap.clear();
        g_matchMode = 0;
        g_matchModeName.clear();
        g_matchLevel = -1;
        g_matchStarted.store(false);
        g_hold = false;
        g_lostPadSeen = false;
        g_lostPadNotified = false;
        resetSavedRolesLocked();
        g_pending.clear();
        g_events.clear();
        g_weaponTags.clear();
        hideRelicVisualsLocked();
        std::memset(g_brokenObject, 0, sizeof(g_brokenObject));
        for (int i = 0; i < 1500; ++i)
            g_objectInteractive[i] = -1;
        for (int i = 0; i < 2048; ++i)
            g_interactiveObject[i] = -1;
        g_objectCount = 0;
        g_hurtActive = false;
        g_suppressObjectCallback = false;
        g_damageCause = Cause::Ordinary;
        for (int i = 0; i < kCarLimit; ++i)
        {
            g_matchCars[i] = MatchCar{};
            g_remote[i] = false;
            g_owner[i] = Owner::None;
            g_relic[i] = -1;
            g_relicBaseMax[i] = 0.0f;
            g_assassinHidden[i] = false;
            g_deathApproved[i] = false;
            g_special[i] = OnlineSpecial{};
            g_slotActive[i] = true;
            g_matchEntryForSlot[i] = i;
            g_entryToSlot[i] = i;
            g_damageRest[i] = 0.0f;
            resetSkillHitsLocked(i);
            std::memset(g_testInputs[i], 0, kInputCount);
        }
        g_callback = nullptr;
        g_damageCallback = nullptr;
        g_deathCallback = nullptr;
        g_pickupCallback = nullptr;
        g_shotCallback = nullptr;
        g_relicCallback = nullptr;
        g_shotChangeCallback = nullptr;
        g_objectCallback = nullptr;
        g_beforeStepCallback = nullptr;
        g_afterStepCallback = nullptr;
        g_menuCallback = nullptr;
        g_overlayCallback = nullptr;
        g_matchButtonCallback = nullptr;
        g_matchTypeCallback = nullptr;
    }

    bool removeCar(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const int entry = car;
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !g_slotActive[car])
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        if (vehicle == 0u)
            return false;
        // Empty the slot without a blow-up: inactive state, hid model and shadow, cleared side state.
        setWord(g_rdram, vehicle + kState, 0u);
        setByte(g_rdram, vehicle + kBlowUpPending, 0u);
        const uint32_t cs = word(g_rdram, vehicle + kCs);
        const uint32_t shadow = word(g_rdram, vehicle + kShadowCs);
        if (cs != 0u)
            setByte(g_rdram, cs + 0xcu, 0u);
        if (shadow != 0u)
            setByte(g_rdram, shadow + 0xcu, 0u);
        // Remove the vehicle from the AI list and the interactive/vehicle tables.
        aiListRemoveLocked(g_rdram, g_game, vehicle);
        setWord(g_rdram, g_game + kVehicleInteractiveIds + 4u * static_cast<uint32_t>(g_carPlace[car]), 0u);
        for (uint32_t i = 0; i < kInputCount; ++i)
            setByte(g_rdram, vehicle + kInputs + i, 0u);
        for (auto it2 = g_weaponTags.begin(); it2 != g_weaponTags.end();)
        {
            if (it2->second.car == car)
                it2 = g_weaponTags.erase(it2);
            else
                ++it2;
        }
        g_remote[car] = false;
        g_slotActive[car] = false;
        g_owner[car] = Owner::None;
        g_relic[car] = -1;
        g_relicBaseMax[car] = 0.0f;
        g_assassinHidden[car] = false;
        g_deathApproved[car] = false;
        g_special[car] = OnlineSpecial{};
        g_damageRest[car] = 0.0f;
        resetSkillHitsLocked(car);
        if (entry >= 0 && entry < kCarLimit && g_matchCars[entry].used)
        {
            g_matchCars[entry].used = false;
            g_matchCars[entry].owner = Owner::None;
        }
        std::deque<Pending> kept;
        for (const Pending &p : g_pending)
            if (p.car != car)
                kept.push_back(p);
        g_pending.swap(kept);
        return true;
    }

    bool addCar(int car, uint32_t kind, Owner owner)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const int entry = car;
        int slot = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || entry < 0 || entry >= kCarLimit || kind == 0u)
            return false;
        if (slot < 0)
            return false; // no loaded vehicle record for an entry that was empty at level load
        car = slot;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        if (vehicle == 0u)
            return false;
        // A3: only the kind the slot was loaded with can come back; model and tables must fit each other.
        if (word(g_rdram, vehicle + kKind) != kind)
            return false;
        if (!g_slotActive[car])
        {
            const uint32_t cs = word(g_rdram, vehicle + kCs);
            const uint32_t shadow = word(g_rdram, vehicle + kShadowCs);
            if (cs != 0u)
                setByte(g_rdram, cs + 0xcu, 1u);
            if (shadow != 0u)
                setByte(g_rdram, shadow + 0xcu, 1u);
        }
        setByte(g_rdram, vehicle + kDead, 0u);
        setByte(g_rdram, vehicle + kBlowUpPending, 0u);
        g_relic[car] = -1;
        g_special[car] = OnlineSpecial{};
        g_damageRest[car] = 0.0f;
        resetSkillHitsLocked(car);
        g_owner[car] = owner;
        g_matchCars[entry] = MatchCar{true, kind, owner};
        g_entryToSlot[entry] = car;
        g_matchEntryForSlot[car] = entry;
        // A2/A4: interactive id for every owner, saved driver/AI record for bots, shared controller for remotes.
        applyRoleLocked(g_rdram, g_game, car, owner, true);
        g_slotActive[car] = true;
        return true;
    }

    bool startVolley(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !g_slotActive[car])
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(car));
        if (vehicle == 0u)
            return false;
        ++g_volleyStamp;
        if (g_volleyStamp == 0u)
            g_volleyStamp = 1u;
        setWord(g_rdram, vehicle + kSalvoStamp, g_volleyStamp);
        setWord(g_rdram, vehicle + kSalvoHits, 0u);
        return true;
    }

    bool startSpecial(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !g_slotActive[car])
            return false;
        Pending p;
        p.type = Pending::Type::SpecialOn;
        p.car = car;
        g_pending.push_back(p);
        return true;
    }

    bool endSpecial(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !g_slotActive[car])
            return false;
        Pending p;
        p.type = Pending::Type::SpecialOff;
        p.car = car;
        g_pending.push_back(p);
        return true;
    }

    Cause damageCause()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        return g_damageCause;
    }

    bool hurtCar(int car, int by, float damage)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (by >= 0)
            by = slotForEntry(by);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || !g_slotActive[car] ||
            by < -1 || by >= kCarLimit || !std::isfinite(damage))
            return false;
        Pending p;
        p.type = Pending::Type::Hurt;
        p.car = car;
        p.by = by;
        p.damage = std::max(0.0f, damage);
        g_pending.push_back(p);
        return true;
    }

    void setRelicCallback(std::function<void(const RelicEffect &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_relicCallback = std::move(callback);
    }

    void setShotChangeCallback(std::function<void(const ShotChange &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_shotChangeCallback = std::move(callback);
    }

    bool changeShot(const ShotChange &change)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const int changeSlot = slotForEntry(change.car);
        if (g_rdram == nullptr || g_game == 0u || changeSlot < 0 || change.tag <= 0 ||
            (change.what != 1 && change.what != 2) || !std::isfinite(change.x) || !std::isfinite(change.y) ||
            !std::isfinite(change.z) || !std::isfinite(change.angle))
            return false;
        for (const auto &kv : g_weaponTags)
        {
            if (kv.second.tag != change.tag || kv.second.car != changeSlot)
                continue;
            const uint32_t w = kv.first;
            if (word(g_rdram, w) == 0u)
                continue;
            const uint32_t model = word(g_rdram, w + kWeaponModel);
            setFlt(g_rdram, w + kWeaponPosition, change.x);
            setFlt(g_rdram, w + kWeaponPosition + 4u, change.y);
            setFlt(g_rdram, w + kWeaponPosition + 8u, change.z);
            setFlt(g_rdram, w + kWeaponHitStart, change.x);
            setFlt(g_rdram, w + kWeaponHitStart + 4u, change.y);
            setFlt(g_rdram, w + kWeaponHitStart + 8u, change.z);
            if (model != 0u)
            {
                setFlt(g_rdram, model + kCsPosition, change.x);
                setFlt(g_rdram, model + kCsPosition + 4u, change.y);
                setFlt(g_rdram, model + kCsPosition + 8u, change.z);
                setFlt(g_rdram, model + kCsYaw, change.angle);
            }
            setFlt(g_rdram, w + kWeaponHeading, change.angle);
            if (change.what == 2)
            {
                Pending p;
                p.type = Pending::Type::Detonate;
                p.address = w;
                g_pending.push_back(p);
            }
            return true;
        }
        return false;
    }

    void setObjectCallback(std::function<void(int object)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_objectCallback = std::move(callback);
    }

    bool breakObject(int object)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u || object < 0 || object >= g_objectCount ||
            g_objectInteractive[object] < 0)
            return false;
        if (g_brokenObject[object] != 0u)
            return true;
        Pending p;
        p.type = Pending::Type::BreakObject;
        p.object = object;
        g_pending.push_back(p);
        return true;
    }

    bool showRelic(int relic, int state, float x, float y, float z, float part)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (relic < 0 || relic >= 12 || state < 1 || state > 7 || !std::isfinite(x) || !std::isfinite(y) ||
            !std::isfinite(z) || !std::isfinite(part))
            return false;
        RelicVisual &v = g_relicVisual[relic];
        v.active = state != 5 && state != 6;
        v.state = state;
        v.x = x;
        v.y = y;
        v.z = z;
        v.part = std::clamp(part, 0.0f, 1.0f);
        v.seenStep = g_ruleStep;
        return true;
    }

    bool testMatch() { return g_testMatch; }
    bool attached() { return g_rdram != nullptr && g_game != 0u; }

    int carCount()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_rdram == nullptr || g_game == 0u)
            return 0;
        return std::min(std::clamp(static_cast<int>(word(g_rdram, g_game + kVehicleCount)), 0, static_cast<int>(kVehicleSlots)), g_carPlaces);
    }

    bool carValid(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const int slot = slotForEntry(car);
        return g_rdram != nullptr && slot >= 0 && slot < carCount() && g_slotActive[slot];
    }

    bool getCar(int car, CarState &state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const int slot = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || slot < 0 || slot >= kCarLimit || !g_slotActive[slot])
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(slot));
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
        if (word(g_rdram, vehicle + kMapWeaponFlag) != 0u)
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
        const int slot = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || slot < 0 || slot >= kCarLimit)
            return false;
        const uint32_t vehicle = carAddress(static_cast<uint32_t>(slot));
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
            p.car = slot;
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        speed = flt(g_rdram, carAddress(static_cast<uint32_t>(car)) + kSpeed);
        return true;
    }

    bool setCarSpeed(int car, float speed)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        const uint32_t cs = carCs(carAddress(static_cast<uint32_t>(car)));
        heading = cs != 0u ? flt(g_rdram, cs + kCsYaw) : 0.0f;
        return true;
    }

    bool setCarHeading(int car, float heading)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || out == nullptr)
            return false;
        bytes(g_rdram, carAddress(static_cast<uint32_t>(car)) + kInputs, out, kInputCount);
        return true;
    }

    bool setCarInputs(int car, const uint8_t inputs[kInputCount])
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        state = word(g_rdram, carAddress(static_cast<uint32_t>(car)) + kState);
        return true;
    }

    bool setCarState(int car, uint32_t state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return false;
        setWord(g_rdram, carAddress(static_cast<uint32_t>(car)) + kState, state);
        return true;
    }

    bool setCarOwner(int car, Owner owner)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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
            // B2/A4: the whole role follows the owner, also MyBot <-> HostBot (g_remote false, bot record restored).
            if (g_slotActive[car] && g_rdram != nullptr)
                applyRoleLocked(g_rdram, g_game, car, owner, true);
            return true;
        }
        return false;
    }

    Owner getCarOwner(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit)
            return Owner::None;
        return g_owner[car];
    }

    bool setRelic(int car, int relic)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || relic < -1 || relic > 11)
            return false;
        applyRelicLocked(car, relic);
        return true;
    }

    int getRelic(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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

    void setMenuCallback(std::function<void()> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_menuCallback = std::move(callback);
    }

    void setOverlayCallback(std::function<void(std::vector<OverlayText> &)> callback)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_overlayCallback = std::move(callback);
    }

    void setMatchInput(std::function<void(tmb::multiplayer::Button)> button, std::function<void(char32_t)> type)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_matchButtonCallback = std::move(button);
        g_matchTypeCallback = std::move(type);
        refreshMatchInputOpenLocked();
    }

    void captureInput(bool pad, bool keyboard)
    {
        g_capturePad.store(pad, std::memory_order_release);
        g_captureKeyboard.store(keyboard, std::memory_order_release);
    }

    bool matchInputOpen() { return g_matchInputOpen.load(std::memory_order_acquire); }
    bool matchCapturePad() { return g_matchActive.load(std::memory_order_acquire) && g_capturePad.load(std::memory_order_acquire); }
    bool matchCaptureKeyboard()
    {
        return g_matchActive.load(std::memory_order_acquire) && g_captureKeyboard.load(std::memory_order_acquire);
    }

    void matchButton(tmb::multiplayer::Button button)
    {
        if (!g_matchInputOpen.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(g_matchInputMutex);
        if (!g_matchInputOpen.load(std::memory_order_acquire))
            return;
        if (g_matchInputQueue.size() < kMaxQueuedMatchInput)
            g_matchInputQueue.push_back(MatchInputEvent{true, button, 0});
    }

    void matchText(char32_t character)
    {
        if (!g_matchInputOpen.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(g_matchInputMutex);
        if (!g_matchInputOpen.load(std::memory_order_acquire))
            return;
        if (g_matchInputQueue.size() < kMaxQueuedMatchInput)
            g_matchInputQueue.push_back(MatchInputEvent{false, tmb::multiplayer::Button::Up, character});
    }

    bool setHold(bool on)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (!g_testMatch && !g_matchConfigured)
            return false;
        g_hold = on;
        return true;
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
        const bool given = givePickupLocked(car, kind);
        pickupToldLocked(car, kind, given);
        return given;
    }

    bool fireWeapon(int car, int weapon, int level, float fromX, float fromY, float fromZ, float angle, int target,
                    float speed, int mode, int tag)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
        if (target >= 0)
            target = slotForEntry(target);
        if (g_rdram == nullptr || g_game == 0u || car < 0 || car >= kCarLimit || weapon < 0 || weapon >= 0x24 ||
            target < -1 || target >= kCarLimit || !std::isfinite(fromX) || !std::isfinite(fromY) ||
            !std::isfinite(fromZ) || !std::isfinite(angle) || !std::isfinite(speed))
            return false;
        level = std::clamp(level, 0, 15);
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
        p.tag = tag;
        g_pending.push_back(p);
        return true;
    }

    bool startShield(int car)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        car = slotForEntry(car);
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
        callWhole(kVehicleResetStrength, vehicleResetStrength__7Vehicle_0x1aee40, rdram, ctx, runtime);
        if (!tmb::rules::online())
            return;
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        const int car = carIndex(rdram, g_game, vehicleArg);
        if (car >= 0 && g_relic[car] == 6)
            reapplyRestorationLocked(car, true);
    }

    namespace
    {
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
        callPrior(kSetCarOnFire, SetCarOnFire__7Vehicle_0x1b0560, rdram, ctx, runtime);
    }

        void blitzBlastLocked(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, float bx, float by, float bz,
                              uint32_t ownerVehicle, uint32_t kind, int baseDamage, int directCar)
        {
            if (!tmb::rules::online() || g_game == 0u || ownerVehicle == 0u)
                return;
            const int ownerIdx = carIndex(rdram, g_game, ownerVehicle);
            if (ownerIdx < 0)
                return;
            const uint32_t ownerId = word(rdram, ownerVehicle + kOwnerId);
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t target = carAddress(i);
                if (target == 0u || i == ownerIdx || word(rdram, target + kState) == 0u ||
                    byte(rdram, target + kDead) != 0u)
                    continue;
                if (g_relic[i] == 11 && i != directCar)
                    continue; // another Blitzkrieg carrier only takes the blast when directly struck
                const float dist = manhattanDistPoint(rdram, target + kPosition, bx, by, bz);
                if (!(dist < 200.0f))
                    continue;
                const int dmg = blitzFalloffDamage(kind, baseDamage, dist);
                hitVehicleAtLocked(rdram, ctx, runtime, target, flt(rdram, target + kPosition),
                                   flt(rdram, target + kPosition + 4u), flt(rdram, target + kPosition + 8u),
                                   static_cast<uint32_t>(std::max(0, dmg)), ownerId);
                if (word(rdram, target + kState) != 0u && byte(rdram, target + kDead) == 0u)
                {
                    jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                    if (g_relic[i] != 1)
                    {
                        R5900Context fire = *ctx;
                        SET_GPR_U32(&fire, 4, target);
                        SET_GPR_U32(&fire, 5, ownerVehicle);
                        setCarOnFireOverride(rdram, &fire, runtime);
                    }
                }
            }
        }

        void setWeaponTagLocked(uint8_t *rdram, uint32_t weapon, int car, int tag)
        {
            if (weapon == 0u || tag <= 0)
                return;
            WeaponTagState st;
            st.tag = tag;
            st.car = car;
            st.lastDropped = word(rdram, weapon + kWeaponDropped) != 0u ? 1u : 0u;
            g_weaponTags[weapon] = st;
        }

        void shotChangeEventLocked(uint8_t *rdram, uint32_t weapon, int what)
        {
            if (!g_shotChangeCallback || g_game == 0u || weapon == 0u)
                return;
            const auto it = g_weaponTags.find(weapon);
            if (it == g_weaponTags.end() || it->second.tag <= 0)
                return;
            WeaponTagState &st = it->second;
            const int car = st.car >= 0 ? st.car : carIndex(rdram, g_game, word(rdram, weapon + kWeaponOwner));
            if (car < 0 || car >= kCarLimit)
                return;
            if (g_owner[car] != Owner::Mine && g_owner[car] != Owner::MyBot)
                return;
            if (what == 1) { if (st.dropReported) return; st.dropReported = true; }
            else if (what == 2) { if (st.explodeReported) return; st.explodeReported = true; }
            const uint32_t model = word(rdram, weapon + kWeaponModel);
            ShotChange c;
            c.car = entryForSlot(car);
            c.tag = st.tag;
            c.what = what;
            if (model != 0u)
            {
                c.x = flt(rdram, model + kCsPosition);
                c.y = flt(rdram, model + kCsPosition + 4u);
                c.z = flt(rdram, model + kCsPosition + 8u);
                c.angle = flt(rdram, model + kCsYaw);
            }
            else
            {
                c.x = flt(rdram, weapon + kWeaponPosition);
                c.y = flt(rdram, weapon + kWeaponPosition + 4u);
                c.z = flt(rdram, weapon + kWeaponPosition + 8u);
                c.angle = flt(rdram, weapon + kWeaponHeading);
            }
            g_shotChangeCallback(c);
        }

        void checkWeaponDropLocked(uint8_t *rdram, uint32_t weapon)
        {
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u || word(rdram, weapon) == 0u)
                return;
            const auto it = g_weaponTags.find(weapon);
            if (it == g_weaponTags.end())
                return;
            WeaponTagState &st = it->second;
            const uint8_t dropped = word(rdram, weapon + kWeaponDropped) != 0u ? 1u : 0u;
            if (dropped != 0u && st.lastDropped == 0u)
                shotChangeEventLocked(rdram, weapon, 1);
            st.lastDropped = dropped;
        }

        void weaponHitBegin(uint8_t *rdram, uint32_t weapon)
        {
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u)
                return;
            if (g_weaponHitDepth == 0)
            {
                g_weaponHitWeapon = weapon;
                g_weaponHitKind = word(rdram, weapon + kWeaponKindOffset);
                g_weaponHitOwner = word(rdram, weapon + kWeaponOwner);
                g_weaponHitDamage = word(rdram, weapon + kWeaponDamage);
                const uint32_t model = word(rdram, weapon + kWeaponModel);
                const uint32_t src = model != 0u ? model + 0x10u : weapon + kWeaponPosition;
                g_weaponHitX = flt(rdram, src);
                g_weaponHitY = flt(rdram, src + 4u);
                g_weaponHitZ = flt(rdram, src + 8u);
                g_blitzHandled = false;
                g_ricoReflected = false;
            }
            ++g_weaponHitDepth;
        }

        void weaponHitEnd(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t weapon)
        {
            if (!tmb::rules::online() || g_game == 0u || weapon == 0u || g_weaponHitDepth <= 0)
                return;
            --g_weaponHitDepth;
            if (g_weaponHitDepth != 0)
                return;
            const int ownerIdx = carIndex(rdram, g_game, g_weaponHitOwner);
            const bool blitz = ownerIdx >= 0 && g_relic[ownerIdx] == 11 && isBlitzOrdinaryKind(g_weaponHitKind);
            if (blitz && !g_blitzHandled)
            {
                const bool killed = word(rdram, weapon) == 0u;
                if (killed || g_ricoReflected)
                {
                    const int base = g_weaponHitKind == 0x1cu ? 6 : static_cast<int>(g_weaponHitDamage);
                    blitzBlastLocked(rdram, ctx, runtime, g_weaponHitX, g_weaponHitY, g_weaponHitZ, g_weaponHitOwner,
                                     g_weaponHitKind, base, -1);
                    if (g_ricoReflected && word(rdram, weapon) != 0u)
                    {
                        const uint32_t sp = (getRegU32(ctx, 29) - 0x200u) & ~0x0Fu;
                        invokeAt(rdram, runtime, ctx, sp, KillWeapon__6Weapon_0x1b9550, weapon);
                    }
                }
            }
            g_weaponHitDepth = 0;
            g_ricoReflected = false;
            g_blitzHandled = false;
        }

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

    namespace
    {
        // Online (TMBO) second-pass blast rules: Shadow's blast leaves Shadow out; Wrecking ball and satellite
        // blasts throw the cars in range up (vehicleInitJump type 3).
        void detonateWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 5);
            const bool online = tmb::rules::online();
            if (online && weapon != 0u)
                shotChangeEventLocked(rdram, weapon, 2);
            uint32_t kind = 0u, ownerVehicle = 0u;
            bool blitz = false;
            bool blastActive = false;
            int directCar = -1;
            float fireX = 0.0f, fireY = 0.0f, fireZ = 0.0f;
            uint32_t jumpCars[kCarLimit] = {};
            int jumpCount = 0;
            uint32_t hiddenVehicle[kCarLimit * 2] = {};
            uint32_t hiddenState[kCarLimit * 2] = {};
            int hiddenCount = 0;
            auto hideCar = [&](uint32_t vehicle) {
                if (vehicle == 0u || word(rdram, vehicle + kState) == 0u)
                    return;
                for (int i = 0; i < hiddenCount; ++i)
                    if (hiddenVehicle[i] == vehicle)
                        return;
                hiddenVehicle[hiddenCount] = vehicle;
                hiddenState[hiddenCount] = word(rdram, vehicle + kState);
                ++hiddenCount;
                setWord(rdram, vehicle + kState, 0u);
            };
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
                    directCar = carIndex(rdram, g_game, word(rdram, weapon + kWeaponTarget));
                    // Blitz big blasts skip the shooter and other carriers unless directly struck.
                    hideCar(ownerVehicle);
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        if (i != ownerIdx && i != directCar && g_relic[i] == 11)
                        {
                            const uint32_t c = carAddress(static_cast<uint32_t>(i));
                            if (c != 0u)
                                hideCar(c);
                        }
                    }
                    g_blitzBlastActive = true;
                    g_blitzBlastX = fireX;
                    g_blitzBlastY = fireY;
                    g_blitzBlastZ = fireZ;
                    g_blitzBlastOwner = ownerVehicle;
                    blastActive = true;
                }
                if (kind == 0x19u && ownerVehicle != 0u)
                    hideCar(ownerVehicle); // Shadow himself stays out of his blast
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
            callWhole(kDetonateWeapon, DetonateWeapon__7WeaponsP6Weaponf_0x1b9b68, rdram, ctx, runtime);
            if (blastActive)
            {
                g_blitzBlastActive = false;
                g_blitzBlastOwner = 0u;
            }
            for (int i = 0; i < hiddenCount; ++i)
                setWord(rdram, hiddenVehicle[i] + kState, hiddenState[i]);
            if (online)
            {
                bool jumped[kCarLimit] = {};
                for (int i = 0; i < jumpCount; ++i)
                {
                    const uint32_t target = jumpCars[i];
                    if (word(rdram, target + kState) != 0u && byte(rdram, target + kDead) == 0u)
                    {
                        const int idx = carIndex(rdram, g_game, target);
                        if (idx >= 0)
                            jumped[idx] = true;
                        jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                    }
                }
                if (blitz)
                {
                    for (int i = 0; i < kCarLimit; ++i)
                    {
                        const uint32_t target = carAddress(i);
                        if (target == 0u || target == ownerVehicle || word(rdram, target + kState) == 0u ||
                            byte(rdram, target + kDead) != 0u)
                            continue;
                        if (g_relic[i] == 11 && i != directCar)
                            continue;
                        if (manhattanDistPoint(rdram, target + kPosition, fireX, fireY, fireZ) > 200.0f)
                            continue;
                        if (g_relic[i] != 1)
                        {
                            R5900Context fire = *ctx;
                            SET_GPR_U32(&fire, 4, target);
                            SET_GPR_U32(&fire, 5, ownerVehicle);
                            setCarOnFireOverride(rdram, &fire, runtime);
                        }
                        if (!jumped[i] && byte(rdram, target + kDead) == 0u)
                            jumpVehicleLocked(rdram, ctx, runtime, target, 3u);
                    }
                }
            }
        }

        // Brimstone's HAL: 12 damage when it lands on a car; the 25 blow-up stays in UpdateHalTrans.
        void halHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kHalHD, HalHD__6Weapon_0x1b65e0, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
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
            weaponHitBegin(rdram, weapon);
            callWhole(kSpikeHD, SpikeHD__6Weapon_0x1b6388, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
            if (tweak)
            {
                const uint32_t post = word(rdram, owner + kSalvoHits);
                setWord(rdram, owner + kSalvoHits, post != 0u ? saved + 1u : saved);
            }
        }

        // REVIEW_7 part 1: online SkillHD hits on cars add up in one number per shooter for its whole life (reticle
        // missiles, zoomies, Sweet Tooth's special), not in the game's +0x2504/+0x2508 salvo fields: the bonus is
        // on the hit that finds our count at exactly 10 on a non-frozen car (15 for kind 0x0D, else 5, and a jump),
        // then the count goes past 10. No count message, count sound or "good" sound. Retail's count/message/bonus
        // code is kept from running by making the weapon's stamp mismatch and clearing the retail count for the call;
        // both fields are put back unchanged afterwards.
        void skillHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            const bool online = tmb::rules::online();
            uint32_t owner = 0u, savedHits = 0u, savedKindState = 0u;
            bool restoreKind = false, restoreHits = false, active = false;
            if (online && g_game != 0u && weapon != 0u && word(rdram, weapon) != 0u)
            {
                owner = word(rdram, weapon + kWeaponOwner);
                const int car = carIndex(rdram, g_game, owner);
                if (car >= 0)
                {
                    active = true;
                    const uint32_t stamp = word(rdram, owner + kSalvoStamp);
                    const uint32_t kindState = word(rdram, weapon + kWeaponStateKind);
                    g_skillHdActive = true;
                    g_skillHdWeapon = weapon;
                    g_skillHdOwnerCar = car;
                    g_skillHdPreCount = g_skillHits[car];
                    g_skillHdBonusTarget = -1;
                    if (kindState == stamp)
                    {
                        savedKindState = kindState;
                        setWord(rdram, weapon + kWeaponStateKind, kindState ^ 1u);
                        restoreKind = true;
                    }
                    savedHits = word(rdram, owner + kSalvoHits);
                    if (savedHits != 0u)
                    {
                        setWord(rdram, owner + kSalvoHits, 0u);
                        restoreHits = true;
                    }
                }
            }
            weaponHitBegin(rdram, weapon);
            callWhole(kSkillHD, SkillHD__6Weapon_0x1b5678, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
            if (active)
            {
                if (restoreKind)
                    setWord(rdram, weapon + kWeaponStateKind, savedKindState);
                if (restoreHits)
                    setWord(rdram, owner + kSalvoHits, savedHits);
                g_skillHdActive = false;
                const int bonusTarget = g_skillHdBonusTarget;
                g_skillHdBonusTarget = -1;
                if (bonusTarget >= 0 && bonusTarget < kCarLimit)
                {
                    const uint32_t target = carAddress(static_cast<uint32_t>(bonusTarget));
                    if (target != 0u)
                        jumpVehicleLocked(rdram, ctx, runtime, target, 4u);
                }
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
            weaponHitBegin(rdram, weapon);
            callWhole(kRockHD, RockHD__6Weapon_0x1b6bf0, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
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

        void weaponHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kWeaponHD, WeaponHD__6Weapon_0x1b45f0, rdram, ctx, runtime);
            checkWeaponDropLocked(rdram, weapon);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        // Ricochet's bank shot (30) stays as in retail, on Ark's word: TMBO took it out; we keep it.
        void ricoHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kRicoHD, RicoHD__6Weapon_0x1b50f0, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        void dropMineHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kDropMineHD, DropMineHD__6Weapon_0x1b5fb8, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        void chargerHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kChargerHD, ChargerHD__6Weapon_0x1b61a8, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        void copHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kCopHD, CopHD__6Weapon_0x1b6840, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        void spectreHdOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            weaponHitBegin(rdram, weapon);
            callWhole(kSpectreHD, SpectreHD__6Weapon_0x1b69d8, rdram, ctx, runtime);
            weaponHitEnd(rdram, ctx, runtime, weapon);
        }

        void computeReflectionOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const uint32_t weapon = getRegU32(ctx, 4);
            callWhole(kComputeReflection, ComputeReflection__7WeaponsP6WeaponP8_fvectorT2_0x1b7200, rdram, ctx, runtime);
            if (tmb::rules::online() && g_weaponHitDepth > 0 && weapon != 0u && weapon == g_weaponHitWeapon &&
                (g_weaponHitKind == 7u || g_weaponHitKind == 0x22u))
                g_ricoReflected = true;
        }

        void vehicleInitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicle = getRegU32(ctx, 4);
            callWhole(kVehicleInit, vehicleInit__7Vehicle_0x1a3ef8, rdram, ctx, runtime);
            if (!tmb::rules::online())
                return;
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            const int car = carIndex(rdram, g_game, vehicle);
            if (car >= 0)
            {
                g_damageRest[car] = 0.0f;
                resetSkillHitsLocked(car);
            }
        }

        void collisAxleSmashOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicle = getRegU32(ctx, 4);
            bool axle = false;
            if (tmb::rules::online() && g_game != 0u && vehicle != 0u)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                axle = word(rdram, vehicle + kKind) == 0x160u;
                if (axle)
                    g_axleReach = true;
            }
            callWhole(kCollisAxleSmash, collisAxleSmash__7VehicleP7VehicleP9_hdResult_0x11a488, rdram, ctx, runtime);
            if (axle)
                g_axleReach = false;
        }

        void shadowUpdateOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t vehicle = getRegU32(ctx, 4);
            bool temporary = false;
            uint32_t saved = 0u;
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                const int car = carIndex(rdram, g_game, vehicle);
                if (tmb::rules::online() && g_game != 0u && car >= 0 && g_remote[car] && vehicle != 0u &&
                    word(rdram, vehicle + kState) == 1u)
                {
                    saved = 1u;
                    setWord(rdram, vehicle + kState, 2u);
                    temporary = true;
                }
            }
            callWhole(kShadowUpdate, shadowUpdate__7Vehiclei_0x15df38, rdram, ctx, runtime);
            if (temporary)
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                setWord(rdram, vehicle + kState, saved);
            }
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
            callWhole(kUpdateRockTrans, UpdateRockTrans__6Weapon_0x1b3e28, rdram, ctx, runtime);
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
                const int rockOwner = carIndex(rdram, g_game, owner);
                if (rockOwner >= 0 && g_relic[rockOwner] == 11)
                {
                    const float rx = flt(rdram, pos), ry = flt(rdram, pos + 4u), rz = flt(rdram, pos + 8u);
                    blitzBlastLocked(rdram, ctx, runtime, rx, ry, rz, owner, 0x1cu, 6, i);
                    const uint32_t sp = (getRegU32(ctx, 29) - 0x200u) & ~0x0Fu;
                    invokeAt(rdram, runtime, ctx, sp, CreateWeaponFx__7WeaponsP6Weaponf_0x1ba510,
                             g_game + kWeaponsBase, weapon, 0u, 0u, 0u, 0u, 1.0f);
                    invokeAt(rdram, runtime, ctx, sp, KillWeapon__6Weapon_0x1b9550, weapon);
                    break;
                }
                if (rockOwner >= 0 && word(rdram, owner + kSalvoStamp) != 0u)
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
                invokeAt(rdram, runtime, ctx, sp, CreateWeaponFx__7WeaponsP6Weaponf_0x1ba510, g_game + kWeaponsBase,
                         weapon, 0u, 0u, 0u, 0u, 1.0f);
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
            if (tmb::rules::online() && g_gasCanUpdate && !kGasCanBullsEye && getRegU32(ctx, 5) == 0x36u)
            {
                // REVIEW_7 part 1: no gas can bull's-eye message while kGasCanBullsEye is off.
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            callPrior(kAddMessage, AddMessage__7TheGameiiii_0x112358, rdram, ctx, runtime);
        }

        // REVIEW_7 part 1: Spectre's missile gives no warning mark (+0x24b8 lockedOn) online: InitWeapon sets it
        // on the target; clear it right after the original returns.
        void noteWeapon(const uint8_t *rdram, uint32_t weapon); // the log only
        void initWeaponOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t weapon = getRegU32(ctx, 4);
            callWhole(kInitWeapon, InitWeapon__6Weapon_0x1b77d0, rdram, ctx, runtime);
            if (weapon != 0u)
                noteWeapon(rdram, weapon);
            if (tmb::rules::online() && weapon != 0u && word(rdram, weapon + kWeaponKindOffset) == 0x15u)
            {
                const uint32_t target = word(rdram, weapon + kWeaponTarget);
                if (target != 0u)
                    setWord(rdram, target + kLockedOn, 0u);
            }
        }

        // REVIEW_7 part 1: gas can bull's-eye bonus is off behind kGasCanBullsEye: UpdateGasCanTrans sets damage 30
        // (GAS_CAN_CHARGEUP_DAMAGE) and adds message 0x36; online without the switch the damage stays GAS_CAN_DAMAGE
        // (11) and the message is dropped in addMessageOverride.
        void updateGasCanTransOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t weapon = getRegU32(ctx, 4);
            const bool suppress = tmb::rules::online() && !kGasCanBullsEye;
            g_gasCanUpdate = suppress;
            callWhole(kUpdateGasCanTrans, UpdateGasCanTrans__6Weapon_0x1b2c40, rdram, ctx, runtime);
            g_gasCanUpdate = false;
            if (suppress && weapon != 0u)
                setWord(rdram, weapon + kWeaponDamage, word(rdram, kSdataGasCanDamage));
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
            callPrior(kPlayUniversalYouDidGoodSound, playUniversalYouDidGoodSound__8HudSoundP7Vehicle_0x1867c0, rdram, ctx, runtime);
        }

    }

    void rememberPrior(tmb::Registry &runtime, uint32_t address)
    {
        const RecompiledFunction prior = runtime.find(address);
        if (prior != nullptr)
            g_prior[address] = prior;
    }

    void install(tmb::Registry &runtime)
    {
        const char *env = std::getenv("TMB_TEST_MATCH");
        g_testEnabled = env && *env && std::strcmp(env, "0") != 0;
        rememberPrior(runtime, kParticleCreateFxAt);
        rememberPrior(runtime, kParticleKillFx);
        rememberPrior(runtime, kSelectAICars);
        runtime.registerFunction(kSelectAICars, &selectAICarsOverride);
        rememberPrior(runtime, kInitBeforeDbLoad);
        runtime.registerFunction(kInitBeforeDbLoad, &initBeforeDbLoadOverride);
        rememberPrior(runtime, kReestablishViews);
        runtime.registerFunction(kReestablishViews, &reestablishViewsOverride);
        rememberPrior(runtime, kInitAfterDbLoad);
        runtime.registerFunction(kInitAfterDbLoad, &initAfterDbLoadOverride);
        rememberPrior(runtime, kUpdateCounters);
        runtime.registerFunction(kUpdateCounters, &updateCountersOverride);
        rememberPrior(runtime, kInitPlayers);
        runtime.registerFunction(kInitPlayers, &initPlayersOverride);
        rememberPrior(runtime, kVehicleCheckForCombos);
        runtime.registerFunction(kVehicleCheckForCombos, &vehicleCheckForCombosOverride);
        rememberPrior(runtime, kVehicleUpdateFrozen);
        runtime.registerFunction(kVehicleUpdateFrozen, &vehicleUpdateFrozenOverride);
        rememberPrior(runtime, kVehicleUpdate);
        runtime.registerFunction(kVehicleUpdate, &vehicleUpdateOverride);
        rememberPrior(runtime, kAddMessage);
        runtime.registerFunction(kAddMessage, &addMessageOverride);
        rememberPrior(runtime, kPlayUniversalYouDidGoodSound);
        runtime.registerFunction(kPlayUniversalYouDidGoodSound, &playUniversalYouDidGoodSoundOverride);
        rememberPrior(runtime, kInitWeapon);
        runtime.registerFunction(kInitWeapon, &initWeaponOverride);
        rememberPrior(runtime, kUpdateGasCanTrans);
        runtime.registerFunction(kUpdateGasCanTrans, &updateGasCanTransOverride);
        rememberPrior(runtime, kPlayerUpdateInputs);
        runtime.registerFunction(kPlayerUpdateInputs, &playerUpdateInputsOverride);
        rememberPrior(runtime, kAiUpdateInputs);
        runtime.registerFunction(kAiUpdateInputs, &aiUpdateInputsOverride);
        rememberPrior(runtime, kRtPauseRT);
        runtime.registerFunction(kRtPauseRT, &rtPauseRTOverride);
        rememberPrior(runtime, kRtReturnToShell);
        runtime.registerFunction(kRtReturnToShell, &rtReturnToShellOverride);
        rememberPrior(runtime, kShellSetPlayerThatPaused);
        runtime.registerFunction(kShellSetPlayerThatPaused, &shellSetPlayerThatPausedOverride);
        rememberPrior(runtime, kGameCheckPlayerHealth);
        runtime.registerFunction(kGameCheckPlayerHealth, &gameCheckPlayerHealthOverride);
        rememberPrior(runtime, kUiFilmClutter);
        runtime.registerFunction(kUiFilmClutter, &uiFilmClutterOverride);
        rememberPrior(runtime, kUpdateWeapons);
        runtime.registerFunction(kUpdateWeapons, &updateWeaponsOverride);
        rememberPrior(runtime, kGameResolveCollisions);
        runtime.registerFunction(kGameResolveCollisions, &gameResolveCollisionsOverride);
        rememberPrior(runtime, kWeaponsCreateWeapon);
        runtime.registerFunction(kWeaponsCreateWeapon, &weaponsCreateWeaponOverride);
        rememberPrior(runtime, kVehicleTakeHit);
        runtime.registerFunction(kVehicleTakeHit, &vehicleTakeHitOverride);
        rememberPrior(runtime, kVehicleBlowUp);
        runtime.registerFunction(kVehicleBlowUp, &vehicleBlowUpOverride);
        rememberPrior(runtime, kPickupsTakeHit);
        runtime.registerFunction(kPickupsTakeHit, &pickupsTakeHitOverride);
        rememberPrior(runtime, kUpdatePickups);
        runtime.registerFunction(kUpdatePickups, &updatePickupsOverride);
        rememberPrior(runtime, kGameGetStartPoint);
        runtime.registerFunction(kGameGetStartPoint, &gameGetStartPointOverride);
        rememberPrior(runtime, kFodderRespawn);
        runtime.registerFunction(kFodderRespawn, &fodderRespawnOverride);
        rememberPrior(runtime, kDispatchHit);
        runtime.registerFunction(kDispatchHit, &dispatchHitOverride);
        rememberPrior(runtime, kUpdateSpecial);
        runtime.registerFunction(kUpdateSpecial, &updateSpecialOverride);
        rememberPrior(runtime, kFireSpecial);
        runtime.registerFunction(kFireSpecial, &fireSpecialOverride);
        rememberPrior(runtime, kMathfRand);
        runtime.registerFunction(kMathfRand, &mathfRandOverride);
        rememberPrior(runtime, kGetLockOn);
        runtime.registerFunction(kGetLockOn, &getLockOnOverride);
        rememberPrior(runtime, kGetClosestCar);
        runtime.registerFunction(kGetClosestCar, &getClosestCarOverride);
        rememberPrior(runtime, kMathfMulTransVec);
        runtime.registerFunction(kMathfMulTransVec, &mathfMulTransVecOverride);
        rememberPrior(runtime, kMathfManhatDist2D);
        runtime.registerFunction(kMathfManhatDist2D, &mathfManhatDist2DOverride);
        rememberPrior(runtime, kHdHatTest);
        runtime.registerFunction(kHdHatTest, &hdHatTestOverride);
        rememberPrior(runtime, kHdPntSphereTest);
        runtime.registerFunction(kHdPntSphereTest, &hdPntSphereTestOverride);
        rememberPrior(runtime, kVehicleResetStrength);
        runtime.registerFunction(kVehicleResetStrength, &vehicleResetStrengthOverride);
        rememberPrior(runtime, kSetCarOnFire);
        runtime.registerFunction(kSetCarOnFire, &setCarOnFireOverride);
        rememberPrior(runtime, kDetonateWeapon);
        runtime.registerFunction(kDetonateWeapon, &detonateWeaponOverride);
        rememberPrior(runtime, kHalHD);
        runtime.registerFunction(kHalHD, &halHdOverride);
        rememberPrior(runtime, kSpikeHD);
        runtime.registerFunction(kSpikeHD, &spikeHdOverride);
        rememberPrior(runtime, kSkillHD);
        runtime.registerFunction(kSkillHD, &skillHdOverride);
        rememberPrior(runtime, kRockHD);
        runtime.registerFunction(kRockHD, &rockHdOverride);
        rememberPrior(runtime, kUpdateRockTrans);
        runtime.registerFunction(kUpdateRockTrans, &updateRockTransOverride);
        rememberPrior(runtime, kVehicleInit);
        runtime.registerFunction(kVehicleInit, &vehicleInitOverride);
        rememberPrior(runtime, kCollisAxleSmash);
        runtime.registerFunction(kCollisAxleSmash, &collisAxleSmashOverride);
        rememberPrior(runtime, kShadowUpdate);
        runtime.registerFunction(kShadowUpdate, &shadowUpdateOverride);
        rememberPrior(runtime, kWeaponHD);
        runtime.registerFunction(kWeaponHD, &weaponHdOverride);
        rememberPrior(runtime, kRicoHD);
        runtime.registerFunction(kRicoHD, &ricoHdOverride);
        rememberPrior(runtime, kDropMineHD);
        runtime.registerFunction(kDropMineHD, &dropMineHdOverride);
        rememberPrior(runtime, kChargerHD);
        runtime.registerFunction(kChargerHD, &chargerHdOverride);
        rememberPrior(runtime, kCopHD);
        runtime.registerFunction(kCopHD, &copHdOverride);
        rememberPrior(runtime, kSpectreHD);
        runtime.registerFunction(kSpectreHD, &spectreHdOverride);
        rememberPrior(runtime, kComputeReflection);
        runtime.registerFunction(kComputeReflection, &computeReflectionOverride);
    }

    namespace
    {
        // Every two seconds of a match, one line that says what every car is doing: for the log a player sends us.
        void traceMatchLocked(uint8_t *rdram)
        {
            if (!g_matchConfigured || g_game == 0u || g_ruleStep % 120u != 1u)
                return;
            std::string line;
            for (int i = 0; i < kCarLimit; ++i)
            {
                const uint32_t v = carAddress(static_cast<uint32_t>(i));
                if (v == 0u || !g_slotActive[i])
                    continue;
                char part[320];
                std::snprintf(part, sizeof(part), " | %d%s %.0f hp %.0f,%.0f,%.0f%s%s%s", entryForSlot(i),
                              g_remote[i] ? "r" : word(rdram, v + kState) == 2u ? "b" : "m", flt(rdram, v + kHealth),
                              flt(rdram, v + kPosition), flt(rdram, v + kPosition + 4u), flt(rdram, v + kPosition + 8u),
                              byte(rdram, v + kDead) != 0u ? " dead" : "", byte(rdram, v + kFrozen) != 0u ? " frozen" : "",
                              byte(rdram, v + kBlowUpPending) != 0u ? " pending" : "");
                line += part;
                // Our own car: why it stands still, if it does (seen after Shadow's special).
                if (!g_remote[i] && word(rdram, v + kState) != 2u)
                {
                    std::snprintf(part, sizeof(part), " [state %u speed %.2f gas %02x back %02x brake %02x hand %02x weapon %u special %u shadow %u/%x wheels %u air %u/%u roll %u gone %u age %u]",
                                  word(rdram, v + kState), flt(rdram, v + kSpeed), byte(rdram, v + 0x588u), byte(rdram, v + 0x58au),
                                  byte(rdram, v + 0x58cu), byte(rdram, v + 0x585u), word(rdram, v + kLauncherWeapon),
                                  word(rdram, v + kSpecialActive), word(rdram, v + 0x24ccu), word(rdram, v + 0x24d0u),
                                  word(rdram, v + 0x3e0u), word(rdram, v + 0x1ef4u), word(rdram, v + kAirborne),
                                  byte(rdram, v + 0x490u), byte(rdram, v + 0x478u), word(rdram, v + 0x2104u));
                    line += part;
                }
            }
            std::fprintf(stderr, "[tmb:net] step %llu%s%s\n", static_cast<unsigned long long>(g_ruleStep), g_hold ? " HELD" : "", line.c_str());
        }
    }

    namespace
    {
        uint32_t myCar()
        {
            for (int i = 0; i < kCarLimit; ++i)
                if (g_owner[i] == Owner::Mine)
                    return carAddress(static_cast<uint32_t>(i));
            return 0u;
        }

        // Our own camera: which view the living driver uses, and a dead one's pull back held at two seconds' worth (retail's
        // ends with the match; ours goes on until the car comes back, 8 seconds and more, and was far away by then).
        void keepCameraNearLocked(uint8_t *rdram)
        {
            if (g_game == 0u)
                return;
            const uint32_t vehicle = myCar();
            if (vehicle == 0u || word(rdram, vehicle + kHasCamera) == 0u || word(rdram, vehicle + kViewIndex) >= 4u)
                return;
            const uint32_t view = word(rdram, vehicle + kViewIndex), pov = word(rdram, g_game + kCamera + 4u * view);
            if (byte(rdram, vehicle + kDead) == 0u)
            {
                if (pov <= 4u && word(rdram, vehicle + kState) == 1u)
                    g_viewBeforeDeath = pov;
                return;
            }
            const uint32_t at = g_game + kCamera + kCameraPullBack + 16u * view;
            setFlt(rdram, at + 4u, std::max(flt(rdram, at + 4u), -48.0f));
            setFlt(rdram, at + 8u, std::min(flt(rdram, at + 8u), 24.0f));
        }

        // For the log: each weapon but the guns' rounds, a sixth of a second after it was made: its model and its effects.
        struct WatchedWeapon { uint32_t weapon, kind, owner; uint64_t step; };
        std::vector<WatchedWeapon> g_watchedWeapons;
        int g_weaponsReported = 0;
        void noteWeapon(const uint8_t *rdram, uint32_t weapon)
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            const uint32_t kind = word(rdram, weapon + kWeaponKindOffset);
            if (!g_matchConfigured || kind == 0u || kind == 9u || kind == 0xbu || g_weaponsReported >= 300)
                return;
            ++g_weaponsReported;
            g_watchedWeapons.push_back({weapon, kind, word(rdram, weapon + 0x110u), g_ruleStep});
        }
        void reportWeaponsLocked(uint8_t *rdram)
        {
            for (size_t i = 0; i < g_watchedWeapons.size();)
            {
                const WatchedWeapon w = g_watchedWeapons[i];
                if (g_ruleStep < w.step + 10u)
                {
                    ++i;
                    continue;
                }
                g_watchedWeapons.erase(g_watchedWeapons.begin() + static_cast<std::ptrdiff_t>(i));
                if (word(rdram, w.weapon) == 0u || word(rdram, w.weapon + kWeaponKindOffset) != w.kind)
                    continue; // over already
                const uint32_t model = word(rdram, w.weapon + 0x130u);
                char fx[2][40];
                for (int k = 0; k < 2; ++k)
                {
                    const uint32_t handle = word(rdram, w.weapon + 0x134u + 4u * static_cast<uint32_t>(k));
                    if (handle < kFxSlots)
                        std::snprintf(fx[k], sizeof(fx[k]), "%u (type %#x, %u particles)", handle, word(rdram, kFxBase + handle * kFxStride + kFxType),
                                      word(rdram, kFxBase + handle * kFxStride + 0x2e70u));
                    else
                        std::snprintf(fx[k], sizeof(fx[k]), "none");
                }
                int used = 0;
                for (uint32_t k = 0; k < kFxSlots; ++k)
                    used += word(rdram, kFxBase + k * kFxStride + 0x2e70u) != 0u;
                const int slot = carIndex(rdram, g_game, w.owner);
                std::fprintf(stderr, "[tmb:net] weapon %#x of car %d%s: model %#x drawn %u node %#x, effects %s / %s; %d effects with particles\n", w.kind, slot,
                             slot >= 0 && slot < kCarLimit ? (g_remote[slot] ? "r" : g_owner[slot] == Owner::Mine ? "m" : "b") : "", model,
                             model != 0u ? byte(rdram, model + 0xcu) : 0u, model != 0u ? word(rdram, model) : 0u, fx[0], fx[1], used);
            }
        }
    }

    void onRuleStep(uint8_t *rdram, uint32_t game)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        if (game != 0u)
            g_game = game;
        finishSetupLocked(rdram);
        ++g_ruleStep;
        g_matchStarted.store(true);
        // The game marks itself as on its way back to the shell when somebody died or no computer car is left, and then
        // drives no computer car any more. Our match goes on.
        if (g_matchConfigured && g_game != 0u)
            setWord(rdram, g_game + kReturningToShell, 0u);
        traceMatchLocked(rdram);
        keepCameraNearLocked(rdram);
        reportWeaponsLocked(rdram);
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

    namespace
    {
        bool relicDrawable(const RelicVisual &v)
        {
            return v.active && (v.state == 1 || v.state == 2 || v.state == 3 || v.state == 4 || v.state == 7);
        }

        float relicScale(const RelicVisual &v)
        {
            const float part = std::clamp(v.part, 0.0f, 1.0f);
            switch (v.state)
            {
            case 1:
                return 0.35f + 0.65f * part;
            case 3:
                return 0.7f;
            case 4:
                return std::max(0.05f, 1.0f - 0.85f * part);
            case 7:
                return 0.40f + 0.60f * part;
            default:
                return 1.0f;
            }
        }

        // The relic's effect is still in its place: the game gives a place that fell free to the next effect, and the number
        // says nothing about that. Stopping somebody else's would take a missile's trail away.
        bool relicFxThere(const uint8_t *rdram, const RelicVisual &v)
        {
            if (v.fx >= kFxSlots)
                return false;
            const uint32_t fx = kFxBase + v.fx * kFxStride;
            return word(rdram, fx + kFxType) == kRelicFxKind && flt(rdram, fx + kFxPlace) == v.shownX && flt(rdram, fx + kFxPlace + 4u) == v.shownY;
        }

        void stopRelicFx(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime, uint32_t sp, RelicVisual &v)
        {
            if (v.fx == 0u && relicFxThere(rdram, v)) // particleKillFx ignores handle 0: it is given a life, and that is over
            {
                setWord(rdram, kFxBase + 0x2d70u, word(rdram, kFxBase + 0x2d70u) | 4u);
                setWord(rdram, kFxBase + 0x2d74u, 0x00010000u);
            }
            else if (v.fx != kRelicVisualNoFx && relicFxThere(rdram, v))
            {
                R5900Context kill = *ctx;
                SET_GPR_U32(&kill, 29, sp);
                SET_GPR_U32(&kill, 4, v.fx);
                callPrior(kParticleKillFx, particleKillFx__Fi_0x1e70b0, rdram, &kill, runtime);
            }
            v.fx = kRelicVisualNoFx;
        }

        void updateRelicVisualsLocked(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime)
        {
            if (rdram == nullptr || ctx == nullptr)
                return;
            const auto wanted = [](const RelicVisual &v) { return relicDrawable(v) && g_ruleStep - v.seenStep <= static_cast<uint64_t>(kRelicFxStaleSteps); };
            if (std::none_of(std::begin(g_relicVisual), std::end(g_relicVisual), [&](const RelicVisual &v) { return v.fx != kRelicVisualNoFx || wanted(v); }))
                return;
            const uint32_t self = myCar();
            const float x = self != 0u ? flt(rdram, self + kPosition) : 0.0f, y = self != 0u ? flt(rdram, self + kPosition + 4u) : 0.0f;
            const auto apart = [&](const RelicVisual &v) { return (v.x - x) * (v.x - x) + (v.y - y) * (v.y - y); };
            const uint32_t sp = (getRegU32(ctx, 29) - 0x400u) & ~0x0Fu;
            const uint32_t pos = sp + 0x40u;
            for (int pass = 0; pass < 2; ++pass) // those to stop first: their places are free for the new ones
                for (int i = 0; i < 12; ++i)
                {
                    RelicVisual &v = g_relicVisual[i];
                    int nearer = 0;
                    for (int k = 0; k < 12; ++k)
                        if (k != i && wanted(g_relicVisual[k]) && (apart(g_relicVisual[k]) < apart(v) || (apart(g_relicVisual[k]) == apart(v) && k < i)))
                            ++nearer;
                    const bool show = wanted(v) && nearer < kRelicFxShown;
                    const float scale = std::max(0.25f, std::ceil(relicScale(v) * 4.0f) / 4.0f); // in four steps, not new every frame
                    const float z = v.z + (v.state == 2 ? kRelicFxLyingLift : kRelicFxLift);
                    const bool same = v.fx != kRelicVisualNoFx && v.shownX == v.x && v.shownY == v.y && v.shownZ == z && v.shownScale == scale && relicFxThere(rdram, v);
                    if (show && same)
                        continue;
                    if (pass == 0)
                    {
                        if (v.fx != kRelicVisualNoFx)
                            stopRelicFx(rdram, ctx, runtime, sp, v);
                        continue;
                    }
                    if (!show)
                        continue;
                    setFlt(rdram, pos, v.x);
                    setFlt(rdram, pos + 4u, v.y);
                    setFlt(rdram, pos + 8u, z);
                    setFlt(rdram, pos + 12u, 1.0f);
                    R5900Context call = *ctx;
                    SET_GPR_U32(&call, 29, sp);
                    SET_GPR_U32(&call, 4, pos); // copied by this particleCreateFx; the other one (0x1e67d0) follows the pointer
                    SET_GPR_U32(&call, 5, kRelicFxKind);
                    SET_GPR_U32(&call, 6, 0u);
                    call.f[12] = scale * 0.25f; // it is the jet of a broken hydrant: small, it is a mark on the ground
                    call.f[13] = 0.0f;
                    call.cycleLimit = ~0ull, call.leaving = 0;
                    callPrior(kParticleCreateFxAt, particleCreateFx__FP8_fvectorifPA3_ff_0x1e6610, rdram, &call, runtime);
                    v.fx = getRegU32(&call, 2);
                    if (v.fx < kFxSlots) // where it is now (the effect's own offset added)
                    {
                        v.shownX = v.x, v.shownY = v.y;
                        setFlt(rdram, kFxBase + v.fx * kFxStride + kFxPlace, v.x);
                        setFlt(rdram, kFxBase + v.fx * kFxStride + kFxPlace + 4u, v.y);
                    }
                    else
                        v.fx = kRelicVisualNoFx; // no place free: tried again
                    v.shownScale = scale, v.shownZ = z;
                }
        }
    }

    void hudPanels(int &stats, bool &limits)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        stats = g_panelStats, limits = g_panelLimits;
    }

    void showMessage(const std::string &text)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (!g_matchConfigured || g_rdram == nullptr || g_game == 0u)
            return;
        keepMessageLocked(g_rdram);
        std::string line = overlayFontChars(text);
        line.resize(std::min<size_t>(line.size(), kMessageRoom - 1u));
        for (uint32_t i = 0; i < kMessageRoom; ++i)
            setByte(g_rdram, kMessageText + i, i < line.size() ? static_cast<uint8_t>(line[i]) : 0u);
        // Hud::AddMessage's fields: this line now, for 180 frames, with a priority (-1) that lets the others wait; what the
        // game itself had waiting (so many enemies left) is dropped.
        const uint32_t hud = g_game + kHuds;
        setWord(g_rdram, hud + 0x9ccu, kMessageNumber);
        setWord(g_rdram, hud + 0x9d0u, 0u);
        setWord(g_rdram, hud + 0x9d4u, 180u);
        setWord(g_rdram, hud + 0x9d8u, 0xffffffffu);
        setWord(g_rdram, hud + 0x9dcu, 0u);
        setWord(g_rdram, hud + 0x9e0u, 0u);
    }

    void onFrameDraw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (rdram == nullptr || ctx == nullptr || !g_matchActive.load(std::memory_order_acquire))
            return;
        std::function<void(std::vector<OverlayText> &)> callback;
        {
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            callback = g_overlayCallback;
        }
        if (!callback)
            return;
        std::vector<OverlayText> texts;
        callback(texts); // no lock held: the callback may use the other hooks
        if (texts.empty())
            return;
        int32_t viewW = 640, viewH = 224;
        const uint32_t gp = getRegU32(ctx, 28);
        if (gp != 0u)
        {
            const uint32_t view = word(rdram, gp + kOverlayGpCurView);
            if (view < 16u)
            {
                const uint32_t viewport = word(rdram, kOverlayViews + view * 16u + 4u);
                if (viewport != 0u && viewport < 0x02000000u)
                {
                    const int32_t w = static_cast<int32_t>(overlayHalf(rdram, viewport + 4u));
                    const int32_t h = static_cast<int32_t>(overlayHalf(rdram, viewport + 6u));
                    if (w > 0 && h > 0)
                    {
                        viewW = w;
                        viewH = h;
                    }
                }
            }
        }
        OverlayGuest guest(rdram, ctx, runtime);
        uint8_t savedFont[0x20];
        std::memcpy(savedFont, tmb::blocks::guestAt(rdram, kOverlayFontInfo + kOverlayFont * 0x20u, 0x20u), 0x20u);
        uint32_t savedGp[6] = {};
        const bool saveGp = gp != 0u;
        if (saveGp)
        {
            for (size_t i = 0; i < 6u; ++i)
                savedGp[i] = word(rdram, gp + static_cast<uint32_t>(kOverlayGpFontOffsets[i]));
        }
        tmb::twod::setOverlayText(true);
        size_t drawn = 0;
        for (const OverlayText &entry : texts)
        {
            if (drawn >= kOverlayMaxTexts)
                break;
            if (!std::isfinite(entry.x) || !std::isfinite(entry.y) || !std::isfinite(entry.size))
                continue;
            const float out = static_cast<float>(std::clamp(entry.side, -1, 1)) * tmb::widescreen::hudSide();
            if (entry.text.empty() && entry.w > 0.0f && entry.h > 0.0f && std::isfinite(entry.w) && std::isfinite(entry.h))
            {
                const float scale = static_cast<float>(viewH) / 480.0f, left = entry.x - 320.0f + out, top = (entry.y - 240.0f) * scale;
                const uint32_t c = entry.color;
                tmb::twod::overlayBox(left, top, left + entry.w, top + entry.h * scale,
                                      (c >> 25 & 0x7Fu) | (c >> 17 & 0x7Fu) << 8 | (c >> 9 & 0x7Fu) << 16 | ((c & 0xFFu) + 1u) / 2u << 24);
                ++drawn;
                continue;
            }
            float size = entry.size;
            if (!(size > 0.0f))
                continue;
            if (size > 8.0f)
                size = 8.0f;
            std::string text = overlayFontChars(entry.text);
            if (text.size() > kOverlayMaxChars)
                text.resize(kOverlayMaxChars);
            if (text.empty())
                continue;
            const int32_t width = overlayFontWidth(size);
            const int32_t spacing = overlayFontSpacing(size);
            const int32_t advance = width + spacing;
            if (width <= 0 || spacing <= 0 || advance <= 0)
                continue;
            const long long total = static_cast<long long>(text.size() - 1u) * advance + width;
            long long xSub = std::llround(static_cast<double>(entry.x + out) * 16.0) +
                             (static_cast<long long>(viewW) - 640) * 8;
            if (entry.align == 1)
                xSub -= total / 2;
            else if (entry.align == 2)
                xSub -= total;
            const long long ySub = std::llround(static_cast<double>(entry.y) * 16.0 *
                                                (static_cast<double>(viewH) / 480.0));
            const auto clampI32 = [](long long v) -> int32_t
            {
                if (v < -2147483647LL)
                    return -2147483647;
                if (v > 2147483647LL)
                    return 2147483647;
                return static_cast<int32_t>(v);
            };
            guest.color((entry.color >> 24) & 0xFFu, (entry.color >> 16) & 0xFFu, (entry.color >> 8) & 0xFFu,
                        entry.color & 0xFFu);
            guest.sizes(size);
            guest.printAt(clampI32(xSub), clampI32(ySub), text);
            ++drawn;
        }
        if (drawn > 0u)
        {
            // Put the HUD font's record and the font packet state back as the game left them.
            std::memcpy(tmb::blocks::guestAt(rdram, kOverlayFontInfo + kOverlayFont * 0x20u, 0x20u), savedFont, 0x20u);
            guest.call(&fontSetColorGifTag__Fi_0x1c4118, kOverlayFontSetColorGifTag, {kOverlayFont});
            if (saveGp)
            {
                for (size_t i = 0; i < 6u; ++i)
                    setWord(rdram, gp + static_cast<uint32_t>(kOverlayGpFontOffsets[i]), savedGp[i]);
            }
        }
        tmb::twod::setOverlayText(false);
    }

    void onGameUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        drainMatchInput();
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_rdram = rdram;
        g_runtime = runtime;
        updateRelicVisualsLocked(rdram, ctx, runtime);
        if (g_game == 0u || g_pending.empty())
            return;
        processPendingLocked(rdram, ctx, runtime);
    }
}
