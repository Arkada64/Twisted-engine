// MULTIPLAYER opens with one controller (decomp/src/ui.cpp, uiTitle_Main) onto our page: ONLINE, LAN, SPLIT SCREEN.
// The page is drawn like the PC SETTINGS pages (runtime/tmb_menu.cpp): the game's font, the pad read by uiGetInput.
// ONLINE and LAN show "NOT READY YET" for now. SPLIT SCREEN restores screen 2's own 3D labels and hands every later
// frame to the game's uiGameModes_MP, which asks for the other controllers itself.
//
// Screen 2 is still the active shell screen on our page. Its 3D menu labels are its menu entries' cs objects
// (ShellInfo::entries[2][1..4]); their drawMe is cleared while our page is up and set again on SPLIT SCREEN.
#include "tmb_multiplayer.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"

#include "bozo/port.h"

#include <cstring>
#include <algorithm>
#include <initializer_list>
#include <string>

namespace tmb::multiplayer
{
    namespace
    {
        constexpr uint32_t kUiGameModesMP = 0x00195408u, kUiSetScreen = 0x00199b30u;
        constexpr uint32_t kUiGetInput = 0x00199880u, kFontSetColor = 0x001c4258u, kFontSetSizes = 0x001c4700u,
                           kFontSetCursor = 0x001c47b8u, kFontPrint = 0x001c47d8u, kFontPrintCentered = 0x001c4568u,
                           kPlaySound = 0x00179720u;
        constexpr uint32_t kShellPointer = 0x004fad28u, kShellSound = 0x1a144u;
        constexpr uint32_t kNextScreen = 0x004fb148u, kTransitioning = 0x004fb1acu,
                           kNextMovie = 0x004fb1d8u, kFlashEnable = 0x004fb3a8u, kButtonToFlash = 0x004fb3acu,
                           kUiCheckPads = 0x004fb358u, kUp = 0x004fb368u, kDown = 0x004fb36cu,
                           kTriangle = 0x004fb374u, kCross = 0x004fb37cu;
        // ShellInfo, from the shell pointer: screen 2's item count (+0x19a58) and menu entries (+0x1f90 + 2 * 0x3c0,
        // each 0x30 bytes with the cs pointer at +0x20).
        constexpr uint32_t kMenusItemCount2 = 0x0019a58u, kEntries = 0x001f90u,
                           kEntryStride = 0x30u, kEntryScreenStride = 0x3c0u, kEntryCs = 0x20u, kScreen2 = 2u;
        constexpr uint32_t kCsDrawMe = 0xcu;
        constexpr int kSoundDown = 0, kSoundUp = 1, kSoundAccept = 2, kSoundBack = 3;
        constexpr int kItemCount = 3;
        constexpr const char *kItems[kItemCount] = {"ONLINE", "LAN", "SPLIT SCREEN"};
        constexpr uint32_t kItemY[kItemCount] = {0x6a0u, 0x8b0u, 0xac0u};

        bool g_onSplit = false; // SPLIT SCREEN was picked: the game's own uiGameModes_MP runs
        bool g_atTop = false;   // our MULTIPLAYER top page (ONLINE / LAN / SPLIT SCREEN) is the page on screen
        bool g_pageOpen = false; // an ONLINE or LAN page from outside is open
        int g_line = 0;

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
        void setByte(uint8_t *rdram, uint32_t address, uint8_t value)
        {
            *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1) = value;
        }

        // The game's functions on a copy of the context, so the game thread's registers stay its own.
        struct Guest
        {
            uint8_t *rdram;
            PS2Runtime *rt;
            R5900Context copy;
            uint32_t text = 0u;

