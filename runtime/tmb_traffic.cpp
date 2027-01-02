// Traffic sync, the game's side (REVIEW_10 part 4). All of it is off (Role::Off) until the net layer calls
// setRole(). The paper, the addresses and the byte cost are in docs/TRAFFIC_SYNC.md.
//
// Hooks (all registered here; the markers are in decomp/src):
// - TheGame::gameUpdateFodderFlags (0x133420): runs every unpaused game update. Keeps the guest memory pointer and
//   runs the queued apply* actions on a context of our own, then the game's function (last call).
// - Vehicle::fodderUpdateInputs (0x12b560) and Vehicle::highwayFodderUpdateInputs (0x12af88): the game calls them
//   in Vehicle::vehicleUpdate for every live traffic car (state 3). Guest: the game's AI is skipped and the host's
//   interpolated pose is written in its place. Host: a migrated car's FodderDriver is put back on the road first.
// - Vehicle::fodderTakeHit (0x12ba78): the game's hit entry for traffic cars (Interactives DispatchHit type 2).
//   Guest: the local hit is refused and reported as a request. Host: reported and then applied by the game.
// - Vehicle::fodderRespawn (0x12b418): Host: the game's respawn as in retail. Guest: nothing (no respawn of its
//   own). Role::Off: exactly the rule of tmb_net_hooks.cpp (nothing while tmb::rules::online()).
// - HighwayDirector::spawn (0x18e768): Guest: no spawn of its own (returns 0). Otherwise the game's function.
//
// The originals called on a context of our own never leave a checkpoint (BozoEngine kernel.md 3b; the same pattern
// as runtime/tmb_level_options.cpp and tmb_net_hooks.cpp's callWhole). tmb::original on the thread's own context
// is always the last statement of its override (docs/LEAVING_OVERRIDES.md).
#include "tmb_traffic.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"
#include "tmb_rules.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

namespace tmb::traffic
{
    namespace
    {
        // Guest addresses and record offsets (decomp/src/records/TheGame.h, Vehicle.h, docs/LEVEL_OPTIONS.md).
        constexpr uint32_t kSdataGame = 0x004fad1cu, kSdataMaxNumFodder = 0x004fbd80u;
        constexpr uint32_t kFodderPoints = 0x004fa9a4u; // sdata->FodderDriver_s_points: the AttractorPoints record
        constexpr uint32_t kFirstFodderCar = 0x001b28e8u, kFodderCount = 0x001b3dc8u, kVehicleCount = 0x001b3db4u;
        constexpr uint32_t kVehicleStride = 0x2d00u;
        constexpr int kMostFodder = 33;
        // Vehicle fields (decomp/src/records/Vehicle.h; the same numbers as runtime/tmb_net_hooks.cpp).
        constexpr uint32_t kPosition = 0x1d0u, kVelocity = 0x1e0u, kSpeed = 0x2c4u, kAbsSpeed = 0x2d4u;
        constexpr uint32_t kMaxHealth = 0x3f0u, kHealth = 0x3f4u, kDead = 0x475u;
        constexpr uint32_t kState = 0x580u, kHighwayDriver = 0x200cu, kFodderDriver = 0x2010u, kCs = 0x2018u;
        constexpr uint32_t kLightState = 0x2090u, kKind = 0x20a8u, kCarSlot = 0x20b8u, kBraking = 0x212cu;
        constexpr uint32_t kCsPosition = 0x10u, kCsYaw = 0x68u;
        // FodderDriver (decomp/src/records/FodderDriver.h).
        constexpr uint32_t kDVehicle = 0x0u, kDCs = 0x4u, kDActive = 0x8u, kDCurrent = 0x10u, kDNext = 0x14u,
                           kDAfter = 0x18u, kDLaneStart = 0x20u, kDLaneDir = 0x40u, kDLaneLength = 0x4cu,
                           kDNextDir = 0x50u, kDNextDirLength = 0x5cu, kDAfterDir = 0x60u, kDAfterDirLength = 0x6cu;
        // AttractPoint and AttractorPoints (decomp/src/records/AttractPoint.h, AttractorPoints.h).
        constexpr uint32_t kPointSize = 0x20u, kPointLinks = 0x10u, kPointLinkCount = 0x1eu;
        constexpr uint32_t kPointsArray = 0x0u, kPointsNum = 0x248u;
        constexpr uint32_t kMaxSpan = 60u; // largest interpolation span in 1/60 s steps

