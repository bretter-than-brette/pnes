#!/usr/bin/env python3
"""Builds the ABOUT page from the licence texts in this directory.

Writes demo/ui/about.uis, demo/ui/about_ds.uis and demo/src/modes/about_pages.hpp.
Run it after editing a .txt here or the SECTIONS below; uitk then exports the
scenes at CMake configure time as usual.

Text is wrapped and paginated with uitk's own word-wrap (wrapTextIntoRows), one
ctTextBox per run of rows, so the exported rows match what is planned here.

  --check    report pages and any characters charmap_generic can't draw; write nothing
  --partial  write anyway, giving targets with undrawable characters a placeholder page
"""
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEMO = HERE.parent
CHARMAP = DEMO / "src/graphics/charmaps.hpp"

LOREM = ("LOREM IPSUM DOLOR SIT AMET CONSECTETUR ADIPISCING ELIT SED DO EIUSMOD "
         "TEMPOR INCIDIDUNT UT LABORE ET DOLORE MAGNA ALIQUA UT ENIM AD MINIM "
         "VENIAM QUIS NOSTRUD EXERCITATION ULLAMCO LABORIS NISI UT ALIQUIP EX EA "
         "COMMODO CONSEQUAT")

# (heading or None, file, keep the file's line breaks), per target; TAIL follows on every one.
SECTIONS = {
    "NES":    [],
    "GBA":    [("LIBGBA", "libgba-statement.txt", False),
               ("MAXMOD", "maxmod.txt", False)],
    "DS":     [("MAXMOD", "maxmod.txt", False)],
    "3DS":    [],
    "Wii U":  [],
    "GCN":    [("LIBOGC", "libogc.txt", False),
               (None, "asndlib.txt", False)],
    "Wii":    [("LIBOGC", "libogc.txt", False),
               (None, "asndlib.txt", False),
               ("LIBFAT", "libdvm-copyright.txt", True),
               (None, "libdvm.txt", False)],
    "Switch": [("LIBNX", "libnx.txt", False)],
    "PSP":    [("PSPSDK", "pspsdk.txt", False),
               ("NEWLIB", "newlib.txt", False),
               ("PTHREAD-EMBEDDED", "pthread-embedded-vita.txt", False),
               (None, "lgpl-sources-psp.txt", False),
               (None, "lgpl-2.1-pthread-embedded.txt", False)],
    "PS2":    [("PS2SDK", "ps2sdk.txt", True),
               ("GSKIT", "gskit.txt", True),
               (None, "afl-2.0.txt", False),
               ("NEWLIB", "newlib.txt", False),
               ("PTHREAD-EMBEDDED", "pthread-embedded-vita.txt", False),
               (None, "lgpl-sources-ps2.txt", False),
               (None, "lgpl-2.1-pthread-embedded.txt", False)],
    "PC":     [("LIBUSB", "libusb-copyright.txt", True),
               ("ALSA-LIB", "alsa-lib-copyright.txt", True),
               (None, "lgpl-sources-pc.txt", False),
               (None, "lgpl-2.1.txt", False)],
}

# charmap_generic maps single chars and uitk writes UTF-8 literals, so a glyph
# outside ASCII is stood in for by an ASCII char no licence text uses.
STAND_INS = {"\u00a9": "~", "\u00d6": "^", "\u00a7": "$"}   # copyright sign, O with diaeresis, section sign

TAIL = [("ABOUT THIS SOFTWARE", "ai-disclosure.txt", False)]

ALL_TARGETS = ["NES", "GBA", "GCN", "DS", "Wii", "Wii U", "3DS", "Switch", "PSP", "PS2", "PC"]
DUAL = {"DS", "3DS"}   # drawn in the UI band of about_ds.uis

# Visible text area in tiles, from uitk's viewport/panel tables.
# PS2 is one row short: its bottom row falls in TV overscan.
AREA = {"NES": (32, 30), "GBA": (30, 20), "GCN": (40, 30), "Wii": (40, 30),
        "Wii U": (52, 30), "Switch": (52, 30), "PSP": (60, 30), "PS2": (40, 29), "PC": (32, 30),
        "DS": (32, 48 - 30), "3DS": (40, 60 - 30)}

MACRO = {"NES": "defined(TARGET_NES)", "GBA": "defined(TARGET_GBA)", "GCN": "defined(TARGET_GC)",
         "Wii": "defined(TARGET_WII)", "Wii U": "defined(TARGET_WIIU)", "DS": "defined(TARGET_NDS)",
         "3DS": "defined(TARGET_CTR)", "Switch": "defined(TARGET_NX)", "PSP": "defined(TARGET_PSP)",
         "PS2": "defined(TARGET_PS2)",
         "PC": "defined(TARGET_LINUX) || defined(TARGET_WINDOWS) || defined(TARGET_MACOS)"}


