// MULTIPLAYER opens with one controller (decomp/src/ui.cpp, uiTitle_Main) onto our top page: ONLINE, LAN, SPLIT
// SCREEN. The page is drawn like the PC SETTINGS pages (runtime/tmb_menu.cpp): the game's font, the pad read by
// uiGetInput. ONLINE and LAN show "NOT READY YET" until setPages() gives us pages from outside; then choosing ONLINE
// or LAN opens that page (runtime/tmb_multiplayer.h) and we draw it and pass on its buttons and typing. SPLIT SCREEN
// restores screen 2's own 3D labels and hands every later frame to the game's uiGameModes_MP, which asks for the
// other controllers itself.
//
// Screen 2 is still the active shell screen on our pages. Its 3D menu labels are its menu entries' cs objects
// (ShellInfo::entries[2][1..4]); their drawMe is cleared while our page is up and set again on SPLIT SCREEN.
#include "tmb_multiplayer.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"

#include "bozo/port.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tmb::twod
{
    void menuTriangles(const float *xy, const uint32_t *rgba, uint32_t corners); // tmb_2d.cpp
}

namespace tmb::widescreen
{
    float menuWidth(); // tmb_widescreen.cpp
}

namespace tmb::multiplayer
{
    namespace
    {
        constexpr uint32_t kUiGameModesMP = 0x00195408u, kUiSetScreen = 0x00199b30u, kUiCarSel = 0x001963b0u,
                           kUiLvlSel = 0x001976b0u, kUiFilmClutter = 0x0019a710u;
        constexpr uint32_t kUiGetInput = 0x00199880u, kFontSetColor = 0x001c4258u, kFontSetSizes = 0x001c4700u,
                           kFontSetCursor = 0x001c47b8u, kFontPrint = 0x001c47d8u, kFontPrintCentered = 0x001c4568u,
                           kPlaySound = 0x00179720u;
        constexpr uint32_t kShellPointer = 0x004fad28u, kShellSound = 0x1a144u;
        constexpr uint32_t kNextScreen = 0x004fb148u, kTransitioning = 0x004fb1acu,
                           kNextMovie = 0x004fb1d8u, kFlashEnable = 0x004fb3a8u, kButtonToFlash = 0x004fb3acu,
                           kUiCheckPads = 0x004fb358u, kLeft = 0x004fb360u, kRight = 0x004fb364u,
                           kUp = 0x004fb368u, kDown = 0x004fb36cu, kSquare = 0x004fb370u,
                           kTriangle = 0x004fb374u, kCircle = 0x004fb378u, kCross = 0x004fb37cu,
                           kExitUi = 0x004fb3e0u, kLoadBarCount = 0x004fb1a8u;
        // ShellInfo, from the shell pointer: screen 2's item count (+0x19a58) and menu entries (+0x1f90 + 2 * 0x3c0,
        // each 0x30 bytes with the cs pointer at +0x20).
        constexpr uint32_t kMenusItemCount2 = 0x0019a58u, kEntries = 0x001f90u,
                           kEntryStride = 0x30u, kEntryScreenStride = 0x3c0u, kEntryCs = 0x20u, kScreen2 = 2u;
        constexpr uint32_t kCsDrawMe = 0xcu;
        constexpr int kSoundDown = 0, kSoundUp = 1, kSoundAccept = 2, kSoundBack = 3;
        constexpr int kItemCount = 3;
        constexpr const char *kItems[kItemCount] = {"ONLINE", "LAN", "SPLIT SCREEN"};
        constexpr int32_t kItemX = 328 * 16; // the middle of the painted board
        constexpr uint32_t kItemY[kItemCount] = {0xD60u, 0x1060u, 0x1360u}; // 214, 262 and 310: under the picture's own "today's flavors"

        // External page layout, in the menus' 640x448 pixels (font coordinates are 16 subpixels to a pixel).
        constexpr int32_t kMarginLeft = 32, kMarginRight = 608, kListTop = 76, kRowGap = 28;
        constexpr int32_t kSplitLeftRight = 300, kSplitPeopleLeft = 320;
        constexpr int32_t kNoticeY = 0x14A0, kHelpY = 372 * 16;
        constexpr int kMaxVisibleRows = 8;
        constexpr int kMaxQueuedButtons = 64, kMaxQueuedChars = 256;

        bool g_onSplit = false;  // SPLIT SCREEN was picked: the game's own uiGameModes_MP runs
        bool g_atTop = false;    // our MULTIPLAYER top page (ONLINE / LAN / SPLIT SCREEN) is the page on screen
        bool g_pageOpen = false; // an ONLINE or LAN page from outside is open
        int g_line = 0;

        Pages g_pages;
        std::mutex g_inputMutex;
        std::deque<Button> g_buttons;
        std::deque<char32_t> g_chars;
        std::atomic<bool> g_inputOpen{false};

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

        constexpr int32_t px16(int32_t pixels) { return pixels * 16; }

        // The font's character size for a scale: the same sizes as the top page (1.5 and 1.6) plus 1.4 for people.
        int32_t fontWidth(float k) { return static_cast<int32_t>(12.0f * k * 16.0f + 0.5f); }
        int32_t advanceFor(float k) { return fontWidth(k) - 48; }

        // The game's font has space (0x20), 0x21..0x60 and lowercase a-z (which it draws as capitals). Everything else
        // from a player or a match title is dropped: control bytes, DEL, high bytes and UTF-8 continuation bytes.
        std::string fontChars(const std::string &raw)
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

        // Sanitised and cut to the width that fits (maxSubpixels is in font subpixels). Never a format string: the
        // game's print takes the bytes as they are (Guest::string).
        std::string fitText(const std::string &raw, int32_t maxSubpixels, float scale)
        {
            std::string text = fontChars(raw);
            const int32_t advance = advanceFor(scale);
            if (advance <= 0 || maxSubpixels <= 0)
                return {};
            const int32_t maxChars = maxSubpixels / advance;
            if (maxChars <= 0)
                return {};
            if (static_cast<int32_t>(text.size()) > maxChars)
                text.resize(static_cast<size_t>(maxChars));
            return text;
        }

