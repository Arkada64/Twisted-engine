"""REVIEW_8 part 2: every override in runtime/ with code after a live tmb::original call must either be in
docs/LEAVING_OVERRIDES.md or ask ctx->leaving. Calls on a context of the override's own never leave (BozoEngine
kernel.md 3b): a local `R5900Context name = *ctx` copy (passed by name or `&name`) is ignored; any other
context, including an alias of ctx, is treated as live. tmb_net_hooks.cpp and tmb_multiplayer.cpp are Ark's
agent's this round."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "runtime"
TABLE = ROOT / "docs" / "LEAVING_OVERRIDES.md"
RESTRICTED = {"tmb_net_hooks.cpp", "tmb_multiplayer.cpp"}


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def functions(text):
    """(name, body) of the function definitions in a file (the same shape the overrides use)."""
    for match in re.finditer(r"^[ \t]*(?:[\w:<>,*&~]+\s+)+(\w+)\s*\([^;{}]*\)\s*(?:const\s*)?\{", text, re.M):
        brace = text.find("{", match.start())
        depth, at = 0, brace
        while at < len(text):
            if text[at] == "{":
                depth += 1
            elif text[at] == "}":
                depth -= 1
                if depth == 0:
                    break
            at += 1
        yield match.group(1), text[brace:at + 1]


def call_arguments(body, open_paren):
    depth, at = 0, open_paren
    while at < len(body):
        if body[at] == "(":
            depth += 1
        elif body[at] == ")":
            depth -= 1
            if depth == 0:
                break
        at += 1
    args, depth, current = [], 0, ""
    for ch in body[open_paren + 1:at]:
        if ch in "([{<":
            depth += 1
        elif ch in ")]}>":
            depth -= 1
        if ch == "," and depth == 0:
            args.append(current)
            current = ""
        else:
            current += ch
    args.append(current)
    return args, at


def table_functions():
    names = set()
    for line in TABLE.read_text(encoding="utf-8").splitlines():
        if not line.startswith("|"):
            continue
        cells = [cell.strip() for cell in line.strip("|").split("|")]
        if len(cells) < 2 or not cells[0].startswith("`"):
            continue
        for name in re.findall(r"`(\w+)`", cells[0]):
            names.add(name)
    return names


def offences(text, name):
    """Each live-context tmb::original call with code after it that is not a plain return/end."""
    for func, body in functions(text):
        # Contexts of the function's own: local copies of the thread context (never leave, kernel.md 3b).
        own = set(re.findall(r"R5900Context\s*\*?\s*(\w+)\s*=\s*\*\w+\s*;", body))
        for match in re.finditer(r"tmb::original\(", body):
            args, close = call_arguments(body, match.end() - 1)
            if len(args) < 3:
                continue
            target = args[2].strip()
            if target.startswith("&"):
                target_name = target[1:].strip()
            else:
                target_name = target
            if target_name in own:
                continue  # context of the override's own: never leaves
            after = re.sub(r"\s+", " ", body[close + 1:]).strip().lstrip("; ").strip()
            if not after or re.fullmatch(r"[}\s;)]*", after) or after.startswith("return;"):
                continue  # nothing runs after this call on its path
            if re.search(r"\bctx\s*->\s*leaving\b", body[close + 1:]):
                continue  # asks ctx->leaving after the call (or the flag is deferred)
            yield func, after[:90]


class LeavingOverrideTests(unittest.TestCase):
    def test_code_after_original_is_audited_or_checks_leaving(self):
        known = table_functions()
        self.assertIn("pktAddVu1ObjAsmOverride", known)
        missing, failures = [], []
        for path in sorted(RUNTIME.glob("*.cpp")):
            if path.name in RESTRICTED:
                continue
            text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
            for func, after in offences(text, path.name):
                if func not in known:
                    missing.append(func)
                    failures.append(f"{path.name}: {func}: {after}")
        self.assertFalse(failures, "live tmb::original with unaudited code after it (add to docs/LEAVING_OVERRIDES.md "
                                  "or check ctx->leaving):\n" + "\n".join(failures))

    def test_scanner_catches_alias_and_needs_real_ctx_leaving_check(self):
        alias = "void f(R5900Context *ctx) { R5900Context *alias = ctx; tmb::original(fn, rdram, alias, rt); note(); }"
        self.assertEqual([name for name, _ in offences(alias, "x.cpp")], ["f"])
        text_only = "void f(R5900Context *ctx) { tmb::original(fn, rdram, ctx, rt); log(\"leaving\"); note(); }"
        self.assertEqual([name for name, _ in offences(text_only, "x.cpp")], ["f"])
        checked = "void f(R5900Context *ctx) { tmb::original(fn, rdram, ctx, rt); if (ctx->leaving) return; note(); }"
        self.assertEqual(list(offences(checked, "x.cpp")), [])
        own = "void f(R5900Context *ctx) { R5900Context copy = *ctx; tmb::original(fn, rdram, &copy, rt); note(); }"
        self.assertEqual(list(offences(own, "x.cpp")), [])

    def test_the_documented_repairs_are_present(self):
        two_d = (RUNTIME / "tmb_2d.cpp").read_text(encoding="utf-8", errors="replace")
        for original in ("BuildHealthBar__3HudP6QwDataiiiiP7Vehicle_0x141af0", "BuildLaserStuff__3HudP6QwData_0x1425b8",
                         "BuildChargeUpBar__3HudP6QwData_0x140aa8", "Build4pSeparater__3HudP6QwDatai_0x13e838"):
            self.assertIn(f"tmb::originalWhole({original}", two_d)
        self.assertIn("tmb::original(BuildRadarStuff__3HudP6QwDatai_0x13eb40", two_d)
        self.assertIn("if (ctx->leaving)", two_d)
        rules = (RUNTIME / "tmb_rules.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("tmb::originalWhole(vehicleInitDynamics__7Vehicle_0x1a4238", rules)
        meshes = (RUNTIME / "tmb_meshes.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("tmb::originalWhole(pktAddVu1ObjAsm_0x1eaae8", meshes)
        widescreen = (RUNTIME / "tmb_widescreen.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("tmb::originalWhole(levelLoadCharBlurb__Fiif_0x19ded0", widescreen)
        self.assertIn("void endFrameFlags()", widescreen)
        self.assertIn("tmb::widescreen::endFrameFlags()", (RUNTIME / "tmb_overrides.cpp").read_text(encoding="utf-8", errors="replace"))


if __name__ == "__main__":
    unittest.main()