def charset():
    """Every character charmap_generic maps, read from its rules."""
    lit = r"'((?:\\.|[^'\\]))'"
    out = set()
    for lo, hi in re.findall(r"\{\s*" + lit + r"\s*(?:,\s*" + lit + r")?\s*,", CHARMAP.read_text()):
        lo = bytes(lo, "utf-8").decode("unicode_escape")
        hi = bytes(hi, "utf-8").decode("unicode_escape") if hi else lo
        out.update(chr(c) for c in range(ord(lo), ord(hi) + 1))
    out.discard("\0")
    return out


def wrap(text, w):
    """uitk's wrapTextIntoRows, plus a hard cut for words wider than the box."""
    rows, cur = [], ""
    for word in text.split(" "):
        if not word:
            continue
        while len(word) > w:                     # uitk would spill these past the box
            if cur:
                rows.append(cur)
                cur = ""
            cut = max(word.rfind(c, 0, w) for c in "/.-") + 1   # after a URL separator if possible
            cut = cut if cut > 0 else w
            rows.append(word[:cut])
            word = word[cut:]
        if not cur:
            cur = word
        elif len(cur) + 1 + len(word) <= w:
            cur += " " + word
        else:
            rows.append(cur)
            cur = word
    if cur:
        rows.append(cur)
    return rows


def uitk_wrap(text, w):
    """Exactly uitk's algorithm, to prove each box re-wraps to the planned rows."""
    rows, cur = [], ""
    for word in text.split(" "):
        if not cur:
            cur = word
        elif len(cur) + 1 + len(word) <= w:
            cur += " " + word
        else:
            rows.append(cur)
            cur = word
    rows.append(cur)
    return rows


ITEM_START = re.compile(r"(\d+\.|\(?[a-z0-9]\)|-)\s|copyright\s+(\(c\)|~|\d|by\b)", re.IGNORECASE)


def blocks_for(target, w):
    """[(rows, gap_before, keep_with_next)] for one target."""
    out = []
    for heading, name, keep_lines in SECTIONS[target] + TAIL:
        if heading:
            out.append((wrap(heading.upper(), w), True, True))
        raw = (HERE / name).read_text(encoding="utf-8").replace("\f", "\n\n")
        assert not any(c in raw for c in STAND_INS.values()), f"{name} uses a stand-in char"
        for c, s in STAND_INS.items():
            raw = raw.replace(c, s).replace(c.lower(), s)
        first = True
        for para in re.split(r"\n\s*\n", raw):
            if not para.strip():
                continue
            lines = [l.strip() for l in para.splitlines() if l.strip()]
            short = all(len(l) <= 45 for l in lines)   # titles, addresses, name lists
            if keep_lines or short:
                for i, l in enumerate(lines):
                    out.append((wrap(re.sub(r"\s+", " ", l).upper(), w),
                                i == 0 and not (heading and first), False))
            else:
                # A list item or copyright line starts its own row, with no gap.
                items = [[]]
                for l in lines:
                    if items[-1] and ITEM_START.match(l):
                        items.append([])
                    items[-1].append(l)
                for i, item in enumerate(items):
                    out.append((wrap(re.sub(r"\s+", " ", " ".join(item)).upper(), w),
                                i == 0 and not (heading and first), False))
            first = False
    return out


def paginate(blocks, h):
    """Pages of [(row, rows)]: blocks fill rows 1..h, split across pages if needed."""
    pages, cur, y = [], [], 1
    end = h + 1
    for i, (rows, gap, keep) in enumerate(blocks):
        if cur and gap:
            y += 1
        need = len(rows) + (min(2, len(blocks[i + 1][0])) + 1 if keep and i + 1 < len(blocks) else 0)
        if cur and (y + need > end) and (end - y < 3 or keep):   # else split it across pages
            pages.append(cur)
            cur, y = [], 1
        while rows:
            room = end - y
            if room <= 0:
                pages.append(cur)
                cur, y, room = [], 1, h
            take = rows[:room]
            cur.append((y, take))
            y += len(take)
            rows = rows[len(take):]
    if cur:
        pages.append(cur)
    return pages


def ident(target):
    return "about" + target.replace(" ", "")


def build(target, placeholder=False):
    """(nodes, [[node names per page]], text)"""
    tw, th = AREA[target]
    w, h = tw - 2, th - 2
    dual = target in DUAL
    # X comes from the live screen width, so runtime-sized targets (PC, GCN, Wii)
    # centre on the real screen rather than uitk's assumed one.
    screen = "PANEL1_TX" if dual else "VIEWPORT_TX"
    px = (lambda x: f"PANEL1_X + ( {x} )") if dual else (lambda x: x)
    py = (lambda y: f"30 + {y}") if dual else (lambda y: str(y))
    centred = f"( {screen} - {w} ) >> 1"
    hide = [t for t in ALL_TARGETS if t != target]

    def node(name, x, y, bw, bh, text, erase):
        assert uitk_wrap(text, bw) == wrap(text, bw), (name, text)
        # align 1 = centred (uitk's TextAlign::Center)
        return {"align": 1, "charmapOverride": "", "children": [], "hideRegions": [],
                "hideTargets": hide, "kind": "ctTextBox", "name": "[CT] " + name,
                "posXExpr": px(x), "posYExpr": py(y), "provideErasing": erase,
                "sizeHExpr": str(bh), "sizeWExpr": str(bw), "splitter": " ", "text": text}

    if placeholder:
        name = f"{ident(target)}_0_0"
        rows = wrap(LOREM, w)
        return [node(name, centred, 1, w, len(rows), " ".join(rows), False)], [[name]], ""

    pages = paginate(blocks_for(target, w), h)
    many = len(pages) > 1
    nodes, names, text = [], [], ""
    for p, page in enumerate(pages):
        names.append([])
        for i, (y, rows) in enumerate(page):
            name = f"{ident(target)}_{p}_{i}"
            nodes.append(node(name, centred, y, w, len(rows), " ".join(rows), many))
            names[-1].append(name)
            text += "".join(rows)
        if many:
            label = f"{p + 1}/{len(pages)}"
            name = f"{ident(target)}_{p}_n"
            nodes.append(node(name, f"{screen} - {len(label) + 1}", th - 1, len(label), 1, label, True))
            names[-1].append(name)
    return nodes, names, text