        // A setting's right text shows the arrows that left and right change it: "< value >". The value is cut so
        // the arrows stay even on a long text.
        std::string fitSettingRight(const std::string &raw, int32_t maxSubpixels, float scale)
        {
            const std::string value = fontChars(raw);
            const int32_t advance = advanceFor(scale);
            if (advance <= 0 || maxSubpixels < advance * 3)
                return {};
            const int32_t maxChars = maxSubpixels / advance;
            if (maxChars <= 4)
                return "< >";
            const size_t keep = std::min(value.size(), static_cast<size_t>(maxChars - 4));
            return "< " + value.substr(0, keep) + " >";
        }

        // The pages' plain shapes until the painted ones are there. Colours 0xRRGGBB, as on a screen.
        constexpr uint32_t kGold = 0xA87C50u, kBright = 0xFFC66Cu, kLabel = 0xC8A468u, kDim = 0x5E4A36u, kBar = 0x5A3A1Eu, kWarn = 0xE8583Cu,
                           kStrap = 0x8A5E3Cu, kHole = 0x0A0706u, kNews = 0x8F9A80u;
        // The pages are laid out on TMB Online's 640 pixels; in a wider picture their places go apart, over all of it. Letters
        // and lines keep their size.
        float g_wide = 1.0f;
        float W(float x) { return 320.0f + (x - 320.0f) * g_wide; }
        uint32_t gs(uint32_t rgb, uint32_t alpha = 0x80u) { return (rgb >> 17 & 0x7fu) | (rgb >> 9 & 0x7fu) << 8 | (rgb >> 1 & 0x7fu) << 16 | alpha << 24; }
        void rect(float x0, float y0, float x1, float y1, uint32_t top, uint32_t bottom, uint32_t alpha = 0x80u)
        {
            const float xy[12] = {x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1};
            const uint32_t t = gs(top, alpha), b = gs(bottom, alpha), c[6] = {t, t, b, t, b, b};
            tmb::twod::menuTriangles(xy, c, 6u);
        }
        void rect(float x0, float y0, float x1, float y1, uint32_t rgb) { rect(x0, y0, x1, y1, rgb, rgb); }
        void frame(float x0, float y0, float x1, float y1, float w, uint32_t rgb)
        {
            rect(x0, y0, x1, y0 + w, rgb), rect(x0, y1 - w, x1, y1, rgb), rect(x0, y0 + w, x0 + w, y1 - w, rgb), rect(x1 - w, y0 + w, x1, y1 - w, rgb);
        }
        void disc(float x, float y, float radius, uint32_t rgb)
        {
            constexpr int kSides = 12;
            float xy[kSides * 6];
            uint32_t c[kSides * 3];
            for (int i = 0; i < kSides; ++i)
            {
                const float a = 6.2831853f * static_cast<float>(i) / kSides, b = 6.2831853f * static_cast<float>(i + 1) / kSides;
                const float p[6] = {x, y, x + radius * std::cos(a), y + radius * std::sin(a), x + radius * std::cos(b), y + radius * std::sin(b)};
                std::copy(p, p + 6, xy + i * 6);
            }
            std::fill(c, c + kSides * 3, gs(rgb));
            tmb::twod::menuTriangles(xy, c, kSides * 3u);
        }
        // The backdrop: TMB Online's riveted brown plate with a torn edge, over the whole picture, also a wide one.
        void plate()
        {
            rect(W(0) - 80, 0, W(640) + 80, 448, kHole);
            rect(W(0), 6, W(640), 436, 0x3A2C27u, 0x2C2326u);
            static constexpr float kTorn[] = {5, 9, 6, 12, 7, 10, 4, 8, 11, 6, 9, 5, 10, 7, 12, 8, 5};
            for (int i = 0; i < 16; ++i)
                for (const bool low : {false, true})
                {
                    const float x0 = W(40.0f * static_cast<float>(i)), x1 = W(40.0f * static_cast<float>(i + 1)), d0 = kTorn[low ? 16 - i : i], d1 = kTorn[low ? 15 - i : i + 1];
                    const float edge = low ? 437.0f : 5.0f, in = low ? -1.0f : 1.0f;
                    const float xy[12] = {x0, edge, x1, edge, x0, edge + in * d0, x1, edge, x1, edge + in * d1, x0, edge + in * d0};
                    uint32_t c[6];
                    std::fill(c, c + 6, gs(kHole));
                    tmb::twod::menuTriangles(xy, c, 6u);
                }
            for (const float x : {W(33.0f), W(618.0f)})
                disc(x, 29, 8.0f, 0x17100Eu), disc(x - 1, 28, 6.0f, 0x6E5C50u), disc(x - 1, 28, 3.0f, 0x3A2C27u);
        }
        // A controller's button: "X", "O", "S" (square), "T" (triangle).
        void padButton(const std::string &which, float x, float y)
        {
            disc(x, y, 8.0f, 0x0C0A09u), disc(x, y, 7.0f, 0x2B2826u);
            if (which == "O")
                disc(x, y, 4.5f, 0xD8604Au), disc(x, y, 3.0f, 0x2B2826u);
            else if (which == "S")
                frame(x - 4, y - 4, x + 4, y + 4, 1.5f, 0xC987B8u);
            else if (which == "T" || which == "X")
            {
                const float t[6] = {x, y - 5, x + 5, y + 3.5f, x - 5, y + 3.5f}, in[6] = {x, y - 2, x + 2.4f, y + 2, x - 2.4f, y + 2};
                const float k[12] = {x - 4, y - 3, x - 3, y - 4, x + 4, y + 3, x - 4, y - 3, x + 4, y + 3, x + 3, y + 4};
                const float l[12] = {x + 4, y - 3, x + 3, y - 4, x - 4, y + 3, x + 4, y - 3, x - 4, y + 3, x - 3, y + 4};
                uint32_t c[6];
                std::fill(c, c + 6, gs(which == "T" ? 0x5FB89Au : 0x8FA8DCu));
                if (which == "T")
                {
                    tmb::twod::menuTriangles(t, c, 3u);
                    std::fill(c, c + 6, gs(0x2B2826u));
                    tmb::twod::menuTriangles(in, c, 3u);
                }
                else
                    tmb::twod::menuTriangles(k, c, 6u), tmb::twod::menuTriangles(l, c, 6u);
            }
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
            void color(uint32_t rgb) { color(rgb >> 17 & 0x7fu, rgb >> 9 & 0x7fu, rgb >> 1 & 0x7fu); } // 0xRRGGBB as on a screen
            void color(uint32_t r, uint32_t g, uint32_t b) { call(&fontSetColor__Fiiii_0x1c4258, kFontSetColor, {0u, r, g, b}); }
            void sizes(float k)
            {
                call(&fontSetCharSizesInSubPixels__Fiiiii_0x1c4700, kFontSetSizes,
                     {0u, static_cast<uint32_t>(fontWidth(k)),
                      static_cast<uint32_t>(static_cast<int32_t>(13.0f * k * 16.0f + 0.5f)),
                      static_cast<uint32_t>(-48), 48u});
            }
            void printAt(int32_t x, int32_t y, const std::string &s)
            {
                call(&fontSetCursorAtSubPixel__Fiii_0x1c47b8, kFontSetCursor, {0u, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
                call(&fontSpritePrint__FiPc_0x1c47d8, kFontPrint, {0u, string(s)});
            }
            void printCentered(int32_t x, int32_t y, const std::string &s)
            {
                call(&fontSetCursorAtSubPixel__Fiii_0x1c47b8, kFontSetCursor, {0u, static_cast<uint32_t>(x), static_cast<uint32_t>(y)});
                call(&fontSpritePrintCentered__FiPc_0x1c4568, kFontPrintCentered, {0u, string(s)});
            }
            void title(const std::string &s)
            {
                color(0x29u, 0x1Eu, 0x0Eu);
                sizes(1.6f);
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

        void clearInputQueue()
        {
            std::lock_guard<std::mutex> lock(g_inputMutex);
            g_buttons.clear();
            g_chars.clear();
        }

        void takeInput(std::vector<Button> &buttons, std::vector<char32_t> &chars)
        {
            std::lock_guard<std::mutex> lock(g_inputMutex);
            buttons.assign(g_buttons.begin(), g_buttons.end());
            chars.assign(g_chars.begin(), g_chars.end());
            g_buttons.clear();
            g_chars.clear();
        }

        void closeExternalPage(bool notify)
        {
            const bool wasOpen = g_pageOpen;
            g_pageOpen = false;
            g_inputOpen.store(false, std::memory_order_release);
            clearInputQueue();
            if (notify && wasOpen)
            {
                const std::function<void()> closed = g_pages.closed;
                if (closed)
                    closed();
            }
        }

        void resetPage()
        {
            g_onSplit = false;
            g_atTop = false;
            g_line = 0;
            closeExternalPage(true);
        }

        // The match is about to load: uiMain leaves, or the shutters close first (startMatch, LoadingBarBackground).
        bool exitUiRequested(const uint8_t *rdram) { return word(rdram, kExitUi) != 0u || word(rdram, kLoadBarCount) != 0u; }

        void clearButtonFlags(uint8_t *rdram)
        {
            setWord(rdram, kUp, 0u);
            setWord(rdram, kDown, 0u);
            setWord(rdram, kLeft, 0u);
            setWord(rdram, kRight, 0u);
            setWord(rdram, kSquare, 0u);
            setWord(rdram, kTriangle, 0u);
            setWord(rdram, kCircle, 0u);
            setWord(rdram, kCross, 0u);
        }

        // The game's own car select and level select, borrowed by an open page. uiCarSel is entered as the first of two
        // players of a deathmatch, uiLvlSel as mode 7's, whose levels are the TwoP_Levels table; every car and level is
        // open meanwhile and the locks and the table are put back at the end. Both ask for their next screen when
        // something is picked (the other player's car select, the computer cars) or triangle goes back (screen 2): both
        // then come back to screen 2, our page. The page is asked every frame from uiFilmClutter, which uiMain calls on
        // every frame, also while the screens change.
        enum class Trip { None, Car, Level };
        constexpr uint32_t kProgress = 0x18000u, kCarLocked = kProgress + 0x218cu, kLevelLocked = kProgress + 0x21ccu, kCarLocks = 16u, kLevels = 21u,
                           kPlayerCar = kProgress + 0x1da4u, kLevelPicked = kProgress + 0x2354u, kGameMode = kProgress + 0x235cu, kNumPlayers = kProgress + 0x2360u,
                           kCarSelectId = 0x1a2c8u, kCarCount = 15u, kTwoPLevels = 0x486a58u, kChosenCars = 0x486918u;
        constexpr uint32_t kScreen = 0x004fb144u, kMovieIsPlaying = 0x004fb7a4u, kMovieTriggered = 0x004fb1bcu;
        constexpr uint32_t kCurrentCar = 0x004fb298u, kCurrentLevel = 0x004fb29cu, kFirstLevelMovie = 0x004fb268u, kCarInfo = 0x004fb1f4u,
                           kWhoPicks = 0x004fb3dcu, kScreenCar = 3u, kScreenLevel = 5u, kMovieCars = 5u, kMovieLevels = 0x45u, kMovieMenu = 0x77u;
        constexpr const char *kLevelNames[kLevels] = {"SUBURB", "JUNKYARD", "FREEWAY", "PRISON", "ROOFTOP", "CITY", "LOOP", "DEATH1", "DEATH2", "DEATH3", "DEATH4",
                                                      "DEATH5", "DEATH6", "ROOFTOP2", "STADIUM", "SHIP", "ASYLUM", "MINICITY", "MINIBURB", "JUNK2", "ROOFBOSS"};
        Trip g_trip = Trip::None;
        int g_cover = 0; // frames our page still stands over the change to one of them
        std::array<uint32_t, kCarLocks> g_carLocks{};
        std::array<uint32_t, kLevels> g_levelLocks{}, g_levelTable{};
        std::function<void(uint32_t)> g_carPicked;
        std::function<void(const std::string &)> g_levelPicked;
        uint8_t *g_ram = nullptr; // our pages' frame: for chooseCar and chooseLevel, called from `press`

        int levelIndex(const std::string &name)
        {
            for (uint32_t i = 0; i < kLevels; ++i)
                if (std::string(kLevelNames[i]).size() == name.size() &&
                    std::equal(name.begin(), name.end(), kLevelNames[i], [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }))
                    return static_cast<int>(i);
            return -1;
        }

        void beginTrip(uint8_t *rdram, Trip trip)
        {
            const uint32_t shell = word(rdram, kShellPointer);
            for (uint32_t i = 0; i < kCarLocks; ++i)
                g_carLocks[i] = word(rdram, shell + kCarLocked + i * 4u), setWord(rdram, shell + kCarLocked + i * 4u, 0u);
            for (uint32_t i = 0; i < kLevels; ++i)
            {
                g_levelLocks[i] = word(rdram, shell + kLevelLocked + i * 4u), setWord(rdram, shell + kLevelLocked + i * 4u, 0u);
                g_levelTable[i] = word(rdram, kTwoPLevels + i * 4u);
            }
            g_trip = trip;
            std::fprintf(stderr, "[tmb:menu] to the %s select\n", trip == Trip::Car ? "car" : "level");
            clearInputQueue();
            g_inputOpen.store(false, std::memory_order_release); // the game's own screen reads the pad again
            clearButtonFlags(rdram);
            setWord(rdram, shell + kNumPlayers, 2u);
            setWord(rdram, kWhoPicks, 0u);
            setWord(rdram, kCarInfo, 0u);
            setWord(rdram, kFirstLevelMovie, 0u);
            setWord(rdram, kFlashEnable, 0u);
            setWord(rdram, kTransitioning, 1u);
            g_cover = 240;
        }
        void endTrip(uint8_t *rdram)
        {
            if (g_trip == Trip::None)
                return;
            const uint32_t shell = word(rdram, kShellPointer);
            for (uint32_t i = 0; i < kCarLocks; ++i)
                setWord(rdram, shell + kCarLocked + i * 4u, g_carLocks[i]), setWord(rdram, kChosenCars + i * 4u, 0u);
            for (uint32_t i = 0; i < kLevels; ++i)
                setWord(rdram, shell + kLevelLocked + i * 4u, g_levelLocks[i]), setWord(rdram, kTwoPLevels + i * 4u, g_levelTable[i]);
            g_trip = Trip::None, g_carPicked = nullptr, g_levelPicked = nullptr;
        }

        // After a frame of the borrowed screen: something was picked, or the player goes back. Both lead to screen 2.
        void afterBorrowed(uint8_t *rdram, bool leavingBefore)
        {
            if (leavingBefore || word(rdram, kTransitioning) != 1u)
                return;
            const uint32_t shell = word(rdram, kShellPointer);
            const bool picked = word(rdram, kNextScreen) != kScreen2;
            setWord(rdram, kNextScreen, kScreen2);
            setWord(rdram, kNextMovie, kMovieMenu);
            g_cover = 600; // until our page draws itself again
            setWord(rdram, kWhoPicks, 0u);
            setWord(rdram, kCurrentCar, 0u);
            setWord(rdram, kFirstLevelMovie, 0u);
            const uint32_t level = word(rdram, shell + kLevelPicked);
            setWord(rdram, kCurrentLevel, 0u);
            std::fprintf(stderr, "[tmb:menu] %s select: %s\n", g_trip == Trip::Car ? "car" : "level", picked ? "picked" : "back");
            if (!picked || !g_pageOpen)
                return;
            if (g_trip == Trip::Car && g_carPicked)
                g_carPicked(word(rdram, shell + kPlayerCar));
            else if (g_trip == Trip::Level && g_levelPicked && level < kLevels)
            {
                std::string name = kLevelNames[level];
                for (char &c : name)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                g_levelPicked(name);
            }
        }
        RecompiledFunction g_carSelBefore = nullptr, g_lvlSelBefore = nullptr; // tmb_cheats.cpp's
        void uiCarSelOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool leaving = word(rdram, kTransitioning) != 0u;
            tmb::original(g_carSelBefore ? g_carSelBefore : uiCarSel__Fv_0x1963b0, rdram, ctx, runtime);
            if (g_trip == Trip::Car)
                afterBorrowed(rdram, leaving);
        }
        void uiLvlSelOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool leaving = word(rdram, kTransitioning) != 0u;
            tmb::original(g_lvlSelBefore ? g_lvlSelBefore : uiLvlSel__Fv_0x1976b0, rdram, ctx, runtime);
            if (g_trip == Trip::Level)
                afterBorrowed(rdram, leaving);
        }
        void drawExternalPage(Guest &g, const Page &page);
        // Between our page and the game's car or level select (and back) uiMain shows screen 2's own picture, the painted board,
        // for as long as the next film takes to come. Our page stays over it: on the way there until that film runs, on the way
        // back until our page is drawn by itself (uiGameModesMPOverride).
        void coverChange(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, const Page &page)
        {
            if (g_cover <= 0)
                return;
            --g_cover;
            const bool there = word(rdram, kNextScreen) != kScreen2;
            if (!g_pageOpen || exitUiRequested(rdram) || word(rdram, kTransitioning) == 0u ||
                (there && word(rdram, kMovieTriggered) == 1u && word(rdram, kMovieIsPlaying) == 1u))
            {
                g_cover = 0;
                return;
            }
            Guest g(rdram, ctx, runtime);
            drawExternalPage(g, page);
        }
        void uiFilmClutterOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_trip != Trip::None && g_pageOpen)
            {
                const std::function<bool(Page &)> pageCallback = g_pages.page;
                Page page;
                if (!pageCallback || !pageCallback(page))
                    closeExternalPage(false); // thrown out meanwhile: the way back leads to ONLINE / LAN / SPLIT SCREEN
                else
                    coverChange(rdram, ctx, runtime, page);
                if (exitUiRequested(rdram))
                    endTrip(rdram); // the match begins
            }
            tmb::original(uiFilmClutter__FP8_fvectorT0_0x19a710, rdram, ctx, runtime);
        }

