// Network hooks for the game (see docs/NET_HOOKS.md). Car 0..7 are the game's eight vehicle slots; in the test
// match (TMB_TEST_MATCH=1) the cars the level has (up to eight slots) become player car slots, slot 0 driven by the
// local pad and the others by the inputs written with setCarInputs(). Events are queued in order and polled with pollEvent() or delivered to the
// callback set with setEventCallback(). The match rules advance in fixed 1/60 s steps.
#pragma once

// TMB_NET_HOOKS 4: all hooks of review 3 D are present (REVIEW_4: review 3 D known limits closed; see
// docs/NET_HOOKS.md), the match overlay text, match input and input capture of REVIEW_6 part 3, and REVIEW_7's
// online balance (TAMED switch, full damage to frozen cars, whole-life skill missile counter, Spectre warning off,
// gas can bull's-eye switch, straight Minion fireballs) and online guards. A match loads all eight cars; addCar only
// brings a loaded car back (owner None placeholders are loaded like the others and removed at the first step).
#define TMB_NET_HOOKS 4

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "tmb_multiplayer.h"
#include "tmb_port.h"

namespace tmb::net
{
    // MATCH.md section 2: who a car belongs to (kept outside the game's Vehicle record).
    enum class Owner : uint8_t
    {
        None = 0,
        Mine = 1,     // my own car
        Other = 2,    // another player's car
        MyBot = 4,    // a bot I run (I am the host)
        HostBot = 5,  // a bot the host runs
        Watching = 6  // I am only watching
    };

    enum class EventType : uint8_t
    {
        Shot,   // a weapon was created: car = shooter, other = target (-1 none), kind = weapon type, position = spawn point
        Damage, // a car lost health: car = victim, other = attacker (-1 none), value = damage taken
        Death,  // a car blew up: car = victim
        Pickup, // a car took a pickup: car = car, kind = pickup kind (0..16), pickup = slot number (0..104), position
        RelicEffect // online relic change on another car: kind = relic, car = relic owner, other = affected car, value = amount
    };

    struct Event
    {
        EventType type = EventType::Shot;
        int32_t car = -1;
        int32_t other = -1;   // Shot: target car (-1 none); Damage: attacker car (-1 none)
        int32_t kind = -1;    // Shot: weapon kind; Pickup: pickup kind 0..16
        float value = 0.0f;   // Damage: health lost
        float x = 0.0f, y = 0.0f, z = 0.0f;
        // Shot (MATCH.md section 5, NetWeapon):
        int32_t pickup = -1;      // Pickup: pickup slot number 0..104
        int32_t level = 0;        // Shot: weapon level/variant
        int32_t mode = 0;         // Shot: dropped/mode
        int32_t damage = 0;       // Shot: weapon damage
        float angle = 0.0f;       // Shot: heading (radians)
        float speed = 0.0f;       // Shot: speed (mph)
        uint32_t targetObject = 0; // Shot: target pointer (0 if none or a point shot)
        int32_t tag = 0; // Shot: id written by the shot callback; kept with the weapon
        uint64_t step = 0; // fixed 1/60 s rule step when it happened
    };

    struct CarState
    {
        float x = 0.0f, y = 0.0f, z = 0.0f; // position
        float speed = 0.0f;                 // signed speed along the drive direction (game units / frame)
        float heading = 0.0f;               // yaw (radians)
        float turningSpeed = 0.0f;          // +0x208 (NetVehicle +0x18)
        float health = 0.0f, maxHealth = 0.0f;
        uint8_t inputs[18] = {};            // the car's pad bytes (+0x584..+0x595)
        uint32_t state = 0;                 // +0x580: 0 unused, 1 player, 2 AI, 3 traffic
        uint32_t kind = 0;                  // +0x20a8 model/car kind
        uint32_t player = 0;                // +0x20b4 player number
        // MATCH.md section 3 (NetVehicle):
        uint16_t states = 0;                // 0x07 Crazy 8, 0x08 jump, 0x10 shield, 0x20 frozen, 0x40 invisible, 0x80, 0x100 Axel/Shadow special
        uint16_t weaponBits = 0;            // one bit per 9 weapon slots: any ammo
        uint8_t chosenWeapon = 0;           // +0x2140 launcherWeapon (retail's chosen weapon)
        uint8_t flags = 0;                  // 01 special, 02 visible, 08 just died, 20 dead, 40 ignore buttons, 80 +0x23a0
        uint32_t ammo[9] = {};              // +0x22c4 weaponAmmo[9]
        uint32_t weaponLevel = 0;           // weaponVariant[chosenWeapon], 0 if out of range
        uint32_t specialActive = 0;         // +0x23bc
        uint32_t specialTimer = 0;          // +0x23c0
        float turbo = 0.0f;                 // +0x410
        float energy = 0.0f, maxEnergy = 0.0f; // +0x2214, +0x2218
        uint8_t dead = 0;                   // +0x475
        uint8_t blowUpPending = 0;          // +0x476
    };

