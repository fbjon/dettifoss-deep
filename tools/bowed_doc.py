#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The Bowed table's words for web/bowed-table.html, from the comments in firmware/src/dsp/bowed_tab.h, so the page
says what each value does without reading the firmware.

  tools/bowed_doc.py           write them into the page (between its BOWED_DOC marks)
  tools/bowed_doc.py --check   fail if the page's are not the header's"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TAB = ROOT / "firmware/src/dsp/bowed_tab.h"
PAGE = ROOT / "web/bowed-table.html"
BEGIN, END = "/* BOWED_DOC: tools/bowed_doc.py writes these */\n", "/* BOWED_DOC end */\n"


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


def clean(t):
    t = re.sub(r"^\s*/?\*+|\*+/?\s*$", "", t.strip())
    return re.sub(r"\s*\*\s+", " ", re.sub(r"\s+", " ", t)).strip()


def block():
    return BEGIN + "const DOC = " + json.dumps(doc(), ensure_ascii=False, indent=0).replace("\n", "") + ";\n" + END


def main():
    page = PAGE.read_text()
    a, b = page.index(BEGIN), page.index(END) + len(END)
    new = page[:a] + block() + page[b:]
    if "--check" in sys.argv[1:]:
        if new != page:
            sys.exit("web/bowed-table.html: the Bowed table's words are not bowed_tab.h's (run tools/bowed_doc.py)")
        return
    PAGE.write_text(new)


if __name__ == "__main__":
    main()
