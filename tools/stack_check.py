#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The first core's stacks can't overrun: the deepest chain of calls, worked out from the compiler's own assembly.

    tools/stack_check.py UNIT.s ...       prints each stack's deepest chain (the build runs check() itself)

The firmware has no recursion, so the most a stack can hold is the deepest chain of calls, each function's frame at the
call plus the callee's. Each function's frame comes from its assembly (clang -S with the build's flags: the pushes and
the moves of sp along every path through it); the disassembly won't do, it misreads the FPU's instructions. A call
through a pointer can reach only a function whose address is taken somewhere, and CALLS_BY_POINTER says which of those
each such caller reaches: a caller missing from it, a target whose address isn't taken, an address taken that no entry
names, recursion, or a function the assembly doesn't have each fail the check, so the table can't fall behind the code.

The program's stack: fm1_cstart's chain. The interrupts' stack: the audio's and the timer's on top of each other (the
timer comes in during a render). On top of either, a fault's frame and its handler.
"""
import re
import os
import sys

# the callers that call through a pointer, and what each can reach
PROF = os.environ.get("OM_PROF", "0") not in ("", "0")   # (a profiling build: the profiler's clock, fm1_cstart inlined)
FAR = ["chord_run", "dr_partner_semi", "dly_ms_now", "rv_block", "rv_clear", "rv_coefs",
       "c2_pad_hand", "c2_pad_wait"] + ["prof_tick"] * PROF   # drone.c's DR_FAR functions and the pad path's hooks
CALLS_BY_POINTER = {
    "st_read": ["fl_read_ram"], "st_erase": ["fl_erase4k_ram"], "ota_erase": ["fl_erase4k_ram"],
    "fl_write": ["fl_prog_ram"], "fm1_cstart": ["fl_jedec_ram"],                # the flash's RAM code (FL_FAR)
    "fm1_main": ["fl_jedec_ram"],               # (fm1_cstart's when the compiler inlines it there)
    "dr_render": FAR + ["render_group", "fx_run"], "render_group": FAR, "fx_run": FAR,
    "c2_work": ["c2_pad_job"],                  # the second core's job, done by the first when the second is off
    "fm1_cpu1_main": ["c2_work"],               # (the second core's own loop, on its own stack: not a root here)
}
if PROF:
    CALLS_BY_POINTER.update({"pv_run": ["prof_tick"], "dr_pad_run": ["prof_tick"],
                             "fm1_main": ["fl_jedec_ram"]})
ISR_FRAME = 28                                  # hal/fm1_isr.S: {psr, rets, reti} and {r3-r0}
FAULT_FRAME = 100                               # hal/fm1_vec.S fm1_fatal_common: nine registers and {r15-r0}
PROGRAM = ["fm1_cstart"]
INTERRUPTS = ["fm1_alnk0_irq", "fm1_timer5_irq"]
FAULT = "fm1_fault_c"


def nreg(lst):
    n = 0
    for it in lst.split(","):
        it = it.strip()
        m = re.match(r"r(\d+)-r(\d+)$", it)
        n += abs(int(m.group(1)) - int(m.group(2))) + 1 if m else 1 if it else 0
    return n


def read(paths):
    """{function: [(kind, text)]} (kind: label, jt (a jump table's entry), ins) and the functions whose address is taken"""
    funcs, lines = {}, []
    for path in paths:
        cur, isfn = None, set()
        for raw in open(path):
            ln = raw.split(";")[0].rstrip()
            lines.append(ln)
            m = re.match(r"\s+\.type\s+([\w.$]+),@function", ln)
            if m:
                isfn.add(m.group(1))
                continue
            m = re.match(r"([\w.$]+):", ln)
            if m:
                if m.group(1) in isfn:
                    cur = funcs.setdefault(m.group(1), [])
                elif cur is not None:
                    cur.append(("label", m.group(1)))
                continue
            if re.match(r"\s+\.size\s+[\w.$]+, \.Lfunc_end", ln):
                cur = None
                continue
            t = ln.strip()
            if cur is None or not t:
                continue
            m = re.match(r"\.(byte|short|long)\s+\((\.LBB\w+)-", t)
            if m:
                cur.append(("jt", m.group(2)))
            elif not t.startswith("."):
                cur.append(("ins", t))
    taken = set()
    for ln in lines:
        if re.match(r"\s+(call|goto)\s", ln) or re.match(r"\s+\.(type|size|globl|section|set)", ln) or re.match(r"[\w.$]+:", ln):
            continue
        taken.update(w for w in re.findall(r"[A-Za-z_][\w.$]*", ln) if w in funcs)
    return funcs, taken


def frames(items, errors, name):
    """the deepest this function's own frame goes, and its calls: (depth there, by pointer?, target)"""
    lab = {n: i for i, (k, n) in enumerate(items) if k == "label"}
    depth, calls, mx, work = {}, [], 0, [(0, 0)]
    while work:
        i, d = work.pop()
        while i < len(items):
            if depth.get(i, -1) >= d:
                break
            if d > 65536:
                errors.append(f"stack: {name}'s frame grows in a loop")
                return mx, calls
            depth[i] = d
            mx = max(mx, d)
            k, t = items[i]
            i += 1
            if k == "label":
                continue
            if k == "jt":
                if t in lab:
                    work.append((lab[t], d))
                continue
            m = re.match(r"\[--sp\] = \{?([^}]*)\}?$", t)
            if m:
                d += 4 * nreg(m.group(1))
                mx = max(mx, d)
                continue
            m = re.match(r"\{?([^}]*)\}? = \[sp\+\+\]$", t)
            if m:
                d -= 4 * nreg(m.group(1))
                if "pc" in m.group(1):
                    break
                continue
            if t in ("rts", "rti"):
                break
            m = re.match(r"sp \+= (-?\d+)$", t)
            if m:
                d -= int(m.group(1))
                mx = max(mx, d)
                continue
            if re.match(r"sp = ", t) or re.search(r"\[--sp\]|\[sp\+\+\]", t):
                errors.append(f"stack: {name}: '{t}' moves sp in a way the check doesn't know")
            m = re.match(r"(?:ifs? \(.*\) )?(call|goto) ([\w.$]+)$", t)
            if m:
                tg, cond = m.group(2), t.startswith("if")
                if m.group(1) == "goto" and tg in lab:
                    work.append((lab[tg], d))
                else:
                    calls.append((d, bool(re.match(r"r\d+$", tg)), tg))
                if m.group(1) == "goto" and not cond:
                    break
                continue
            if t.startswith("tbb"):                 # its table follows: the cases
                while i < len(items) and items[i][0] in ("label", "jt"):
                    if items[i][0] == "jt" and items[i][1] in lab:
                        work.append((lab[items[i][1]], d))
                    i += 1
                break
    return mx, calls


def check(paths, program_size, interrupt_size, share=0.5):
    """(errors, notes): each stack's deepest chain against share of its size"""
    errors, notes = [], []
    funcs, taken = read(paths)
    info = {f: frames(items, errors, f) for f, items in funcs.items()}
    named = {t for v in CALLS_BY_POINTER.values() for t in v}
    for t in sorted(named - taken):
        errors.append(f"stack: CALLS_BY_POINTER names {t}, whose address is taken nowhere")
    for t in sorted(taken - named):
        errors.append(f"stack: {t}'s address is taken, and no entry of CALLS_BY_POINTER names it")
    memo, chain = {}, []

    def total(f):
        if f in memo:
            return memo[f]
        if f in chain:
            errors.append("stack: recursion: " + " > ".join(chain[chain.index(f):] + [f]))
            return 0, [f]
        if f not in info:
            errors.append(f"stack: {f} is called and the assembly doesn't have it")
            return 0, [f]
        chain.append(f)
        best = (info[f][0], [f])
        for d, ptr, tg in info[f][1]:
            if ptr and f not in CALLS_BY_POINTER:
                errors.append(f"stack: {f} calls through a pointer and CALLS_BY_POINTER has no entry for it")
            for c in CALLS_BY_POINTER.get(f, []) if ptr else [tg]:
                t, path = total(c)
                if d + t > best[0]:
                    best = (d + t, [f] + path)
        chain.pop()
        memo[f] = best
        return best

    fault = FAULT_FRAME + total(FAULT)[0]
    prog = max(total(r) for r in PROGRAM)
    irq = [total(r) for r in INTERRUPTS]
    for name, used, size, path in (("program", prog[0] + fault, program_size, prog[1]),
                                   ("interrupts", sum(ISR_FRAME + t for t, _ in irq) + fault, interrupt_size,
                                    max(irq)[1])):
        notes.append(f"the {name} stack: {used} B at the deepest of {size} ({' > '.join(path)})")
        if used > size * share:
            errors.append(f"stack: the {name} stack can reach {used} B, over {share:.0%} of its {size} B: "
                          + " > ".join(path))
    return list(dict.fromkeys(errors)), notes


if __name__ == "__main__":
    e, n = check(sys.argv[1:], 1 << 30, 1 << 30)
    print("\n".join(n + e))
    sys.exit(1 if e else 0)
