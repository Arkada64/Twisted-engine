// tmb: Twisted Metal: Black on BozoEngine in a window, in real time (phase 4, milestones M1 and M2). The free host as
// tmb-headless runs it (every library native, the disc image read, TMB's overrides native), with the host's clock: the
// game's frames held to the field rate (TMB's native frame end, bozo::app::FramePacer), each one presented in an SDL3
// window through OpenGL 3.3 (bozo::app::runWindow). The players' pads: the keyboard, mouse and up to four gamepads
// through input.ini's bindings (bozo::app::DevicePad; with the game's multitap, players 2-4 are its slots), or the
// frame-keyed scripts given.
//
//   tmb [--iso image] [--elf SCUS_971.01] [--card-dir dir] [--name name] [--width w --height h] [--fullscreen] [--no-vsync]
//       [--render-scale s] [--capture-dir dir] [--capture-frames n,n,...] [--quit-after n] [--pad-script [n=]file]...
//       [--no-sound] [--audio-latency ms] [--audio-stats] [--wav file] [--hidden] [--capture-scene]
//       [--save-state file --save-state-at n] [--load-state file [--load-state-at n]] [--pedestrians 0|1]
//
// --hidden: a test run that shows nothing (the window is never shown; --capture-frames reads the game's offscreen
// picture). --capture-scene: captures read that picture (no overlays) in a shown window too.
//
// The user folder (%APPDATA%\TwistedEngine; PS2X_USER_DIR overrides it) holds input.ini, the memory
// cards (mc0, mc1; --card-dir overrides) and the logs (logs/TwistedEngine.log). Without --elf the game data is looked for
// as the fork's TMB did (<exe>/game/SCUS_971.01, then the same in the user folder).
//
// Milestone M4, as the fork's TMB: F2 the settings window (Controls: input.ini; Video: video.ini in the user folder,
// --width / --height / --fullscreen (borderless) / --render-scale over it; Cheats: runtime/tmb_cheats.cpp; Video,
// Cheats and Save states also in the game's Options screen, PC SETTINGS: runtime/tmb_menu.cpp), F3 the
// frame rate counter (PS2X_SHOW_FPS=1 from the start), F8 a capture sequence (PS2X_CAPTURE_SEQUENCE presents,
// PS2X_CAPTURE_SEQUENCE_AT seconds), F9 a burst of captures, ten a second; --capture-frames saves the game's picture at
// the first present after each of those game frames. The captures go to --capture-dir, else PS2X_CAPTURE_WINDOW_DIR,
// else <user folder>/captures. F11 / Alt+Enter: between the window and the last full-screen mode. --quit-after: close
// after that many frames. PS2X_FRAME_STATS=1: the frames' work times every 2 s (the FramePacer).
//
// Sound (milestone M3): the mixer's samples, made on the EE clock at each frame's end, go to the default playback device
// (bozo::app::AudioDevice: a queue of --audio-latency ms, 32 by default, plus the device's buffer). --audio-stats: the
// queue, latency and underruns every 2 s. --wav (or PS2X_AUDIO_RECORD): what the mixer made, also to a WAV file.
#include "tmb_state.h"
#include "tmb_host.h"
#include "tmb_level_options.h"
#include "tmb_menu.h"
#include "tmb_multiplayer.h"
#include "tmb_net_hooks.h"
#include "tmb_page_keys.h"
#include "tmb_port.h"
#include "tmb_rules.h"

#if TMB_HAS_NET
#include "plug.h"
#endif
#include "tmb/decomp/routine.h"

#include "bozo/app/app.h"
#include "bozo/app/audio_device.h"
#include "bozo/app/determinism.h"
#include "bozo/audio/wav.h"
#include "bozo/app/device_pad.h"
#include "bozo/app/input_bindings.h"
#include "bozo/app/observe.h"
#include "bozo/app/panel.h"
#include "bozo/app/frame_pacer.h"
#include "bozo/app/video_settings.h"
#include "bozo/app/window.h"
#include "bozo/ee/dispatcher.h"
#include "bozo/host/free_host.h"
#include "tmb_scene.h"

#include <thread>
#include <chrono>
#include <atomic>
#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#ifndef BOZO_RUN_DEFAULT_ELF
#define BOZO_RUN_DEFAULT_ELF ""
#endif
#ifndef TMB_PORT_VERSION
#define TMB_PORT_VERSION "dev"
#endif

