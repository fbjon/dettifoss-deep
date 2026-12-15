#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The words for web/fm1-sound.html, from the firmware's comments, so the page says what each setting does without
reading the firmware: the parameters' (the enums in firmware/src/dsp/drone.h) and the Bowed table's (bowed_tab.h).

  tools/sound_doc.py           write them into the page (between its SOUND_DOC marks)
  tools/sound_doc.py --check   fail if the page's are not the firmware's"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TAB = ROOT / "firmware/src/dsp/bowed_tab.h"
DRONE = ROOT / "firmware/src/dsp/drone.h"
PAGE = ROOT / "web/fm1-sound.html"
BEGIN, END = "/* SOUND_DOC: tools/sound_doc.py writes these */\n", "/* SOUND_DOC end */\n"


def doc():
    """[[name, its own words, the words over its group or ""], ...] in the table's order"""
    rows, seen, group, depth, lines = [], set(), "", 0, TAB.read_text().split("\n")
    i = 0
    while i < len(lines):
        ln = lines[i].strip()
        i += 1
        if ln.startswith("#if"):
            depth += 1
            continue
        if ln.startswith("#endif"):
            depth -= 1
            continue
        if ln.startswith("#"):
            continue
        if ln.startswith("/*"):
            text = ln
            while "*/" not in text and i < len(lines):
                text += " " + lines[i].strip()
                i += 1
            if depth == 0 and rows:   # (the file's own heading is before the first entry; the comments under #if are
                group = text           #  about one build's numbers)
            continue
        m = re.match(r"BWA?\((\w+)", ln)
        if not m or m.group(1) in seen:
            continue
        seen.add(m.group(1))
        own = ln[ln.index("/*"):] if "/*" in ln else ""
        while own and "*/" not in own and i < len(lines):
            own += " " + lines[i].strip()
            i += 1
        rows.append([m.group(1), clean(own), clean(group)])
        group = "" if own else group
    return rows


def enum(text, first):
    """[[NAME, its words, the words over its group], ...] of the enum whose first entry is first"""
    body = text[text.index("enum {\n    " + first):]
    body = body[:body.index("\n};")]
    rows, group, lines, i = [], "", body.split("\n")[1:], 0
    while i < len(lines):
        ln = lines[i].strip()
        i += 1
        if ln.startswith("/*"):
            while "*/" not in ln and i < len(lines):
                ln += " " + lines[i].strip()
                i += 1
            group = clean(ln)
            continue
        code = ln.split("/*")[0]
        own = ln[len(code):]
        while own and "*/" not in own and i < len(lines):
            own += " " + lines[i].strip()
            i += 1
        for name in re.findall(r"\b([A-Z][A-Z0-9_]*)\s*(?:=[^,]*)?,", code + ","):
            if name not in ("DR_NPARAMS", "GP_N", "DR_NGROUPS", "GP_NCOLOR_") and not name.startswith("DR_"):
                rows.append([name, clean(own), group])
    return [r for r in rows if r[0] != "GP_N"]


def params():
    """every parameter's [NAME, words, group] by its number (drone.h: each drone's GP_ copy, then the P_)"""
    text = DRONE.read_text()
    gp = enum(text, "GP_PITCH")
    out = [[f"{d} {n[3:]}", w, f"Drone {d}"] for d in ("I", "II") for n, w, _ in gp]
    return out + [[n[2:], w, g] for n, w, g in enum(text, "P_XMOD")]


def clean(t):
    t = re.sub(r"^\s*/?\*+|\*+/?\s*$", "", t.strip())
    return re.sub(r"\s*\*\s+", " ", re.sub(r"\s+", " ", t)).strip()


def block():
    js = lambda x: json.dumps(x, ensure_ascii=False, indent=0).replace("\n", "")
    return BEGIN + "const DOC = " + js(doc()) + ";\nconst PDOC = " + js(params()) + ";\n" + END


def main():
    page = PAGE.read_text()
    a, b = page.index(BEGIN), page.index(END) + len(END)
    new = page[:a] + block() + page[b:]
    if "--check" in sys.argv[1:]:
        if new != page:
            sys.exit("web/fm1-sound.html: its words are not the firmware's (run tools/sound_doc.py)")
        return
    PAGE.write_text(new)


if __name__ == "__main__":
    main()