        void uiSetScreenOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t next = word(rdram, kNextScreen);
            if (g_trip != Trip::None && next == (g_trip == Trip::Car ? kScreenCar : kScreenLevel))
                ; // on the way there; the page stays open
            else if (g_trip != Trip::None && next == kScreen2)
                endTrip(rdram);
            else
                endTrip(rdram), resetPage();
            tmb::original(uiSetScreen__Fv_0x199b30, rdram, ctx, runtime);
        }

        void drawPage(Guest &g)
        {
            // On the retail menu's board, below its painted "Today's Flavors" and left of the ice cream.
            for (int i = 0; i < kItemCount; ++i)
            {
                const bool selected = i == g_line;
                if (selected)
                    g.color(0x60u, 0x0Cu, 0x08u); // the sign's red
                else
                    g.color(0x1Cu, 0x10u, 0x0Au);
                g.sizes(selected ? 1.6f : 1.5f);
                g.printCentered(kItemX, static_cast<int32_t>(kItemY[i]), kItems[i]);
            }
            if ((g_line == 0 || g_line == 1) && !g_pages.page)
            {
                g.color(0x6Cu, 0x1Au, 0x1Cu);
                g.sizes(1.5f);
                g.printCentered(kItemX, 356 * 16, "NOT READY YET");
            }
        }