    void install(tmb::Registry &runtime);

    // Match lifetime for net integration (MATCH.md). startMatch is called on the MULTIPLAYER page: it stores the
    // settings and goes on to the level load by itself (no car/level choice, no second controller, no movie).
    // cars[0..7] give kind (0 unused), owner and slot-used flag; mySlot is the local car (-1 watching);
    // map is an online map name (empty for the disc map); mode is the game mode (0 for the normal match).
    // It holds the match from the start: setHold(false) lets the cars go. endMatch in the middle of a match leaves
    // the race and comes back to the MULTIPLAYER page; endMatch forgets all callbacks and switches the hold off.
    struct MatchCar
    {
        bool used = false;
        uint32_t kind = 0u;
        Owner owner = Owner::None;
    };
    bool startMatch(const MatchCar cars[8], int mine, const char *map, const char *mode);
    void endMatch();

    // Hold: no car moves or can be steered, no weapons, machine guns, specials or jumps, bots do nothing and
    // health stays; steps, step callbacks, camera, sound, picture and placeCar go on. On by itself from startMatch
    // until setHold(false); endMatch switches it off. False when no match is active.
    bool setHold(bool on);

    // Slots joining/leaving during a match (no explosion for removeCar).
    bool removeCar(int car);
    bool addCar(int car, uint32_t kind, Owner owner);

    // One new volley stamp (+0x2504) and hit count 0 (+0x2508), for remote fireWeapon volleys.
    bool startVolley(int car);

    // Another player's special begins/ends (startSpecial sets up the special state without making weapons;
    // fireWeapon supplies the weapons).
    bool startSpecial(int car);
    bool endSpecial(int car);

    enum class Cause : uint8_t { Ordinary, Shock, Ram };
    Cause damageCause(); // valid inside the damage callback
    bool hurtCar(int car, int by, float damage); // final damage, no relics or callback; shield still blocks

    struct RelicEffect
    {
        int relic = -1, from = -1, to = -1;
        float amount = 0.0f;
    };
    void setRelicCallback(std::function<void(const RelicEffect &)> callback);

    struct ShotChange
    {
        int car = -1, tag = 0, what = 0; // what: 1 dropped, 2 exploded
        float x = 0.0f, y = 0.0f, z = 0.0f, angle = 0.0f;
    };
    void setShotChangeCallback(std::function<void(const ShotChange &)> callback);
    bool changeShot(const ShotChange &change);

    void setObjectCallback(std::function<void(int object)> callback);
    bool breakObject(int object); // 0..1499, no callback for it

    bool showRelic(int relic, int state, float x, float y, float z, float part);

    // Test match (TMB_TEST_MATCH=1): the shell match settings load one player and seven computer cars; after
    // InitPlayers cars 1..7 become remote player slots with their own models. Slot 0 is driven locally.
    bool testMatch();
    bool attached();
    int carCount(); // the game's vehicle count, 0..8
    bool carValid(int car);

    // Per-car access. Car numbers are 0..7. Setters return false for an invalid/unattached car.
    bool getCar(int car, CarState &state);
    bool setCar(int car, const CarState &state);

    bool getCarPosition(int car, float &x, float &y, float &z);
    bool setCarPosition(int car, float x, float y, float z);
    bool getCarSpeed(int car, float &speed);
    bool setCarSpeed(int car, float speed);
    bool getCarHeading(int car, float &heading);
    bool setCarHeading(int car, float heading);
    bool getCarHealth(int car, float &health, float *maxHealth = nullptr);
    bool setCarHealth(int car, float health);
    bool getCarInputs(int car, uint8_t out[18]);
    bool setCarInputs(int car, const uint8_t inputs[18]);
    bool getCarState(int car, uint32_t &state);
    bool setCarState(int car, uint32_t state);

    // Owner side table (not stored in Vehicle +0x20b4, which the game uses as a 0..3 player index).
    bool setCarOwner(int car, Owner owner);
    Owner getCarOwner(int car); // Owner::None if car is invalid

    // Relic side table (PICKUPS.md). relic is -1 (none) or 0..11. The effects are applied only while online.
    bool setRelic(int car, int relic);
    int getRelic(int car); // -1 if none or car is invalid

    // Events. setEventCallback runs on the game thread when the event happens; pollEvent takes the oldest queued
    // event without a callback. Without a callback up to 256 events are kept, oldest dropped first.
    void setEventCallback(std::function<void(const Event &)> callback);
    bool pollEvent(Event &event);
    void clearEvents();

    // Called on the game thread when START is pressed during a match from startMatch (the game does not pause
    // or leave: the host ends the match), and once when the local controller is lost. endMatch clears it.
    void setMenuCallback(std::function<void()> callback);

