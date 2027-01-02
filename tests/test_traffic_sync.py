"""Traffic sync (REVIEW_10 part 4): the game's side stays off until the net layer calls it, the API and the paper
are there, and every registered routine has its TMB_PORT_ORIGINAL marker in decomp/src."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "runtime"
DECOMP = ROOT / "decomp" / "src"
HEADER = RUNTIME / "tmb_traffic.h"
SOURCE = RUNTIME / "tmb_traffic.cpp"
PAPER = ROOT / "docs" / "TRAFFIC_SYNC.md"


def stripped(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


class TrafficSyncTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue(HEADER.is_file(), "runtime/tmb_traffic.h is missing")
        self.assertTrue(SOURCE.is_file(), "runtime/tmb_traffic.cpp is missing")
        self.assertTrue(PAPER.is_file(), "docs/TRAFFIC_SYNC.md is missing")
        self.header = HEADER.read_text(encoding="utf-8", errors="replace")
        self.source = SOURCE.read_text(encoding="utf-8", errors="replace")
        self.paper = PAPER.read_text(encoding="utf-8", errors="replace")

    def test_header_declares_the_api(self):
        for name in (
            "void install(tmb::Registry &runtime);",
            "enum class Role : uint8_t",
            "Off = 0", "Host = 1", "Guest = 2",
            "struct State", "int32_t ordinal", "int32_t id", "uint32_t kind", "float heading", "float speed",
            "float health", "uint8_t alive", "int count();", "int liveCount();",
            "bool getCar(int ordinal, State &out);", "bool getCarById(int id, State &out);",
            "bool setPlace(", "bool setHeading(", "bool setSpeed(", "bool setHealth(", "bool setKind(",
            "bool setState(", "bool setAlive(",
            "void poll(uint64_t step);", "enum class EventType : uint8_t",
            "Hit = 0", "Wrecked = 1", "CameBack = 2",
            "void setEventCallback(", "bool pollEvent(Event &event);", "void clearEvents();",
            "bool guestUpdate(int ordinal, const State &state, uint64_t step);",
            "bool applyHit(int ordinal, int damage, int from);", "bool wreck(int ordinal, int from);",
            "bool applyCameBack(int ordinal, const State &state, uint64_t step);", "bool applyGone(int ordinal);",
            "void setRole(Role role, uint64_t step = 0);", "Role role();", "void promote(uint64_t step = 0);",
        ):
            self.assertIn(name, self.header, f"tmb_traffic.h lacks {name!r}")

    def test_off_by_default_and_retail_when_off(self):
        code = stripped(self.source)
        self.assertRegex(code, r"std::atomic<Role>\s+g_role\s*\{\s*Role::Off\s*\}")
        # Off: the input hooks and fodderTakeHit go to the game's own function; fodderRespawn keeps the online rule.
        self.assertIn("tmb::rules::online()", code)
        self.assertIn("if (role != Role::Off)", code)
        # Guest: no AI (return to the caller without the original), no respawn, no highway spawn.
        self.assertIn("guestInputs(rdram, ctx, runtime, vehicle, ordinal);", code)
        self.assertIn("if (role == Role::Guest)", code)
        self.assertIn("setReturnS32(ctx, 0);", code)
        # Interpolation in simulation steps (1/60 s): a span in steps and alpha t / span.
        self.assertIn("kMaxSpan = 60u", code)
        self.assertIn("guestApplyLocked", code)
        self.assertIn("static_cast<float>(c.t) / static_cast<float>(c.span)", code)

    def test_registered_routines_are_marked(self):
        addresses = re.findall(r"registerFunction\(\s*0x([0-9A-Fa-f]+)[uUlL]*\s*,", self.source)
        self.assertEqual(
            {int(a, 16) for a in addresses},
            {0x133420, 0x12B560, 0x12AF88, 0x12BA78, 0x12B418, 0x18E768},
            "the hooks tmb::traffic::install registers changed",
        )
        decomp = "".join(path.read_text(encoding="utf-8", errors="replace") for path in sorted(DECOMP.glob("*.cpp")))
        marked = {int(a, 16) for a in re.findall(r"TMB_PORT_ORIGINAL\(\s*0x([0-9A-Fa-f]+)\s*\)", decomp)}
        for address in (0x133420, 0x12B560, 0x12AF88, 0x12BA78, 0x12B418, 0x18E768):
            self.assertIn(address, marked, f"0x{address:x} has no TMB_PORT_ORIGINAL marker in decomp/src")
        # The markers are in files that are not the other agent's dirty decomp files.
        dirty = ("989snd.cpp", "hud.cpp", "particle.cpp", "sound.cpp")
        for name in dirty:
            text = (DECOMP / name).read_text(encoding="utf-8", errors="replace") if (DECOMP / name).is_file() else ""
            for address in (0x133420, 0x12B560, 0x12AF88, 0x12BA78, 0x18E768):
                self.assertNotIn(f"TMB_PORT_ORIGINAL(0x{address:x})", text, f"marker in {name}")

    def test_the_paper_states_the_required_points(self):
        for needle in (
            "same on every PC", "firstFodderCar", "0x131600", "0x1b28e8", "maxNumFodder",
            "0x1b3dc8", "kind", "heading", "speed", "alive", "health",
            "Host", "Guest", "1/60", "no respawn", "span",
            "Hit", "Wrecked", "CameBack", "applyHit", "applyCameBack",
            "one explosion", "Wrecked", "promote", "without a jump", "no teleport", "HighwayDirector",
            "Bytes per car per update", "mathfRand", "camera", "cheap", "Open:",
        ):
            self.assertIn(needle, self.paper, f"docs/TRAFFIC_SYNC.md lacks {needle!r}")

    def test_no_network_or_other_agents_files_are_used(self):
        code = stripped(self.source)
        self.assertNotIn('#include "net/', self.source)
        for forbidden in ("tmb_net_hooks.h", "tmb_multiplayer.h", "login.h"):
            self.assertNotIn(forbidden, self.source)
        # The install line is the main agent's edit of runtime/tmb_overrides.cpp; the header names it.
        self.assertIn("tmb::traffic::install", self.paper)


if __name__ == "__main__":
    unittest.main()