        // One list of rows: chosen row visible (scroll if there are more than fit), usable rows brighter than
        // unusable ones; settings show "< value >" on the right; long texts are cut to their column.
        void drawList(Guest &g, const std::vector<Row> &list, int32_t leftPx, int32_t rightPx, bool people)
        {
            const int count = static_cast<int>(list.size());
            if (count == 0)
                return;
            int chosen = -1;
            for (int i = 0; i < count; ++i)
                if (list[static_cast<size_t>(i)].chosen)
                {
                    chosen = i;
                    break;
                }
            int first = 0;
            if (chosen >= kMaxVisibleRows)
                first = chosen - kMaxVisibleRows + 1;
            if (first > count - kMaxVisibleRows)
                first = std::max(0, count - kMaxVisibleRows);
            const int last = std::min(count, first + kMaxVisibleRows);
            const int32_t fullSub = px16(rightPx - leftPx);

            for (int i = first; i < last; ++i)
            {
                const Row &row = list[static_cast<size_t>(i)];
                const bool selected = row.chosen;
                const float scale = people ? (selected ? 1.5f : 1.4f) : (selected ? 1.6f : 1.5f);
                if (row.usable)
                {
                    if (selected)
                        g.color(kBright);
                    else
                        g.color(kGold);
                }
                else
                    g.color(kDim);
                g.sizes(scale);
                const int32_t advance = advanceFor(scale);
                const int32_t maxRightSub = fullSub * 3 / 5;
                std::string right = (!people && row.setting) ? fitSettingRight(row.right, maxRightSub, scale)
                                                              : fitText(row.right, maxRightSub, scale);
                const int32_t rightWidth = right.empty() ? 0 : static_cast<int32_t>(right.size()) * advance;
                int32_t leftMax = fullSub;
                if (!right.empty())
                    leftMax = std::max<int32_t>(0, fullSub - rightWidth - advance);
                const std::string left = fitText(row.left, leftMax, scale);
                const int32_t y = px16(kListTop + (i - first) * kRowGap);
                if (selected && !people)
                    rect(static_cast<float>(leftPx - 6), y / 16.0f - 3.0f, static_cast<float>(rightPx + 6), y / 16.0f + 23.0f, kBar);
                if (!left.empty())
                    g.printAt(px16(leftPx), y, left);
                if (!right.empty())
                    g.printAt(px16(rightPx) - rightWidth, y, right);
            }
        }