    // REVIEW_6 part 3: words on the picture during a match (chat, score, results, leave the match?). x, y are 640 x 480,
    // in the middle 4:3 part of a wide picture. size 1 is the HUD messages' size. color is RRGGBBAA. align is 0 left,
    // 1 middle, 2 right. The callback runs on the game thread for each drawn frame of a match, also while held, and
    // receives the texts to draw; at most 64 texts of 80 characters are drawn, sanitised and cut as on the pages.
    struct OverlayText
    {
        float x = 0, y = 0;
        float size = 1;
        uint32_t color = 0xFFFFFFFF;
        int align = 0;
        std::string text;
        // In a wide picture: -1 stands with the HUD at its left edge, 1 at its right edge, 0 in the middle. Without text and
        // with w and h: a plain box (x, y its left top corner), behind what follows.
        int side = 0;
        float w = 0, h = 0;
    };
    // What the player has chosen to see, with TMB Online's buttons (R3's byte +0x595 held, LEFT: 1 his own numbers, 2
    // everybody's, 0 nothing; UP: the mode and the limits on or off). Starts at 1 and true with every match.
    void hudPanels(int &stats, bool &limits);
    // A line on the game's own message line for three seconds (TMB Online: BOB KILLED BY ANN), before every other one.
    void showMessage(const std::string &text);
    void setOverlayCallback(std::function<void(std::vector<OverlayText> &)> callback);
    // Match input, through the same window event watch as the ONLINE / LAN pages: the buttons and typed characters, on
    // the game thread, with no lock held. Enter is type(13) and Escape type(27), not buttons. With no input captured,
    // only T and Enter come, as type('t') and type(13), to open the chat. START still calls setMenuCallback. endMatch
    // clears the callbacks and the capture flags.
    void setMatchInput(std::function<void(tmb::multiplayer::Button)> button, std::function<void(char32_t)> type);
    // true: that device's input goes to the match input and not to the car (it rolls on without input).
    void captureInput(bool pad, bool keyboard);
    // Internal: the window program's event watch (bozo/tmb_window.cpp) and its player 1 pad filter.
    bool matchInputOpen();
    void matchButton(tmb::multiplayer::Button button);
    void matchText(char32_t character);
    bool matchCapturePad();
    bool matchCaptureKeyboard();

    // Hooks that can refuse or change the game's action. All run on the game thread.
    // Damage: returns false or sets damage to 0 to refuse health loss; the game's effects still play with 0 damage.
    // Death: returns false to refuse the blow-up (health is kept at 1 if it was 0 or less).
    // Pickup: returns false to refuse the pickup; pickup is the slot number 0..104.
    // Shot: runs once the new weapon record is filled and before the next game step; return false to cancel it.
    //       Only fields the callback changed are written back (position also to weapon +0x80; heading to +0xc8 when
    //       own angles are used, else the model's yaw). With no callback, or offline, nothing is written back.
    void setDamageCallback(std::function<bool(int victim, int attacker, float &damage)> callback);
    void setDeathCallback(std::function<bool(int car)> callback);
    void setPickupCallback(std::function<bool(int car, int pickup, int kind)> callback);
    void setShotCallback(std::function<bool(Event &shot)> callback);
    // setRelicCallback: once set, Backlash, Relic Buster and Parasite are only reported (never applied here).

    // Actions (queued and carried out at the next game update, on the game thread).
    bool killCar(int car); // health 0 and the game's own blow-up on the next update
    bool hidePickup(int pickup); // 0..104: hide its model, keep the pickup's state (do not KillPickup)
    bool showPickup(int pickup); // 0..104: clear suppressed, show it again
    bool setPickupKind(int pickup, int kind); // 0..16, 17 full health: side table; ordinary kinds use ChangePickupType
    bool givePickup(int car, int kind); // give a pickup's contents directly (0..9, 17 full health)
    bool fireWeapon(int car, int weapon, int level, float fromX, float fromY, float fromZ, float angle, int target,
                    float speed, int mode, int tag = 0);
    bool placeCar(int car, float x, float y, float z, float angle); // vehicleInit, then 5 units above the point, full start-point tail
    // State actions (queued like the others). They use the game's own effects/animations/sounds and do not change
    // energy; the synced car record carries the energy the owner spent.
    bool startShield(int car);
    bool freeze(int car);
    bool cloak(int car, bool on);
    bool jump(int car);

    // Callbacks before and after every fixed 1/60 s rule step (the step number starts at 1).
    void setBeforeStepCallback(std::function<void(uint64_t step)> callback);
    void setAfterStepCallback(std::function<void(uint64_t step)> callback);

    uint64_t ruleStep(); // number of fixed 1/60 s rule steps run so far
    // Internal: called once per fixed 1/60 s rule step by runtime/tmb_overrides.cpp.
    void onRuleStep(uint8_t *rdram, uint32_t game);
    void onRuleStepEnd(uint8_t *rdram, uint32_t game);
    // Internal: called at the top of TheGame::Update with the live game context, for queued actions and match input.
    void onGameUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
    // Internal: called at a match frame's end before the picture is published, to draw the overlay texts.
    void onFrameDraw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
    // Internal: called after the rules switch's vehicleInitDynamics override.
    void onVehicleInitDynamics(uint8_t *rdram, uint32_t vehicle);
}
