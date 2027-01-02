"""REVIEW_10 part 6 small fixes (docs/SECURITY_REVIEW.md S1-S7): disc entry names, texture pack record size, PNG
limits, map JSON limits, the account name in the log, TMB_SERVER in the environment and the DLL search path."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tmb_build  # noqa: E402


def compiler():
    cxx = os.environ.get("CXX") or shutil.which("g++")
    if cxx:
        return cxx
    for candidate in (ROOT.parent / "kit" / "ucrt64" / "bin" / "g++.exe",
                      ROOT.parent / "kit" / "mingw64" / "bin" / "g++.exe"):
        if candidate.exists():
            return str(candidate)
    return None


class DiscNameTests(unittest.TestCase):
    """S1: a crafted disc entry name cannot leave the build folder."""

    @classmethod
    def setUpClass(cls):
        tmb_build.load_engine()
        cls.ps2_disc = tmb_build.ps2_disc

    def test_clean_name_and_safe_path(self):
        d = self.ps2_disc
        for good in ("ok.TEX", "SCUS_971.01", "DIR.TEX", "a b.TEX"):
            self.assertTrue(d.clean_name(good), good)
            self.assertTrue(d.safe_path(good), good)
        self.assertTrue(d.safe_path("SUB/DIR/ok.TEX"))
        for bad in ("", ".", "..", "../evil.TEX", "..\\evil.TEX", "C:\\evil.TEX", "/evil.TEX", "a/b.TEX", "a\x01b", "a\x7fb"):
            self.assertFalse(d.clean_name(bad), repr(bad))
        for bad in ("", "../evil.TEX", "..\\evil.TEX", "/evil.TEX", "a//b.TEX", "DIR/../evil.TEX", "C:/evil.TEX"):
            self.assertFalse(d.safe_path(bad), repr(bad))

    def test_build_wanted_refuses_bad_names(self):
        wanted = tmb_build.Build.wanted
        elf = tmb_build.ELF_NAME
        self.assertTrue(wanted(elf))
        self.assertTrue(wanted("DATA/FILE.TEX"))
        for bad in ("../" + elf, "..\\" + elf, "C:\\" + elf, "/" + elf, "DIR/../../" + elf,
                    "DIR/./" + elf, "DIR//" + elf, elf + "\x01"):
            self.assertFalse(wanted(bad), repr(bad))


PNG_HARNESS = r'''
#include "bozo/render/texture_pack.h"
#include "bozo/render/png_read.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
using namespace bozo::render;
using namespace bozo::render::packs;

static void put32(std::vector<uint8_t> &b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
static void put32be(std::vector<uint8_t> &b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i))); }

int main()
{
    // S2: a pack with one 8x8 CT32 record whose header says 1 texel byte is rejected.
    {
        std::vector<uint8_t> pack;
        pack.insert(pack.end(), {'P','S','2','X','T','E','X','1'});
        put32(pack, 1);
        const char *name = "TEX.TEX";
        pack.push_back(uint8_t(std::strlen(name))); pack.push_back(0);
        pack.insert(pack.end(), name, name + std::strlen(name));
        put32(pack, 1);
        put32(pack, PSMCT32); put32(pack, 8); put32(pack, 8); put32(pack, 1); pack.push_back(0);
        const std::string path = "short.pak";
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char *>(pack.data()), std::streamsize(pack.size())); }
        TexturePack p;
        if (p.load(path) || p.loaded() || p.recordCount() != 0) { std::printf("S2: short record accepted\n"); return 1; }
    }
    // S2: a good 8x8 CT32 record loads; a short record decodes as zeros, no crash.
    {
        std::vector<uint8_t> pack;
        pack.insert(pack.end(), {'P','S','2','X','T','E','X','1'});
        put32(pack, 1);
        const char *name = "TEX.TEX";
        pack.push_back(uint8_t(std::strlen(name))); pack.push_back(0);
        pack.insert(pack.end(), name, name + std::strlen(name));
        put32(pack, 1);
        put32(pack, PSMCT32); put32(pack, 8); put32(pack, 8); put32(pack, 256);
        for (int i = 0; i < 256; ++i) pack.push_back(uint8_t(i));
        const std::string path = "good.pak";
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char *>(pack.data()), std::streamsize(pack.size())); }
        TexturePack p;
        if (!p.load(path) || !p.loaded() || p.recordCount() != 1) { std::printf("S2: good record rejected\n"); return 2; }
        const std::vector<TextureRecord> *list = p.file("TEX.TEX");
        if (!list || list->size() != 1) { std::printf("S2: file missing\n"); return 3; }
        static const uint8_t four[4] = {1, 2, 3, 4};
        TextureRecord r;
        r.psm = PSMCT32; r.width = 8; r.height = 8; r.texels = TexelBytes::view(four, 4);
        Texture out;
        uint32_t palette[256] = {};
        decodeRecord(out, 8, 8, PSMCT32, r, palette, 0x80);
        if (out.rgba.size() != 64 || out.rgba[0] != 0x04030201u || out.rgba[1] != 0) { std::printf("S2: short decode\n"); return 4; }
    }
    // S3: a tiny PNG whose IHDR says 16384x16384 is refused at once, and a valid 1x1 RGBA PNG still decodes.
    {
        std::vector<uint8_t> png = {0x89,'P','N','G','\r','\n',0x1a,'\n'};
        put32be(png, 13); png.insert(png.end(), {'I','H','D','R'});
        put32be(png, 16384); put32be(png, 16384);
        png.insert(png.end(), {8, 6, 0, 0, 0});
        put32be(png, 0);
        put32be(png, 0); png.insert(png.end(), {'I','E','N','D'}); put32be(png, 0);
        uint32_t w = 0, h = 0; std::vector<uint32_t> rgba; std::string error;
        if (decodePng(png.data(), png.size(), w, h, rgba, &error)) { std::printf("S3: huge image accepted\n"); return 5; }
        if (error.find("size") == std::string::npos) { std::printf("S3: wrong error %s\n", error.c_str()); return 6; }

        std::vector<uint8_t> good = {0x89,'P','N','G','\r','\n',0x1a,'\n'};
        put32be(good, 13); good.insert(good.end(), {'I','H','D','R'});
        put32be(good, 1); put32be(good, 1);
        good.insert(good.end(), {8, 6, 0, 0, 0});
        put32be(good, 0);
        const uint8_t zlib[] = {0x78,0x01,0x01,0x05,0x00,0xFA,0xFF,0x00,0xFF,0x00,0x00,0xFF,0x05,0x00,0x01,0xFF};
        put32be(good, sizeof(zlib)); good.insert(good.end(), {'I','D','A','T'});
        good.insert(good.end(), zlib, zlib + sizeof(zlib));
        put32be(good, 0);
        put32be(good, 0); good.insert(good.end(), {'I','E','N','D'}); put32be(good, 0);
        w = h = 0; rgba.clear(); error.clear();
        if (!decodePng(good.data(), good.size(), w, h, rgba, &error) || w != 1 || h != 1 || rgba.size() != 1 ||
            rgba[0] != 0xFF0000FFu) { std::printf("S3: good PNG failed: %s\n", error.c_str()); return 7; }
    }
    std::printf("pack and png checks passed\n");
    return 0;
}
'''

MAP_HARNESS = r'''
#include "tmb_map_json.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
using tmb::maps::json::Json;
using tmb::maps::json::Parser;

static bool parseText(const std::string &text, Json &out)
{
    Parser p(text);
    return p.parse(out);
}

int main()
{
    Json out;
    if (!parseText("{\"a\":[1,2,{\"b\":true}],\"s\":\"x\"}", out) || out.get("a") == nullptr) { std::printf("S4: good JSON refused\n"); return 1; }
    std::string deep(100, '['); deep += std::string(100, ']');
    if (parseText(deep, out)) { std::printf("S4: deep nesting accepted\n"); return 2; }
    std::string many = "[";
    for (int i = 0; i < 100001; ++i) many += "0,";
    many += "0]";
    if (parseText(many, out)) { std::printf("S4: too many values accepted\n"); return 3; }
    if (parseText("1e999", out)) { std::printf("S4: infinite number accepted\n"); return 4; }
    { std::ofstream f("big.json", std::ios::binary); f << "[" << std::string(4u << 20, ' ') << "0]"; }
    if (readJson("big.json", out)) { std::printf("S4: >4 MB file accepted\n"); return 5; }
    { std::ofstream f("ok.json", std::ios::binary); f << "{\"v\":[1,2,3]}"; }
    if (!readJson("ok.json", out) || out.get("v") == nullptr) { std::printf("S4: good file refused\n"); return 6; }
    std::printf("map json checks passed\n");
    return 0;
}
'''


class EngineLimitTests(unittest.TestCase):
    """S2, S3, S4: the parsers behind the pack and map files refuse crafted files without a crash."""

    def compile_and_run(self, sources, harness, includes, inputs=None):
        cxx = compiler()
        if not cxx:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            src = folder / "harness.cpp"
            src.write_text(harness, encoding="utf-8")
            exe = folder / "harness.exe"
            cmd = [cxx, "-std=c++20", "-O0", "-w"]
            for inc in includes:
                cmd += ["-I", str(inc)]
            cmd += [str(src)] + [str(s) for s in sources] + ["-o", str(exe)]
            env = dict(os.environ)
            env["PATH"] = str(Path(cxx).parent) + os.pathsep + env.get("PATH", "")
            built = subprocess.run(cmd, capture_output=True, text=True, env=env)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            ran = subprocess.run([str(exe)], cwd=folder, capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
            return ran.stdout

    def test_texture_pack_and_png_limits(self):
        tmb_build.load_engine()
        engine = Path(tmb_build.ENGINE)
        if not (engine / "runtime" / "render" / "texture_pack.cpp").is_file():
            self.skipTest("BozoEngine tree not beside the repository")
        out = self.compile_and_run(
            [engine / "runtime" / "render" / "texture_pack.cpp", engine / "runtime" / "render" / "mapped_file.cpp",
             engine / "runtime" / "render" / "png_read.cpp"],
            PNG_HARNESS, [engine / "runtime" / "include"])
        self.assertIn("pack and png checks passed", out)

    def test_map_json_limits(self):
        out = self.compile_and_run([], MAP_HARNESS, [ROOT / "runtime"])
        self.assertIn("map json checks passed", out)


class LogAndStartTests(unittest.TestCase):
    """S5, S6, S7: the account name stays out of the log, TMB_SERVER leaves the environment, and only system DLLs load."""

    def setUp(self):
        self.window = (ROOT / "bozo" / "tmb_window.cpp").read_text(encoding="utf-8", errors="replace")
        self.main = self.window[self.window.index("int main("):]

    def test_s5_memory_card_path_is_redacted(self):
        at = self.window.index("tmb: memory cards in")
        before = self.window[max(0, at - 400):at]
        self.assertIn("displayPath(opt.cardDir)", before)
        self.assertNotIn("opt.cardDir.c_str()", before)

    def test_s6_tmb_server_removed_after_reading(self):
        read = self.main.index('std::getenv("TMB_SERVER")')
        used = self.main.index("netSettings.server = server")
        removed = self.main.index('SetEnvironmentVariableW(L"TMB_SERVER", nullptr)')
        self.assertLess(read, used)
        self.assertLess(used, removed)
        self.assertIn('unsetenv("TMB_SERVER")', self.main)
        self.assertIn('_putenv_s("TMB_SERVER", "")', self.main)

    def test_s7_dll_search_path_hardened(self):
        self.assertIn("SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)", self.window)
        first = self.main.index("SetDefaultDllDirectories")
        self.assertLess(first, self.main.index('std::getenv("TMB_PASS")'))
        plat_h = (ROOT / "launcher" / "src" / "platform.h").read_text(encoding="utf-8", errors="replace")
        self.assertIn("void hardenDllSearch();", plat_h)
        plat_win = (ROOT / "launcher" / "src" / "platform_win.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)", plat_win)
        plat_linux = (ROOT / "launcher" / "src" / "platform_linux.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("void hardenDllSearch()", plat_linux)
        launcher = (ROOT / "launcher" / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")
        main = launcher[launcher.index("int main("):]
        self.assertIn("plat::hardenDllSearch();", main)
        self.assertLess(main.index("plat::hardenDllSearch();"), main.index("plat::arguments();"))


if __name__ == "__main__":
    unittest.main()
