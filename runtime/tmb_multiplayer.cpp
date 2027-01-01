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
#include <atomic>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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
                           kUiCheckPads = 0x004fb358u, kLeft = 0x004fb360u, kRight = 0x004fb364u,
                           kUp = 0x004fb368u, kDown = 0x004fb36cu, kSquare = 0x004fb370u,
                           kTriangle = 0x004fb374u, kCircle = 0x004fb378u, kCross = 0x004fb37cu,
                           kExitUi = 0x004fb3e0u;
        // ShellInfo, from the shell pointer: screen 2's item count (+0x19a58) and menu entries (+0x1f90 + 2 * 0x3c0,
        // each 0x30 bytes with the cs pointer at +0x20).
        constexpr uint32_t kMenusItemCount2 = 0x0019a58u, kEntries = 0x001f90u,
                           kEntryStride = 0x30u, kEntryScreenStride = 0x3c0u, kEntryCs = 0x20u, kScreen2 = 2u;
        constexpr uint32_t kCsDrawMe = 0xcu;
        constexpr int kSoundDown = 0, kSoundUp = 1, kSoundAccept = 2, kSoundBack = 3;
        constexpr int kItemCount = 3;
        constexpr const char *kItems[kItemCount] = {"ONLINE", "LAN", "SPLIT SCREEN"};
        constexpr uint32_t kItemY[kItemCount] = {0x6a0u, 0x8b0u, 0xac0u};

        // External page layout, in 640x480 pixels (font coordinates are 16 subpixels to a pixel).
        constexpr int32_t kMarginLeft = 32, kMarginRight = 608, kListTop = 76, kRowGap = 28;
        constexpr int32_t kSplitLeftRight = 300, kSplitPeopleLeft = 320;
        constexpr int32_t kNoticeY = 0x14A0, kHelpY = 440 * 16;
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

        bool exitUiRequested(const uint8_t *rdram) { return word(rdram, kExitUi) != 0u; }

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
                g.sizes(selected ? 1.6f : 1.5f);
                g.printCentered(0x1400, static_cast<int32_t>(kItemY[i]), kItems[i]);
            }
            if ((g_line == 0 || g_line == 1) && !g_pages.page)
            {
                g.color(0x6Cu, 0x1Au, 0x1Cu);
                g.sizes(1.5f);
                g.printCentered(0x1400, kNoticeY, "NOT READY YET");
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
                        g.color(0x60u, 0x4Cu, 0x36u);
                    else
                        g.color(0x30u, 0x26u, 0x1Cu);
                }
                else
                {
                    if (selected)
                        g.color(0x28u, 0x20u, 0x17u);
                    else
                        g.color(0x16u, 0x11u, 0x0Cu);
                }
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
                if (!left.empty())
                    g.printAt(px16(leftPx), y, left);
                if (!right.empty())
                    g.printAt(px16(rightPx) - rightWidth, y, right);
            }
        }

        void drawExternalPage(Guest &g, const Page &page)
        {
            const int32_t fullSub = px16(kMarginRight - kMarginLeft);
            const std::string title = fitText(page.title, fullSub, 1.6f);
            if (!title.empty())
                g.title(title);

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
                    g.color(0x6Cu, 0x1Au, 0x1Cu);
                    g.sizes(1.5f);
                    g.printCentered(0x1400, kNoticeY, notice);
                }
            }
            if (!page.help.empty())
            {
                const std::string help = fitText(page.help, fullSub, 1.5f);
                if (!help.empty())
                {
                    g.color(0x50u, 0x3Eu, 0x2Cu);
                    g.sizes(1.5f);
                    g.printCentered(0x1400, kHelpY, help);
                }
            }
        }

        // One frame of an external page. readInput is true on ordinary page frames; on the frame the page was just
        // opened from the top page uiGetInput was already read and its cross flag consumed.
        void runExternalPageFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, Guest &g, bool readInput)
        {
            (void)ctx;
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
        return g_pageOpen || (g_atTop && !g_onSplit && (g_line == 0 || g_line == 1));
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

    void install(tmb::Registry &runtime)
    {
        runtime.registerFunction(kUiSetScreen, &uiSetScreenOverride);
        runtime.registerFunction(kUiGameModesMP, &uiGameModesMPOverride);
    }
}