        void drawPlain(Guest &g, const Page &page)
        {
            const int32_t fullSub = px16(kMarginRight - kMarginLeft);
            if (!page.rows.empty() && !page.people.empty())
            {
                drawList(g, page.rows, kMarginLeft, kSplitLeftRight, false);
                drawList(g, page.people, kSplitPeopleLeft, kMarginRight, true);
            }
            else if (!page.rows.empty())
            {
                drawList(g, page.rows, kMarginLeft, kMarginRight, false);
            }
            else if (!page.people.empty())
            {
                drawList(g, page.people, kMarginLeft, kMarginRight, true);
            }

            if (!page.notice.empty())
            {
                const std::string notice = fitText(page.notice, fullSub, 1.5f);
                if (!notice.empty())
                {
                    g.color(kWarn);
                    g.sizes(1.5f);
                    g.printCentered(0x1400, kNoticeY, notice);
                }
            }
            if (!page.help.empty())
            {
                const std::string help = fitText(page.help, fullSub, 1.5f);
                if (!help.empty())
                {
                    g.color(kGold);
                    g.sizes(1.5f);
                    g.printCentered(0x1400, kHelpY, help);
                }
            }
        }

        // Text at a pixel, cut at `right`; returns where it ended.
        float advancePx(float scale) { return static_cast<float>(advanceFor(scale)) / 16.0f; }
        float write(Guest &g, float x, float y, float right, const std::string &raw, float scale, uint32_t rgb)
        {
            const std::string text = fitText(raw, static_cast<int32_t>((right - x) * 16.0f), scale);
            if (text.empty())
                return x;
            g.color(rgb), g.sizes(scale);
            g.printAt(static_cast<int32_t>(x * 16.0f), static_cast<int32_t>(y * 16.0f), text);
            return x + static_cast<float>(text.size()) * advancePx(scale);
        }
        // The same at places of the 640 layout.
        float writeAt(Guest &g, float x, float y, float right, const std::string &raw, float scale, uint32_t rgb) { return write(g, W(x), y, W(right), raw, scale, rgb); }
        // The same ending at `right`.
        void writeRight(Guest &g, float left, float y, float right, const std::string &raw, float scale, uint32_t rgb)
        {
            const std::string text = fitText(raw, static_cast<int32_t>((right - left) * 16.0f), scale);
            write(g, right - static_cast<float>(text.size()) * advancePx(scale), y, right + 8.0f, text, scale, rgb);
        }
        void writeMiddle(Guest &g, float x, float y, float width, const std::string &raw, float scale, uint32_t rgb)
        {
            const std::string text = fitText(raw, static_cast<int32_t>(width * 16.0f), scale);
            if (!text.empty())
                g.color(rgb), g.sizes(scale), g.printCentered(static_cast<int32_t>(x * 16.0f), static_cast<int32_t>(y * 16.0f), text);
        }
        // The first row drawn of a list that shows `most`, so that the chosen one is seen.
        size_t firstRow(const std::vector<Row> &rows, size_t most)
        {
            for (size_t i = 0; i < rows.size(); ++i)
                if (rows[i].chosen)
                    return i < most ? 0u : i - most + 1u;
            return 0u;
        }
        uint32_t rowColour(const Row &r) { return !r.usable ? kDim : r.chosen ? kBright : kGold; }
        // Text in lines of `width` characters: whole words where they fit.
        std::vector<std::string> broken(std::string rest, size_t width)
        {
            std::vector<std::string> out;
            do
            {
                size_t n = std::min(rest.size(), width);
                if (rest.size() > width)
                    if (const size_t space = rest.rfind(' ', width); space != std::string::npos && space > width / 2)
                        n = space;
                out.push_back(rest.substr(0, n));
                rest.erase(0, n);
                rest.erase(0, std::min(rest.find_first_not_of(' '), rest.size()));
            } while (!rest.empty());
            return out;
        }
        // A rope frame: TMB Online's boxes.
        void box(float x0, float y0, float x1, float y1) { x0 = W(x0), x1 = W(x1); frame(x0, y0, x1, y1, 4.0f, kStrap), frame(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 1.0f, 0xC99C6Cu); }

