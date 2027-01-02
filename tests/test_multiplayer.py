"""MULTIPLAYER page tests without the game (REVIEW_5.md parts 2 and 3).

The harness compiles the real runtime/tmb_multiplayer.cpp against stub headers and stand-ins for the
game routines it calls: uiGetInput, the font, uiGameModes_MP, uiSetScreen and the shell sound.
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE_CPP = ROOT / "runtime" / "tmb_multiplayer.cpp"
PAGE_H = ROOT / "runtime" / "tmb_multiplayer.h"

STUB_PORT = r'''#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <cstddef>
struct R5900Context { uint32_t r[32] = {}; uint32_t pc = 0; uint32_t leaving = 0; float f[32] = {}; };
inline uint32_t getRegU32(const R5900Context *c, int r) { return c->r[r]; }
inline void SET_GPR_U32(R5900Context *c, int r, uint32_t v) { c->r[r] = v; }
struct Runtime {};
using PS2Runtime = Runtime;
using RecompiledFunction = void (*)(uint8_t *, R5900Context *, Runtime *);
namespace tmb
{
    struct Registry
    {
        std::unordered_map<uint32_t, RecompiledFunction> funcs;
        RecompiledFunction find(uint32_t address) const
        {
            auto it = funcs.find(address);
            return it == funcs.end() ? nullptr : it->second;
        }
        void registerFunction(uint32_t address, RecompiledFunction fn) { funcs[address] = fn; }
    };
}
#include "tmb_functions.h"
'''

STUB_NATIVE_BLOCKS = r'''#pragma once
#include <cstdint>
namespace tmb::blocks
{
    inline uint8_t *guestAt(uint8_t *rdram, uint32_t address, uint32_t = 0) { return rdram + (address & 0x1ffffffu); }
    inline const uint8_t *guestAt(const uint8_t *rdram, uint32_t address, uint32_t = 0) { return rdram + (address & 0x1ffffffu); }
}
'''

STUB_ORIGINAL = r'''#pragma once
#include "tmb_port.h"
namespace tmb
{
    inline void original(RecompiledFunction fn, uint8_t *rdram, R5900Context *ctx, Runtime *runtime) { fn(rdram, ctx, runtime); }
}
'''

STUB_BOZO_PORT = r'''#pragma once
#include "tmb_port.h"
namespace bozo::port
{
    inline bool nativeGraphics(Runtime *) { return true; }
}
'''

HARNESS = r'''
#include "tmb_multiplayer.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using tmb::multiplayer::Button;
using tmb::multiplayer::Page;
using tmb::multiplayer::Pages;
using tmb::multiplayer::Row;

static std::vector<uint8_t> ram(0x2000000u);
static tmb::Registry reg;
static const uint32_t SHELL = 0x00300000u;
static const uint32_t kUiSetScreen = 0x00199b30u, kUiGameModesMP = 0x00195408u, kUiGetInput = 0x00199880u;
static const uint32_t kUp = 0x004fb368u, kDown = 0x004fb36cu, kLeft = 0x004fb360u, kRight = 0x004fb364u;
static const uint32_t kSquare = 0x004fb370u, kTriangle = 0x004fb374u, kCircle = 0x004fb378u, kCross = 0x004fb37cu;
static const uint32_t kExitUi = 0x004fb3e0u, kNextScreen = 0x004fb148u, kTransitioning = 0x004fb1acu,
                      kFlashEnable = 0x004fb3a8u, kNextMovie = 0x004fb1d8u, kButtonToFlash = 0x004fb3acu,
                      kUiCheckPads = 0x004fb358u;
static const uint32_t PLAYER_FLAGS[] = {kUp, kDown, kLeft, kRight, kSquare, kTriangle, kCircle, kCross};

static uint32_t W(uint32_t a) { uint32_t v; std::memcpy(&v, ram.data() + (a & 0x1ffffffu), 4); return v; }
static void SW(uint32_t a, uint32_t v) { std::memcpy(ram.data() + (a & 0x1ffffffu), &v, 4); }

static int failures = 0;
static void check(bool cond, const char *what)
{
    if (!cond)
    {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

static int fakeInput = 0; // flags uiGetInput gives on the next call
static int uiGetInputCalls = 0, originalMPCalls = 0, originalSetScreenCalls = 0, soundCalls = 0;
static int lastSound = -1;
enum { F_Up = 1, F_Down = 2, F_Left = 4, F_Right = 8, F_Square = 16, F_Triangle = 32, F_Circle = 64, F_Cross = 128 };

void uiGetInput__Fv_0x199880(uint8_t *, R5900Context *, Runtime *)
{
    ++uiGetInputCalls;
    const int f = fakeInput;
    fakeInput = 0;
    SW(kUp, (f & F_Up) ? 1u : 0u);
    SW(kDown, (f & F_Down) ? 1u : 0u);
    SW(kLeft, (f & F_Left) ? 1u : 0u);
    SW(kRight, (f & F_Right) ? 1u : 0u);
    SW(kSquare, (f & F_Square) ? 1u : 0u);
    SW(kTriangle, (f & F_Triangle) ? 1u : 0u);
    SW(kCircle, (f & F_Circle) ? 1u : 0u);
    SW(kCross, (f & F_Cross) ? 1u : 0u);
}
void uiGameModes_MP__Fv_0x195408(uint8_t *, R5900Context *, Runtime *) { ++originalMPCalls; }
void uiSetScreen__Fv_0x199b30(uint8_t *, R5900Context *, Runtime *) { ++originalSetScreenCalls; }
// The game's own screens, as far as the page uses them: what they write when something is picked or left.
static const uint32_t kUiCarSel = 0x001963b0u, kUiLvlSel = 0x001976b0u, kUiFilmClutter = 0x0019a710u, kScreen = 0x004fb144u;
static int borrow = 0; // 0 nothing, 1 X, 2 triangle
static int carSelCalls = 0, lvlSelCalls = 0;
void uiCarSel__Fv_0x1963b0(uint8_t *, R5900Context *, Runtime *)
{
    ++carSelCalls;
    const uint32_t car = W(0x4fb298u), high = SHELL + 0x18000u;
    if (borrow == 1 && W(high + 0x218cu + car * 4u) == 0u)
    {
        SW(high + 0x1da4u, W(SHELL + 0x1a2c8u + car * 4u)), SW(0x486918u + car * 4u, 1u);
        SW(0x4fb3dcu, 1u), SW(kNextScreen, 4u), SW(0x4fb298u, car + 1u), SW(kNextMovie, car + 6u), SW(kTransitioning, 1u);
    }
    if (borrow == 2)
        SW(kNextScreen, 2u), SW(kNextMovie, 0x77u), SW(kTransitioning, 1u), SW(0x4fb298u, 0u);
    borrow = 0;
}
void uiLvlSel__Fv_0x1976b0(uint8_t *, R5900Context *, Runtime *)
{
    ++lvlSelCalls;
    const uint32_t level = W(0x4fb29cu), high = SHELL + 0x18000u;
    if (borrow == 1 && W(high + 0x21ccu + level * 4u) != 1u)
        SW(high + 0x2354u, level), SW(kNextScreen, 7u), SW(kNextMovie, 5u), SW(kTransitioning, 1u);
    if (borrow == 2)
        SW(kNextScreen, 2u), SW(kNextMovie, 0x77u), SW(kTransitioning, 1u), SW(0x4fb29cu, 0u);
    borrow = 0;
}
void playShellSFXSound__10ShellSoundi_0x179720(uint8_t *, R5900Context *c, Runtime *)
{
    ++soundCalls;
    lastSound = static_cast<int>(getRegU32(c, 5));
}

// Font stand-ins: record every printed string with the current color, size and cursor.
static std::FILE *dump = nullptr; // MENU_DUMP=<folder>: everything drawn, in order, to look at
struct Drawn
{
    std::string text;
    int x = 0, y = 0;
    uint32_t r = 0, g = 0, b = 0;
    int width = 0, height = 0, spacingX = 0, spacingY = 0;
    bool centered = false;
};
static std::vector<Drawn> draws;
static uint32_t curR = 0, curG = 0, curB = 0;
static int curWidth = 0, curHeight = 0, curSpacingX = 0, curSpacingY = 0;
static int curX = 0, curY = 0;
static int fontCallsAfterExit = 0;

void fontSetColor__Fiiii_0x1c4258(uint8_t *, R5900Context *c, Runtime *)
{
    curR = getRegU32(c, 5); curG = getRegU32(c, 6); curB = getRegU32(c, 7);
}
void fontSetCharSizesInSubPixels__Fiiiii_0x1c4700(uint8_t *, R5900Context *c, Runtime *)
{
    curWidth = static_cast<int>(getRegU32(c, 5));
    curHeight = static_cast<int>(getRegU32(c, 6));
    curSpacingX = static_cast<int>(getRegU32(c, 7));
    curSpacingY = static_cast<int>(getRegU32(c, 8));
}
void fontSetCursorAtSubPixel__Fiii_0x1c47b8(uint8_t *, R5900Context *c, Runtime *)
{
    curX = static_cast<int>(getRegU32(c, 5)); curY = static_cast<int>(getRegU32(c, 6));
}
static std::string guestString(uint32_t address)
{
    const char *s = reinterpret_cast<const char *>(ram.data() + (address & 0x1ffffffu));
    return std::string(s);
}
static void recordPrint(uint8_t *, R5900Context *c, bool centered)
{
    if (W(kExitUi) != 0u) ++fontCallsAfterExit;
    Drawn d;
    d.text = guestString(getRegU32(c, 5));
    d.x = curX; d.y = curY; d.r = curR; d.g = curG; d.b = curB;
    d.width = curWidth; d.height = curHeight; d.spacingX = curSpacingX; d.spacingY = curSpacingY;
    d.centered = centered;
    draws.push_back(d);
    if (dump)
        std::fprintf(dump, "P %d %d %d %d %d %u %u %u %s\n", d.centered, d.x, d.y, d.width, d.spacingX, d.r, d.g, d.b, d.text.c_str());
}
void fontSpritePrint__FiPc_0x1c47d8(uint8_t *r, R5900Context *c, Runtime *rt) { recordPrint(r, c, false); }
void fontSpritePrintCentered__FiPc_0x1c4568(uint8_t *r, R5900Context *c, Runtime *rt) { recordPrint(r, c, true); }

// The plain shapes (tmb_2d.cpp).
struct Shape { float xy[6]; uint32_t rgba; };
static std::vector<Shape> shapes;
static float pictureWidth = 640.0f; // 853.3: a 16:9 window
static std::string wideName;
namespace tmb::widescreen
{
    float menuWidth() { return pictureWidth; }
}
namespace tmb::twod
{
    void menuTriangles(const float *xy, const uint32_t *rgba, uint32_t corners)
    {
        for (uint32_t i = 0; i + 3 <= corners; i += 3)
        {
            Shape t;
            std::memcpy(t.xy, xy + i * 2, sizeof(t.xy));
            t.rgba = rgba[i];
            shapes.push_back(t);
            if (dump)
                std::fprintf(dump, "T %g %g %g %g %g %g %u %u %u\n", t.xy[0], t.xy[1], t.xy[2], t.xy[3], t.xy[4], t.xy[5], rgba[i], rgba[i + 1], rgba[i + 2]);
        }
    }
}

static R5900Context baseCtx()
{
    R5900Context c;
    SET_GPR_U32(&c, 29, 0x001f0000u);
    SET_GPR_U32(&c, 31, 0x00123456u);
    return c;
}
static void callHook(uint32_t address, R5900Context &c) { reg.find(address)(ram.data(), &c, nullptr); }
static void callMP()
{
    R5900Context c = baseCtx();
    callHook(kUiGameModesMP, c);
}
static void callSetScreen()
{
    R5900Context c = baseCtx();
    callHook(kUiSetScreen, c);
}
static void resetAll()
{
    std::fill(ram.begin(), ram.end(), 0);
    SW(0x4fad28u, SHELL); // shell pointer
    SW(SHELL + 0x19a58u, 0u); // no screen 2 3D menu labels to hide
    fakeInput = 0;
    draws.clear();
    uiGetInputCalls = originalMPCalls = originalSetScreenCalls = soundCalls = 0;
    lastSound = -1;
    curR = curG = curB = 0;
    curWidth = curHeight = curSpacingX = curSpacingY = 0;
    curX = curY = 0;
    fontCallsAfterExit = 0;
    tmb::multiplayer::setPages({});
    callSetScreen(); // puts the page state back to the start
    draws.clear();
    uiGetInputCalls = originalMPCalls = originalSetScreenCalls = soundCalls = 0;
    lastSound = -1;
}
static bool hasDraw(const std::string &text)
{
    for (const Drawn &d : draws)
        if (d.text == text) return true;
    return false;
}
static const Drawn *findDraw(const std::string &text)
{
    for (const Drawn &d : draws)
        if (d.text == text) return &d;
    return nullptr;
}
static bool allFlagsZero()
{
    for (uint32_t a : PLAYER_FLAGS)
        if (W(a) != 0u) return false;
    return true;
}
static bool fontTextOk(const std::string &s)
{
    for (const char ch : s)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (!(c == 0x20u || (c >= 0x21u && c <= 0x60u) || (c >= 0x61u && c <= 0x7au)))
            return false;
    }
    return true;
}
static int brightness(const Drawn *d) { return static_cast<int>(d->r) + static_cast<int>(d->g) + static_cast<int>(d->b); }

static void testPart2()
{
    // The MULTIPLAYER page with ONLINE (line 0) or LAN (line 1) selected keeps frames going; SPLIT SCREEN and
    // offline do not. A page from setPages keeps frames going while open too, and not after it closes.
    resetAll();
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: no page before MULTIPLAYER is drawn");

    callMP(); // ONLINE selected, top page
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: the MULTIPLAYER top page keeps the pause setting");
    check(hasDraw("SPLIT SCREEN") && hasDraw("ONLINE") && hasDraw("NOT READY YET"),
          "part 2: top page draws title, ONLINE and NOT READY YET when no pages are set");

    fakeInput = F_Down;
    callMP(); // LAN selected
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: the LAN selection on the top page keeps the pause setting");
    check(hasDraw("NOT READY YET"), "part 2: LAN without pages still shows NOT READY YET");

    fakeInput = F_Down;
    callMP(); // SPLIT SCREEN selected
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: SPLIT SCREEN selection keeps the pause setting");
    draws.clear();
    callMP();
    check(!hasDraw("NOT READY YET"), "part 2: SPLIT SCREEN selection has no NOT READY YET");

    fakeInput = F_Cross;
    callMP(); // enter SPLIT SCREEN: restores screen 2, the game's own uiGameModes_MP runs from the next frame
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: SPLIT SCREEN selection keeps the pause setting");
    callMP();
    check(originalMPCalls == 1 && !tmb::multiplayer::onlinePageOpen(), "part 2: SPLIT SCREEN hands over to the game's uiGameModes_MP");
    callMP();
    check(originalMPCalls == 2 && !tmb::multiplayer::onlinePageOpen(), "part 2: SPLIT SCREEN stays delegated");

    callSetScreen(); // screen change back to the title resets our page
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: leaving the page resets the online page state");

    // Triangle leaves MULTIPLAYER for the title: offline, so keep the player's setting.
    callMP();
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: top page false before leaving");
    fakeInput = F_Triangle;
    callMP();
    check(W(kNextScreen) == 0u && W(kTransitioning) == 1u, "part 2: Triangle asks for the title screen");
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: leaving MULTIPLAYER for the title is offline");

    // SPLIT SCREEN keeps the player's setting even when pages are set.
    resetAll();
    Pages sp;
    sp.open = [](bool) {};
    sp.page = [](Page &p) { p.title = "ONLINE"; return true; };
    sp.press = [](Button) {};
    sp.type = [](char32_t) {};
    sp.closed = [] {};
    tmb::multiplayer::setPages(sp);
    callMP();
    fakeInput = F_Down; callMP();
    fakeInput = F_Down; callMP(); // SPLIT SCREEN line
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: SPLIT SCREEN with pages set keeps the setting");
}

static void testPart3OpenAndBack()
{
    // Pages not set: Cross on ONLINE stays on the top page with NOT READY YET.
    resetAll();
    callMP();
    fakeInput = F_Cross;
    callMP();
    check(!tmb::multiplayer::pageInputOpen(), "part 3: no page input without pages set");
    check(hasDraw("NOT READY YET"), "part 3: ONLINE without pages still shows NOT READY YET");

    // ONLINE opens with lan=false and shows the page, not the top page.
    resetAll();
    bool opened = false, lanArg = true, returnPage = true;
    int openCalls = 0, pageCalls = 0, closedCalls = 0, pressCalls = 0, typeCalls = 0;
    Button lastButton = Button::Up;
    char32_t lastChar = 0;
    Pages pages;
    pages.open = [&](bool lan) { opened = true; lanArg = lan; ++openCalls; };
    pages.page = [&](Page &p) {
        ++pageCalls;
        if (!returnPage) return false;
        p.title = "ONLINE";
        p.help = "HELP";
        return true;
    };
    pages.press = [&](Button b) { ++pressCalls; lastButton = b; };
    pages.type = [&](char32_t c) { ++typeCalls; lastChar = c; };
    pages.closed = [&]() { ++closedCalls; opened = false; };
    tmb::multiplayer::setPages(pages);
    callMP(); // top page, ONLINE selected
    check(!tmb::multiplayer::pageInputOpen(), "part 3: page input closed on the top page");
    check(!hasDraw("NOT READY YET"), "part 3: ONLINE top page has no NOT READY YET when pages are set");
    draws.clear();
    fakeInput = F_Cross;
    callMP();
    check(openCalls == 1 && opened && !lanArg, "part 3: ONLINE Cross calls open(false)");
    check(pageCalls == 1, "part 3: page is called on the frame the page opens");
    check(tmb::multiplayer::pageInputOpen(), "part 3: page input opens with the page");
    check(hasDraw("ONLINE") && hasDraw("HELP"), "part 3: external page title and help are drawn");
    check(!hasDraw("SPLIT SCREEN"), "part 3: top page is not drawn while the external page is open");
    check(tmb::multiplayer::onlinePageOpen(), "part 3: an open external page is online");

    // uiGetInput's flags (a key bound to a menu button) do not press the page while it is open; the flags are cleared.
    fakeInput = F_Cross | F_Down | F_Up;
    callMP();
    check(allFlagsZero(), "part 3: uiGetInput flags are cleared while a page is open");
    check(pressCalls == 0, "part 3: uiGetInput flags do not steer the open page");
    check(pageCalls == 2, "part 3: page runs again on the next frame");

    // Queued input on the frame page() returns false is not delivered, and page false returns to the top page.
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageText('x');
    returnPage = false;
    draws.clear();
    callMP();
    check(pressCalls == 0 && typeCalls == 0, "part 3: input on the page-false frame is dropped");
    check(!tmb::multiplayer::pageInputOpen(), "part 3: page input closes when page() returns false");
    check(closedCalls == 0, "part 3: page false does not call closed");
    check(hasDraw("SPLIT SCREEN") && hasDraw("ONLINE") && !hasDraw("NOT READY YET"),
          "part 3: page false draws the ONLINE top page, not NOT READY YET");
    check(!tmb::multiplayer::onlinePageOpen(), "part 3: back on the top page keeps the pause setting");
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageText('y');
    draws.clear();
    callMP();
    check(pressCalls == 0 && typeCalls == 0, "part 3: queued page input does nothing after the page closes");

    // Reopen and leave by uiSetScreen: closed is called once, input is off and state resets.
    returnPage = true;
    fakeInput = F_Cross;
    callMP();
    check(tmb::multiplayer::pageInputOpen() && openCalls == 2, "part 3: ONLINE reopens the page");
    callSetScreen();
    check(closedCalls == 1 && !opened, "part 3: uiSetScreen calls closed while a page is open");
    check(!tmb::multiplayer::pageInputOpen() && !tmb::multiplayer::onlinePageOpen(),
          "part 3: uiSetScreen closes the page and its online state");
    draws.clear();
    callMP(); // top page ONLINE
    check(pageCalls == 4, "part 3: page is not called on the top page after closing");
    callSetScreen();
    check(closedCalls == 1, "part 3: closed is not called again when no page is open");

    // LAN opens with lan=true.
    resetAll();
    opened = false; lanArg = false; openCalls = 0; pageCalls = 0;
    pages.open = [&](bool lan) { opened = true; lanArg = lan; ++openCalls; };
    pages.page = [&](Page &p) { ++pageCalls; p.title = "LAN"; return opened; };
    pages.closed = [&]() { opened = false; };
    tmb::multiplayer::setPages(pages);
    callMP();
    fakeInput = F_Down;
    callMP(); // LAN selected
    check(!hasDraw("NOT READY YET"), "part 3: LAN top page has no NOT READY YET when pages are set");
    draws.clear();
    fakeInput = F_Cross;
    callMP();
    check(openCalls == 1 && opened && lanArg, "part 3: LAN Cross calls open(true)");
    check(hasDraw("LAN"), "part 3: LAN external page is drawn");
    check(tmb::multiplayer::onlinePageOpen() && tmb::multiplayer::pageInputOpen(),
          "part 3: LAN page is online and takes input");
    callSetScreen();
    check(!tmb::multiplayer::pageInputOpen() && !tmb::multiplayer::onlinePageOpen(),
          "part 3: closing LAN clears online state");
}

static void testPart3TypeAndPress()
{
    resetAll();
    bool pageAlive = true, requeueOnce = false;
    std::vector<Button> gotButtons;
    std::vector<char32_t> gotChars;
    std::vector<std::string> order;
    Pages pages;
    pages.open = [](bool) {};
    pages.page = [&](Page &p) { p.title = "MATCHES"; return pageAlive; };
    pages.press = [&](Button b) {
        gotButtons.push_back(b);
        order.push_back("press");
        if (requeueOnce && b == Button::Ok)
        {
            requeueOnce = false;
            tmb::multiplayer::pageButton(Button::Left); // no lock is held during press
            tmb::multiplayer::pageText('z');
        }
    };
    pages.type = [&](char32_t c) { gotChars.push_back(c); order.push_back("type"); };
    tmb::multiplayer::setPages(pages);
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageText('a');
    callMP();
    fakeInput = F_Cross;
    callMP();
    check(tmb::multiplayer::pageInputOpen(), "part 3: page input open before typing");
    check(gotButtons.empty() && gotChars.empty(), "part 3: input before the page opens is not delivered");

    tmb::multiplayer::pageButton(Button::Up);
    tmb::multiplayer::pageButton(Button::Down);
    tmb::multiplayer::pageButton(Button::Left);
    tmb::multiplayer::pageButton(Button::Right);
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageButton(Button::Back);
    tmb::multiplayer::pageButton(Button::Refresh);
    tmb::multiplayer::pageText('h');
    tmb::multiplayer::pageText('i');
    tmb::multiplayer::pageText(8);
    tmb::multiplayer::pageText('%');
    tmb::multiplayer::pageText('A');
    tmb::multiplayer::pageText('z');
    fakeInput = F_Cross | F_Up;
    callMP();
    check(gotChars.size() == 6 && gotChars[0] == U'h' && gotChars[1] == U'i' && gotChars[2] == 8 &&
          gotChars[3] == U'%' && gotChars[4] == U'A' && gotChars[5] == U'z',
          "part 3: type gets each typed character in order, 8 for delete");
    check(gotButtons.size() == 7 && gotButtons[0] == Button::Up && gotButtons[1] == Button::Down &&
          gotButtons[2] == Button::Left && gotButtons[3] == Button::Right && gotButtons[4] == Button::Ok &&
          gotButtons[5] == Button::Back && gotButtons[6] == Button::Refresh,
          "part 3: press gets each button in order");
    check(allFlagsZero(), "part 3: uiGetInput flags are cleared while typing and pressing");

    // Typed characters of a frame go before its presses; a press may queue the next frame's input (no lock held).
    gotButtons.clear(); gotChars.clear(); order.clear();
    requeueOnce = true;
    tmb::multiplayer::pageText('q');
    tmb::multiplayer::pageButton(Button::Ok);
    callMP();
    check(order.size() == 2 && order[0] == "type" && order[1] == "press",
          "part 3: typed characters go before presses of the same frame");
    check(gotChars.size() == 1 && gotChars[0] == U'q' && gotButtons.size() == 1 && gotButtons[0] == Button::Ok,
          "part 3: the frame's type and press reach their callbacks");
    gotButtons.clear(); gotChars.clear(); order.clear();
    callMP();
    check(gotChars.size() == 1 && gotChars[0] == U'z' && gotButtons.size() == 1 && gotButtons[0] == Button::Left,
          "part 3: press may queue page input without a lock held");

    // Repeated presses each get one call.
    gotButtons.clear();
    tmb::multiplayer::pageButton(Button::Down);
    tmb::multiplayer::pageButton(Button::Down);
    callMP();
    check(gotButtons.size() == 2 && gotButtons[0] == Button::Down && gotButtons[1] == Button::Down,
          "part 3: press is called once for each press");

    // After page false no further input reaches press/type; reopening starts with an empty queue.
    pageAlive = false;
    callMP();
    check(!tmb::multiplayer::pageInputOpen(), "part 3: page input closed after page false");
    gotButtons.clear(); gotChars.clear();
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageText('n');
    callMP();
    check(gotButtons.empty() && gotChars.empty(), "part 3: page input is ignored while no page is open");
    pageAlive = true;
    fakeInput = F_Cross;
    callMP();
    check(tmb::multiplayer::pageInputOpen() && gotButtons.empty() && gotChars.empty(),
          "part 3: reopening the page does not deliver old or top-page input");
}

static void testPart3ExitUiAndReturn()
{
    resetAll();
    int pageCalls = 0, pressCalls = 0, closedCalls = 0;
    bool alive = true;
    Pages pages;
    pages.open = [](bool) {};
    pages.page = [&](Page &p) {
        ++pageCalls;
        if (!alive) return false;
        p.title = "LOBBY";
        return true;
    };
    pages.press = [&](Button b) {
        ++pressCalls;
        if (b == Button::Ok) SW(kExitUi, 1u); // like tmb::net::startMatch
    };
    pages.closed = [&]() { ++closedCalls; };
    tmb::multiplayer::setPages(pages);
    callMP();
    fakeInput = F_Cross;
    callMP();
    check(tmb::multiplayer::pageInputOpen(), "part 3: lobby page input open before start");

    SW(kNextScreen, 0xAAAAu); SW(kTransitioning, 0xBBBBu); SW(kFlashEnable, 0xCCCCu);
    SW(kNextMovie, 0xDDDDu); SW(kButtonToFlash, 0xEEEEu);
    draws.clear();
    fontCallsAfterExit = 0;
    tmb::multiplayer::pageButton(Button::Ok);
    tmb::multiplayer::pageButton(Button::Down);
    fakeInput = F_Cross;
    const int beforeExit = pageCalls;
    callMP();
    check(pageCalls == beforeExit + 1, "part 3: page is called on the exitUi frame");
    check(pressCalls == 1, "part 3: press stops after the press that sets exitUi");
    check(W(kExitUi) == 1u, "part 3: exitUi stays set after the press callback");
    check(allFlagsZero(), "part 3: uiGetInput flags were cleared before the press");
    check(draws.empty() && fontCallsAfterExit == 0, "part 3: nothing is drawn after press sets exitUi");
    check(W(kNextScreen) == 0xAAAAu && W(kTransitioning) == 0xBBBBu && W(kFlashEnable) == 0xCCCCu &&
          W(kNextMovie) == 0xDDDDu && W(kButtonToFlash) == 0xEEEEu,
          "part 3: screen variables are untouched after exitUi is set");
    check(!tmb::multiplayer::pageInputOpen(), "part 3: page input is off while the match runs");
    check(tmb::multiplayer::onlinePageOpen(), "part 3: the page stays open while the match runs");

    // endMatch sends screen 2 back (uiFilmClutter, no uiSetScreen): the same page goes on if it returns true.
    SW(kExitUi, 0u);
    draws.clear();
    callMP();
    check(tmb::multiplayer::pageInputOpen(), "part 3: page input opens again on return from the match");
    check(hasDraw("LOBBY") && !hasDraw("SPLIT SCREEN") && !hasDraw("NOT READY YET"),
          "part 3: after endMatch the same page is drawn, not ONLINE / LAN / SPLIT SCREEN");
    check(pageCalls == beforeExit + 2, "part 3: the same page callback runs after endMatch");
    check(closedCalls == 0, "part 3: returning to the page does not call closed");
    check(pressCalls == 1, "part 3: the old press is not repeated after return");
    alive = false;
    draws.clear();
    callMP();
    check(!tmb::multiplayer::pageInputOpen(), "part 3: input closes when page ends after return");
    check(hasDraw("SPLIT SCREEN") && hasDraw("ONLINE"), "part 3: page false after return draws the top page");

    // open itself may set exitUi (a match started on connect): no page frame or draw afterwards that round.
    resetAll();
    int openPageCalls = 0;
    Pages op;
    op.open = [&](bool) { SW(kExitUi, 1u); };
    op.page = [&](Page &p) { ++openPageCalls; p.title = "ONLINE"; return true; };
    op.press = [](Button) {};
    op.type = [](char32_t) {};
    op.closed = [] {};
    tmb::multiplayer::setPages(op);
    callMP();
    draws.clear();
    fontCallsAfterExit = 0;
    fakeInput = F_Cross;
    callMP();
    check(openPageCalls == 0, "part 3: open callback that sets exitUi does not run a page frame");
    check(draws.empty() && fontCallsAfterExit == 0, "part 3: nothing is drawn after open sets exitUi");
    check(!tmb::multiplayer::pageInputOpen() && tmb::multiplayer::onlinePageOpen(),
          "part 3: page input stays off after open sets exitUi and the page stays open");
    SW(kExitUi, 0u);
    draws.clear();
    callMP();
    check(openPageCalls == 1 && hasDraw("ONLINE"), "part 3: the page appears when uiMain returns after open's exitUi");
}

static void testPart3Drawing()
{
    resetAll();
    Page shown;
    shown.title = "MATCHES";
    shown.notice = "CONNECTING";
    shown.help = "PRESS CROSS TO JOIN";
    for (int i = 0; i < 12; ++i)
    {
        Row r;
        r.left = "ROW " + std::to_string(i / 10) + std::to_string(i % 10);
        r.right = "RIGHT";
        r.chosen = i == 10;
        r.usable = true;
        if (i == 3) { r.left = "LOCKED"; r.usable = false; }
        if (i == 4) { r.left = "MODE"; r.right = "DEATHMATCH"; r.setting = true; }
        if (i == 9) { r.left = std::string(80, 'A'); r.right = std::string(80, 'B'); }
        shown.rows.push_back(r);
    }
    for (int i = 0; i < 10; ++i)
    {
        Row p;
        p.left = "P" + std::to_string(i / 10) + std::to_string(i % 10);
        p.right = i == 9 ? "READY" : "HOST";
        p.chosen = i == 9;
        shown.people.push_back(p);
    }
    bool openFlag = false;
    Pages pages;
    pages.open = [&](bool) { openFlag = true; };
    pages.page = [&](Page &p) { if (!openFlag) return false; p = shown; return true; };
    pages.press = [](Button) {};
    pages.type = [](char32_t) {};
    pages.closed = [] {};
    tmb::multiplayer::setPages(pages);
    callMP();
    draws.clear();
    fakeInput = F_Cross;
    callMP();

    // Title, red notice and bottom help.
    const Drawn *title = findDraw("MATCHES");
    check(title && title->centered && title->y == 0x100 && title->width == 307,
          "part 3: title is centered at the top in the large size");
    const Drawn *notice = findDraw("CONNECTING");
    check(notice && notice->centered && notice->y == 0x14A0 && notice->r > 2 * notice->g &&
          notice->r > 2 * notice->b, "part 3: notice is centered and red");
    const Drawn *help = findDraw("PRESS CROSS TO JOIN");
    check(help && help->centered && help->y == 372 * 16, "part 3: help is centered at the bottom");

    // Twelve rows with row 10 chosen: rows 3..10 are visible and the chosen row is in the large bright size.
    check(!hasDraw("ROW 00") && !hasDraw("ROW 01") && !hasDraw("ROW 02"), "part 3: rows above the chosen row scroll out");
    check(hasDraw("LOCKED") && hasDraw("ROW 05") && hasDraw("ROW 10"), "part 3: scrolled rows include the chosen row");
    check(!hasDraw("ROW 11"), "part 3: rows below the visible window are not drawn");
    const Drawn *chosen = findDraw("ROW 10");
    check(chosen && chosen->width == 307 && brightness(chosen) > brightness(findDraw("ROW 05")),
          "part 3: chosen row is larger and brighter");
    const Drawn *normal = findDraw("ROW 05");
    check(normal && normal->width == 288,
          "part 3: ordinary row uses the normal size");

    // Unusable is darker than usable; a setting shows the left/right arrows and right-aligns to the column.
    const Drawn *locked = findDraw("LOCKED");
    check(locked && brightness(locked) < brightness(normal), "part 3: unusable row is darker");
    check(locked && locked->width == 288, "part 3: unusable row keeps the ordinary size");
    const Drawn *setting = findDraw("< DEATHM >");
    check(setting && setting->centered == false, "part 3: setting row shows '< value >' on the right, cut to fit");
    check(setting && setting->x + static_cast<int>(setting->text.size()) * 240 == 300 * 16,
          "part 3: setting right text is right-aligned to the rows column");
    const Drawn *mode = findDraw("MODE");
    check(mode && mode->x == 32 * 16, "part 3: row left text starts at the left margin");

    // Long row texts are cut so both fit their column; the right one stays right-aligned.
    const Drawn *longLeft = findDraw(std::string(6, 'A'));
    const Drawn *longRight = findDraw(std::string(10, 'B'));
    check(longLeft && longRight, "part 3: long row texts are cut to fit the columns");
    check(longLeft && longRight && longLeft->x == 32 * 16 &&
          longRight->x + static_cast<int>(longRight->text.size()) * 240 == 300 * 16 &&
          (static_cast<int>(longLeft->text.size()) + static_cast<int>(longRight->text.size()) + 1) * 240 <= (300 - 32) * 16,
          "part 3: cut row texts leave a gap and stay inside the column");

    // People are a second list beside the rows: scrolled with their chosen row, in the right column.
    check(!hasDraw("P00") && !hasDraw("P01") && hasDraw("P02") && hasDraw("P09"),
          "part 3: people list scrolls with its chosen row");
    const Drawn *person = findDraw("P09");
    check(person && person->x >= 320 * 16, "part 3: people are drawn in the second column");
    const Drawn *personRight = findDraw("READY");
    check(personRight && personRight->x + static_cast<int>(personRight->text.size()) * 240 == 608 * 16,
          "part 3: people right text is right-aligned to the screen margin");

    // Without people the rows use the full width, and very long title/notice/help texts are cut.
    shown.title = std::string(100, 'T');
    shown.notice = std::string(100, 'N');
    shown.help = std::string(100, 'G');
    shown.rows.clear();
    shown.people.clear();
    Row only;
    only.left = std::string(80, 'L');
    only.right = std::string(80, 'R');
    only.chosen = true;
    shown.rows.push_back(only);
    draws.clear();
    callMP();
    check(hasDraw(std::string(35, 'T')), "part 3: long title is cut to the screen width");
    check(hasDraw(std::string(38, 'N')), "part 3: long notice is cut to the screen width");
    check(hasDraw(std::string(38, 'G')), "part 3: long help is cut to the screen width");
    const Drawn *fullRight = findDraw(std::string(21, 'R'));
    const Drawn *fullLeft = findDraw(std::string(13, 'L'));
    check(fullLeft && fullRight, "part 3: full-width row texts are cut to the wider column");
    check(fullLeft && fullRight && fullLeft->x == 32 * 16 &&
          fullRight->x + static_cast<int>(fullRight->text.size()) * 259 == 608 * 16,
          "part 3: full-width row right text is right-aligned to the screen margin");
}

static void testPart3StrangeCharacters()
{
    std::string weird = "HI";
    weird.push_back('\x01'); // control, dropped
    weird += "T%S%N";
    weird.push_back('\x7f'); // DEL, dropped
    weird.push_back('\x80'); // high byte, dropped
    weird.push_back('{');    // 0x7B, not in the font, dropped
    weird += "\xC3\xA9";    // UTF-8 e-acute, bytes dropped
    weird += "ok";
    const std::string clean = "HIT%S%Nok";
    check(fontTextOk("HIT%S%Nok") && !fontTextOk(weird), "part 3: test setup sanity");

    resetAll();
    Page shown;
    shown.title = "MATCH " + weird;
    shown.notice = "NOTE " + weird;
    shown.help = "HELP " + weird;
    Row row;
    row.left = "L" + weird;
    row.right = "R" + weird;
    row.chosen = true;
    row.setting = true;
    shown.rows.push_back(row);
    bool openFlag = false;
    Pages pages;
    pages.open = [&](bool) { openFlag = true; };
    pages.page = [&](Page &p) { if (!openFlag) return false; p = shown; return true; };
    pages.press = [](Button) {};
    pages.type = [](char32_t) {};
    pages.closed = [] {};
    tmb::multiplayer::setPages(pages);
    callMP();
    draws.clear();
    fakeInput = F_Cross;
    callMP();
    check(hasDraw("MATCH " + clean), "part 3: strange bytes in a title are dropped, lowercase kept, no format");
    check(hasDraw("NOTE " + clean) && hasDraw("HELP " + clean),
          "part 3: strange bytes in notice/help are dropped and no format is used");
    check(hasDraw("L" + clean) && hasDraw("< R" + clean + " >"),
          "part 3: strange bytes in rows are dropped and setting arrows stay");
    bool allOk = true;
    for (const Drawn &d : draws)
        allOk = allOk && fontTextOk(d.text);
    check(allOk, "part 3: every drawn string has only characters the font has");

    // People names/status go through the same font-only filter (rows empty: people use the full width).
    resetAll();
    shown.rows.clear();
    Row person;
    person.left = "P" + weird;
    person.right = "S" + weird;
    person.chosen = true;
    shown.people.push_back(person);
    openFlag = false;
    tmb::multiplayer::setPages(pages);
    callMP();
    draws.clear();
    fakeInput = F_Cross;
    callMP();
    check(hasDraw("P" + clean) && hasDraw("S" + clean),
          "part 3: player names and status drop bytes the font does not have");
    allOk = true;
    for (const Drawn &d : draws)
        allOk = allOk && fontTextOk(d.text);
    check(allOk, "part 3: every people string has only characters the font has");
}

static void frameOf(uint32_t screen) // uiMain's: the clutter every frame, then the screen unless one is being changed
{
    R5900Context c = baseCtx();
    callHook(kUiFilmClutter, c);
    if (W(kTransitioning) == 1u || W(kExitUi) != 0u)
        return;
    c = baseCtx();
    callHook(screen == 3u ? kUiCarSel : screen == 5u ? kUiLvlSel : kUiGameModesMP, c);
}
static void changeScreen() // what uiChangeScreen and uiSetScreen do
{
    SW(kTransitioning, 0u);
    callSetScreen();
    SW(kScreen, W(kNextScreen));
}
static void testBorrowedScreens()
{
    resetAll();
    const uint32_t high = SHELL + 0x18000u;
    for (uint32_t i = 0; i < 15; ++i)
        SW(SHELL + 0x1a2c8u + i * 4u, (i + 3u) % 15u * 0x20u + 0x20u); // the screen's own order
    for (uint32_t i = 9; i < 13; ++i)
        SW(high + 0x218cu + i * 4u, 1u);
    for (uint32_t i = 0; i < 21; ++i)
        SW(high + 0x21ccu + i * 4u, i % 2u), SW(0x486a58u + i * 4u, i != 4u);
    const auto locksAsBefore = [&]
    {
        for (uint32_t i = 0; i < 16; ++i)
            if (W(high + 0x218cu + i * 4u) != (i >= 9 && i < 13 ? 1u : 0u) || W(0x486918u + i * 4u))
                return false;
        for (uint32_t i = 0; i < 21; ++i)
            if (W(high + 0x21ccu + i * 4u) != i % 2u || W(0x486a58u + i * 4u) != (i != 4u ? 1u : 0u))
                return false;
        return true;
    };
    bool alive = true, startNow = false;
    int pageCalls = 0, closedCalls = 0, pressCalls = 0, what = 0;
    uint32_t gotCar = 0u;
    std::string gotMap;
    Pages pages;
    pages.open = [](bool) {};
    pages.page = [&](Page &p) { ++pageCalls; if (startNow) SW(kExitUi, 1u); p.title = "LOBBY"; return alive; };
    pages.press = [&](Button)
    {
        ++pressCalls;
        if (what == 1)
            tmb::multiplayer::chooseCar(0xA0u, [&](uint32_t k) { gotCar = k; });
        if (what == 2)
            tmb::multiplayer::chooseLevel("rooftop", {"suburb", "junkyard", "rooftop", "roofboss"}, [&](const std::string &m) { gotMap = m; });
    };
    pages.type = [](char32_t) {};
    pages.closed = [&] { ++closedCalls; };
    const auto go = [&](int where) { what = where; tmb::multiplayer::pageButton(Button::Ok); callMP(); };
    tmb::multiplayer::setPages(pages);
    callMP();
    fakeInput = F_Cross;
    callMP();

    // Away to the cars, a look around, one picked, back.
    tmb::multiplayer::pageButton(Button::Ok);
    go(1);
    check(pressCalls == 1, "borrowed: the presses after the one that leaves are dropped");
    check(W(kNextScreen) == 3u && W(kTransitioning) == 1u && W(0x4fb298u) == 1u && W(kNextMovie) == 6u &&
          W(high + 0x235cu) == 4u && W(high + 0x2360u) == 2u, "borrowed: the car select opens on the present car");
    check(!tmb::multiplayer::pageInputOpen() && tmb::multiplayer::onlinePageOpen(), "borrowed: the game reads the pad, still online");
    int before = pageCalls;
    shapes.clear();
    for (int i = 0; i < 5; ++i)
        frameOf(2u);
    check(!shapes.empty(), "borrowed: our page stands over the painted board until the next film runs");
    shapes.clear();
    SW(0x4fb1bcu, 1u), SW(0x4fb7a4u, 1u);
    frameOf(2u), --pageCalls;
    check(shapes.empty(), "borrowed: the film of the car select is seen");
    check(pageCalls == before + 5, "borrowed: the page is asked while the screens change");
    changeScreen();
    check(closedCalls == 0 && W(kScreen) == 3u, "borrowed: leaving for the cars does not close the page");
    before = pageCalls;
    frameOf(3u);
    frameOf(3u);
    check(pageCalls == before + 2 && carSelCalls == 2, "borrowed: page and car select run");
    for (uint32_t i = 0; i < 16; ++i)
        check(W(high + 0x218cu + i * 4u) == 0u, "borrowed: every car is open");
    SW(0x4fb298u, 10u);
    borrow = 1;
    frameOf(3u);
    check(gotCar == (10u + 3u) % 15u * 0x20u + 0x20u && W(kNextScreen) == 2u && W(kNextMovie) == 0x77u && W(0x4fb3dcu) == 0u,
          "borrowed: the picked car comes back and the way leads to our page");
    changeScreen();
    check(locksAsBefore() && closedCalls == 0, "borrowed: the locks are put back");
    draws.clear();
    what = 0;
    frameOf(2u);
    check(hasDraw("LOBBY") && tmb::multiplayer::pageInputOpen() && carSelCalls == 3, "borrowed: the page is there again");

    // Triangle: no car.
    gotCar = 0u;
    go(1);
    changeScreen();
    borrow = 2;
    frameOf(3u);
    check(gotCar == 0u && W(kNextScreen) == 2u, "borrowed: triangle picks nothing");
    changeScreen();
    check(locksAsBefore(), "borrowed: locks after triangle");
    what = 0;
    frameOf(2u);

    // The levels: only ours, in the table that mode 7 goes by.
    go(2);
    check(W(kNextScreen) == 5u && W(0x4fb29cu) == 4u && W(high + 0x235cu) == 7u && W(0x486a58u) == 1u && W(0x486a58u + 8u) == 0u &&
          W(0x486a58u + 16u) == 1u && W(0x486a58u + 80u) == 1u, "borrowed: the level select has our levels");
    changeScreen();
    SW(0x4fb29cu, 20u);
    borrow = 1;
    frameOf(5u);
    check(gotMap == "roofboss" && W(kNextScreen) == 2u, "borrowed: the picked level comes back");
    changeScreen();
    check(locksAsBefore(), "borrowed: locks and table after the levels");
    what = 0;
    frameOf(2u);

    // The match begins meanwhile: everything is put back.
    go(1);
    changeScreen();
    startNow = true;
    frameOf(3u);
    check(locksAsBefore(), "borrowed: a match that begins ends the trip");
    startNow = false;
    SW(kExitUi, 0u);
    what = 0;
    frameOf(2u);
    check(tmb::multiplayer::pageInputOpen() && closedCalls == 0, "borrowed: and after it the page is there");

    // Thrown out of the lobby meanwhile: what is picked then is not handed on.
    gotCar = 0u;
    go(1);
    changeScreen();
    alive = false;
    frameOf(3u);
    borrow = 1;
    frameOf(3u);
    check(gotCar == 0u && W(kNextScreen) == 2u, "borrowed: no car without a page");
    changeScreen();
    draws.clear();
    frameOf(2u);
    check(hasDraw("SPLIT SCREEN") && locksAsBefore(), "borrowed: back to the top page");
    // Split screen or any other way to these screens: the game's own.
    SW(kNextScreen, 3u);
    callSetScreen();
    borrow = 1;
    frameOf(3u);
    check(W(kNextScreen) == 4u, "borrowed: the offline car select is untouched");
}

static void testLayouts()
{
    const char *const path = std::getenv("MENU_DUMP");
    Page p;
    const auto show = [&](const char *name)
    {
        resetAll();
        Pages pages;
        pages.open = [](bool) {};
        pages.page = [&](Page &out) { out = p; return true; };
        pages.press = [](Button) {};
        pages.type = [](char32_t) {};
        pages.closed = [] {};
        tmb::multiplayer::setPages(pages);
        callMP();
        draws.clear();
        shapes.clear();
        if (path)
            dump = std::fopen((std::string(path) + "/" + wideName + name + ".txt").c_str(), "w");
        fakeInput = F_Cross;
        callMP();
        if (dump)
            std::fclose(dump), dump = nullptr;
        for (const Drawn &d : draws) // nothing leaves the picture
        {
            const int w = static_cast<int>(d.text.size()) * (d.width + d.spacingX), x = d.centered ? d.x - w / 2 : d.x;
            const int side = static_cast<int>((pictureWidth - 640.0f) * 8.0f);
            if (x < -side || x + w > 640 * 16 + side || d.y < 0 || d.y + d.width > 448 * 16)
                check(false, ("layout: outside the picture: " + d.text).c_str());
        }
        for (const Shape &s : shapes)
            for (int i = 0; i < 6; ++i)
                check(s.xy[i] >= (i % 2 ? 0.0f : 240.0f - pictureWidth / 2.0f) - 0.1f && s.xy[i] <= (i % 2 ? 448.0f : 400.0f + pictureWidth / 2.0f) + 0.1f, "layout: a shape outside the picture");
        check(!shapes.empty(), "layout: the plate is drawn");
    };
    if (path)
    {
        resetAll();
        dump = std::fopen((std::string(path) + "/" + wideName + "top.txt").c_str(), "w");
        callMP();
        std::fclose(dump), dump = nullptr;
    }
    using tmb::multiplayer::Look;
    p.look = Look::List, p.title = "LAN LOBBY", p.head = {"GAME", "TYPE", "LEVEL", "#", "STATE"}, p.help = "HOST: KRISTA";
    p.hints = {{"X", "select"}, {"T", "back"}, {"S", "refresh"}};
    p.rows = {{"HOST NEW GAME", "", false}, {"REFRESH LIST", "", false}};
    for (int i = 0; i < 16; ++i)
        p.rows.push_back({i == 2 ? std::string(64, 'W') : "Krista's match", i % 3 ? "PLAYING" : "VERSION", i == 4, i % 3 != 0, false, {"DM", i % 2 ? "BLACKFIELD ASYLUM" : "SUBURBS", "3/8"}});
    show("list");
    check(hasDraw("LEVEL") && hasDraw("BLACKFIELD ASYLUM") && hasDraw("PLAYING") && hasDraw("VERSION"), "layout: the list of games");

    p = {}, p.look = Look::Setup, p.title = "GAME SETUP", p.map = "asylum", p.name = "Arkada64's match", p.count = "SUBURBS", p.help = "LEFT AND RIGHT: CHANGE A SETTING";
    p.hints = {{"X", "choose level"}, {"T", "back"}};
    p.rows = {{"MODE", "DEATHMATCH", false, true, true}, {"LEVEL", "BLACKFIELD ASYLUM", true, true, true}, {"SCORING", "DOG EAT DOG", false, true, true},
              {"KILL LIMIT", "NONE", false, true, true}, {"SCORE LIMIT", "1000", false, true, true}, {"TIME LIMIT", "10 MINUTES", false, true, true},
              {"PLAYERS", "8", false, true, true}, {"BOTS", "2", false, true, true}, {"TRAFFIC", "ON", false, true, true}, {"JOIN MID MATCH", "YES", false, true, true}, {"BALANCE", "TMB ONLINE", false, true, true}, {"DONE", "", false}};
    show("setup");
    check(hasDraw("< BLACKFIELD ASYLUM >") && hasDraw("JOIN MID MATCH:") && hasDraw("DEATHMATCH") && hasDraw("DONE"), "layout: the setup");
    p = {}, p.look = Look::Setup, p.title = "CREATE GAME", p.help = "TYPE ON THE KEYBOARD", p.hints = {{"X", "create"}, {"T", "back"}};
    p.rows = {{"NAME", std::string(24, 'W') + "_", true}, {"PASSWORD", "NONE", false}, {"CREATE GAME", "", false}};
    show("create");
    check(hasDraw(std::string(24, 'W') + "_") && hasDraw("PASSWORD") && hasDraw("CREATE GAME"), "layout: a new game");

    p = {}, p.look = Look::Lobby, p.title = "WAITING ROOM", p.name = "Arkada64's match", p.help = "NOT EVERYBODY IS READY";
    p.hints = {{"X", "choose car"}, {"T", "leave"}, {"", "type to chat"}};
    p.info = {{"LEVEL", "BLACKFIELD ASYLUM"}, {"MODE", "DEATHMATCH"}, {"TIME LIMIT", "10 MIN."}, {"SCORE LIMIT", "1000"}, {"SCORING", "DOG EAT DOG"}, {"BALANCE", "TMB ONLINE"}, {"JOIN MID MATCH", "YES"}};
    for (int i = 0; i < 8; ++i)
        p.people.push_back({i == 1 ? std::string(16, 'W') : "Arkada64", i == 0 ? "HOST" : i % 2 ? "READY" : "WAITING", i == 0, true, false,
                            {i % 2 ? "MANSLAUGHTER" : "YELLOW JACKET", i ? std::to_string(40 + i * 20) : ""}});
    p.rows = {{"START GAME", "", false}, {"SELECT CAR", "MANSLAUGHTER", true, true, true}, {"SELECT LEVEL", "BLACKFIELD ASYLUM", false, true, true}, {"GAME SETUP", "", false}, {"REALLY LEAVE?", "", false}};
    p.chat = {{"Krista", "hey, blackfield again? I would rather have the junkyard this time"}};
    show("lobby");
    for (const char *t : {"PLAYER NAME", "STATUS", "MANSLAUGHTER", "YELLOW JACKET", "180", "WAITING", "REALLY LEAVE?", "SELECT LEVEL", "LEVEL : BLACKFIELD ASYLUM", "SCORING : DOG EAT DOG", "NOT EVERYBODY IS READY"})
        check(hasDraw(t), t);
    p.chat = {{"", "Krista joined the game"}, {"Krista", "hey, snowy roads again? I would rather have the junkyard this time, it is a lot more fun with eight"}, {"Arkada64", "ok", true}};
    p.chatOpen = true, p.say = "let me change it", p.hints = {{"", "enter: send"}, {"", "esc: back"}};
    show("chat");
    check(hasDraw("SAY: ") && hasDraw("let me change it_") && !hasDraw("SELECT LEVEL"), "layout: the chat");
    p.chat.assign(10, {std::string(40, 'N'), std::string(200, 'M')});
    p.say = std::string(300, 'x');
    show("chat_long");

    p = {}, p.title = "PASSWORD", p.help = "TYPE THE PASSWORD ON THE KEYBOARD", p.hints = {{"X", "join"}, {"T", "back"}}, p.rows = {{"JOIN", "****", true}};
    show("plain");
}

int main()
{
    reg.registerFunction(kUiSetScreen, &uiSetScreen__Fv_0x199b30);
    reg.registerFunction(kUiGameModesMP, &uiGameModes_MP__Fv_0x195408);
    tmb::multiplayer::install(reg);
    testPart2();
    testPart3OpenAndBack();
    testPart3TypeAndPress();
    testPart3ExitUiAndReturn();
    testPart3Drawing();
    testPart3StrangeCharacters();
    testBorrowedScreens();
    testLayouts();
    pictureWidth = 853.333f, wideName = "wide_";
    testLayouts();
    pictureWidth = 640.0f, wideName = "";
    if (failures)
    {
        std::fprintf(stderr, "%d multiplayer checks failed\n", failures);
        return 1;
    }
    std::printf("multiplayer page checks passed\n");
    return 0;
}
'''


def compiler():
    cxx = os.environ.get("CXX") or shutil.which("g++")
    if cxx:
        return cxx
    for candidate in (ROOT.parent / "kit" / "ucrt64" / "bin" / "g++.exe",
                      ROOT.parent / "kit" / "mingw64" / "bin" / "g++.exe"):
        if candidate.exists():
            return str(candidate)
    return None


HARNESS_DEFINED = {
    "uiCarSel__Fv_0x1963b0",
    "uiLvlSel__Fv_0x1976b0",
    "uiGetInput__Fv_0x199880",
    "uiGameModes_MP__Fv_0x195408",
    "uiSetScreen__Fv_0x199b30",
    "playShellSFXSound__10ShellSoundi_0x179720",
    "fontSetColor__Fiiii_0x1c4258",
    "fontSetCharSizesInSubPixels__Fiiiii_0x1c4700",
    "fontSetCursorAtSubPixel__Fiii_0x1c47b8",
    "fontSpritePrint__FiPc_0x1c47d8",
    "fontSpritePrintCentered__FiPc_0x1c4568",
}


class MultiplayerTests(unittest.TestCase):
    def test_pages_native(self):
        cxx = compiler()
        if not cxx:
            self.skipTest("no C++ compiler found")
        source = PAGE_CPP.read_text(encoding="utf-8")
        names = sorted(set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*_0x[0-9A-Fa-f]+)\b", source)))
        with tempfile.TemporaryDirectory(prefix="tmb_multiplayer_") as td:
            tmp = Path(td)
            (tmp / "tmb_multiplayer.cpp").write_text(source, encoding="utf-8")
            shutil.copyfile(PAGE_H, tmp / "tmb_multiplayer.h")
            (tmp / "tmb_port.h").write_text(STUB_PORT, encoding="utf-8")
            (tmp / "tmb_native_blocks.h").write_text(STUB_NATIVE_BLOCKS, encoding="utf-8")
            (tmp / "tmb_original.h").write_text(STUB_ORIGINAL, encoding="utf-8")
            (tmp / "bozo").mkdir()
            (tmp / "bozo" / "port.h").write_text(STUB_BOZO_PORT, encoding="utf-8")
            (tmp / "tmb_functions.h").write_text(
                "#pragma once\n#include \"tmb_port.h\"\n"
                + "".join(f"void {name}(uint8_t *, R5900Context *, Runtime *);\n" for name in names),
                encoding="utf-8")
            (tmp / "stub_funcs.cpp").write_text(
                "#include \"tmb_port.h\"\n"
                + "".join(f"void {name}(uint8_t *, R5900Context *, Runtime *) {{}}\n" for name in names if name not in HARNESS_DEFINED),
                encoding="utf-8")
            (tmp / "harness.cpp").write_text(HARNESS, encoding="utf-8")
            exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
            cmd = [cxx, "-std=c++20", "-O0", "-w", "-I", str(tmp),
                   str(tmp / "tmb_multiplayer.cpp"), str(tmp / "stub_funcs.cpp"), str(tmp / "harness.cpp"),
                   "-o", str(exe)]
            built = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, f"compile failed\n{built.stdout}\n{built.stderr}")
            ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
            self.assertEqual(ran.returncode, 0, f"page tests failed\n{ran.stdout}\n{ran.stderr}")
            self.assertIn("multiplayer page checks passed", ran.stdout)

    def test_keep_frames_going_includes_online_page(self):
        overrides = (ROOT / "runtime" / "tmb_overrides.cpp").read_text(encoding="utf-8")
        self.assertIn("tmb::rules::online() || tmb::multiplayer::onlinePageOpen()", overrides)

    def test_page_enter_is_ok(self):
        cxx = compiler()
        if not cxx:
            self.skipTest("no C++ compiler found")
        with tempfile.TemporaryDirectory(prefix="tmb_page_keys_") as td:
            tmp = Path(td)
            (tmp / "SDL3").mkdir()
            (tmp / "SDL3" / "SDL_keycode.h").write_text(
                "#pragma once\n#include <cstdint>\n"
                "typedef uint32_t SDL_Keycode;\ntypedef uint16_t SDL_Keymod;\n"
                "constexpr SDL_Keycode SDLK_BACKSPACE = 8, SDLK_RETURN = 13, SDLK_ESCAPE = 27, "
                "SDLK_UP = 100, SDLK_DOWN = 101, SDLK_LEFT = 102, SDLK_RIGHT = 103, SDLK_KP_ENTER = 104;\n"
                "constexpr SDL_Keymod SDL_KMOD_ALT = 0x300;\n", encoding="utf-8")
            (tmp / "check.cpp").write_text(r'''
#include "tmb_page_keys.h"
#include <cstdio>
using tmb::page_keys::Action;
using tmb::page_keys::pageKeyAction;
int main()
{
    int bad = 0;
    auto check = [&](bool ok, const char *what) { if (!ok) { std::fprintf(stderr, "%s\\n", what); ++bad; } };
    check(pageKeyAction(SDLK_RETURN, 0, false) == Action::Ok, "Enter sends Ok");
    check(pageKeyAction(SDLK_KP_ENTER, 0, false) == Action::Ok, "keypad Enter sends Ok");
    check(pageKeyAction(SDLK_RETURN, 0, true) == Action::None, "repeated Enter does nothing");
    check(pageKeyAction(SDLK_KP_ENTER, 0, true) == Action::None, "repeated keypad Enter does nothing");
    check(pageKeyAction(SDLK_RETURN, SDL_KMOD_ALT, false) == Action::None, "Alt+Enter does nothing");
    check(pageKeyAction(SDLK_KP_ENTER, SDL_KMOD_ALT, false) == Action::None, "Alt+keypad Enter does nothing");
    check(pageKeyAction(SDLK_BACKSPACE, 0, true) == Action::Backspace, "Backspace repeats");
    check(pageKeyAction(SDLK_UP, 0, false) == Action::Up, "Up is a page button");
    check(pageKeyAction(SDLK_ESCAPE, 0, false) == Action::Back, "Escape is Back");
    check(pageKeyAction('a', 0, false) == Action::None, "letters stay text");
    return bad ? 1 : 0;
}
''', encoding="utf-8")
            exe = tmp / ("check.exe" if os.name == "nt" else "check")
            cmd = [cxx, "-std=c++20", "-I", str(tmp), "-I", str(ROOT / "bozo"),
                   str(tmp / "check.cpp"), "-o", str(exe)]
            built = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, f"compile failed\n{built.stdout}\n{built.stderr}")
            ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(ran.returncode, 0, f"enter key test failed\n{ran.stdout}\n{ran.stderr}")

    def test_window_page_input_watch(self):
        window = (ROOT / "bozo" / "tmb_window.cpp").read_text(encoding="utf-8")
        self.assertIn("SDL_AddEventWatch(pageEventWatch", window)
        self.assertIn("tmb::multiplayer::pageInputOpen()", window)
        self.assertIn("SDL_StartTextInput(focus)", window)
        self.assertIn("SDL_StopTextInput(target)", window)
        self.assertIn("SDL_EVENT_TEXT_INPUT", window)
        self.assertIn("pageKeyAction", window)
        self.assertIn("pageNextCodePoint", window)
        self.assertIn("tmb::multiplayer::pageButton", window)
        self.assertIn("tmb::multiplayer::pageText", window)
        self.assertIn("pageButtonForBinding", window)
        self.assertIn("kLeftTriggerButton", window)
        self.assertIn("kRightTriggerButton", window)
        self.assertIn("tmb::net::matchInputOpen()", window)
        self.assertIn("tmb::net::matchButton", window)
        self.assertIn("tmb::net::matchText", window)
        self.assertIn("tmb::net::matchCapturePad()", window)
        self.assertIn("tmb::net::matchCaptureKeyboard()", window)
        self.assertIn("matchText(13)", window)
        self.assertIn("matchText(27)", window)
        self.assertIn("matchText(U't')", window)
        self.assertIn("addPadFilter(matchPadFilter", window)
        self.assertIn("SDL_GetGamepadFromID", window)
        self.assertIn("menuStart", window)
        twod = (ROOT / "runtime" / "tmb_2d.cpp").read_text(encoding="utf-8")
        self.assertIn("tmb::net::onFrameDraw(rdram, ctx, runtime)", twod)
        self.assertIn("dialogFrame", twod)


if __name__ == "__main__":
    unittest.main()
