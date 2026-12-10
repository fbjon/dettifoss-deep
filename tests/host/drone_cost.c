/* SPDX-License-Identifier: GPL-3.0-only */
/* What the drone engine costs: host instructions per 44.1 kHz sample, counted by the kernel
 * (proc_pid_rusage ri_instructions, macOS; the method and the device estimate are Felucca's
 * tests/regress.c and drum_test.c: about 1.7 % of the FM-1's audio budget per 100 host instructions a
 * sample, the ratio of Felucca's PHYS engine measured on the device). Each case renders 0.5 s to settle,
 * then 2 s counted. For scale: FoMni's engine at its busiest (strings, chord and rhythm), which runs on the
 * FM-1, measured ~1,875 the same way (~32 %).
 *   drone_cost            prints the table; fails if a case is over its limit
 *   drone_cost N          renders case N only (for valgrind, below) */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#ifdef __APPLE__
#include <libproc.h>
#include <sys/resource.h>
#include <unistd.h>
#endif
#include "drone.h"

#define DEVICE_PCT_PER_INSTR 0.017            /* % of the device's audio budget per host instruction a sample */

static uint64_t instr_now(void)
{
#ifdef __APPLE__
    struct rusage_info_v4 ri;
    if (!proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri))
        return ri.ri_instructions;
#endif
    return 0;
}

static uint64_t ns_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

typedef void (*render_fn)(int32_t *, uint32_t, uint32_t);
__attribute__((noinline))                     /* valgrind counts inside it (below) */
static double cost(render_fn f, double *ns)
{
    static int32_t buf[2 * 256];
    const uint32_t blocks = (uint32_t)(2.5f * DR_SR / 256.0f), settle = (uint32_t)(0.5f * DR_SR / 256.0f);
    uint64_t i0 = 0, t0 = 0;
    uint32_t b;
    for (b = 0; b < blocks; b++) {
        if (b == settle) {
            i0 = instr_now();
            t0 = ns_now();
        }
        f(buf, 256, 3277);
    }
    *ns = (double)(ns_now() - t0) / ((blocks - settle) * 256.0);
    return i0 ? (double)(instr_now() - i0) / ((blocks - settle) * 256.0) : 0.0;
}

static void drone(int partners, int voices, int heavy)   /* voices: how many drones sound (the rest off) */
{
    int g;
    dr_init();
    dr_set(P_FADE, 0);
    for (g = 0; g < DR_NGROUPS; g++) {
        dr_set(DR_GP(g, GP_PARTNER), partners);
        if (g >= voices)
            dr_voice(g, 0);
        if (heavy) {
            dr_set(DR_GP(g, GP_MIX), 50);
            dr_set(DR_GP(g, GP_DRIVE), 100);
            dr_set(DR_GP(g, GP_RESO), 100);
            dr_set(DR_GP(g, GP_WAVE), 85);        /* between saw and square: both computed */
            dr_set(DR_GP(g, GP_OLFO_DEPTH), 50);  /* both LFO routes on, the LFO on the X-WAVE */
            dr_set(DR_GP(g, GP_OLFO_DEST), DR_TO_XWAVE);
            dr_set(DR_GP(g, GP_FLFO_DEPTH), 50);
            dr_set(DR_GP(g, GP_NOISE), 30);       /* the noise, coloured (six shelves a sample) */
            dr_set(DR_GP(g, GP_NCOLOR), 100);
        }
    }
    if (heavy) {                                  /* and the links: cross-mod (a filter update a sample), sync */
        dr_set(P_XMOD, 1);
        dr_set(P_SYNC, 1);
        dr_set(P_PLINK, 1);
        dr_set(P_PULSE, 1);                      /* and the pulse (a cosine a sample) */
        dr_set(P_DLY_MIX, 50);                   /* and the delay with its LFO, into the chorus hall */
        dr_set(P_DLY_LFO_DEPTH, 50);
        dr_set(P_REV_TYPE, 3);
    }
    if (heavy > 1) {                              /* the worst case: everything above, with the feedback, the
                                                   * character, Drift, stereo, rate mod, Wander, Age and the gestures in */
        dr_set(P_FEEDBACK, 100);
        dr_set(P_CHAR, 100);
        dr_set(P_DRIFT, 100);
        dr_set(P_WIDTH, 100);
        dr_set(P_LFO_RMOD, 50);
        dr_set(P_DLY_REPEATS, 90);
        dr_set(P_REV_MIX, 80);
        dr_set(P_WANDER, 100);
        dr_set(P_AGE, 100);
        dr_set(P_DLY_DRIVE, 60);                 /* the drive after the delay (v0.3) */
        for (g = 0; g < DR_NGEST; g++)            /* every gesture in but Clean (which takes things away) */
            if (g != DR_G_CLEAN)
                dr_gesture(g, 1000);
    }
    dr_play(1);
}