        void bottomLine(Guest &g, const Page &page, float x, float y, float width, float scale)
        {
            if (!page.notice.empty())
                writeMiddle(g, x, y, width, page.notice, scale, kWarn);
            else
                writeMiddle(g, x, y, width, page.help, scale, kGold);
        }

        // The pages stand where TMB Online has its own (its shell database SHELL1.NGP and the code at 0x1B7xxx..0x1C6xxx of
        // SCUS_971.96), in the same 640 x 448 pixels.
        // LAN LOBBY / ONLINE LOBBY: the box 24..617 x 52..402; GAME 55, TYPE 252, LEVEL 320, # 495, the last one 541.
        void drawGames(Guest &g, const Page &page)
        {
            constexpr float kHead[] = {55.0f, 250.0f, 316.0f, 486.0f, 526.0f};
            box(22, 51, 619, 404);
            for (size_t i = 0; i < page.head.size() && i < 5; ++i)
                writeAt(g, kHead[i], 74, i < 4 ? kHead[i + 1] : 612.0f, page.head[i], 1.0f, kLabel);
            constexpr size_t kMost = 15;
            const size_t first = firstRow(page.rows, kMost);
            for (size_t i = first; i < page.rows.size() && i < first + kMost; ++i)
            {
                const Row &r = page.rows[i];
                const float y = 96.0f + static_cast<float>(i - first) * 18.0f;
                const uint32_t colour = rowColour(r);
                writeAt(g, 45, y, r.cols.empty() ? 610.0f : kHead[1] - 6, r.left, 1.05f, colour);
                for (size_t c = 0; c < r.cols.size() && c < 3; ++c)
                    writeAt(g, kHead[c + 1], y, kHead[c + 2] - 2, r.cols[c], c == 1 ? 1.0f : 1.05f, colour);
                writeAt(g, kHead[4], y, 614, r.right, 0.9f, colour);
            }
            bottomLine(g, page, 320, 380, 570 * g_wide, 1.0f);
        }

        // A new game: NAME and PASSWORD in their boxes (260..527 x 110..152 and 160..202), what goes on below. Or the
        // match's settings: a column of names and a column of values, as its game type page.
        void drawSetup(Guest &g, const Page &page)
        {
            if (page.map.empty())
            {
                for (size_t i = 0; i < page.rows.size(); ++i)
                {
                    const Row &r = page.rows[i];
                    if (i + 1 == page.rows.size())
                    {
                        writeMiddle(g, W(320), 236, 500, r.left, 1.4f, rowColour(r));
                        break;
                    }
                    const float y = 110.0f + static_cast<float>(i) * 50.0f;
                    writeRight(g, W(60), y + 13, W(250), r.left, 1.15f, r.chosen ? kBright : kLabel);
                    box(260, y, 528, y + 42);
                    if (r.chosen)
                        frame(W(260) + 2, y + 2, W(528) - 2, y + 40, 1.0f, kBright);
                    writeAt(g, 268, y + 13, 526, r.right, 1.1f, rowColour(r));
                }
                bottomLine(g, page, 320, 300, 570, 1.05f);
                return;
            }
            for (size_t i = 0; i < page.rows.size(); ++i)
            {
                const Row &r = page.rows[i];
                const float y = 84.0f + static_cast<float>(i) * (page.rows.size() > 11 ? 23.5f : 26.0f); // the help stays free
                if (i + 1 == page.rows.size())
                {
                    writeMiddle(g, W(320), y + 8, 500, r.left, 1.3f, rowColour(r));
                    break;
                }
                writeRight(g, W(30), y, W(312), r.left + ":", 1.15f, rowColour(r));
                writeAt(g, 326, y, 612, r.chosen && r.setting ? fitSettingRight(r.right, static_cast<int32_t>(286 * 16 * g_wide), 1.15f) : r.right, 1.15f, rowColour(r));
            }
            bottomLine(g, page, 320, 378, 590 * g_wide, 1.0f);
        }

