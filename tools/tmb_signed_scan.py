#!/usr/bin/env python3
"""Compare unsigned 64-bit comparisons in decomp/src with the recompiled program's signed/unsigned branches.

arg64(), reg64() and .full() are uint64_t in the decompilation, so a plain <, >, <= or >= with them must be
sltu/sltiu in SCUS_971.01; static_cast<int64_t>(...) around them must be slt/slti (or bgtz/blez/bltz/bgez).
The lifted generated code (bozo-recomp output) keeps the signedness: BZ_SD is the signed view, BZ_D unsigned.
This script lists every decomp comparison that touches those unsigned readers and checks it against the
matching lifted comparison. The default generated tree is builds/ours/build/tmb_gen (override with --gen).
"""
import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN_DEFAULT = 'D:/TMB Merge/builds/ours/build/tmb_gen'

ROUTINE = re.compile(r'^TMB_ROUTINE\(0x([0-9a-f]+), "([^"]+)"')
COMP = re.compile(r'\s(<=|>=|<|>)\s')
INT = re.compile(r'^(0x[0-9a-fA-F]+|\d+)(?:ull|ll|ul|u|L)?$')
TRACKED = re.compile(r'(?:call\.(?:arg64|reg64)\s*\(|\.full\s*\(\s*\)|\bwide\s*\()')


def strip_comment(line):
    return line.split('//', 1)[0]


def left_operand(text, pos):
    i = pos - 1
    depth = 0
    while i >= 0:
        c = text[i]
        if c == ')':
            depth += 1
        elif c == '(':
            if depth == 0:
                break
            depth -= 1
        elif depth == 0 and (c.isspace() or c in ',;{}?:=!&|'):
            break
        i -= 1
    return text[i + 1:pos].strip()


def right_operand(text, pos):
    i = pos
    depth = 0
    while i < len(text):
        c = text[i]
        if c == '(':
            depth += 1
        elif c == ')':
            if depth == 0:
                break
            depth -= 1
        elif depth == 0 and (c.isspace() or c in ',;{}?:&|'):
            break
        i += 1
    return text[pos:i].strip()


def decomp_routines(paths):
    for path in paths:
        lines = open(path, encoding='utf-8').read().split('\n')
        i = 0
        while i < len(lines):
            m = ROUTINE.match(lines[i])
            if not m:
                i += 1
                continue
            start = i
            j = i + 1
            depth = 0
            seen = False
            while j < len(lines):
                depth += lines[j].count('{') - lines[j].count('}')
                if '{' in lines[j]:
                    seen = True
                if seen and depth <= 0:
                    j += 1
                    break
                j += 1
            yield path, int(m.group(1), 16), m.group(2), lines[start:j]
            i = j


def gen_routines(gen_dir):
    out = {}
    pat = re.compile(r'^// (\S+) \[0x([0-9a-f]+), 0x([0-9a-f]+)\)')
    for path in sorted(glob.glob(os.path.join(gen_dir, 'tmb_*.cpp'))):
        lines = open(path, encoding='utf-8').read().split('\n')
        i = 0
        while i < len(lines):
            m = pat.match(lines[i])
            if not m:
                i += 1
                continue
            j = i + 1
            depth = 0
            seen = False
            while j < len(lines):
                depth += lines[j].count('{') - lines[j].count('}')
                if '{' in lines[j]:
                    seen = True
                if seen and depth <= 0:
                    j += 1
                    break
                j += 1
            out[(int(m.group(2), 16), m.group(1))] = lines[i:j]
            i = j
    return out


def norm_const(s):
    s = s.strip()
    if re.fullmatch(r'BZ_\w+\(0(?:ull)?\)', s):
        return 0
    m = INT.match(s)
    if not m:
        return None
    try:
        return int(m.group(1), 0)
    except ValueError:
        return None


def safe_const(expr):
    """Evaluate a generated-code constant expression (BZ_D(n) values are substituted beforehand)."""
    expr = expr.strip()
    if re.fullmatch(r'(?:0x[0-9a-fA-F]+|\d+)(?:ull|ul|ll|u|L)?', expr):
        return int(re.sub(r'(?:ull|ul|ll|u|L)$', '', expr), 0) & 0xffffffffffffffff
    expr = re.sub(r'\b(0x[0-9a-fA-F]+|\d+)(?:ull|ul|ll|u|L)\b', r'\1', expr)
    while True:
        m = re.fullmatch(r'bozo::sx32\((.*)\)', expr) or re.fullmatch(r'static_cast<[^>]+>\((.*)\)', expr)
        if not m:
            break
        expr = m.group(1).strip()
    expr = re.sub(r'\b(0x[0-9a-fA-F]+|\d+)(?:ull|ul|ll|u|L)\b', r'\1', expr)
    if re.fullmatch(r'[0-9a-fA-FxX\s()<>|&+\-*~]+', expr):
        try:
            value = eval(expr, {'__builtins__': {}}, {})
            if isinstance(value, int):
                return value & 0xffffffffffffffff
        except Exception:
            return None
    return None