static int bad;
static void report(const char *name, double ipc, double ns, double limit)
{
    int over = limit > 0.0 && ipc > limit;
    if (ipc > 0.0)
        printf("  %-50s %6.0f instr/sample  ~%4.1f %% device  (%5.1f ns host)%s\n", name, ipc,
               ipc * DEVICE_PCT_PER_INSTR, ns, over ? "  OVER LIMIT" : "");
    else
        printf("  %-50s  no instruction counter on this host (%5.1f ns)\n", name, ns);
    bad += over;
}

/* the cases, in the table's order */
static const char *const names[] = {
    "drone stopped (silence)",
    "1 drone, no partner",
    "1 drone with its partner",
    "2 drones with partners (defaults)",
    "everything: blends, LFOs, links, pulse, delay, reverb",
    "worst case: + feedback, character, drift, macros, drive",
    "the same, Cross-mod on pitch (cross-FM)",
    "the same, Cross-mod on the output (Snarl)",
    "the same, the reverb Shimmer (v0.3)",
    "the same, under a chord, gliding to it",
    "the same, the live macros up (Motion breathing)",
    "the same, a pad's change every 0.25 s (bridge voices full)",
    "the same, the lead held (two saws, two filters)",
    "the pad path alone: 48 voices, its filter, the chorus, the lead",
    "the same, the arp in sixteenths, its tails at their longest",
    "a pad's change every 0.25 s, Thickness 100, Wide saws",
    "the same, Strings (feedback FM, players moving, the body)",
    "the same, Bowed at fff (16 bowed players a half, section bodies)",
    "the same, legato (each player's note at its own bow's turn)",
};
#define NCASES ((int)(sizeof names / sizeof names[0]))

static int pad_snap = DR_SNAP_PAD;                                 /* (pad_render) the changes' Snap */

static void sends_on(void)                                          /* the parts' sends off 100 % (the send buses run) */
{
    int p;
    for (p = P_PAD_DLY; p <= P_ARP_REV; p++)
        dr_set(p, 150);
}