def dump(scene, path):
    """JSON in uitk's own layout (empty arrays as "[\\n<indent>]")."""
    out = []
    for line in json.dumps(scene, indent=4, ensure_ascii=False).split("\n"):
        s = line.rstrip()
        if s.endswith("[]") or s.endswith("[],"):
            ind = len(line) - len(line.lstrip())
            out.append(s.rstrip(",")[:-2] + "[")
            out.append(" " * ind + "]" + ("," if s.endswith(",") else ""))
        else:
            out.append(line)
    path.write_text("\n".join(out) + "\n", encoding="utf-8")


def scene(target, quadrant, nodes):
    return {"bss_prefix": "SYSMEM", "charmap": "generic", "data_prefix": "OPTIONS_DATA",
            "linker_prefix": "OPTIONS", "nodes": nodes, "quadrant": quadrant, "region": "NTSC",
            "showTileGrid": False, "target": target, "tileGridH": 1, "tileGridW": 1, "version": 1}


def header(pages):
    out = ["#pragma once",
           "",
           "// Generated by demo/licenses/generate_about.py -- do not edit by hand.",
           "// Which about.uis / about_ds.uis boxes make up each ABOUT page, per target.",
           "",
           "namespace about_pages {"]
    first = True
    for t in ALL_TARGETS:
        names = pages[t]
        out.append(f"#{'if' if first else 'elif'} {MACRO[t]}")
        first = False
        out.append(f"    inline constexpr u8 kPages = {len(names)};")
        for fn, call in (("Draw", "Draw"), ("Erase", "Erase")):
            if fn == "Erase" and len(names) == 1:
                out.append("    inline AI void Erase(const u8 page) { (void)page; }   // one page: never erased")
                continue
            out.append(f"    inline AI void {fn}(const u8 page) {{")
            out.append("        switch (page) {")
            for p, ns in enumerate(names):
                out.append(f"            case {p}:")
                out += [f"                gen::about::{n}::{call}();" for n in ns]
                out.append("                break;")
            out.append("            default: break;")
            out.append("        }")
            out.append("    }")
    out += ["#else   // PS3 borrows the Wii scene and have no page of their own yet",
            "    inline constexpr u8 kPages = 1;",
            "    inline AI void Draw(const u8 page)  { (void)page; }",
            "    inline AI void Erase(const u8 page) { (void)page; }",
            "#endif",
            "}",
            ""]
    return "\n".join(out)


def main():
    check = "--check" in sys.argv
    partial = "--partial" in sys.argv
    have = charset()
    built = {t: build(t) for t in ALL_TARGETS}
    missing = {}
    for t, (_, names, text) in built.items():
        miss = sorted({c for c in text if c not in have})
        if miss:
            missing[t] = miss
        print(f"{t:7} {len(names):4} page(s)" + (f"   missing: {' '.join(miss)}" if miss else ""))
    if missing:
        allm = sorted({c for m in missing.values() for c in m})
        print(f"\ncharmap_generic has no glyph for: {' '.join(allm)}", file=sys.stderr)
        if check:
            return 1
        if not partial:
            print("nothing written: draw those glyphs and add them to the charmap first", file=sys.stderr)
            return 1
        print("--partial: those targets get a placeholder page", file=sys.stderr)
        built.update({t: build(t, placeholder=True) for t in missing})
    elif check:
        return 0

    dump(scene("NES", 3, [n for t in ALL_TARGETS if t not in DUAL for n in built[t][0]]),
         DEMO / "ui/about.uis")
    dump(scene("DS", 0, [n for t in ALL_TARGETS if t in DUAL for n in built[t][0]]),
         DEMO / "ui/about_ds.uis")
    (DEMO / "src/modes/about_pages.hpp").write_text(header({t: built[t][1] for t in ALL_TARGETS}))
    print("\nwrote demo/ui/about.uis, demo/ui/about_ds.uis, demo/src/modes/about_pages.hpp")
    return 0


if __name__ == "__main__":
    sys.exit(main())