def gen_operand_const(lines, lineno, operand, depth=0):
    if depth > 12:
        return None
    c = norm_const(operand)
    if c is not None:
        return c
    m = re.fullmatch(r'BZ_\w+\((\d+)\)', operand.strip())
    if not m:
        return None
    reg = m.group(1)
    # The latest assignment to this register before the comparison (a lightweight value trace
    # across the lifted function's straight-line text).
    for i in range(lineno - 2, -1, -1):
        text = strip_comment(lines[i]).strip()
        am = re.search(r'BZ_\w+\(' + reg + r'\)\s*=(?!=)\s*([^;}]*)', text)
        if not am:
            continue
        rhs = am.group(1).strip().rstrip(';')
        def sub(mm):
            v = gen_operand_const(lines, i + 1, 'BZ_D(' + mm.group(1) + ')', depth + 1)
            return str(v) if v is not None else mm.group(0)
        rhs2 = re.sub(r'BZ_\w+\((\d+)\)', sub, rhs)
        value = safe_const(rhs2)
        if value is not None:
            return value
        if re.search(r'\b(?:load|call_indirect|checkpoint)\b', rhs):
            return None
        return None
    return None


def expr_signed(text, signed_locals):
    s = text.strip()
    if s.startswith('static_cast<uint'):
        return False
    if any(x in s for x in ('static_cast<int64_t>', 'static_cast<int32_t>', 'static_cast<int16_t>', 'static_cast<int8_t>')):
        return True
    for name in signed_locals:
        if re.search(r'(?<![\w>])' + re.escape(name) + r'\b', s):
            return True
    return False


def decomp_comparisons(lines):
    signed_locals = set()
    for l in lines:
        s = strip_comment(l).strip()
        m = re.match(r'(?:const\s+)?(int64_t|int32_t|int16_t|int|long)\s+(\w+)\s*=', s)
        if m:
            signed_locals.add(m.group(2))
    out = []
    for no, line in enumerate(lines, 1):
        text = strip_comment(line)
        if not TRACKED.search(text):
            continue
        for m in COMP.finditer(text):
            op = m.group(1)
            left = left_operand(text, m.start())
            right = right_operand(text, m.end())
            if not (TRACKED.search(left) or TRACKED.search(right)):
                continue
            signed = expr_signed(left, signed_locals) or expr_signed(right, signed_locals)
            # Other tracked operands (arg64/reg64/full/wide) are unsigned; a plain castless compare is unsigned.
            out.append((no, op, left, right, signed, line.strip()))
    return out


def gen_comparisons(lines):
    out = []
    for no, line in enumerate(lines, 1):
        text = strip_comment(line)
        if 'BZ_SD' not in text and 'BZ_D' not in text:
            continue
        for m in COMP.finditer(text):
            op = m.group(1)
            left = left_operand(text, m.start())
            right = right_operand(text, m.end())
            signed = 'BZ_SD' in left or 'BZ_SD' in right
            unsigned = 'BZ_D' in left or 'BZ_D' in right
            if not signed and not unsigned:
                continue
            out.append((no, op, left, right, signed, line.strip()))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default=GEN_DEFAULT)
    ap.add_argument('files', nargs='*')
    args = ap.parse_args()
    files = args.files or sorted(glob.glob(os.path.join(ROOT, 'decomp', 'src', '**', '*.cpp'), recursive=True))
    gen = gen_routines(args.gen)
    total = 0
    problem_count = 0
    for path, addr, name, lines in decomp_routines(files):
        dcomps = decomp_comparisons(lines)
        if not dcomps:
            continue
        total += len(dcomps)
        glines = gen.get((addr, name))
        gcomps = gen_comparisons(glines) if glines else []
        problems = []
        for no, op, left, right, signed, raw in dcomps:
            # Find lifted comparisons that carry the same constant (when one side is a constant). The
            # compiler may invert a branch comparison, so accept the complementary operator too.
            lc, rc = norm_const(left), norm_const(right)
            const = lc if lc is not None else rc
            cands = []
            for gno, gop, gl, gr, gsigned, graw in gcomps:
                gc_l = gen_operand_const(glines, gno, gl, 0)
                gc_r = gen_operand_const(glines, gno, gr, 0)
                if const is not None:
                    if const not in (gc_l, gc_r):
                        continue
                cands.append((gno, gop, gl, gr, gsigned, graw))
            if const is None and not glines:
                problems.append((no, raw, signed, []))
                continue
            if not cands:
                # No lifted comparison with this constant in the routine: probably an equality/other
                # expression matched, or a comparison the lifter removed. Keep it visible.
                problems.append((no, raw, signed, []))
            elif all(gsigned != signed for *_, gsigned, _ in cands):
                problems.append((no, raw, signed, cands))
        if problems:
            problem_count += len(problems)
            print(f'\n{os.path.relpath(path, ROOT)}: 0x{addr:x} {name}  ({len(dcomps)} tracked comparisons)')
            for no, raw, signed, cands in problems:
                print(f'  line {no}: decomp {"signed" if signed else "unsigned"}: {raw}')
                if not cands:
                    print('      no lifted comparison with this constant/operator')
                for gno, gop, gl, gr, gsigned, graw in cands[:4]:
                    print(f'      lifted line {gno}: {"signed" if gsigned else "unsigned"}: {graw.strip()}')
    print(f'\n{total} tracked comparisons; {problem_count} mismatches or unmapped comparisons')


if __name__ == '__main__':
    main()
