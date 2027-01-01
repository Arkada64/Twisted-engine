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
void playShellSFXSound__10ShellSoundi_0x179720(uint8_t *, R5900Context *c, Runtime *)
{
    ++soundCalls;
    lastSound = static_cast<int>(getRegU32(c, 5));
}

// Font stand-ins: record every printed string with the current color, size and cursor.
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
}
void fontSpritePrint__FiPc_0x1c47d8(uint8_t *r, R5900Context *c, Runtime *rt) { recordPrint(r, c, false); }
void fontSpritePrintCentered__FiPc_0x1c4568(uint8_t *r, R5900Context *c, Runtime *rt) { recordPrint(r, c, true); }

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
    callSetScreen(); // puts the page state back to the start
    draws.clear();
    uiGetInputCalls = originalMPCalls = originalSetScreenCalls = soundCalls = 0;
    lastSound = -1;
}
static bool hasDraw(const std::string &text, bool centered = true)
{
    for (const Drawn &d : draws)
        if (d.text == text && d.centered == centered) return true;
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

static void testPart2()
{
    // The MULTIPLAYER page with ONLINE (line 0) or LAN (line 1) selected keeps frames going; SPLIT SCREEN and
    // offline do not. A page from setPages keeps frames going while open too, and not after it closes.
    resetAll();
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: no page before MULTIPLAYER is drawn");

    callMP(); // ONLINE selected, top page
    check(tmb::multiplayer::onlinePageOpen(), "part 2: ONLINE on the top page keeps frames going");
    check(hasDraw("MULTIPLAYER") && hasDraw("ONLINE") && hasDraw("NOT READY YET"),
          "part 2: top page draws title, ONLINE and NOT READY YET when no pages are set");

    fakeInput = F_Down;
    callMP(); // LAN selected
    check(tmb::multiplayer::onlinePageOpen(), "part 2: LAN on the top page keeps frames going");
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
    check(tmb::multiplayer::onlinePageOpen(), "part 2: top page ONLINE true before leaving");
    fakeInput = F_Triangle;
    callMP();
    check(W(kNextScreen) == 0u && W(kTransitioning) == 1u, "part 2: Triangle asks for the title screen");
    check(!tmb::multiplayer::onlinePageOpen(), "part 2: leaving MULTIPLAYER for the title is offline");

}

int main()
{
    reg.registerFunction(kUiSetScreen, &uiSetScreen__Fv_0x199b30);
    reg.registerFunction(kUiGameModesMP, &uiGameModes_MP__Fv_0x195408);
    tmb::multiplayer::install(reg);
    testPart2();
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


if __name__ == "__main__":
    unittest.main()
