"""REVIEW_10 part 1: the pedestrians switch. The player's wish (--pedestrians 0/1) is kept apart from the match switch,
reset() at the end of a match puts the wish back (two matches in a row), and the switch only applies online/LAN, so
offline play stays retail. Source checks: the logic lives in runtime/tmb_level_options.cpp with no standalone build."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LEVEL = ROOT / "runtime" / "tmb_level_options.cpp"
WINDOW = ROOT / "bozo" / "tmb_window.cpp"
LAUNCHER = ROOT / "launcher" / "src" / "main.cpp"


def stripped(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def body(code, signature):
    at = code.index(signature)
    brace = code.index("{", at + len(signature) - 1)
    depth, i = 0, brace
    while i < len(code):
        if code[i] == "{":
            depth += 1
        elif code[i] == "}":
            depth -= 1
            if depth == 0:
                return code[brace:i + 1]
        i += 1
    raise AssertionError("unbalanced braces for " + signature)


def squash(text):
    return re.sub(r"\s+", " ", text)


class PedestriansSwitchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.code = stripped(LEVEL.read_text(encoding="utf-8", errors="replace"))

    def test_default_is_on_and_offline_stays_retail(self):
        self.assertRegex(self.code, r"g_playerPedestrians\s*\{\s*true\s*\}")
        off = squash(body(self.code, "bool pedestriansOff()"))
        self.assertIn("!g_pedestrians.load(std::memory_order_relaxed) && tmb::rules::online()", off)

    def test_reset_restores_the_players_wish_for_the_next_match(self):
        set_wish = squash(body(self.code, "void setPlayerPedestrians(bool on)"))
        self.assertIn("g_playerPedestrians.store(on", set_wish)
        self.assertIn("g_pedestrians.store(on", set_wish)
        reset = squash(body(self.code, "void reset()"))
        self.assertIn("g_pedestrians.store(g_playerPedestrians.load(std::memory_order_relaxed)", reset)
        self.assertNotIn("g_playerPedestrians.store", reset)  # the wish itself is never cleared by a match's end

    def test_the_switch_is_checked_by_the_pedestrian_hooks(self):
        self.assertGreaterEqual(len(re.findall(r"pedestriansOff\(\)", self.code)), 6)
        for name in ("setPedestrians(bool on)", "setOnlineStart(bool on)"):
            self.assertIn(name, self.code)

    def test_game_and_launcher_hand_the_wish_over(self):
        window = stripped(WINDOW.read_text(encoding="utf-8", errors="replace"))
        self.assertIn("tmb::level::setPlayerPedestrians(pedestrians)", window)
        launcher = stripped(LAUNCHER.read_text(encoding="utf-8", errors="replace"))
        self.assertIn('"--pedestrians"', launcher)


if __name__ == "__main__":
    unittest.main()