        // The waiting room: the players' box 24..617 x 53..216 (names 58, ping 265, car 330, status 500; rows from y 80, 16
        // apart), below it what one can do on the left, a picture in the middle (its MODS) and the game's settings in the
        // box on the right (385, from y 234, 16 apart). While somebody writes, the lower half is the chat.
        void drawLobby(Guest &g, const Page &page)
        {
            box(22, 51, 619, 218);
            writeAt(g, 55, 60, 250, "PLAYER NAME", 1.0f, kLabel), writeAt(g, 263, 60, 326, "PING", 1.0f, kLabel);
            writeAt(g, 330, 60, 490, "CAR", 1.0f, kLabel), writeAt(g, 501, 60, 612, "STATUS", 1.0f, kLabel);
            for (size_t i = 0; i < page.people.size() && i < 8; ++i)
            {
                const Row &r = page.people[i];
                const float y = 80.0f + static_cast<float>(i) * 16.0f;
                const uint32_t colour = r.chosen ? kBright : kGold;
                writeAt(g, 34, y, 56, std::to_string(i + 1), 1.05f, colour);
                writeAt(g, 58, y, 262, r.left, 1.05f, colour);
                if (r.cols.size() > 1)
                    writeAt(g, 265, y, 326, r.cols[1], 1.05f, colour);
                if (!r.cols.empty())
                    writeAt(g, 330, y, 498, r.cols[0], 1.05f, colour);
                writeAt(g, 500, y, 614, r.right, 1.05f, colour);
            }
            if (page.chatOpen)
            {
                writeMiddle(g, W(320), 222, 300, "CHAT", 1.0f, kLabel);
                box(22, 214, 619, 404);
                struct Line { std::string who, text; uint32_t colour; };
                std::vector<Line> lines;
                const size_t kWide = static_cast<size_t>(66 * g_wide);
                constexpr size_t kMost = 8;
                for (const Spoken &s : page.chat)
                {
                    std::string who = s.who.empty() ? std::string() : fontChars(s.who) + ": ";
                    who.resize(std::min(who.size(), kWide / 2));
                    for (const std::string &part : broken(fontChars(s.text), kWide - who.size()))
                        lines.push_back({who, part, s.who.empty() ? kNews : kGold}), who.assign(who.empty() ? 0u : 2u, ' ');
                }
                for (size_t i = lines.size() > kMost ? lines.size() - kMost : 0u, n = 0; i < lines.size(); ++i, ++n)
                {
                    const float y = 240.0f + static_cast<float>(n) * 16.0f;
                    write(g, writeAt(g, 36, y, 610, lines[i].who, 0.95f, kBright), y, W(614), lines[i].text, 0.95f, lines[i].colour);
                }
                std::string say = fontChars(page.say);
                if (const size_t most = static_cast<size_t>(54 * g_wide); say.size() > most)
                    say.erase(0, say.size() - most); // its end is what one is writing
                write(g, writeAt(g, 36, 380, 140, "SAY: ", 1.0f, kBright), 380, W(614), say + "_", 1.0f, kBright);
                return;
            }
            // What one can do.
            for (size_t i = 0; i < page.rows.size() && i < 5; ++i)
                writeAt(g, 26, 232.0f + static_cast<float>(i) * 24.0f, 232, page.rows[i].left, 1.3f, rowColour(page.rows[i]));
            // The level.
            writeMiddle(g, W(299), 222, 120, "LEVEL", 1.0f, kLabel);
            rect(W(299) - 64, 236, W(299) + 64, 332, kStrap), rect(W(299) - 61, 239, W(299) + 61, 329, 0x46525Au, 0x211A17u);
            if (!page.info.empty())
            {
                const std::vector<std::string> parts = broken(fontChars(page.info[0].second), 13);
                for (size_t i = 0; i < parts.size() && i < 3; ++i)
                    writeMiddle(g, W(299), 284.0f - 8.0f * static_cast<float>(parts.size()) + 16.0f * static_cast<float>(i), 122, parts[i], 0.95f, kGold);
            }
            // The settings.
            rect(W(619) - 2, 216, W(619), 404, kStrap), rect(W(619) - 4, 216, W(619) - 2, 404, 0xC99C6Cu), rect(W(384), 400, W(619), 404, kStrap);
            writeMiddle(g, W(500), 222, 220, "GAME SETTINGS", 1.0f, kLabel);
            for (size_t i = 0; i < page.info.size() && i < 10; ++i)
                writeAt(g, 385, 240.0f + static_cast<float>(i) * 16.0f, 613, page.info[i].first + " : " + page.info[i].second, 0.95f, kGold);
            // What is missing, and the newest line of the chat.
            const std::string &note = page.notice.empty() ? page.help : page.notice;
            if (!note.empty())
                writeAt(g, 26, 354, 378, note, 0.95f, page.notice.empty() ? kGold : kWarn);
            if (!page.chat.empty())
            {
                const Spoken &s = page.chat.back();
                const std::vector<std::string> parts = broken((s.who.empty() ? std::string() : fontChars(s.who) + ": ") + fontChars(s.text), static_cast<size_t>(41 * g_wide));
                for (size_t i = 0; i < parts.size() && i < 2; ++i)
                    writeAt(g, 26, 372.0f + 14.0f * static_cast<float>(i), 380, parts[i], 0.95f, s.who.empty() ? kNews : kBright);
            }
        }

        void drawExternalPage(Guest &g, const Page &page)
        {
            g_wide = std::clamp(tmb::widescreen::menuWidth() / 640.0f, 1.0f, 2.0f);
            plate();
            const std::string title = fitText(page.title, px16(kMarginRight - kMarginLeft), 1.6f);
            if (!title.empty())
                g.color(kLabel), g.sizes(1.6f), g.printCentered(0x1400, page.look == Look::Plain ? 0x100 : 0x130, title);
            switch (page.look)
            {
            case Look::List: drawGames(g, page); break;
            case Look::Setup: drawSetup(g, page); break;
            case Look::Lobby: drawLobby(g, page); break;
            default: drawPlain(g, page); break;
            }
            // What the buttons do, along the plate's lower edge as there.
            float x = W(26.0f);
            for (const auto &[button, what] : page.hints)
            {
                if (!button.empty())
                    padButton(button, x + 10, 413), x += 28.0f;
                x = write(g, x, 406, W(616), what, 1.15f, kLabel) + 24.0f;
            }
        }

