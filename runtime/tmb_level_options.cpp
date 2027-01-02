// Level options (REVIEW_9 part 4), from the research in docs/LEVEL_OPTIONS.md and decomp/src. Every option is off or
// as in retail until called; endMatch calls reset().
//
// Pedestrians (the player's own setting, for online and LAN matches only):
// - The player's wish (setPlayerPedestrians, from --pedestrians 0/1) is kept apart from the match switch; reset()
//   restores the wish, so it holds for each online/LAN match in a row. The options act only while tmb::rules::online()
//   is true: offline matches stay as in retail.
// - PedWorldManager::update (0x10d5b0) is skipped in a match while off, and active groups are deactivated once with
//   deactivateAllGroups (0x10dce0), so no AttractPed is spawned or left in the world. Attract mode (gameMode 0) keeps
//   the game's pedestrians.
// - Burning people: gameSpawnBurningMan (0x134bf8) and spawnBurningPed (0x134c50) do nothing while off, and
//   gameUpdateBurningMan (0x134ca8) terminates any burning man in use once (gameTerminateAllBurningMen 0x134d00).
// - PRISON's ElectrocutionPeds (Prison + 0xd4): startShocking (0x1592c8) does nothing and update (0x1592f0) is skipped
//   while off; their peds' drawMe is cleared (and put back when switched on again), the point light is destroyed and the
//   shock state/timer cleared.
//
// Traffic (the host's choice before startMatch):
// - TheGame::InitializeFodderCars (0x131600) takes the game's own zero-fodder branch: fodderCount (game + 0x1b3dc8) = 0,
//   maxNumFodder/newNumFodder/numHighwayFodder (0x4fbd80/84/88) = 0, firstFodderCar (game + 0x1b28e8) = 0; the
//   candidate cars stay unconverted (no SetFodderCar, so no fodderInit and no drawMe: none stands around). On FREE WAY
//   (level 2) TrafficDirector::init (0x18cd68) is called with no cars, as the game's mode-2 two-player branch does, so
//   the toll gates still work. The vehicle list (game + 0x1b3db4) and its cars' kinds are left as loaded: the cars are
//   still found at the same places by tmb::net::carAddress(slot) (its refreshCarPlacesLocked reads the list and takes
//   only kinds under 0x400, so traffic kinds 2000..2999 are ignored).
//
// Online start:
// - PRISON (level 3): after Prison::prisonInitAfter (0x157c58) has made the handles, nodes and db entries, and before
//   the first step, the docked state is written directly (the same end state as prisonUpdateDrawBridgeOpen's docking
//   branch): island height 0 and islandSpeed 0; state 3; first door, inner doors, side gates, guard gate, docked anims
//   and the two gates at their end pose (animationSetToEnd, paused); dockSwitchNode, doorSwitchNodes and
//   aiCarsSwitchNode on; HealthStands::prisonShipHasDocked (0x1375e8); healthStandCount = 0 and
//   Pickups::hidePickupsOutsideOfBoat(..., true); prisonUpdateTransitionPoints (0x158a00); the AI car slots 4+ as that
//   branch sets them, but not in an online/LAN match (tmb_net_hooks owns the cars there, bots included). At the end of
//   TheGame::InitAfterDbLoad (hierSetTraversalCallback, 0x1d4f40), after InitLevelObjectSound has reset it, the
//   docked sound flag sdata->gShipHasDocked is set (wind and fires) and Blimp::active is set (the docked state's
//   blimp). No TakeHit, DoEffect, sound, particle or score path is run.
#include "tmb_level_options.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"
#include "tmb_rules.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace tmb::level
{
    namespace
    {
        // Guest addresses and record offsets (decomp/src/records/*.h, docs/LEVEL_OPTIONS.md).
        constexpr uint32_t kGameMode = 0x001ae650u, kGameLevel = 0x001b3db0u;
        constexpr uint32_t kPedWorldManagerOffset = 0x0019e2d0u, kPedActiveGroupCount = 0x0000b934u;
        constexpr uint32_t kBurnMen = 0x001aace0u, kBurnManSize = 0x50u;
        constexpr uint32_t kVehicleKind = 0x20a8u, kVehicleCarId = 0x20a4u;
        constexpr uint32_t kFodderCount = 0x001b3dc8u, kFirstFodderCar = 0x001b28e8u;
        constexpr uint32_t kSdataMaxNumFodder = 0x004fbd80u, kSdataNewNumFodder = 0x004fbd84u, kSdataNumHighwayFodder = 0x004fbd88u;
        constexpr uint32_t kSdataGame = 0x004fad1cu, kSdataShipHasDocked = 0x004fae68u, kBlimpActive = 0x001aab14u;
        constexpr uint32_t kTrafficDirector = 0x00154e30u, kHighways = 0x0015057cu;
        constexpr uint32_t kPrisonOffset = 0x00162ee0u, kPrisonIsland = 0x0u, kPrisonIslandHeight = 0x14u;
        constexpr uint32_t kPrisonState = 0xf8u, kPrisonIslandSpeed = 0xfcu;
        constexpr uint32_t kPrisonDockSwitch = 0x4u, kPrisonAiCarsSwitch = 0x8u, kPrisonDoorSwitchA = 0xcu, kPrisonDoorSwitchB = 0x10u;
        constexpr uint32_t kPrisonFirstDoorAnim = 0x14u, kPrisonSideGatesAnim = 0x20u, kPrisonGuardGateAnim = 0x2cu,
                           kPrisonDockedAnim0 = 0x38u, kPrisonDockedAnim1 = 0x44u, kPrisonGateLeftAnim = 0x50u,
                           kPrisonGateRightAnim = 0x5cu, kPrisonInnerDoorAnims = 0x80u, kAnimHandleSize = 0xcu;
        constexpr int kPrisonInnerDoorAnimCount = 6;
        constexpr uint32_t kHealthStands = 0x0019e0c0u, kPickups = 0x0019be40u;
        constexpr uint32_t kAiCarCount = 0x001b3dc0u, kAiVehicles = 0x001b28c0u;
        constexpr uint32_t kPedestrianCs = 0x4u, kCsDrawMe = 0xcu;
        constexpr uint32_t kElectroState = 0xcu, kElectroLight = 0x10u, kElectroTimer = 0x14u, kElectroChairTimes = 0x18u;

        // g_pedestrians: this match's switch; g_playerPedestrians: the player's own wish (REVIEW_10 1). reset() puts
        // the match switch back to the wish, so the wish holds for each online or LAN match in a row.
        std::atomic<bool> g_pedestrians{true};
        std::atomic<bool> g_playerPedestrians{true};
        std::atomic<bool> g_traffic{true};
        std::atomic<bool> g_onlineStart{false};

        // Pedestrians are hidden only while a match runs under the online/LAN rules: offline stays as in retail.
        bool pedestriansOff()
        {
            return !g_pedestrians.load(std::memory_order_relaxed) && tmb::rules::online();
        }

        // PRISON electrocution peds hidden while pedestrians are off (game thread): their cs records, put back when on.
        uint32_t g_hiddenElectroCs[3] = {};
        bool g_hiddenElectro = false;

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
        uint8_t byte(const uint8_t *rdram, uint32_t address)
        {
            return *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1);
        }
        void setByte(uint8_t *rdram, uint32_t address, uint8_t value)
        {
            *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1) = value;
        }

        // Guest functions on a copy of the thread's context (same pattern as runtime/tmb_online_maps.cpp): guest code
        // there never leaves the override, so the calls finish before the next line here runs.
        struct Guest
        {
            uint8_t *rdram;
            PS2Runtime *rt;
            R5900Context copy;

            Guest(uint8_t *memory, const R5900Context *ctx, PS2Runtime *runtime) : rdram(memory), rt(runtime), copy(*ctx)
            {
                const uint32_t frame = (getRegU32(ctx, 29) - 0x400u) & ~0xFu;
                SET_GPR_U32(&copy, 29, frame);
                copy.cycleLimit = ~0ull;
                copy.leaving = 0;
                copy.pc = 0u;
            }
            void call(void (*fn)(uint8_t *, R5900Context *, Runtime *), uint32_t address, std::initializer_list<uint32_t> args)
            {
                static constexpr int kArgs[] = {4, 5, 6, 7, 8};
                int i = 0;
                for (const uint32_t a : args)
                    SET_GPR_U32(&copy, kArgs[i++], a);
                copy.pc = address;
                tmb::original(fn, rdram, &copy, rt);
            }
        };

        void returnToCaller(R5900Context *ctx)
        {
            ctx->pc = getRegU32(ctx, 31);
        }

        void setAnimationEnd(uint8_t *rdram, Guest &g, uint32_t handleAddress)
        {
            if (word(rdram, handleAddress) != 0u)
                g.call(&animationSetToEnd__FR11_animHandleb_0x1be468, 0x1be468u, {handleAddress, 1u});
        }

        void setSwitch(uint8_t *rdram, Guest &g, uint32_t node)
        {
            if (node != 0u)
                g.call(&hierSetSwitch__FP11_hierswitchi_0x1d4ff8, 0x1d4ff8u, {node, 1u});
        }

        // ---- Pedestrians ----

        void pedWorldUpdateOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t manager = getRegU32(ctx, 4);
            if (pedestriansOff() && manager != 0u)
            {
                const uint32_t game = manager - kPedWorldManagerOffset;
                // Attract mode and the menus (gameMode 0) keep the game's pedestrians.
                if (word(rdram, game + kGameMode) != 0u)
                {
                    if (word(rdram, manager + kPedActiveGroupCount) != 0u)
                    {
                        Guest g(rdram, ctx, runtime);
                        g.call(&deactivateAllGroups__15PedWorldManager_0x10dce0, 0x10dce0u, {manager});
                    }
                    returnToCaller(ctx);
                    return;
                }
            }
            tmb::original(update__15PedWorldManager_0x10d5b0, rdram, ctx, runtime);
        }

        void spawnBurningManOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (pedestriansOff())
            {
                returnToCaller(ctx);
                return;
            }
            tmb::original(gameSpawnBurningMan__7TheGameP7Vehicle_0x134bf8, rdram, ctx, runtime);
        }

        void spawnBurningPedOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (pedestriansOff())
            {
                returnToCaller(ctx);
                return;
            }
            tmb::original(spawnBurningPed__7TheGameP7VehicleP8_fvector_0x134c50, rdram, ctx, runtime);
        }

        void updateBurningManOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t game = getRegU32(ctx, 4);
            if (pedestriansOff())
            {
                bool any = false;
                for (uint32_t i = 0u; game != 0u && i < 3u; ++i)
                    if (word(rdram, game + kBurnMen + i * kBurnManSize) != 0u)
                    {
                        any = true;
                        break;
                    }
                if (any)
                {
                    Guest g(rdram, ctx, runtime);
                    g.call(&gameTerminateAllBurningMen__7TheGame_0x134d00, 0x134d00u, {game});
                }
                returnToCaller(ctx);
                return;
            }
            tmb::original(gameUpdateBurningMan__7TheGame_0x134ca8, rdram, ctx, runtime);
        }

        void startShockingOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (pedestriansOff())
            {
                setReturnS32(ctx, 0);
                returnToCaller(ctx);
                return;
            }
            tmb::original(startShocking__17ElectrocutionPeds_0x1592c8, rdram, ctx, runtime);
        }

        void hideElectrocutionPeds(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime, uint32_t self)
        {
            if (self == 0u)
                return;
            for (uint32_t i = 0u; i < 3u; ++i)
            {
                const uint32_t ped = word(rdram, self + 4u * i);
                if (ped == 0u)
                    continue;
                const uint32_t cs = word(rdram, ped + kPedestrianCs);
                if (cs == 0u)
                    continue;
                if (g_hiddenElectroCs[i] == 0u)
                    g_hiddenElectroCs[i] = cs;
                if (byte(rdram, cs + kCsDrawMe) != 0u)
                    setByte(rdram, cs + kCsDrawMe, 0u);
            }
            g_hiddenElectro = true;
            if (word(rdram, self + kElectroLight) != 0u)
            {
                Guest g(rdram, ctx, runtime);
                g.call(&cleanup__17ElectrocutionPeds_0x1598f0, 0x1598f0u, {self});
            }
            setWord(rdram, self + kElectroState, 0u);
            setWord(rdram, self + kElectroLight, 0u);
            setWord(rdram, self + kElectroTimer, 0u);
            for (uint32_t i = 0u; i < 3u; ++i)
                setWord(rdram, self + kElectroChairTimes + 4u * i, 0u);
        }

        void restoreElectrocutionPeds(uint8_t *rdram)
        {
            if (!g_hiddenElectro)
                return;
            for (uint32_t i = 0u; i < 3u; ++i)
            {
                if (g_hiddenElectroCs[i] != 0u)
                    setByte(rdram, g_hiddenElectroCs[i] + kCsDrawMe, 1u);
                g_hiddenElectroCs[i] = 0u;
            }
            g_hiddenElectro = false;
        }

        void electrocutionUpdateOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t self = getRegU32(ctx, 4);
            if (pedestriansOff())
            {
                hideElectrocutionPeds(rdram, ctx, runtime, self);
                returnToCaller(ctx);
                return;
            }
            restoreElectrocutionPeds(rdram);
            tmb::original(update__17ElectrocutionPeds_0x1592f0, rdram, ctx, runtime);
        }

        // ---- Traffic ----

        void initializeFodderCarsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_traffic.load(std::memory_order_relaxed))
            {
                tmb::original(InitializeFodderCars__7TheGame_0x131600, rdram, ctx, runtime);
                return;
            }
            const uint32_t game = getRegU32(ctx, 4);
            if (game != 0u)
            {
                // The game's zero-fodder branch: no candidate becomes a fodder car (no SetFodderCar: no fodderInit
                // and no cs drawMe, so nothing stands around), and the counts are zero.
                setWord(rdram, kSdataMaxNumFodder, 0u);
                setWord(rdram, kSdataNewNumFodder, 0u);
                setWord(rdram, kSdataNumHighwayFodder, 0u);
                setWord(rdram, game + kFodderCount, 0u);
                setWord(rdram, game + kFirstFodderCar, 0u);
                if (word(rdram, game + kGameLevel) == 2u)
                {
                    Guest g(rdram, ctx, runtime);
                    g.call(&init__15TrafficDirectorP7HighwayP7Vehiclei_0x18cd68, 0x18cd68u,
                           {game + kTrafficDirector, game + kHighways, 0u, 0u});
                }
            }
            returnToCaller(ctx);
        }

        // ---- Online start: PRISON ship docked ----

        void applyPrisonDocked(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime, uint32_t prison)
        {
            if (prison < kPrisonOffset)
                return;
            const uint32_t game = prison - kPrisonOffset;
            if (word(rdram, game + kGameLevel) != 3u)
                return;
            const uint32_t island = word(rdram, prison + kPrisonIsland);
            if (island == 0u)
                return;
            Guest g(rdram, ctx, runtime);
            // The island is down and stays there; the docked state is 3 (ship docked, bridge up).
            setWord(rdram, island + kPrisonIslandHeight, 0u);
            setWord(rdram, prison + kPrisonIslandSpeed, 0u);
            setWord(rdram, prison + kPrisonState, 3u);
            // Animations that finished by the time the ship docks rest at their end pose, paused: first door, side
            // gates, guard gate, the two docked anims, the two gates and the six inner doors. The bridges and the ramp
            // stay at the closed pose prisonInitAfter set (frame 1).
            const uint32_t endPoses[] = {kPrisonFirstDoorAnim, kPrisonSideGatesAnim, kPrisonGuardGateAnim, kPrisonDockedAnim0,
                                         kPrisonDockedAnim1, kPrisonGateLeftAnim, kPrisonGateRightAnim};
            for (const uint32_t offset : endPoses)
                setAnimationEnd(rdram, g, prison + offset);
            for (int i = 0; i < kPrisonInnerDoorAnimCount; ++i)
                setAnimationEnd(rdram, g, prison + kPrisonInnerDoorAnims + static_cast<uint32_t>(i) * kAnimHandleSize);
            // The bookkeeping prisonUpdateDrawBridgeOpen and state 3 do: pool of health stands, pickups outside the
            // boat hidden, switches on.
            g.call(&prisonShipHasDocked__12HealthStands_0x1375e8, 0x1375e8u, {game + kHealthStands});
            setWord(rdram, game + kHealthStands, 0u);
            g.call(&hidePickupsOutsideOfBoat__7Pickupsb_0x1564d0, 0x1564d0u, {game + kPickups, 1u});
            setSwitch(rdram, g, word(rdram, prison + kPrisonDockSwitch));
            setSwitch(rdram, g, word(rdram, prison + kPrisonDoorSwitchA));
            setSwitch(rdram, g, word(rdram, prison + kPrisonDoorSwitchB));
            // The level's paths for the docked state (with no AI cars in play this returns at once).
            g.call(&prisonUpdateTransitionPoints__6Prison_0x158a00, 0x158a00u, {prison});
            // The AI car slots 4+ as the docking branch sets them, only when the game mode uses AI cars and some are
            // in play, and not in an online/LAN match: there tmb_net_hooks sets up the cars (bots included).
            if (word(rdram, game + kGameMode) != 0u && !tmb::rules::online())
            {
                const uint32_t aiCount = word(rdram, game + kAiCarCount);
                if (aiCount == 4u)
                {
                    uint32_t slot = 4u;
                    for (;;)
                    {
                        if (slot >= 10u)
                        {
                            setWord(rdram, game + kAiCarCount, slot);
                            break;
                        }
                        const uint32_t car = word(rdram, game + kAiVehicles + 4u * slot);
                        if (car == 0u)
                        {
                            setWord(rdram, game + kAiCarCount, slot);
                            break;
                        }
                        g.call(&SetAICar__7TheGameiii_0x131360, 0x131360u,
                               {game, slot, word(rdram, car + kVehicleKind), word(rdram, car + kVehicleCarId)});
                        ++slot;
                    }
                }
                else if (aiCount > 4u)
                {
                    for (uint32_t slot = 4u; slot < aiCount && slot < 10u; ++slot)
                    {
                        const uint32_t car = word(rdram, game + kAiVehicles + 4u * slot);
                        if (car != 0u)
                            g.call(&vehicleEnable__7Vehicle12VehicleTypes_0x1a3b98, 0x1a3b98u, {car, 2u});
                    }
                }
            }
            setSwitch(rdram, g, word(rdram, prison + kPrisonAiCarsSwitch));
        }

        void prisonInitAfterOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // A new level's PRISON setup makes new ElectrocutionPeds handles: forget any hidden ones of the last load.
            g_hiddenElectro = false;
            for (uint32_t &cs : g_hiddenElectroCs)
                cs = 0u;
            if (!g_onlineStart.load(std::memory_order_relaxed))
            {
                tmb::original(prisonInitAfter__6Prison_0x157c58, rdram, ctx, runtime);
                return;
            }
            const uint32_t prison = getRegU32(ctx, 4);
            // Run the game's level setup whole on a context of our own, so the docked state goes in before the first step.
            R5900Context copy = *ctx;
            const uint32_t frame = (getRegU32(ctx, 29) - 0x400u) & ~0xFu;
            SET_GPR_U32(&copy, 29, frame);
            copy.cycleLimit = ~0ull;
            copy.leaving = 0;
            copy.pc = 0x157c58u;
            tmb::original(prisonInitAfter__6Prison_0x157c58, rdram, &copy, runtime);
            applyPrisonDocked(rdram, ctx, runtime, prison);
            returnToCaller(ctx);
        }

        // TheGame::InitAfterDbLoad ends with a tail jump to hierSetTraversalCallback (0x1d4f40), after
        // InitLevelObjectSound ran and reset gShipHasDocked. For the docked PRISON start, set the docked level sound
        // flag (wind and fires) and the blimp as the state the intro leaves behind.
        void hierSetTraversalCallbackOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            R5900Context copy = *ctx;
            copy.pc = 0x1d4f40u;
            copy.leaving = 0;
            copy.cycleLimit = ~0ull;
            tmb::original(hierSetTraversalCallback__FPFP3_csP11_hierobjectPA3_fP8_fvector_v_0x1d4f40, rdram, &copy, runtime);
            if (g_onlineStart.load(std::memory_order_relaxed))
            {
                const uint32_t game = word(rdram, kSdataGame);
                if (game != 0u && word(rdram, game + kGameLevel) == 3u)
                {
                    setWord(rdram, kSdataShipHasDocked, 1u);
                    setWord(rdram, game + kBlimpActive, 1u);
                }
            }
            returnToCaller(ctx);
        }
    }

    void install(tmb::Registry &runtime)
    {
        runtime.registerFunction(0x0010d5b0u, &pedWorldUpdateOverride);       // PedWorldManager::update
        runtime.registerFunction(0x00134bf8u, &spawnBurningManOverride);      // TheGame::gameSpawnBurningMan
        runtime.registerFunction(0x00134c50u, &spawnBurningPedOverride);      // TheGame::spawnBurningPed
        runtime.registerFunction(0x00134ca8u, &updateBurningManOverride);     // TheGame::gameUpdateBurningMan
        runtime.registerFunction(0x001592c8u, &startShockingOverride);        // ElectrocutionPeds::startShocking
        runtime.registerFunction(0x001592f0u, &electrocutionUpdateOverride);  // ElectrocutionPeds::update
        runtime.registerFunction(0x00131600u, &initializeFodderCarsOverride); // TheGame::InitializeFodderCars
        runtime.registerFunction(0x00157c58u, &prisonInitAfterOverride);      // Prison::prisonInitAfter
        runtime.registerFunction(0x001d4f40u, &hierSetTraversalCallbackOverride); // hierSetTraversalCallback (end of InitAfterDbLoad)
    }

    void setPedestrians(bool on) { g_pedestrians.store(on, std::memory_order_relaxed); }
    void setPlayerPedestrians(bool on)
    {
        g_playerPedestrians.store(on, std::memory_order_relaxed);
        g_pedestrians.store(on, std::memory_order_relaxed);
    }
    void setTraffic(bool on) { g_traffic.store(on, std::memory_order_relaxed); }
    void setOnlineStart(bool on) { g_onlineStart.store(on, std::memory_order_relaxed); }

    void reset()
    {
        // Back to the player's wish: a match switch set for one match does not stick, and the wish applies to the next
        // online or LAN match too (net/bridge.cpp calls reset() at the end of every match).
        g_pedestrians.store(g_playerPedestrians.load(std::memory_order_relaxed), std::memory_order_relaxed);
        g_traffic.store(true, std::memory_order_relaxed);
        g_onlineStart.store(false, std::memory_order_relaxed);
    }
}
