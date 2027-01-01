"""A0: every address registered in runtime/ that is a TMB_ROUTINE in decomp/src has a
TMB_PORT_ORIGINAL or TMB_REPLACED marker (REVIEW_3.md part A0)."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DECOMP = ROOT / "decomp" / "src"
RUNTIME = ROOT / "runtime"

# The 39 addresses REVIEW_3.md names for A0.
A0_ADDRESSES = {
    0x108BB0, 0x109430, 0x112358, 0x12B418, 0x12F258, 0x133ED8, 0x142D98, 0x149718,
    0x14BA40, 0x14BEA0, 0x14DAE0, 0x155318, 0x155C10, 0x1565D8, 0x156810, 0x15EA48,
    0x15EEB0, 0x1867C0, 0x195408, 0x199B30, 0x1A4238, 0x1A83A8, 0x1A90B8, 0x1AD208,
    0x1AE2F0, 0x1AEE40, 0x1AF4C0, 0x1B0560, 0x1B3E28, 0x1B5678, 0x1B6388, 0x1B65E0,
    0x1B6BF0, 0x1B72F0, 0x1B9B68, 0x1C4E70, 0x1CEC90, 0x1DBBF0, 0x1DC248,
}


def marker_addresses(pattern, text):
    return {int(value, 16) for value in re.findall(pattern, text, re.IGNORECASE)}


class PortOriginalTests(unittest.TestCase):
    def test_every_registered_routine_is_marked(self):
        decomp_text = "".join(path.read_text(encoding="utf-8", errors="replace")
                              for path in sorted(DECOMP.glob("*.cpp")))
        routines = marker_addresses(r"TMB_ROUTINE\(\s*0x([0-9A-Fa-f]+)", decomp_text)
        self.assertTrue(routines, "no TMB_ROUTINE markers found")
        marked = marker_addresses(r"TMB_PORT_ORIGINAL\(\s*0x([0-9A-Fa-f]+)", decomp_text)
        marked |= marker_addresses(r"TMB_REPLACED\(\s*0x([0-9A-Fa-f]+)", decomp_text)
        for address in A0_ADDRESSES:
            self.assertIn(address, marked, f"0x{address:x} is not marked")

        constants = {}
        runtime_texts = {}
        for path in sorted(RUNTIME.glob("*")):
            if path.suffix not in (".cpp", ".h", ".hpp"):
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            runtime_texts[path] = text
            for name, value in re.findall(r"\b([A-Za-z_]\w*)\s*=\s*0x([0-9A-Fa-f]+)[uUlL]*", text):
                constants.setdefault(name, set()).add(int(value, 16))

        registered = set()
        unresolved = []
        for path, text in runtime_texts.items():
            if path.suffix not in (".cpp",):
                continue
            for arg in re.findall(r"registerFunction\(\s*([^,]+?)\s*,", text):
                arg = arg.strip()
                literal = re.fullmatch(r"0x([0-9A-Fa-f]+)[uUlL]*", arg)
                if literal:
                    registered.add(int(literal.group(1), 16))
                    continue
                if arg == "address":
                    # The Logitech wheel stubs loop over kLgStubs.
                    match = re.search(r"kLgStubs\s*\[\s*\]\s*=\s*\{(.*?)\};", text, re.S)
                    if match:
                        for value in re.findall(r"0x([0-9A-Fa-f]+)", match.group(1)):
                            registered.add(int(value, 16))
                    else:
                        unresolved.append((path.name, arg))
                    continue
                values = constants.get(arg)
                if values and len(values) == 1:
                    registered.add(next(iter(values)))
                else:
                    unresolved.append((path.name, arg))
        self.assertFalse(unresolved, f"unresolved registerFunction arguments: {unresolved[:10]}")

        missing = sorted(address for address in registered if address in routines and address not in marked)
        self.assertFalse(missing, "registered TMB_ROUTINE addresses without TMB_PORT_ORIGINAL/TMB_REPLACED: "
                                  + ", ".join(f"0x{x:x}" for x in missing))


if __name__ == "__main__":
    unittest.main()