static void setup(int c)
{
    switch (c) {
    case 0: drone(1, 2, 0); dr_play(0); dr_panic(); break;
    case 1: drone(0, 1, 0); break;
    case 2: drone(1, 1, 0); break;
    case 3: drone(1, 2, 0); break;
    case 4: drone(1, 2, 1); break;
    case 5: drone(1, 2, 2); break;
    case 6: drone(1, 2, 2); dr_set(P_XMOD, DR_XMOD_FM); break;   /* cross-FM (v0.3) */
    case 7: drone(1, 2, 2); dr_set(P_XMOD, DR_XMOD_OUT); break;  /* Snarl (v0.3) */
    case 8: drone(1, 2, 2); dr_set(P_REV_TYPE, 4); break;         /* Shimmer: the octave in the reverb's loop */
    case 9:                                                         /* the chord layer: both drones gliding (Snap 0:
                                                                     * 4 s, through the whole count) */
        drone(1, 2, 2);
        dr_set(P_REV_TYPE, 4);
        dr_chord(0, 4500, 700, 1);
        dr_chord(1, 6000, 400, 1);
        dr_chord_go(1, 0);
        break;
    case 10:                                                        /* the live macros: their moves again every block
                                                                     * while Motion breathes */
        drone(1, 2, 2);
        dr_set(P_REV_TYPE, 4);
        dr_chord(0, 4500, 700, 1);
        dr_chord(1, 6000, 400, 1);
        dr_chord_go(1, 0);
        dr_set(P_DARK, 60);
        dr_set(P_THICK, 100);
        dr_set(P_MOTION, 100);
        dr_set(P_SPACE, 100);
        break;
    case 11:                                                        /* Snap's pad part: the old notes release under the
                                                                     * new for 0.6 s, a change each 0.25 s (pad_render):
                                                                     * every bridge voice busy */
        drone(1, 2, 2);
        dr_set(P_REV_TYPE, 4);
        dr_chord(0, 4500, 700, 1);
        dr_chord(1, 6000, 400, 1);
        dr_chord_go(1, DR_SNAP_PAD);
        break;
    case 12:                                                        /* ... and the placeholder lead on top */
        drone(1, 2, 2);
        dr_set(P_REV_TYPE, 4);
        dr_chord(0, 4500, 700, 1);
        dr_chord(1, 6000, 400, 1);
        dr_chord_go(1, DR_SNAP_PAD);
        dr_lead(7200, 1);
        break;
    case 13:
    case 14: {                                                      /* the second core's share on the FM-1: the drones
                                                                     * stopped, the pad path full */
        int i;
        drone(1, 2, 0);
        dr_play(0);
        dr_panic();
        dr_pad_kind(1);                                             /* (Wide saws: the chorus in) */
        if (c == 14) {                                              /* the arp: four voices, all sounding (the chord
                                                                     * first: its go would release the voices) */
            dr_chord(0, 4500, 700, 1);
            dr_chord(1, 6000, 400, 1);
            dr_chord_go(1, 100);
            dr_arp_set(0, DR_ARP_BPM_MAX);
            dr_arp_set(1, DR_ARP_NDIV - 1);
            dr_arp_set(3, 100);
            dr_arp(1);
        }
        dr_pad_filter(9000, 50);
        for (i = 0; i < DR_PAD_N; i++)
            dr_pad_voice(i, 4800 + 100 * i + (i & 1 ? 7 : -7), i & 1 ? 60 : -60, 60);
        dr_lead(7200, 1);
        break;
    }
    case 15:
    case 16:
    case 17:
    case 18:                                                        /* Thickness's pad at its fullest, both halves
                                                                     * sounding through each change (pad_render);
                                                                     * legato: one half, every player turning */
        drone(1, 2, 2);
        dr_pad_kind(c == 15 ? 1 : c == 16 ? 3 : 4);
        pad_snap = c == 18 ? 50 : DR_SNAP_PAD;
        if (c >= 17) {
            dr_set(P_DARK, 100);
            dr_expr(0, 100);                                        /* (Bowed at fff: every bow's bite) */
        }
        dr_set(P_THICK, 100);
        dr_chord(0, 4500, 700, 1);
        dr_chord(1, 6000, 400, 1);
        dr_chord_go(1, pad_snap);
        break;
    }
    if (c >= 12)                                                    /* every case with the pad path sounding */
        sends_on();
}

static void pad_render(int32_t *out, uint32_t n, uint32_t gain)   /* cases 11, 12, 15-18: a new chord every 43 blocks */
{
    static uint32_t b;
    if (++b % 43u == 0) {
        dr_chord(0, b & 64u ? 4100 : 4500, 700, 1);
        dr_chord(1, b & 64u ? 5700 : 6000, 400, 1);
        dr_chord_go(1, pad_snap);
    }
    dr_render(out, n, gain);
}

/* the limit: the engine's worst case under ~40 % of the device, leaving the rest for the delay, the
 * reverb and the UI */
static double limit(int c) { return c == 4 ? 2350.0 : 0.0; }

/*   drone_cost N   only case N, for counting under valgrind (Linux has no instruction counter):
 *   valgrind --tool=callgrind --toggle-collect=cost* drone_cost N   counts the 2.5 s cost() renders */
int main(int argc, char **argv)
{
    double ns, ipc;
    int c;
    if (argc > 1) {
        c = atoi(argv[1]);
        if (c < 0 || c >= NCASES)
            return 2;
        setup(c);
        cost(c == 11 || c == 12 || c >= 15 ? pad_render : dr_render, &ns);
        printf("%s\n", names[c]);
        return 0;
    }
    printf("drone cost, host instructions per 44.1 kHz sample (device estimate 1.7 %% per 100):\n");
    for (c = 0; c < NCASES; c++) {
        setup(c);
        ipc = cost(c == 11 || c == 12 || c >= 15 ? pad_render : dr_render, &ns);
        report(names[c], ipc, ns, limit(c));
    }
    printf(bad ? "drone cost: OVER LIMIT\n" : "drone cost: ok\n");
    return bad ? 1 : 0;
}