        std::atomic<Role> g_role{Role::Off};
        std::recursive_mutex g_mutex;
        uint8_t *g_rdram = nullptr;
        PS2Runtime *g_runtime = nullptr;
        uint64_t g_step = 0;

        // Guest interpolation for one car: from where the car was at the update to the host's state, in `span`
        // steps of 1/60 s (t counts 0..span). `applied` is the pose written last.
        struct CarClock
        {
            bool have = false;
            State from{}, to{}, applied{};
            uint32_t span = 1u, t = 0u;
            uint64_t lastStep = 0;
        };
        CarClock g_clock[kMostFodder];
        bool g_seen[kMostFodder] = {};
        bool g_wasAlive[kMostFodder] = {};
        bool g_reseat[kMostFodder] = {};

        struct Pending
        {
            enum class Type : uint8_t { Hit, Wreck, Rise, Fall, ComeBack } type = Type::Hit;
            int ordinal = -1;
            int damage = 0;
            int from = 0;
            State state{};
        };
        std::deque<Pending> g_pending;

        constexpr size_t kMostEvents = 256;
        std::deque<Event> g_events;
        std::function<void(const Event &)> g_callback;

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
        float flt(const uint8_t *rdram, uint32_t address)
        {
            float value;
            std::memcpy(&value, tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), 4);
            return value;
        }
        void setFlt(uint8_t *rdram, uint32_t address, float value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), &value, 4);
        }
        uint8_t byte(const uint8_t *rdram, uint32_t address)
        {
            return *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1);
        }

        void returnToCaller(R5900Context *ctx)
        {
            ctx->pc = getRegU32(ctx, 31);
        }

        // Guest code on a context of our own: it never leaves a checkpoint, so the calls finish before the next
        // line here runs (the pattern of runtime/tmb_level_options.cpp).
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

        // The traffic table: the cars FirstFodderCar .. maxNumFodder of TheGame::InitializeFodderCars.
        struct Table
        {
            uint32_t game = 0u, first = 0u;
            int count = 0;
        };

        bool table(const uint8_t *rdram, Table &t)
        {
            t = Table{};
            if (rdram == nullptr)
                return false;
            const uint32_t game = word(rdram, kSdataGame);
            if (game == 0u)
                return false;
            const uint32_t first = word(rdram, game + kFirstFodderCar);
            if (first < game || ((first - game) % kVehicleStride) != 0u)
                return false;
            const uint32_t placed = word(rdram, kSdataMaxNumFodder);
            const uint32_t live = word(rdram, game + kFodderCount);
            int n = static_cast<int>(std::min<uint32_t>(placed, static_cast<uint32_t>(kMostFodder)));
            if (n == 0 && live > 0u)
                n = static_cast<int>(std::min<uint32_t>(live, static_cast<uint32_t>(kMostFodder)));
            if (n <= 0)
                return false;
            const uint32_t vehicles = word(rdram, game + kVehicleCount);
            const uint32_t room = vehicles > static_cast<uint32_t>((first - game) / kVehicleStride)
                                      ? vehicles - static_cast<uint32_t>((first - game) / kVehicleStride)
                                      : 0u;
            n = std::min(n, static_cast<int>(std::min<uint32_t>(room, static_cast<uint32_t>(kMostFodder))));
            if (n <= 0)
                return false;
            t.game = game;
            t.first = first;
            t.count = n;
            return true;
        }

        uint32_t vehicleOf(const Table &t, int ordinal)
        {
            return t.first + static_cast<uint32_t>(ordinal) * kVehicleStride;
        }

        int ordinalOf(const uint8_t *rdram, uint32_t vehicle)
        {
            Table t;
            if (!table(rdram, t) || vehicle < t.first)
                return -1;
            const uint32_t offset = vehicle - t.first;
            if (offset % kVehicleStride != 0u)
                return -1;
            const uint32_t ordinal = offset / kVehicleStride;
            return ordinal < static_cast<uint32_t>(t.count) ? static_cast<int>(ordinal) : -1;
        }

        bool readLocked(const uint8_t *rdram, const Table &t, int ordinal, State &s)
        {
            if (ordinal < 0 || ordinal >= t.count)
                return false;
            const uint32_t v = vehicleOf(t, ordinal);
            const uint32_t cs = word(rdram, v + kCs);
            s = State{};
            s.ordinal = ordinal;
            s.id = static_cast<int32_t>(word(rdram, v + kCarSlot));
            s.kind = word(rdram, v + kKind);
            s.x = flt(rdram, v + kPosition);
            s.y = flt(rdram, v + kPosition + 4u);
            s.z = flt(rdram, v + kPosition + 8u);
            s.heading = cs != 0u ? flt(rdram, cs + kCsYaw) : 0.0f;
            s.speed = flt(rdram, v + kSpeed);
            s.health = flt(rdram, v + kHealth);
            s.maxHealth = flt(rdram, v + kMaxHealth);
            s.dead = byte(rdram, v + kDead);
            s.state = static_cast<uint8_t>(std::min<uint32_t>(word(rdram, v + kState), 255u));
            s.alive = s.state == 3u && s.dead == 0u ? 1u : 0u;
            s.highway = word(rdram, v + kHighwayDriver) != 0u ? 1u : 0u;
            s.lightState = byte(rdram, v + kLightState);
            s.braking = byte(rdram, v + kBraking);
            return true;
        }

        void writePlace(uint8_t *rdram, uint32_t v, float x, float y, float z)
        {
            setFlt(rdram, v + kPosition, x);
            setFlt(rdram, v + kPosition + 4u, y);
            setFlt(rdram, v + kPosition + 8u, z);
            const uint32_t cs = word(rdram, v + kCs);
            if (cs != 0u)
            {
                setFlt(rdram, cs + kCsPosition, x);
                setFlt(rdram, cs + kCsPosition + 4u, y);
                setFlt(rdram, cs + kCsPosition + 8u, z);
            }
        }

        void writeHeading(uint8_t *rdram, uint32_t v, float heading)
        {
            const uint32_t cs = word(rdram, v + kCs);
            if (cs != 0u)
                setFlt(rdram, cs + kCsYaw, heading);
        }

        void writeSpeed(uint8_t *rdram, uint32_t v, float speed)
        {
            setFlt(rdram, v + kSpeed, speed);
            setFlt(rdram, v + kAbsSpeed, std::fabs(speed));
        }

        void writeHealth(uint8_t *rdram, uint32_t v, float health)
        {
            const float maxHealth = flt(rdram, v + kMaxHealth);
            setFlt(rdram, v + kHealth, maxHealth > 0.0f ? std::clamp(health, 0.0f, maxHealth) : std::max(0.0f, health));
        }

        void writePose(uint8_t *rdram, uint32_t v, const State &s)
        {
            writePlace(rdram, v, s.x, s.y, s.z);
            writeHeading(rdram, v, s.heading);
            writeSpeed(rdram, v, s.speed);
        }

        void writeState(uint8_t *rdram, uint32_t v, const State &s)
        {
            writePose(rdram, v, s);
            if (s.health > 0.0f)
                writeHealth(rdram, v, s.health);
        }

        float shortestAngle(float a)
        {
            if (!std::isfinite(a))
                return 0.0f;
            constexpr float kTwoPi = 6.2831855f;
            a = std::fmod(a, kTwoPi);
            if (a > 3.14159265f)
                a -= kTwoPi;
            else if (a < -3.14159265f)
                a += kTwoPi;
            return a;
        }

        void emitLocked(const Event &e)
        {
            if (g_callback)
            {
                const std::function<void(const Event &)> callback = g_callback;
                callback(e);
            }
            else
            {
                if (g_events.size() >= kMostEvents)
                    g_events.pop_front();
                g_events.push_back(e);
            }
        }

        Event eventOf(EventType type, const State &s, uint64_t step)
        {
            Event e;
            e.type = type;
            e.ordinal = s.ordinal;
            e.id = s.id;
            e.x = s.x;
            e.y = s.y;
            e.z = s.z;
            e.health = s.health;
            e.step = step;
            return e;
        }

        // Runs the queued apply* actions through the game's own code on contexts of our own (next game update).
        void flushPendingLocked(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime, const Table &t)
        {
            while (!g_pending.empty())
            {
                const Pending p = g_pending.front();
                g_pending.pop_front();
                if (p.ordinal < 0 || p.ordinal >= t.count)
                    continue;
                const uint32_t v = vehicleOf(t, p.ordinal);
                Guest g(rdram, ctx, runtime);
                switch (p.type)
                {
                case Pending::Type::Hit:
                case Pending::Type::Wreck:
                {
                    State before;
                    readLocked(rdram, t, p.ordinal, before);
                    int damage = p.damage;
                    if (p.type == Pending::Type::Wreck)
                    {
                        if (before.alive == 0u)
                            break; // already wrecked or off the road: no second explosion
                        damage = static_cast<int>(std::max(0.0f, before.health)) + 1000;
                    }
                    if (damage < 0)
                        damage = 0;
                    const uint32_t at = v + kPosition;
                    g.call(&fodderTakeHit__7VehicleP8_fvectorii_0x12ba78, 0x12ba78u,
                           {v, at, static_cast<uint32_t>(damage), static_cast<uint32_t>(p.from)});
                    if (g_role.load(std::memory_order_relaxed) == Role::Host)
                    {
                        Event e = eventOf(EventType::Hit, before, g_step);
                        e.damage = static_cast<float>(damage);
                        e.from = p.from;
                        e.applied = 1u;
                        emitLocked(e);
                    }
                    break;
                }
                case Pending::Type::Rise:
                    g.call(&vehicleEnable__7Vehicle12VehicleTypes_0x1a3b98, 0x1a3b98u, {v, 3u});
                    g.call(&vehicleResetStrength__7Vehicle_0x1aee40, 0x1aee40u, {v});
                    break;
                case Pending::Type::Fall:
                    g.call(&vehicleDisable__7Vehicle_0x1a3bf8, 0x1a3bf8u, {v});
                    break;
                case Pending::Type::ComeBack:
                    g.call(&vehicleEnable__7Vehicle12VehicleTypes_0x1a3b98, 0x1a3b98u, {v, 3u});
                    g.call(&vehicleResetStrength__7Vehicle_0x1aee40, 0x1aee40u, {v});
                    writeState(rdram, v, p.state);
                    if (g_role.load(std::memory_order_relaxed) == Role::Guest)
                    {
                        // Already at the host's come-back place: the next guest step holds it (no glide from the
                        // old wreck or disabled spot).
                        CarClock &c = g_clock[p.ordinal];
                        c.from = c.to = c.applied = p.state;
                        c.span = 1u;
                        c.t = 1u;
                        c.have = true;
                        c.lastStep = g_step;
                    }
                    break;
                }
            }
        }

        // Guest: starts a new target for one car, from where the car stands now to the host's state in `span`
        // simulation steps (the host steps since the last update, 1..60).
        void guestTargetLocked(const uint8_t *rdram, const Table &t, int ordinal, const State &state, uint64_t step)
        {
            CarClock &c = g_clock[ordinal];
            State current;
            if (!readLocked(rdram, t, ordinal, current))
                return;
            uint32_t span = 1u;
            if (c.have && step > c.lastStep)
                span = static_cast<uint32_t>(std::min<uint64_t>(step - c.lastStep, kMaxSpan));
            c.from = current;
            c.to = state;
            c.span = std::max<uint32_t>(span, 1u);
            c.t = 0u;
            c.have = true;
            c.lastStep = step;
        }

        // Guest: one simulation step of the interpolation, written into the game's car.
        void guestApplyLocked(uint8_t *rdram, uint32_t v, int ordinal)
        {
            CarClock &c = g_clock[ordinal];
            if (!c.have)
                return;
            if (c.t < c.span)
                ++c.t;
            const float a = static_cast<float>(c.t) / static_cast<float>(c.span);
            State s = c.from;
            s.x = c.from.x + (c.to.x - c.from.x) * a;
            s.y = c.from.y + (c.to.y - c.from.y) * a;
            s.z = c.from.z + (c.to.z - c.from.z) * a;
            s.heading = c.from.heading + shortestAngle(c.to.heading - c.from.heading) * a;
            s.speed = c.from.speed + (c.to.speed - c.from.speed) * a;
            c.applied = s;
            writePose(rdram, v, s);
        }

        // Guest: the pad bytes are saved and cleared by the game's own code, then the interpolated pose is written.
        // The caller returns to its caller without the game's AI.
        void guestInputs(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t vehicle, int ordinal)
        {
            {
                Guest g(rdram, ctx, runtime);
                g.call(&vehicleSaveAndClearPadFlags__7Vehicle_0x1af010, 0x1af010u, {vehicle});
            }
            std::lock_guard<std::recursive_mutex> lock(g_mutex);
            g_rdram = rdram;
            g_runtime = runtime;
            guestApplyLocked(rdram, vehicle, ordinal);
        }

        // Host after a guest was promoted: puts the car's FodderDriver back on the street path at the car's place,
        // with no teleport: the current point is the nearest path point, the next one is the best forward link, the
        // lane starts at the car's own position (computeLane), and the driver joins the point (reattach). The game's
        // own updateSteering then steers from there.
        void reseatStreet(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t vehicle)
        {
            const uint32_t driver = word(rdram, vehicle + kFodderDriver);
            const uint32_t pointsRecord = word(rdram, kFodderPoints);
            if (driver == 0u || pointsRecord == 0u)
                return;
            const uint32_t points = word(rdram, pointsRecord + kPointsArray);
            const uint32_t count = word(rdram, pointsRecord + kPointsNum);
            if (points == 0u || count == 0u || count > 4096u)
                return;
            const float px = flt(rdram, vehicle + kPosition), py = flt(rdram, vehicle + kPosition + 4u),
                        pz = flt(rdram, vehicle + kPosition + 8u);
            auto dist2 = [&](uint32_t point) {
                const float dx = flt(rdram, point) - px, dz = flt(rdram, point + 8u) - pz;
                return dx * dx + dz * dz;
            };
            uint32_t current = 0u;
            float best = 1e30f;
            for (uint32_t i = 0u; i < count; ++i)
            {
                const uint32_t point = points + i * kPointSize;
                const float d = dist2(point);
                if (d < best)
                {
                    best = d;
                    current = point;
                }
            }
            if (current == 0u)
                return;
            const float vx = flt(rdram, vehicle + kVelocity), vz = flt(rdram, vehicle + kVelocity + 8u);
            auto forwardLink = [&](uint32_t from, uint32_t &to) {
                to = 0u;
                const int32_t links = static_cast<int32_t>(byte(rdram, from + kPointLinkCount));
                const uint32_t linkCount = links > 0 && links <= 6 ? static_cast<uint32_t>(links) : 0u;
                float bestDot = -1e30f;
                for (uint32_t i = 0u; i < linkCount; ++i)
                {
                    int16_t index;
                    std::memcpy(&index, tmb::blocks::guestAt(rdram, (from + kPointLinks + 2u * i) & 0x1FFFFFFu, 2), 2);
                    if (index < 0 || static_cast<uint32_t>(index) >= count)
                        continue;
                    const uint32_t link = points + static_cast<uint32_t>(index) * kPointSize;
                    if (link == from)
                        continue;
                    const float dx = flt(rdram, link) - flt(rdram, from), dz = flt(rdram, link + 8u) - flt(rdram, from + 8u);
                    const float dot = dx * vx + dz * vz;
                    if (dot > bestDot)
                    {
                        bestDot = dot;
                        to = link;
                    }
                }
                if (to == 0u)
                    to = from;
            };
            uint32_t next = 0u, after = 0u;
            forwardLink(current, next);
            forwardLink(next, after);
            setWord(rdram, driver + kDVehicle, vehicle);
            setWord(rdram, driver + kDCs, word(rdram, vehicle + kCs));
            setWord(rdram, driver + kDActive, 1u);
            setWord(rdram, driver + kDCurrent, current);
            setWord(rdram, driver + kDNext, next);
            setWord(rdram, driver + kDAfter, after);
            auto direction = [&](uint32_t to, uint32_t from, uint32_t dirAt, uint32_t lengthAt) {
                float dx = flt(rdram, to) - flt(rdram, from), dy = flt(rdram, to + 4u) - flt(rdram, from + 4u),
                      dz = flt(rdram, to + 8u) - flt(rdram, from + 8u);
                const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (length > 1e-6f)
                {
                    dx /= length, dy /= length, dz /= length;
                }
                else
                {
                    dx = dy = dz = 0.0f;
                }
                setFlt(rdram, driver + dirAt, dx);
                setFlt(rdram, driver + dirAt + 4u, dy);
                setFlt(rdram, driver + dirAt + 8u, dz);
                setFlt(rdram, driver + lengthAt, length);
            };
            direction(next, current, kDNextDir, kDNextDirLength);
            direction(after, next, kDAfterDir, kDAfterDirLength);
            setFlt(rdram, driver + kDLaneStart, px);
            setFlt(rdram, driver + kDLaneStart + 4u, py);
            setFlt(rdram, driver + kDLaneStart + 8u, pz);
            Guest g(rdram, ctx, runtime);
            g.call(&computeLane__12FodderDriver_0x12cc08, 0x12cc08u, {driver});
            g.call(&reattach__12FodderDriverP12AttractPoint_0x12c540, 0x12c540u, {driver, current});
            (void)kDLaneDir;
            (void)kDLaneLength;
        }

        // ---- the hooks ----

        // TheGame::gameUpdateFodderFlags: the per-frame service point (a real game context every update). Queued
        // apply* actions run here, then the game's own function (last statement: it may leave at a checkpoint).
        void fodderFlagsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::recursive_mutex> lock(g_mutex);
                g_rdram = rdram;
                g_runtime = runtime;
                if (g_role.load(std::memory_order_relaxed) != Role::Off && !g_pending.empty())
                {
                    Table t;
                    if (table(rdram, t))
                        flushPendingLocked(rdram, ctx, runtime, t);
                }
            }
            tmb::original(gameUpdateFodderFlags__7TheGame_0x133420, rdram, ctx, runtime);
        }

        // Common front of the two input hooks: Off and non-traffic cars go straight to the game's function.
        // Returns true when the guest path already returned to the caller.
        bool trafficInputs(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, bool highway)
        {
            const Role role = g_role.load(std::memory_order_relaxed);
            if (role != Role::Off)
            {
                const uint32_t vehicle = getRegU32(ctx, 4);
                int ordinal;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_mutex);
                    g_rdram = rdram;
                    g_runtime = runtime;
                    ordinal = ordinalOf(rdram, vehicle);
                }
                if (ordinal >= 0)
                {
                    if (role == Role::Guest)
                    {
                        guestInputs(rdram, ctx, runtime, vehicle, ordinal);
                        returnToCaller(ctx);
                        return true;
                    }
                    bool reseat = false;
                    {
                        std::lock_guard<std::recursive_mutex> lock(g_mutex);
                        if (g_reseat[ordinal])
                        {
                            g_reseat[ordinal] = false;
                            reseat = !highway && word(rdram, vehicle + kFodderDriver) != 0u;
                        }
                    }
                    if (reseat)
                        reseatStreet(rdram, ctx, runtime, vehicle);
                }
            }
            return false;
        }

        void fodderUpdateInputsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (trafficInputs(rdram, ctx, runtime, false))
                return;
            tmb::original(fodderUpdateInputs__7Vehicle_0x12b560, rdram, ctx, runtime);
        }

        void highwayFodderUpdateInputsOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (trafficInputs(rdram, ctx, runtime, true))
                return;
            tmb::original(highwayFodderUpdateInputs__7Vehicle_0x12af88, rdram, ctx, runtime);
        }

        // Vehicle::fodderTakeHit: the game's hit entry for a traffic car (Interactives DispatchHit type 2).
        void fodderTakeHitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const Role role = g_role.load(std::memory_order_relaxed);
            if (role != Role::Off)
            {
                const uint32_t vehicle = getRegU32(ctx, 4);
                const uint32_t at = getRegU32(ctx, 5);
                const int damage = static_cast<int32_t>(getRegU32(ctx, 6));
                const int from = static_cast<int32_t>(getRegU32(ctx, 7));
                {
                    std::lock_guard<std::recursive_mutex> lock(g_mutex);
                    g_rdram = rdram;
                    g_runtime = runtime;
                    const int ordinal = ordinalOf(rdram, vehicle);
                    if (ordinal >= 0)
                    {
                        Table t;
                        State s;
                        if (table(rdram, t) && readLocked(rdram, t, ordinal, s))
                        {
                            Event e = eventOf(EventType::Hit, s, g_step);
                            e.damage = static_cast<float>(damage);
                            e.from = from;
                            e.health = s.health;
                            if (at != 0u)
                            {
                                e.x = flt(rdram, at);
                                e.y = flt(rdram, at + 4u);
                                e.z = flt(rdram, at + 8u);
                            }
                            if (role == Role::Guest)
                            {
                                // Refused here: the host decides. The net layer sends this request and applies the
                                // host's answer with applyHit / wreck.
                                e.applied = 0u;
                                emitLocked(e);
                                returnToCaller(ctx);
                                return;
                            }
                            e.applied = 1u;
                            emitLocked(e);
                            tmb::original(fodderTakeHit__7VehicleP8_fvectorii_0x12ba78, rdram, ctx, runtime);
                            return;
                        }
                    }
                }
            }
            tmb::original(fodderTakeHit__7VehicleP8_fvectorii_0x12ba78, rdram, ctx, runtime);
        }

        // Vehicle::fodderRespawn: Host runs the game's respawn; Guest never respawns on its own; Off keeps the
        // online rule of tmb_net_hooks.cpp.
        void fodderRespawnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const Role role = g_role.load(std::memory_order_relaxed);
            if (role == Role::Guest)
            {
                returnToCaller(ctx);
                return;
            }
            if (role == Role::Host)
            {
                tmb::original(fodderRespawn__7Vehicle_0x12b418, rdram, ctx, runtime);
                return;
            }
            if (tmb::rules::online())
            {
                returnToCaller(ctx);
                return;
            }
            tmb::original(fodderRespawn__7Vehicle_0x12b418, rdram, ctx, runtime);
        }

        // HighwayDirector::spawn: Guest has no highway spawn of its own (the host's CameBack events bring the FREE
        // WAY cars on the road). Every other role runs the game's own function.
        void highwaySpawnOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_role.load(std::memory_order_relaxed) == Role::Guest)
            {
                setReturnS32(ctx, 0);
                returnToCaller(ctx);
                return;
            }
            tmb::original(spawn__15HighwayDirectorPQ27Highway8Waypoint_0x18e768, rdram, ctx, runtime);
        }
    }

    void install(tmb::Registry &runtime)
    {
        runtime.registerFunction(0x00133420u, &fodderFlagsOverride);             // TheGame::gameUpdateFodderFlags
        runtime.registerFunction(0x0012b560u, &fodderUpdateInputsOverride);      // Vehicle::fodderUpdateInputs
        runtime.registerFunction(0x0012af88u, &highwayFodderUpdateInputsOverride); // Vehicle::highwayFodderUpdateInputs
        runtime.registerFunction(0x0012ba78u, &fodderTakeHitOverride);           // Vehicle::fodderTakeHit
        runtime.registerFunction(0x0012b418u, &fodderRespawnOverride);           // Vehicle::fodderRespawn
        runtime.registerFunction(0x0018e768u, &highwaySpawnOverride);            // HighwayDirector::spawn
    }

    // ---- reading ----

    int count()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        return table(g_rdram, t) ? t.count : 0;
    }

    int liveCount()
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (!table(g_rdram, t))
            return 0;
        return static_cast<int>(std::min<uint32_t>(word(g_rdram, t.game + kFodderCount), static_cast<uint32_t>(t.count)));
    }

    bool getCar(int ordinal, State &out)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        return table(g_rdram, t) && readLocked(g_rdram, t, ordinal, out);
    }

    bool getCarById(int id, State &out)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (!table(g_rdram, t))
            return false;
        for (int i = 0; i < t.count; ++i)
        {
            State s;
            if (readLocked(g_rdram, t, i, s) && s.id == id)
            {
                out = s;
                return true;
            }
        }
        return false;
    }

    int idOf(int ordinal)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        State s;
        return table(g_rdram, t) && readLocked(g_rdram, t, ordinal, s) ? s.id : -1;
    }

    int ordinalOfId(int id)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (!table(g_rdram, t))
            return -1;
        for (int i = 0; i < t.count; ++i)
        {
            State s;
            if (readLocked(g_rdram, t, i, s) && s.id == id)
                return i;
        }
        return -1;
    }

    // ---- writing (direct words; the game thread, outside a step) ----

    namespace
    {
        bool carForWriteLocked(int ordinal, uint32_t &v)
        {
            if (g_role.load(std::memory_order_relaxed) == Role::Off)
                return false;
            Table t;
            if (!table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
                return false;
            v = vehicleOf(t, ordinal);
            return true;
        }
    }

    bool setPlace(int ordinal, float x, float y, float z)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
        writePlace(g_rdram, v, x, y, z);
        return true;
    }

    bool setHeading(int ordinal, float heading)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v) || !std::isfinite(heading))
            return false;
        writeHeading(g_rdram, v, heading);
        return true;
    }

    bool setSpeed(int ordinal, float speed)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v) || !std::isfinite(speed))
            return false;
        writeSpeed(g_rdram, v, speed);
        return true;
    }

    bool setHealth(int ordinal, float health)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v) || !std::isfinite(health))
            return false;
        writeHealth(g_rdram, v, health);
        return true;
    }

    bool setKind(int ordinal, uint32_t kind)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v))
            return false;
        setWord(g_rdram, v + kKind, kind);
        return true;
    }

    bool setState(int ordinal, const State &state)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        uint32_t v;
        if (!carForWriteLocked(ordinal, v) || !std::isfinite(state.x) || !std::isfinite(state.y) || !std::isfinite(state.z) ||
            !std::isfinite(state.heading) || !std::isfinite(state.speed))
            return false;
        writeState(g_rdram, v, state);
        return true;
    }

    bool setAlive(int ordinal, bool alive)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (g_role.load(std::memory_order_relaxed) == Role::Off || !table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        Pending p;
        p.type = alive ? Pending::Type::Rise : Pending::Type::Fall;
        p.ordinal = ordinal;
        g_pending.push_back(p);
        return true;
    }

    // ---- events ----

    void poll(uint64_t step)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        g_step = step;
        if (g_role.load(std::memory_order_relaxed) != Role::Host)
            return;
        Table t;
        if (!table(g_rdram, t))
            return;
        for (int i = 0; i < kMostFodder; ++i)
        {
            if (i >= t.count)
            {
                g_seen[i] = false;
                continue;
            }
            State s;
            if (!readLocked(g_rdram, t, i, s))
                continue;
            const bool alive = s.alive != 0u;
            if (!g_seen[i])
            {
                g_seen[i] = true;
                g_wasAlive[i] = alive;
                continue;
            }
            if (g_wasAlive[i] != alive)
            {
                const EventType type = alive ? EventType::CameBack : (s.dead != 0u ? EventType::Wrecked : EventType::Gone);
                emitLocked(eventOf(type, s, step));
            }
            g_wasAlive[i] = alive;
        }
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

    // ---- guest ----

    bool guestUpdate(int ordinal, const State &state, uint64_t step)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        if (g_role.load(std::memory_order_relaxed) != Role::Guest || g_rdram == nullptr)
            return false;
        Table t;
        if (!table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        if (!std::isfinite(state.x) || !std::isfinite(state.y) || !std::isfinite(state.z) || !std::isfinite(state.heading) ||
            !std::isfinite(state.speed))
            return false;
        guestTargetLocked(g_rdram, t, ordinal, state, step);
        g_step = step;
        return true;
    }

    bool applyHit(int ordinal, int damage, int from)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (g_role.load(std::memory_order_relaxed) == Role::Off || !table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        Pending p;
        p.type = Pending::Type::Hit;
        p.ordinal = ordinal;
        p.damage = damage;
        p.from = from;
        g_pending.push_back(p);
        return true;
    }

    bool wreck(int ordinal, int from)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (g_role.load(std::memory_order_relaxed) == Role::Off || !table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        Pending p;
        p.type = Pending::Type::Wreck;
        p.ordinal = ordinal;
        p.from = from;
        g_pending.push_back(p);
        return true;
    }

    bool applyCameBack(int ordinal, const State &state, uint64_t step)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (g_role.load(std::memory_order_relaxed) == Role::Off || !table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        Pending p;
        p.type = Pending::Type::ComeBack;
        p.ordinal = ordinal;
        p.state = state;
        g_pending.push_back(p);
        (void)step;
        return true;
    }

    bool applyGone(int ordinal)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        Table t;
        if (g_role.load(std::memory_order_relaxed) == Role::Off || !table(g_rdram, t) || ordinal < 0 || ordinal >= t.count)
            return false;
        Pending p;
        p.type = Pending::Type::Fall;
        p.ordinal = ordinal;
        g_pending.push_back(p);
        return true;
    }

    // ---- role ----

    void setRole(Role next, uint64_t step)
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        const Role was = g_role.load(std::memory_order_relaxed);
        g_role.store(next, std::memory_order_relaxed);
        g_step = step;
        g_pending.clear();
        g_events.clear();
        Table t;
        const bool have = table(g_rdram, t);
        for (int i = 0; i < kMostFodder; ++i)
        {
            g_clock[i] = CarClock{};
            g_seen[i] = false;
            g_wasAlive[i] = false;
            g_reseat[i] = false;
            if (next == Role::Host && was == Role::Guest && have && i < t.count)
            {
                State s;
                if (readLocked(g_rdram, t, i, s) && s.alive != 0u)
                    g_reseat[i] = true; // the host's driving starts from where the car is now
            }
        }
    }

    Role role() { return g_role.load(std::memory_order_relaxed); }

    void promote(uint64_t step) { setRole(Role::Host, step); }
}