namespace
{
    // Keyboard and player 1's gamepad for an open ONLINE / LAN page (runtime/tmb_multiplayer.h). The game's uiGetInput
    // cannot type text and its pad latch is shared with the menu, so this event watch reads the events on the window's
    // thread and queues page buttons and typed characters for the game thread. SDL's text input is off by default: it
    // is started while a page is open and the window has the keyboard focus. Controller buttons and sticks follow the
    // same input.ini bindings as the game (player 1); keyboard typing never turns into menu buttons (WASD, Enter,
    // Backspace only type or delete; arrow keys and Escape are the page's directions and Back).
    // Version and commit as built_from.ini beside the executable has them (version alone when no commit is there).
    std::string buildStamp()
    {
        std::string version = TMB_PORT_VERSION, commit;
        std::ifstream in(std::filesystem::path(tmb::host::executableDirectory()) / "built_from.ini");
        for (std::string line; std::getline(in, line);)
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            auto trim = [](std::string s)
            {
                const size_t a = s.find_first_not_of(" \t");
                if (a == std::string::npos)
                    return std::string();
                const size_t b = s.find_last_not_of(" \t");
                return s.substr(a, b - a + 1);
            };
            const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
            if (key == "version" && !value.empty())
                version = value;
            else if (key == "commit")
                commit = value;
        }
        return commit.empty() ? version : version + "+" + commit;
    }

    using PageButton = tmb::multiplayer::Button;

    SDL_JoystickID g_pagePadPlaces[4] = {}; // the gamepads in the order DevicePad gives them places
    int g_pageAxisDirection[SDL_GAMEPAD_AXIS_COUNT] = {};
    bool g_pageTextInputStarted = false;
    SDL_WindowID g_pageTextWindowId = 0;
    bool g_pageInputWasOpen = false;
    bool g_matchPadCaptureWas = false;

    struct PagePadConfig
    {
        bozo::app::input::Profile profile;
        int chosen = -1;
    };

    PagePadConfig pagePadConfig()
    {
        using namespace bozo::app::input;
        const Config &cfg = config(); // outside the lock: config() loads and locks itself
        PagePadConfig out;
        {
            std::lock_guard<std::mutex> lock(configMutex());
            out.profile = cfg.players[0];
            out.chosen = cfg.players[0].gamepad;
        }
        return out;
    }

    bool isPagePlayerOneGamepad(const PagePadConfig &cfg, SDL_JoystickID id)
    {
        if (id == 0)
            return false;
        if (cfg.chosen >= 0 && cfg.chosen < 4)
            return g_pagePadPlaces[cfg.chosen] == id;
        for (const SDL_JoystickID place : g_pagePadPlaces)
            if (place != 0)
                return place == id;
        return false;
    }

    bool pageButtonForBinding(const PagePadConfig &cfg, const bozo::app::input::Binding &binding, PageButton &button)
    {
        using namespace bozo::app::input;
        if (binding.source == Source::Key)
            return false;
        const Profile &player = cfg.profile;
        const auto bound = [&](int action) {
            for (const Binding &b : player.actions[action])
                if (b == binding)
                    return true;
            return false;
        };
        if (bound(Up) || bound(LeftStickUp) || bound(RightStickUp))
            button = PageButton::Up;
        else if (bound(Down) || bound(LeftStickDown) || bound(RightStickDown))
            button = PageButton::Down;
        else if (bound(Left) || bound(LeftStickLeft) || bound(RightStickLeft))
            button = PageButton::Left;
        else if (bound(Right) || bound(LeftStickRight) || bound(RightStickRight))
            button = PageButton::Right;
        else if (bound(Cross))
            button = PageButton::Ok;
        else if (bound(Triangle) || bound(Circle))
            button = PageButton::Back;
        else if (bound(Square))
            button = PageButton::Refresh;
        else
            return false;
        return true;
    }

    char32_t pageNextCodePoint(const char *&p)
    {
        const unsigned char first = static_cast<unsigned char>(*p++);
        if (first < 0x80u)
            return first;
        int extra = 0;
        char32_t code = 0;
        if ((first & 0xE0u) == 0xC0u)
        {
            extra = 1;
            code = first & 0x1Fu;
        }
        else if ((first & 0xF0u) == 0xE0u)
        {
            extra = 2;
            code = first & 0x0Fu;
        }
        else if ((first & 0xF8u) == 0xF0u)
        {
            extra = 3;
            code = first & 0x07u;
        }
        else
        {
            return 0xFFFDu;
        }
        for (int i = 0; i < extra; ++i)
        {
            const unsigned char next = static_cast<unsigned char>(*p);
            if ((next & 0xC0u) != 0x80u)
                return 0xFFFDu;
            ++p;
            code = (code << 6) | (next & 0x3Fu);
        }
        return code;
    }

    // Match input capture (REVIEW_6 part 3): the player 1 pad without the captured devices, START kept for the menu
    // from the gamepad / mouse (the keyboard's Enter opens the chat while match input is open).
    void matchPadFilter(int player, bozo::libs::PadInputState &state, void *)
    {
        if (player != 0)
            return;
        const bool matchOpen = tmb::net::matchInputOpen();
        const bool capturePad = tmb::net::matchCapturePad();
        const bool captureKeyboard = tmb::net::matchCaptureKeyboard();
        if (!matchOpen && !capturePad && !captureKeyboard)
            return;
        const PagePadConfig cfg = pagePadConfig();
        const bool connected = state.connected;
        int keyCount = 0;
        const bool *keys = SDL_GetKeyboardState(&keyCount);
        SDL_JoystickID id = 0;
        if (cfg.chosen >= 0 && cfg.chosen < 4)
            id = g_pagePadPlaces[cfg.chosen];
        if (id == 0)
        {
            for (const SDL_JoystickID place : g_pagePadPlaces)
                if (place != 0)
                {
                    id = place;
                    break;
                }
        }
        SDL_Gamepad *gamepad = id != 0 ? SDL_GetGamepadFromID(id) : nullptr;
        const auto build = [&](const bool *keyState, int count, SDL_Gamepad *pad) {
            bozo::app::input::Devices devices;
            devices.keys = keyState;
            devices.keyCount = keyState ? count : 0;
            devices.mouseButtons = SDL_GetMouseState(nullptr, nullptr);
            bozo::libs::PadInputState out = bozo::app::input::padState(0, devices, pad);
            out.connected = connected;
            return out;
        };
        const bozo::libs::PadInputState withoutKeyboard = build(nullptr, 0, gamepad);
        const uint16_t menuStart = static_cast<uint16_t>(withoutKeyboard.buttons & bozo::libs::kPadStart);
        if (!capturePad && !captureKeyboard)
        {
            state.buttons = static_cast<uint16_t>((state.buttons & ~bozo::libs::kPadStart) | menuStart);
            return;
        }
        const bool *keptKeys = captureKeyboard ? nullptr : keys;
        SDL_Gamepad *keptGamepad = capturePad ? nullptr : gamepad;
        bozo::libs::PadInputState filtered = build(keptKeys, keyCount, keptGamepad);
        filtered.buttons = static_cast<uint16_t>((filtered.buttons & ~bozo::libs::kPadStart) | menuStart);
        state = filtered;
    }

    bool SDLCALL pageEventWatch(void *, SDL_Event *event)
    {
        if (!event)
            return true;
        const bool pageOpen = tmb::multiplayer::pageInputOpen();
        const bool matchOpen = !pageOpen && tmb::net::matchInputOpen();
        const bool padCapture = matchOpen && tmb::net::matchCapturePad();
        const bool keyCapture = matchOpen && tmb::net::matchCaptureKeyboard();
        const bool inputOpen = pageOpen || matchOpen;
        if (inputOpen != g_pageInputWasOpen || padCapture != g_matchPadCaptureWas)
        {
            g_pageInputWasOpen = inputOpen;
            g_matchPadCaptureWas = padCapture;
            for (int &direction : g_pageAxisDirection)
                direction = 0;
        }
        const bool wantText = pageOpen || keyCapture;
        if (wantText != g_pageTextInputStarted)
        {
            SDL_Window *focus = SDL_GetKeyboardFocus();
            if (wantText)
            {
                if (focus && SDL_StartTextInput(focus))
                {
                    g_pageTextInputStarted = true;
                    g_pageTextWindowId = SDL_GetWindowID(focus);
                }
            }
            else
            {
                // Stop the window that was started even if it is not focused now (the page closed while the game
                // was in the background): on focus it would turn text input on again otherwise.
                SDL_Window *target = g_pageTextWindowId != 0 ? SDL_GetWindowFromID(g_pageTextWindowId) : focus;
                if (!target)
                    target = focus;
                if (target)
                    SDL_StopTextInput(target);
                g_pageTextInputStarted = false;
                g_pageTextWindowId = 0;
            }
        }

        switch (event->type)
        {
        case SDL_EVENT_GAMEPAD_ADDED:
        {
            bool known = false;
            for (const SDL_JoystickID place : g_pagePadPlaces)
                if (place != 0 && place == event->gdevice.which)
                    known = true;
            if (!known)
            {
                for (SDL_JoystickID &place : g_pagePadPlaces)
                    if (place == 0)
                    {
                        place = event->gdevice.which;
                        break;
                    }
            }
            return true;
        }
        case SDL_EVENT_GAMEPAD_REMOVED:
            for (SDL_JoystickID &place : g_pagePadPlaces)
                if (place == event->gdevice.which)
                {
                    place = 0;
                    for (int &direction : g_pageAxisDirection)
                        direction = 0;
                    break;
                }
            return true;
        default:
            break;
        }
        if (!inputOpen)
            return true;

        switch (event->type)
        {
        case SDL_EVENT_KEY_DOWN:
        {
            if (pageOpen)
            {
                switch (tmb::page_keys::pageKeyAction(event->key.key, event->key.mod, event->key.repeat))
                {
                case tmb::page_keys::Action::Backspace:
                    tmb::multiplayer::pageText(8); // delete, with key repeat too
                    break;
                case tmb::page_keys::Action::Up:
                    tmb::multiplayer::pageButton(PageButton::Up);
                    break;
                case tmb::page_keys::Action::Down:
                    tmb::multiplayer::pageButton(PageButton::Down);
                    break;
                case tmb::page_keys::Action::Left:
                    tmb::multiplayer::pageButton(PageButton::Left);
                    break;
                case tmb::page_keys::Action::Right:
                    tmb::multiplayer::pageButton(PageButton::Right);
                    break;
                case tmb::page_keys::Action::Ok:
                    tmb::multiplayer::pageButton(PageButton::Ok);
                    break;
                case tmb::page_keys::Action::Back:
                    tmb::multiplayer::pageButton(PageButton::Back);
                    break;
                case tmb::page_keys::Action::None:
                    break; // printable keys arrive through SDL_EVENT_TEXT_INPUT
                }
                return true;
            }
            if (!keyCapture)
            {
                if (event->key.repeat)
                    return true;
                const SDL_Keycode key = event->key.key;
                const bool alt = (event->key.mod & SDL_KMOD_ALT) != 0;
                if (!alt && key == SDLK_T)
                    tmb::net::matchText(U't');
                else if (!alt && (key == SDLK_RETURN || key == SDLK_KP_ENTER))
                    tmb::net::matchText(13);
                return true;
            }
            switch (tmb::page_keys::pageKeyAction(event->key.key, event->key.mod, event->key.repeat))
            {
            case tmb::page_keys::Action::Backspace:
                tmb::net::matchText(8); // delete, with key repeat too
                break;
            case tmb::page_keys::Action::Up:
                tmb::net::matchButton(PageButton::Up);
                break;
            case tmb::page_keys::Action::Down:
                tmb::net::matchButton(PageButton::Down);
                break;
            case tmb::page_keys::Action::Left:
                tmb::net::matchButton(PageButton::Left);
                break;
            case tmb::page_keys::Action::Right:
                tmb::net::matchButton(PageButton::Right);
                break;
            case tmb::page_keys::Action::Ok:
                tmb::net::matchText(13);
                break;
            case tmb::page_keys::Action::Back:
                tmb::net::matchText(27);
                break;
            case tmb::page_keys::Action::None:
                break; // printable keys arrive through SDL_EVENT_TEXT_INPUT
            }
            return true;
        }
        case SDL_EVENT_TEXT_INPUT:
        {
            if (!pageOpen && !keyCapture)
                return true;
            const char *p = event->text.text;
            if (!p)
                return true;
            while (*p)
            {
                const char32_t code = pageNextCodePoint(p);
                if (code >= 0x20u && code != 0x7Fu && (code < 0x80u || code >= 0xA0u))
                {
                    if (pageOpen)
                        tmb::multiplayer::pageText(code);
                    else
                        tmb::net::matchText(code);
                }
            }
            return true;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        {
            if (!pageOpen && !padCapture)
                return true;
            const PagePadConfig cfg = pagePadConfig();
            if (!isPagePlayerOneGamepad(cfg, event->gbutton.which))
                return true;
            const bozo::app::input::Binding binding{bozo::app::input::Source::GamepadButton, event->gbutton.button, 1};
            PageButton button;
            if (pageButtonForBinding(cfg, binding, button))
            {
                if (pageOpen)
                    tmb::multiplayer::pageButton(button);
                else
                    tmb::net::matchButton(button);
            }
            return true;
        }
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        {
            if (!pageOpen && !padCapture)
                return true;
            const PagePadConfig cfg = pagePadConfig();
            if (!isPagePlayerOneGamepad(cfg, event->gaxis.which))
                return true;
            const int axis = event->gaxis.axis;
            if (axis < 0 || axis >= SDL_GAMEPAD_AXIS_COUNT)
                return true;
            const float value = static_cast<float>(event->gaxis.value) / 32767.0f;
            const int direction = value > 0.6f ? 1 : value < -0.6f ? -1 : 0;
            const int previous = g_pageAxisDirection[axis];
            g_pageAxisDirection[axis] = direction;
            if (direction == 0 || direction == previous)
                return true;
            const bozo::app::input::Binding binding{bozo::app::input::Source::GamepadAxis, axis, direction};
            PageButton button;
            if (pageButtonForBinding(cfg, binding, button))
            {
                if (pageOpen)
                    tmb::multiplayer::pageButton(button);
                else
                    tmb::net::matchButton(button);
            }
            else if (direction > 0 &&
                     (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
            {
                // input.ini's pad:LEFT_TRIGGER_2 / RIGHT_TRIGGER_2 are GamepadButton bindings with SDL's virtual
                // trigger codes, but SDL sends only axis motion for a trigger.
                using namespace bozo::app::input;
                const int code = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? kLeftTriggerButton : kRightTriggerButton;
                const Binding triggerBinding{Source::GamepadButton, code, 1};
                if (pageButtonForBinding(cfg, triggerBinding, button))
                {
                    if (pageOpen)
                        tmb::multiplayer::pageButton(button);
                    else
                        tmb::net::matchButton(button);
                }
            }
            return true;
        }
        default:
            return true;
        }
    }
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    // Only the system DLLs: no DLL from the exe's folder or the current folder is picked up (SECURITY_REVIEW S7).
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800u
#endif
    // Never from the current folder. Not SetDefaultDllDirectories(SYSTEM32): graphics drivers (AMD, Intel) live in the
    // driver store and load their own parts from beside themselves, which that could stop.
    SetDllDirectoryW(L"");
#endif
#if TMB_HAS_NET
    // The launcher's pass for this run (TMB_PASS): read once here, then out of the environment at once, before the
    // log, the crash handler or anything else could write it down.
    std::string launcherPass;
    if (const char *pass = std::getenv("TMB_PASS"))
        launcherPass = pass;
#ifdef _WIN32
    SetEnvironmentVariableW(L"TMB_PASS", nullptr);
    _putenv_s("TMB_PASS", "");
#else
    unsetenv("TMB_PASS");
#endif
#endif
    // Our identity: our own user folder, separate from The Bozos' TMB_Recomp saves and settings.
    bozo::app::Identity identity;
    identity.title = "Twisted Metal: Black";
    identity.folder = "TwistedEngine";
    identity.xdgFolder = "twisted_engine";
    identity.bootElf = "SCUS_971.01";
    identity.dataFolder = "game";
    bozo::app::setIdentity(identity);
    bozo::app::startLogging();
    bozo::app::installCrashHandler();

    bozo::host::FreeOptions opt;
    opt.elf = BOZO_RUN_DEFAULT_ELF;
    opt.realTime = true;
    opt.quiet = true;
    bozo::app::WindowOptions window;
    window.title = "Twisted Metal: Black";
    bozo::app::AudioOptions audio;
    bool sound = true;
    std::string wavPath;
    if (const char *record = std::getenv("PS2X_AUDIO_RECORD"); record && *record)
        wavPath = record;
    // The command line's window options, over video.ini (applied once the user folder is known, below).
    int width = 0, height = 0;
    bool fullscreen = false;
    float renderScale = 0.0f;
    std::string playerName;
    bool settingsOnly = false; // the settings window without the game (the launcher's CONTROLS AND VIDEO)
    bool pedestrians = true; // the launcher's Settings switch, for online and LAN matches only (REVIEW_10 1)
    for (int k = 1; k < argc; ++k)
    {
        const std::string a = argv[k];
        auto value = [&]() -> std::string { return k + 1 < argc ? argv[++k] : ""; };
        if (a == "--elf")
            opt.elf = value();
        else if (a == "--iso")
            opt.iso = value();
        else if (a == "--card-dir")
            opt.cardDir = value();
        else if (a == "--name")
            playerName = value();
        else if (a == "--settings")
            settingsOnly = true;
        else if (a == "--pedestrians")
            pedestrians = value() != "0";
        else if (a == "--pad-script")
        {
            // [n=]file: player n's script (1 when omitted; players 2-4: the multitap's slots)
            std::string v = value();
            int player = 1;
            if (v.size() > 2 && v[1] == '=' && v[0] >= '1' && v[0] <= '4')
            {
                player = v[0] - '0';
                v = v.substr(2);
            }
            (player == 1 ? opt.padScript : opt.playerScripts[static_cast<size_t>(player - 2)]) = v;
        }
        else if (a == "--width")
            width = std::stoi(value());
        else if (a == "--height")
            height = std::stoi(value());
        else if (a == "--fullscreen")
            fullscreen = true;
        else if (a == "--no-vsync")
            window.vsync = false;
        else if (a == "--render-scale")
            renderScale = std::stof(value());
        else if (a == "--capture-dir")
            window.captureDir = value();
        else if (a == "--capture-frames")
        {
            std::stringstream list(value());
            for (std::string item; std::getline(list, item, ',');)
                if (!item.empty())
                    window.captureFrames.push_back(std::stoull(item));
        }
        else if (a == "--hidden")
            window.hidden = true; // a test run that shows nothing: captures read the game's offscreen picture
        else if (a == "--capture-scene")
            window.captureScene = true; // captures read the game's picture (no overlays) even in a shown window
        else if (a == "--quit-after")
            window.quitAfterFrames = std::stoull(value());
        else if (a == "--print")
            opt.printGameOutput = true;
        else if (a == "--no-sound")
            sound = false;
        else if (a == "--audio-latency")
            audio.latencyMs = std::stod(value());
        else if (a == "--audio-stats")
            audio.stats = true;
        else if (a == "--wav")
            wavPath = value();
        else if (a == "--save-state")
            opt.saveState = value();
        else if (a == "--save-state-at")
            opt.saveStateFrame = static_cast<uint32_t>(std::stoull(value()));
        else if (a == "--load-state")
            opt.loadState = value();
        else if (a == "--load-state-at")
            opt.loadStateFrame = static_cast<uint32_t>(std::stoull(value()));
        else
        {
            std::fprintf(stderr, "usage: tmb [--iso image] [--elf path] [--card-dir dir] [--name name] [--width w] [--height h] [--fullscreen] "
                                 "[--no-vsync] [--render-scale s] [--capture-dir dir] [--capture-frames n,n,...] [--quit-after n] [--hidden] [--capture-scene] "
                                 "[--pad-script [n=]file]... [--print] [--no-sound] [--audio-latency ms] [--audio-stats] [--wav file] "
                                 "[--save-state file --save-state-at n] [--load-state file [--load-state-at n]] [--pedestrians 0|1]\n");
            return 2;
        }
    }
    // The player's own pedestrian wish (also for the next match after an online or LAN match ends).
    tmb::level::setPlayerPedestrians(pedestrians);
    // The window as the player set it (video.ini in the user folder, the fork's file; PS2X_WINDOW_SIZE / _MODE,
    // PS2X_RENDER_SCALE over it), then the command line over both.
    bozo::app::video::loadAtStartup(window.width, window.height);
    {
        bozo::app::video::Settings &v = bozo::app::video::edited();
        if (width > 0 && height > 0)
            v.width = width, v.height = height;
        if (fullscreen)
            v.mode = bozo::app::video::WindowMode::Borderless;
        if (renderScale > 0.0f)
            v.renderScale = renderScale;
    }
    window.videoSettings = true;
    // The settings have a window of their own, from the launcher; in the game F2 opens nothing (PC SETTINGS in its Options
    // has the video settings too).
    bozo::app::setSettingsUse(settingsOnly ? bozo::app::SettingsUse::Only : bozo::app::SettingsUse::Never);
    if (settingsOnly)
    {
        bozo::app::video::offerWidescreen(true);
        bozo::app::video::offerWidescreenUltrawide(true);
        bozo::app::video::offerHudShapes(true);
        window.title = "Twisted Engine: controls and video";
        bozo::app::DevicePad pads;
        std::atomic<bool> over{false};
        bozo::app::Game none;
        none.run = [&]
        {
            while (!over.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return 0;
        };
        none.stop = [&] { over = true; };
        none.framesEnded = [] { return uint64_t{0}; };
        none.memoryCards = bozo::app::userDirectory().string();
        return bozo::app::runWindow(window, none, &pads);
    }
    std::error_code ec;
    // Without --elf: the staged game folder's ELF beside tmb.exe (tools/tmb_build.py; a player's build compiles no path
    // in, cmake/bozo.cmake TMB_SAME_BUILD), else the identity's game data folders.
    if (opt.elf.empty() || !std::filesystem::is_regular_file(opt.elf, ec))
        if (const std::filesystem::path beside = std::filesystem::path(tmb::host::executableDirectory()) / identity.bootElf;
            std::filesystem::is_regular_file(beside, ec))
            opt.elf = beside.string();
    if (opt.elf.empty() || !std::filesystem::is_regular_file(opt.elf, ec))
    {
        std::string searched;
        const std::filesystem::path found = bozo::app::findGameData(&searched);
        if (found.empty())
        {
            std::fprintf(stderr, "tmb: no ELF (--elf); looked for the game data at\n%s", searched.c_str());
            return 2;
        }
        opt.elf = found.string();
    }
    // The memory cards in the user folder (<user>/mc0, mc1: the fork's layout, its saves read as they are).
    if (opt.cardDir.empty() && !bozo::app::userDirectory().empty())
        opt.cardDir = bozo::app::userDirectory().string();
    tmb::host::setElfDirectory(std::filesystem::path(opt.elf).parent_path().string());
    if (opt.iso.empty())
        opt.iso = tmb::findDiscImage(std::filesystem::path(opt.elf).parent_path().string(), "SCUS_971.01");
    if (opt.iso.empty())
    {
        std::fprintf(stderr, "tmb: no disc image (--iso, TMB_ISO, or an .iso beside the ELF)\n");
        return 2;
    }
    // Real time: the host's clock reaches the game (frame steps, the EE charged the real time a frame took).
    bozo::det::setEnabled(false);

    const bozo::port::Port *port = bozo::port::port();
    bozo::port::Registry registry;
    port->install(registry);
    const std::vector<uint32_t> missing = bozo::port::undeclared(registry, tmb_external_table, tmb_external_count);
    if (!missing.empty())
    {
        std::fprintf(stderr, "%zu registered overrides are not externals of the generated code (regenerate)\n", missing.size());
        return 2;
    }

    opt.gameTag = "SCUS-97101";
    bozo::host::FreeHost host(opt);
    bozo::ee::Dispatcher d(host);
    // Save states (BozoEngine/docs/save-states.md): TMB's section, F5 save, F7 load, F6 / Shift+F6 the slot, the F2 tab.
    tmb::addStateSection(host, &d.runtime());
    tmb::installLoadGuard(host); // online: loading does nothing (REVIEW_7 part 3)
    host.onStateMessage = [](bool, const std::string &message)
    {
        std::fprintf(stderr, "[state] %s\n", message.c_str());
        bozo::app::notify(message);
    };
    d.setFunctions(tmb_function_table, tmb_function_count, tmb_resume_table, tmb_resume_count);
    // The decompiled routines (decomp/README.md) over the recompiled ones they replace, once the generated tables are
    // known; each is an external of the generated code like the port's overrides.
    tmb::decomp::install(d.runtime(), registry, opt.elf);
    // The port's native scene records, which the game's calls change outside RAM: the check rolls them back.
    tmb::decomp::addNativeState({[rt = &d.runtime()] { return std::shared_ptr<void>(std::make_shared<tmb::scene::Scene>(tmb::scene::get(rt))); },
                                 [rt = &d.runtime()](const std::shared_ptr<void> &s) { tmb::scene::get(rt) = *static_cast<tmb::scene::Scene *>(s.get()); }});
    if (const std::vector<uint32_t> late = bozo::port::undeclared(registry, tmb_external_table, tmb_external_count);
        !late.empty())
    {
        std::fprintf(stderr, "%s: %zu decompiled routines are not externals of the generated code (regenerate)\n", "tmb",
                     late.size());
        return 2;
    }
    std::string error;
    if (!host.setUp(d, tmb_external_table, tmb_external_count, &registry, error))
    {
        std::fprintf(stderr, "tmb: %s\n", error.c_str());
        return 2;
    }
    bozo::app::DevicePad pad;
    bool scripted = !opt.padScript.empty();
    for (const std::string &script : opt.playerScripts)
        scripted = scripted || !script.empty();
    if (!scripted)
        host.libraries().pad.input = &pad;
    // The Bozos' online play (the Online tab and --net-* switches) is out of sight in this fork: our own online play
    // comes later. Save states and the deterministic run stay as they are.
    // The user folder and input.ini paths are not logged: they hold the Windows account name. The log header
    // (BozoEngine's) shows the data folder as %APPDATA%\\TwistedEngine.
    const std::string cardFolder = opt.cardDir.empty() ? std::string("the user folder") : bozo::app::displayPath(opt.cardDir);
    std::fprintf(stderr, "tmb: memory cards in %s, pads from %s\n", cardFolder.c_str(),
                 scripted ? "the scripts" : "the PC's devices (input.ini)");
    std::fprintf(stderr, "tmb: %s, %zu overrides, ELF %s, disc %s\n", port->title, registry.functions().size(),
                 bozo::app::displayPath(opt.elf).c_str(), bozo::app::displayPath(opt.iso).c_str());

    // The sound: what the mixer makes at each frame's end, to the device (and the WAV file).
    bozo::app::AudioDevice device(audio);
    bozo::audio::WavWriter wav;
    if (!wavPath.empty() && !wav.open(wavPath))
        std::fprintf(stderr, "tmb: cannot write %s\n", wavPath.c_str());
    if (sound)
        device.open();
    if (device.isOpen() || wav.isOpen())
        host.onAudio = [&](uint64_t, const int16_t *samples, size_t count) {
            device.push(samples, count);
            wav.write(samples, count);
        };

    bozo::app::Game game;
    game.run = [&]
    {
        tmb::scene::Binding scene(&d.runtime());
        const uint64_t frames = host.run();
        if (device.isOpen())
        {
            const bozo::app::AudioDevice::Stats a = device.stats();
            std::fprintf(stderr, "tmb: sound: %.1f s pushed, %llu frames dropped, %llu underruns (%.1f ms of silence); queue %.1f ms "
                                 "(%.1f-%.1f) + device %.1f ms; ratio %.4f\n",
                         a.pushed / 48000.0, static_cast<unsigned long long>(a.dropped), static_cast<unsigned long long>(a.underruns),
                         a.missing / 48.0, a.queueMs, a.minQueueMs, a.maxQueueMs, a.deviceMs, a.ratio);
            device.close();
        }
        wav.close();
        std::fprintf(stderr, "tmb: the game ended after %llu frames: %s\n", static_cast<unsigned long long>(frames),
                     host.endReason().empty() ? "every thread ended" : host.endReason().c_str());
        return host.endReason().rfind("FAULT", 0) == 0 ? 1 : 0;
    };
    game.stop = [&] { host.requestStop(); };
    game.framesEnded = [&] { return host.framesEnded(); };
    game.saveState = [&](int slot) { host.requestSave(bozo::app::stateSlotPath(slot)); };
    game.loadState = [&](int slot) { host.requestLoad(bozo::app::stateSlotPath(slot)); };

    // PC SETTINGS in the game's Options screen (runtime/tmb_menu.cpp): the window's video settings and save states.
    tmb::menu::Hooks menuHooks;
    menuHooks.videoShared = [] { return bozo::app::video::shared(); };
    menuHooks.videoApply = [](const bozo::app::video::Settings &s) { bozo::app::video::post(s, true); };
    menuHooks.texturePackFolder = [](const std::string &s) { return bozo::app::video::texturePackFolder(s); };
    menuHooks.stateSlot = [] { return bozo::app::stateSlot(); };
    menuHooks.setStateSlot = [](int slot) { bozo::app::setStateSlot(slot); };
    menuHooks.slotSummary = [](int slot) { return bozo::app::stateSlotSummary(slot); };
    menuHooks.saveState = [&](int slot)
    {
        host.requestSave(bozo::app::stateSlotPath(slot));
        bozo::app::captureStatePicture(slot); // the slot's picture, as F5 takes it
        return true;
    };
    menuHooks.loadState = [&](int slot)
    {
        if (tmb::rules::online())
        {
            std::fprintf(stderr, "[tmb:online] save-state load from PC SETTINGS ignored while online\n");
            return false;
        }
        host.requestLoad(bozo::app::stateSlotPath(slot));
        return true;
    };
    menuHooks.quit = [&] { host.requestStop(); };
    menuHooks.widescreenAspect = [] { return bozo::app::video::widescreenAspect(bozo::app::video::shared().applied); };
    menuHooks.hudAspect = []
    {
        const bozo::app::video::Settings applied = bozo::app::video::shared().applied;
        return bozo::app::video::hudShapeAspect(bozo::app::video::hudShape(applied));
    };
    menuHooks.setPictureAspect = [](float aspect) { bozo::app::setPictureAspect(aspect); };
    // True while an online match runs or an ONLINE / LAN page is open (runtime/tmb_overrides.cpp): drop "pause in
    // background" and the pacer's background hold, and put the setting back after. SPLIT SCREEN and offline modes
    // keep the player's setting.
    menuHooks.keepFramesGoing = [](bool keepGoing)
    {
        static int restore = -1; // -1 no change, 0 leave as is, 1 put pauseInBackground back on
        if (keepGoing)
        {
            if (restore < 0)
            {
                const bozo::app::video::Shared shared = bozo::app::video::shared();
                if (shared.open && shared.applied.pauseInBackground)
                {
                    restore = 1;
                    bozo::app::video::Settings changed = shared.applied;
                    changed.pauseInBackground = false;
                    bozo::app::video::post(changed, false);
                }
                else
                {
                    restore = 0;
                }
            }
            bozo::app::FramePacer::backgroundHold().store(false, std::memory_order_release);
            return;
        }
        if (restore > 0)
        {
            bozo::app::video::Settings changed = bozo::app::video::shared().applied;
            changed.pauseInBackground = true;
            bozo::app::video::post(changed, false);
        }
        restore = -1;
    };
    bozo::app::video::offerWidescreen(true); // runtime/tmb_widescreen.cpp
    bozo::app::video::offerWidescreenUltrawide(true);
    bozo::app::video::offerHudShapes(true);
    tmb::menu::setHooks(std::move(menuHooks));
    // The open ONLINE / LAN page's keyboard and player 1's gamepad (runtime/tmb_multiplayer.h). Installed before
    // SDL_Init inside runWindow: SDL_AddEventWatch works before it, and SDL_Quit clears the watch list at the end.
    if (!SDL_AddEventWatch(pageEventWatch, nullptr))
        std::fprintf(stderr, "tmb: page input watch: %s\n", SDL_GetError());
    bozo::app::observe::addPadFilter(matchPadFilter, nullptr);
#if TMB_HAS_NET
    tw::net::Online::Settings netSettings;
    netSettings.name = playerName;
    netSettings.pass = launcherPass;
    // TMB_SERVER is read once and then removed from the game's environment, like TMB_PASS (SECURITY_REVIEW S6).
    if (const char *server = std::getenv("TMB_SERVER"))
        netSettings.server = server;
#ifdef _WIN32
    SetEnvironmentVariableW(L"TMB_SERVER", nullptr);
    _putenv_s("TMB_SERVER", "");
#else
    unsetenv("TMB_SERVER");
#endif
    netSettings.alone = true; // a host may start with computer cars only, and others join later
    if (const char *alone = std::getenv("TMB_ONLINE_ALONE"))
        netSettings.alone = std::string(alone) != "0";
    netSettings.maps = std::filesystem::absolute(std::filesystem::path(opt.elf).parent_path() / "online" / "maps").string();
    netSettings.build = buildStamp();
    tw::net::Plug plug(std::move(netSettings));
#endif
    return bozo::app::runWindow(window, game, &pad);
}