            Guest(uint8_t *memory, const R5900Context *ctx, PS2Runtime *runtime) : rdram(memory), rt(runtime), copy(*ctx)
            {
                const uint32_t frame = (getRegU32(ctx, 29) - 0x200u) & ~0xFu;
                SET_GPR_U32(&copy, 29, frame);
                copy.leaving = 0;
                text = (frame + 0x20u) & 0x1FFFFFFu;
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
            uint32_t result() const { return getRegU32(&copy, 2); }
            uint32_t string(const std::string &s)
            {
                const size_t n = s.size() < 255u ? s.size() : 255u;
                std::memcpy(tmb::blocks::guestAt(rdram, text, static_cast<uint32_t>(n)), s.data(), n);
                *tmb::blocks::guestAt(rdram, text + n, 1) = 0;
                return text;
            }
            void sound(uint32_t shell, int which)
            {
                call(&playShellSFXSound__10ShellSoundi_0x179720, kPlaySound, {shell + kShellSound, static_cast<uint32_t>(which)});
            }
            void color(uint32_t r, uint32_t g, uint32_t b) { call(&fontSetColor__Fiiii_0x1c4258, kFontSetColor, {0u, r, g, b}); }
            void sizes(bool large)
            {
                const float k = large ? 1.6f : 1.5f;
                call(&fontSetCharSizesInSubPixels__Fiiiii_0x1c4700, kFontSetSizes,
                     {0u, static_cast<uint32_t>(static_cast<int32_t>(12.0f * k * 16.0f + 0.5f)),
                      static_cast<uint32_t>(static_cast<int32_t>(13.0f * k * 16.0f + 0.5f)),
                      static_cast<uint32_t>(-48), 48u});
            }
            void printCentered(int32_t x, int32_t y, const std::string &s)
            {
                call(&fontSetCursorAtSubPixel__Fiii_0x1c47b8, kFontSetCursor, {0u, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
                call(&fontSpritePrintCentered__FiPc_0x1c4568, kFontPrintCentered, {0u, string(s)});
            }
            void title(const std::string &s)
            {
                color(0x29u, 0x1Eu, 0x0Eu);
                sizes(true);
                printCentered(0x1400, 0x100, s);
            }
        };

        // Screen 2's own 3D menu labels: shown (1) or hidden (0).
        void showScreen2Items(uint8_t *rdram, uint32_t shell, bool shown)
        {
            const uint32_t count = word(rdram, shell + kMenusItemCount2);
            const uint32_t row = shell + kEntries + kScreen2 * kEntryScreenStride;
            for (uint32_t i = 1; i <= count && i < 20u; ++i)
            {
                const uint32_t cs = word(rdram, row + i * kEntryStride + kEntryCs);
                if (cs != 0u)
                    setByte(rdram, cs + kCsDrawMe, shown ? 1u : 0u);
            }
        }

        void resetPage()
        {
            g_onSplit = false;
            g_atTop = false;
            g_pageOpen = false;
            g_line = 0;
        }

        void uiSetScreenOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            resetPage();
            tmb::original(uiSetScreen__Fv_0x199b30, rdram, ctx, runtime);
        }

        void drawPage(Guest &g)
        {
            g.title("MULTIPLAYER");
            for (int i = 0; i < kItemCount; ++i)
            {
                const bool selected = i == g_line;
                if (selected)
                    g.color(0x60u, 0x4Cu, 0x36u);
                else
                    g.color(0x30u, 0x26u, 0x1Cu);
                g.sizes(selected);
                g.printCentered(0x1400, static_cast<int32_t>(kItemY[i]), kItems[i]);
            }
            if (g_line == 0 || g_line == 1)
            {
                g.color(0x6Cu, 0x1Au, 0x1Cu);
                g.sizes(false);
                g.printCentered(0x1400, 0x14A0, "NOT READY YET");
            }
        }

        void uiGameModesMPOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t shell = word(rdram, kShellPointer);
            if (!bozo::port::nativeGraphics(runtime) || shell == 0u)
            {
                tmb::original(uiGameModes_MP__Fv_0x195408, rdram, ctx, runtime);
                return;
            }
            if (g_onSplit)
            {
                // The game's own screen 2: its layout, labels, descriptions and choices are unchanged.
                tmb::original(uiGameModes_MP__Fv_0x195408, rdram, ctx, runtime);
                return;
            }

            g_atTop = true;
            showScreen2Items(rdram, shell, false);
            Guest g(rdram, ctx, runtime);
            setWord(rdram, kUiCheckPads, 0u);
            g.call(&uiGetInput__Fv_0x199880, kUiGetInput, {});

            const bool up = word(rdram, kUp) != 0u, down = word(rdram, kDown) != 0u;
            const bool cross = word(rdram, kCross) != 0u, triangle = word(rdram, kTriangle) != 0u;
            if (up || down)
            {
                g_line = (g_line + (up ? kItemCount - 1 : 1)) % kItemCount;
                g.sound(shell, up ? kSoundUp : kSoundDown);
            }
            else if (cross)
            {
                setWord(rdram, kCross, 0u);
                if (g_line == 2)
                {
                    // SPLIT SCREEN: restore the game's own screen 2 and let its own menu run from the next frame.
                    g.sound(shell, kSoundAccept);
                    showScreen2Items(rdram, shell, true);
                    g_onSplit = true;
                    g_atTop = false;
                    ctx->pc = getRegU32(ctx, 31);
                    return;
                }
            }
            else if (triangle)
            {
                setWord(rdram, kTriangle, 0u);
                g.sound(shell, kSoundBack);
                setWord(rdram, kTransitioning, 1u);
                setWord(rdram, kFlashEnable, 1u);
                setWord(rdram, kNextMovie, 2u);
                setWord(rdram, kButtonToFlash, 2u);
                setWord(rdram, kNextScreen, 0u);
                g_atTop = false; // leaving MULTIPLAYER (next screen is the title): offline again
            }

            drawPage(g);
            ctx->pc = getRegU32(ctx, 31);
        }
    }

    bool onlinePageOpen()
    {
        return g_pageOpen || (g_atTop && !g_onSplit && (g_line == 0 || g_line == 1));
    }

    void install(tmb::Registry &runtime)
    {
        runtime.registerFunction(kUiSetScreen, &uiSetScreenOverride);
        runtime.registerFunction(kUiGameModesMP, &uiGameModesMPOverride);
    }
}