        // One frame of an external page. readInput is true on ordinary page frames; on the frame the page was just
        // opened from the top page uiGetInput was already read and its cross flag consumed.
        void runExternalPageFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, Guest &g, bool readInput)
        {
            (void)ctx;
            g_ram = rdram;
            if (readInput)
            {
                // Keep the game's pad reading and its latches in step, but the open page gets its input from the
                // window's event watch: no uiGetInput flag steers the menu while typing.
                setWord(rdram, kUiCheckPads, 0u);
                g.call(&uiGetInput__Fv_0x199880, kUiGetInput, {});
                clearButtonFlags(rdram);
            }

            std::vector<Button> buttons;
            std::vector<char32_t> chars;
            takeInput(buttons, chars);

            const std::function<bool(Page &)> pageCallback = g_pages.page;
            const std::function<void(Button)> pressCallback = g_pages.press;
            const std::function<void(char32_t)> typeCallback = g_pages.type;
            if (!pageCallback)
            {
                closeExternalPage(false);
                g_atTop = true;
                drawPage(g);
                return;
            }
            Page page;
            if (!pageCallback(page))
            {
                closeExternalPage(false);
                g_atTop = true;
                drawPage(g);
                return;
            }
            if (exitUiRequested(rdram))
            {
                g_inputOpen.store(false, std::memory_order_release);
                clearInputQueue();
                return;
            }
            for (const char32_t c : chars)
            {
                if (typeCallback)
                    typeCallback(c);
                if (exitUiRequested(rdram))
                {
                    g_inputOpen.store(false, std::memory_order_release);
                    clearInputQueue();
                    return;
                }
            }
            for (const Button b : buttons)
            {
                if (pressCallback)
                    pressCallback(b);
                if (g_trip != Trip::None)
                    break; // off to the game's car or level select
                if (exitUiRequested(rdram))
                {
                    // startMatch asked uiMain to leave for the level: no draw and no screen writes after this.
                    g_inputOpen.store(false, std::memory_order_release);
                    clearInputQueue();
                    return;
                }
            }
            drawExternalPage(g, page);
        }

        void enterExternalPage(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, Guest &g, bool lan)
        {
            g_pageOpen = true;
            g_atTop = false;
            clearInputQueue();
            const std::function<void(bool)> openCallback = g_pages.open;
            if (openCallback)
                openCallback(lan);
            if (exitUiRequested(rdram))
            {
                g_inputOpen.store(false, std::memory_order_release);
                clearInputQueue();
                return;
            }
            g_inputOpen.store(true, std::memory_order_release);
            runExternalPageFrame(rdram, ctx, runtime, g, false);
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

            showScreen2Items(rdram, shell, false);
            Guest g(rdram, ctx, runtime);

            if (g_pageOpen)
            {
                // After endMatch the game comes back to screen 2; if the page still wants to be shown, it goes on,
                // and its keyboard/controller input opens again.
                if (!g_inputOpen.load(std::memory_order_acquire))
                {
                    clearInputQueue();
                    g_inputOpen.store(true, std::memory_order_release);
                }
                runExternalPageFrame(rdram, ctx, runtime, g, true);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }

            g_atTop = true;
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
                if (g_pages.page)
                {
                    // ONLINE or LAN was chosen and the outside pages are set: open that page.
                    g.sound(shell, kSoundAccept);
                    enterExternalPage(rdram, ctx, runtime, g, g_line == 1);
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
        return g_pageOpen;
    }

    bool pageInputOpen()
    {
        return g_inputOpen.load(std::memory_order_acquire);
    }

    void pageButton(Button button)
    {
        if (!g_inputOpen.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(g_inputMutex);
        if (g_buttons.size() < kMaxQueuedButtons)
            g_buttons.push_back(button);
    }

    void pageText(char32_t character)
    {
        if (!g_inputOpen.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(g_inputMutex);
        if (g_chars.size() < kMaxQueuedChars)
            g_chars.push_back(character);
    }

    void setPages(Pages pages)
    {
        g_pages = std::move(pages);
    }

    void chooseCar(uint32_t now, std::function<void(uint32_t kind)> picked)
    {
        if (!g_ram || !g_pageOpen || g_trip != Trip::None || exitUiRequested(g_ram))
            return;
        const uint32_t shell = word(g_ram, kShellPointer);
        uint32_t car = 0u;
        for (uint32_t i = 0; i < kCarCount; ++i)
            if (word(g_ram, shell + kCarSelectId + i * 4u) == now)
                car = i;
        beginTrip(g_ram, Trip::Car);
        g_carPicked = std::move(picked);
        setWord(g_ram, shell + kGameMode, 4u);
        setWord(g_ram, kCurrentCar, car);
        setWord(g_ram, kNextMovie, kMovieCars + car);
        setWord(g_ram, kNextScreen, kScreenCar);
    }

    void chooseLevel(const std::string &now, const std::vector<std::string> &open, std::function<void(const std::string &map)> picked)
    {
        if (!g_ram || !g_pageOpen || g_trip != Trip::None || exitUiRequested(g_ram))
            return;
        std::array<uint32_t, kLevels> table{};
        int first = -1;
        for (const std::string &name : open)
            if (const int i = levelIndex(name); i >= 0)
                table[static_cast<size_t>(i)] = 1u, first = first < 0 ? i : first;
        if (first < 0)
            return; // the game's list would be searched for ever
        const int at = levelIndex(now);
        const uint32_t level = static_cast<uint32_t>(at >= 0 && table[static_cast<size_t>(at)] ? at : first);
        beginTrip(g_ram, Trip::Level);
        g_levelPicked = std::move(picked);
        for (uint32_t i = 0; i < kLevels; ++i)
            setWord(g_ram, kTwoPLevels + i * 4u, table[i]);
        setWord(g_ram, word(g_ram, kShellPointer) + kGameMode, 7u);
        setWord(g_ram, kCurrentLevel, level);
        setWord(g_ram, kNextMovie, kMovieLevels);
        setWord(g_ram, kNextScreen, kScreenLevel);
    }

    void install(tmb::Registry &runtime)
    {
        g_carSelBefore = runtime.find(kUiCarSel), g_lvlSelBefore = runtime.find(kUiLvlSel);
        runtime.registerFunction(kUiCarSel, &uiCarSelOverride);
        runtime.registerFunction(kUiLvlSel, &uiLvlSelOverride);
        runtime.registerFunction(kUiFilmClutter, &uiFilmClutterOverride); // before tmb_net_hooks.cpp's, which calls it
        runtime.registerFunction(kUiSetScreen, &uiSetScreenOverride);
        runtime.registerFunction(kUiGameModesMP, &uiGameModesMPOverride);
    }
}
