/* SPDX-License-Identifier: GPL-3.0-only */
/* The drone engine (drone.h). One compilation unit, -O2.
 *
 * Oscillators: naive saw and pulse corrected with polyBLEP (two-sample polynomial band-limited
 * steps), a naive triangle (its harmonics fall at 12 dB/oct, so its aliasing stays low). Filter: the
 * trapezoidal (TPT) state-variable filter after Andrew Simper's "SvfLinearTrapOptimised2" paper, with
 * a soft clip on its band-pass state so it can self-oscillate without running away. Everything that
 * needs an exp2 or a tan (pitch, glide, cutoff) is computed every CR samples, the control rate. */
#include <stddef.h>
#include "drone.h"
#include "fastmath.h"

/* THE HOT LOOPS IN RAM (0.3.1; the way of fm1-base's PLAT_RAM_CODE, Henri David's): the FM-1 runs its code from the
 * flash chip through a small cache, and a loop bigger than the cache keeps waiting for the flash. The drones' loop
 * (render_group) and the effects' (fx_run, drone_fx.c) are copied to RAM at power-on (section .app_ram, in the RAM
 * code region beside the flash driver: app.ld) and run there: the same code, the same samples, less time. Measured on
 * the FM-1 with a heavy sound (Thomas Loop's, 2026-11-17), the drones' loop alone: 83-88 % average and blocks to 94 %
 * became 74-78 % and 85 %. The build sets OM_RAM_CODE=1; OM_RAM_CODE=0 ./build.sh leaves both in the flash (to
 * compare); the host and the emulator have no such section. */
#ifndef OM_RAM_CODE
#define OM_RAM_CODE 0
#endif
#if OM_RAM_CODE
#define DR_RAM_CODE __attribute__((section(".app_ram"), noinline, flatten))   /* flatten: every helper inlined (a call
                                                                                 * from RAM doesn't reach the flash) */
#define DR_INL __attribute__((always_inline))   /* a helper flatten left out of line somewhere */
#define DR_FAR(fn) fn##_far                    /* a call from RAM to a function left in the flash: through a pointer
                                                * (once a block, never a sample) */
#define DR_FAR_FN(ret, fn, args) static ret (*volatile const fn##_far) args = fn;
#else
#define DR_RAM_CODE
#define DR_INL
#define DR_FAR(fn) fn
#define DR_FAR_FN(ret, fn, args)
#endif

#define BARRIER() __asm__ volatile("" ::: "memory")
#if OM_PROF
dr_prof_t dr_prof;
#define PROF_T() (dr_prof.tick ? dr_prof.tick() : 0u)
#define PROF_LAP(k) do { const uint32_t u_ = PROF_T(); dr_prof.cur[k] += u_ - pt_; pt_ = u_; } while (0)
#else
#define PROF_LAP(k) do { } while (0)
#endif
#define CR 16u                                  /* control rate: one update every 16 samples */
#define BLK 256u

/* the partner's intervals, each tempered and then just (pure ratios: 2/3, 3/4, 6/5, 5/4, 4/3, 3/2, 3; a just one
 * doesn't beat, Detune still can), so Tuning is the Interval knob's (Evan, 2026-10-18); octaves and unison are both */
const float DR_IV_SEMI[DR_NINTERVALS] = {-12.0f, -7.0f, -7.01955f, -5.0f, -4.98045f, 0.0f, 3.0f, 3.15641f, 4.0f,
                                         3.86314f, 5.0f, 4.98045f, 7.0f, 7.01955f, 12.0f, 19.0f, 19.01955f};
static const char *const INTERVAL_NAME[DR_NINTERVALS] = {"-Oct", "-5th", "-5th just", "-4th", "-4th just", "Unison",
                                                         "+m3", "+m3 just", "+M3", "+M3 just", "+4th", "+4th just",
                                                         "+5th", "+5th just", "+Oct", "+Oct+5", "+Oct+5 just"};

/* ------------------------------------------------------------ parameters --- */
#define VOICE_PARAMS(pitch, wave, ival, mix, cut, level, olfo, flfo, fdep)                                           \
    {"Pitch", DR_PITCH_LO, DR_PITCH_HI, pitch}, {"X-Wave", 0, 100, wave}, {"Width", 0, 100, 30},               \
        {"Interval", 0, DR_NINTERVALS - 1, ival}, {"Detune", 0, 100, 12}, {"Osc/Sub", 0, 100, mix},            \
        {"Sub oct", 1, 6, 1}, {"Cutoff", 0, 1000, cut}, {"Reso", 0, 1000, 250}, {"Mode", DR_LP, DR_HP, DR_LP},    \
        {"Drive", 0, 100, 20}, {"Level", 0, 100, level}, {"Partner", 0, 1, 1},                                 \
        {"Osc LFO", DR_LFO_OFF, DR_LFO_BOTH, olfo}, {"Osc depth", -100, 100, 0},                                \
        {"Osc LFO to", DR_TO_PITCH, DR_TO_XWAVE, DR_TO_PITCH}, {"Filter LFO", DR_LFO_OFF, DR_LFO_BOTH, flfo},     \
        {"Filt depth", -100, 100, fdep}, {"Filt LFO to", DR_TO_CUTOFF, DR_TO_RESO, DR_TO_CUTOFF},           \
        {"Noise", 0, 100, 0}, {"Color", 0, 100, 100}

/* THE STARTING SOUND (2026-10-17, Evan: Lyra-like; measured against two Lyra-8 recordings: changes mostly slower
 * than one every two seconds, ~16 dB of slow loudness swell, ~1.6 octaves of brightness): each voice's LFO taps
 * start routed (I or II), the filters breathing deep and against each other (+85 drone I, -85 drone II) on a
 * slow LFO (a cycle in ~25 s; Wave II a random glide), the Swell on as a slow breath (one in ~35 s, 12 dB),
 * some delay with a gentle wobble, a little more reverb; the oscillators' depths start at 0. The cutoffs 1 kHz and
 * 1.2 kHz (Evan, 2026-11-08; 2.3 and 2.0 before, where half of each sweep went above what a D3 drone lets you hear),
 * the levels 84 and 68 for the same loudness */
static const dr_param_t PARAMS[DR_NPARAMS] = {
    VOICE_PARAMS(5000, 67, DR_IV_UNISON, 30, 575, 84, DR_LFO_I, DR_LFO_I, 85),     /* I: D3, saw, partner in unison */
    VOICE_PARAMS(5700, 33, DR_IV_UNISON + 9, 15, 600, 68, DR_LFO_II, DR_LFO_II, -85),  /* II: A3, triangle, partner an octave up */
    {"Cross-mod", 0, DR_XMOD_OUT, 0}, {"X-mod amt", 0, 100, 40}, {"Hard sync", 0, 1, 0}, {"Pitch link", 0, 1, 0},
    {"Link ofs", -2400, 2400, 700}, {"LFO rate", 0, 152, 74}, {"Wave I", 0, DR_LFO_NSHAPES - 1, 1},
    {"Wave II", 0, DR_LFO_NSHAPES - 1, 8}, {"Pitch glide", 0, 100, 7}, {"Fade", 0, 100, 29}, {"Drift", 0, 100, 30},
    {"Stereo", 0, 100, 60}, {"Tune", -130, 130, 0},
    {"Pulse", 0, 1, 1}, {"Rate", 0, 100, 6}, {"Depth", 0, 100, 40}, {"Shape", -100, 100, -25}, {"Swing", 0, 50, 0},
    {"Time", 0, DR_DLY_TMAX, 50}, {"Repeats", 0, 100, 50}, {"Dly mix", 0, 100, 25}, {"Rev mix", 0, 100, 35},
    {"Type", 0, DR_NREV - 1, 2}, {"Dly LFO", DR_LFO_I, DR_LFO_BOTH, DR_LFO_I}, {"Delay mod", -100, 100, 20},
    {"LFO lock", 0, 1, 0}, {"Speed mod", -100, 100, 0}, {"Source", DR_LFO_I, DR_LFO_BOTH, DR_LFO_II},
    {"Morph", 0, 100, 34}, {"Scene time", 0, 100, 40}, {"II out", 0, 3, 0}, {"Speaker", 0, 100, 0},
    {"Pitch lock", 0, 1, 1}, {"Movement", 0, 100, 50}, {"Feedback", 0, 100, 0}, {"Character", 0, 100, 0},
    {"Wander", 0, 100, 0}, {"Age", 0, 100, 0}, {"Shift move", 0, 2 * DR_SHIFT_MID, 2 * DR_SHIFT_MID}, {"Scale", 0, DR_NWSCALE - 1, 0},
    {"Attack", -100, 100, 0}, {"Release", -100, 100, 0}, {"Glide", -100, 100, 0}, {"Attack", -100, 100, 0},
    {"Dark-Bright", -100, 100, 0}, {"Thickness", -100, 100, 0}, {"Motion", -100, 100, 0}, {"Space", -100, 100, 0},
    {"D5 latch", 0, 100, 0}, {"E5 latch", 0, 100, 0}, {"F5 latch", 0, 100, 0}, {"G5 latch", 0, 100, 0},
    {"Type", 0, DR_NDLY - 1, DR_DLY_TAPE}, {"Length", 0, 100, 60}, {"Damp", 0, 100, 40}, {"Pressure", 0, 100, 50},
    {"Drive", 0, 100, 0}, {"Into rev", 0, DR_NROUTE - 1, 0}, {"Division", 0, DR_NDIV - 1, 2},
    {"LFO div", 0, DR_NLDIV - 1, 3}, {"Dly note", 0, DR_NNOTE - 1, 5}, {"Scene bars", 0, DR_NBARS - 1, 2},
    {"G4 latch", 0, 100, 0}, {"A4 latch", 0, 100, 0}, {"B4 latch", 0, 100, 0}, {"C5 latch", 0, 100, 0},
    {"Sub wave", 0, DR_NSUBW - 1, DR_SUBW_SQUARE}, {"Sub wave", 0, DR_NSUBW - 1, DR_SUBW_SQUARE},
    {"Tuning", 0, DR_NTUNING - 1, DR_TUN_12},
    {"Sync", 0, 1, 1},
    {"Delay", 0, 200, 100}, {"Reverb", 0, 200, 100}, {"Delay", 0, 200, 100}, {"Reverb", 0, 200, 100},
    {"Delay", 0, 200, 100}, {"Reverb", 0, 200, 100},
    {"Release", -100, 100, 0}, {"Attack", 0, 100, 0}, {"Pluck", 0, 200, 100},
    {"Vibrato", -1, 50, -1}, {"Rate", -1, 80, -1}, {"Drift", -1, 50, -1}, {"Filter", 0, 200, 100},
    {"Rate", 1, 80, 52}, {"Filter", -24, 24, 0},
    {"Filter", -24, 24, 0},
    {"Figure", 0, DR_OST_N, 0}, {"Division", 0, DR_ARP_NDIV - 1, 0},
    {"Unison", 0, 2, 0},
};
const char *const DR_REV_NAME[DR_NREV] = {"Room", "Hall", "Cathedral", "Chorus hall", "Shimmer"};
const char *const DR_DIV_NAME[DR_NDIV] = {"32 bars", "16 bars", "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4"};
static const float DIV_BEATS[DR_NDIV] = {128.0f, 64.0f, 32.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f};   /* a breath, beats */
const char *const DR_LDIV_NAME[DR_NLDIV] = {"32 bars", "16 bars", "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4",
                                            "1/8", "1/16"};
static const float LDIV_BEATS[DR_NLDIV] = {128.0f, 64.0f, 32.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f};   /* a cycle */
const char *const DR_NOTE_NAME[DR_NNOTE] = {"1/16", "1/8T", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D", "1/2", "1/2D",
                                            "1 bar"};
const float DR_NOTE_BEATS[DR_NNOTE] = {0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f, 0.75f, 1.0f, 4.0f / 3.0f, 1.5f, 2.0f, 3.0f, 4.0f};
const char *const DR_BARS_NAME[DR_NBARS] = {"1 bar", "2 bars", "4 bars", "8 bars", "16 bars"};
const uint8_t DR_BARS_N[DR_NBARS] = {1, 2, 4, 8, 16};
volatile float dr_ext_spb, dr_ext_beat;
volatile uint32_t dr_ext_seq, dr_ext_start;
/* the beat now, on a MIDI clock: the UI's last count, carried on by the samples since (ext_n, advanced once a block in
 * pulse_run; on at the last tempo when the clock stops). 256 beats round (the UI's count's) */
static uint32_t ext_seq, ext_n;
static float ext_beat;
static float ext_beats(void)
{
    if (dr_ext_seq != ext_seq) {                         /* a fresh count from the UI */
        ext_seq = dr_ext_seq;
        ext_beat = dr_ext_beat;
        ext_n = 0;
    } else if (ext_n > (uint32_t)DR_SR) {               /* a second on its own: folded in (the float stays fine) */
        ext_beat += (float)ext_n / dr_ext_spb;
        ext_beat -= ext_beat >= 256.0f ? 256.0f : 0.0f;
        ext_n = 0;
    }
    return ext_beat + (float)ext_n / dr_ext_spb;
}
const char *const DR_ROUTE_NAME[DR_NROUTE] = {"Both", "Echoes", "Drones"};
const char *const DR_SUBW_NAME[DR_NSUBW] = {"Square", "Sine", "Triangle", "Saw"};
const char *const DR_TUNING_NAME[DR_NTUNING] = {"12-tone", "Quarter", "19-tone", "31-tone", "53-tone", "Just", "Harmonics",
                                                "LMY", "Harrison", "Shruti", "Partch"};
/* THE TUNINGS' notes (the pitch knobs', Wander's and Chord's; Evan, 2026-10-30): equal ones by their size; the rest
 * as tables of cents over the root, in one octave. The fixed ones are built on A, A 440 one of their notes, as
 * Ableton's tuning files place them; Just and Shruti move with drone I (DR_TUN_MOVES): pure over it, from their 1/1.
 * La Monte Young, the firmware's main inspiration (Evan): his Well-Tuned Piano's tuning (LMY), and the harmonics, as
 * his Dream House chords are */
static const uint8_t TUN_EDO[DR_TUN_JUST] = {12, 24, 19, 31, 53};
static const int16_t TUN_JUST[12] = {0, 112, 204, 316, 386, 498, 590, 702, 814, 884, 1018, 1088};   /* 5-limit
                                                  * (Ptolemy's, Ableton's 12 Quintal): from 1/1, 16/15 9/8 6/5 5/4 4/3
                                                  * 45/32 3/2 8/5 5/3 9/5 15/8 */
static const int16_t TUN_LMY[12] = {0, 27, 63, 267, 294, 498, 525, 702, 729, 765, 969, 996};   /* The Well-Tuned
                                                  * Piano's, placed as Ableton's file (12 Tertial-Septimal LMY WTP,
                                                  * after Kyle Gann) places it (27/16 over a C at C-6): from A, 64/63
                                                  * 28/27 7/6 32/27 4/3 256/189 3/2 32/21 14/9 7/4 16/9 (3s and 7s) */
static const int16_t TUN_HARM[8] = {0, 204, 386, 551, 702, 841, 969, 1088};   /* the odd harmonics 1-15 of A, in
                                                  * one octave: 1 9 5 11 3 13 7 15 */
static const int16_t TUN_SHRUTI[22] = {0, 90, 112, 182, 204, 294, 316, 386, 408, 498, 520, 590, 610, 702, 792, 814,
                                       884, 906, 996, 1018, 1088, 1110};   /* the 22 shrutis from Sa (Sambamurthy /
                                                  * Danielou's, 5-limit, as Ableton's 22 Sruti: MaL+ 64/45) */
static const int16_t TUN_HARRISON[12] = {0, 63, 182, 267, 347, 498, 561, 702, 765, 884, 996, 1049};   /* Lou
                                                  * Harrison's National Steel guitar tuning (11-limit, after Bill
                                                  * Alves), as Ableton's file places it (his 9/8 over G): from A,
                                                  * 28/27 10/9 7/6 11/9 4/3 112/81 3/2 14/9 5/3 16/9 11/6 */
static const int16_t TUN_PARTCH[43] = {0, 27, 63, 90, 112, 143, 182, 214, 231, 267, 294, 316, 347, 379, 414, 445, 477,
                                       498, 525, 561, 579, 610, 649, 680, 702, 729, 765, 792, 814, 831, 845, 884, 912,
                                       943, 975, 996, 1018, 1049, 1081, 1108, 1147, 1161, 1178};   /* Harry Partch's 43
                                                  * (11-limit, otonal and utonal), from A, his 9/8 over G (his own G
                                                  * 392 is A 441: Tune +4) */
static const int16_t *const TUN_TAB[DR_NTUNING - DR_TUN_JUST] = {TUN_JUST, TUN_HARM, TUN_LMY, TUN_HARRISON, TUN_SHRUTI,
                                                                     TUN_PARTCH};
static const uint8_t TUN_N[DR_NTUNING - DR_TUN_JUST] = {12, 8, 12, 12, 22, 43};
static int tun_ok(int t) { return (unsigned)t < DR_NTUNING ? t : DR_TUN_12; }
int dr_tun_n(int t)
{
    t = tun_ok(t);
    return t < DR_TUN_JUST ? TUN_EDO[t] : TUN_N[t - DR_TUN_JUST];
}
int dr_tun_c(int t, int i)
{
    t = tun_ok(t);
    return t < DR_TUN_JUST ? i * 1200 / TUN_EDO[t] : TUN_TAB[t - DR_TUN_JUST][i];
}
int dr_grid_k(int t, int v, int root)
{
    int x = v - root, o, r, i, n, best = 0, d = 99999;
    t = tun_ok(t);
    if (t < DR_TUN_JUST)
        return (int)fm_floorf((float)x * (float)TUN_EDO[t] * (1.0f / 1200.0f) + 0.5f);
    n = TUN_N[t - DR_TUN_JUST];
    o = (int)fm_floorf((float)x / 1200.0f);
    r = x - o * 1200;
    for (i = 0; i <= n; i++) {                   /* (the octave's root again, at the top) */
        int c = i < n ? TUN_TAB[t - DR_TUN_JUST][i] : 1200, e = c > r ? c - r : r - c;
        if (e < d) {
            d = e;
            best = i;
        }
    }
    return o * n + best;
}
int dr_grid_at(int t, int k, int root)
{
    int n, o;
    t = tun_ok(t);
    if (t < DR_TUN_JUST)
        return root + (int)fm_floorf((float)k * (1200.0f / (float)TUN_EDO[t]) + 0.5f);
    n = TUN_N[t - DR_TUN_JUST];
    o = (int)fm_floorf((float)k / (float)n);
    return root + o * 1200 + TUN_TAB[t - DR_TUN_JUST][k - o * n];
}
const char *const DR_DLY_NAME[DR_NDLY] = {"Clean", "Wide", "Ping-pong", "Tape", "Grain", "Self"};
const char *const DR_WSCALE_NAME[DR_NWSCALE] = {"Minor pent", "Major pent", "5ths + 8ves", "Whole tone", "Dorian",
                                                "Just 1-8"};

/* the Ultra LFO's shapes, after the DS-2's names; how each moves is ours (the DS-2 doesn't say) */
const char *const DR_LFO_W1_NAME[DR_LFO_NSHAPES] = {"Off", "Triangle", "Square", "Saw", "Roundtooth",
                                                    "2x Tri", "2x Exp", "4x Pattern", "Random", "AND 3", "OR 3"};
const char *const DR_LFO_W2_NAME[DR_LFO_NSHAPES] = {"Off", "Tri 90", "Square 90", "Exp saw", "Log tri",
                                                    "2x Saw", "2x Pattern", "4x Exp", "Rnd glide", "AND 5", "OR 5"};

const dr_param_t *dr_param_info(int i) { return (i >= 0 && i < DR_NPARAMS) ? &PARAMS[i] : &PARAMS[0]; }

static void wander_gap(int v, float *lo, float *hi)   /* WANDER at v (1..100): its notes this far apart, s */
{
    float a = (float)(v < 1 ? 1 : v > 100 ? 100 : v - 1) * (1.0f / 99.0f);
    *lo = 25.0f * fm_exp2f(-5.643856f * a);      /* 25 s .. 0.5 s */
    *hi = 30.0f * fm_exp2f(-3.906891f * a);      /* 30 s .. 2 s */
}

static void copy_s(char *b, const char *s)
{
    int k = 0;
    while (s[k] && k < 11) {                       /* up to 11 characters ("4x Pattern", "Roundtooth") */
        b[k] = s[k];
        k++;
    }
    b[k] = 0;
}

static void itoa_s(int v, char *b)
{
    char t[8];
    int n = 0, neg = v < 0;
    if (neg)
        v = -v;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && n < 6);
    if (neg)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

/* AN INTERVAL IN THE TUNING'S OWN TERMS (ledger 3a, Evan 2026-11-08: "follow how composers notate it"): on the equal
 * ones its steps over the division, as Ableton's tuning files and the xenharmonic writers do ("11\19", 19-tone's
 * fifth); on the others its ratio, from each Tuning's own (TUN_R, the same order as the cents tables; from the 1/1,
 * or from A for the ones built on it: an interval's ratio is the same), between the two notes' nearest. 0 when it has
 * no such name: 12-tone (its names are the familiar ones), unison, a gap more than 10 cents from that interval, a
 * ratio too long to fit ("1323/1024") */
typedef struct { uint16_t n, d; } dr_ratio_t;
static const dr_ratio_t TUN_R_JUST[12] = {{1, 1}, {16, 15}, {9, 8}, {6, 5}, {5, 4}, {4, 3}, {45, 32}, {3, 2}, {8, 5},
                                          {5, 3}, {9, 5}, {15, 8}};
static const dr_ratio_t TUN_R_HARM[8] = {{1, 1}, {9, 8}, {5, 4}, {11, 8}, {3, 2}, {13, 8}, {7, 4}, {15, 8}};
static const dr_ratio_t TUN_R_LMY[12] = {{1, 1}, {64, 63}, {28, 27}, {7, 6}, {32, 27}, {4, 3}, {256, 189}, {3, 2},
                                         {32, 21}, {14, 9}, {7, 4}, {16, 9}};
static const dr_ratio_t TUN_R_HARRISON[12] = {{1, 1}, {28, 27}, {10, 9}, {7, 6}, {11, 9}, {4, 3}, {112, 81}, {3, 2},
                                              {14, 9}, {5, 3}, {16, 9}, {11, 6}};
static const dr_ratio_t TUN_R_SHRUTI[22] = {{1, 1}, {256, 243}, {16, 15}, {10, 9}, {9, 8}, {32, 27}, {6, 5}, {5, 4},
                                            {81, 64}, {4, 3}, {27, 20}, {45, 32}, {64, 45}, {3, 2}, {128, 81}, {8, 5},
                                            {5, 3}, {27, 16}, {16, 9}, {9, 5}, {15, 8}, {243, 128}};
static const dr_ratio_t TUN_R_PARTCH[43] = {
    {1, 1}, {64, 63}, {28, 27}, {256, 243}, {16, 15}, {88, 81}, {10, 9}, {112, 99}, {8, 7}, {7, 6}, {32, 27},
    {6, 5}, {11, 9}, {56, 45}, {80, 63}, {128, 99}, {320, 243}, {4, 3}, {256, 189}, {112, 81}, {88, 63}, {64, 45},
    {16, 11}, {40, 27}, {3, 2}, {32, 21}, {14, 9}, {128, 81}, {8, 5}, {160, 99}, {44, 27}, {5, 3}, {320, 189},
    {512, 297}, {1280, 729}, {16, 9}, {9, 5}, {11, 6}, {28, 15}, {256, 135}, {64, 33}, {88, 45}, {160, 81}};   /* from A
                                                  * (his 9/8 over G): Partch's 43 */
static const dr_ratio_t *const TUN_R[DR_NTUNING - DR_TUN_JUST] = {TUN_R_JUST, TUN_R_HARM, TUN_R_LMY, TUN_R_HARRISON,
                                                                   TUN_R_SHRUTI, TUN_R_PARTCH};
static uint32_t gcd_u(uint32_t a, uint32_t b)
{
    while (b) {
        const uint32_t r = a % b;
        a = b;
        b = r;
    }
    return a;
}
#define TUN_NAME_OFF(d) ((d) > 10 || (d) < -10)   /* the gap this many cents from the named interval: no name (under
                                                  * half the smallest step, 53-tone's 11.3c: never the wrong step) */
int dr_tun_name(int t, int p1, int a, int b, char *out)   /* the interval from a to b (cents), its size alone */
{
    const int r = DR_TUN_MOVES(t) ? p1 : 900;
    int ka, kb, k;
    t = tun_ok(t);
    if (t == DR_TUN_12 || a == b)
        return 0;
    ka = dr_grid_k(t, a, r);
    kb = dr_grid_k(t, b, r);
    {   /* named by the two notes' nearest on the Tuning, when the gap heard is within 10 cents of theirs (Evan on the
         * FM-1, 2026-11-08: exactly on the notes was too rare, a drone left on D3 read "m6"; and a name for an
         * interval the drones aren't playing would mislead): else the familiar name */
        const int named = dr_grid_at(t, kb, r) - dr_grid_at(t, ka, r), heard = b > a ? b - a : a - b;
        if (ka == kb || TUN_NAME_OFF((named < 0 ? -named : named) - heard))
            return 0;
    }
    if (kb < ka) {
        k = ka;
        ka = kb;
        kb = k;
    }
    if (t < DR_TUN_JUST) {                       /* "11\19" */
        char *q = out;
        itoa_s(kb - ka, q);
        while (*q)
            q++;
        *q++ = '\\';
        itoa_s(TUN_EDO[t], q);
        return 1;
    }
    {
        const int n = TUN_N[t - DR_TUN_JUST], oa = ka >= 0 ? ka / n : -((n - 1 - ka) / n), ob = kb >= 0 ? kb / n :
                                                                                         -((n - 1 - kb) / n);
        const dr_ratio_t *R = TUN_R[t - DR_TUN_JUST], ra = R[ka - oa * n], rb = R[kb - ob * n];
        uint32_t num = (uint32_t)rb.n * ra.d, den = (uint32_t)rb.d * ra.n, g;
        for (k = ob - oa; k > 0; k--)            /* (b at or above a: its octaves over a's) */
            num *= 2u;
        g = gcd_u(num, den);
        num /= g;
        den /= g;
        if (num > 9999u || den > 999u || (num > 999u && den > 99u))
            return 0;                            /* more than 7 characters: it won't fit, the familiar name instead */
        itoa_s((int)num, out);
        while (*out)
            out++;
        *out++ = '/';
        itoa_s((int)den, out);
        return 1;
    }
}

/* the LFO's rate in Hz, 0..152: a cycle in 100 s, then every second down to 10 s (Evan on the FM-1, 2026-11-07: each
 * second on the dial), then on in steps of the same size (10 s to 9 s, x 700^(1/62), ~11 %) to 70 Hz: 1 / (100 - v)
 * to v 90, 0.1 * 700^((v - 90) / 62) after */
static float lfo_hz_f(float v)
{
    return v < 90.0f ? 1.0f / (100.0f - v) : 0.1f * fm_exp2f((v - 90.0f) * 0.152438f);
}
static float lfo_hz(int v) { return lfo_hz_f((float)v); }

/* the pulse's rate: 0.03 * 533^(v/100), 0.03 .. 16 a second (slow: a breath, a shruti's bellows) */
static float pulse_hz(int v) { return 0.03f * fm_exp2f((float)v * 0.0905875f); }

static void hz_text(float hz, char *b);
/* the rate as the screen shows it: "0.23Hz", "4.1Hz", "35Hz"; under 0.1 Hz its period: "21s" */
static void secs_text(float t, char *b);
static void rate_text(int v, char *b)
{
    float hz = lfo_hz(v);
    if (hz < 0.1005f) {                          /* slow, to 10 s: its period ("21s", "1m40") */
        secs_text(1.0f / hz, b);
        return;
    }
    hz_text(hz, b);
}

static void hz_text(float hz, char *b)
{
    int x;
    if (hz < 1.0f) {                             /* two decimals */
        x = (int)(hz * 100.0f + 0.5f);
        *b++ = '0';
        *b++ = '.';
        *b++ = (char)('0' + x / 10);
        *b++ = (char)('0' + x % 10);
    } else if (hz < 10.0f) {                     /* one */
        x = (int)(hz * 10.0f + 0.5f);
        itoa_s(x / 10, b);
        while (*b)
            b++;
        *b++ = '.';
        *b++ = (char)('0' + x % 10);
    } else {
        itoa_s((int)(hz + 0.5f), b);
        while (*b)
            b++;
    }
    copy_s(b, "Hz");
}

/* a pitch in cents as the nearest note and the cents from it: "A2 +14" */
static void pitch_text(int c, char *b)
{
    static const char *const NN[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    int n = (c + 50) / 100, d = c - 100 * n, o = n / 12 - 1;
    const char *s;
    if (c < DR_PITCH_NOTE) {                     /* under the DS-2's range (and the note names' table): in Hz */
        hz_text(8.1757989f * fm_exp2f((float)c * (1.0f / 1200.0f)), b);
        return;
    }
    s = NN[n % 12];
    while (*s)
        *b++ = *s++;
    *b++ = (char)('0' + o);
    if (d) {
        *b++ = ' ';
        *b++ = d > 0 ? '+' : '-';
        itoa_s(d > 0 ? d : -d, b);
    } else {
        *b = 0;
    }
}

static void secs_text(float t, char *b)          /* a time, short: "0.62s", "4.2s", "25s", "2m30" */
{
    int c;
    if (t < 1.0f) {
        c = (int)(t * 100.0f + 0.5f);
        *b++ = '0';
        *b++ = '.';
        *b++ = (char)('0' + c / 10 % 10);
        *b++ = (char)('0' + c % 10);
        copy_s(b, "s");
    } else if (t < 9.95f) {
        c = (int)(t * 10.0f + 0.5f);
        *b++ = (char)('0' + c / 10);
        *b++ = '.';
        *b++ = (char)('0' + c % 10);
        copy_s(b, "s");
    } else if (t < 59.5f) {
        itoa_s((int)(t + 0.5f), b);
        while (*b)
            b++;
        copy_s(b, "s");
    } else {
        c = (int)(t + 0.5f);
        itoa_s(c / 60, b);
        while (*b)
            b++;
        *b++ = 'm';
        *b++ = (char)('0' + c % 60 / 10);
        *b++ = (char)('0' + c % 10);
        *b = 0;
    }
}

void dr_param_text(int i, int v, char *b)
{
    static const char *const MODE[3] = {"LP", "BP", "HP"};
    static const char *const WAVE[4] = {"Sine", "Triangle", "Saw", "Square"};
    static const char *const WAVE_S[4] = {"Sin", "Tri", "Saw", "Sqr"};
    static const char *const TAP[4] = {"Off", "I", "II", "I+II"};
    int gp = i < P_XMOD ? i % GP_N : -1;
    if (i == P_XMOD)
        copy_s(b, v == DR_XMOD_OUT ? "Snarl" : v == DR_XMOD_FM ? "Pitch" : v ? "Cutoff" : "Off");
    else if (gp == GP_PARTNER || i == P_SYNC || i == P_PLINK || i == P_PULSE || i == P_LFO_LOCK ||
        i == P_PLOCK)
        copy_s(b, v ? "On" : "Off");
    else if (gp == GP_MODE)
        copy_s(b, MODE[(unsigned)v < 3u ? v : 0]);
    else if (gp == GP_INTERVAL)
        copy_s(b, INTERVAL_NAME[(unsigned)v < DR_NINTERVALS ? v : DR_IV_UNISON]);
    else if (gp == GP_WAVE) {                    /* on a wave: its name; between two: "Tri/Saw" */
        int x = v * 3, i = (x + 2) / 100, at = x - 100 * i <= 2;   /* within 2 of a wave: it, as the engine */
        if (at) {
            copy_s(b, WAVE[i]);
        } else {
            copy_s(b, WAVE_S[i]);
            b[3] = '/';
            copy_s(b + 4, WAVE_S[i + 1]);
        }
    } else if (gp == GP_OLFO || gp == GP_FLFO)
        copy_s(b, TAP[(unsigned)v < 4u ? v : 0]);
    else if (gp == GP_FLFO_DEST)
        copy_s(b, v ? "Reso" : "Cutoff");
    else if (gp == GP_OLFO_DEST)
        copy_s(b, v ? "X-Wave" : "Pitch");
    else if (i == P_LFO_W1)
        copy_s(b, DR_LFO_W1_NAME[(unsigned)v < DR_LFO_NSHAPES ? v : 0]);
    else if (i == P_LFO_W2)
        copy_s(b, DR_LFO_W2_NAME[(unsigned)v < DR_LFO_NSHAPES ? v : 0]);
    else if (i == P_LFO_RATE)
        rate_text(v, b);
    else if (i == P_PULSE_DEPTH) {               /* how far it dips: "-15dB", or "silent" */
        if (v >= 100)
            copy_s(b, "silent");
        else {
            int db = (int)((float)v * (30.0f / 99.0f) + 0.5f);
            if (db)
                *b++ = '-';
            itoa_s(db, b);
            while (*b)
                b++;
            copy_s(b, "dB");
        }
    } else if (i == P_PULSE_RATE) {                /* beats a second; slow, a beat's length ("33s") */
        float hz = pulse_hz(v);
        if (hz < 0.1f)
            secs_text(1.0f / hz, b);
        else
            hz_text(hz, b);
    }
    else if (i == P_REV_TYPE)
        copy_s(b, DR_REV_NAME[(unsigned)v < DR_NREV ? v : 0]);
    else if (i == P_DLY_TYPE)
        copy_s(b, DR_DLY_NAME[(unsigned)v < DR_NDLY ? v : DR_DLY_TAPE]);
    else if (i == P_DLY_ROUTE)
        copy_s(b, DR_ROUTE_NAME[(unsigned)v < DR_NROUTE ? v : 0]);
    else if (i == P_SUBW_0 || i == P_SUBW_1)
        copy_s(b, DR_SUBW_NAME[(unsigned)v < DR_NSUBW ? v : 0]);
    else if (i == P_TUNING)
        copy_s(b, DR_TUNING_NAME[(unsigned)v < DR_NTUNING ? v : 0]);
    else if (i == P_CLK_SYNC)
        copy_s(b, v ? "On" : "Off");
    else if (i == P_TUNE) {                   /* A in Hz: "432Hz", "432.5Hz" */
        const int d = 4400 + v;
        itoa_s(d / 10, b);
        while (*b)
            b++;
        if (d % 10) {
            *b++ = '.';
            *b++ = (char)('0' + d % 10);
        }
        copy_s(b, "Hz");
    }
    else if (i == P_PULSE_DIV)
        copy_s(b, DR_DIV_NAME[(unsigned)v < DR_NDIV ? v : 2]);
    else if (i == P_LFO_DIV)
        copy_s(b, DR_LDIV_NAME[(unsigned)v < DR_NLDIV ? v : 3]);
    else if (i == P_DLY_NOTE)
        copy_s(b, DR_NOTE_NAME[(unsigned)v < DR_NNOTE ? v : 5]);
    else if (i == P_SCENE_BARS)
        copy_s(b, DR_BARS_NAME[(unsigned)v < DR_NBARS ? v : 2]);
    else if (i == P_PULSE_SHAPE) {               /* "gate", "pulse 50", "even", "ramp 40": named on both sides */
        if (v == 0) {
            copy_s(b, "even");
        } else if (v <= -100) {
            copy_s(b, "gate");
        } else if (v < 0) {
            copy_s(b, "pulse ");
            itoa_s(-v, b + 6);
        } else {
            copy_s(b, "ramp ");
            itoa_s(v, b + 5);
        }
    }
    else if (i == P_WSCALE)
        copy_s(b, DR_WSCALE_NAME[(unsigned)v < DR_NWSCALE ? v : 0]);
    else if (i == P_WANDER) {                    /* "off", "25-30s", "4.1-7.6s", "0.5-2.0s" */
        float lo, hi;
        char *q = b;
        if (v <= 0) {
            copy_s(b, "off");
        } else {
            int k;
            wander_gap(v, &lo, &hi);
            for (k = 0; k < 2; k++) {
                float x = k ? hi : lo;
                if (x >= 9.95f) {
                    itoa_s((int)(x + 0.5f), q);
                } else {
                    int t = (int)(x * 10.0f + 0.5f);
                    itoa_s(t / 10, q);
                    while (*q)
                        q++;
                    *q++ = '.';
                    *q++ = (char)('0' + t % 10);
                    *q = 0;
                }
                while (*q)
                    q++;
                *q++ = k ? 's' : '-';
                *q = 0;
            }
        }
    }
    else if (i == P_SHIFT_MOVE) {                /* "5th up", "+340c", "none" */
        int c = v - DR_SHIFT_MID;
        if (c == 700 || c == -700 || c == 500 || c == -500)
            copy_s(b, c == 700 ? "5th up" : c == -700 ? "5th down" : c == 500 ? "4th up" : "4th down");
        else if (c == 0)
            copy_s(b, "none");
        else {
            char *q = b;
            if (c > 0)
                *q++ = '+';
            itoa_s(c, q);
            while (*q)
                q++;
            *q++ = 'c';
            *q = 0;
        }
    }
    else if (i == P_REV_LEN) {                   /* "4.4s", "Inf" */
        if (v >= 100)
            copy_s(b, "Inf");
        else
            secs_text(0.3f * fm_exp2f((float)v * 0.070607f), b);
    }
    else if (i == P_DLY_LFO || i == P_LFO_RMOD_SRC)
        copy_s(b, TAP[(unsigned)v < 4u ? v : 1]);
    else if (i == P_MORPH || i == P_FADE || i == P_SCENE_T) {
        /* a time: "0.62s", "4.2s", "25s", "2m30" */
        float t = dr_time_s(i, v);
        secs_text(t, b);
    } else if (i == P_GLIDE) {                     /* "Off", "2.5s": 0 .. 10 s, quadratic (QA 2026-10-20: it showed "50") */
        if (!v)
            copy_s(b, "Off");
        else
            secs_text(10.0f * (float)v * (float)v * 0.0001f, b);
    } else if (i == P_DLY_TIME) {                  /* "177ms"; "1.46s" from a second */
        float ms = 70.0f * fm_exp2f((float)v * 0.026845f);
        if (ms >= 999.5f) {
            int c = (int)(ms * 0.1f + 0.5f);       /* hundredths of a second */
            itoa_s(c / 100, b);
            while (*b)
                b++;
            *b++ = '.';
            *b++ = (char)('0' + c / 10 % 10);
            *b++ = (char)('0' + c % 10);
            copy_s(b, "s");
        } else {
            itoa_s((int)(ms + 0.5f), b);
            while (*b)
                b++;
            copy_s(b, "ms");
        }
    }
    else if (gp == GP_NCOLOR) {                  /* "White", "Pink 40", "Pink" */
        if (v <= 0 || v >= 100)
            copy_s(b, v > 0 ? "Pink" : "White");
        else {
            copy_s(b, "Pink ");
            itoa_s(v, b + 5);
        }
    }
    else if (gp == GP_PITCH)
        pitch_text(v, b);
    else if (gp == GP_CUTOFF || gp == GP_RESO) {   /* 0..1000 shown 0..100: "70", "70.5" between */
        itoa_s(v / 10, b);
        if (v % 10) {
            while (*b)
                b++;
            *b++ = '.';
            *b++ = (char)('0' + v % 10);
            *b = 0;
        }
    }
    else if (i == P_MOVE) {                      /* "100%": the depths as set */
        itoa_s(v * 2, b);
        while (*b)
            b++;
        copy_s(b, "%");
    } else if (i == P_II_OUT)
        copy_s(b, v == 3 ? "Both out" : v == 2 ? "I out" : v ? "Out" : "In");
    else if (i == P_SPEAKER) {                   /* "off", "120Hz" */
        if (!v)
            copy_s(b, "Off");
        else {
            itoa_s((int)(40.0f * fm_exp2f((float)v * 0.0258496f) + 0.5f), b);
            while (*b)
                b++;
            copy_s(b, "Hz");
        }
    } else if ((i == P_PAD_VIB || i == P_PAD_VRATE || i == P_PAD_DRIFT) && v < 0) {
        copy_s(b, "Sound");                      /* (the pad's kind's) */
    } else if (i == P_PAD_VIB || i == P_PAD_DRIFT) {   /* "8c" */
        itoa_s(v, b);
        while (*b)
            b++;
        copy_s(b, "c");
    } else if (i == P_PAD_VRATE || i == P_LEAD_VRATE) {   /* "5.2Hz" */
        itoa_s(v / 10, b);
        while (*b)
            b++;
        *b++ = '.';
        *b++ = (char)('0' + v % 10);
        copy_s(b, "Hz");
    } else if (i == P_PAD_FIG) {                 /* "Off", "Rock" */
        static const char *const FIG[DR_OST_N + 1] = {"Off", "Rock", "Rock light", "Triplets", "Turns", "Neighbour"};
        copy_s(b, FIG[v < 0 ? 0 : v > DR_OST_N ? DR_OST_N : v]);
    } else if (i == P_PAD_FDIV) {                /* "1/8T" */
        static const char *const DIV[DR_ARP_NDIV] = {"1/4", "1/8", "1/8T", "1/16"};
        copy_s(b, DIV[v < 0 ? 0 : v >= DR_ARP_NDIV ? DR_ARP_NDIV - 1 : v]);
    } else if (i == P_PAD_UNI) {
        copy_s(b, v == 2 ? "Lead, back" : v ? "Lead" : "Off");
    } else if (i == P_LEAD_FLFO || i == P_ARP_FLFO) {   /* "+12st" */
        if (v > 0)
            *b++ = '+';
        itoa_s(v, b);
        while (*b)
            b++;
        copy_s(b, "st");
    } else if ((i >= P_PAD_DLY && i <= P_ARP_REV) || i == P_ARP_PLUCK || i == P_PAD_FLFO) {   /* "100%" */
        itoa_s(v, b);
        while (*b)
            b++;
        copy_s(b, "%");
    } else if (i == P_ARP_ATT) {                 /* "3ms" .. "300ms" */
        itoa_s((int)(3.0f * fm_exp2f((float)v * 0.0664386f) + 0.5f), b);
        while (*b)
            b++;
        copy_s(b, "ms");
    } else if ((i >= P_PAD_ATT && i <= P_LEAD_ATT) || i == P_LEAD_REL) {   /* "Snap" (its time; the lead's Sound's),
                                                                            * "x0.50", "x2.83" */
        if (!v)
            copy_s(b, i >= P_LEAD_ATT ? "Sound" : "Snap");
        else {
            const int c = (int)(100.0f * fm_exp2f((float)v * 0.02f) + 0.5f);
            *b++ = 'x';
            itoa_s(c / 100, b);
            while (*b)
                b++;
            *b++ = '.';
            *b++ = (char)('0' + c / 10 % 10);
            *b++ = (char)('0' + c % 10);
            *b = 0;
        }
    } else if (gp == GP_SUBOCT)
        copy_s(b, v == 6 ? "-4 oct" : v == 5 ? "-3 oct" : v == 4 ? "1/5" : v == 3 ? "1/3" : v == 2 ? "-2 oct" : "-1 oct");
    else {
        if ((i == P_PLINK_OFF || i == P_DLY_LFO_DEPTH || i == P_LFO_RMOD || gp == GP_OLFO_DEPTH || gp == GP_FLFO_DEPTH) && v > 0)
            *b++ = '+';
        itoa_s(v, b);
    }
}

/* -------------------------------------------------------------- commands --- */
enum { C_SET, C_PLAY, C_VOICE, C_PANIC, C_SLIDE, C_LFO_RESET, C_PSLIDE, C_SEED, C_DUCK, C_GEST, C_CHORD, C_CHORD_GO, C_LEAD, C_PAD, C_ARP, C_MIX, C_EXPR };
/* a load (boot, project_apply) posts every value at once, before the render drains any: the queue holds
 * them all (at 64 the last values of a saved sound were dropped at start-up, the macros among them; at 128 a test
 * setting the pad's 48 voices lost a third of them) */
#define QN 256u
typedef char qn_holds_a_load[DR_NPARAMS + 16 <= QN ? 1 : -1];
static uint32_t q[QN];
static volatile uint32_t q_w, q_r;
static void post(uint32_t c, int a, int b)
{
    uint32_t w = q_w;
    if (w - q_r >= QN)
        return;                                   /* full: dropped (never: a load is DR_NPARAMS) */
    q[w % QN] = c << 24 | ((uint32_t)a & 0xFFu) << 16 | ((uint32_t)b & 0xFFFFu);
    BARRIER();
    q_w = w + 1;
}
void dr_set(int p, int v) { post(C_SET, p, v); }
void dr_play(int on) { post(C_PLAY, on, 0); }
void dr_voice(int g, int on) { post(C_VOICE, g, on); }
void dr_panic(void) { post(C_PANIC, 0, 0); }
void dr_duck(int on) { post(C_DUCK, on, 0); }
void dr_slide(int g, int ms) { post(C_SLIDE, g, ms); }
void dr_pslide(int param, int ms) { post(C_PSLIDE, param, ms); }
void dr_lfo_reset(void) { post(C_LFO_RESET, 0, 0); }
void dr_seed(uint32_t s) { post(C_SEED, (int)(s >> 16 & 0xFFu), (int)(s & 0xFFFFu)); }
void dr_gesture(int g, int amt) { post(C_GEST, g, amt); }
void dr_chord(int g, int main_c, int iv_c, int pon)
{
    if (g < 0 || g >= DR_NGROUPS)
        return;
    post(C_CHORD, g * 4 + 0, main_c);
    post(C_CHORD, g * 4 + 1, iv_c);
    post(C_CHORD, g * 4 + 2, pon);
}
void dr_chord_go(int on, int snap) { post(C_CHORD_GO, snap < 0 ? 0 : snap > 100 ? 100 : snap, on); }
void dr_pad_sec(int k, int note_c)
{
    if (k >= 0 && k < DR_PAD_NSEC)
        post(C_CHORD, 8 + k, note_c < 0 ? 0 : note_c > 12700 ? 12700 : note_c);
}
void dr_chord_rest(int snap, int bass)       /* (go's: 2 a rest, 3 one keeping the bass) */
{
    post(C_CHORD_GO, snap < 0 ? 0 : snap > 100 ? 100 : snap, bass ? 3 : 2);
}
void dr_lead(int note_c, int gate) { post(C_LEAD, gate ? 1 : 0, note_c); }
void dr_lead_kind(int kind) { post(C_LEAD, 2, kind < 0 || kind >= DR_LEAD_KINDS ? 0 : kind); }
void dr_lead_press(int p) { post(C_LEAD, 3, p < 0 ? 0 : p > 127 ? 127 : p); }
void dr_mix(int what, int db)
{
    if (what >= 0 && what < 4)
        post(C_MIX, what, db < -31 ? -31 : db > 6 ? 6 : db);
}
void dr_lead_set(int what, int v)
{
    if (what >= 0 && what < 3)
        post(C_LEAD, 4 + what, v < 0 ? 0 : v > (what ? 200 : 1000) ? (what ? 200 : 1000) : v);
}
void dr_arp(int on) { post(C_ARP, 255, on ? 1 : 0); }
void dr_expr(int part, int v) { post(C_EXPR, part ? 1 : 0, v < -100 ? -100 : v > 100 ? 100 : v); }
void dr_arp_set(int what, int v) { post(C_ARP, what >= 0 && what < 9 ? what : 3, v); }
/* the pad path's (C_PAD: a = voice * 4 + what, or PAD_G + what for the whole path) */
#define PAD_G (4 * DR_PAD_N)
void dr_pad_voice(int i, int note_c, int pan, int level)
{
    if (i < 0 || i >= DR_PAD_N)
        return;
    post(C_PAD, i * 4 + 0, note_c);
    post(C_PAD, i * 4 + 1, pan < -100 ? -100 : pan > 100 ? 100 : pan);
    post(C_PAD, i * 4 + 2, level < 0 ? 0 : level > 100 ? 100 : level);
}
void dr_pad_wave(int i, int wave)
{
    if (i >= 0 && i < DR_PAD_N)
        post(C_PAD, i * 4 + 3, wave < DR_SINE ? DR_SINE : wave > DR_SAW ? DR_SAW : wave);
}
void dr_pad_kind(int kind) { post(C_PAD, PAD_G + 4, kind < 0 || kind >= DR_PAD_KINDS ? 0 : kind); }
void dr_pad_env(int attack_ms, int release_ms)
{
    post(C_PAD, PAD_G + 0, attack_ms < 1 ? 1 : attack_ms > 30000 ? 30000 : attack_ms);
    post(C_PAD, PAD_G + 1, release_ms < 1 ? 1 : release_ms > 30000 ? 30000 : release_ms);
}
void dr_pad_filter(int cutoff_c, int reso)
{
    post(C_PAD, PAD_G + 2, cutoff_c);
    post(C_PAD, PAD_G + 3, reso < 0 ? 0 : reso > 100 ? 100 : reso);
}

/* ----------------------------------------------------------------- state --- */
volatile float dr_level[DR_NGROUPS];
volatile float dr_fade;
volatile float dr_duck_level = 1.0f;
volatile float dr_tail;
static float duck = 1.0f, duck_to = 1.0f;     /* the dip around a save while playing (ui.c) */
volatile float dr_pitch[DR_NGROUPS];

/* NOISE's colour: white noise through six gentle shelves (a one-pole low-pass at 10, 40, 160, 640, 2560, 10240
 * Hz, two octaves apart, each with g of its input added back: y = lp + g (x - lp)). The highs of each shelf
 * are g as loud, so g = 1 is white, 1/2 drops 6 dB every two octaves (pink, -3 dB/oct); g = 2^(-2 c), c 0
 * white .. 1/2 pink, the slopes between only as the Colour switch crossfades. Then a low cut (~25 Hz) */
#define NZ_N 6
static const float NZ_A[NZ_N] = {0.0014237f, 0.0056828f, 0.0225383f, 0.0871508f, 0.3056216f, 0.7675204f};
#define NZ_HP 0.0035554f
/* ... and its loudness made up: halfway (in dB) between the same total power and the same power over
 * 100 Hz .. 10 kHz; log2 of the gain, a cubic in c fitted within 0.2 dB (1.2x at white). NZ_RMS: white's
 * level, near the oscillators' own (a saw and its partner: ~0.5); NZ_TOP: the noise at 100, as loud as they are (Evan,
 * 2026-10-18: noise set on its own, as a Moog's mixer; it was 6 dB under) */
static float nz_gain(float c) { return fm_exp2f(0.2726416f + c * (9.6516356f + c * (-2.2130652f - 1.0846857f * c))); }
#define NZ_RMS 0.45f
#define NZ_TOP 1.0f

typedef struct {
    float pitch;                                  /* MIDI note, fractional: where the glide is now */
    float ps1, ps2;                               /* the pitch smoothed twice: what sounds */
    float lofs, lslide;                           /* PITCH LINK: the offset (semitones), its slide a tick */
    uint8_t linked;                               /* PITCH LINK was on last tick */
    uint16_t sc_n, sc_dec, sc_cnt, sc_wait;       /* the scope: points taken, a point every sc_dec samples */
    uint16_t sc_arm;                              /* ... samples armed without a cycle starting */
    uint32_t sc_t0;                               /* ... the sample it started on (sc_clk) */
    float sc_ci;                                  /* ... the cycles a sample then */
    float slide;                                  /* semitones a control tick toward the pitch; 0: there */
    float st;                                     /* where the slide is: the Glide follows it */
    uint16_t slide_ms;                            /* dr_slide: the next pitch change's slide, ms */
    float ph, pph, sph;                           /* main, partner, sub phases (turns) */
    float drift[2], dtarget[2];                   /* main and partner drift, -1..1 */
    uint32_t dcount;
    float cut;                                    /* smoothed cutoff, octaves over 1 Hz */
    float ic1, ic2;                               /* filter states */
    float bc;                                     /* the bass makeup's low-pass state */
    float du, dF;                                 /* the DRIVE's antialiasing: its last input, sat_F of it */
    float gf, gtarget;                            /* the voice's fade, 0..1 */
    float lv;                                     /* the level (with the Crossfade), smoothed */
    float peak;
    float pl, pr;                                 /* the pan's gains where the last block ended (Stereo) */
    /* MORPH: where each switch's change has got to, moving to its setting over the Morph time */
    float wm[3];                                  /* the filter mode's weights: LP, BP, HP */
    float hx;                                     /* Bright's high-pass: how far it has risen, 0..1 (gliding) */
    float hs1, hs2;                               /* ... its two one-poles' states (12 dB an octave) */
    float pg;                                     /* the partner's gain, 0..1 */
    float pm, lm, pe;                             /* Thickness: the partner's share left and the drone's (gliding);
                                                   * the partner's gain heard, pg x pm */
    float ig;                                     /* a gesture's interval for the partner coming or going: its gain */
    float ov;                                     /* ... or a gesture's own (semitones; CHORD), when ovon */
    int ovon;
    float ivs;                                    /* the partner's interval on the Tuning, gliding (dr_partner_semi) */
    int ivi;                                      /* ... the interval it's for (-1: none yet) */
    float sg, sdiv;                               /* the sub's swap: its gain (down, swap, up), the octave */
    uint8_t sw;                                   /* ... and its wave (P_SUBW_*, swapped as the octave is) */
    float sy;                                     /* hard sync's swap (drone II): its gain */
    uint8_t sync;                                 /* hard sync as it sounds now */
    float sync_next;                              /* the sync BLEP's second half, for the next sample */
    float jit;                                    /* CHARACTER: the pitch's fast jitter, -1..1 */
    float rlp, dcx, dcy;                          /* ... its rounding low-pass; its DC blocker's states */
    uint32_t ns;                                  /* ... its noise */
    uint32_t nn;                                  /* NOISE: its generator */
    float nz[NZ_N], nh;                           /* ... its colour's shelves, its low cut */
    float nc;                                     /* ... its colour, 0 white .. 1 pink (the switch, crossfading) */
    float fbh;                                    /* FEEDBACK: its low cut's state */
    float fbe, fsh, fsc, fse;                     /* SING: the loop's level (~3 Hz); SNARL: its lows' state (~10 Hz), the
                                                   * limited bend's mean, its level (~3 Hz) */
    float wn[4], wt[4];                           /* DRIFT's wanders (cutoff, X-WAVE, level, detune): now, aim */
    uint32_t wc[4];                               /* ... ticks until each picks a new aim */
    float xm;                                     /* cross-mod (drone II), 0..1 */
    float xs;                                     /* SNARL (v0.3, Cross-mod's fourth): how far in, 0..1 */
    float xp, xh, xc;                             /* CROSS-FM (v0.3): how far in, 0..1; the other's sound's low part;
                                                   * the limited sound's mean */
    /* the chord layer (dr_chord): while con, the main oscillator plays cp, not the Pitch; while cia, the partner's
     * interval is civ, gliding to civt (or, con off, back to its own) by civr a tick; its gain to cpon by cpgs */
    uint8_t con, cia, cpon;
    float cp, civ, civt, civr, cpgs;
    uint8_t rt[2], rp[2];                         /* the LFO routes (osc, filter): the tap now, the one before */
    float rw[2];                                  /* ... from the one before to now, 0..1 */
    float dw[2];                                  /* their destinations: osc 0 pitch .. 1 X-WAVE, filter 0
                                                   * cutoff .. 1 resonance */
} grp_t;

static int16_t par[DR_NPARAMS];                   /* the values heard: the sound's own plus the macros' offsets */
static int16_t base[DR_NPARAMS];                  /* the sound's own values (dr_set) */
static float gam[DR_NGEST];                       /* the gestures' amounts now, 0..1 (dr_gesture) */
static uint8_t mac_dirty;                         /* an amount or a depth changed: the offsets again */
static int16_t moff[DR_NPARAMS];                  /* the macros' offset on each value now (MOFF_ON: a switch on) */
#define MOFF_ON 0x7FFF
/* TICK: the sub's own rate, a drone's (p): TICKD sinks it from its octave under 20 Hz into sparse beats (2^-7 of the
 * drone), TICKU speeds the beats up (to 2^-3): the press is the beat rate */
static float tick_d[DR_NGROUPS], tick_u[DR_NGROUPS];
/* CHORD: a partner's interval from Wander's scale (P_WSCALE), built on drone I, just: d 1 drone I's partner, d 2 drone
 * II's; spread open, one of CHORD_V's voicings each press (never the same twice): each partner's chord tone (0 the
 * root, 1 the third, 2 the top note, 3 the fifth) and how many octaves up */
static float chord_t[DR_NGROUPS];
static int chord_on[DR_NGROUPS];
/* the chord layer: each drone's notes as sent (dr_chord: the main note, MIDI x 100; the partner's interval, cents;
 * the partner on), taken up together by dr_chord_go, as Snap says (snap_ms): the drones always glide there, never
 * starting new notes (the pad's changes are the pad's). ch_pa: back in after a rest, over ch_pat (0 .. 1; ch_pa0
 * where the block began); ch_pr: Snap's pad part cutting the effects' tails over ch_brel (1 .. 0), by ch_k */
static int16_t chs_main[DR_NGROUPS], chs_iv[DR_NGROUPS];
static int16_t chs_sec[DR_PAD_NSEC];            /* (Bowed) a section's own note (cents), 0 the chord's: dr_pad_sec */
static uint8_t chs_pon[DR_NGROUPS], ch_on;
static float ch_ms, ch_pa = 1.0f, ch_pa0 = 1.0f, ch_pat = 0.15f, ch_brel = 0.5f, ch_pr, ch_k;
/* DIP (dr_chord_dip): the drones' level through a change's glide, down to 1 - ch_dip at its middle and back by its
 * end, smoothly (a raised cosine); ch_dp how far through (0 .. 1), ch_dr a sample's step, ch_dg the level now
 * (ch_dg0 where the block began). A bass that carries on doesn't dip */
static float ch_dip, ch_dp = 1.0f, ch_dr, ch_dg = 1.0f, ch_dg0 = 1.0f;
void dr_chord_dip(int pct) { ch_dip = (float)(pct < 0 ? 0 : pct > 100 ? 100 : pct) * 0.01f; }
static const uint8_t CHORD_V[5][4] = {{1, 1, 2, 1}, {1, 1, 2, 2}, {0, 1, 1, 2}, {2, 1, 1, 2}, {3, 1, 1, 2}};
static int chord_vi;
/* A scale's note on the Tuning (Evan, 2026-10-30): its interval over drone I, semitones; cur as on 12-tone, j its pure
 * size (cents). 12-tone and Quarter: as cur (Wander's semitones, Chord's pure intervals). The 12-note Tunings (Just,
 * LMY, Harrison): the same keys, the Tuning's note cur keys over drone I's. The others (19-, 31-, 53-tone, Shruti,
 * Partch, Harmonics): the Tuning's note nearest j over drone I's. From drone I's nearest note on a fixed grid; on a
 * movable one (Just, Shruti) from drone I itself, so pure over it */
static int grid_near_a(int t, int v) { return dr_grid_at(t, dr_grid_k(t, v, 900), 900); }   /* on A */
/* ... and over drone g (Partner and Shift follow the Tuning too, Evan 2026-11-07): from drone g's nearest note, on
 * the grid as Wander's (a movable Tuning still built on drone I) */
float dr_tun_over(int g, float cur, int j)
{
    int t = tun_ok(base[P_TUNING]), p1 = base[DR_GP(0, GP_PITCH)], root, k, g1;
    if (t == DR_TUN_12 || t == DR_TUN_24)
        return cur;
    root = DR_TUN_MOVES(t) ? p1 : 900;
    k = dr_grid_k(t, base[DR_GP(g & 1, GP_PITCH)], root);
    g1 = dr_grid_at(t, k, root);
    if (dr_tun_n(t) == 12)
        return (float)(dr_grid_at(t, k + (int)fm_floorf(cur + 0.5f), root) - g1) * 0.01f;
    return (float)(dr_grid_at(t, dr_grid_k(t, g1 + j, root), root) - g1) * 0.01f;
}
float dr_tun_iv(float cur, int j) { return dr_tun_over(0, cur, j); }
/* the partner's interval as heard, semitones: on 12-tone and Quarter as picked (tempered or just); on another Tuning
 * the Tuning's interval over drone g, from the interval's pure size (both "+5th" and "+5th just" its fifth) */
static const int16_t IV_J[DR_NINTERVALS] = {-1200, -702, -702, -498, -498, 0, 316, 316, 386, 386, 498, 498, 702, 702,
                                            1200, 1902, 1902};
float dr_partner_semi(int g, int iv)
{
    const int t = tun_ok(base[P_TUNING]);
    iv = (unsigned)iv < DR_NINTERVALS ? iv : DR_IV_UNISON;
    if (t == DR_TUN_12 || t == DR_TUN_24)
        return DR_IV_SEMI[iv];
    return dr_tun_over(g, fm_floorf(DR_IV_SEMI[iv] + 0.5f), IV_J[iv]);
}
DR_FAR_FN(float, dr_partner_semi, (int, int))
/* SHIFT along the Tuning (Evan, 2026-11-07): its knob steps from note to note of the Tuning over drone I (SEL: a cent,
 * off the notes); on a note the move is so many of the Tuning's notes, and each drone moves that many from its own
 * nearest note; off a note, its cents (an older sound's +700c on 19-tone stays 700c) */
static int shift_root(int t, int p1) { return DR_TUN_MOVES(t) ? p1 : 900; }
int dr_shift_on(int t, int p1, int ct)               /* 1: ct (cents) is a note of the Tuning over drone I (p1) */
{
    const int r = shift_root(t, p1), g1 = dr_grid_at(t, dr_grid_k(t, p1, r), r);
    return dr_grid_at(t, dr_grid_k(t, g1 + ct, r), r) == g1 + ct;
}
int dr_shift_step(int t, int p1, int ct, int n)      /* n notes on from ct (to the next note first), within +-700 */
{
    const int r = shift_root(t, p1), g1 = dr_grid_at(t, dr_grid_k(t, p1, r), r);
    int k = dr_grid_k(t, g1 + ct, r), at = dr_grid_at(t, k, r) - g1, v;
    if (n > 0 && at > ct)                            /* off a note: its nearest in the turn's way counts as one */
        n--;
    else if (n < 0 && at < ct)
        n++;
    v = dr_grid_at(t, k + n, r) - g1;
    while (v > 700)
        v = dr_grid_at(t, --k + n, r) - g1;
    while (v < -700)
        v = dr_grid_at(t, ++k + n, r) - g1;
    return v;
}
float dr_shift_semi(int g)
{
    const int t = tun_ok(base[P_TUNING]), p1 = base[DR_GP(0, GP_PITCH)], ct = base[P_SHIFT_MOVE] - DR_SHIFT_MID;
    int r, k1, kt, kg;
    if (t == DR_TUN_12 || t == DR_TUN_24 || !dr_shift_on(t, p1, ct))
        return (float)ct * 0.01f;
    r = shift_root(t, p1);
    k1 = dr_grid_k(t, p1, r);
    kt = dr_grid_k(t, dr_grid_at(t, k1, r) + ct, r);
    kg = dr_grid_k(t, base[DR_GP(g & 1, GP_PITCH)], r);
    return (float)(dr_grid_at(t, kg + kt - k1, r) - dr_grid_at(t, kg, r)) * 0.01f;
}
static const float CHORD_T[DR_NWSCALE][2] = {
    {3.15641f, 10.17596f}, {3.86314f, 8.84359f}, {7.01955f, 12.0f}, {4.0f, 8.0f}, {3.15641f, 8.84359f}, {3.86314f, 9.68826f}};
static float mac_p[DR_NGROUPS];                   /* each drone's pitch move, semitones: Shift's, Wander's, Age's */
static float mac_gp[DR_NGROUPS];                  /* ... the gestures' share (Shift's): the pitch card shows it */
/* FEEDBACK: the finished sound (mono, after the effects), kept for a fixed 256 samples (5.8 ms) and fed
 * back into the drones' filters: a loop of the same length whatever the block size */
#define FB_N 512u
#define DRV_REF 0.6f                              /* DRIVE's make-up: the size it keeps as loud */
#define FB_MAX 0.7f                               /* the loop's gain at 100: strong, not singing (0.9 sang up on a still
                                                   * sound, +5 dB: QA 2026-10-20) */
#define FB_CEIL 0.45f                             /* the most it adds to an oscillator's +-1 (what keeps it bounded) */
static float fb_ring[FB_N];
static uint32_t fb_w;
/* the loop's length, in key (QA 2026-10-20: a fixed 256 samples rang at ~172 Hz, an F over a D chord, and took
 * over): a whole number of drone I's periods, or a period over a whole number, within 256 .. 510 samples (a block
 * is read back, never the one being made), gliding as drone I's pitch moves; and the loudness it adds, measured
 * (the energy fed in against the oscillators'), taken off the output: never louder than without it */
static float fb_d = 300.0f, fb_c = 1.0f, fb_ein, fb_eosc, fb_esn;   /* (fb_esn: Snarl's bend, its power) */
static float spk[2][2];                          /* the speaker low cut's states, left and right */
volatile uint8_t dr_phones;
#define SPK_CUT 61.0f                            /* the speaker's low cut, fixed (2026-10-20: ~120 Hz; P_SPEAKER unused) */
static float spk_x, spk_f;                       /* ... how far it's in (0..1), its knob (the corner) */
/* the HEADPHONE low cut: 12 dB at 12 Hz, under hearing, before the clip (Evan, 2026-11-15: Tick's sub swinging
 * under 1 Hz at low pitches had pinned each side against the clip in turn, the drones squeezed out, one side
 * silent, 51-74 % of the time held lightly; with it, ~1 %). The speaker has its own, above; crossfaded the same way */
#define HP_CUT_HZ 12.0f
static float hpc[2][2], hpc_x;
/* every parameter as it sounds: gliding to its setting. A knob's detent glides over the time until the
 * next is due (dr_pslide, as a pitch's); anything else (a scene's morph, MIDI, a load) over 25 ms. The
 * engine reads the continuous ones from here, so a slow turn is a sweep, never a staircase */
static float pfs[DR_NPARAMS], pfstep[DR_NPARAMS];        /* the value now; its step a sample */
static uint16_t pslide_ms[DR_NPARAMS];
static grp_t grp[DR_NGROUPS];
static float fade, fade_target;
volatile float dr_lfo[2];
volatile float dr_pulse = 1.0f;
volatile float dr_lfo_ph, dr_pulse_ph;
volatile float dr_cut[DR_NGROUPS];
volatile float dr_xw[DR_NGROUPS], dr_reso[DR_NGROUPS];
volatile float dr_fb, dr_snarl;
volatile float dr_scope[DR_NGROUPS][DR_SCOPE_N];
volatile uint32_t dr_scope_t0[DR_NGROUPS];
volatile float dr_scope_ci[DR_NGROUPS];
volatile uint16_t dr_scope_dec[DR_NGROUPS];
static uint32_t sc_clk;                          /* samples rendered: the scopes' common clock */
static float sc_buf[DR_NGROUPS][DR_SCOPE_N];
static float pulse_ph, pulse_g = 1.0f;           /* the pulse: phase over two beats (0..2), its gain */
static float pulse_a;                            /* the pulse coming in / going out (Morph), 0..1 */
static uint8_t dly_rt, dly_rp;                   /* the delay LFO's route: now, the one before (Morph) */
static float dly_rw;
static float lfo_rj[2], lfo_rk;                  /* a restart's jump, eased out over ~120 ms (QA 2026-10-20: locked to
                                                  * the Swell, the filter jumped an octave every bar) */
static int lfo_rnew;                             /* ... a restart to ease, at the next tick */
static float lfo_ph, lfo_s[2];                  /* the LFO's phase (cycles) and its taps, slewed */
static uint32_t lfo_q;                          /* ... its phase in 32 bits (a float lost ~2 % at the slowest rate) */
static int lfo_wc[2], lfo_wp[2];                 /* each tap's shape now, and the one before (Morph) */
static float lfo_wx[2];                          /* ... how far from that one to this, 0..1 */
static void lfo_restart(void);
static float lfo_rnd[3];                         /* the random shapes' levels (below) */
static uint32_t lfo_seed;                        /* ... their generator (dr_init seeds it) */
static float rnd_next(void);
static void morph_snap(int g);
static float morph_s(void);
static uint32_t rng;                             /* DRIFT's and CHARACTER's generator (dr_init seeds it) */

static float rnd(void)                            /* -1..1 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return (float)(int32_t)rng * (1.0f / 2147483648.0f);
}

static float fade_rate(void)                      /* per sample: 0.05 s * 1200^(v/100) for a full fade */
{
    float s = dr_time_s(P_FADE, par[P_FADE]);
    return 1.0f / (s * DR_SR);
}

static void fx_clear(void);                      /* drone_fx.c, included below */
static void macro_reset(void);                   /* the macros' moves at rest (below) */

/* a rest (dr_chord_rest): the chord's notes released (cr.g, 1 .. 0, cr.g0 where the block began, cr.gr a sample's
 * step), the next notes (sent before it) taken up once they're quiet, so the change lands near them (cr.rp: not yet) */
static struct {
    float g, g0, gr, q0, q;                      /* q: the attack times the rest's */
    float b0, b;                                 /* the bass's level, the block's start and end */
    uint8_t rest, rp;
    uint8_t bk, bkr;                             /* the bass carries on: through a pad's change (the same note), a rest */
} cr = {1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0};
#define CH_REST_TAKE 0.3f                        /* how quiet before the notes move to the next chord */
#define CH_REST_GLIDE 300.0f                     /* ... and over how long, ms */
/* THE LEAD (to play over the progression): one note at a time, two or three oscillators, each through its own gentle
 * low-pass that opens as the note swells and settles; held notes glide into each other (~70 ms), and a vibrato grows
 * in. A key's pressure opens the filters further and deepens the vibrato. Its kind is a Preset's (dr_lead_kind, as
 * the pad's); how long its glide, how deep its vibrato and how much the pressure does are the player's (the Lead
 * page: dr_lead_set) */
#define LD_LVL 0.25f
#define LD_N 3
#define LD_XF 1.2f                               /* the expression's on its filters, octaves either way */
typedef struct {
    uint8_t n, wave[LD_N];
    float det[LD_N], gl[LD_N], gr[LD_N];        /* each oscillator: semitones from the note, its gains left, right */
    float f0, fenv, k, att, rel, vib, vin;      /* the cutoff at C4 (Hz), the swell's octaves, 1 / Q; attack, release
                                                 * (s); the vibrato (semitones) and how long it takes to grow in (s) */
    float lvl;
} ldkind_t;
static const ldkind_t LD_KIND[DR_LEAD_KINDS] = {
    /* 0: SWELL (P1's): two saws 7 cents apart, one to each side, brassy as the filter swells */
    {2, {DR_SAW, DR_SAW, 0}, {-0.07f, 0.07f, 0.0f}, {0.8f, 0.2f, 0.0f}, {0.2f, 0.8f, 0.0f}, 420.0f, 2.7f, 1.25f, 0.1f,
     0.45f, 0.13f, 0.9f, 1.0f},
    /* 1: GLASS (Wide's): two saws 12 cents apart at the far sides and a triangle an octave up in the middle; brighter,
     * a shorter swell, a longer release */
    {3, {DR_SAW, DR_SAW, DR_TRI}, {-0.12f, 0.12f, 12.0f}, {0.95f, 0.05f, 0.5f}, {0.05f, 0.95f, 0.5f}, 700.0f, 1.6f,
     1.1f, 0.06f, 0.8f, 0.1f, 1.2f, 0.45f},
    /* 2: REED (Felt's): a triangle with a sine an octave over it, soft and slow to speak, the vibrato sooner */
    {2, {DR_TRI, DR_SINE, 0}, {0.0f, 12.0f, 0.0f}, {0.6f, 0.3f, 0.0f}, {0.4f, 0.5f, 0.0f}, 500.0f, 1.2f, 0.9f, 0.18f,
     0.6f, 0.18f, 0.5f, 0.64f},
};
typedef struct {
    float note, pitch, amp, fpk, fenv, vib, vph, ph[LD_N], ic1[LD_N], ic2[LD_N];
    float press, prt;                           /* the key's pressure 0 .. 1, gliding to prt */
    float ia, ir;                               /* its Attack, Release (1 / s): its Sound's x P_LEAD_ATT, _REL, set
                                                 * before the hand-over */
    float vhz, fl;                              /* its vibrato's rate (Hz), the LFO on its filter now (octaves): the same */
    float x;                                    /* the expression on it, -1 .. 1 (ALGORITHM: pad_follow): the same */
    int gate, kind;
} ld_t;
static ld_t ld __attribute__((aligned(32)));   /* the pad path's (dr_pad_run): written by the core that renders it,
                                                * by this one only while no block is handed over (drain) */
/* THE MIX (the Mix page, dr_mix): each layer's level over its own, gliding there over ~50 ms a block at a time (the
 * drones' within the block too); 1 exactly when untouched, so nothing changes until it's turned */
enum { MX_DRONES, MX_PAD, MX_LEAD, MX_ARP, MX_N };
static float mx_t[MX_N] = {1.0f, 1.0f, 1.0f, 1.0f}, mx[MX_N] = {1.0f, 1.0f, 1.0f, 1.0f};
static float ld_glk = 1.0f / 0.07f, ld_vibk = 1.0f, ld_presk = 1.0f;   /* the player's (the Lead page, dr_lead_set):
                                                * 1 / the glide (s), the vibrato's and the pressure's share */
/* THE ARP: the chord's tones in the octave over the bass, one at a time in a pattern, each a plucked note (a quick
 * attack, a decay as long as Length says, a low-pass closing with it, a little quieter up high) on four voices in
 * turn, so tails overlap; the steps on
 * the beat, the arp's own tempo or a MIDI clock's. It plays while a chord sounds (not through a rest; a step that
 * falls in the short rest between two chords plays as the next one comes). Its wave is the pad's kind's (Saws a saw,
 * Wide saws a saw, Felt a triangle) unless a Preset sets its own sound (dr_arp_set). In the pad path, after the
 * pad's filter and chorus; set here (drain, arp_follow) before the hand-over, rendered by the core that renders the
 * pad path */
#define AR_N 4
#define AR_LMAX 8                                /* the most tones in a run: four, over two octaves */
#define AR_LVL 0.5f                              /* a note at its peak; less as the tails overlap (arp_follow) */
static const uint8_t AR_DIV[DR_ARP_NDIV] = {1, 2, 3, 4};   /* steps a beat: 1/4, 1/8, 1/8T, 1/16 */
static const uint8_t AR_WAVE[DR_PAD_KINDS] = {DR_SAW, DR_SAW, DR_TRI, DR_SAW, DR_SAW};   /* the pad's kind's, unless a Preset says (ar.wv) */
static const float AR_G[4] = {0.5f, 0.5f, 1.0f, 0.7f};   /* each wave's (the triangle through the same filter: 6 dB
                                                 * louder than the saw; the sine as loud; the square 3 dB) */
typedef struct {
    float ph, inc, env, amp, s1, s2, gl, gr, note, kg;   /* kg: the note's gain (lower up high) */
} arv_t;
static struct {
    arv_t v[AR_N];
    float ph, inc;                              /* the step's phase (0 .. 1) at the block's start, a sample's step */
    float note[4], dec, g;                      /* the tones (ascending, MIDI); a note's decay per second; the level */
    float last;                                 /* the last note played (MIDI): a new chord goes on from it */
    float bright, shift, lg;                    /* a Preset's: octaves on the filter, the register (semitones), gain */
    float ia, pk;                               /* its Attack (1 / s) and Pluck (octaves), set before the hand-over */
    float fl;                                   /* the LFO on its filter now (octaves): the same */
    uint32_t step, rnd;
    uint8_t on, play, nn, pat, div, bpm, len, next, live, wave, hl;   /* hl: last holds a note */
    uint8_t triad, rest, pend;                  /* rest: a rest between two chords; pend: a step fell in it */
    int8_t wv;                                  /* a Preset's wave, -1 the pad's kind's */
} ar __attribute__((aligned(32))) = {.bpm = 90, .div = 1, .len = 40, .rnd = 12345u, .lg = 1.0f, .wv = -1};
/* THE PAD PATH'S VOICES (drone.h): set by drain, the rest by the core that renders them. pv_live: how many sound,
 * as the last block left them (or a level just set), read here at the next block's start */
#ifndef PV_GAIN
#define PV_GAIN 0.2f                          /* a voice at level 100, before its pan */
#endif
typedef struct {
    float ph, note, gl, gr, lvl, amp;           /* gl, gr: the pan's gains; lvl: the level it goes to */
    float nt, ns;                               /* a glide: the note it goes to, semitones a second (0: there) */
    float dr, dv;                               /* its drift (pv_mod): the wander, the noise it follows (cents / drift) */
    float vph, vo, sc;                          /* its vibrato's phase, its onset (< 0: not yet), its scoop (cents) */
    float fb0, fb1, pk;                         /* feedback FM's last two outputs (a bowed one's: its corner's two
                                                 * one-poles); the level it came in at */
    float fa, fb;                               /* a bowed player's lean (its force and its bow's place wandering) */
    float ta, hv, sha;                          /* ... the time since its stroke began (its note came in, < 0: not
                                                 * yet; or its bow turned), how heavily it started (0: a turn), how
                                                 * sharp the stroke goes (cents, 0 not) */
    float tb, xm1, xm2;                         /* ... the time to its bow's next turn; the turn's crossfade (pv_run) */
    float gc, gv, gn0;                          /* ... a new note taken at its turn: the glide's progress (< 0: to come,
                                                 * > 1 none), its rate (1 / s), the note it left */
    float od, tn, ac, kl, k0;                           /* (life) its offset from the section's middle (cents), the time since
                                                 * its note, an accent (a stroke a bit strong, dead on, senza vibrato) */
    float cinc, cb, ckc, clv;                   /* ... its last steering (pv_run), kept mid-stroke: its increment,
                                                 * slip, corner, level */
    int wave;                                   /* DR_SINE .. DR_SAW, PV_FBFM, PV_BOWED */
    uint8_t bg, up;                             /* its section's body (pv_sections: 1 basses .. 4 violins; 0 none);
                                                 * a bowed player's bow going up */
    uint8_t sk, sq;                             /* ... control steps it keeps its steering for; steps it kept it */
    uint8_t cut;                                /* ... 2: let go quickly (a marcato change's old player, pad_chord);
                                                 * 4: its new note a new stroke, at once (pvb_marcato) */
    uint8_t ins, str, pos;                      /* its instrument (PV_VLN .. PV_DB), the string its finger
                                                 * is on (0 lowest), its hand's place (semitones over the open string
                                                 * of its first finger) */
    float tw;                                   /* ... a change's turn: the time from the key to it (its way in) */
    float bp, tl, gx;
    uint8_t xs;                                 /* (a shift onto another string: slid there on the new one) */                           /* ... its bow's place as its stroke began (0 the frog .. 1 the tip,
                                                 * pv_bow_at), its stroke's length (s), its intent now (the movement's,
                                                 * bwt.mv: -1 .. 1) */
    float gs;                                   /* ... a glide's slide: semitones from the note it leaves, then a step
                                                 * to the new one (a shift, its finger sliding); 0 a plain glide */
    float ji, jt;                               /* its just intonation now and the one it drifts to (cents) */
    float fo;                                   /* ... its force under the section's, rising back to it (the pad's
                                                 * unison coming back in from pp; 0 none) */
    float ga, gt, gi, gp, gz1, gz2, gH, gT;     /* the note it left, still sounding a moment (the
                                                 * section's other players not there yet): its level (0 none), the
                                                 * time since, its increment, phase, two one-poles; its hold, the new
                                                 * note's rise */
} pv_t;
static struct {
    pv_t v[DR_PAD_N];
    float att, rel;                             /* per second: 1 / the time */
    float relb;                                 /* ... Bowed's players letting go: the bow lifted (bwt.rlt) */
    float fc, fct, k, s1[2], s2[2];             /* the filter: its cutoff (a note) gliding to fct, 1 / Q, states */
    float fco;                                  /* ... moved by Dark and the LFO (pad_follow), semitones */
    float drift, vib, vhz;                      /* its players' drift, vibrato (cents), its rate (Hz): the kind's or
                                                 * the sound's (pad_follow) */
    float chm, cht, chph, chl;                  /* the chorus (pv_chorus): its mix gliding to cht, the LFO's phase, value */
    uint32_t chw;                               /* ... where the line is written next */
    float bm, bt, bz[4][2][2], hz[2];           /* the body (pv_body): its mix gliding to bt, the peaks' and the
                                                 * high-pass's states */
    uint32_t rnd;                               /* the drift's noise */
    float sz[4][3][2], sf[4][3], sh[4], sn;     /* the Bowed sections' bodies (their peaks', fall's, side's and
                                                 * high-pass's states, pvs_body) and their bows' noise */
    uint32_t nrnd;                              /* ... its source */
    uint8_t sb;                                 /* ... whether the bodies sounded */
    float F, Ft;                                /* ... the bow's force (pp 0.08 .. fff 0.98), gliding to Ft (the
                                                 * expression, pad_follow) */
    float xg, xb;                               /* the expression's: the pad's gain, Strings' bloom (x, 1 none) */
    float sa[2];                                /* ... and air (two one-poles) */
    int live;
} pv __attribute__((aligned(32)));
/* THE PAD'S INSERT, a chorus in the old string machines' way: the pad's two sides summed into one short line, read at
 * two taps a sine LFO moves against each other (3.5 ms +-1.7 ms, 0.5 Hz), one tap added to each side; the sum
 * taken down by a tenth of the mix, so the level holds (within 0.3 dB on Wide and Felt). One line of 256 (5.8 ms,
 * 1 KB) */
#define PV_CH_N 256u
#define PV_CH_D0 (0.0035f * DR_SR)
#define PV_CH_DD (0.0017f * DR_SR)
static float pv_chd[PV_CH_N] __attribute__((aligned(32)));
static uint8_t padc_bank, padc_on;               /* Thickness's pad (pad_chord): the half sounding, whether it plays */
static uint8_t pad_kind;                         /* ... its kind (PAD_KIND, below) */
static void pv_body_init(void);                  /* (the body's peaks: pv_body) */
static void pv_body_zero(void)
{
    int b, c;
    for (b = 0; b < 4; b++)
        for (c = 0; c < 2; c++)
            pv.bz[b][c][0] = pv.bz[b][c][1] = 0.0f;
    pv.hz[0] = pv.hz[1] = 0.0f;
}
static void pvs_zero(void)                       /* the Bowed sections' bodies, still */
{
    float *z = &pv.sz[0][0][0];
    int g;
    for (g = 0; g < (int)(sizeof pv.sz / sizeof(float)); g++)
        z[g] = 0.0f;
    for (g = 0; g < 4; g++)
        pv.sf[g][0] = pv.sf[g][1] = pv.sf[g][2] = pv.sh[g] = 0.0f;
    pv.sn = pv.sa[0] = pv.sa[1] = 0.0f;
}
static void pvt_run(void);
static uint8_t pvt_q;
static void pv_reset(void)
{
    static const pv_t none;
    int i;
    if (pvt_q)                                   /* (a last stage left: run, as it would have been) */
        pvt_run();
    for (i = 0; i < DR_PAD_N; i++) {
        pv.v[i] = none;
        pv.v[i].gl = pv.v[i].gr = 0.70710678f;
        pv.v[i].note = 60.0f;
        pv.v[i].wave = DR_SAW;
    }
    pv.att = 1.0f / 0.3f;
    pv.rel = 1.0f / 1.2f;
    pv.relb = 1.0f / 0.22f;
    pv.fc = pv.fct = 96.0f;                     /* ~2 kHz */
    pv.k = 1.4f;
    pv.s1[0] = pv.s1[1] = pv.s2[0] = pv.s2[1] = 0.0f;
    pv.live = 0;
    pv.chm = pv.cht = pv.chph = pv.chl = 0.0f;
    pv.chw = 0;
    pv.bm = pv.bt = 0.0f;
    pv_body_zero();
    pvs_zero();
    pv.rnd = 0x9e3779b9u;
    pv.nrnd = 0x2545f491u;
    pv.F = pv.Ft = 0.5f;
    pv.xg = pv.xb = 1.0f;
    pad_kind = 0;
    for (i = 0; i < (int)PV_CH_N; i++)
        pv_chd[i] = 0.0f;
    padc_bank = padc_on = 0;
}

void dr_init(void)
{
    int i, g;
    for (i = 0; i < DR_NGEST; i++)
        gam[i] = 0.0f;
    {
        static const ld_t none;
        ld = none;
    }
    pv_reset();
    pv_body_init();
    mac_p[0] = mac_p[1] = mac_gp[0] = mac_gp[1] = 0.0f;
    macro_reset();
    for (i = 0; i < DR_NPARAMS; i++) {
        par[i] = base[i] = PARAMS[i].def;
        moff[i] = 0;
        pfs[i] = (float)par[i];
        pslide_ms[i] = 0;
    }
    for (g = 0; g < DR_NGROUPS; g++) {
        grp_t *v = &grp[g];
        *v = (grp_t){0};
        v->pm = v->lm = 1.0f;
        v->pitch = v->ps1 = v->ps2 = v->st = (float)par[DR_GP(g, GP_PITCH)] * 0.01f;
        v->cut = 4.32192809f + (float)par[DR_GP(g, GP_CUTOFF)] * 0.00981378f;
        v->gf = v->gtarget = g < 2 && DR_OUT(par[P_II_OUT], g) ? 0.0f : 1.0f;   /* a drone out on its own: out */
        v->lv = (float)(par[DR_GP(g, GP_LEVEL)] * par[DR_GP(g, GP_LEVEL)]) * 0.0001f * 0.4f;
        v->ph = 0.25f * (float)g;                  /* not all edges together */
        v->pph = 0.5f + 0.13f * (float)g;
        v->nn = 0x9E3779B9u * (uint32_t)(g + 1);  /* each drone its own noise: two noises, not one twice */
        dr_pitch[g] = v->ps2;
        dr_level[g] = 0.0f;
        morph_snap(g);
    }
    fade = fade_target = 0.0f;
    dr_fade = 0.0f;
    ch_pa = ch_pa0 = 1.0f;                       /* no chord change sounding */
    ch_dp = ch_dg = ch_dg0 = 1.0f;
    ch_pr = 0.0f;
    cr.g = cr.g0 = cr.q = cr.q0 = cr.b = cr.b0 = 1.0f;
    cr.bk = cr.bkr = 0;
    cr.gr = 0.0f;
    cr.rest = cr.rp = 0;
    rng = 0x12345678u;                           /* the random ones from the same start: every init sounds the same */
    lfo_seed = 0x9E3779B9u;
    lfo_ph = lfo_s[0] = lfo_s[1] = 0.0f;
    lfo_rk = 0.0f;
    lfo_rnew = 0;
    lfo_q = 0u;
    lfo_wc[0] = lfo_wp[0] = par[P_LFO_W1];
    lfo_wc[1] = lfo_wp[1] = par[P_LFO_W2];
    lfo_wx[0] = lfo_wx[1] = 1.0f;
    lfo_rnd[0] = rnd_next();
    lfo_rnd[1] = rnd_next();
    lfo_rnd[2] = rnd_next();
    pulse_ph = 0.0f;
    pulse_g = 1.0f;
    pulse_a = 0.0f;
    dly_rt = dly_rp = (uint8_t)par[P_DLY_LFO];
    dly_rw = 1.0f;
    dr_pulse = 1.0f;
    spk_x = dr_phones ? 0.0f : 1.0f;
    spk_f = SPK_CUT;
    hpc_x = dr_phones ? 1.0f : 0.0f;
    hpc[0][0] = hpc[0][1] = hpc[1][0] = hpc[1][1] = 0.0f;
    fx_clear();
    q_r = q_w;
}

/* THE MACROS (v0.2, option D; two performer reviews; staged 2026-10-18 after the macro research). The four gesture
 * keys (D5-G5) play Weight, Shift, Clean, Wash, always the same (Evan, 2026-10-18: you learn where they are), by the
 * UI's swell (gam) times the gesture's full depth (DR_GEST_DEPTH); while one is in, the LFOs ease off what it moves.
 * Two slow states on knobs: AGE (Life) and WANDER (Moves).
 * The sound's own values (base) stay as they are; what's heard is base + the sum, clamped to each value's range.
 * Each move comes in over its own part of the macro's way in (in0 .. in1 of the amount, eased) and goes over
 * its own part of the way out (out0 .. out1), so a macro's parts arrive in order and leave in their own order
 * (Strymon Deco's auto-flange: "the controls are smoothly returned"); a move's level glides (MOVE_S) so turning
 * back half way doesn't jump. Kinds: ADD an offset; SW a switch on while the move is in, OFF one off; ZERO the
 * value toward 0 (by d %, all the way when d is 0); TO the value up toward d (nothing if it's there already: a
 * sound with its own effects up isn't pushed past them); SHIFT a drone's pitch (Shift's move); BUMP an offset that
 * rises over in0 .. in1 and falls again over out0 .. out1, both ways (a dip while something else moves); PULSE an
 * offset breathing slowly (PULSE_HZ) while it's in; WOW a drone's pitch wavering slowly, d cents; TICKD / TICKU the
 * sub's own rate (p a drone); CHORD a
 * partner's own interval (p a drone, d 1 or 2), from Wander's scale (v0.3); DOWN as TO, down toward d (the Swell's
 * Shape toward its gate); PFADE a drone's partner (p) faded out, GFADE the whole drone (Thickness). */
enum { MK_ADD, MK_SW, MK_OFF, MK_ZERO, MK_TO, MK_SHIFT, MK_BUMP, MK_PULSE, MK_WOW, MK_TICKD, MK_TICKU, MK_CHORD, MK_DOWN,
       MK_PFADE, MK_GFADE };
typedef struct {
    uint8_t p, kind;                             /* the value (or, for a pitch move, the drone) and the kind */
    int16_t d;                                   /* the amount at full (MK_ADD; MK_TO: the value aimed at) */
    uint8_t in0, in1, out0, out1;                /* where it comes in and goes, in % of the macro's amount */
} move_t;
#define MV_N 16
#define PULSE_HZ 0.15f                           /* a PULSE move's breath: about 7 s */
#define MOVE_S 0.15f                             /* a move's level: the whole way in this long, at most (a
                                                  * turn back half way doesn't jump; Gesture time can be quick) */
#define MOFF_OFF 0x7FFE                          /* moff[]: a switch held off */
const char *const DR_GEST_NAME[DR_NGTYPE] = {"Weight", "Shift", "Clean", "Wash", "Tick", "Chord", "Snarl", "Stutter"};
const uint8_t DR_GEST_DEPTH[DR_NGTYPE] = {70, 100, 100, 70, 100, 100, 100, 100};   /* a tap, or a hold all the way in */
const uint8_t DR_GEST_TIME[DR_NGTYPE] = {30, 40, 35, 35, 55, 55, 55, 55};   /* 0..100 = 1 .. 30 s: 2.8 s, 3.9 s, 3.3 s, 3.3 s;
                                                                          * the pressure keys' 6.5 s (as tried on the FM-1) */
static const move_t MACRO_MV[DR_NGTYPE][MV_N] = {
    /* WEIGHT: a full, warm bass (Evan, 2026-10-18): the sub comes up through most of the swell (a little: the main
     * oscillator's fundamental is the low-mids a small speaker plays), the drones come up, the resonance and the
     * noise give way and the cutoffs ease down a little (warm, not dark), then drive and the vintage character
     * round it off. 2026-10-20 (review 3: it was 2.4 dB quieter on the speaker, the sub crossfading the low-mids
     * away): now +1 dB there, +2 on headphones. Let go: the brightness comes back first, the sub lingers */
    {{DR_GP(0, GP_MIX), MK_ADD, 15, 0, 70, 0, 60}, {DR_GP(1, GP_MIX), MK_ADD, 15, 0, 70, 0, 60},
     {DR_GP(0, GP_CUTOFF), MK_ADD, -10, 0, 50, 40, 100}, {DR_GP(1, GP_CUTOFF), MK_ADD, -10, 0, 50, 40, 100},
     {DR_GP(0, GP_RESO), MK_ADD, -40, 0, 50, 40, 100}, {DR_GP(1, GP_RESO), MK_ADD, -40, 0, 50, 40, 100},
     {DR_GP(0, GP_DRIVE), MK_ADD, 25, 20, 100, 20, 100}, {DR_GP(1, GP_DRIVE), MK_ADD, 25, 20, 100, 20, 100},
     {P_CHAR, MK_ADD, 17, 30, 100, 30, 100}, {DR_GP(0, GP_NOISE), MK_ADD, -20, 0, 50, 50, 100},
     {DR_GP(1, GP_NOISE), MK_ADD, -20, 0, 50, 50, 100}, {DR_GP(0, GP_LEVEL), MK_ADD, 40, 20, 100, 0, 60},
     {DR_GP(1, GP_LEVEL), MK_ADD, 40, 20, 100, 0, 60}},
    /* SHIFT: a new chord, a voice at a time (the Lyra-8 manual's chord changes): drone I glides there first, drone
     * II follows; let go, drone I comes back first. Its move: P_SHIFT_MOVE */
    {{0, MK_SHIFT, 0, 0, 60, 40, 100}, {1, MK_SHIFT, 0, 40, 100, 0, 60}},
    /* CLEAN (Evan's idea, 2026-10-18): back to a clean sound, the notes kept (no unison, no sync), each kind of dirt
     * leaving at its own pace from the start: the grit first (drive, character, feedback, noise, cross-mod, hard
     * sync), then the movement (Movement, Drift, the Swell's depth), then the effects (the delay's repeats, both
     * mixes, the reverb's length). Let go: the effects come back first, the grit last */
    {{DR_GP(0, GP_DRIVE), MK_ZERO, 0, 0, 25, 0, 25}, {DR_GP(1, GP_DRIVE), MK_ZERO, 0, 0, 25, 0, 25},
     {P_CHAR, MK_ZERO, 0, 0, 25, 0, 25}, {P_FEEDBACK, MK_ZERO, 0, 0, 25, 0, 25},
     {DR_GP(0, GP_NOISE), MK_ZERO, 0, 0, 25, 0, 25}, {DR_GP(1, GP_NOISE), MK_ZERO, 0, 0, 25, 0, 25},
     {P_XMOD, MK_OFF, 0, 10, 30, 10, 30}, {P_SYNC, MK_OFF, 0, 10, 30, 10, 30},
     {P_MOVE, MK_ZERO, 80, 10, 55, 10, 55}, {P_DRIFT, MK_ZERO, 70, 10, 55, 10, 55},
     {P_PULSE_DEPTH, MK_ZERO, 0, 10, 55, 10, 55}, {P_DLY_REPEATS, MK_ZERO, 70, 25, 70, 25, 70},
     {P_DLY_MIX, MK_ZERO, 0, 30, 100, 30, 100}, {P_REV_MIX, MK_ZERO, 75, 30, 100, 30, 100},
     {P_REV_LEN, MK_ZERO, 50, 30, 100, 30, 100}},
    /* WASH: the delay first, then the reverb opens (Length toward Inf), darker as it grows, the dry dips
     * last; each effect up toward its aim, not past what the sound has already (Evan, 2026-10-18: with the effects
     * up it went wild; the repeats stop at 80, under the delay's own howl at 87); at the top the dry breathes slowly in and out of the cloud (55 .. 70 %: its depth is 70); the filter LFOs ease to a third as it opens
     * (Evan, 2026-10-18: with Movement up, their sweeps piled up in the tails as surges). Let go: the dry comes
     * back first, the filter LFOs with it, the tails ring on (the reverb's own length) and go last */
    {{P_DLY_MIX, MK_TO, 70, 0, 40, 0, 30}, {P_DLY_REPEATS, MK_TO, 80, 0, 40, 0, 30},
     {P_REV_MIX, MK_TO, 80, 30, 80, 0, 30}, {P_REV_LEN, MK_TO, 100, 50, 100, 20, 60},
     {P_REV_DAMP, MK_ADD, 15, 50, 100, 20, 60}, {DR_GP(0, GP_LEVEL), MK_ADD, -15, 60, 100, 60, 100},
     {DR_GP(1, GP_LEVEL), MK_ADD, -15, 60, 100, 60, 100}, {DR_GP(0, GP_LEVEL), MK_PULSE, -14, 55, 70, 55, 70},
     {DR_GP(1, GP_LEVEL), MK_PULSE, -14, 55, 70, 55, 70},
     {DR_GP(0, GP_FLFO_DEPTH), MK_ZERO, 67, 20, 70, 0, 40}, {DR_GP(1, GP_FLFO_DEPTH), MK_ZERO, 67, 20, 70, 0, 40}},
    /* the pressure keys G4..C5 (v0.3), each the partner of the top key four to its right: Tick (the low end, as Weight),
     * Chord (pitch, as Shift), Snarl (dirt in; Clean takes it out), Stutter (time, as Wash). Pressed harder, further in */
    /* TICK (G4): the sub comes up and sinks from its hum through 20 Hz into sparse beats; then the press speeds the beats
     * up, louder, into a flutter with drive. Let go: the beats slow, then climb back up into the hum */
    {{DR_GP(0, GP_MIX), MK_ADD, 25, 0, 30, 0, 35}, {DR_GP(1, GP_MIX), MK_ADD, 25, 0, 30, 0, 35},
     {0, MK_TICKD, 1, 0, 40, 0, 40}, {1, MK_TICKD, 1, 0, 40, 0, 40},
     {0, MK_TICKU, 1, 40, 100, 40, 100}, {1, MK_TICKU, 1, 40, 100, 40, 100},
     {DR_GP(0, GP_MIX), MK_ADD, 25, 40, 100, 40, 100}, {DR_GP(1, GP_MIX), MK_ADD, 25, 40, 100, 40, 100},
     {DR_GP(0, GP_DRIVE), MK_ADD, 30, 60, 100, 60, 100}, {DR_GP(1, GP_DRIVE), MK_ADD, 30, 60, 100, 60, 100}},
    /* CHORD (A4): a chord builds a voice at a time: the partners on (a sound with them off has them come in), the
     * beating goes (their detune out), then drone I's partner moves to a chord tone of Wander's scale, then drone II's,
     * just, spread open (CHORD_V, one voicing a press); the filters ease open a little. Let go: drone II's voice goes
     * home first, then drone I's, the beating returns last */
    {{DR_GP(0, GP_PARTNER), MK_SW, 0, 0, 1, 0, 1}, {DR_GP(1, GP_PARTNER), MK_SW, 0, 0, 1, 0, 1},
     {DR_GP(0, GP_DETUNE), MK_ZERO, 0, 0, 30, 0, 30}, {DR_GP(1, GP_DETUNE), MK_ZERO, 0, 0, 30, 0, 30},
     {0, MK_CHORD, 1, 30, 31, 40, 41}, {1, MK_CHORD, 2, 60, 61, 70, 71},
     {DR_GP(0, GP_CUTOFF), MK_ADD, 40, 30, 100, 30, 100}, {DR_GP(1, GP_CUTOFF), MK_ADD, 40, 50, 100, 50, 100}},
    /* SNARL (B4): a slight unease first (drone II detuned), then Snarl comes in (its mode crossfades in at the sound's
     * own amount) and grows, the drive bites, Feedback sings at the top. Let go: Feedback and drive first, the
     * snarl after, the unease last */
    {{DR_GP(1, GP_DETUNE), MK_ADD, 20, 0, 40, 0, 50}, {P_XMOD, MK_SW, 0, 15, 16, 10, 11},
     {P_XMOD_AMT, MK_TO, 85, 20, 80, 15, 75}, {DR_GP(0, GP_DRIVE), MK_ADD, 30, 50, 100, 40, 100},
     {DR_GP(1, GP_DRIVE), MK_ADD, 30, 50, 100, 40, 100}, {P_FEEDBACK, MK_TO, 45, 70, 100, 60, 100}},
    /* STUTTER (C5): the Swell switches on and chops quickly from the first touch, gently; pressing on, the chop
     * deepens, then hardens into a gate, and at the top the rate's two moves add up to its fastest (16 a second, as
     * heard and kept on the FM-1, 2026-10-28). Let go: it softens first, then slows, then lets go */
    {{P_PULSE, MK_SW, 0, 0, 1, 0, 1}, {P_PULSE_RATE, MK_TO, 80, 0, 35, 0, 35}, {P_PULSE_DEPTH, MK_TO, 95, 10, 70, 10, 70},
     {P_PULSE_SHAPE, MK_DOWN, -85, 50, 100, 50, 100}, {P_PULSE_RATE, MK_TO, 90, 70, 100, 70, 100}},
};
/* AGE (Life), a state: as the old tape wears, darker, a little hiss, the pitch wavering slowly (wow) and a little
 * quickly (flutter); it wears in (and out) over AGE_S. Not Character (Evan, 2026-10-20: the two knobs overlapped) */
static float age_mk = 1.0f;                      /* that makeup now, as a gain, by Age as heard */
static float dk_mk = 1.0f;                       /* ... and Dark-Bright's, down from 0 (the same as Age's, as far) */
static const move_t AGE_MV[MV_N] = {
    {DR_GP(0, GP_CUTOFF), MK_ADD, AGE_CUT, 0, 100, 0, 100}, {DR_GP(1, GP_CUTOFF), MK_ADD, AGE_CUT, 0, 100, 0, 100},
    {DR_GP(0, GP_NOISE), MK_ADD, AGE_NZ, 0, 100, 0, 100}, {DR_GP(1, GP_NOISE), MK_ADD, AGE_NZ, 0, 100, 0, 100},
    {0, MK_WOW, AGE_WOW, 0, 100, 0, 100}, {1, MK_WOW, AGE_WOW, 0, 100, 0, 100},
};
#define AGE_S 20.0f                              /* Age wears in from none to full this long */
/* THE LIVE MACROS: four knobs, each two rows of moves, down (to -100) and up (to 100), at 0 nothing. A knob is where it
 * is, so a move's window is only its way in (in0 .. in1 of the turn): the parts arrive in order as the knob turns */
#define LIVE_N 10
#define DK_HP_IN 30                              /* Bright: its high-pass rises from here (% of the way) */
static const float DK_HP_HZ[DR_NGROUPS] = {270.0f, 520.0f};   /* ... to here at 100, each drone's */
static float dk_hp;                              /* how far it has risen now, 0..1 (20 Hz .. DK_HP_HZ, exponential) */
static const move_t LIVE_MV[4][2][LIVE_N] = {
    /* DARK-BRIGHT, the sound's character (Frej, 2026-11-28: low-pass and brooding .. balanced, open .. thin and
     * high-passed; it moves no notes). Darker: the cutoffs down the whole way, then the noise goes, the waves soften
     * toward the sine, the sub comes up and the reverb's tail darkens. Brighter: the cutoffs open the whole way, the
     * tail opens, the waves toward the saw, a little resonance; past 30 a high-pass under each drone (dk_hp) rises
     * from 20 Hz to thin it, drone I's to ~270 Hz, drone II's to ~520 Hz */
    {{{DR_GP(0, GP_CUTOFF), MK_ADD, -250, 0, 100, 0, 0}, {DR_GP(1, GP_CUTOFF), MK_ADD, -250, 0, 100, 0, 0},
      {DR_GP(0, GP_NOISE), MK_ZERO, 60, 20, 80, 0, 0}, {DR_GP(1, GP_NOISE), MK_ZERO, 60, 20, 80, 0, 0},
      {DR_GP(0, GP_WAVE), MK_ZERO, 50, 40, 100, 0, 0}, {DR_GP(1, GP_WAVE), MK_ZERO, 50, 40, 100, 0, 0},
      {DR_GP(0, GP_MIX), MK_ADD, 20, 30, 100, 0, 0}, {DR_GP(1, GP_MIX), MK_ADD, 20, 30, 100, 0, 0},
      {P_REV_DAMP, MK_TO, 85, 20, 100, 0, 0}},
     {{DR_GP(0, GP_CUTOFF), MK_ADD, 250, 0, 100, 0, 0}, {DR_GP(1, GP_CUTOFF), MK_ADD, 250, 0, 100, 0, 0},
      {DR_GP(0, GP_WAVE), MK_TO, 67, 30, 100, 0, 0}, {DR_GP(1, GP_WAVE), MK_TO, 67, 30, 100, 0, 0},
      {DR_GP(0, GP_RESO), MK_ADD, 40, 40, 100, 0, 0}, {DR_GP(1, GP_RESO), MK_ADD, 40, 40, 100, 0, 0},
      {P_REV_DAMP, MK_ZERO, 0, 0, 60, 0, 0}}},
    /* THICKNESS: thinner, the beating goes and the voices leave one by one, the top first: drone II's partner, drone II,
     * drone I's partner, to the bass alone; thicker, the partners on and beating, the drones wider apart, then a
     * little drive and noise. Under a chord the pad path doubles it, its octave and its bass (pad_chord) */
    {{{DR_GP(0, GP_DETUNE), MK_ZERO, 0, 0, 40, 0, 0}, {DR_GP(1, GP_DETUNE), MK_ZERO, 0, 0, 40, 0, 0},
      {1, MK_PFADE, 1, 0, 35, 0, 0}, {1, MK_GFADE, 1, 35, 70, 0, 0}, {0, MK_PFADE, 1, 70, 100, 0, 0},
      {DR_GP(0, GP_MIX), MK_ZERO, 0, 50, 100, 0, 0}, {DR_GP(1, GP_MIX), MK_ZERO, 0, 50, 100, 0, 0}},
     {{DR_GP(0, GP_PARTNER), MK_SW, 0, 0, 1, 0, 0}, {DR_GP(1, GP_PARTNER), MK_SW, 0, 0, 1, 0, 0},
      {DR_GP(0, GP_DETUNE), MK_TO, 60, 0, 60, 0, 0}, {DR_GP(1, GP_DETUNE), MK_TO, 60, 0, 60, 0, 0},
      {P_WIDTH, MK_TO, 90, 0, 60, 0, 0},
      {DR_GP(0, GP_DRIVE), MK_ADD, 20, 60, 100, 0, 0},
      {DR_GP(1, GP_DRIVE), MK_ADD, 20, 60, 100, 0, 0}, {DR_GP(0, GP_NOISE), MK_ADD, 8, 50, 100, 0, 0},
      {DR_GP(1, GP_NOISE), MK_ADD, 8, 50, 100, 0, 0}}},
    /* MOTION: stiller, the LFOs and Drift ease to nothing, then the Swell and the delay's wobble; more, Movement and
     * Drift up, then the filters breathe slowly against each other, 1.5 octaves (a sound with no LFO routed moves
     * too) */
    {{{P_MOVE, MK_ZERO, 0, 0, 70, 0, 0}, {P_DRIFT, MK_ZERO, 0, 0, 70, 0, 0}, {P_PULSE_DEPTH, MK_ZERO, 0, 30, 100, 0, 0},
      {P_DLY_LFO_DEPTH, MK_ZERO, 0, 30, 100, 0, 0}},
     {{P_MOVE, MK_TO, 100, 0, 70, 0, 0}, {P_DRIFT, MK_TO, 70, 0, 60, 0, 0},
      {DR_GP(0, GP_CUTOFF), MK_PULSE, 150, 30, 100, 0, 0}, {DR_GP(1, GP_CUTOFF), MK_PULSE, -150, 30, 100, 0, 0}}},
    /* SPACE: closer, the delay goes, then the reverb, shorter; further, the reverb opens first, longer, then the delay
     * and its repeats */
    {{{P_DLY_MIX, MK_ZERO, 0, 0, 60, 0, 0}, {P_REV_MIX, MK_ZERO, 0, 20, 100, 0, 0}, {P_REV_LEN, MK_ZERO, 50, 30, 100, 0, 0}},
     {{P_REV_MIX, MK_TO, 65, 0, 60, 0, 0}, {P_REV_LEN, MK_TO, 85, 20, 100, 0, 0}, {P_DLY_MIX, MK_TO, 45, 30, 90, 0, 0},
      {P_DLY_REPEATS, MK_TO, 65, 40, 100, 0, 0}}},
};
/* THE EXPRESSION on the drones (ALGORITHM, Frej 2026-12-01): their intensity. Less, Feedback and Character go and the
 * drones ease back; more, Feedback sings, Character and a little drive come in, the drones a little louder */
#define EXPR_N 6
static const move_t EXPR_MV[2][EXPR_N] = {
    {{P_FEEDBACK, MK_ZERO, 0, 0, 60, 0, 0}, {P_CHAR, MK_ZERO, 0, 0, 60, 0, 0},
     {DR_GP(0, GP_LEVEL), MK_ADD, -20, 20, 100, 0, 0}, {DR_GP(1, GP_LEVEL), MK_ADD, -20, 20, 100, 0, 0}},
    {{P_FEEDBACK, MK_TO, 45, 0, 100, 0, 0}, {P_CHAR, MK_ADD, 35, 0, 80, 0, 0},
     {DR_GP(0, GP_LEVEL), MK_ADD, 8, 0, 100, 0, 0}, {DR_GP(1, GP_LEVEL), MK_ADD, 8, 0, 100, 0, 0},
     {DR_GP(0, GP_DRIVE), MK_ADD, 15, 40, 100, 0, 0}, {DR_GP(1, GP_DRIVE), MK_ADD, 15, 40, 100, 0, 0}},
};
static float th_pm[DR_NGROUPS] = {1.0f, 1.0f}, th_gm[DR_NGROUPS] = {1.0f, 1.0f};   /* Thickness: each drone's partner
                                                  * and the whole drone, as far as they're left in, 0..1 */
static int8_t ex_t[2];                           /* THE EXPRESSION (ALGORITHM, dr_expr): the background's (the drones and
                                                  * the pad), the lead's and the arp's, -100..100, 0 the sound as set */
static float ex_s[2];                            /* ... gliding there (the pad path's, pad_follow), -1 .. 1 */
static int live_on(void) { return base[P_DARK] | base[P_THICK] | base[P_MOTION] | base[P_SPACE] | ex_t[0]; }
static float mv_lvl[DR_NGEST][MV_N];             /* each key's moves' levels now, 0..1 (gliding) */
static float mac_last[DR_NGEST];                 /* each key's amount last time ... */
static uint8_t mac_out;                          /* ... and which are on their way out (bit m: 8 gestures) */
static uint8_t mv_moving;                        /* a move's level still gliding: again next block */
static float mac_ph;                             /* the PULSE moves' phase, cycles */
static float age_l, age_ph;                      /* Age as heard now (gliding), 0..1; its wow's phase */
static float wand_st, wand_to;                   /* WANDER: drone II's move now and aimed at, semitones */
static uint32_t wand_n;                          /* samples to its next step */
static int wand_v;                               /* the Wander setting the countdown was drawn for */
static uint32_t mac_rng = 0x6D2B79F5u;           /* the macros' own random steps */
static float mac_rand(void)                      /* 0..1 */
{
    mac_rng ^= mac_rng << 13;
    mac_rng ^= mac_rng >> 17;
    mac_rng ^= mac_rng << 5;
    return (float)(mac_rng >> 8) * (1.0f / 16777216.0f);
}
static void macro_reset(void)
{
    int m, k;
    for (m = 0; m < DR_NGEST; m++) {
        mac_last[m] = 0.0f;
        for (k = 0; k < MV_N; k++)
            mv_lvl[m][k] = 0.0f;
    }
    mac_out = 0;
    mv_moving = 0;
    th_pm[0] = th_pm[1] = th_gm[0] = th_gm[1] = 1.0f;
    mac_ph = age_l = age_ph = 0.0f;
    age_mk = dk_mk = 1.0f;
    wand_st = wand_to = 0.0f;
    wand_n = 0;
    wand_v = 0;
}
static float mac_amt(int m)                      /* a key's amount now, 0..1 */
{
    return gam[m] * (float)DR_GEST_DEPTH[m] * 0.01f;
}
static float mv_ease(float a, int lo, int hi)    /* the amount a through the window lo .. hi %, eased */
{
    float x = lo >= hi ? (a > 0.0f ? 1.0f : 0.0f) : fm_clampf((a * 100.0f - (float)lo) / (float)(hi - lo), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
static int heard(int i)                          /* the sound's own value with the macros' offset, in range */
{
    int v = moff[i] == MOFF_ON ? PARAMS[i].hi : moff[i] == MOFF_OFF ? PARAMS[i].lo : base[i] + moff[i];
    if (i < P_XMOD && i % GP_N == GP_LEVEL && moff[i] && moff[i] != MOFF_ON && moff[i] != MOFF_OFF) {
        /* a level's moves are in the knob's units before its taper (v^2 / 100): the same dips and lifts in dB as
         * Evan approved (Weight +40, Wash -15 and its breath -14), at any level from 10; under 10 a lift fades out
         * with the level, so a drone turned to 0 stays silent, as under every other gesture (Evan, 2026-11-02:
         * Weight brought it back at about -28 dB) */
        const float m = moff[i] > 0 ? (float)moff[i] * fm_minf(1.0f, (float)base[i] * 0.1f) : (float)moff[i];
        float l = fm_clampf((float)(base[i] * base[i]) * 0.01f + m, 0.0f, 100.0f);
        v = (int)(10.0f * fm_sqrtf(l) + 0.5f);
    }
    return v < PARAMS[i].lo ? PARAMS[i].lo : v > PARAMS[i].hi ? PARAMS[i].hi : v;
}
/* WANDER, n samples on: a slow random melody for drone II (Evan, 2026-10-18): it jumps from note to note in no
 * order, the notes of a scale on drone I (P_WSCALE: minor or major pentatonic, fifths and octaves, whole tone,
 * Dorian, or just: harmonics 1-8 folded into an octave; in any octave) up to an octave from drone II's own pitch,
 * only now and then home. The knob is how often, at random times within a range (Evan, 2026-10-18): 25-30 s apart
 * at 1 .. 0.5-2 s at 100 (wander_gap). It doesn't glide by itself: GLO's Glide does that, as for a pitch knob */
#define WS_MAX 7
static const float WSCALE[DR_NWSCALE][WS_MAX] = {   /* semitones over drone I; -1 ends a shorter one */
    {0.0f, 3.0f, 5.0f, 7.0f, 10.0f, -1.0f}, {0.0f, 2.0f, 4.0f, 7.0f, 9.0f, -1.0f}, {0.0f, 7.0f, -1.0f},
    {0.0f, 2.0f, 4.0f, 6.0f, 8.0f, 10.0f, -1.0f}, {0.0f, 2.0f, 3.0f, 5.0f, 7.0f, 9.0f, 10.0f},
    {0.0f, 3.8631f, 7.0196f, 9.6883f, -1.0f},   /* harmonics 1-8: 1 (2, 4, 8), 5, 3 (6), 7 */
};
static const int16_t WSCALE_J[DR_NWSCALE][WS_MAX] = {   /* ... their pure sizes, cents (dr_tun_iv): 6/5 4/3 3/2 9/5; 9/8
                                                  * 5/4 3/2 5/3; 3/2; whole tones; 9/8 6/5 4/3 3/2 5/3 9/5; 5/4 3/2 7/4 */
    {0, 316, 498, 702, 1018}, {0, 204, 386, 702, 884}, {0, 702}, {0, 200, 400, 600, 800, 1000},
    {0, 204, 316, 498, 702, 884, 1018}, {0, 386, 702, 969},
};
static int wander_degs(float *deg)             /* the scale's notes over drone I, on the Tuning, semitones (up to 8) */
{
    const float *sc = WSCALE[(unsigned)base[P_WSCALE] < DR_NWSCALE ? base[P_WSCALE] : 0];
    int nd = 0, t = tun_ok(base[P_TUNING]), i, j;
    if (t == DR_TUN_HARM) {                      /* the harmonics: all of them, whatever the scale */
        int g1 = grid_near_a(t, base[DR_GP(0, GP_PITCH)]);
        for (i = 0; i < 8; i++)
            deg[nd++] = (float)(((900 + TUN_HARM[i] - g1) % 1200 + 1200) % 1200) * 0.01f;
    } else {
        const int16_t *sj = WSCALE_J[(unsigned)base[P_WSCALE] < DR_NWSCALE ? base[P_WSCALE] : 0];
        for (i = 0; i < WS_MAX && sc[i] >= 0.0f; i++) {
            float x = dr_tun_iv(sc[i], sj[i]);
            for (j = 0; j < nd && fm_fabsf(deg[j] - x) > 0.05f; j++)
                ;
            if (j == nd)                         /* (two notes the Tuning puts on one: once) */
                deg[nd++] = x;
        }
    }
    return nd;
}
int dr_wander_degs(float *deg) { return wander_degs(deg); }

static void wander_run(uint32_t n)
{
    float a = (float)base[P_WANDER] * 0.01f, gs;
    if (a > 0.0f && base[P_WANDER] > wand_v && wand_n > n) {   /* turned up: no waiting out the slower gap drawn
                                                                * before (QA 2026-10-20: 26 s from off to 100) */
        float lo, hi;
        wander_gap(base[P_WANDER], &lo, &hi);
        if ((float)wand_n > hi * DR_SR)
            wand_n = (uint32_t)((lo + (hi - lo) * mac_rand()) * DR_SR);
    }
    wand_v = base[P_WANDER];
    {   /* on a MIDI clock (v0.3): a note due waits for the next beat (the next bar, when they're slower than ~6 beats
         * apart), so the melody lands on the grid, its times still random */
        static float lb;
        float bn = dr_ext_spb > 0.0f ? ext_beats() : 0.0f, lo, hi, g;
        if (dr_ext_spb > 0.0f && a > 0.0f && wand_n <= n) {
            wander_gap(base[P_WANDER], &lo, &hi);
            g = 0.5f * (lo + hi) * DR_SR / dr_ext_spb >= 6.0f ? 4.0f : 1.0f;
            if (fm_floorf(bn / g) == fm_floorf(lb / g)) {
                lb = bn;
                wand_n = 0;                      /* due: held till the line */
                goto glide;
            }
        }
        lb = bn;
    }
    if (a <= 0.0f) {
        wand_to = 0.0f;
        wand_n = 0;
    } else if (wand_n <= n) {
        float reach = 12.0f, cand[40], lo, hi;
        int nc = 0, o, i;
        if (wand_to != 0.0f && mac_rand() < 0.12f) {
            wand_to = 0.0f;                      /* home, now and then */
        } else {
            float rel = grp[0].ps2 - grp[1].ps2, deg[8];   /* drone I's root, from drone II's own pitch; the
                                                            * scale's notes over it, on the Tuning */
            const int nd = wander_degs(deg);
            for (o = -2; o <= 2; o++)
                for (i = 0; i < nd; i++) {
                    float x = rel + deg[i] + 12.0f * (float)o;
                    if (fm_fabsf(x) <= reach && fm_fabsf(x - wand_to) > 0.5f && fm_fabsf(x) > 0.5f && nc < 40)
                        cand[nc++] = x;
                }
            if (nc)
                wand_to = cand[(int)(mac_rand() * (float)nc) % nc];
        }
        wander_gap(base[P_WANDER], &lo, &hi);
        wand_n = (uint32_t)((lo + (hi - lo) * mac_rand()) * DR_SR);
    } else {
        wand_n -= n;
    }
glide:
    gs = (float)par[P_GLIDE] * 0.01f;            /* GLO's Glide: 0..10 s, quadratic (0: a jump) */
    gs = 10.0f * gs * gs;
    if (gs <= 0.0f)
        wand_st = wand_to;
    else
        wand_st += (wand_to - wand_st) * (1.0f - fm_expf(-(float)n / (gs * 0.25f * DR_SR)));
    if (fm_fabsf(wand_st - wand_to) < 1e-4f)
        wand_st = wand_to;
}
static void mv_add(const move_t *v, float l, float *off, uint8_t *on, float *pm, int *flags)
{
    switch (v->kind) {
    case MK_SW: on[v->p] = 1; break;
    case MK_OFF: on[v->p] = 2; break;
    case MK_CHORD: {
        int sc = base[P_WSCALE] < 0 ? 0 : base[P_WSCALE] >= DR_NWSCALE ? DR_NWSCALE - 1 : base[P_WSCALE];
        const uint8_t *vc = CHORD_V[chord_vi] + (v->d == 1 ? 0 : 2);
        float ct = vc[0] == 3 ? 7.01955f : vc[0] ? CHORD_T[sc][vc[0] - 1] : 0.0f;   /* on the Tuning (dr_tun_iv) */
        float t = (vc[0] ? dr_tun_iv(ct, (int)(ct * 100.0f + 0.5f)) : 0.0f) + 12.0f * (float)vc[1];
        if (v->d != 1)                           /* drone II's: the note over drone I, from drone II */
            t -= (float)(base[DR_GP(1, GP_PITCH)] - base[DR_GP(0, GP_PITCH)]) * 0.01f;
        chord_t[v->p] = t;
        chord_on[v->p] = 1;
        break;
    }
    case MK_PFADE: th_pm[v->p] = fm_minf(th_pm[v->p], 1.0f - l); break;
    case MK_GFADE: th_gm[v->p] = fm_minf(th_gm[v->p], 1.0f - l); break;
    case MK_TICKD: tick_d[v->p] = fm_maxf(tick_d[v->p], l); break;
    case MK_TICKU: tick_u[v->p] = fm_maxf(tick_u[v->p], l); break;
    case MK_ZERO: off[v->p] -= (float)base[v->p] * l * (v->d ? (float)v->d * 0.01f : 1.0f); break;
    case MK_TO: off[v->p] += fm_maxf((float)(v->d - base[v->p]), 0.0f) * l; break;
    case MK_DOWN: off[v->p] += fm_minf((float)(v->d - base[v->p]), 0.0f) * l; break;
    case MK_SHIFT: pm[v->p] += dr_shift_semi(v->p) * l; break;
    case MK_PULSE: off[v->p] += (float)v->d * l * (0.5f - 0.5f * fm_cosf(6.2831853f * mac_ph)); *flags |= 2; break;
    case MK_WOW: {                               /* two slow sines a drone, apart (wow: +-AGE_WOW cents at full), and two
                                                  * quick ones (flutter, 5.7 and 8.9 Hz: +-4 cents) */
        float ph = 6.2831853f * age_ph, g = (float)v->p;
        pm[v->p] += (float)v->d * 0.01f * l * (0.6f * fm_sinf(ph * 0.21f + 2.0f * g) + 0.4f * fm_sinf(ph * (0.13f + 0.04f * g)));
        pm[v->p] += 0.04f * l * (0.7f * fm_sinf(ph * 5.7f + 1.3f * g) + 0.3f * fm_sinf(ph * 8.9f + 2.9f * g));
        *flags |= 8;
        break;
    }
    default: off[v->p] += (float)v->d * l; break;
    }
}
/* what a gesture's move calms: the LFO moving the same thing (Evan, 2026-10-18: with Movement up, the LFOs kept
 * moving what a gesture moves), as far as the move or the gesture is in. The oscillator LFO when it moves pitch and the move is a
 * pitch move; the filter LFO when it moves what the move does (cutoff or resonance); the delay LFO for the delay's time */
static void calm_note(const move_t *v, float l, float *co, float *cf, float *cd)
{
    int g = v->p / GP_N, gp = v->p % GP_N;
    if (v->kind == MK_SHIFT) {
        if (par[DR_GP(v->p, GP_OLFO_DEST)] == DR_TO_PITCH)
            co[v->p] = fm_maxf(co[v->p], l);
    } else if (v->p == P_DLY_TIME) {
        *cd = fm_maxf(*cd, l);
    } else if (v->p < P_XMOD && (gp == GP_CUTOFF || gp == GP_RESO) &&
               (par[DR_GP(g, GP_FLFO_DEST)] == DR_TO_RESO) == (gp == GP_RESO)) {
        cf[g] = fm_maxf(cf[g], l);
    }
}
static void macro_apply(uint32_t n)              /* the offsets again, n samples on; what changes glides 25 ms */
{
    float off[DR_NPARAMS], pm[DR_NGROUPS] = {0.0f, 0.0f}, step = (float)n / (MOVE_S * DR_SR);
    float co[DR_NGROUPS] = {0.0f, 0.0f}, cf[DR_NGROUPS] = {0.0f, 0.0f}, cd = 0.0f;   /* the LFOs calmed */
    uint8_t on[DR_NPARAMS];
    int m, k, i, flags = 0;
    for (i = 0; i < DR_NPARAMS; i++) {
        off[i] = 0.0f;
        on[i] = 0;
    }
    mv_moving = 0;
    tick_d[0] = tick_d[1] = tick_u[0] = tick_u[1] = 0.0f;
    th_pm[0] = th_pm[1] = th_gm[0] = th_gm[1] = 1.0f;
    chord_on[0] = chord_on[1] = 0;
    for (m = 0; m < DR_NGEST; m++) {
        const move_t *row = MACRO_MV[m];
        float a = mac_amt(m);
        const int idle = a <= 0.0f && mac_last[m] <= 0.0f;   /* (a key at rest: its moves at 0 stay there) */
        if (m == DR_G_CHORD && a < 0.3f && mac_last[m] >= 0.3f)   /* CHORD: its voices gone, the next press a new voicing */
            chord_vi = (chord_vi + 1 + (int)(mac_rand() * 3.999f)) % 5;
        if (a > mac_last[m] + 1e-4f)
            mac_out &= (uint8_t)~(1u << m);
        else if (a < mac_last[m] - 1e-4f)
            mac_out |= (uint8_t)(1u << m);
        mac_last[m] = a;
        for (k = 0; k < MV_N && (row[k].d || row[k].kind != MK_ADD); k++) {
            const move_t *v = &row[k];
            if (idle && mv_lvl[m][k] == 0.0f)
                continue;
            float to = v->kind == MK_BUMP ? mv_ease(a, v->in0, v->in1) * (1.0f - mv_ease(a, v->out0, v->out1))
                     : mac_out >> m & 1u ? mv_ease(a, v->out0, v->out1) : mv_ease(a, v->in0, v->in1), *l = &mv_lvl[m][k];
            if (v->kind != MK_BUMP && (mac_out >> m & 1u))
                to = fm_minf(to, *l);            /* on the way out only down from where it got to (QA 2026-10-20: a
                                                  * gesture at its 70 % depth had some out windows fuller than the
                                                  * in windows reached: Wash's reverb went to Inf, Weight louder) */
            if (*l != to) {
                *l = *l < to ? fm_minf(*l + step, to) : fm_maxf(*l - step, to);
                mv_moving = 1;
            }
            if (*l > 0.0f) {
                mv_add(v, *l, off, on, pm, &flags);
                calm_note(v, fm_maxf(*l, gam[m]), co, cf, &cd);   /* all off with the gesture all the way in */
            }
        }
    }
    mac_gp[0] = pm[0];                           /* the gestures' pitch move (before Age's and Wander's) */
    mac_gp[1] = pm[1];
    for (i = 0; i < DR_NGROUPS; i++) {           /* the LFO depths toward 0, as far as calmed */
        off[DR_GP(i, GP_OLFO_DEPTH)] -= ((float)base[DR_GP(i, GP_OLFO_DEPTH)] + off[DR_GP(i, GP_OLFO_DEPTH)]) * co[i];
        off[DR_GP(i, GP_FLFO_DEPTH)] -= ((float)base[DR_GP(i, GP_FLFO_DEPTH)] + off[DR_GP(i, GP_FLFO_DEPTH)]) * cf[i];
    }
    off[P_DLY_LFO_DEPTH] -= ((float)base[P_DLY_LFO_DEPTH] + off[P_DLY_LFO_DEPTH]) * cd;
    {   /* AGE: toward its knob, slowly */
        float to = (float)base[P_AGE] * 0.01f, s = (float)n / (AGE_S * DR_SR);
        if (age_l != to) {
            age_l = age_l < to ? fm_minf(age_l + s, to) : fm_maxf(age_l - s, to);
            age_mk = fm_exp2f(AGE_MK * (1.0f / 6.0206f) * age_l);
            mv_moving = 1;
        }
        if (age_l > 0.0f)
            for (k = 0; k < MV_N && (AGE_MV[k].d || AGE_MV[k].kind != MK_ADD); k++)
                mv_add(&AGE_MV[k], age_l, off, on, pm, &flags);
    }
    if (ch_on) {                                 /* UNDER A CHORD: the upper drone (the third and the top) voiced as
                                                  * the bass's, its wave and level, and the filters' sweeps a third as
                                                  * deep, so every chord tone is heard (Frej, 2026-11-26: the starting
                                                  * sound's soft drone II and deep sweeps hid the third) */
        off[DR_GP(1, GP_WAVE)] += (float)(base[DR_GP(0, GP_WAVE)] - base[DR_GP(1, GP_WAVE)]);
        off[DR_GP(1, GP_LEVEL)] += (float)(base[DR_GP(0, GP_LEVEL)] - base[DR_GP(1, GP_LEVEL)]);
        for (k = 0; k < DR_NGROUPS; k++)
            off[DR_GP(k, GP_FLFO_DEPTH)] -= (float)base[DR_GP(k, GP_FLFO_DEPTH)] * (2.0f / 3.0f);
        if (base[P_THICK] > 0) {                 /* Thickness's pad in (pad_chord): the drones make room, the upper
                                                  * most (Frej, 2026-11-27: the pad under the high drone at 100) */
            const float t = (float)base[P_THICK] * 0.01f;
            off[DR_GP(1, GP_LEVEL)] -= 0.3f * t * ((float)base[DR_GP(1, GP_LEVEL)] + off[DR_GP(1, GP_LEVEL)]);   /* -6 dB */
            off[DR_GP(0, GP_LEVEL)] -= 0.1f * t * ((float)base[DR_GP(0, GP_LEVEL)] + off[DR_GP(0, GP_LEVEL)]);   /* -2 dB */
        }
    }
    dk_mk = base[P_DARK] < 0 ? fm_exp2f(AGE_MK * (1.0f / 6.0206f) * (float)base[P_DARK] * -0.01f) : 1.0f;
    dk_hp = base[P_DARK] > 0 ? mv_ease((float)base[P_DARK] * 0.01f, DK_HP_IN, 100) : 0.0f;
    for (m = 0; m < 4; m++) {                    /* THE LIVE MACROS: where each knob is */
        const int lv = base[P_DARK + m];
        const float a = (float)(lv < 0 ? -lv : lv) * 0.01f;
        const move_t *row = LIVE_MV[m][lv > 0];
        for (k = 0; lv && k < LIVE_N && (row[k].d || row[k].kind != MK_ADD); k++) {
            const float l = mv_ease(a, row[k].in0, row[k].in1);
            if (l > 0.0f)
                mv_add(&row[k], l, off, on, pm, &flags);
        }
    }
    if (ex_t[0]) {                               /* THE EXPRESSION, the drones' share */
        const float a = (float)(ex_t[0] < 0 ? -ex_t[0] : ex_t[0]) * 0.01f;
        const move_t *row = EXPR_MV[ex_t[0] > 0];
        for (k = 0; k < EXPR_N && (row[k].d || row[k].kind != MK_ADD); k++) {
            const float l = mv_ease(a, row[k].in0, row[k].in1);
            if (l > 0.0f)
                mv_add(&row[k], l, off, on, pm, &flags);
        }
    }
    if (ch_on)                                   /* under a chord a partner is a chord tone: Thickness doesn't detune it */
        for (k = 0; k < DR_NGROUPS; k++)
            off[DR_GP(k, GP_DETUNE)] = fm_minf(off[DR_GP(k, GP_DETUNE)], 0.0f);
    if (base[P_WANDER] || wand_st != 0.0f) {     /* WANDER */
        wander_run(n);
        pm[1] += wand_st;
        mv_moving = 1;
    }
    mac_p[0] = pm[0];
    mac_p[1] = pm[1];
    if (flags & 2) {                             /* breathing: on, and on again next block */
        mac_ph += (float)n * (PULSE_HZ / DR_SR);
        mac_ph -= (float)(int)mac_ph;
        mv_moving = 1;
    } else {
        mac_ph = 0.0f;                           /* the next breath starts from the top (no dip at once) */
    }
    if (flags & 8) {                             /* Age's wow: on, and on again next block (it froze once Age had worn
                                                  * in, until 2026-10-20) */
        mv_moving = 1;
        age_ph += (float)n / DR_SR;
        if (age_ph > 1000.0f)
            age_ph -= 1000.0f;
    }
    for (i = 0; i < DR_NPARAMS; i++) {
        int v;
        const int16_t mo = on[i] == 1 ? (int16_t)MOFF_ON : on[i] == 2 ? (int16_t)MOFF_OFF
                                                     : (int16_t)(off[i] + (off[i] >= 0.0f ? 0.5f : -0.5f));
        if (mo == moff[i])                       /* (the same offset: par is heard() already, as a value's every
                                                  * change sets it) */
            continue;
        moff[i] = mo;
        v = heard(i);
        if (v != par[i]) {
            par[i] = (int16_t)v;
            pfstep[i] = fm_maxf(fm_fabsf((float)v - pfs[i]) * 1000.0f / (25.0f * DR_SR), 1e-7f);
        }
    }
    mac_dirty = 0;
}

float dr_wander(void) { return wand_st; }
float dr_wander_to(void) { return wand_to; }
int dr_heard(int p) { return p >= 0 && p < DR_NPARAMS ? par[p] : 0; }
float dr_mac_pitch(int g) { return g >= 0 && g < DR_NGROUPS ? mac_p[g] : 0.0f; }
float dr_gest_pitch(int g) { return g >= 0 && g < DR_NGROUPS ? mac_gp[g] : 0.0f; }
float dr_age_now(float *ph)
{
    *ph = age_ph;
    return age_l;
}

/* the chord layer: what dr_chord_go's Snap (0..100) means, in three parts (Frej, 2026-11-26). 0-33 a wash: every
 * voice glides to its new note, 4 s at 0 down to 600 ms at 33 (evenly in log time). 34-66 legato: no new attack, a
 * short glide, 250 ms down to 60 ms. 67-100 a pad's: the new chord at once, never sliding, coming in defined but not
 * a transient (250 ms down to 60 ms), while the old one releases under it (600 ms down to 300 ms; the bass 40 ms) */
static float snap_part(int s, int lo, int hi) { return (float)(s - lo) * (1.0f / (float)(hi - lo)); }
static float snap_ms(int s)
{
    return s < DR_SNAP_LEGATO ? 4000.0f * fm_exp2f(-2.7369656f * snap_part(s, 0, DR_SNAP_LEGATO - 1))   /* 4 s .. 600 ms */
         : s < DR_SNAP_PAD ? 250.0f - 190.0f * snap_part(s, DR_SNAP_LEGATO, DR_SNAP_PAD - 1)
                           : 50.0f * fm_exp2f(-1.3219281f * snap_part(s, DR_SNAP_PAD, 100));   /* 50 .. 20 ms */
}
static float snap_att(int s) { return s < DR_SNAP_PAD ? 0.25f : 0.25f - 0.19f * snap_part(s, DR_SNAP_PAD, 100); }
static float snap_brel(int s) { return s < DR_SNAP_PAD ? 0.6f : 0.6f - 0.3f * snap_part(s, DR_SNAP_PAD, 100); }
static void chord_swap(void)                     /* each drone starts for its new notes */
{
    int g;
    for (g = 0; g < DR_NGROUPS; g++) {
        grp_t *v = &grp[g];
        /* a tick's share of the glide (0: at once) */
        const float k = ch_ms > 0.0f ? (float)CR * 1000.0f / (ch_ms * DR_SR) : 0.0f, kp = k;
        const float to = ch_on ? (float)chs_main[g] * 0.01f : (float)par[DR_GP(g, GP_PITCH)] * 0.01f;
        if (!v->cia)                             /* from the interval it has now */
            v->civ = v->ovon ? v->ov : v->ivs;
        v->con = ch_on;
        v->cia = 1;
        v->cpon = ch_on ? chs_pon[g] : 0;
        if (ch_on)
            v->cp = to;
        v->civt = (float)chs_iv[g] * 0.01f;
        v->slide = k > 0.0f ? fm_maxf(fm_fabsf(to - v->st) * k, 1e-5f) : 0.0f;
        v->civr = kp > 0.0f ? fm_maxf(fm_fabsf(v->civt - v->civ) * kp, 1e-5f) : 1e6f;
        v->cpgs = (float)CR * 1000.0f / (fm_maxf(ch_ms, 20.0f) * DR_SR);
    }
}
/* Snap's pad part cuts the reverb's and the delay's tails while the old chord releases, all of them at 100: the tails
 * shorten and the repeats dip, so the old chord doesn't ring on through the new one (with the starting sound's long
 * reverb, a change at Snap 100 had measured no dip at all at the output, 25 dB dry) */
static float snap_cut(int s) { return s < DR_SNAP_PAD ? 0.0f : snap_part(s, DR_SNAP_PAD - 1, 100); }
static float chord_cut(void) { return ch_k * ch_pr; }
static float snap_rel(int s) { return s < DR_SNAP_LEGATO ? 1.5f : s < DR_SNAP_PAD ? 0.6f : snap_brel(s); }
/* THICKNESS UP, UNDER A CHORD: the pad path doubles its tones, each as a pair detuned and spread apart (the bass one
 * voice, centred); the more Thickness, the wider and the louder. A change's new notes come in on the other half of
 * the voices while the old ones release, so changes overlap. Thickness at 0 or under: no pad */
/* THE PAD'S KINDS (fixed for now, one a Preset: dr_pad_kind): a few sections, each a wave over some of the chord's
 * tones (bit 0 the bass, 1-3 the tones over it), an octave, copies spread in pitch (cents d0 at Thickness 0 to
 * d0 + dd at 100, as semitones) and across the sides (w of the pad's spread), a level, and where on Thickness it
 * fades in (t0 to t1; both 0: from the start); then the pad filter's cutoff and 1 / Q. Thickness works the same on
 * every kind (Frej, 2026-11-28): the chord doubled from the start; the upper tones an octave up as triangle pairs,
 * in from 10 to 60; over the top half a detuned pair on the bass, nearly centred, and a sine an octave under it
 * (Frej, 2026-11-27: the bass gained the least from Thickness). One copy: d0 is its detune (the sub 5 cents flat, so
 * against a drone's own sine sub it swells slowly instead of cancelling as the phases fall) */
#define PAD_SUB_LO 2800.0f                       /* a sub no lower than E1 (41 Hz): under it, left out */
#define PADC_HALF (DR_PAD_N / 2)                 /* a chord's voices: one half; a change comes in on the other */
typedef struct {
    uint8_t wave, tones, copies;
    int8_t oct;
    float d0, dd, lvl, w, t0, t1;
    uint8_t body;                                /* Bowed: its players' body (PVS_BASS .. PVS_VIOLIN), 0 none */
} padsec_t;
/* and how its players move (pv_mod), each on its own: a drift, a slow random wander of the pitch (its spread in
 * cents, how slowly in seconds), a vibrato (cents, Hz; each player a little faster or slower, deeper or shallower,
 * coming in after its note starts), a scoop (a new note starting up to this many cents flat, settling in ~50 ms:
 * a bow's bite; never on the bass). The insert after the filter: the chorus (its mix), or a string body (pv_body) */
typedef struct {
    padsec_t sec[6];
    uint8_t n;
    float fc, k, ch;                             /* ch: the chorus's mix, 0 none */
    float drift, dts, vib, vhz, scoop;
    uint8_t body;
    float force;                                 /* Bowed: how hard its players bow, 0..1 (0.5 mf) */
} padkind_t;
#define PV_FBFM 4                                /* a pad voice's wave past DR_SQUARE: feedback FM (pv_run) */
#define PV_BOWED 5                               /* ... a bowed string (pv_run) */
#define PV_CRB 64u                               /* ... its players' control step (pv_run) */
enum { PVS_NONE, PVS_BASS, PVS_CELLO, PVS_VIOLIN, PVS_VIOLA, PVS_N };   /* (the violas in the violins' body, or with
                                                 * PV_VLA_BODY their own) */
#define PVS_NB 4                                 /* (the bodies: PVS_BASS .. PVS_VIOLA, less one) */
#ifndef BOWED_FULL
#define BOWED_FULL 0                             /* 0: the Bowed pad fitted to the FM-1; 1: as first tuned on the host,
                                                 * before its cheaper equivalents (each marked BOWED_FULL where it
                                                 * differs; about twice the second core's time and 34 KB more RAM: it
                                                 * doesn't fit the FM-1) */
#endif
#ifndef PV_VLA_BODY
#define PV_VLA_BODY 1                            /* the violas through a body of their own */
#endif
#define PVS_VLA (PV_VLA_BODY ? PVS_VIOLA : PVS_VIOLIN)
#define PVS_UP(g) ((g) == 2 || (g) == 3)         /* (a body index: the violins' or the violas') */
#ifndef PVX_N
#define PVX_N 10                                 /* (the bodies' EQ filters, each) */
#endif
typedef struct {                                 /* the Bowed pad's table (bowed_tab.h) */
#define BW(n, d) float n;
#define BWA(n, dim, ...) float n dim;
#include "bowed_tab.h"
#undef BW
#undef BWA
} bwt_t;
static const bwt_t BWT_DEF = {
#define BW(n, d) .n = d,
#define BWA(n, dim, ...) .n = {__VA_ARGS__},
#include "bowed_tab.h"
#undef BW
#undef BWA
};
static bwt_t bwt;                                /* (set from BWT_DEF in dr_init) */
static const struct {
    const char *name;
    uint16_t at, n;                              /* (its first value's place in bwt, in floats; how many) */
} BWT_KEY[] = {
#define BW(n, d) {#n, (uint16_t)(offsetof(bwt_t, n) / sizeof(float)), 1},
#define BWA(n, dim, ...) {#n, (uint16_t)(offsetof(bwt_t, n) / sizeof(float)), (uint16_t)(sizeof(((bwt_t *)0)->n) / sizeof(float))},
#include "bowed_tab.h"
#undef BW
#undef BWA
};
#define BWT_NKEYS ((int)(sizeof BWT_KEY / sizeof BWT_KEY[0]))
static volatile int bwt_dirty;                   /* (set: the bodies' filters and lines made again, pad_follow) */
#define BW_AT(n) ((int)(offsetof(bwt_t, n) / sizeof(float)))
#define PL_N 8                                   /* PLAYERS' values (bowed_tab.h), their places in bwt */
static const uint16_t PL_AT[PL_N] = {BW_AT(klmin), BW_AT(detx), BW_AT(drx), BW_AT(k0in), BW_AT(inton), BW_AT(vs),
                                     BW_AT(landw), BW_AT(stag)};
static float pl_own[PL_N], pl_s, pl_t;          /* (their values as set; PLAYERS now, gliding, and where it's going) */
static int pl_dirty;
static int pl_k(int at)                          /* a value's PLAYERS index, or -1 */
{
    int k;
    for (k = 0; k < PL_N; k++)
        if (PL_AT[k] == at)
            return k;
    return -1;
}
static void pl_own_set(void)                     /* (bwt as set: PLAYERS from there) */
{
    int k;
    for (k = 0; k < PL_N; k++)
        pl_own[k] = ((const float *)&bwt)[PL_AT[k]];
    pl_dirty = 1;
}
static void pl_apply(void)                       /* bwt's PLAYERS values, from their own toward pl_lo or pl_hi */
{
    const float x = pl_s;
    int k;
    for (k = 0; k < PL_N; k++) {
        const float o = pl_own[k];
        ((float *)&bwt)[PL_AT[k]] = x == 0.0f ? o : x < 0.0f ? o - x * (bwt.pl_lo[k] - o) : o + x * (bwt.pl_hi[k] - o);
    }
    pl_dirty = 0;
}
int dr_bowed_nkeys(void)
{
    return BWT_NKEYS;
}
const char *dr_bowed_name(int key)
{
    return key >= 0 && key < BWT_NKEYS ? BWT_KEY[key].name : 0;
}
int dr_bowed_len(int key)
{
    return key >= 0 && key < BWT_NKEYS ? BWT_KEY[key].n : 0;
}
int dr_bowed_key(const char *name)
{
    int i, j;
    for (i = 0; i < BWT_NKEYS; i++) {
        for (j = 0; name[j] && name[j] == BWT_KEY[i].name[j]; j++)
            ;
        if (!name[j] && !BWT_KEY[i].name[j])
            return i;
    }
    return -1;
}
float dr_bowed_get(int key, int k)
{
    if (key < 0 || key >= BWT_NKEYS || k < 0 || k >= BWT_KEY[key].n)
        return 0.0f;
    {
        const int at = BWT_KEY[key].at + k, q = pl_k(at);
        return q >= 0 ? pl_own[q] : ((const float *)&bwt)[at];   /* (PLAYERS': as set) */
    }
}
int dr_bowed_set(int key, int k, float v)
{
    if (key < 0 || key >= BWT_NKEYS || k < 0 || k >= BWT_KEY[key].n)
        return -1;
    {
        const int at = BWT_KEY[key].at + k, q = pl_k(at);
        if (q >= 0)
            pl_own[q] = v;
        else
            ((float *)&bwt)[at] = v;
        pl_dirty = 1;
        if (at == BW_AT(a0q) || (at >= BW_AT(fallx) && at <= BW_AT(apx)) ||   /* (the bodies' values: made again,
                                                 * pad_follow) */
            (at >= BW_AT(eq) && at < BW_AT(pl_lo)))
            bwt_dirty = 1;
    }
    return 0;
}
float dr_bowed_def(int key, int k)
{
    return key >= 0 && key < BWT_NKEYS && k >= 0 && k < BWT_KEY[key].n ? ((const float *)&BWT_DEF)[BWT_KEY[key].at + k] : 0.0f;
}
void dr_bowed_defaults(void)
{
    bwt = BWT_DEF;
    pl_own_set();
    bwt_dirty = 1;
}
#define PVB_FRESH 4                              /* new players a marcato change may bring in (pvb_marcato) */
#define PAD_BOWED(tones, copies, oct, w, t0, t1, body, k)                                                             \
    {PV_BOWED, tones, copies, oct, 0.1f, 0.0f, PAD_BOW_L * (k), w, t0, t1, body}
#ifndef PAD_BOW_L
#define PAD_BOW_L 0.45f                          /* (was 0.8, fff into the clip) */
#endif
#define PAD_STILL 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0, 0.0f   /* no drift, vibrato or scoop; the chorus */
#define PAD_OCT_L 0.25f                          /* the octave's level (it was the drones' own, on the main core) */
#define PAD_OCT(l) {DR_TRI, 14, 2, 1, 0.03f, 0.02f, l, 1.0f, 0.1f, 0.6f, 0}
#define PAD_SUB {DR_SINE, 1, 1, -1, -0.05f, 0.0f, 0.9f, 0.0f, 0.5f, 1.0f, 0}
#define PAD_BASS2(w, l) {w, 1, 2, 0, 0.04f, 0.06f, l, 0.25f, 0.5f, 1.0f, 0}
static const padkind_t PAD_KIND[DR_PAD_KINDS] = {
    /* 0: saws: the bass one, each other tone a pair */
    {{{DR_SAW, 1, 1, 0, 0.0f, 0.0f, 0.7f, 0.0f, 0.0f, 0.0f, 0},
      {DR_SAW, 14, 2, 0, 0.04f, 0.08f, 1.0f, 1.0f, 0.0f, 0.0f, 0},
      PAD_OCT(PAD_OCT_L), PAD_BASS2(DR_SAW, 0.6f), PAD_SUB}, 5, 96.0f, 1.4f, 0.0f, PAD_STILL},
    /* 1: WIDE SAWS (the synthesis recipes'): four saws a tone; the octave a little louder (it had two: its own and the
     * drones') */
    {{{DR_SAW, 1, 1, 0, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0},
      {DR_SAW, 14, 4, 0, 0.06f, 0.05f, 0.45f, 1.0f, 0.0f, 0.0f, 0},
      PAD_OCT(0.35f), PAD_BASS2(DR_SAW, 0.5f), PAD_SUB}, 5, 90.0f, 1.6f, 0.5f, PAD_STILL},
    /* 2: FELT (the recipes' felt and air, its body): warm triangles, a pair a tone, the filter low */
    {{{DR_TRI, 1, 1, 0, 0.0f, 0.0f, 0.56f, 0.0f, 0.0f, 0.0f, 0},
      {DR_TRI, 14, 2, 0, 0.04f, 0.03f, 0.77f, 1.0f, 0.0f, 0.0f, 0},
      PAD_OCT(PAD_OCT_L), PAD_BASS2(DR_TRI, 0.6f), PAD_SUB}, 5, 81.0f, 1.8f, 0.35f, PAD_STILL},
    /* 3: STRINGS (an ensemble's, no samples or chorus): feedback FM players, brighter as each swells, four a tone a
     * few cents apart, each drifting and with its own vibrato and bow's scoop; the top doubled an octave up
     * (the firsts) where the others have their octave; through a string body */
    {{{PV_FBFM, 1, 1, 0, 0.0f, 0.0f, 0.72f, 0.0f, 0.0f, 0.0f, 0},
      {PV_FBFM, 14, 4, 0, 0.06f, 0.06f, 0.55f, 1.0f, 0.0f, 0.0f, 0},
      {PV_FBFM, 8, 3, 1, 0.06f, 0.04f, 0.41f, 1.0f, 0.1f, 0.6f, 0}, PAD_BASS2(PV_FBFM, 0.52f), PAD_SUB}, 5, 100.0f, 1.9f,
     0.0f, 4.0f, 1.0f, 8.0f, 5.4f, 12.0f, 1, 0.0f},
    /* 4: BOWED (a string section from the bow up, pv_sections): up to 3 celli on the bass, 3 violas on each middle
     * tone, 3 violins on the top, each section through its own body (the violas through the violins'); Thickness
     * brings the players in (a quartet near 0, all by 60), 2 violins an octave up (from 10) and 2 basses an octave
     * under the celli (from 50). Each player up to 10 cents from its section's middle, its bow's force and place
     * wandering, drifting and with its own vibrato; the pad filter left open. 16 players, each a little louder (the
     * root of 24 sections' over these): 24 didn't fit the FM-1's second core and sounded little different */
    {{PAD_BOWED(1, 3, 0, 0.4f, 0.0f, 0.6f, PVS_CELLO, 1.1547f), PAD_BOWED(2, 3, 0, 0.9f, 0.0f, 0.6f, PVS_VLA, 1.1547f),
      PAD_BOWED(4, 3, 0, 0.9f, 0.0f, 0.6f, PVS_VLA, 1.1547f), PAD_BOWED(8, 3, 0, 0.9f, 0.0f, 0.6f, PVS_VIOLIN, 1.291f),
      PAD_BOWED(8, 2, 1, 0.9f, 0.1f, 0.6f, PVS_VIOLIN, 1.4142f),
      PAD_BOWED(1, 2, -1, 0.3f, 0.5f, 1.0f, PVS_BASS, 1.2247f)}, 6, 135.0f,
     1.4f, 0.0f, 4.0f, 1.0f, 7.0f, 5.4f, 0.0f, 0, 0.5f},
};
static uint8_t padc_nv;                          /* how many voices the sounding half has */
static float pvb_g = -1.0f;                      /* (pad_chord) Bowed: a change's glide (s; 0 legato), or -1: at once */
/* THE PAD'S UNISON (P_PAD_UNI, Bowed): the octave violins leave the chord to play the lead's note with it, as one
 * more section on the lead (Frej, 2026-12-19); let go with it, back on the chord's note at the next chord or (2) a
 * moment later from pp. The mode and the lead's note are taken before the hand-over (pad_follow), played at the
 * job's start (pvu_run); the section's players as the chord set them (pad_chord_set) */
#define PVU_N 4
static struct {
    uint8_t mode, g, ag, out, n;                 /* the mode and the lead's gate (as handed over); with the lead now;
                                                  * out: let go with it, not back yet; how many players */
    float note, an, tq;                          /* the lead's note (MIDI) and the one they play; the time since out */
    uint8_t i[PVU_N];                            /* each player's voice on the sounding half */
    float off[PVU_N], pan[PVU_N], lv[PVU_N], nt[PVU_N];   /* its spread off the note, pan, level, chord note */
} pvu;
/* how long a bow lasts at a force (s): ~8 at p, 6 at mf, 4 at ff, ~3 at fff (a whole bow, slower when quiet) */
static float bow_len(float f)
{
    const float x = fm_clampf((f - 0.25f) * (1.0f / 0.7f), 0.0f, 1.0f);
    return 8.0f - 5.2f * fm_powf(fm_maxf(x, 1e-6f), 0.9f);
}
/* (movement) a player's bow's place now: from where its stroke began, a whole bow in its instrument's bow_len */
static float pv_bow_at(const pv_t *v)
{
    const float len = fm_maxf(bow_len(pv.F) * bwt.mvi[v->ins & 3][4], 0.5f);
    return fm_clampf(v->bp + (v->up ? -1.0f : 1.0f) * (v->tl - v->tb) / len, 0.0f, 1.0f);
}
static uint32_t pvo_rnd = 0x6d2b79f5u;           /* (drain's own: a bow's come-down) */
/* the players' intensity (a string player's: how much they put into the vibrato), 0 .. 1 (0 senza vibrato), apart
 * from the dynamic; < 0: it follows the bow's force (dr_bowed_intensity) */
static float pv_int = -1.0f;
void dr_bowed_intensity(float x) { pv_int = x; }
/* the vibrato's width by the intensity: wider by - fall x it, and from senza at 0 to the whole of it at bwt.vir */
static float pv_vib_by(float in, float fall)
{
    return (1.0f - fall * in) * (bwt.vir > 0.0f ? fm_minf(in / bwt.vir, 1.0f) : 1.0f);
}
#if defined(OM_HOST) && !defined(PV_ONLY_K)
int dr_bowed_only = 63;                          /* (the host's: the sections heard, "bowed only K") */
#define PV_ONLY_K dr_bowed_only
#endif
static float pvo_rand(void)                      /* 0 .. 1 */
{
    pvo_rnd ^= pvo_rnd << 13;
    pvo_rnd ^= pvo_rnd >> 17;
    pvo_rnd ^= pvo_rnd << 5;
    return (float)(pvo_rnd >> 8) * (1.0f / 16777216.0f);
}
static float pv_inton(void)                      /* a new note's first pitch off (cents): a hand
                                                  * placed by feel, set right by ear; a touch flat more often */
{
    return bwt.inton > 0.0f ? bwt.inton * (pvo_rand() + pvo_rand() - 1.1f) : 0.0f;
}
static float pv_each(int i, float salt)          /* a player's own share of a spread, 0 .. 1, the same each time */
{
    const float x = (float)(i + 1) * 0.618034f + salt;
    return x - fm_floorf(x);
}
/* THE FINGERING: each player's hand, so a new note is a finger (in the hand, on the same string), another
 * string (in the hand), or a shift (the hand moves: its finger slides there, quickly, lightened, hidden in a bow
 * change when there is one). Open strings, the semitones from the first finger to the fourth, how far up each
 * string goes (the top string further) */
enum { PV_VLN, PV_VLA, PV_VC, PV_DB };
static const int8_t PV_OPEN[4][4] = {{55, 62, 69, 76}, {48, 55, 62, 69}, {36, 43, 50, 57}, {28, 33, 38, 43}};
static const uint8_t PV_SPAN[4] = {5, 5, 3, 2}, PV_UPLO[4] = {14, 14, 12, 9}, PV_UPTOP[4] = {20, 20, 19, 12};
static void pv_place(pv_t *v, int n, int i)     /* a note from nothing: the string a player would take it on */
{
    const int8_t *o = PV_OPEN[v->ins];
    float bc = 1e9f;
    int k, d;
    v->str = 0;
    v->pos = 1;
    for (k = 0; k < 4; k++) {
        d = n - o[k];
        if (d < 0 || d > (k == 3 ? PV_UPTOP[v->ins] : PV_UPLO[v->ins]))
            continue;
        {
            const float c = (float)d + (d == 0 ? 4.0f : 0.0f) + 4.0f * pv_each(i, 0.5f + 0.1f * (float)k);
            if (c < bc) {
                bc = c;
                v->str = (uint8_t)k;
                const int p = d - (int)((float)PV_SPAN[v->ins] * pv_each(i, 0.77f));
                v->pos = (uint8_t)(p < 1 ? 1 : p);
            }
        }
    }
}
static int pv_finger(pv_t *v, int n0, int n, int *sh)   /* from n0, its next note n: 0 a finger, 1 another string,
                                                 * 2 a shift of *sh along the string, 3 one onto another string */
{
    const int8_t *o = PV_OPEN[v->ins];
    const int sp = PV_SPAN[v->ins], dc = n - o[v->str], iv = n - n0;
    int k, d, best = -1, bc = 99, bp = v->pos;
    float bs = 1e9f;
    *sh = 0;
    if (n < o[0])                               /* (under the instrument: as it was) */
        return 0;
    /* up the neck, a step on the same string is often the same finger sliding (the top string most: Frej, 2026-12-06) */
    if (iv != 0 && iv >= -5 && iv <= 5 && dc >= 1 && (int)v->pos + iv >= 1 && (v->pos >= 5 || dc >= 7) &&
        pvo_rand() < (v->str == 3 ? bwt.same_top : bwt.same)) {
        *sh = iv;
        v->pos = (uint8_t)((int)v->pos + iv);
        return 2;
    }
    for (k = 0; k < 4; k++) {                   /* in the hand (or an open string, now and then) */
        d = n - o[k];
        if (d == 0 ? pvo_rand() < 0.3f : d >= v->pos && d <= v->pos + sp) {
            const int c = k > v->str ? k - v->str : v->str - k;
            if (c < bc) {
                bc = c;
                best = k;
            }
        }
    }
    if (best >= 0) {
        const int r = best == v->str ? 0 : 1;
        v->str = (uint8_t)best;
        return r;
    }
    for (k = 0; k < 4; k++) {                   /* a shift: the least the hand moves (and the fewest strings) */
        d = n - o[k];
        if (d < 1 || d > (k == 3 ? PV_UPTOP[v->ins] : PV_UPLO[v->ins]))
            continue;
        {
            const int p = d > v->pos + sp ? d - sp : d;
            const float c = (float)(p > v->pos ? p - v->pos : v->pos - p) + 1.5f * (float)(k > v->str ? k - v->str : v->str - k);
            if (c < bs) {
                bs = c;
                best = k;
                bp = p;
            }
        }
    }
    if (best < 0)
        return 0;
    *sh = bp - (int)v->pos;
    k = best == v->str ? 2 : 3;
    v->str = (uint8_t)best;
    v->pos = (uint8_t)bp;
    return k;
}
/* (a section's leader) how the first of a section's players made a change, for the others to follow */
#define PVL_N 8
typedef struct { uint8_t gen, ins, str, pos, xs, leap, slr, gld; int8_t fk, sh, n0, n1; } pvl_t;
static pvl_t pvl[PVL_N];
static uint8_t pvl_gen;
/* (from drain) glide: s; scoop: cents a note coming in from silence starts flat */
static void pad_voice_set(int i, int wave, float note, float pan, float lvl, float glide, float scoop, int bg)
{
    pv_t *v = &pv.v[i];
    v->bg = (uint8_t)bg;
    v->sk = 0;                                  /* (steered at the next step) */
    if (lvl > 0.0f)
        v->pk = lvl;
    if (v->amp <= 0.0f && lvl > 0.0f) {         /* a player coming in: its vibrato later, its bow's bite now */
        v->tn = 0.0f;
        v->k0 = v->kl = wave == PV_BOWED ? bwt.k0in : 1.0f;
        v->ac = wave == PV_BOWED && note >= 64.0f && pvo_rand() < bwt.acc ? fm_clampf((pv.Ft - 0.3f) * 2.5f, 0.0f, 1.0f) : 0.0f;
        /* (Frej) vibrato sooner the louder the stroke; a hit (bwt.hit, for a future emphasis control):
         * at once, the bow's grip making a wide one easy */
        v->vo = -(0.3f + 0.6f * pv_each(i, 0.3f)) * (wave == PV_BOWED ? bwt.von * (1.0f - bwt.vonf * (pv_int >= 0.0f ? pv_int : pv.Ft)) *
                                                       (bwt.hit > 0.0f ? 1.0f - fm_clampf((pv.Ft - 0.5f) * 2.0f, 0.0f, 1.0f) : 1.0f) : 1.0f);
        v->sc = -scoop * (0.5f + 0.7f * pv_each(i, 0.7f));
        if (wave == PV_BOWED) {                 /* the bow comes down: not quite with the others (later when quiet, the
                                                 * basses a little later still), pressed before it moves (heavier when
                                                 * loud), and at fff now and then pressed sharp for a moment */
            const float f = pv.Ft;
            v->ta = -bwt.stag * (pvo_rand() * (0.02f + 0.07f * (1.0f - f)) + (bg == PVS_BASS ? 0.025f : 0.0f));
            v->hv = 0.6f * (0.4f + 0.6f * f);
            v->sha = f > 0.82f && pvo_rand() < 0.4f ? 6.0f + 8.0f * pvo_rand() : 0.0f;
            v->tb = (0.15f + 0.85f * pvo_rand()) * bow_len(f);   /* (anywhere in its first bow) */
            v->tl = v->tb;
            v->bp = fm_maxf(1.0f - v->tb / fm_maxf(bow_len(f) * bwt.mvi[v->ins & 3][4], 0.5f), 0.0f);
            v->gx = 0.0f;
            v->up = 0;
            v->xm1 = v->xm2 = 0.0f;
            v->gc = 2.0f;
            v->cut &= (uint8_t)~24u;
            v->gs = 0.0f;
            v->sc += pv_inton();
            pv_place(v, (int)fm_floorf(note + 0.5f), i);
        }
    }
    if (wave == PV_BOWED && pvb_g >= 0.0f && v->amp > 0.0f && lvl > 0.0f && fm_fabsf(note - v->nt) > 0.001f) {
        /* a new note for a sounding player, legato or gliding (pad_chord): it takes it at its own bow's turn,
         * a moment after the key (up to 60 ms, more for a longer glide), gliding there quick at first and settling
         * in (1 - (1 - x)^2.5), late ones a little faster, turning near the glide's end (Frej, 2026-12-01) */
        /* (life) glides by register: none at the top, the middle and bass a little longer, only some players */
        /* (by the interval: a step slid, a leap jumped, now and then a long glide; and soon after the last change, a
         * run, no glide but the same bow) */
        const float rg = fm_clampf((bwt.gltop - note) * (1.0f / (bwt.gltop - 48.0f)), 0.0f, 1.0f);
        const float gi = fm_clampf((bwt.gli1 - fm_fabsf(note - v->nt)) / fm_maxf(bwt.gli1 - bwt.gli0, 0.01f), 0.0f, 1.0f);
        const int quick = v->tn < bwt.glq;
        const int a0 = (int)fm_floorf(v->nt + 0.5f), a1 = (int)fm_floorf(note + 0.5f);
        pvl_t *lead = 0;                        /* (the section's leader: the first of its players to make this change;
                                                 * the others mostly play it the same way, their timing their own) */
        int fol = 0;
        {
            int k;
            for (k = 0; k < PVL_N; k++)
                if (pvl[k].gen == pvl_gen && pvl[k].ins == v->ins && pvl[k].n0 == a0 && pvl[k].n1 == a1)
                    break;
            if (k < PVL_N) {
                if (pvo_rand() < bwt.fol) {
                    lead = &pvl[k];
                    fol = 1;
                }
            } else
                for (k = 0; k < PVL_N; k++)
                    if (pvl[k].gen != pvl_gen) {
                        pvl[k] = (pvl_t){pvl_gen, v->ins, v->str, v->pos, 0, 0, 0, 0, -1, 0, (int8_t)a0, (int8_t)a1};
                        lead = &pvl[k];
                        break;
                    }
        }
        int gon = !quick && pv_each(i, 0.37f) < 0.65f * fm_maxf(gi, bwt.glbig);   /* (a glide: as the leader) */
        if (lead && fol && lead->gld)
            gon = lead->gld - 1;
        else if (lead && !fol)
            lead->gld = (uint8_t)(gon + 1);
        const float G = gon ? pvb_g * rg * (0.7f + 0.6f * rg) : 0.0f,
                    late = pvo_rand() * (0.06f + 0.25f * G);
        v->tn = 0.0f;
        v->k0 = v->kl;                          /* (the spread goes on from where it was: no jump at the change) */
        v->ac = note >= 64.0f && pvo_rand() < bwt.acc ? fm_clampf((pv.Ft - 0.3f) * 2.5f, 0.0f, 1.0f) : 0.0f;
        if (v->ac > 0.0f)
            v->vo = -1.2f;
        const float gt = G > 0.0f ? fm_maxf(G - 0.6f * late, 0.06f) * (0.9f + 0.2f * pvo_rand()) : 0.0f;
        const float n0 = v->nt;                 /* (the note it leaves) */
        v->nt = note;
        v->ns = 0.0f;
        v->gs = 0.0f;
        int sh = 0;
        int leap = 0;
        int fk = G > 0.0f ? -1 : pv_finger(v, (int)fm_floorf(n0 + 0.5f), (int)fm_floorf(note + 0.5f), &sh);
        if (fk >= 0 && pvb_g >= 0.0f && fm_fabsf(note - n0) >= bwt.gli1 && pv_each(i, 0.53f) < bwt.lgp[v->ins & 3]) {
            sh = (int)fm_floorf(note + 0.5f) - (int)fm_floorf(n0 + 0.5f);   /* (a leap, legato: some players slide the
                                                 * whole way, lightly, at any height) */
            fk = 2;
            leap = 1;
        }
        if (fk >= 0 && lead) {                  /* (the leader's fingering, when it took one) */
            if (fol && lead->fk >= 0) {
                fk = lead->fk;
                sh = lead->sh;
                v->str = lead->str;
                v->pos = lead->pos;
                leap = lead->leap;
            } else if (!fol) {
                lead->str = v->str;
                lead->pos = v->pos;
                lead->leap = (uint8_t)leap;
                lead->fk = (int8_t)fk;
                lead->sh = (int8_t)sh;
            } else
                lead = 0, fol = 0;              /* (it glided, this one didn't: its own way, and no one's leader) */
        }
        /* a shift's slide: quick (30-60 ms at pp, a little longer loud), longer for a longer shift */
        const int ash = sh < 0 ? -sh : sh;
        const float tg = fk >= 2 ? (0.025f + 0.006f * (float)ash + bwt.shl * (float)(ash > 4 ? ash - 4 : 0)) *
                                   (0.8f + 0.5f * pvo_rand()) * (0.85f + 0.3f * pv.Ft) * (sh < 0 ? 1.0f + 0.25f * bwt.shdn * fm_clampf((float)(-sh - 2) * 0.2f, 0.0f, 1.0f) : 1.0f) : 0.0f;
        v->xs = (uint8_t)(fk == 3 && ash >= 2 && pvo_rand() < bwt.shs);   /* (onto another string, the hand moving:
                                                 * heard as a slide on the new string, now and then) */
        if (lead && fol)
            v->xs = lead->xs;
        else if (lead)
            lead->xs = v->xs;
        if (G > 0.0f)
            pv_place(v, (int)fm_floorf(note + 0.5f), i);
        /* a finger's change: put down (up the string) it settles in over 12-24 ms, lifted (down) or on
         * another string it's quicker, 6-10 ms */
        const float tf = fk == 0 && note > n0 ? bwt.slur_t * (1.5f + 1.5f * pvo_rand())
                       : fk == 1 || (fk == 3 && !v->xs) ? bwt.xct * (0.75f + 0.5f * pvo_rand())   /* (onto another string:
                                                 * the bow rolling over, softer) */
                       : fk == 0 ? bwt.slur_t * (0.75f + 0.5f * pvo_rand()) : bwt.slur_t * (1.0f + pvo_rand());
        int slurred = G > 0.0f || leap ? pvo_rand() < bwt.gsl : pvo_rand() < (quick ? bwt.slq : bwt.slur + 0.1f * pv.Ft);
        if (lead && fol && lead->slr)           /* (the leader's bowing too) */
            slurred = lead->slr - 1;
        else if (lead && !fol)
            lead->slr = (uint8_t)(slurred + 1);
        if (slurred) {   /* (a glide too, mostly) */
            /* slurred: the new note under the same bow, a finger's change over 20-45 ms, the players not
             * quite together (up to 50 ms at pp, 110 at fff); the bow turns when it runs out, as it would */
            v->gc = -fm_maxf(G > 0.0f ? late : pvo_rand() * (0.05f + 0.06f * pv.Ft) * bwt.landw, 0.001f);
            v->gv = gt > 0.0f ? 1.0f / gt : fk >= 2 ? 1.0f / tg : 1.0f / tf;
            v->gs = fk == 2 || v->xs ? (float)sh : fk == 3 ? (sh > 0 ? 0.15f : -0.15f) : 0.0f;
            v->cut &= (uint8_t)~24u;
            v->lvl = lvl;
            v->gl = fm_cosf((pan + 1.0f) * (FM_PI * 0.25f));
            v->gr = fm_sinf((pan + 1.0f) * (FM_PI * 0.25f));
            return;
        }
        const float q = 1.0f - pv.Ft;           /* a change turned on: the bow slowing into it from the
                                                 * key, so not at once, and the players further apart when quiet */
        /* (a shift or a slide: in the old bow, the bow turning as it arrives; a glide played as one: on the new bow,
         * the turn first) */
        const float tt = G > 0.0f ? late + 0.03f + 0.03f * pvo_rand()
                       : fm_maxf(bwt.ct0 * (0.4f + q) + pvo_rand() * (0.05f + 0.08f * q) * bwt.landw, fk >= 2 ? tg + 0.01f : 0.0f);
        v->gc = -(G > 0.0f ? late : fm_maxf(tt - (fk >= 2 ? tg : 0.5f * tf), 0.001f));   /* (a shift slides into
                                                 * the turn; a finger lands with it) */
        v->gv = gt > 0.0f ? 1.0f / gt : fk >= 2 ? 1.0f / tg : 1.0f / tf;
        v->gs = fk == 2 || v->xs ? (float)sh : fk == 3 ? (sh > 0 ? 0.15f : -0.15f) : 0.0f;   /* (onto another string: the
                                                 * old finger lifted as the hand goes, a hint of it) */
        v->bp = pv_bow_at(v);                   /* (the stroke cut short: the next from here) */
        v->tb = fm_maxf(tt, 0.001f);
        v->tl = v->tb;
        if (G <= 0.0f) {
            v->cut = (uint8_t)((v->cut & ~16u) | 8u);
            v->tw = v->tb;                      /* (its way in, pv_run) */
        }
        v->lvl = lvl;
        v->gl = fm_cosf((pan + 1.0f) * (FM_PI * 0.25f));
        v->gr = fm_sinf((pan + 1.0f) * (FM_PI * 0.25f));
        return;
    }
    if (wave != v->wave && v->amp > 0.0f)       /* another wave on a sounding voice: it comes in anew */
        glide = 0.0f;
    v->wave = wave;
    const float t = (pan + 1.0f) * (FM_PI * 0.25f);
    if (glide > 0.0f && v->amp > 0.0f) {        /* sounding: it glides there */
        v->nt = note;
        v->ns = fm_maxf(fm_fabsf(note - v->note), 0.01f) / glide;
    } else {
        if (wave == PV_BOWED && fm_fabsf(note - v->nt) > 0.5f)
            pv_place(v, (int)fm_floorf(note + 0.5f), i);
        v->note = v->nt = note;
        v->ns = 0.0f;
    }
    v->gl = fm_cosf(t);
    v->gr = fm_sinf(t);
    v->lvl = lvl;
    if (lvl > 0.0f)
        pv.live = 1;
}
/* THE PAD'S FIGURE (an ostinato, P_PAD_FIG: DR_OST_*): on the steps of its own Division at the arp's Tempo (or the
 * MIDI clock), whether the arp plays or not, the pad's upper sections a chord tone (the neighbour's, a scale step)
 * off their notes, each step a legato change (Bowed: its players' own, at their bows; the others a quick glide),
 * while the drones keep the chord. A figure's moves by tone: 2 3 4 low to
 * high, then the octave over 4 (Strings' and Bowed's own section; elsewhere the octave goes with its tone). ost_w
 * the step's, ost_d the setup's (pad_chord_set_at takes them up with the rest, for the second core) */
#define OST_NB 9                                 /* (a move of a scale step, not a chord tone: up, or -OST_NB down) */
#define OST_GL 0.04f                             /* (s) a step's glide, where the pad's voices glide */
static const int8_t OST_FIG[DR_OST_N][6][4] = {
    {{0, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, 0}, {0, 1, 0, 0}},                                  /* rock */
    {{0, 0, 0, 0}, {0, 1, 0, 0}},                                                                /* rock light */
    {{0, 0, 0, 1}, {0, 0, 1, 1}, {0, 0, 0, 1}, {0, 0, 1, 0}, {0, 0, 1, 1}, {0, 0, 1, 0}},       /* triplets */
    {{0, 1, 0, -1}, {1, 0, -1, 0}, {0, -1, 0, 1}, {-1, 0, 1, 0}},                                /* turns */
    {{0, 0, 0, 0}, {0, 0, OST_NB, 0}, {0, 0, 0, 0}, {-OST_NB, 0, 0, 0}}};                        /* neighbour */
static const uint8_t OST_LEN[DR_OST_N] = {4, 2, 6, 4, 4};
static int8_t ost_w[4], ost_d[4];
static uint8_t ost_on;
static uint32_t ost_step;
static float ost_ph;
/* a note x moved d of the chord's tones (ct, n of them, in any octave: each pitch class the pad plays once) up or
 * down; *j the tone it lands on. The neighbour's: a whole step, a half where the whole would be a tritone over the
 * bass (b) */
static float ost_move(float x, int d, const float *ct, int n, float b, int *j)
{
    if (d == OST_NB || d == -OST_NB) {
        const float s = d > 0 ? 2.0f : -2.0f;
        const int iv = (((int)fm_floorf(x + s - b + 0.5f)) % 12 + 12) % 12;
        return x + (iv == 6 ? 0.5f * s : s);
    }
    for (; d; d += d > 0 ? -1 : 1) {
        float y = d > 0 ? 1e9f : -1e9f;
        int a;
        for (a = 0; a < n; a++) {
            const float c = d > 0 ? ct[a] + 12.0f * (fm_floorf((x + 0.5f - ct[a]) * (1.0f / 12.0f)) + 1.0f)
                                  : ct[a] - 12.0f * (fm_floorf((ct[a] - x + 0.5f) * (1.0f / 12.0f)) + 1.0f);
            if (d > 0 ? c < y : c > y)
                y = c, *j = a;
        }
        x = y;
    }
    return x;
}
static void pad_chord_set(float glide, int thick)   /* the sounding half's notes, spread and levels, as Thickness says */
{
    pvl_gen = (uint8_t)(pvl_gen == 255u ? 1u : pvl_gen + 1u);   /* (a new change: its leaders anew) */
    const padkind_t *pk = &PAD_KIND[pad_kind];
    const float t = (float)thick * 0.01f, sp = 0.4f + 0.5f * t;
    const float lvl = fm_minf(0.5f + 0.5f * t, 1.0f);
    const int v0 = padc_bank * PADC_HALF;
    float tone[4];
    int on[4], k, i, c, n = 0;
    pvu.n = 0;
    tone[0] = (float)chs_main[0] * 0.01f;
    tone[1] = (float)(chs_main[0] + (chs_pon[0] ? chs_iv[0] : 0)) * 0.01f;
    tone[2] = (float)chs_main[1] * 0.01f;
    tone[3] = (float)(chs_main[1] + chs_iv[1]) * 0.01f;
    on[0] = on[2] = 1;
    on[1] = chs_pon[0];
    on[3] = chs_pon[1] && !ar.triad;             /* (a triad: the voicing's least needed tone left out) */
#ifndef PV_NO_SORT
    if (pk->body || pk->force > 0.0f) {          /* (voicing) Strings and Bowed: the upper tones low to high, a tone
                                                 * left out first, so each section plays its own register (the top
                                                 * the violins), whatever order the drones' chord has them in */
        int a, b;
#ifdef PV_FOLD_TOP
        for (a = 1; a < 4; a++)                  /* (a tone above the top folded down an octave) */
            while (on[a] && tone[a] > PV_FOLD_TOP && tone[a] - 12.0f > tone[0])
                tone[a] -= 12.0f;
#endif
        for (a = 1; a < 4; a++)
            for (b = a; b > 1 && (on[b - 1] > on[b] || (on[b - 1] == on[b] && tone[b - 1] > tone[b])); b--) {
                const float tt = tone[b]; const int to = on[b];
                tone[b] = tone[b - 1]; on[b] = on[b - 1];
                tone[b - 1] = tt; on[b - 1] = to;
            }
    }
#endif
    if (bwt.ji > 0.0f && pk->force > 0.0f) {      /* just intonation: each upper tone tuned to the bass as a
                                                 * section would by ear (thirds low, minor thirds high, fifths a hair
                                                 * wide), not to equal temperament */
        static const float JI_C[12] = {0.0f, 11.7f, 3.9f, 15.6f, -13.7f, -2.0f, -9.8f, 2.0f, 13.7f, -15.6f, -3.9f, -11.7f};
        int a;
        for (a = 1; a < 4; a++) {
            int iv = (int)fm_floorf(tone[a] - tone[0] + 0.5f) % 12;
            iv += iv < 0 ? 12 : 0;
            tone[a] += bwt.jim ? 0.0f : bwt.ji * 0.01f * JI_C[iv];
        }
    }
    float jc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (bwt.jim && bwt.ji > 0.0f && pk->force > 0.0f) {   /* only the thirds and sixths over the bass (a
                                                 * major third 14 c low, a minor one 16 high), and a tone a fifth over
                                                 * one of them with it, so no fifth goes out: drifted toward (pv_run) */
        static const float JI3[12] = {0.0f, 0.0f, 0.0f, 15.6f, -13.7f, 0.0f, 0.0f, 0.0f, 13.7f, -15.6f, 0.0f, 0.0f};
        int a, b;
        for (a = 1; a < 4; a++) {
            int iv = (int)fm_floorf(tone[a] - tone[0] + 0.5f) % 12;
            iv += iv < 0 ? 12 : 0;
            jc[a] = bwt.ji * JI3[iv];
        }
        for (a = 1; a < 4; a++)
            for (b = 1; b < 4; b++) {
                int iv = (int)fm_floorf(tone[b] - tone[a] + 0.5f) % 12, ib = (int)fm_floorf(tone[b] - tone[0] + 0.5f) % 12;
                iv += iv < 0 ? 12 : 0;
                ib += ib < 0 ? 12 : 0;
                if (b != a && iv == 7 && jc[a] != 0.0f && JI3[ib] == 0.0f && ib != 0 && ib != 7)
                    jc[b] = jc[a];
            }
    }
    float ct[4 + DR_PAD_NSEC];                   /* (a figure's) the chord's tones: the drones', and Bowed's sections'
                                                 * own notes (Height's Pairs: a tone only they play) */
    int cj[4 + DR_PAD_NSEC], nct = 0;            /* ... each one's tone (for its tuning), or -1 */
    if (ost_d[0] | ost_d[1] | ost_d[2] | ost_d[3]) {
        for (i = 0; i < 4 + DR_PAD_NSEC; i++) {
            const int own = i >= 4 && pk->force > 0.0f && chs_sec[i - 4];
            const float x = i < 4 ? tone[i] : (float)chs_sec[i - 4] * 0.01f;
            int a;
            if (i < 4 ? !on[i] : !own)
                continue;
            for (a = 0; a < nct; a++) {
                const float dd = x - ct[a] - 12.0f * fm_floorf((x - ct[a]) * (1.0f / 12.0f) + 0.5f);
                if (dd > -0.5f && dd < 0.5f)
                    break;
            }
            if (a == nct) {
                ct[nct] = x;
                cj[nct++] = i < 4 ? i : -1;
            }
        }
    }
    for (k = 0; k < pk->n; k++) {
        const padsec_t *q = &pk->sec[k];
        const float det = q->d0 + q->dd * t;
        const float f = q->t1 > q->t0 ? fm_clampf((t - q->t0) / (q->t1 - q->t0), 0.0f, 1.0f) : 1.0f;
        const float l = (q->lvl == 1.0f ? lvl : lvl * q->lvl) * f;
        for (i = 0; i < 4; i++) {
            if (!(q->tones >> i & 1u))
                continue;
            int ti = i;
            while (q->body && ti > 0 && !on[ti])  /* (a section's tone left out: it doubles the one under it) */
                ti--;
            const int own = pk->force > 0.0f && k < DR_PAD_NSEC && chs_sec[k];   /* (Bowed: a section's own note) */
            const int r = q->tones == 8 && q->oct == 1 ? 3 : i - 1;   /* (its move in a figure: by tone, or the octave's) */
            int tj = ti;
            float nt = own ? (float)chs_sec[k] * 0.01f : tone[ti] + (float)(12 * q->oct);
            if (r >= 0 && ost_d[r] && nct) {
                int a = -1;
                nt = ost_move(nt, ost_d[r], ct, nct, tone[0], &a);
                tj = a >= 0 && cj[a] >= 0 ? cj[a] : ti;
            }
            int heard = (on[ti] || own) && (q->oct >= 0 || nt * 100.0f >= PAD_SUB_LO);
#ifdef PV_ONLY_K                                 /* (a test: only these sections, a bit each: 1 celli, 2 and 4 violas,
                                                 * 8 violins, 16 their octave, 32 basses) */
            heard = heard && (PV_ONLY_K >> k & 1);
#endif
#ifdef PV_ONLY_SEC                               /* (a test: one section alone, at one tone) */
            heard = heard && k == PV_ONLY_SEC && i == (PV_ONLY_SEC == 1 ? 1 : i);
#endif
            const float dx = pk->force > 0.0f ? bwt.detx : 1.0f;   /* (Bowed: its players' spread, x) */
            const int uni = pk->force > 0.0f && q->body && q->tones == 8 && q->oct == 1;   /* (the octave violins) */
            for (c = 0; c < q->copies && n < PADC_HALF; c++, n++) {
                const float o = q->copies > 1 ? (float)(2 * c) / (float)(q->copies - 1) - 1.0f : 0.0f;
                /* (a section's players: their places and their tunings shuffled, so the flattest isn't the leftmost) */
                const int cd = q->body ? (c * (q->copies % 3 ? 3 : 2) + 1) % q->copies : c;
                const float od = q->copies > 1 ? (float)(2 * cd) / (float)(q->copies - 1) - 1.0f : 0.0f;
                /* (Bowed: Thickness is how many play (Frej, 2026-12-01), each player in over 0.15 of it in turn from
                 * t0 to t1, the first from the start; near 0 a quartet, the whole section by 60) */
                const float tc = q->t0 + (q->t1 - q->t0) * (float)c / (float)q->copies;
                const float lb = c == 0 && q->t0 <= 0.0f ? q->lvl : q->lvl * fm_clampf((t - tc) * (1.0f / 0.15f), 0.0f, 1.0f);
                pv.v[v0 + n].ins = (uint8_t)(q->body == PVS_CELLO ? PV_VC : q->body == PVS_BASS ? PV_DB
                                             : q->tones == 8 ? PV_VLN : PV_VLA);
#ifdef PV_ONLY_ONE                               /* (a test: one player of each section) */
                if (c)
                    heard = 0;
#endif
                const float off = q->copies > 1 ? o * det * dx : det, pan = (q->body ? od : o) * sp * q->w;
                const float lv = heard ? (q->body ? lb : l) * (pk->force > 0.0f ? bwt.secg[k & 7] : 1.0f) : 0.0f;
                if (uni && pvu.n < PVU_N) {     /* (the unison's players, as the chord has them) */
                    pvu.i[pvu.n] = (uint8_t)(v0 + n);
                    pvu.off[pvu.n] = off;
                    pvu.pan[pvu.n] = pan;
                    pvu.lv[pvu.n] = lv;
                    pvu.nt[pvu.n++] = nt + off;
                }
                pad_voice_set(v0 + n, q->wave, uni && pvu.ag ? pvu.an + off : nt + off, pan, uni && pvu.out ? 0.0f : lv,
                              glide, i ? pk->scoop : 0.0f, q->body);
                pv.v[v0 + n].cut &= 24u;              /* (a change's turn kept) */
                pv.v[v0 + n].od = 100.0f * (q->copies > 1 ? o * det * dx : det);
                pv.v[v0 + n].jt = jc[tj];
            }
        }
    }
    for (k = n; k < padc_nv; k++)                /* (fewer than before: the rest released) */
        pv.v[v0 + k].lvl = 0.0f;
    padc_nv = (uint8_t)n;
}
/* the pad's Attack, Release or Glide: Snap's time for the pad, x2 each 50 (a quarter .. four times; 0: as it is) */
static float pad_tf(int p) { return par[p] ? fm_exp2f((float)par[p] * 0.02f) : 1.0f; }
static void pad_chord_off(float rel)             /* the sounding half released, over rel s (0: as it was) */
{
    int k;
    if (rel > 0.0f)
        pv.rel = 1.0f / (rel * pad_tf(P_PAD_REL));
    pv.relb = bwt.rlt > 0.0f ? 1.0f / (bwt.rlt * pad_tf(P_PAD_REL)) : pv.rel;   /* (Bowed: as its bow, not Snap) */
    for (k = 0; k < padc_nv; k++)
        pv.v[padc_bank * PADC_HALF + k].lvl = 0.0f;
    padc_on = 0;
    padc_nv = 0;
}
/* Bowed, a marcato change (Snap's pad part, or after a rest): a player still sounding takes its new note on the same
 * string with a new stroke (its slot on the new half takes over the old one's state), as a player changes note
 * without a new voice. A player leaping more than a fourth comes in fresh on the new half while the old lets go
 * (~50 ms), but at most PVB_FRESH a change, the highest first: the rest restrike too, so a change never sounds
 * (or costs) twice the players (Frej, 2026-12-01) */
static void pvb_marcato(void)
{
    const int n0 = padc_bank * PADC_HALF, o0 = (padc_bank ^ 1u) * PADC_HALF;
    uint8_t leap[PADC_HALF];
    int k, j, nl = 0;
    for (k = 0; k < PADC_HALF; k++) {
        const pv_t *nv = &pv.v[n0 + k], *ov = &pv.v[o0 + k];
        leap[k] = 0;
        if (ov->wave == PV_BOWED && ov->amp > 0.0f && nv->lvl > 0.0f && fm_fabsf(nv->nt - ov->nt) > 5.01f)
            leap[k] = 1, nl++;
    }
    for (; nl > PVB_FRESH; nl--) {               /* (too many leaps: the lowest restrike instead) */
        j = -1;
        for (k = 0; k < PADC_HALF; k++)
            if (leap[k] && (j < 0 || pv.v[n0 + k].nt < pv.v[n0 + j].nt))
                j = k;
        leap[j] = 0;
    }
    for (k = 0; k < PADC_HALF; k++) {
        pv_t *nv = &pv.v[n0 + k], *ov = &pv.v[o0 + k];
        if (ov->wave != PV_BOWED || ov->amp <= 0.0f)
            continue;
        if (leap[k] || nv->lvl <= 0.0f || nv->wave != PV_BOWED) {
            ov->cut = 2u;                       /* (let go) */
            continue;
        }
        {                                       /* the same player, a new stroke on its new note a moment after the
                                                 * key (up to 30 ms) */
            const float nt = nv->nt, lvl = nv->lvl, gl = nv->gl, gr = nv->gr, pk = nv->pk, jt = nv->jt;
            *nv = *ov;
            nv->nt = nt;
            nv->jt = jt;
            nv->ns = 0.0f;
            nv->lvl = lvl;
            nv->gl = gl;
            nv->gr = gr;
            nv->pk = pk;
            nv->gc = -(0.001f + 0.03f * pvo_rand());
            nv->gv = 1e6f;
            nv->gs = 0.0f;
            nv->xs = 0;
            pv_place(nv, (int)fm_floorf(nt + 0.5f), k);
            nv->cut = 4u;
            nv->sk = 0;
            ov->amp = ov->lvl = 0.0f;
            ov->sk = ov->cut = 0;
        }
    }
}
#ifndef PV_DEFER
#define PV_DEFER (!BOWED_FULL)                   /* 1: a change's setup of the pad's players (pad_chord_set,
                                                  * pvb_marcato) runs at the start of the pad's job, on the second
                                                  * core, not in the first core's frame (the same samples) */
#endif
/* (PV_DEFER) a change's setup of the players, kept for the start of the pad's job: what it reads that the first core
 * changes before then (Thickness, after the macros) kept with it; any later command runs it first, as it was */
static uint8_t pvd_on, pvd_mc, pvd_ran;
static int16_t pvd_th;
static float pvd_gl, pvd_g, pvd_ft;
static void pvd_flush(void)
{
    if (!pvd_on)
        return;
    const float ft = pv.Ft;                      /* (the bow's force as it was then: pad_follow has moved on) */
    pvd_on = 0;
    pv.Ft = pvd_ft;
    pvb_g = pvd_g;
    pad_chord_set(pvd_gl, pvd_th);
    pvb_g = -1.0f;
    if (pvd_mc)
        pvb_marcato();
    pv.Ft = ft;
    pvd_ran = 1;
}
static void pad_chord_set_at(float glide, float g, int mc)   /* the setup, now or at the job's start */
{
    int r;
    pvd_flush();
    for (r = 0; r < 4; r++)
        ost_d[r] = ost_w[r];
    pvd_on = 1;
    pvd_gl = glide;
    pvd_g = g;
    pvd_mc = (uint8_t)mc;
    pvd_th = par[P_THICK];
    pvd_ft = pv.Ft;
    if (!PV_DEFER || PAD_KIND[pad_kind].force <= 0.0f)
        pvd_flush();
}

/* as Snap says: a wash or legato glides the sounding voices to the new notes (over the drones' time); a pad's change
 * brings them in on the other half over its attack while the old release over its own (snap_att, snap_brel) */
static void ost_start(void)                      /* a chord in: the figure from its start (but on a MIDI clock's count) */
{
    const int f = par[P_PAD_FIG] - 1;
    int r;
    if (f < 0 || f >= DR_OST_N)
        return;
    if (dr_ext_spb <= 0.0f)
        ost_step = 0, ost_ph = 0.0f;
    for (r = 0; r < 4; r++)
        ost_w[r] = OST_FIG[f][ost_step % OST_LEN[f]][r];
}
static void pad_chord(int on, int snap)          /* a chord in or let go */
{
    const int in = on && par[P_THICK] > 0 && fade_target > 0.0f;
    pvu.out = 0;                                 /* (the unison's players back on the chord's note) */
    if (in && !padc_on)                          /* (afresh; a change, Height's too, keeps its place) */
        ost_start();
    if (in && padc_on && snap < DR_SNAP_PAD) {
        /* (Bowed: each player takes its note at its own bow's turn; a wash glides there, a quarter of the drones'
         * time, up to 1 s; legato goes straight to it) */
        pad_chord_set_at(snap_ms(snap) * 0.001f * pad_tf(P_PAD_GLIDE),
                         snap < DR_SNAP_LEGATO ? fm_minf(0.25f * 0.001f * snap_ms(snap), 1.0f) * pad_tf(P_PAD_GLIDE) : 0.0f, 0);
        return;
    }
    if (padc_on)
        pad_chord_off(snap >= DR_SNAP_PAD ? snap_brel(snap) : snap_rel(snap));
    if (!in)
        return;
    padc_bank ^= 1u;
    padc_on = 1;
    pv.att = 1.0f / (snap_att(snap) * pad_tf(P_PAD_ATT));
    pad_chord_set_at(0.0f, -1.0f, PAD_KIND[pad_kind].force > 0.0f);
}
static void chord_rest(int snap, int bass)
{
    if (!ch_on)
        return;
    cr.rest = cr.rp = 1;
    cr.bkr = (uint8_t)bass;
    if (padc_on)
        pad_chord_off(snap_rel(snap));
    cr.gr = -1.0f / (snap_rel(snap) * DR_SR);
    if (fade <= 0.0f)
        cr.g = cr.g0 = 0.0f;
}
static void chord_go(int on, int snap)            /* on: 0 let go, 1 the chord sent, 2 a rest, 3 one keeping the bass */
{
    if (on >= 2) {
        chord_rest(snap, on == 3);
        return;
    }
    const int moved = cr.rest && !cr.rp;         /* after a rest, its notes already where they're going */
    pad_chord(on, snap);
    /* the same bass as before: it carries on through a change, never dipping */
    cr.bk = (uint8_t)(on && ch_on && grp[0].con && fm_fabsf(grp[0].cp - (float)chs_main[0] * 0.01f) < 0.001f);
    cr.bkr = 0;
    ch_on = (uint8_t)on;
    ch_ms = snap_ms(snap);
    mac_dirty = 1;                               /* the voicing under a chord (macro_apply) */
    if (cr.rest) {                               /* back in from the rest: over the attack */
        cr.rest = cr.rp = 0;
        cr.gr = 1.0f / ((snap >= DR_SNAP_PAD ? snap_att(snap) : 0.25f) * DR_SR);
        if (moved || fade <= 0.0f) {             /* (other notes than the rest took: there from near silence) */
            if (fade <= 0.0f)
                cr.g = cr.g0 = 1.0f;
            chord_swap();
            return;
        }
        if (snap >= DR_SNAP_PAD) {               /* not quiet yet: a pad's change, back up from where the release
                                                  * got to over the attack */
            ch_pa *= cr.g;
            ch_pat = snap_att(snap);
            cr.g = 1.0f;
        }
    }
    chord_swap();
    if (on && fade > 0.0f && ch_dip > 0.0f && ch_ms > 0.0f) {   /* chord to chord: the glide under Dip */
        ch_dp = 0.0f;
        ch_dr = 1000.0f / (ch_ms * DR_SR);
    }
    if (snap >= DR_SNAP_PAD && fade > 0.0f) {    /* a pad's: the effects' tails cut while it changes */
        ch_pr = 1.0f;
        ch_brel = snap_brel(snap);
        ch_k = snap_cut(snap);
    } else if (fade <= 0.0f) {                   /* nothing heard: at once */
        ch_pa = ch_pa0 = 1.0f;
    }
}
static void rest_run(uint32_t n)                 /* a rest's release, or its way back in (in the flash) */
{
    cr.g = fm_clampf(cr.g + (float)n * cr.gr, 0.0f, 1.0f);
    if (cr.g >= 1.0f)
        cr.gr = 0.0f;
    if (cr.rp && cr.g < CH_REST_TAKE) {          /* quiet enough: to the next chord's notes */
        cr.rp = 0;
        ch_ms = CH_REST_GLIDE;
        chord_swap();
    }
}
static void chord_run(uint32_t n)                /* the attack, the release and a rest's, a block on */
{
    ch_pa0 = ch_pa;
    cr.g0 = cr.g;
    if (cr.gr != 0.0f)
        rest_run(n);
    if (ch_pa < 1.0f)
        ch_pa = fm_minf(ch_pa + (float)n * (1.0f / (ch_pat * DR_SR)), 1.0f);
    ch_dg0 = ch_dg;
    if (ch_dp < 1.0f) {                          /* Dip, through the glide */
        ch_dp = fm_minf(ch_dp + (float)n * ch_dr, 1.0f);
        ch_dg = 1.0f - ch_dip * (0.5f - 0.5f * fm_cosf(6.2831853f * ch_dp));
    }
    if (ch_pr > 0.0f)
        ch_pr = fm_maxf(ch_pr - (float)n * (1.0f / (ch_brel * DR_SR)), 0.0f);
    cr.q0 = ch_pa0 * cr.g0 * ch_dg0;
    cr.q = ch_pa * cr.g * ch_dg;
    /* the bass: in over 40 ms after a rest, unless it carries on */
    cr.b0 = (cr.bk ? 1.0f : fm_minf(ch_pa0 * ch_pat * 25.0f, 1.0f) * ch_dg0) * (cr.bkr ? 1.0f : cr.g0);
    cr.b = (cr.bk ? 1.0f : fm_minf(ch_pa * ch_pat * 25.0f, 1.0f) * ch_dg) * (cr.bkr ? 1.0f : cr.g);
}
DR_FAR_FN(void, chord_run, (uint32_t))          /* (in the flash: a block's, and the RAM is full) */
static void drain(void)
{
    pvd_flush();                                 /* (a setup its job didn't run: here, now) */
    while (q_r != q_w) {
        uint32_t c = q[q_r % QN];
        int a = (int)(c >> 16 & 0xFFu), b = (int)(int16_t)(c & 0xFFFFu);
        BARRIER();
        q_r++;
        pvd_flush();                             /* (a change's setup kept for the job: first, as it was) */
        switch (c >> 24) {
        case C_GEST:
            if (a < DR_NGEST) {
                gam[a] = fm_clampf((float)b * 0.001f, 0.0f, 1.0f);
                mac_dirty = 1;
            }
            break;
        case C_SET:
            if (a < DR_NPARAMS) {
                base[a] = (int16_t)(b < PARAMS[a].lo ? PARAMS[a].lo : b > PARAMS[a].hi ? PARAMS[a].hi : b);
                par[a] = (int16_t)heard(a);    /* with the macros' offset on it, if any */
                if (a == P_II_OUT) {           /* a drone out on its own: it fades as a voice does */
                    grp[0].gtarget = DR_OUT(base[a], 0) ? 0.0f : 1.0f;
                    grp[1].gtarget = DR_OUT(base[a], 1) ? 0.0f : 1.0f;
                }
                if (a == P_THICK && ch_on && !cr.rest) {   /* the pad follows: in, out, or wider */
                    if (par[a] <= 0 && padc_on)
                        pad_chord_off(0.0f);
                    else if (par[a] > 0 && padc_on)
                        pad_chord_set_at(0.0f, -1.0f, 0);
                    else if (par[a] > 0 && fade_target > 0.0f)
                        pad_chord(1, DR_SNAP_PAD);
                }
                if ((a >= P_WANDER && a <= P_SPACE) || live_on())
                    mac_dirty = 1;             /* an amount or a depth, or any value under a live macro (its moves
                                                * reach from the value): the offsets again */
                {   /* its glide: a step a sample, to arrive over the time asked for (or 25 ms) */
                    float ms = pslide_ms[a] ? (float)pslide_ms[a] : 25.0f;
                    pfstep[a] = fm_maxf(fm_fabsf((float)par[a] - pfs[a]) * 1000.0f / (ms * DR_SR), 1e-7f);
                    pslide_ms[a] = 0;
                }
                if (a < P_XMOD && a % GP_N == GP_PITCH) {   /* a pitch: a slide asked for (the Glide after it) */
                    grp_t *v = &grp[a / GP_N];
                    float d = fm_fabsf((float)par[a] * 0.01f - v->st);
                    if (!v->con)                /* (a chord holds the pitch: its own slide stays) */
                        v->slide = v->slide_ms ? fm_maxf(d * (float)CR * 1000.0f / ((float)v->slide_ms * DR_SR), 1e-5f) : 0.0f;
                    v->slide_ms = 0;
                } else if (a == P_PLINK_OFF) {  /* the link offset slides as drone II's pitch would */
                    grp_t *v = &grp[1];
                    float d = fm_fabsf((float)par[a] * 0.01f - v->lofs);
                    v->lslide = v->slide_ms ? fm_maxf(d * (float)CR * 1000.0f / ((float)v->slide_ms * DR_SR), 1e-5f) : 0.0f;
                    v->slide_ms = 0;
                }
            }
            break;
        case C_LFO_RESET:
            lfo_restart();
            break;
        case C_SEED: {                           /* the random ones from somewhere new (the UI, at the first PLAY) */
            uint32_t x = ((uint32_t)a << 16 | ((uint32_t)b & 0xFFFFu)) * 0x9E3779B1u;
            lfo_seed ^= x;
            rng ^= x * 0x85EBCA6Bu;
            if (!lfo_seed)
                lfo_seed = 1u;
            if (!rng)
                rng = 1u;
            break;
        }
        case C_PSLIDE:
            if (a < DR_NPARAMS)
                pslide_ms[a] = (uint16_t)(b < 1 ? 1 : b > 30000 ? 30000 : b);
            break;
        case C_SLIDE:
            if (a < DR_NGROUPS)
                grp[a].slide_ms = (uint16_t)(b < 1 ? 1 : b > 30000 ? 30000 : b);
            break;
        case C_PLAY:
            fade_target = a ? 1.0f : 0.0f;
            if (!a && padc_on)
                pad_chord_off(0.0f);
            else if (a && ch_on && !cr.rest && !padc_on)   /* (started again: the pad's chord back, as it was) */
                pad_chord(1, DR_SNAP_PAD);
            break;
        case C_DUCK:
            duck_to = a ? 0.0f : 1.0f;
            break;
        case C_CHORD:
            if (a >= 8 && a < 8 + DR_PAD_NSEC)
                chs_sec[a - 8] = (int16_t)b;
            else if (a / 4 < DR_NGROUPS) {
                if (a % 4 == 0)
                    chs_main[a / 4] = (int16_t)b;
                else if (a % 4 == 1)
                    chs_iv[a / 4] = (int16_t)b;
                else
                    chs_pon[a / 4] = (uint8_t)(b != 0);
            }
            break;
        case C_CHORD_GO:
            chord_go(b, a);
            break;
        case C_VOICE:
            if (a < DR_NGROUPS)
                grp[a].gtarget = b ? 1.0f : 0.0f;
            break;
        case C_LEAD:
            if (a == 2) {                      /* the kind */
                ld.kind = b;
                break;
            }
            if (a == 3) {                      /* the pressure */
                ld.prt = (float)b * (1.0f / 127.0f);
                break;
            }
            if (a == 4) {                      /* the player's: Glide (none: there at once) */
                ld_glk = b ? 1000.0f / (float)b : 1e9f;
                break;
            }
            if (a >= 5) {                      /* ... Vibrato, Press */
                *(a == 5 ? &ld_vibk : &ld_presk) = (float)b * 0.01f;
                break;
            }
            if (a && !ld.gate && ld.amp < 0.01f) {   /* from silence: the pitch there at once, the swell anew */
                ld.pitch = (float)b * 0.01f;
                ld.vib = 0.0f;
            }
            if (a && (!ld.gate || ld.amp < 0.3f))
                ld.fpk = 1.0f;                 /* a new phrase opens the filter; a legato note doesn't */
            ld.note = (float)b * 0.01f;
            ld.gate = a;
            ld.prt = a ? ld.prt : 0.0f;
            break;
        case C_PAD:
            if (a < PAD_G) {
                pv_t *v = &pv.v[a >> 2];
                if ((a & 3) == 0) {
                    v->note = v->nt = (float)b * 0.01f;
                    v->ns = 0.0f;
                }
                else if ((a & 3) == 1) {
                    const float t = (float)(b + 100) * (FM_PI * 0.25f / 100.0f);   /* 0 .. pi / 2 */
                    v->gl = fm_cosf(t);
                    v->gr = fm_sinf(t);
                } else if ((a & 3) == 2) {
                    v->lvl = (float)b * 0.01f;
                    if (b)
                        pv.live = 1;
                } else {
                    v->wave = b;
                    v->bg = PVS_NONE;
                }
            } else if (a == PAD_G + 0)
                pv.att = 1000.0f / (float)b;
            else if (a == PAD_G + 1)
                pv.rel = 1000.0f / (float)b;
            else if (a == PAD_G + 2)
                pv.fct = (float)b * 0.01f;
            else if (a == PAD_G + 3)
                pv.k = 2.0f - 1.85f * (float)b * 0.01f;   /* Q 0.5 .. ~6.7 */
            else if (a == PAD_G + 4 && b != pad_kind) {
                pad_kind = (uint8_t)b;
                pv.fct = PAD_KIND[b].fc;
                pv.k = PAD_KIND[b].k;
                pv.cht = PAD_KIND[b].ch;
                pv.bt = PAD_KIND[b].body ? 1.0f : 0.0f;
                if (padc_on)
                    pad_chord_set_at(0.0f, -1.0f, 0);
            }
            break;
        case C_MIX:                            /* a layer's level: 0 dB its own; -31 off */
            mx_t[a] = b == 0 ? 1.0f : b <= -31 ? 0.0f : fm_exp2f((float)b * (1.0f / 6.0206f));
            break;
        case C_EXPR:                           /* the expression: 0 the background, 1 the lead and the arp */
            if (ex_t[a] != (int8_t)b && !a)
                mac_dirty = 1;                 /* (the drones' share: macro_apply) */
            ex_t[a] = (int8_t)b;
            break;
        case C_ARP:
            if (a == 255)
                ar.on = (uint8_t)(b != 0);
            else if (a == 0)
                ar.bpm = (uint8_t)(b < DR_ARP_BPM_MIN ? DR_ARP_BPM_MIN : b > DR_ARP_BPM_MAX ? DR_ARP_BPM_MAX : b);
            else if (a == 1)
                ar.div = (uint8_t)(b < 0 ? 0 : b >= DR_ARP_NDIV ? DR_ARP_NDIV - 1 : b);
            else if (a == 2)
                ar.pat = (uint8_t)(b < 0 ? 0 : b >= DR_ARP_NPAT ? DR_ARP_NPAT - 1 : b);
            else if (a == 3)
                ar.len = (uint8_t)(b < 0 ? 0 : b > 100 ? 100 : b);
            else if (a == 4)
                ar.wv = (int8_t)(b < -1 ? -1 : b > DR_SQUARE ? DR_SQUARE : b);
            else if (a == 5)
                ar.bright = (float)(b < -36 ? -36 : b > 12 ? 12 : b) * (1.0f / 12.0f);
            else if (a == 6)
                ar.shift = (float)(b < -12 ? -12 : b > 24 ? 24 : b);
            else if (a == 7)
                ar.triad = (uint8_t)(b != 0);
            else
                ar.lg = fm_exp2f((float)(b < -24 ? -24 : b > 6 ? 6 : b) * (1.0f / 6.0206f));
            break;
        case C_PANIC: {
            int g;
            for (g = 0; g < AR_N; g++)
                ar.v[g].env = ar.v[g].amp = 0.0f;
            ar.live = 0;
            ld.gate = 0;
            ld.amp = 0.0f;
            for (g = 0; g < DR_PAD_N; g++)
                pv.v[g].lvl = pv.v[g].amp = 0.0f;
            pv.live = padc_on = 0;
            fx_clear();                          /* silence now: the echoes and the tail too */
            fade = fade_target = 0.0f;
            for (g = 0; g < DR_NGROUPS; g++)
                grp[g].ic1 = grp[g].ic2 = grp[g].bc = 0.0f;
            for (g = 0; g < (int)FB_N; g++)      /* and nothing left to feed back */
                fb_ring[g] = 0.0f;
            fb_c = 1.0f;
            for (g = 0; g < 2; g++)              /* and the output filters' memories */
                spk[g][0] = spk[g][1] = hpc[g][0] = hpc[g][1] = 0.0f;
            break;
        }
        }
    }
}

/* ------------------------------------------------------------------ dsp --- */
/* polyBLEP: the correction for a step at phase 0 of a wave whose phase advances by dt a sample */
static inline float blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

/* THE SUB's wave at phase ph (turns), dt its phase step (P_SUBW_*): each as loud (RMS) as the square, so a change of
 * wave changes its colour, not its level. The square and saw band-limited (their edges); the sine and triangle have
 * none to smooth */
static inline float sub_wave(int w, float ph, float dt)
{
    switch (w) {
    case DR_SUBW_SINE: return 1.41421356f * fm_sinf(6.28318531f * ph);
    case DR_SUBW_TRI: return 1.73205081f * (ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph);
    case DR_SUBW_SAW: return 1.73205081f * (2.0f * ph - 1.0f - blep(ph, dt));
    default: return (ph < 0.5f ? 1.0f : -1.0f) + blep(ph, dt) - blep(ph < 0.5f ? ph + 0.5f : ph - 0.5f, dt);
    }
}

/* one cycle of the wave at phase ph (turns), dt the phase step a sample; pw the square's high fraction.
 * The four are in phase (their fundamentals all rise from 0 at ph = 0: the triangle peaks at 1/4, the
 * saw falls), so an X-WAVE blend of two never cancels. The sine and triangle are lifted (OSC_*_K, below). */
/* the sine and the triangle lifted: alike in level they sounded ~7 dB under the saw on the FM-1's speaker (nothing
 * above 200 Hz, where it starts to work); met half way, ~4 dB (Evan, 2026-10-19), a little louder on headphones */
#define OSC_SINE_K 1.6f
#define OSC_TRI_K 1.7f
/* the square brought down 3 dB: it was the loudest wave on the speaker, 2.7-4.1 dB over the saw (Evan, 2026-10-30) */
#define OSC_SQ_K 0.70794578f
static inline DR_INL float osc(int wave, float ph, float dt, float pw)
{
    switch (wave) {
    case DR_SINE:
        return OSC_SINE_K * fm_sin_turns(ph);
    case DR_TRI: {
        float t = ph + 0.25f;
        return OSC_TRI_K * (1.0f - 4.0f * fm_fabsf((t >= 1.0f ? t - 1.0f : t) - 0.5f));
    }
    case DR_SAW:
        return 1.0f - 2.0f * ph + blep(ph, dt);
    default: {
        float t2 = ph + 1.0f - pw;
        if (t2 >= 1.0f)
            t2 -= 1.0f;
        return OSC_SQ_K * ((ph < pw ? 1.0f : -1.0f) + blep(ph, dt) - blep(t2, dt) + (1.0f - 2.0f * pw));   /* DC-free */
    }
    }
}

/* soft clip, tanh-like on [-3, 3] and +-1 beyond: x(27 + x^2) / (27 + 9x^2) */
static inline float sat(float x)
{
    float x2;
    x = fm_clampf(x, -3.0f, 3.0f);
    x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* sat()'s antiderivative, for the DRIVE's antialiasing (sat_aa): x^2/18 + 4/3 ln(9x^2 + 27) on [-3, 3]
 * (sat = x/9 + 24x/(9x^2 + 27)), and straight on past it (sat is +-1 there) */
#define SAT_F3 6.7428416f                         /* F(3) = 0.5 + 4/3 ln 108 */
static inline float sat_F(float x)
{
    float a = fm_fabsf(x);
    if (a >= 3.0f)
        return SAT_F3 + (a - 3.0f);
    return x * x * (1.0f / 18.0f) + 0.92419624f * fm_log2f(9.0f * x * x + 27.0f);   /* 4/3 ln2 */
}
/* the soft clip without most of its aliasing (first-order antiderivative antialiasing): the clip's mean over the step
 * from the last input to this one, (F(u) - F(u0)) / (u - u0), instead of its value at one point (Evan, 2026-10-30:
 * the drone drive at 100 folded tones back in at high notes); half a sample late, a touch softer at the very top */
static inline float sat_aa(float u, float *u0, float *f0)
{
    float f = sat_F(u), d = u - *u0, y;
    y = *f0 > 0.0f && fm_fabsf(d) > 1e-4f ? (f - *f0) / d : sat(0.5f * (u + *u0));   /* (F >= 4.39: 0 is unset) */
    *u0 = u;
    *f0 = f;
    return y;
}

static inline float advance(float ph, float dt)
{
    ph += dt;
    return ph >= 1.0f ? ph - 1.0f : ph;
}

static float note_inc(float n)                    /* phase increment (turns per sample) */
{
    float inc = 440.0f * fm_exp2f((n - 69.0f) * (1.0f / 12.0f)) * (1.0f / DR_SR);
    return fm_minf(inc, 0.45f);
}

#define FRAMES_PER_DRIFT 8192u                    /* a new drift target every ~0.19 s */
static float mixl[BLK], mixr[BLK];


/* ------------------------------------------------------------ the LFO --- */
static float lfo_tick[2][BLK / CR + 1];          /* each tap's value at each control tick of the block */
/* what drone I leaves for drone II each block: its sound, its oscillator's restarts, its pitch a tick */
static float xbuf[BLK], ptick[BLK / CR + 1];
static float ybuf[BLK];                           /* drone II's sound, for drone I's cross-FM in the next block */
static float snq[BLK];                            /* SNARL's bend each sample, worked out for drone I, shared with II */
static uint8_t sbuf[BLK];
static float sfr[BLK];                           /* ... and where in its sample it restarted (0..1) */
static float pgain[BLK];                         /* the PULSE's gain each sample (pulse_run) */
/* a route's LFO at control tick t: Wave I, Wave II, or both summed (as two DS-2 waves switched to one
 * destination); none: 0 */
static inline float lfo_at(int tap, uint32_t t)
{
    return tap == DR_LFO_BOTH ? lfo_tick[0][t] + lfo_tick[1][t] : tap ? lfo_tick[tap - 1][t] : 0.0f;
}

static inline float fr(float x) { return x - fm_floorf(x); }
static inline float l_tri(float x) { return 1.0f - 4.0f * fm_fabsf(fr(x) - 0.5f); }   /* -1 at 0, 1 at 1/2 */
static inline float l_sq(float x) { return fr(x) < 0.5f ? 1.0f : -1.0f; }
static inline float l_saw(float x) { return 2.0f * fr(x) - 1.0f; }
/* 0..1 rising exponentially: (e^3f - 1) / (e^3 - 1) */
static inline float l_exp(float f) { return (fm_exp2f(4.32808512f * f) - 1.0f) * (1.0f / 19.0855369f); }
/* exponential rises and falls in turn, n of each a cycle */
static inline float l_expud(float x)
{
    float e = l_exp(fr(x));
    return ((int32_t)fm_floorf(x) & 1) ? 1.0f - 2.0f * e : 2.0f * e - 1.0f;
}

/* RANDOM: a new random level each cycle (the DS-2's "random" shapes are fixed patterns; this one isn't).
 * Wave I holds it through the cycle (sample and hold); Wave II glides to it over the cycle (a raised
 * cosine from the last one), so the two wander together. lfo_rnd: the cycle before last, the last, this */
static float rnd_next(void)                     /* xorshift32, -1..1 */
{
    lfo_seed ^= lfo_seed << 13;
    lfo_seed ^= lfo_seed >> 17;
    lfo_seed ^= lfo_seed << 5;
    return (float)(int32_t)lfo_seed * (1.0f / 2147483648.0f);
}
static float rnd_shape(int tap, int c, float f)  /* c 1: this cycle, 0: the last */
{
    if (tap == 0)
        return lfo_rnd[1 + c];
    return lfo_rnd[c] + (lfo_rnd[1 + c] - lfo_rnd[c]) * (0.5f - 0.5f * fm_cosf(FM_PI * f));
}

/* tap 0 (Wave I) or 1 (Wave II), shape 1..10, at phase ph (cycles). Every shape averages 0 over a cycle (the
 * lopsided ones shifted and scaled into -1..1), so picking one doesn't retune the drone: Roundtooth sat at
 * +0.61 of the depth (~1.4 semitones sharp at osc depth 30) */
/* AND / OR (the Lyra-8's Hyper LFO, v0.3): a square at the LFO's rate and a faster one inside it (3x on Wave I, 5x on
 * Wave II), multiplied (AND: up only while both are, a step between 2 levels) or added (OR, the slow one twice the
 * fast: 4 levels). Lyra-8 acid, on pitch. AND is up for 1/3 of a cycle (3x) or 3/10 (5x): the rest sits lower by as
 * much, so it averages 0 as the others do */
static float lfo_logic(int tap, int shape, float ph)
{
    const float k = tap ? 5.0f : 3.0f, lo = tap ? -0.3f / 0.7f : -0.5f;
    float a = l_sq(ph), b = l_sq(k * ph);
    if (shape == DR_LFO_AND)
        return a > 0.0f && b > 0.0f ? 1.0f : lo;
    return (2.0f * a + b) * (1.0f / 3.0f);
}

static float lfo_shape(int tap, int shape, float ph)
{
    if (shape == DR_LFO_RANDOM)
        return rnd_shape(tap, 1, fr(ph));
    if (shape >= DR_LFO_AND)
        return lfo_logic(tap, shape, ph);
    static const float PAT4[8] = {1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, -1.0f};
    static const float PAT2[4] = {1.0f, -1.0f, 0.5f, -0.5f};
    float f = fr(ph);
    if (tap == 0)
        switch (shape) {
        case 1: return l_tri(ph);
        case 2: return l_sq(ph);
        case 3: return l_saw(ph);
        case 4:                                    /* a saw with a rounded rise: 1 - e^-5f, then down; centred */
            return (2.0f * (1.0f - fm_exp2f(-7.21347520f * f)) * (1.0f / 0.993262053f) - 1.613567f) * 0.619754f;
        case 5: return l_tri(2.0f * ph);
        case 6: return l_expud(4.0f * ph);         /* 2x: two rises and two falls a cycle */
        case 7: return PAT4[(int)(f * 8.0f) & 7];  /* a square at 4x, in a pattern */
        default: return 0.0f;
        }
    switch (shape) {
    case 1: return l_tri(ph + 0.25f);
    case 2: return l_sq(ph + 0.25f);
    case 3: return (2.0f * l_exp(f) - 0.561875f) * 0.695358f;   /* centred */
    case 4: {                                      /* a triangle bent logarithmically; centred */
        float t = 1.0f - 2.0f * fm_fabsf(f - 0.5f);
        return (0.5f * fm_log2f(1.0f + 15.0f * t) - 1.411986f) * 0.708250f;
    }
    case 5: return l_saw(2.0f * ph);
    case 6: return PAT2[(int)(f * 4.0f) & 3];      /* a square at 2x, in a pattern */
    case 7: return l_expud(8.0f * ph);             /* 4x */
    default: return 0.0f;
    }
}

float dr_lfo_wave(int tap, int shape, float ph)
{
    if (shape == DR_LFO_RANDOM)
        return rnd_shape(tap, ph >= 1.0f, fr(ph));
    return shape ? lfo_shape(tap, shape, ph) : 0.0f;
}

static float depth_amt(int d);
static float depth_amtf(float d) { float x = d * 0.01f; return x * fm_fabsf(x); }
/* the LFO's taps now, for its own rate: Wave I, II or both (summed, then clamped by the caller) */
static inline float lfo_at_now(int src)
{
    return src == DR_LFO_BOTH ? lfo_s[0] + lfo_s[1] : src == DR_LFO_II ? lfo_s[1] : lfo_s[0];
}

/* RATE MOD's scale: the mean over a cycle of the time each bit takes, 2^(-rm * wave), so the modded cycle
 * lasts as long as a plain one. pub: through dr_lfo_wave (the screen) rather than this cycle's shapes */
static float rmod_k(float rm, int src, const int *w, int pub)
{
    float k = 0.0f;
    int i;
    for (i = 0; i < 32; i++) {
        float ph = ((float)i + 0.5f) * (1.0f / 32.0f);
        float a = pub ? dr_lfo_wave(0, w[0], ph) : lfo_shape(0, w[0], ph);
        float b = pub ? dr_lfo_wave(1, w[1], ph) : lfo_shape(1, w[1], ph);
        float v = src == DR_LFO_BOTH ? fm_clampf(a + b, -1.0f, 1.0f) : src == DR_LFO_II ? b : a;
        k += fm_exp2f(-rm * v);
    }
    return k * (1.0f / 32.0f);
}
float dr_lfo_rmod_k(float rm, int src, int w1, int w2)
{
    const int w[2] = {w1, w2};
    return rm != 0.0f ? rmod_k(rm, src, w, 1) : 1.0f;
}

/* the LFO for the n frames ahead, one value a control tick; a light slew (~0.7 ms) so its squares
 * don't click */
static void lfo_run(uint32_t n)
{
    /* on a MIDI clock (v0.3): a cycle a division of the beat (P_LFO_DIV), steered toward the beat as the Swell is, more
     * gently (a two-hundredth a block): the rate mod's warp within a cycle is kept */
    const int ext = dr_ext_spb > 0.0f;
    const float lbeats = LDIV_BEATS[(unsigned)par[P_LFO_DIV] < DR_NLDIV ? par[P_LFO_DIV] : 3];
    const float step = ext ? (float)CR / (lbeats * dr_ext_spb) : lfo_hz_f(pfs[P_LFO_RATE]) * (float)CR * (1.0f / DR_SR);
    const int w[2] = {par[P_LFO_W1], par[P_LFO_W2]};
    const float mstep = (float)CR / (morph_s() * DR_SR);
    /* RATE MOD: the LFO's own wave (I, II or both) speeds it up and slows it down within its cycle, as the
     * DS-2 patched from a wave out to its rate in: up to +-3 octaves at depth +-100; scaled so a cycle still
     * takes as long as the rate says (it lingered where slowed: x1.9 at 100, x2.9 with both waves) */
    const float rm = pfs[P_LFO_RMOD] * 0.03f;           /* linear: a quarter turn is already heard */
    const int rsrc = par[P_LFO_RMOD_SRC];
    const float rk = rm != 0.0f ? rmod_k(rm, rsrc, lfo_wc, 0) : 1.0f;
    uint32_t t, nt = (n + CR - 1u) / CR;
    int i;
    for (i = 0; i < 2; i++)                      /* a new shape (PRESETS / ALGORITHM): from the old one, over the */
        if (w[i] != lfo_wc[i]) {                 /* Morph, as a switch (it jumped: 2.4 semitones at depth 30) */
            lfo_wp[i] = lfo_wx[i] < 0.5f ? lfo_wp[i] : lfo_wc[i];
            lfo_wc[i] = w[i];
            lfo_wx[i] = 0.0f;
        }
    for (t = 0; t < nt; t++) {
        float inc;
        uint32_t q0 = lfo_q;
        for (i = 0; i < 2; i++) {
            float a = lfo_shape(i, lfo_wc[i], lfo_ph);
            if (lfo_wx[i] < 1.0f) {
                float b = lfo_shape(i, lfo_wp[i], lfo_ph);
                a = b + (a - b) * lfo_wx[i];
                lfo_wx[i] = fm_minf(lfo_wx[i] + mstep, 1.0f);
            }
            if (lfo_rnew)                        /* a restart: what it jumped by, eased out */
                lfo_rj[i] = lfo_s[i] - a;
            if (lfo_rk > 0.0f)
                a += lfo_rj[i] * lfo_rk * lfo_rk * (3.0f - 2.0f * lfo_rk);
            lfo_s[i] += (a - lfo_s[i]) * 0.5f;
            lfo_tick[i][t] = lfo_s[i];
        }
        if (lfo_rnew)
            lfo_rnew = 0;
        else if (lfo_rk > 0.0f) {
            lfo_rk = fm_maxf(lfo_rk - (float)CR / (0.12f * DR_SR), 0.0f);
        }
        inc = rm != 0.0f ? step * rk * fm_exp2f(rm * fm_clampf(lfo_at_now(rsrc), -1.0f, 1.0f)) : step;
        lfo_q += (uint32_t)(int32_t)(fm_minf(inc, 0.99f) * 2147483648.0f) << 1;   /* turns, in 32 bits */
        if (lfo_q < q0) {
            lfo_rnd[0] = lfo_rnd[1];             /* a new cycle: a new random level */
            lfo_rnd[1] = lfo_rnd[2];
            lfo_rnd[2] = rnd_next();
        }
        lfo_ph = (float)(lfo_q >> 8) * (1.0f / 16777216.0f);
    }
    if (ext) {
        float x = ext_beats() / lbeats, e;
        x -= fm_floorf(x);
        e = x - lfo_ph;
        e -= e >= 0.5f ? 1.0f : e < -0.5f ? -1.0f : 0.0f;
        lfo_q += (uint32_t)(int32_t)(0.005f * e * 4294967296.0f);
        lfo_ph = (float)(lfo_q >> 8) * (1.0f / 16777216.0f);
    }
    dr_lfo[0] = lfo_s[0];
    dr_lfo[1] = lfo_s[1];
    dr_lfo_ph = lfo_ph;
}

/* the LFO back to the start of its cycle (RESET, or a new bar when locked to the pulse): a new cycle, so the
 * random shapes draw a new level (they froze, locked to a bar shorter than the LFO's cycle) */
static void lfo_restart(void)
{
    lfo_rnew = 1;
    lfo_rk = 1.0f;
    lfo_q = 0u;
    lfo_ph = 0.0f;
    lfo_rnd[0] = lfo_rnd[1];
    lfo_rnd[1] = lfo_rnd[2];
    lfo_rnd[2] = rnd_next();
}

/* an LFO depth, -100..100, to an amount: squared (fine near zero), the sign kept */
static float depth_amt(int d)
{
    float x = (float)d * 0.01f;
    return x * fm_fabsf(x);
}

/* THE PARTS' SENDS: the pad path's sound into the delay and the reverb beyond what the drones' mix sends (mono), set
 * by the core that renders it; the effects add them while fx_snd says (this block's pad path in, a send off 100 %) */
static float snd_d[BLK] __attribute__((aligned(32))), snd_r[BLK] __attribute__((aligned(32)));
static uint8_t fx_snd;
#ifndef PAD_AHEAD
#define PAD_AHEAD 1                      /* 1: the pad path's block is mixed one block on (5.8 ms late), so the core that
                                          * renders it has the whole block, the effects' time too, not just the drones';
                                          * 0: the same block, done before the effects */
#endif
#if PAD_AHEAD
static float padq_l[BLK], padq_r[BLK], sndq_d[BLK], sndq_r[BLK];   /* (the block before's, as the effects read it) */
static uint32_t padq_k;
static uint8_t padq_on, padq_snd;
#define FX_SND_D sndq_d
#define FX_SND_R sndq_r
#else
#define FX_SND_D snd_d
#define FX_SND_R snd_r
#endif
#include "drone_fx.c"                    /* the effects: they use the LFO, sat() and depth_amt() above */

/* the X-WAVE: wave wi blended with the next by wf (0..1) */
static inline float xosc(int wi, float wf, float ph, float dt, float pw)
{
    float o = osc(wi, ph, dt, pw);
    if (wf > 0.0f)
        o += (osc(wi + 1, ph, dt, pw) - o) * wf;
    return o;
}

/* ------------------------------------------------------------- morph --- */
/* MORPH: a switch (a button or key) doesn't jump: the sound moves to its new setting over the Morph time.
 * The filter mode crossfades, the partner and cross-mod fade, the pulse deepens or eases out, an LFO route
 * crossfades from its old wave to its new one, a destination from one to the other; the sub's octave and
 * hard sync, which can't blend, dip out and come back changed. Stopped, all of it is where it's set. */
static float morph_s(void) { return dr_time_s(P_MORPH, par[P_MORPH]); }    /* 30 s at 100 */
static inline float toward(float x, float t, float step)
{
    return x < t ? fm_minf(x + step, t) : fm_maxf(x - step, t);
}
/* the sub's frequency, a fraction of the main oscillator's: an octave or two down, or a subharmonic (a
 * third: an octave and a fifth down; a fifth: two octaves and a major third), as the Subharmonicon's */
static float sub_div(int s)
{
    return s == 6 ? 0.0625f : s == 5 ? 0.125f : s == 4 ? 0.2f : s == 3 ? 1.0f / 3.0f : s == 2 ? 0.25f : 0.5f;
}
#define TH_STEP ((float)CR / (0.06f * DR_SR))   /* Thickness's voices: in or out in 60 ms at most (a knob's turn) */
static void morph_snap(int g)                    /* all of a drone's switches where they're set */
{
    grp_t *v = &grp[g];
    const int16_t *p = &par[DR_GP(g, 0)];
    int i;
    for (i = 0; i < 3; i++)
        v->wm[i] = p[GP_MODE] == i ? 1.0f : 0.0f;
    v->hx = dk_hp;
    v->pg = (v->con ? v->cpon : p[GP_PARTNER] != 0) ? 1.0f : 0.0f;
    v->pm = th_pm[g];
    v->lm = th_gm[g];
    v->pe = v->pg * v->pm;
    v->ovon = 0;
    v->cia = v->con;                             /* (a chord's interval where it's going) */
    v->civ = v->civt;
    v->ov = 0.0f;
    v->ig = 1.0f;
    v->ivi = -1;
    v->nc = (float)p[GP_NCOLOR] * 0.01f;
    v->sg = 1.0f;
    v->sdiv = sub_div(p[GP_SUBOCT]);
    v->sw = (uint8_t)par[P_SUBW_0 + g];
    v->sy = 1.0f;
    v->sync = (uint8_t)(g == 1 && par[P_SYNC]);
    v->xm = g == 1 && par[P_XMOD] == DR_XMOD_CUT ? 1.0f : 0.0f;
    v->xp = par[P_XMOD] == DR_XMOD_FM ? 1.0f : 0.0f;
    v->xs = par[P_XMOD] == DR_XMOD_OUT ? 1.0f : 0.0f;
    v->rt[0] = v->rp[0] = (uint8_t)p[GP_OLFO];
    v->rt[1] = v->rp[1] = (uint8_t)p[GP_FLFO];
    v->rw[0] = v->rw[1] = 1.0f;
    v->dw[0] = p[GP_OLFO_DEST] == DR_TO_XWAVE ? 1.0f : 0.0f;
    v->dw[1] = p[GP_FLFO_DEST] == DR_TO_RESO ? 1.0f : 0.0f;
}
static void morph_tick(int g, float step)        /* one control tick of the switches' moves */
{
    grp_t *v = &grp[g];
    const int16_t *p = &par[DR_GP(g, 0)];
    const float sdiv = sub_div(p[GP_SUBOCT]);
    const uint8_t sync = (uint8_t)(g == 1 && par[P_SYNC]);
    int i;
    for (i = 0; i < 3; i++)
        v->wm[i] = toward(v->wm[i], p[GP_MODE] == i ? 1.0f : 0.0f, step);
    v->hx = toward(v->hx, dk_hp, TH_STEP);
    v->pg = v->cia ? toward(v->pg, (v->con ? v->cpon : p[GP_PARTNER] != 0) ? 1.0f : 0.0f, fm_maxf(step, v->cpgs))
                   : toward(v->pg, p[GP_PARTNER] ? 1.0f : 0.0f, step);
    v->pm = toward(v->pm, th_pm[g], TH_STEP);
    v->lm = toward(v->lm, th_gm[g], TH_STEP);
    v->pe = v->pg * v->pm;
    v->nc = pfs[DR_GP(g, GP_NCOLOR)] * 0.01f;    /* the colour, a blend white .. pink, gliding as a knob does */
    if (v->ovon != chord_on[g] || (chord_on[g] && fm_fabsf(v->ov - chord_t[g]) > 1e-3f)) {
        v->ig -= 2.0f * step;                    /* a gesture's interval for the partner (CHORD, v0.3): down, swap, up */
        if (v->ig <= 0.0f) {
            v->ig = 0.0f;
            v->ovon = chord_on[g];
            v->ov = chord_t[g];
        }
    } else {
        v->ig = fm_minf(v->ig + 2.0f * step, 1.0f);   /* (its own interval switches as it always has) */
    }
    if (v->sdiv != sdiv || v->sw != (uint8_t)par[P_SUBW_0 + g]) {   /* the sub: down, then swap the octave or
                                                                  * the wave, then up */
        v->sg -= 2.0f * step;
        if (v->sg <= 0.0f) {
            v->sg = 0.0f;
            v->sdiv = sdiv;
            v->sw = (uint8_t)par[P_SUBW_0 + g];
        }
    } else {
        v->sg = fm_minf(v->sg + 2.0f * step, 1.0f);
    }
    if (v->sync != sync) {                       /* hard sync: the same, on drone II's sound */
        v->sy -= 2.0f * step;
        if (v->sy <= 0.0f) {
            v->sy = 0.0f;
            v->sync = sync;
        }
    } else {
        v->sy = fm_minf(v->sy + 2.0f * step, 1.0f);
    }
    v->xm = toward(v->xm, g == 1 && par[P_XMOD] == DR_XMOD_CUT ? 1.0f : 0.0f, step);
    v->xp = toward(v->xp, par[P_XMOD] == DR_XMOD_FM ? 1.0f : 0.0f, step);
    v->xs = toward(v->xs, par[P_XMOD] == DR_XMOD_OUT ? 1.0f : 0.0f, step);
    for (i = 0; i < 2; i++) {                    /* a route to a new wave: from the old one */
        uint8_t t = (uint8_t)p[i ? GP_FLFO : GP_OLFO];
        if (t != v->rt[i]) {
            v->rp[i] = v->rt[i];
            v->rt[i] = t;
            v->rw[i] = 0.0f;
        }
        v->rw[i] = fm_minf(v->rw[i] + step, 1.0f);
    }
    v->dw[0] = toward(v->dw[0], p[GP_OLFO_DEST] == DR_TO_XWAVE ? 1.0f : 0.0f, step);
    v->dw[1] = toward(v->dw[1], p[GP_FLFO_DEST] == DR_TO_RESO ? 1.0f : 0.0f, step);
}
/* a route's widest swing in its waves: twice for BOTH (I + II summed), during a switch's crossfade too */
static inline float route_n(const grp_t *v, int i)
{
    return v->rt[i] == DR_LFO_BOTH || v->rp[i] == DR_LFO_BOTH ? 2.0f : 1.0f;
}
/* An LFO on a setting with hard ends (X-WAVE, the resonance: 0..1): b the knob, o the LFO's move now, s its widest.
 * Centered on the knob while the swing fits; where it would run past an end it slides away from it (the knob near
 * an end: the sweep reaches the end and turns there), and a swing wider than the range fills it: never held at an
 * end for part of the cycle (Evan, 2026-11-08: a sweep should be heard all the way round). A divide a control tick */
static inline float lfo_fit(float b, float o, float s)
{
    if (s <= 0.5f)                               /* it fits the range: centered, or slid, unscaled (no divide) */
        return fm_clampf(fm_clampf(b, s, 1.0f - s) + o, 0.0f, 1.0f);
    return fm_clampf(0.5f + o * (0.5f / s), 0.0f, 1.0f);   /* wider than the range: fills it */
}
static inline float route_at(const grp_t *v, int i, uint32_t t)
{
    float b = lfo_at(v->rt[i], t);
    return v->rw[i] >= 1.0f ? b : lfo_at(v->rp[i], t) + (b - lfo_at(v->rp[i], t)) * v->rw[i];
}

static DR_RAM_CODE void render_group(int g, uint32_t n)
{
    grp_t *v = &grp[g];
    const int16_t *p = &par[DR_GP(g, 0)];
    const float *pv = &pfs[DR_GP(g, 0)];          /* the continuous settings, as they glide */
    const float pw = 0.5f - 0.45f * pv[GP_WIDTH] * 0.01f;
    /* OSC MIX: an equal-power crossfade from the oscillators (main + partner) to the sub */
    const float mix = pv[GP_MIX] * 0.01f;
    const float omix = fm_sqrtf(1.0f - mix), sub = 0.8f * fm_sqrtf(mix) * cr.b;   /* (as the bass) */
    /* NOISE: a level added to the oscillators, as a synth's mixer (they stay as they are): 100 is as loud as
     * they are, 50 -6 dB, 25 -12 (a straight level: heard all along the knob); its colour's shelves
     * (g) and the loudness made up for them. White from the generator is +-1, RMS 1/sqrt 3 */
    const float nmix = pv[GP_NOISE] * 0.01f;
    const float ncol = 0.5f * v->nc, nsh = fm_exp2f(-2.0f * ncol);
    const float namp = nmix * NZ_TOP * NZ_RMS * 1.7320508f * nz_gain(ncol) * (1.0f / 2147483648.0f);
    /* the LFO: how much each route moves (its waves and destinations crossfade on a switch: morph_tick) */
    /* ... each scaled by the MOVEMENT (OCT- / OCT+: every route's depth at once, their balance kept) */
    const float mv = pfs[P_MOVE] * 0.02f;
    const float oamt = depth_amtf(pv[GP_OLFO_DEPTH]) * mv, famt = depth_amtf(pv[GP_FLFO_DEPTH]) * mv;
    /* to the resonance the depth is linear (squared, as for the cutoff's 5 octaves, 50 swung the peak ~5 dB and
     * 25 was barely heard): 100 sweeps its whole range, 50 half (format 44; 50 was the whole range, past it held at
     * the ends); X-WAVE's (squared, as pitch's) the same: xwamt */
    const float ramt = pv[GP_FLFO_DEPTH] * 0.005f * mv, xwamt = 0.5f * oamt;
    const float mstep = (float)CR / (morph_s() * DR_SR);    /* a switch's move a control tick */
    /* CHARACTER (clean .. vintage): softer edges (a one-pole, its corner 8 kHz .. 500 Hz in even steps, so the
     * middle of the knob is heard: in a straight line it was ~6.4 kHz at 50, now ~3 kHz), a little x^2 (a bent
     * saw, even harmonics; its DC taken out), pitch jitter (about +-12 cents, ~20 Hz), the drones
     * apart (II up to 6 cents sharp), a whisper of noise (-44 dB) */
    const float chr = pfs[P_CHAR] * 0.01f, asym = CHR_ASYM * chr, nz = 0.006f * chr;
    const float rk = 1.0f - fm_exp2f(-9.06472f * 8000.0f * fm_exp2f(-CHR_K * chr) * (1.0f / DR_SR));
    const float mm = g == 1 ? 0.06f * chr : 0.0f;
    /* FEEDBACK: its gain into the filter, in a straight line, bounded by its ceiling (it ran away from ~50 at
     * 1.6 with none). Evan, on the FM-1: 0.85 / 0.35 too mild, 1.05 / 0.6 (singing) too strong: 0.9 / 0.45, a
     * strong texture no louder at 100 than without; the sound you hear turned down as it rises (in dr_render) */
    /* v0.3 (Evan, 2026-10-26: at 100 still faint): FEEDBACK at a steady strength whatever the sound's level (its own
     * level followed and made up), about as before up to ~70, then over the top it crosses into singing in key (the
     * loop's gain past 1, its cap rising), the loudness only partly held. SNARL (Cross-mod's fourth choice): the
     * finished sound bends both drones' pitch instead (FM, like cross-FM, from the output); X-mod amt its depth */
#ifndef SING_TOP
#define SING_TOP 4.0f
#endif
    const float fsa = pfs[P_FEEDBACK] * 0.01f;
    const float fbk = fsa <= 0.7f ? fsa * 0.9f : 0.63f + (fsa - 0.7f) * (1.0f / 0.3f) * (SING_TOP - 0.63f);
    const float fnk = v->xs * depth_amtf(pfs[P_XMOD_AMT]) * 9.8f;   /* SNARL's depth (x the way in) */
#ifndef SING_CEIL
#define SING_CEIL 1.6f
#endif
    const float fbc = fsa <= 0.7f ? FB_CEIL : FB_CEIL + (fsa - 0.7f) * (1.0f / 0.3f) * (SING_CEIL - FB_CEIL);
    const float xw0 = pv[GP_WAVE] * 0.01f;
    /* DRIVE: the soft clip's input gain, 0.5 (clean: a sine comes through with its 3rd harmonic near -40 dB)
     * to 16 (as before at 100); the make-up keeps a signal of DRV_REF's size as loud as it went in, so the
     * knob adds grit, not level (1/sqrt(gain) took 6 dB off from 20 to 100) */
    const float drv = 0.5f * fm_exp2f(pv[GP_DRIVE] * 0.05f), mk = DRV_REF / sat(DRV_REF * drv);
    /* the drive's antialiasing (sat_aa), blended in from 40 to 60: below 40 the clip barely folds anything back, and
     * the sound and its cost stay as they were (the starting sound's drive is 20) */
    const float aaw = fm_clampf((pv[GP_DRIVE] - 40.0f) * 0.05f, 0.0f, 1.0f);
    if (aaw > 0.0f && v->dF <= 0.0f)
        v->dF = sat_F(v->du);                     /* (coming in: from the last input, as it was) */
    else if (aaw <= 0.0f)
        v->dF = 0.0f;
    /* resonance: damping k from 2 (none) to just under 0 (self-oscillation, held by the soft clip on the
     * band-pass state); the input drops as it rises, so the resonance has room to sing. In low-pass, what
     * that takes from the bass is added back (the DS-2's "no bass loss"): the input through a one-pole an
     * octave under the cutoff, times (1 - rin), so the passband stays level and the peak is left alone */
    const float r0 = pv[GP_RESO] * 0.001f;
    float k = 2.0f - 2.1f * r0, rin = 1.0f - 0.6f * r0 * r0;    /* per tick, when the LFO moves the resonance */
    const float lvl = pv[GP_LEVEL] * pv[GP_LEVEL] * 0.0001f * 0.6f * age_mk * dk_mk;   /* an audio taper: squared (50 is -12 dB) */
    /* drone I left, drone II right, as far apart as Width says (as it glides: read raw, each detent clicked); a drone
     * alone (the other out, II OUT) moves to the middle as the other fades (Evan, 2026-11-10: Bare sat on the left) */
    const float width = pfs[P_WIDTH] * 0.01f * grp[1 - g].gf, pan = g ? 0.5f + 0.5f * width : 0.5f - 0.5f * width;
    const float gl1 = fm_sqrtf(1.0f - pan) * 1.41421356f, gr1 = fm_sqrtf(pan) * 1.41421356f;
    float pdl, pdr, gl, gr;
    if (v->pl == 0.0f && v->pr == 0.0f) {        /* the first block: where it's set (both never 0 otherwise) */
        v->pl = gl1;
        v->pr = gr1;
    }
    pdl = (gl1 - v->pl) / (float)(n ? n : 1u);
    pdr = (gr1 - v->pr) / (float)(n ? n : 1u);
    gl = v->pl;                                   /* in a straight line across the block */
    gr = v->pr;
    v->pl = gl1;
    v->pr = gr1;
    const float drift_c = (float)par[P_DRIFT] * 0.0008f;          /* semitones: 8 cents at 100 */
    /* DRIFT's wanders, at 100: cutoff +-0.5 octave, X-WAVE +-0.12, level +-2.4 dB, detune +-10 cents; each a
     * slow random walk around where it's set (a new aim every 10..40 s, glided to over ~8 s) */
    const float dw = pfs[P_DRIFT] * 0.01f;
    const int iv = (unsigned)p[GP_INTERVAL] < DR_NINTERVALS ? p[GP_INTERVAL] : DR_IV_UNISON;
    /* the partner's interval: tempered, or just (pure ratios, so a fifth or a third doesn't beat; Detune
     * still adds beating on purpose); on another Tuning, the Tuning's (dr_partner_semi) */
    float ival;
    {   /* on a Tuning the interval follows the drone's note (dr_partner_semi): when the drone's pitch moves under it, it
         * glides there (~20 ms) as the pitch does, no step; a new interval switches at once, as it always has (and on
         * 12-tone and Quarter it never moves) */
        const float it = DR_FAR(dr_partner_semi)(g, iv);
        if (v->ivi != iv || fm_fabsf(it - v->ivs) < 1e-4f)
            v->ivs = it;
        else
            v->ivs += (it - v->ivs) * fm_minf((float)n * (1.0f / (0.02f * DR_SR)), 1.0f);
        v->ivi = iv;
        ival = v->ovon ? v->ov : v->ivs;
    }
    const float detune = pv[GP_DETUNE] * 0.003f;            /* semitones: 30 cents at 100 */
    /* Unison with no Detune is one fat oscillator: the partner is pulled into phase with the main (~25 ms),
     * so it can't sit half a cycle out and cancel it (it did: -20 dB, depending on what came before), and
     * Drift's wanders don't beat them. Any Detune lets it go. */
    const int plock = !v->ovon && !v->cia && iv == DR_IV_UNISON && pv[GP_DETUNE] < 0.5f;
    const float tune = 12.0f * fm_log2f(1.0f + (float)par[P_TUNE] * (1.0f / 4400.0f)),   /* A in Hz, as semitones */
                target = v->con ? v->cp : (float)p[GP_PITCH] * 0.01f;   /* a chord's note, or the Pitch */
    /* the cutoff, 0..1000 = log2 20 .. log2 18000 */
    const float cut_t = 4.32192809f + pv[GP_CUTOFF] * 0.00981378f;
    /* the links, on drone II: hard sync, pitch link, cross-mod (12 octaves a unit of drone I's sound, at
     * the top: its sound is about +-0.3, so +-3.6 octaves) */
    const int link = g == 1 && par[P_PLINK] && !v->con;
    const float xamt = g == 1 ? depth_amtf(pfs[P_XMOD_AMT]) * 12.0f : 0.0f;
    const float famt_x = depth_amtf(pfs[P_XMOD_AMT]) * 10.0f;   /* CROSS-FM: the other's sound (~+-0.3) x 10 at the top */
    const float frate = fade_rate() * (float)CR;
    float glide_k;
    uint32_t j0;
    {
        float gs = (float)par[P_GLIDE] * 0.01f;                    /* 0..10 s, quadratic */
        gs = 10.0f * gs * gs;
        /* time constant gs/4 reaches 98 % in gs */
        glide_k = gs > 0.0f ? 1.0f - fm_expf(-(float)CR / (gs * 0.25f * DR_SR)) : 1.0f;
    }
    if (v->gf <= 0.0f && v->gtarget <= 0.0f) {
        int q;
        v->peak = 0.0f;
        morph_snap(g);                          /* silent: its switches go straight where they're set */
        for (q = 0; q < DR_SCOPE_N; q++)        /* silent: the screen shows it flat */
            dr_scope[g][q] = 0.0f;
        if (g == 0) {                           /* silent, but a linked drone II still follows its pitch */
            uint32_t t;
            v->pitch = v->st = target;
            for (t = 0; t <= n / CR; t++)
                ptick[t] = target;
        }
        return;
    }
    const float inv_n = 1.0f / (float)(n ? n : 1u);
    for (j0 = 0; j0 < n; j0 += CR) {
        float cu, mg;                            /* a pad change's attack: the upper notes', the bass's */
        float inc, pinc, sinc, lk, ilk, mlk, plk, slk, gc, a1, a2, a3, gstep, gend, lend, lstep, lv = v->lv, ph = v->ph, pph = v->pph,
              sph = v->sph, om, fmod, fl, pmod, xw, wf, og, sg, xd, xpd, xh = v->xh, xc = v->xc, wl, wb, wh, sy, r, fbn, fsn;
        int wi, sync, sw = v->sw;
        float ic1 = v->ic1, ic2 = v->ic2, bc = v->bc, gf = v->gf, peak = v->peak, bk, hg = 0.0f, hm = 1.0f, hs1 = v->hs1,
              hs2 = v->hs2;
        float z0 = v->nz[0], z1 = v->nz[1], z2 = v->nz[2], z3 = v->nz[3], z4 = v->nz[4], z5 = v->nz[5], nh = v->nh;
        uint32_t nn = v->nn;                    /* the noise's states, kept in registers through the tick */
        uint32_t j, je = j0 + CR < n ? j0 + CR : n;
        int i;
        /* control rate: glide, drift, pitch, cutoff, fade. A knob's detents slide (dr_slide: a straight line at
         * the rate asked for), and the Glide follows the slide, so it smooths knob turns, scenes and the motion
         * loop as well as MIDI notes (the slide replaced it: knob turns arrived at once at any Glide) */
        if (v->slide > 0.0f) {
            float d = target - v->st;
            if (fm_fabsf(d) <= v->slide) {
                v->st = target;
                v->slide = 0.0f;
            } else {
                v->st += d > 0.0f ? v->slide : -v->slide;
            }
        } else {
            v->st = target;
        }
        v->pitch += (v->st - v->pitch) * glide_k;
        if (fm_fabsf(v->st - v->pitch) < 1e-4f)
            v->pitch = v->st;
        if (g == 0) {
            ptick[j0 / CR] = v->pitch;
        } else if (link) {                      /* PITCH LINK: drone I's pitch now, plus the offset */
            if (!v->linked)                     /* just linked: from where it is, no jump */
                v->lofs = v->pitch - ptick[j0 / CR];
            if (v->lslide > 0.0f) {             /* a knob's detents: a straight line, as the pitch's */
                float d = (float)par[P_PLINK_OFF] * 0.01f - v->lofs;
                if (fm_fabsf(d) <= v->lslide) {
                    v->lofs += d;
                    v->lslide = 0.0f;
                } else {
                    v->lofs += d > 0.0f ? v->lslide : -v->lslide;
                }
            } else {
                v->lofs += ((float)par[P_PLINK_OFF] * 0.01f - v->lofs) * 0.03f;   /* ~12 ms */
            }
            v->pitch = ptick[j0 / CR] + v->lofs;
        }
        v->linked = (uint8_t)link;
        /* then two one-pole smoothers of 8 ms: round the corners where one slide meets the next, and
         * keep a jump (a MIDI note) from clicking. 1 - exp(-CR / (0.008 s * SR)) = 0.0443. */
        v->ps1 += (v->pitch - v->ps1) * 0.0443f;
        v->ps2 += (v->ps1 - v->ps2) * 0.0443f;
        v->dcount += CR;
        if (v->dcount >= FRAMES_PER_DRIFT) {
            v->dcount = 0;
            v->dtarget[0] = rnd();
            v->dtarget[1] = rnd();
        }
        for (i = 0; i < 2; i++)
            v->drift[i] += (v->dtarget[i] - v->drift[i]) * 0.004f;   /* ~0.5 s glide between targets */
        for (i = 0; i < 4; i++) {                /* DRIFT's wanders */
            if (v->wc[i] == 0) {
                v->wt[i] = rnd();
                v->wc[i] = (uint32_t)((25.0f + 15.0f * rnd()) * DR_SR / (float)CR);   /* 10..40 s */
            }
            v->wc[i]--;
            v->wn[i] += (v->wt[i] - v->wn[i]) * 4.5e-5f;   /* ~8 s (a tick is 0.36 ms) */
        }
        /* the switches, a tick nearer their settings (MORPH) */
        morph_tick(g, mstep);
        if (v->cia) {                            /* a chord's interval for the partner, gliding (back to its own when
                                                  * the chord's let go, then its own again) */
            const float it = v->con ? v->civt : v->ovon ? v->ov : v->ivs, d = it - v->civ;
            v->civ = fm_fabsf(d) <= v->civr ? it : v->civ + (d > 0.0f ? v->civr : -v->civr);
            if (!v->con && v->civ == it)
                v->cia = 0;
            ival = v->civ;
        }
        og = (0.9f - 0.28f * v->pe) * omix;      /* main alone 0.9, with its partner 0.62 each */
        sg = sub * v->sg;
        sw = v->sw;
        xd = xamt * v->xm;
        xpd = v->xp * famt_x;                    /* CROSS-FM's depth, this tick */
        fbn = fbk * (1.0f / fbc) * 0.25f / fm_maxf(v->fbe, 0.03125f);   /* FEEDBACK's make-up and gain, this tick (a
                                                                          * division a sample was 4 % of the FM-1) */
        fsn = fnk * 0.22f / fm_maxf(g ? grp[0].fse : v->fse, 0.0275f);  /* SNARL's, this tick */
        wl = v->wm[DR_LP];
        sy = v->sy;
        sync = v->sync;
        /* the LFO: the oscillator's (pitch, up to +-24 semitones, or X-WAVE) and the filter's (cutoff, up
         * to +-5 octaves, or the resonance, its whole range at depth 100), each its route's wave(s) */
        om = route_at(v, 0, j0 / CR) * oamt;
        fl = route_at(v, 1, j0 / CR);
        fmod = (1.0f - v->dw[1]) * fl * famt * 5.0f;
        r = lfo_fit(r0, v->dw[1] * fl * ramt, v->dw[1] * fm_fabsf(ramt) * route_n(v, 1));
        dr_reso[g] = r * 1000.0f;                /* as it sounds, with the LFO (the screen) */
        k = 2.0f - 2.1f * r;
        rin = 1.0f - 0.6f * r * r;
        /* band-pass and high-pass get half of that input loss back (~1/sqrt(rin): +4 dB at 100), as the low-pass
         * gets its bass back: at full resonance they were 6-7 dB under it */
        wb = 1.0f + r * r * (0.3f + 0.28f * r * r);
        wh = v->wm[DR_HP] * wb;
        wb *= v->wm[DR_BP];
        pmod = (1.0f - v->dw[0]) * 24.0f * om;
        xw = fm_clampf(lfo_fit(xw0, 0.5f * v->dw[0] * om, v->dw[0] * fm_fabsf(xwamt) * route_n(v, 0)) + dw * 0.12f * v->wn[1],
                       0.0f, 1.0f) * 3.0f;
        dr_xw[g] = xw * (100.0f / 3.0f);          /* as it sounds, with the LFO and Wander (the screen) */
        wi = (int)(xw + 0.025f);                 /* within 0.02 of a wave (2 of the knob's 300ths): that */
        wf = xw - (float)wi;                     /* wave alone, as dr_param_text names it (33 is the */
        if (wf < 0.025f)                         /* triangle, 67 the saw; and one wave costs half two) */
            wf = 0.0f;
        if (wi > 2) {
            wi = 2;
            wf = 1.0f;
        }
        if (chr > 0.0f)                          /* the jitter: noise, low-passed to ~20 Hz */
            v->jit += (rnd() - v->jit) * 0.045f;
        inc = note_inc(v->ps2 + tune + pmod + v->drift[0] * drift_c + chr * (CHR_JIT * v->jit + mm) + mac_p[g]);
        pinc = note_inc(v->ps2 + tune + pmod + mac_p[g] + ival + detune + dw * 0.1f * v->wn[3] + v->drift[1] * drift_c +
                        chr * (CHR_JIT * v->jit + mm));
        cu = cr.q0 + (cr.q - cr.q0) * ((float)j0 * inv_n);   /* the attack, and a rest's release (cr.q) */
        mg = g ? cu : cr.b0 + (cr.b - cr.b0) * ((float)j0 * inv_n);   /* the bass's (chord_run) */
        const int tick = tick_d[g] > 0.0f || tick_u[g] > 0.0f;
        float sd = v->sdiv;
        if (tick) {                              /* TICK (v0.3), log2: from the sub as heard down to -7, then up by 4 */
            float sh = v->sdiv, l2;
            while (inc * sh < 20.0f / DR_SR && v->sdiv > 0.1f)   /* (lifted above 20 Hz as below, so a touch doesn't
                                                                   * drop it an octave) */
                sh *= 2.0f;
            l2 = (1.0f - tick_d[g]) * fm_log2f(sh) - 7.0f * tick_d[g] + 4.0f * tick_u[g];
            sd = fm_expf(l2 * 0.69314718f);
        }
        sinc = inc * sd;
        while (sinc < 20.0f / DR_SR && sd > 0.1f && !tick)   /* no subsonic sub: under 20 Hz, an octave up (the -2 oct
                                                          * and 1/5 at the bottom of the range); -3 and -4 oct go
                                                          * down there and click (v0.3) */
            sinc *= 2.0f;
        /* LOW: under A1 (55 Hz) an oscillator loses ~3 dB of loudness an octave, its energy a click a cycle and those
         * fewer (2 Hz was 18.5 dB under D3, 27 Hz 7): made up by sqrt(55 / f), so its clicks sit as loud as A1 (Evan,
         * 2026-10-24: +3 dB at 27 Hz, +14 at 2 Hz), the main oscillator, the partner and the sub at -3 / -4 oct
         * (which click under a drone) each their own. The largest goes on after the filter (lk); before it, each
         * oscillator goes in at its make-up over that, and the rest (the humming subs, which stay over 20 Hz, the noise,
         * Character's, Feedback's) that much lower (ilk): nothing hits the filter's drive harder than before, and the rest
         * comes out as before */
        {
            float fhz = inc * DR_SR, phz = pinc * DR_SR, shz = sinc * DR_SR;
            float mk_ = fhz < 55.0f ? fm_sqrtf(55.0f / fm_maxf(fhz, 0.5f)) : 1.0f;
            float pk_ = phz < 55.0f ? fm_sqrtf(55.0f / fm_maxf(phz, 0.5f)) : 1.0f;
            float sk_ = sd < 0.1f && shz < 55.0f ? fm_sqrtf(55.0f / fm_maxf(shz, 0.5f)) : 1.0f;   /* -3, -4 oct */
            lk = v->pe > 0.0f ? fm_maxf(mk_, pk_) : mk_;
            if (sg > 0.0f)
                lk = fm_maxf(lk, sk_);
            ilk = 1.0f / lk;
            mlk = mk_ * ilk;
            plk = pk_ * ilk;
            slk = sk_ * ilk;
        }
        v->cut += (cut_t + dw * 0.5f * v->wn[0] - v->cut) * 0.25f;   /* the knob's glide is in pfs; this rounds
                                                                        * its blocks (and Drift wanders it) */

        /* the LFO on the cutoff after the smoothing, so a quick LFO isn't blurred; 10 Hz .. 0.45 SR */
        gc = fm_tanf(FM_PI * fm_clampf(fm_exp2f(v->cut + fmod), 10.0f, 0.45f * DR_SR) * (1.0f / DR_SR));
        dr_cut[g] = (v->cut + fmod - 4.32192809f) * (1.0f / 0.0981378f);   /* as it sounds, with the LFO */
        a1 = 1.0f / (1.0f + gc * (gc + k));
        a2 = gc * a1;
        a3 = gc * a2;
        bk = 0.5f * gc / (1.0f + 0.5f * gc);     /* the makeup's one-pole, an octave under the cutoff */
        if (v->hx > 0.0005f) {                   /* Bright's high-pass, 20 Hz .. DK_HP_HZ (g = pi f / sr: tan's error
                                                  * under 1 % this low) */
            const float hg0 = 3.14159265f * 20.0f * fm_exp2f(v->hx * fm_log2f(DK_HP_HZ[g] * (1.0f / 20.0f))) * (1.0f / DR_SR);
            hg = hg0 / (1.0f + hg0);
            hm = 1.0f + 0.4f * v->hx * v->hx;    /* what it takes off, given back (loudness within ~1 dB) */
        } else
            hs1 = hs2 = 0.0f;
        gend = v->gtarget > gf ? fm_minf(gf + frate, v->gtarget) : fm_maxf(gf - frate, v->gtarget);
        gstep = (gend - gf) * (1.0f / (float)CR);
        lend = lv + (lvl * v->lm * fm_exp2f(dw * 0.4f * v->wn[2]) - lv) * 0.06f;   /* ~6 ms: a Level turn never
                                                  * clicks (lm: Thickness) */
        lstep = (lend - lv) * (1.0f / (float)CR);
        for (j = j0; j < je; j++) {
            float ci = inc, cp = pinc, cs = sinc, x, y, v1, v2, v3, a;
            if (fnk > 0.0f && g == 1) {         /* SNARL on drone II: drone I's bend, the same sound's */
                ci *= snq[j];
                cp *= snq[j];
                cs *= snq[j];
            } else if (fnk > 0.0f) {            /* SNARL: the finished sound, fb_d samples ago, bends both drones (FM), its
                                                 * lows under ~10 Hz out, soft-limited as cross-FM */
                float rp = (float)(fb_w + j + FB_N) - fb_d, fr, fv, q;
                uint32_t ri = (uint32_t)rp;
                fr = rp - (float)ri;
                fv = fb_ring[ri & (FB_N - 1u)] + (fb_ring[(ri + 1u) & (FB_N - 1u)] - fb_ring[ri & (FB_N - 1u)]) * fr;
                v->fsh += (fv - v->fsh) * 0.001424f;
                fv -= v->fsh;
                v->fse += (fm_fabsf(fv) - v->fse) * 0.000427f;   /* its level made up to P1's (0.22; x8 at most): as
                                                                  * strong on a quiet sound as on P1 (Evan, 2026-10-26:
                                                                  * subtle on P12, strong on P1): fsn, a tick's */
                q = fv * fsn;
                q = q / (1.0f + fm_fabsf(q));
                v->fsc += (q - v->fsc) * 0.001424f;   /* its mean out after the limit, as cross-FM's (Evan, 2026-10-26:
                                                       * at 100 the pitch sank) */
                q = fm_clampf(1.0f + 0.9f * (q - v->fsc), 0.05f, 1.95f);
                ci *= q;
                cp *= q;
                cs *= q;
                snq[j] = q;
                fb_esn += 2.0f * (q - 1.0f) * (q - 1.0f);
            }
            if (xpd > 0.0f) {                   /* CROSS-FM (v0.3, the Lyra-8's): the other drone's sound speeds this one's
                                                 * oscillators up and down (linear FM), soft-limited so none stops (x0.05 ..
                                                 * x1.95). The pitch stays centred: the lows (under ~10 Hz) out before the
                                                 * limit, and the limited sound's mean out after it (a sound with a sub isn't
                                                 * even: limited, it pulled drone II 31 cents flat at the top) */
                float m = g ? xbuf[j] : ybuf[j], q;
                xh += (m - xh) * 0.001424f;
                q = xpd * (m - xh);
                q = q / (1.0f + fm_fabsf(q));
                xc += (q - xc) * 0.001424f;
                q = fm_clampf(1.0f + 0.9f * (q - xc), 0.05f, 1.95f);
                ci *= q;
                cp *= q;
                cs *= q;
            }
            x = xosc(wi, wf, ph, ci, pw);
            if (sync) {                         /* band-limit the restart (a polyBLEP of its jump) */
                x += v->sync_next;
                v->sync_next = 0.0f;
                if (sbuf[j]) {
                    float f = sfr[j], at = fm_minf(ph + f * ci, 0.999999f);
                    float d = xosc(wi, wf, 1e-6f, 1e-9f, pw) - xosc(wi, wf, at, 1e-9f, pw);
                    /* the oscillator's own BLEP will smooth a saw's or square's natural edge at 0 next
                     * sample: only the rest of the jump is ours there */
                    float nat = 2.0f * ((wi == DR_SAW ? 1.0f - wf : wi + 1 == DR_SAW ? wf : 0.0f) +
                                        OSC_SQ_K * (wi == DR_SQUARE ? 1.0f - wf : wi + 1 == DR_SQUARE ? wf : 0.0f));
                    x += d * (1.0f - f) * (1.0f - f) * 0.5f;
                    v->sync_next = -(d - nat) * f * f * 0.5f;
                }
            }
            if (v->pe > 0.0f)                   /* the partner, as loud as it's faded in */
                x = (x * mlk * mg + v->pe * v->ig * plk * cu * xosc(wi, wf, pph, cp, pw)) * og;
            else
                x *= og * mlk * mg;
            if (sg > 0.0f)
                x += sg * slk * sub_wave(sw, sph, cs);
            if (nmix > 0.0f) {                  /* NOISE, coloured, beside the oscillators */
                float w;
                nn = nn * 1664525u + 1013904223u;
                w = (float)(int32_t)nn;
                z0 += (w - z0) * NZ_A[0];
                w = z0 + nsh * (w - z0);
                z1 += (w - z1) * NZ_A[1];
                w = z1 + nsh * (w - z1);
                z2 += (w - z2) * NZ_A[2];
                w = z2 + nsh * (w - z2);
                z3 += (w - z3) * NZ_A[3];
                w = z3 + nsh * (w - z3);
                z4 += (w - z4) * NZ_A[4];
                w = z4 + nsh * (w - z4);
                z5 += (w - z5) * NZ_A[5];
                w = z5 + nsh * (w - z5);
                nh += (w - nh) * NZ_HP;
                x += namp * ilk * (w - nh);
            }
            if (chr > 0.0f) {                   /* CHARACTER */
                float y2;
                v->ns = v->ns * 1664525u + 1013904223u;
                x += nz * ilk * (float)(int32_t)v->ns * (1.0f / 2147483648.0f);
                x += asym * x * x;
                y2 = x - v->dcx + 0.9993f * v->dcy;   /* the DC the x^2 makes, taken out (~5 Hz) */
                v->dcx = x;
                v->dcy = y2;
                v->rlp += (y2 - v->rlp) * rk;
                x = v->rlp;
            }
            if (fbk > 0.0f) {                   /* FEEDBACK: the sound fb_d samples ago (drone I's period), lows cut */
                float rp = (float)(fb_w + j + FB_N) - fb_d, fr, fv, in;
                uint32_t ri;
                ri = (uint32_t)rp;
                fr = rp - (float)ri;
                fv = fb_ring[ri & (FB_N - 1u)] + (fb_ring[(ri + 1u) & (FB_N - 1u)] - fb_ring[ri & (FB_N - 1u)]) * fr;
                v->fbh += (fv - v->fbh) * 0.011f;        /* ~80 Hz */
                fv -= v->fbh;
                v->fbe += (fm_fabsf(fv) - v->fbe) * 0.000427f;   /* its level, ~3 Hz: made up to 0.25 (x8 at most), in fbn */
                in = fbc * fm_tanhf(fv * fbn);  /* capped (it can't take over below 70); over the top the cap rises, so a
                                                 * dry sound sings too */
                in *= ilk;
                fb_eosc += x * x;
                fb_ein += in * in;
                x += in;
            }
            if (aaw > 0.0f) {
                float u = x * drv, a = sat_aa(u, &v->du, &v->dF);
                x = (aaw < 1.0f ? sat(u) + (a - sat(u)) * aaw : a) * mk;
            } else {
                v->du = x * drv;
                x = sat(v->du) * mk;
            }
            {                                   /* the bass makeup (low-pass, as weighted) */
                float bv = (x - bc) * bk;
                float lo = bv + bc;
                bc = lo + bv;
                x *= rin;
                y = wl * (1.0f - rin) * lo;
            }
            if (xd != 0.0f) {                   /* CROSS-MOD: drone I's sound moves this cutoff, per sample */
                float gg = fm_clampf(gc * fm_exp2f(xd * xbuf[j]), 1e-4f, 6.0f);
                a1 = 1.0f / (1.0f + gg * (gg + k));
                a2 = gg * a1;
                a3 = gg * a2;
            }
            v3 = x - ic2;
            v1 = a1 * ic1 + a2 * v3;
            v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = sat(2.0f * v1 - ic1);
            ic2 = 2.0f * v2 - ic2;
            y += wl * v2 + wb * v1 + wh * (x - k * v1 - v2);   /* the mode, crossfading on a switch */
            if (hg > 0.0f) {                    /* BRIGHT's high-pass: two one-poles (TPT), what passes their low-pass
                                                * taken away, the level made up */
                float t = (y - hs1) * hg, l = t + hs1;
                hs1 = l + t;
                y -= l;
                t = (y - hs2) * hg;
                l = t + hs2;
                hs2 = l + t;
                y = (y - l) * hm;
            }
            gf += gstep;
            lv += lstep;
            a = gf * gf * lv * sy * lk;
            y *= a;
            gl += pdl;
            gr += pdr;
            mixl[j] += y * gl;
            mixr[j] += y * gr;
            peak = fm_maxf(peak * 0.99995f, fm_fabsf(y));
            if (v->sc_n < DR_SCOPE_N) {         /* the scope: a point every sc_dec samples, from a cycle's start */
                if (++v->sc_cnt >= v->sc_dec) {
                    v->sc_cnt = 0;
                    sc_buf[g][v->sc_n++] = y;
                    if (v->sc_n == DR_SCOPE_N) {
                        int q;
                        for (q = 0; q < DR_SCOPE_N; q++)
                            dr_scope[g][q] = sc_buf[g][q];
                        dr_scope_t0[g] = v->sc_t0;
                        dr_scope_ci[g] = v->sc_ci;
                        dr_scope_dec[g] = v->sc_dec;
                        v->sc_wait = 1500;      /* ~34 ms, then the next */
                    }
                }
            } else if (v->sc_wait) {
                v->sc_wait--;
                v->sc_arm = 0;
            } else if (ph + ci >= 1.0f || ++v->sc_arm >= 4410u) {   /* armed: start on the next cycle, or after
                                                * 0.1 s anyway (hard sync can restart drone II's oscillator before
                                                * its cycle ends: the picture froze) */
                float d = 2.0f / (ci * (float)DR_SCOPE_N);
                v->sc_arm = 0;
                v->sc_n = 0;
                v->sc_cnt = 0;
                v->sc_dec = (uint16_t)(d < 1.0f ? 1.0f : d > 4000.0f ? 4000.0f : d);
                v->sc_t0 = sc_clk + j + 1;      /* the next sample starts the cycle */
                v->sc_ci = ci;
            }
            if (g == 1)                         /* for drone I's cross-FM, next block */
                ybuf[j] = y;
            if (g == 0) {                       /* for drone II: this sound, and where this oscillator restarts */
                xbuf[j] = y;
                sbuf[j] = ph + ci >= 1.0f;
                sfr[j] = sbuf[j] ? (1.0f - ph) / ci : 0.0f;
            } else if (sync && sbuf[j]) {
                ph = -sfr[j] * ci;             /* HARD SYNC: restart with drone I, at the very moment */
            }
            ph = advance(ph, ci);
            pph = advance(pph, cp);
            if (plock) {
                float d = ph - pph;
                d -= d >= 0.5f ? 1.0f : d < -0.5f ? -1.0f : 0.0f;
                pph += 0.001f * d;
                pph += pph < 0.0f ? 1.0f : pph >= 1.0f ? -1.0f : 0.0f;
            }
            sph = advance(sph, cs);
        }
        v->ph = ph;
        v->pph = pph;
        v->sph = sph;
        v->xh = xh;
        v->xc = xc;
        v->ic1 = fm_flush(ic1);
        v->ic2 = fm_flush(ic2);
        v->bc = fm_flush(bc);
        v->hs1 = fm_flush(hs1);
        v->hs2 = fm_flush(hs2);
        v->nz[0] = z0;
        v->nz[1] = z1;
        v->nz[2] = z2;
        v->nz[3] = z3;
        v->nz[4] = z4;
        v->nz[5] = z5;
        v->nh = nh;
        v->nn = nn;
        v->gf = gend;
        v->lv = lend;
        v->peak = peak;
    }
}

/* the PULSE for the n frames ahead, into pgain: two beats a cycle, the first (1 + swing) long, the second
 * (1 - swing); each a breath, open its first half (a sine), which Shape firms up: steeper through the middle
 * and flat at the top and bottom, a gate only at 100 (and even then ~15 ms edges at the default rate, and a
 * 3 ms slew: no tick). It was a swell mixed with a square gate, so any Shape over 0 stepped twice a beat.
 * Depth: how far it dips, in dB (0 .. -30 dB at 99; 100: silence) */
static float pulse_depth(int v)
{
    return v >= 100 ? 1.0f : 1.0f - fm_exp2f((float)v * (-30.0f / 99.0f * 0.166096405f));
}
/* a breath's gain at ph (0..2 a bar, two breaths; swing b1 the first's length). SHAPE under 0 firms it up, toward a
 * gate; over 0 a ramp (Evan, 2026-10-30: turning right lengthens it, as it was turning left): the rise (trough to peak) takes up to 97 % of the breath, the fall the rest, but never under
 * 20 ms (hz: breaths a second): quicker, it clicked */
static float pulse_gain(float ph, float depth, float shape, float b1, float hz)
{
    float f = ph < b1 ? ph / b1 : (ph - b1) / (2.0f - b1), o;
    if (shape > 0.0f) {
        float r = fm_minf(0.5f + 0.47f * shape, 1.0f - 0.02f * hz), u = f + 0.25f;
        u -= fm_floorf(u);
        if (r > 0.5f)
            u = u < r ? 0.5f * u / r : 0.5f + 0.5f * (u - r) / (1.0f - r);
        f = u - 0.25f;
        shape = 0.0f;
    }
    o = fm_clampf(0.5f * fm_sinf(FM_TWO_PI * f) / (1.0f + 0.98f * shape) + 0.5f, 0.0f, 1.0f);
    return 1.0f - depth * (1.0f - o);
}
/* THE TIME KNOBS (Setup 1): a power of the dial over each one's range, so most of it is for slow changes, a drone's
 * (Evan, 2026-11-07: an exponential curve gave 40 % of it to under a second): Fade 0.05 .. 60 s (a cube), Morph 0.02
 * .. 30 s (x^2.5), Scene time 0.1 s .. 5 min (x^4), 1 s near 25 on each. Saved ones converted (PROJ_FORMAT 41) */
float dr_time_s(int p, int v)
{
    const float x = fm_clampf((float)v * 0.01f, 0.0f, 1.0f), x2 = x * x;
    if (p == P_FADE)
        return 0.05f + 59.95f * x2 * x;
    if (p == P_MORPH)
        return 0.02f + 29.98f * x2 * fm_sqrtf(x);
    return 0.1f + 299.9f * x2 * x2;
}
float dr_pulse_wave(float ph)
{
    ph -= 2.0f * fm_floorf(ph * 0.5f);
    return pulse_gain(ph, pulse_depth(par[P_PULSE_DEPTH]), (float)par[P_PULSE_SHAPE] * 0.01f,
                      1.0f + (float)par[P_PULSE_SWING] * 0.01f, pulse_hz(par[P_PULSE_RATE]));
}
float dr_pulse_hz(int v)                       /* the screen's: as pulse_run's rate */
{
    const float dbeats = DIV_BEATS[(unsigned)par[P_PULSE_DIV] < DR_NDIV ? par[P_PULSE_DIV] : 2];
    if (v >= 0)
        return pulse_hz(v);
    return dr_ext_spb > 0.0f ? DR_SR / (dbeats * dr_ext_spb) : pulse_hz(par[P_PULSE_RATE]);
}
/* THE SWELL ON A MIDI CLOCK (v0.3, step 3; Evan, 2026-10-26): a breath a division of the beat (P_PULSE_DIV), its speed the
 * clock's tempo, its place steered toward the clock's beat (a gentle phase lock, ~0.3 s): it can't drift from the
 * master however its pulses wobble. The beat the UI last counted, carried on by the samples since (and on at the last
 * tempo when the clock stops). A Start: back to the top, at once */
static float ext_target(float beats_a_breath)          /* where the clock says the Swell is, 0..2 (two breaths) */
{
    float x = ext_beats() / beats_a_breath;
    x -= 2.0f * fm_floorf(x * 0.5f);
    return x;
}
static void pulse_run(uint32_t n)
{
    const int on = par[P_PULSE], ext = dr_ext_spb > 0.0f;
    const float dbeats = DIV_BEATS[(unsigned)par[P_PULSE_DIV] < DR_NDIV ? par[P_PULSE_DIV] : 2];
    const float hz = ext ? DR_SR / (dbeats * dr_ext_spb) : pulse_hz(par[P_PULSE_RATE]), step = hz * (1.0f / DR_SR),
                depth = pulse_depth(par[P_PULSE_DEPTH]);
    const float ak = 4.0f / (morph_s() * DR_SR);      /* switched on or off: in or out over the Morph */
    /* ... in dB: its dips' depth in dB follows pa (the depth reached through the floor's power), not their
     * gain (which left the first half nearly silent and all the change at the end) */
    const float floorg = fm_maxf(1.0f - depth, 0.0316f), lf = fm_log2f(floorg), dn = depth / (1.0f - floorg + 1e-9f);
    float pa = pulse_a;
    const float shape = (float)par[P_PULSE_SHAPE] * 0.01f, b1 = 1.0f + (float)par[P_PULSE_SWING] * 0.01f;
    float ph = pulse_ph, g = pulse_g, pt = 1.0f;
    uint32_t j;
    if (ext) {                                   /* steered by the clock: at its place when it starts (or a Start), else
                                                  * a fiftieth of the way a block */
        float tg = ext_target(dbeats), e = tg - ph;
        e -= e >= 1.0f ? 2.0f : e < -1.0f ? -2.0f : 0.0f;
        if (dr_ext_start || pa <= 0.0f)
            ph = tg;
        else
            ph += 0.02f * e;
        ph -= ph >= 2.0f ? 2.0f : ph < 0.0f ? -2.0f : 0.0f;
        dr_ext_start = 0;
        ext_n += n;
    }
    for (j = 0; j < n; j++) {
        float t = 1.0f;
        /* in or out like a breath: most of the change first, easing into place (an exponential approach:
         * ~98 % of the way in the Morph time); a straight line hung on, then seemed to snap at its end */
        pa += ((on ? 1.0f : 0.0f) - pa) * ak;
        if (on ? pa > 0.997f : pa < 0.003f)
            pa = on ? 1.0f : 0.0f;
        if (pa > 0.0f) {
            if (!(j & 3u))                       /* its curve every 4th sample, held (the 3 ms glide below rounds it):
                                                  * a sine and a division a sample were 2 % of the FM-1 */
                pt = pulse_gain(ph, pa >= 1.0f ? depth : dn * (1.0f - fm_exp2f(lf * pa)), shape, b1, hz);
            t = pt;
            ph += step;
            if (ph >= 2.0f) {
                ph -= 2.0f;
                if (on && par[P_LFO_LOCK])             /* a new bar: the LFO, locked to the pulse, starts over */
                    lfo_restart();
            }
        }
        g += (t - g) * 0.00753f;                 /* 1 - exp(-1 / (3 ms * SR)) */
        pgain[j] = g;
    }
    pulse_ph = pa > 0.0f || ext ? ph : 0.0f;     /* off (and out): the next one starts on a beat (on a clock, where it is) */
    pulse_a = pa;
    dr_pulse_ph = pulse_ph;
    pulse_g = g;
    dr_pulse = g;
}

/* the parameters, n samples nearer their settings (n 0: at once) */
static void pf_run(uint32_t n)
{
    int i;
    for (i = 0; i < DR_NPARAMS; i++) {
        float t = (float)par[i], d = pfstep[i] * (float)n;
        pfs[i] = !n ? t : pfs[i] < t ? fm_minf(pfs[i] + d, t) : fm_maxf(pfs[i] - d, t);
    }
}

#define OUT_KNEE 0.7f
DR_FAR_FN(void, render_group, (int, uint32_t))   /* the flash calls it in RAM the same way */
DR_FAR_FN(void, fx_run, (float *, float *, uint32_t))
/* the output clip: straight up to OUT_KNEE, then a tanh into full scale (a tanh all the way put a 3rd harmonic
 * on everything, -18 dB on a sine at 4/5, and cancelled a triangle's own) */
static inline float outclip(float x)
{
    float a = fm_fabsf(x);
    if (a <= OUT_KNEE)
        return x;
    a = OUT_KNEE + (1.0f - OUT_KNEE) * fm_tanhf((a - OUT_KNEE) * (1.0f / (1.0f - OUT_KNEE)));
    return x < 0.0f ? -a : a;
}

/* CLEAN holds the loudness (Evan, 2026-10-18; the review: it took the Swell's dips and the LFO's dark sweeps out,
 * and came in 2-8 dB louder). The sound's slow loudness is followed (over about 30 s, longer than its breath) while Clean is out; while it's
 * in, the level eases down (over about 3 s) to match it, as far as Clean is in: down only, by 12 dB at most */
static float cl_ref = -1.0f, cl_now, cl_g = 1.0f;
static void clean_hold(float *l, float *r, uint32_t k)
{
    float ms = 0.0f, a = gam[DR_G_CLEAN], to, s;
    uint32_t j;
    for (j = 0; j < k; j++)
        ms += l[j] * l[j] + r[j] * r[j];
    ms /= (float)(2u * (k ? k : 1u));
    if (cl_ref < 0.0f)
        cl_ref = cl_now = ms;
    cl_now += (ms - cl_now) * fm_minf((float)k / (3.0f * DR_SR), 1.0f);
    if (a <= 0.0f)
        cl_ref += (ms - cl_ref) * fm_minf((float)k / (30.0f * DR_SR), 1.0f);
    to = cl_now > cl_ref && cl_now > 1e-9f ? fm_maxf(fm_sqrtf(cl_ref / cl_now), 0.25f) : 1.0f;
    to = 1.0f + (to - 1.0f) * a;
    s = fm_minf((float)k / (1.0f * DR_SR), 1.0f);
    cl_g += (to - cl_g) * s;
    if (cl_g < 0.9999f)
        for (j = 0; j < k; j++) {
            l[j] *= cl_g;
            r[j] *= cl_g;
        }
}

/* the pad path's block: the samples this core takes after the wait (written by the core that renders it) */
static float padl[BLK] __attribute__((aligned(32))), padr[BLK] __attribute__((aligned(32)));
#if PAD_AHEAD
#define LD_L padq_l                              /* (the lead and the arp on this core, in the block before's pad
                                                  * path's buffer once that is mixed: dr_render) */
#define LD_R padq_r
#else
#define LD_L padl
#define LD_R padr
#endif
static uint32_t pad_k;                           /* the block's length, set before the hand-over */
static int (*pad_hand)(void), (*pad_wait)(void);

void dr_pad_hooks(int (*hand)(void), int (*wait)(void))
{
    pad_hand = hand;
    pad_wait = wait;
}

static __attribute__((noinline)) void lead_run(uint32_t n)             /* into padl / padr: it plays stopped too */
{
    const ldkind_t *K = &LD_KIND[ld.kind];
    const int no = K->n;
    uint32_t j0, j;
    int i;
    if (!ld.gate && ld.amp <= 0.0f)
        return;
    for (j0 = 0; j0 < n; j0 += CR) {
        const uint32_t je = j0 + CR < n ? j0 + CR : n;
        const float dt = (float)(je - j0) * (1.0f / DR_SR);
        float a = ld.amp, da, vib, fc, g, a1, a2, a3, pr, inc[LD_N];
        const float lg = LD_LVL * K->lvl * mx[MX_LEAD];
        const float k = K->k;
        ld.pitch += (ld.note - ld.pitch) * fm_minf(dt * ld_glk, 1.0f);
        ld.vib = ld.gate ? fm_minf(ld.vib + dt * (1.0f / K->vin), 1.0f) : ld.vib;
        ld.press += (ld.prt - ld.press) * fm_minf(dt * (1.0f / 0.05f), 1.0f);
        pr = ld.press * ld_presk;
        ld.vph += ld.vhz * dt;
        ld.vph -= ld.vph >= 1.0f ? 1.0f : 0.0f;
        vib = (K->vib * ld.vib * ld.vib * ld_vibk * (1.0f + ld.x) + 0.25f * pr) *
              fm_sinf(2.0f * FM_PI * ld.vph);   /* pressed: +25 c; the expression: none .. twice the Sound's */
        ld.fpk += (0.45f - ld.fpk) * fm_minf(dt * (1.0f / 1.6f), 1.0f);   /* the swell settling */
        ld.fenv += ((ld.gate ? ld.fpk : 0.0f) - ld.fenv) * fm_minf(dt * (ld.gate ? 1.0f / 0.22f : 1.0f / 0.6f), 1.0f);
        ld.amp = ld.gate ? ld.amp + (1.0f - ld.amp) * fm_minf(dt * ld.ia, 1.0f)
                         : fm_maxf(ld.amp - ld.amp * dt * ld.ir - 1e-5f, 0.0f);
        da = (ld.amp - a) * (1.0f / (float)CR);
        fc = K->f0 * fm_exp2f(K->fenv * ld.fenv + (ld.pitch - 60.0f) * (1.0f / 24.0f) + 1.5f * pr + ld.fl + LD_XF * ld.x);
        g = fm_tanf(FM_PI * fm_minf(fc, 0.4f * DR_SR) * (1.0f / DR_SR));
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
        for (i = 0; i < no; i++)
            inc[i] = note_inc(ld.pitch + vib + K->det[i]);
        for (j = j0; j < je; j++) {
            float l = 0.0f, r = 0.0f;
            for (i = 0; i < no; i++) {
                const float x = xosc(K->wave[i], 0.0f, ld.ph[i], inc[i], 0.5f), v3 = x - ld.ic2[i];
                const float v1 = a1 * ld.ic1[i] + a2 * v3, v2 = ld.ic2[i] + a2 * ld.ic1[i] + a3 * v3;
                ld.ic1[i] = 2.0f * v1 - ld.ic1[i];
                ld.ic2[i] = 2.0f * v2 - ld.ic2[i];
                ld.ph[i] = advance(ld.ph[i], inc[i]);
                l = i ? l + K->gl[i] * v2 : K->gl[i] * v2;
                r = i ? r + K->gr[i] * v2 : K->gr[i] * v2;
            }
            a += da;
            LD_L[j] += a * lg * l;
            LD_R[j] += a * lg * r;
        }
        for (i = 0; i < no; i++) {
            ld.ic1[i] = fm_flush(ld.ic1[i]);
            ld.ic2[i] = fm_flush(ld.ic2[i]);
        }
    }
}

/* the arp's i-th tone of its run: the chord's tones over the bass, then (two octaves) an octave up, or with the
 * first under, those an octave down first */
static float arp_val(int i)
{
    const int nn = ar.nn, oct = ar.pat % DR_ARP_NOCT;
    return ar.note[i % nn] + (float)(12 * (i / nn) - (oct == 2 ? 12 : 0));
}
/* the arp's run of L notes: the first above the last note played (up), or the last under it (down); -1 none (half
 * a semitone apart: a tone gliding to its next chord's isn't a new one) */
static int arp_from(int L, int up)
{
    int i;
    if (up) {
        for (i = 0; i < L; i++)
            if (arp_val(i) > ar.last + 0.5f)
                return i;
        return -1;
    }
    for (i = L - 1; i >= 0; i--)
        if (arp_val(i) < ar.last - 0.5f)
            return i;
    return -1;
}

/* a pattern's run as a list of tones (0 .. L - 1, ascending) into q, for the patterns that are a fixed order; its
 * length. Up and down halves are joined where they meet: a tone the same twice in a row there plays once */
static int arp_seq(int kind, int L, int8_t *q)
{
    int m = 0, g, k, n;
    switch (kind) {
    case DR_ARP_UPDOWN2:
        for (g = 0; g < 2 * L; g++)
            q[m++] = (int8_t)(g < L ? g : 2 * L - 1 - g);
        return m;
    case DR_ARP_THIRDS_UP: case DR_ARP_THIRDS_DOWN: case DR_ARP_THIRDS_UD: case DR_ARP_THIRDS_DU: {
        const int e = L > 3 ? L - 3 : L - 2;   /* (pairs a third apart; on three tones 1 3, 2 3) */
        int h;
        for (h = 0; h < 2; h++) {
            const int dn = kind == DR_ARP_THIRDS_DOWN || (kind == DR_ARP_THIRDS_UD && h) ||
                           (kind == DR_ARP_THIRDS_DU && !h);
            if (h && (kind == DR_ARP_THIRDS_UP || kind == DR_ARP_THIRDS_DOWN))
                break;
            for (g = 0; g <= e; g++) {
                const int lo = g, hi = g + 2 < L ? g + 2 : L - 1;
                q[m++] = (int8_t)(dn ? L - 1 - lo : lo);
                q[m++] = (int8_t)(dn ? L - 1 - hi : hi);
            }
        }
        break;
    }
    case DR_ARP_CASC: case DR_ARP_CASC_UP: case DR_ARP_CASC_UD:
        if (kind != DR_ARP_CASC)
            for (g = 0; g <= L - 3; g++)
                for (k = 0; k < 3; k++)
                    q[m++] = (int8_t)(g + k);
        if (kind != DR_ARP_CASC_UP)
            for (g = 0; g <= L - 3; g++)
                for (k = 0; k < 3; k++)
                    q[m++] = (int8_t)(L - 1 - g - k);
        break;
    case DR_ARP_ALBERTI:
        for (g = 0; g <= L - 3; g++) {
            q[m++] = (int8_t)g;
            q[m++] = (int8_t)(g + 2);
            q[m++] = (int8_t)(g + 1);
            q[m++] = (int8_t)(g + 2);
        }
        return m;
    case DR_ARP_CONVERGE:
        for (g = 0; m < L; g++) {
            q[m++] = (int8_t)g;
            if (m < L)
                q[m++] = (int8_t)(L - 1 - g);
        }
        return m;
    default:                                     /* DR_ARP_DIVERGE: the middle out */
        for (g = (L - 1) / 2; g >= 0; g--) {
            q[m++] = (int8_t)g;
            if (L - 1 - g != g)
                q[m++] = (int8_t)(L - 1 - g);
        }
        return m;
    }
    for (k = n = 0; k < m; k++)                  /* (where the halves meet, and the run round to its start) */
        if (k == 0 || q[k] != q[n - 1])
            q[n++] = q[k];
    return n > 1 && q[n - 1] == q[0] ? n - 1 : n;
}

/* the arp's next note (the patterns: drone.h's DR_ARP_UP ..; over one octave or two). Up, down and up and down go on
 * from the last note played, whatever the chord now: the next tone up (or down) from it, turning at the ends as the
 * pattern does, so a new chord continues the line rather than starting over */
static float arp_note(void)
{
    const int nn = ar.nn, L = nn * (ar.pat % DR_ARP_NOCT ? 2 : 1), kind = ar.pat / DR_ARP_NOCT;
    int i;
    if (ar.hl && kind <= DR_ARP_UPDOWN && L > 1) {   /* where the line goes on: the step that plays it */
        if (kind == DR_ARP_UP) {
            i = arp_from(L, 1);
            ar.step = (uint32_t)(i < 0 ? 0 : i);
        } else if (kind == DR_ARP_DOWN) {
            i = arp_from(L, 0);
            ar.step = (uint32_t)(L - 1 - (i < 0 ? L - 1 : i));
        } else {
            const int per = 2 * L - 2, k = (int)(ar.step % (uint32_t)per);
            int u = k >= 1 && k < L;             /* (the next step goes up: k 1 .. L - 1; down: L .. per - 1, 0) */
            i = arp_from(L, u);
            if (i < 0) {                         /* past the end: turned */
                u = !u;
                i = arp_from(L, u);
                i = i < 0 ? 0 : i;
            }
            ar.step = (uint32_t)(u ? i : (per - i) % per);
        }
    }
    if (L < 2)
        i = 0;
    else if (kind == DR_ARP_RANDOM || kind == DR_ARP_WALK) {
        ar.rnd = ar.rnd * 1664525u + 1013904223u;
        if (kind == DR_ARP_RANDOM) {             /* not the same twice */
            i = (int)((ar.rnd >> 16) % (uint32_t)(L - 1));
            i = i >= (int)ar.next ? i + 1 : i;
        } else {                                 /* a tone up or down, back at the ends */
            const int p = ar.next < L ? (int)ar.next : L - 1;
            i = p == 0 ? 1 : p == L - 1 ? L - 2 : p + ((ar.rnd >> 16) & 1u ? 1 : -1);
        }
    } else if (kind == DR_ARP_UPDOWN) {          /* up and down: the ends once */
        const int per = 2 * L - 2, k = (int)(ar.step % (uint32_t)per);
        i = k < L ? k : per - k;
    } else if (kind == DR_ARP_TOP || kind == DR_ARP_LOW) {   /* a pedal: the top (the lowest) every other step, the
                                                  * others going up between */
        const int k = (int)(ar.step % (uint32_t)(2 * (L - 1))), o = k >> 1;
        i = kind == DR_ARP_TOP ? (k & 1 ? L - 1 : o) : (k & 1 ? 1 + o : 0);
    } else if (kind >= DR_ARP_UPDOWN2 && kind <= DR_ARP_DIVERGE && L > 2) {
        int8_t q[6 * AR_LMAX];
        const int m = arp_seq(kind, L, q);
        i = q[ar.step % (uint32_t)m];
    } else {                                     /* up, down (and the fixed orders on two tones: up, the downward
                                                  * ones down) */
        const int dn = kind == DR_ARP_DOWN || kind == DR_ARP_THIRDS_DOWN || kind == DR_ARP_CASC;
        i = (int)(ar.step % (uint32_t)L);
        i = dn ? L - 1 - i : i;
    }
    ar.next = (uint8_t)i;
    ar.step++;
    ar.last = arp_val(i);
    ar.hl = 1;
    return ar.last;
}
/* a voice plays note at pan (-1 .. 1), at gain g */
static void arp_voice(arv_t *v, float note, float pan, float g)
{
    v->note = note;
    v->inc = note_inc(note);
    v->kg = g * fm_exp2f(-0.5f * fm_maxf(note - 72.0f, 0.0f) * (1.0f / 12.0f));   /* -3 dB an octave over C5 */
    v->env = 1.0f;
    v->gl = 0.70710678f * (1.0f - pan);
    v->gr = 0.70710678f * (1.0f + pan);
}
/* the chord pattern's step: every tone at once (over two octaves, the lower and the upper in turn), spread across the
 * stereo field, each softer as there are more (the sum as loud as a note) */
static void arp_chord(void)
{
    static const float G[4] = {1.0f, 0.70710678f, 0.57735027f, 0.5f};
    const int nn = ar.nn, o = ar.pat % DR_ARP_NOCT ? (int)(ar.step & 1u) : 0;
    int t;
    for (t = 0; t < nn && t < AR_N; t++) {
        const float pan = nn > 1 ? -0.5f + (float)t * (1.0f / (float)(nn - 1)) : 0.0f;
        arp_voice(&ar.v[t], arp_val(o * nn + t), pan, G[nn - 1]);
    }
    ar.next = (uint8_t)(o * nn + nn - 1);
    ar.step++;
    ar.last = arp_val(ar.next);
    ar.hl = 1;
}
static __attribute__((noinline)) void arp_run(uint32_t n)
{
    uint32_t j0, j;
    int i, live = 0;
    for (j0 = 0; j0 < n; j0 += CR) {
        const uint32_t je = j0 + CR < n ? j0 + CR : n;
        const float dt = (float)(je - j0) * (1.0f / DR_SR), inv = 1.0f / (float)(je - j0);
        int st;
        ar.ph += ar.inc * (float)(je - j0);
        st = ar.ph >= 1.0f;                      /* a step (on the control rate's 16 samples: 0.36 ms) */
        if (st)
            ar.ph -= ar.ph >= 2.0f ? fm_floorf(ar.ph) : 1.0f;
        if (st || (ar.pend && ar.play)) {        /* (a step in a rest between two chords, a tap's: played as the next
                                                  * chord comes, not left out; gone at the next step) */
            ar.pend = (uint8_t)(!ar.play && ar.rest && !ar.pend);
            if (ar.play && ar.nn && ar.pat / DR_ARP_NOCT == DR_ARP_CHORD)
                arp_chord();
            else if (ar.play && ar.nn) {
                arv_t *v = &ar.v[ar.step % AR_N];
                arp_voice(v, arp_note(), ar.step & 1u ? 0.35f : -0.35f, 1.0f);
            }
        }
        live = 0;
        for (i = 0; i < AR_N; i++) {
            arv_t *v = &ar.v[i];
            float a = v->amp, da, fc, g, a1, a2, a3, ph = v->ph, s1 = v->s1, s2 = v->s2;
            if (v->env <= 0.0f && a <= 0.0f)
                continue;
            live = 1;
            v->env = v->env > 1e-3f ? v->env - v->env * fm_minf(dt * ar.dec, 1.0f) : 0.0f;
            v->amp = a + (v->env - a) * fm_minf(dt * ar.ia, 1.0f);   /* (its Attack: 3 ms at least, no click) */
            v->amp = v->amp < 1e-5f && v->env <= 0.0f ? 0.0f : v->amp;
            da = (v->amp - a) * inv;
            fc = 440.0f * fm_exp2f((v->note - 69.0f) * (1.0f / 12.0f) + 1.0f + ar.pk * v->env + ar.bright + ar.fl);   /* an
                                                     * octave over the note (a Preset's brightness moves it), up to
                                                     * four as it's plucked (Pluck 100 %); never over 5 kHz */
            g = fm_tanf(FM_PI * fm_minf(fc, 5000.0f) * (1.0f / DR_SR));
            a1 = 1.0f / (1.0f + g * (g + 1.3f));
            a2 = g * a1;
            a3 = g * a2;
            for (j = j0; j < je; j++) {
                const float x = osc(ar.wave, ph, v->inc, 0.5f), v3 = x - s2;
                const float v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
                s1 = 2.0f * v1 - s1;
                s2 = 2.0f * v2 - s2;
                ph = advance(ph, v->inc);
                a += da;
                LD_L[j] += a * ar.g * v->kg * v->gl * v2;
                LD_R[j] += a * ar.g * v->kg * v->gr * v2;
            }
            v->ph = ph;
            v->s1 = fm_flush(s1);
            v->s2 = fm_flush(s2);
        }
    }
    ar.live = (uint8_t)live;
}

/* the chorus, on padl / padr in place; nothing while it's out */
static __attribute__((noinline)) void pv_chorus(uint32_t n, float *xl, float *xr, float cht)
{
    uint32_t j0, j, w = pv.chw;
    if (pv.chm <= 0.0f && cht <= 0.0f)
        return;
    for (j0 = 0; j0 < n; j0 += CR) {
        const uint32_t je = j0 + CR < n ? j0 + CR : n;
        const float dt = (float)(je - j0) * (1.0f / DR_SR), inv = 1.0f / (float)(je - j0);
        float m = pv.chm, l = pv.chl, dm, dl;
        pv.chm += (cht - pv.chm) * fm_minf(dt * (1.0f / 0.05f), 1.0f);   /* (a kind's change: 50 ms) */
        pv.chm = pv.chm < 1e-4f && cht <= 0.0f ? 0.0f : pv.chm;
        pv.chph += 0.5f * dt;
        pv.chph -= pv.chph >= 1.0f ? 1.0f : 0.0f;
        pv.chl = fm_sinf(2.0f * FM_PI * pv.chph);
        dm = (pv.chm - m) * inv;
        dl = (pv.chl - l) * inv;
        for (j = j0; j < je; j++) {
            const float da = PV_CH_D0 + PV_CH_DD * l, db = PV_CH_D0 - PV_CH_DD * l;
            const uint32_t ia = (uint32_t)da, ib = (uint32_t)db;
            const float fa = da - (float)ia, fb = db - (float)ib;
            const float a0 = pv_chd[(w - ia) & (PV_CH_N - 1u)], a1 = pv_chd[(w - ia - 1u) & (PV_CH_N - 1u)];
            const float b0 = pv_chd[(w - ib) & (PV_CH_N - 1u)], b1 = pv_chd[(w - ib - 1u) & (PV_CH_N - 1u)];
            const float g = 1.0f - 0.1f * m;
            pv_chd[w] = 0.5f * (xl[j] + xr[j]);
            w = (w + 1u) & (PV_CH_N - 1u);
            xl[j] = g * (xl[j] + m * (a0 + fa * (a1 - a0)));
            xr[j] = g * (xr[j] + m * (b0 + fb * (b1 - b0)));
            m += dm;
            l += dl;
        }
    }
    pv.chw = w;
}

/* THE STRING BODY, the Strings kind's insert: four fixed peaks (the air and wood resonances at 260 and 520 Hz, a dip
 * at the nasal 1.3 kHz, the bridge hill at 2.9 kHz; RBJ's peaking EQ, set once at init) and a 20 Hz high-pass
 * (feedback FM's offset follows its brightness, so it swells with each note: a thump under 5 Hz). Faded in and out
 * over 50 ms as a kind changes; nothing while it's out */
static const float PVB_F[4] = {260.0f, 520.0f, 1300.0f, 2900.0f}, PVB_DB[4] = {3.5f, 2.0f, -4.0f, 4.0f},
                   PVB_Q[4] = {1.8f, 2.0f, 1.4f, 1.3f};
#define PVB_HP 0.0028453f                        /* 1 - e^(-2 pi 20 / 44100) */
static float pvb_c[4][5];                        /* b0 b1 b2 a1 a2, over a0 */
static void pvs_init(void);
static void pv_body_init(void)
{
    int b;
    bwt = BWT_DEF;                               /* (the Bowed pad's table as tuned) */
    pl_own_set();
    pl_s = pl_t = 0.0f;
    pvs_init();
    for (b = 0; b < 4; b++) {
        const float A = fm_exp2f(PVB_DB[b] * (3.3219281f / 40.0f)), w = 2.0f * FM_PI * PVB_F[b] * (1.0f / DR_SR);
        const float al = fm_sinf(w) / (2.0f * PVB_Q[b]), cw = fm_cosf(w), a0 = 1.0f / (1.0f + al / A);
        pvb_c[b][0] = (1.0f + al * A) * a0;
        pvb_c[b][1] = -2.0f * cw * a0;
        pvb_c[b][2] = (1.0f - al * A) * a0;
        pvb_c[b][3] = -2.0f * cw * a0;
        pvb_c[b][4] = (1.0f - al / A) * a0;
    }
}
static __attribute__((noinline)) void pv_body(uint32_t n, float *xl, float *xr, float bt)
{
    uint32_t j0, j;
    int b, c;
    if (pv.bm <= 0.0f && bt <= 0.0f)
        return;
    for (j0 = 0; j0 < n; j0 += CR) {
        const uint32_t je = j0 + CR < n ? j0 + CR : n;
        const float dt = (float)(je - j0) * (1.0f / DR_SR);
        const float m0 = pv.bm;
        pv.bm += (bt - pv.bm) * fm_minf(dt * (1.0f / 0.05f), 1.0f);
        pv.bm = pv.bm < 1e-4f && bt <= 0.0f ? 0.0f : pv.bm;
        const float dm = (pv.bm - m0) / (float)(je - j0);
        for (c = 0; c < 2; c++) {
            float *x = c ? xr : xl, h = pv.hz[c], m = m0;
            for (j = j0; j < je; j++) {
                float y = x[j];
                for (b = 0; b < 4; b++) {
                    const float *k = pvb_c[b];
                    float *z = pv.bz[b][c];
                    const float o = k[0] * y + z[0];
                    z[0] = k[1] * y - k[3] * o + z[1];
                    z[1] = k[2] * y - k[4] * o;
                    y = o;
                }
                h += PVB_HP * (y - h);
                y -= h;
                x[j] += m * (y - x[j]);
                m += dm;
            }
            pv.hz[c] = fm_flush(h);
            for (b = 0; b < 4; b++) {
                pv.bz[b][c][0] = fm_flush(pv.bz[b][c][0]);
                pv.bz[b][c][1] = fm_flush(pv.bz[b][c][1]);
            }
        }
    }
    if (pv.bm <= 0.0f)
        pv_body_zero();
}

/* THE BOWED SECTIONS' BODIES (from the reference renders): a section's players summed on their two sides, then its
 * body: the air resonance (A0), the first corpus modes (B1- and B1+ as one wider peak) and the bridge hill (RBJ
 * peaks), the fall above it (a two-pole low-pass) and a high-pass (60 Hz; the celli's 30), scaled from the violin's
 * for celli and basses; the violas in the violins' (three bodies of three peaks cost 0.2 ms a block less on the FM-1
 * than four of four, the bands within 2 dB). Set once at init (pvs_init), read each sample */
static const float PVS_PK[4][3][3] = {           /* Hz, dB, Q: A0, B1 (B1- and B1+ as one wide peak), the bridge hill */
    {{60.0f, 6.0f, 6.0f}, {117.0f, 6.0f, 3.5f}, {900.0f, 2.0f, 0.9f}},         /* basses */
    {{105.0f, 6.0f, 8.0f}, {199.0f, 6.8f, 4.0f}, {1300.0f, 3.0f, 1.0f}},       /* celli */
    {{275.0f, 6.0f, 8.0f}, {503.0f, 7.3f, 3.5f}, {2600.0f, 5.0f, 1.2f}},       /* violins and violas */
    {{275.0f, 6.0f, 8.0f}, {503.0f, 7.3f, 3.5f}, {2600.0f, 5.0f, 1.2f}}};      /* (violas: PV_VLA_BODY) */
static const float PVS_FALL[4] = {1800.0f, 2800.0f, 4500.0f, 4500.0f}, PVS_HP[4] = {60.0f, 30.0f, 60.0f, 60.0f};
static float pvs_c[4][3][5], pvs_f[4][3], pvs_hk[4], pvs_sk[4];   /* the peaks (b0 b1 b2 a1 a2: a peak's b1 is
                                                 * its a1, pvs_body), the fall (a1 a2 a3), the HP, the sides' one-pole */
static float pvs_t[4][PV_CRB];
static float pvs_n[2][2 * PV_CRB];               /* two steps' noise, rosin and air: each player reads it
                                                 * from its own place, as its own (white noise moved on is another) */
static float pv_tt;                              /* the pad's time (s), for the players' own wander */   /* a section's two sides, the bows' noise and air (pv_run), a control
                                                 * step's; two of its players' slips */
/* THE BODIES' GRAIN: a body's response is jagged, harmonic to harmonic, its many modes; a few taps of the
 * body's middle a fraction of a millisecond to a few apart (a sparse FIR) give its peaks and dips, and vibrato moves
 * each harmonic across them. Scaled longer for the celli and the basses */
#define PVA_N 128u
#ifndef PV_GHCUT
#define PV_GHCUT (!BOWED_FULL)                  /* the held note: one pole, gone at three taus */
#endif
#ifndef PV_QUICK
#define PV_QUICK (!BOWED_FULL)                  /* a change while the note left at the last still sounds: none left
                                                  * this time, and that one fading now (quick changes: fewer notes) */
#endif
#ifndef PV_RUMIN
#define PV_RUMIN (BOWED_FULL ? 0.01f : 0.05f)   /* the irregular slipping's end, by its extra slip's weight (0.05: at
                                                  * -32 dB; a stroke's start ~35 % shorter on the dearer loop) */
#endif
#ifndef PV_BUDGET
#define PV_BUDGET (BOWED_FULL ? 0 : 1400)       /* the Bowed players' work a block at most (loop units a sample: a
                                                  * player 53, a rough start 27 more, a turn 26, a held old note 22);
                                                  * over it, the quietest held old notes end, then the quietest rough
                                                  * starts go plain for the block, then the quietest players letting
                                                  * go stop. What can't go, 16 held players turning, is 1,264: the
                                                  * budget always holds (0: no budget) */
#endif
#ifndef PV_BUDGET_SET
#define PV_BUDGET_SET 150                        /* ... less in a block that begins with a change's setup (PV_DEFER) */
#endif
#ifndef PV_TURNRU
#define PV_TURNRU BOWED_FULL                    /* 0: a turn's crossfade without the irregular slipping's second
                                                  * slip (four waves a sample to two, where the changes peak) */
#endif
#ifndef PV_APBUS
#define PV_APBUS 2                               /* (BOWED_FULL 0) the diffusion once on the sum, not in each body:
                                                 * 1 the middle only, 2 each side */
#endif
#ifndef PV_TAIL
#define PV_TAIL (PAD_AHEAD && !BOWED_FULL && PV_APBUS)   /* 1: Bowed's job leaves its last stage (pv_tail: the width
                                                 * and the diffusion on the bodies' sum, the pad's filter, the chorus,
                                                 * the Strings body, the sends) to the first core, which runs it in the
                                                 * next block beside the second core's next job (the same samples) */
#endif
/* (pv_tail) a job's record of what its last stage reads, one for each of two jobs in a row (pvt_p: the one the job
 * writes); its bodies' middles and widths go in the same half of pvm_mid and pvw_snd */
typedef struct {
    float c[BLK / CR][3];                        /* each step's pad filter (a1 a2 a3, as pv_run's glide had it) */
    float cht, bt, apg, kd, kr;                  /* the chorus's and the body's targets, the diffusion's allpasses,
                                                  * the pad's sends (delay, reverb) */
    uint32_t n, cr, w;                           /* its samples, its step, the steps with the bodies' width to run */
    uint8_t on, live, snd;                       /* run (pv_run), its voices still sounding, its sends */
} pvt_t;
static pvt_t pvt[2];
static uint8_t pvt_p, pvt_defer;                 /* the half the job writes; whether it leaves its last stage to this
                                                  * core (set at the hand-over); pvt_q, a record left here (+1, 0: none) */
static const float PVA_MS[3] = {0.29f, 0.53f, 0.97f};
static const float PVA_X[4] = {1.6f, 1.3f, 1.0f, 1.0f};   /* basses, celli, violins and violas */
#if BOWED_FULL
static float pva_buf[4][3][PVA_N];
#define PVA_IN(x) (x)
#define PVA_OUT(x) (x)
#elif !PV_APBUS
static int16_t pva_buf[4][3][PVA_N];             /* (BOWED_FULL 0: int16, +-4) */
#endif
#if !BOWED_FULL
#define PVA_IN(x) ((int16_t)fm_clampf((x) * 8192.0f, -32767.0f, 32767.0f))
#define PVA_OUT(x) ((float)(x) * (1.0f / 8192.0f))
#endif
#if BOWED_FULL || !PV_APBUS
static uint32_t pva_w[4];
#endif
static uint32_t pva_d[4][3];
/* the bodies' peaks; x: how far toward the soft shape (bwt.b1f/B1Q/HILLF/HILLX); the shape is
 * the quiet bow's, gone by fff (Frej, 2026-12-07: more body helps at pp, rings too much loud) */
static float pvs_x = -1.0f;
#define PVE_N 2048u
#if BOWED_FULL
static float pvw_buf[4][PVE_N], pvw_h[4];
#endif
#if BOWED_FULL
static uint32_t pvw_w[4];
#endif
#define PVW_G 1.0614898f                        /* (1 / the root of the taps' squares) */
static uint32_t pve_d[4][6];
static const float PVE_MS[4][6] = {{7.1f, 13.9f, 21.3f, 5.3f, 11.7f, 19.1f},   /* basses: left three, right three */
                                   {9.7f, 15.2f, 23.6f, 4.1f, 12.8f, 18.4f},   /* celli */
                                   {3.7f, 10.4f, 17.8f, 8.3f, 14.6f, 22.9f},   /* violins and violas */
                                   {6.2f, 12.4f, 20.1f, 4.9f, 13.3f, 22.2f}};  /* (violas: PV_VLA_BODY) */
#if !BOWED_FULL
/* (BOWED_FULL 0) the width as one shared line: each body sends its middle at its width (pvs_body), the sum's six
 * reflections (the violins' times x 0.9) go to the sides once (pvw_run); int16, 21 ms, 2 KB */
#define PVW_N 1024u
#define PVW_Q 16384.0f                           /* (the line's scale: +-2; the reference take's sends reach 0.54) */
static int16_t pvw_line[PVW_N];
static float pvw_snd[PV_CRB], pvw_sh;            /* (a step's, summed over the bodies) */
static int16_t pvw_q[2][BLK];                    /* ... as the line takes it, a half for each of two jobs in a row (pvt_p) */
static uint32_t pvw_lw;
static int pvw_any;
static const uint32_t PVW_D[6] = {(uint32_t)(3.7f * 0.9f * DR_SR / 1000.0f), (uint32_t)(10.4f * 0.9f * DR_SR / 1000.0f),
                                  (uint32_t)(17.8f * 0.9f * DR_SR / 1000.0f), (uint32_t)(8.3f * 0.9f * DR_SR / 1000.0f),
                                  (uint32_t)(14.6f * 0.9f * DR_SR / 1000.0f), (uint32_t)(22.9f * 0.9f * DR_SR / 1000.0f)};
#if PV_APBUS
#define PVM_X 1.3f                               /* (the allpasses' times: the celli's) */
static float pvm_mid[2][BLK];
static int16_t pvm_buf[2][3][PVA_N];
static uint32_t pvm_w;
#endif
static __attribute__((noinline)) void pvw_run(int p, float *padl, float *padr, uint32_t j0, uint32_t je)
{
    const int16_t *L = pvw_line;
    const int16_t *snd = pvw_q[p];
    uint32_t j, w = pvw_lw;
    float h = pvw_sh;
#if PV_APBUS
    static const uint32_t D0 = (uint32_t)(0.29f * PVM_X * DR_SR / 1000.0f + 0.5f), D1 = (uint32_t)(0.53f * PVM_X * DR_SR / 1000.0f + 0.5f),
                          D2 = (uint32_t)(0.97f * PVM_X * DR_SR / 1000.0f + 0.5f);
    uint32_t a = pvm_w;
    float *mid = pvm_mid[p];
    const float ag = pvt[p].apg;
#endif
    for (j = j0; j < je; j++, w = (w + 1u) & (PVW_N - 1u)) {
        pvw_line[w] = snd[j];
        const float sd = (PVW_G / PVW_Q) * (0.5f * (float)L[(w - PVW_D[0]) & (PVW_N - 1u)] - 0.45f * (float)L[(w - PVW_D[3]) & (PVW_N - 1u)] +
                                            0.4f * (float)L[(w - PVW_D[1]) & (PVW_N - 1u)] - 0.35f * (float)L[(w - PVW_D[4]) & (PVW_N - 1u)] +
                                            0.3f * (float)L[(w - PVW_D[2]) & (PVW_N - 1u)] - 0.25f * (float)L[(w - PVW_D[5]) & (PVW_N - 1u)]);
        h += 0.0194f * (sd - h);
#if PV_APBUS
        {
            const float m = mid[j];
            float x = PV_APBUS == 2 ? m + (sd - h) : m, o, v;
            int c;
            mid[j] = 0.0f;
            for (c = 0; c < PV_APBUS; c++) {
                int16_t *b0 = pvm_buf[c][0], *b1 = pvm_buf[c][1], *b2 = pvm_buf[c][2];
                o = PVA_OUT(b0[(a - D0) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b0[a] = PVA_IN(v);
                o = PVA_OUT(b1[(a - D1) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b1[a] = PVA_IN(v);
                o = PVA_OUT(b2[(a - D2) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b2[a] = PVA_IN(v);
                if (PV_APBUS == 1) {
                    padl[j] += x + (sd - h);
                    padr[j] += x - (sd - h);
                } else if (c == 0) {
                    padl[j] += x;
                    x = m - (sd - h);
                } else
                    padr[j] += x;
            }
            a = (a + 1u) & (PVA_N - 1u);
        }
#else
        padl[j] += sd - h;
        padr[j] -= sd - h;
#endif
    }
#if PV_APBUS
    pvm_w = a;
#endif
    pvw_lw = w;
    pvw_sh = fm_flush(h);
}
#endif
/* a job's last stage (pvt[p]): the bodies' width and diffusion, the pad's filter step by step as the job had it, the
 * chorus and the Strings body; at the job's end, or (pvt_defer) on the first core in the next block */
static __attribute__((noinline)) void pv_tail(int p, float *padl, float *padr)
{
    pvt_t *t = &pvt[p];
    uint32_t j0, j;
    int i;
    for (j0 = 0; j0 < t->n; j0 += t->cr) {
        const uint32_t je = j0 + t->cr < t->n ? j0 + t->cr : t->n, st = j0 / t->cr;
        const float a1 = t->c[st][0], a2 = t->c[st][1], a3 = t->c[st][2];
#if !BOWED_FULL
        if (t->w >> st & 1u)
            pvw_run(p, padl, padr, j0, je);
#endif
        for (i = 0; i < 2; i++) {
            float *x = i ? padr : padl, s1 = pv.s1[i], s2 = pv.s2[i];
            for (j = j0; j < je; j++) {
                const float v3 = x[j] - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
                s1 = 2.0f * v1 - s1;
                s2 = 2.0f * v2 - s2;
                x[j] = v2;
            }
            pv.s1[i] = fm_flush(s1);
            pv.s2[i] = fm_flush(s2);
        }
    }
    pv_chorus(t->n, padl, padr, t->cht);
    pv_body(t->n, padl, padr, t->bt);
    if (!t->live)
        pv.s1[0] = pv.s1[1] = pv.s2[0] = pv.s2[1] = 0.0f;   /* (its tail is under the voices' release) */
    t->on = 0;
}
static void pvt_run(void)                        /* (pvt_defer) the block before's last stage, here, into what
                                                  * the effects and the mix read of it (padq, sndq) */
{
    const int p = pvt_q - 1;
    pvt_t *t = &pvt[p];
    pvt_q = 0;
    if (!t->on)
        return;
#if PAD_AHEAD
    pv_tail(p, padq_l, padq_r);
    if (t->snd) {
        uint32_t j;
        for (j = 0; j < t->n; j++) {
            const float m = 0.5f * (padq_l[j] + padq_r[j]);
            sndq_d[j] = 0.0f;                    /* (as snd_part: added to a cleared sum) */
            sndq_r[j] = 0.0f;
            sndq_d[j] += m * t->kd;
            sndq_r[j] += m * t->kr;
        }
    }
#endif
}
static void pvs_shape(float x)
{
    int g, b;
    if (fm_fabsf(x - pvs_x) < 0.01f)
        return;
    pvs_x = x;
    for (g = 0; g < PVS_NB; g++)
        for (b = 0; b < 3; b++) {
            const float *q = PVS_PK[g][b];
            const float gx = b == 0 ? bwt.a0x : b == 1 ? 1.0f + (bwt.b1x - 1.0f) * x : 1.0f + (bwt.hillx - 1.0f) * x;
            const float fx = (b == 1 && PVS_UP(g) ? 1.0f + (bwt.b1f - 1.0f) * x : b == 2 ? 1.0f + (bwt.hillf - 1.0f) * x : 1.0f);
            const float qx = b == 1 && PVS_UP(g) ? 1.0f + (bwt.b1q - 1.0f) * x : b == 0 && PVS_UP(g) ? bwt.a0q : 1.0f;
            const float A = fm_exp2f(q[1] * gx * (3.3219281f / 40.0f)), w = 2.0f * FM_PI * q[0] * fx * (1.0f / DR_SR);
            const float al = fm_sinf(w) / (2.0f * q[2] * qx), cw = fm_cosf(w), a0 = 1.0f / (1.0f + al / A);
            pvs_c[g][b][0] = (1.0f + al * A) * a0;
            pvs_c[g][b][1] = -2.0f * cw * a0;
            pvs_c[g][b][2] = (1.0f - al * A) * a0;
            pvs_c[g][b][3] = -2.0f * cw * a0;
            pvs_c[g][b][4] = (1.0f - al / A) * a0;
        }
}
/* each body's own EQ after its peaks, for fitting to a recording: up to PVX_N filters (type 0 off, 1 peak,
 * 2 low shelf, 3 high shelf; Hz, dB, Q), on the middle; read from the file $PV_TUNE in a host build with PV_TUNE */
static float pvx_c[PVS_NB][PVX_N][5], pvx_z[PVS_NB][PVX_N][2], pvx_zs[PVS_NB][2];   /* (zs: the register filter
                                                 * on the sides, pvs_body) */
static int pvx_n[PVS_NB];
/* a second set for the loud bow: each filter's Hz, dB, Q moved toward it as the force goes from 0.3 to
 * 0.95 (the same filter in both, or the soft's dB 0 where only the loud has one) */
static float pvx_x = -1.0f;
static int pvx_dyn = 1;
static void pvx_coef(int t, float hz, float db, float qq, float *c)
{
    {                                    /* (RBJ's cookbook) */
        const float A = fm_exp2f(db * (3.3219281f / 40.0f)), w = 2.0f * FM_PI * hz * (1.0f / DR_SR);
        const float cw = fm_cosf(w), al = fm_sinf(w) / (2.0f * qq), sa = 2.0f * fm_sqrtf(A) * al;
        float b0, b1, b2, a0, a1, a2;
        if (t == 1) {
            b0 = 1.0f + al * A, b1 = -2.0f * cw, b2 = 1.0f - al * A, a0 = 1.0f + al / A, a1 = -2.0f * cw, a2 = 1.0f - al / A;
        } else if (t == 2) {
            b0 = A * ((A + 1.0f) - (A - 1.0f) * cw + sa), b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw);
            b2 = A * ((A + 1.0f) - (A - 1.0f) * cw - sa), a0 = (A + 1.0f) + (A - 1.0f) * cw + sa;
            a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cw), a2 = (A + 1.0f) + (A - 1.0f) * cw - sa;
        } else {
            b0 = A * ((A + 1.0f) + (A - 1.0f) * cw + sa), b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw);
            b2 = A * ((A + 1.0f) + (A - 1.0f) * cw - sa), a0 = (A + 1.0f) - (A - 1.0f) * cw + sa;
            a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cw), a2 = (A + 1.0f) - (A - 1.0f) * cw - sa;
        }
        c[0] = b0 / a0, c[1] = b1 / a0, c[2] = b2 / a0, c[3] = a1 / a0, c[4] = a2 / a0;
    }
}
#define PVX_REG 8                                /* (the filter that follows the register, rgn) */
static float pvx_w[PVS_NB] = {1.0f, 1.0f, 1.0f, 1.0f};
static void pvx_one(int g, int i, float x)       /* one filter, its two sets mixed at x */
{
    const float *a = bwt.eq[g][i], *b = bwt.eql[g][i];
    const int t = (int)(a[0] > 0.0f ? a[0] : b[0]);
    if (t <= 0) {
        pvx_c[g][i][0] = 1.0f, pvx_c[g][i][1] = pvx_c[g][i][2] = pvx_c[g][i][3] = pvx_c[g][i][4] = 0.0f;
        return;
    }
    const float fa = a[0] > 0.0f ? a[1] : b[1], fb = b[0] > 0.0f ? b[1] : a[1];
    const float qa = a[0] > 0.0f ? a[3] : b[3], qb = b[0] > 0.0f ? b[3] : a[3];
    const float da = a[0] > 0.0f ? a[2] : 0.0f, db = b[0] > 0.0f ? b[2] : 0.0f;
    pvx_coef(t, fa * fm_exp2f(x * fm_log2f(fb / fa)), (da + x * (db - da)) * (i == PVX_REG ? pvx_w[g] : 1.0f),
             qa + x * (qb - qa), pvx_c[g][i]);
}
static void pvx_reg(const int *nbg, const float *nsum)   /* each body's register filter, by its players' notes */
{
    int g;
    for (g = 0; g < PVS_NB; g++) {
        const float lo = bwt.rgn[g][0], hi = bwt.rgn[g][1];
        const float w0 = bwt.rgn[g][2], w = hi <= lo ? 1.0f : nbg[g + 1] ? w0 + (1.0f - w0) * fm_clampf((nsum[g + 1] / (float)nbg[g + 1] - lo) / (hi - lo), 0.0f, 1.0f) : pvx_w[g];
        if (fm_fabsf(w - pvx_w[g]) > 0.04f || (w != pvx_w[g] && (w == w0 || w == 1.0f))) {
            pvx_w[g] = w;
            if (pvx_dyn && pvx_x >= 0.0f)
                pvx_one(g, PVX_REG, pvx_x);
        }
    }
}
static void pvx_mix(float F)                     /* the two sets mixed as the force has it */
{
    const float x = fm_clampf((F - 0.3f) * (1.0f / 0.65f), 0.0f, 1.0f);
    int g, i;
    if (!pvx_dyn || fm_fabsf(x - pvx_x) < 0.01f)
        return;
    pvx_x = x;
    for (g = 0; g < PVS_NB; g++)
        for (i = 0; i < PVX_N; i++)
            pvx_one(g, i, x);
}
static void pvx_init(void)
{
    int g, i;
    for (g = 0; g < PVS_NB; g++) {
        pvx_n[g] = 0;
        for (i = 0; i < PVX_N; i++) {
            const int t = (int)bwt.eq[g][i][0];
            float *c = pvx_c[g][pvx_n[g]];
            if (t <= 0 || bwt.eq[g][i][2] == 0.0f)
                continue;
            pvx_coef(t, bwt.eq[g][i][1], bwt.eq[g][i][2], bwt.eq[g][i][3], c);
            pvx_z[g][pvx_n[g]][0] = pvx_z[g][pvx_n[g]][1] = 0.0f;
            pvx_n[g]++;
        }
        if (pvx_dyn) {                           /* (all the slots up to the last used, in place: pvx_mix) */
            for (pvx_n[g] = PVX_N; pvx_n[g] > 0 && bwt.eq[g][pvx_n[g] - 1][0] <= 0.0f && bwt.eql[g][pvx_n[g] - 1][0] <= 0.0f; pvx_n[g]--)
                ;
            for (i = 0; i < PVX_N; i++)
                pvx_z[g][i][0] = pvx_z[g][i][1] = 0.0f;
            pvx_zs[g][0] = pvx_zs[g][1] = 0.0f;
        }
    }
    pvx_x = -1.0f;
    pvx_mix(0.0f);
}
static void pvs_init(void)
{
    pvx_init();
    for (int g0 = 0; g0 < PVS_NB; g0++)
        for (int b0 = 0; b0 < 3; b0++)
            pva_d[g0][b0] = (uint32_t)(PVA_MS[b0] * PVA_X[g0] * bwt.apx * (DR_SR / 1000.0f) + 0.5f);
    int g, b;
    pvs_shape(1.0f);
    for (g = 0; g < PVS_NB; g++) {
        for (b = 0; b < 6; b++)
            pve_d[g][b] = (uint32_t)(PVE_MS[g][b] * (DR_SR / 1000.0f) + 0.5f);
    }
    for (g = 0; g < PVS_NB; g++) {
        const float gf = fm_tanf(FM_PI * PVS_FALL[g] * bwt.fallx * (1.0f / DR_SR)), k = 1.79f;
        pvs_f[g][0] = 1.0f / (1.0f + gf * (gf + k));
        pvs_f[g][1] = gf * pvs_f[g][0];
        pvs_f[g][2] = gf * pvs_f[g][1];
        pvs_hk[g] = 1.0f - fm_expf(-2.0f * FM_PI * (PVS_HP[g]) * (1.0f / DR_SR));
        pvs_sk[g] = 1.0f - fm_expf(-2.0f * FM_PI * PVS_FALL[g] * bwt.fallx * (1.0f / DR_SR));
    }
}
/* pvs_t through body g, into the pad: the middle through the body, the sides through a one-pole at its fall (the body
 * on each side cost 0.28 ms a block on the FM-1's second core; the sound within 0.6 dB, side to middle) */
static __attribute__((noinline)) void pvs_body(int g, uint32_t j0, uint32_t je)
{
    const float a1 = pvs_f[g][0], a2 = pvs_f[g][1], a3 = pvs_f[g][2], hk = pvs_hk[g], kf = pvs_sk[g];
#if BOWED_FULL
    const float *k0 = pvs_c[g][0], *k1 = pvs_c[g][1], *k2 = pvs_c[g][2];
#endif
    float (*z)[2] = pv.sz[g];
    float s1 = pv.sf[g][0], s2 = pv.sf[g][1], sl = pv.sf[g][2], h = pv.sh[g];
    float z00 = z[0][0], z01 = z[0][1], z10 = z[1][0], z11 = z[1][1];
    float z20 = z[2][0], z21 = z[2][1];
    uint32_t j;
    int b;
    {
#if BOWED_FULL
        const float c0 = k0[0], c1 = k0[1], c2 = k0[2], c4 = k0[4];
#endif
        float *t0 = pvs_t[0], *t1 = pvs_t[1];
        const uint32_t n = je - j0;
        for (j = 0; j < n; j++) {
            const float x = 0.5f * (t0[j] + t1[j]), y = 0.5f * (t0[j] - t1[j]);
#if BOWED_FULL
            const float o0 = c0 * x + z00;
            z00 = c1 * (x - o0) + z01;
            z01 = c2 * x - c4 * o0;
            t0[j] = o0;
#else
            t0[j] = x;                           /* (the peaks: in the body's EQ, bwt.eq) */
#endif
            t1[j] = y;
        }
    }
#if BOWED_FULL
    {
        const float c0 = k1[0], c1 = k1[1], c2 = k1[2], c4 = k1[4];
        const float d0 = k2[0], d1 = k2[1], d2 = k2[2], d4 = k2[4];
        float *t0 = pvs_t[0];
        const uint32_t n = je - j0;
        for (j = 0; j < n; j++) {
            const float o0 = t0[j];
            const float o1 = c0 * o0 + z10;
            z10 = c1 * (o0 - o1) + z11;
            z11 = c2 * o0 - c4 * o1;
            {
            const float o2 = d0 * o1 + z20;
            z20 = d1 * (o1 - o2) + z21;
            z21 = d2 * o1 - d4 * o2;
            t0[j] = o2;
            }
        }
    }
#endif
#if !(!BOWED_FULL && PV_APBUS)
    {                                            /* the body's diffusion: three allpasses in a row, so a
                                                  * slip's click spreads over a millisecond or two, its spectrum kept */
        float *t0 = pvs_t[0];
        const uint32_t n = je - j0, d0 = pva_d[g][0], d1 = pva_d[g][1], d2 = pva_d[g][2];
        __typeof__(pva_buf[0][0][0]) *b0 = pva_buf[g][0], *b1 = pva_buf[g][1], *b2 = pva_buf[g][2];
        uint32_t w = pva_w[g];
        const float ag = bwt.apg;
        for (j = 0; j < n; j++, w = (w + 1u) & (PVA_N - 1u)) {
            float x = t0[j], o, v;
            o = PVA_OUT(b0[(w - d0) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b0[w] = PVA_IN(v);
            o = PVA_OUT(b1[(w - d1) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b1[w] = PVA_IN(v);
            o = PVA_OUT(b2[(w - d2) & (PVA_N - 1u)]); v = x + ag * o; x = o - ag * v; b2[w] = PVA_IN(v);
            t0[j] = x;
        }
        pva_w[g] = w;
    }
#endif
    for (j = j0; j < je; j++) {                  /* (the fall and the low cut; the sides' one-pole) */
        const float o2 = pvs_t[0][j - j0], y = pvs_t[1][j - j0];
        const float v3 = o2 - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2.0f * v1 - s1;
        s2 = 2.0f * v2 - s2;
        h += hk * (v2 - h);
        sl += kf * (y - sl);
        pvs_t[0][j - j0] = v2 - h;
        pvs_t[1][j - j0] = sl;
    }
    {                                            /* its own EQ (mixed by force, pvx_mix): two filters at a time
                                                 * over the step, their coefficients held; the register filter
                                                 * (PVX_REG) on the sides too, in the same pass as the middle's (a low
                                                 * cut there: the sides would keep what the middle's lost) */
    const int nr = pvx_n[g] > PVX_REG && pvx_dyn ? PVX_REG : pvx_n[g];
    for (b = 0; b + 1 < nr; b += 2) {
        const float c0 = pvx_c[g][b][0], c1 = pvx_c[g][b][1], c2 = pvx_c[g][b][2], c3 = pvx_c[g][b][3], c4 = pvx_c[g][b][4];
        const float d0 = pvx_c[g][b + 1][0], d1 = pvx_c[g][b + 1][1], d2 = pvx_c[g][b + 1][2], d3 = pvx_c[g][b + 1][3],
                    d4 = pvx_c[g][b + 1][4];
        float z0 = pvx_z[g][b][0], z1 = pvx_z[g][b][1], y0 = pvx_z[g][b + 1][0], y1 = pvx_z[g][b + 1][1], *t0 = pvs_t[0];
        const uint32_t n = je - j0;
        for (j = 0; j < n; j++) {
            const float x = t0[j], o = c0 * x + z0;
            z0 = c1 * x - c3 * o + z1;
            z1 = c2 * x - c4 * o;
            const float p = d0 * o + y0;
            y0 = d1 * o - d3 * p + y1;
            y1 = d2 * o - d4 * p;
            t0[j] = p;
        }
        pvx_z[g][b][0] = z0;
        pvx_z[g][b][1] = z1;
        pvx_z[g][b + 1][0] = y0;
        pvx_z[g][b + 1][1] = y1;
    }
    if (nr < pvx_n[g]) {                         /* the register filter, the middle and the sides together */
        const float c0 = pvx_c[g][PVX_REG][0], c1 = pvx_c[g][PVX_REG][1], c2 = pvx_c[g][PVX_REG][2],
                    c3 = pvx_c[g][PVX_REG][3], c4 = pvx_c[g][PVX_REG][4];
        float z0 = pvx_z[g][PVX_REG][0], z1 = pvx_z[g][PVX_REG][1], s0 = pvx_zs[g][0], s1 = pvx_zs[g][1];
        float *t0 = pvs_t[0], *t1 = pvs_t[1];
        const uint32_t n = je - j0;
        for (j = 0; j < n; j++) {
            const float x = t0[j], o = c0 * x + z0, xs = t1[j], os = c0 * xs + s0;
            z0 = c1 * x - c3 * o + z1;
            z1 = c2 * x - c4 * o;
            s0 = c1 * xs - c3 * os + s1;
            s1 = c2 * xs - c4 * os;
            t0[j] = o;
            t1[j] = os;
        }
        pvx_z[g][PVX_REG][0] = z0;
        pvx_z[g][PVX_REG][1] = z1;
        pvx_zs[g][0] = fm_flush(s0);
        pvx_zs[g][1] = fm_flush(s1);
        b = PVX_REG + 1;
    }
    for (; b < pvx_n[g]; b++) {                  /* (an odd one, or the one after the register filter) */
        const float c0 = pvx_c[g][b][0], c1 = pvx_c[g][b][1], c2 = pvx_c[g][b][2], c3 = pvx_c[g][b][3], c4 = pvx_c[g][b][4];
        float z0 = pvx_z[g][b][0], z1 = pvx_z[g][b][1], *t0 = pvs_t[0];
        const uint32_t n = je - j0;
        for (j = 0; j < n; j++) {
            const float x = t0[j], o = c0 * x + z0;
            z0 = c1 * x - c3 * o + z1;
            z1 = c2 * x - c4 * o;
            t0[j] = o;
        }
        pvx_z[g][b][0] = z0;
        pvx_z[g][b][1] = z1;
    }
    }
    for (j = j0; j < je; j++) {
        const float hp = pvs_t[0][j - j0], sl = pvs_t[1][j - j0];
#if !BOWED_FULL && PV_APBUS
        pvm_mid[pvt_p][j] += hp;                 /* (its middle: diffused on the sum, pvw_run) */
        padl[j] += sl;
        padr[j] -= sl;
#else
        padl[j] += hp + sl;
        padr[j] += hp - sl;
#endif
#if !BOWED_FULL
        pvw_snd[j - j0] += bwt.sw[g] * hp;        /* (its width: the shared line, pvw_run) */
#else
        if (bwt.sw[g] > 0.0f) {                   /* its width: reflections of the middle into the sides,
                                                 * left and right opposite, so the two sides grow apart while the
                                                 * middle (mono) stays as it was; under ~150 Hz less */
            float *eb = pvw_buf[g];
            const uint32_t w = pvw_w[g], *d = pve_d[g];
            eb[w] = hp;
            const float sd = PVW_G * (0.5f * eb[(w - d[0]) & (PVE_N - 1u)] - 0.45f * eb[(w - d[3]) & (PVE_N - 1u)] +
                                      0.4f * eb[(w - d[1]) & (PVE_N - 1u)] - 0.35f * eb[(w - d[4]) & (PVE_N - 1u)] +
                                      0.3f * eb[(w - d[2]) & (PVE_N - 1u)] - 0.25f * eb[(w - d[5]) & (PVE_N - 1u)]);
            pvw_h[g] += 0.0194f * (sd - pvw_h[g]);   /* (1 - e^(-2 pi 150 / 48000)) */
            padl[j] += bwt.sw[g] * (sd - pvw_h[g]);
            padr[j] -= bwt.sw[g] * (sd - pvw_h[g]);
            pvw_w[g] = (w + 1u) & (PVE_N - 1u);
        }
#endif
    }
    pv.sf[g][0] = fm_flush(s1);
    pv.sf[g][1] = fm_flush(s2);
    pv.sf[g][2] = fm_flush(sl);
    pv.sh[g] = fm_flush(h);
    z[0][0] = fm_flush(z00);
    z[0][1] = fm_flush(z01);
    z[1][0] = fm_flush(z10);
    z[1][1] = fm_flush(z11);
    z[2][0] = fm_flush(z20);
    z[2][1] = fm_flush(z21);
}

typedef struct {                                /* a steady Bowed player's step (pv_run): its wave's slip b and slope
                                                 * k = (b - 1) / b, corner kc, envelope, sides */
    pv_t *v;
    float ph, inc, b, k, kc, c1, c2, a, da, gl, gr;
} pvb_t;
/* a steady player's step, a function of its own so its loop keeps everything in registers (29 instructions a sample
 * on the FM-1, against 34.5 a player for two side by side in pv_run). The wave's u = b - 2 ph kept in place of the
 * phase, wrapping where ph would */
static __attribute__((noinline)) void pvb_one(const pvb_t *p, float *ol, float *orr, uint32_t n)
{
    const float b = p->b, k = p->k, kc = p->kc, i2 = 2.0f * p->inc, da = p->da, gl = p->gl, gr = p->gr, lo = b - 2.0f;
    float u = b - 2.0f * p->ph, c1 = p->c1, c2 = p->c2, a = p->a;
    uint32_t j;
    for (j = 0; j < n; j++) {
        const float x = fm_minf(1.0f + u, k * u);   /* (the two lines meet at b) */
        c1 += kc * (x - c1);
        c2 += kc * (c1 - c2);
        a += da;
        u -= i2;
        u += u <= lo ? 2.0f : 0.0f;
        ol[j] += gl * (a * c2);
        orr[j] += gr * (a * c2);
    }
    p->v->fb0 = fm_flush(c1);
    p->v->fb1 = fm_flush(c2);
    p->v->ph = fm_clampf(0.5f * (b - u), 0.0f, 0.99999994f);
}

/* the voices into padl / padr, then the stereo low-pass (one set of coefficients, two states). A kind's players move
 * on their own (PAD_KIND: drift, vibrato, scoop), each control step: the drift white noise through two one-poles
 * (dts the time of each), scaled so its spread is one; the vibrato's rate and depth each player's own (0.88 .. 1.12
 * of the kind's rate, 0.6 .. 1.2 of its depth), coming in over 0.8 s after a delay. Bowed players go to their
 * section's two sides (pvs_t), a section at a time, and through its body (pvs_body) */
static __attribute__((noinline)) void pv_run(uint32_t n)
{
    pvt_t *t = &pvt[pvt_p];                     /* (its last stage's record: pv_tail) */
    uint32_t j0, j;
    int i, g, live = 0, nb = 0, qt, Fs;
    const padkind_t *pk = &PAD_KIND[pad_kind];
    const int mod = pv.drift > 0.0f || pv.vib > 0.0f || pk->scoop > 0.0f;
    const uint32_t cr = pk->force > 0.0f ? PV_CRB : CR;   /* (Bowed: its players' control a step of 32 samples) */
    const float F0 = pv.F;                      /* (Bowed) the bow's force, gliding (0.1 s) to DARK's */
    float wa = 0.0f, wn = 0.0f, ba, bn, kn, F, dF;
    const float kx = 1.0f - fm_expf(-2.0f * FM_PI * 12.0f * (float)cr * (1.0f / DR_SR));   /* (Bowed) a turn's crossfade */
    if (!pv.live) {
        pv.F = pv.Ft;                           /* silent: the next stroke starts at the force set now */
        return;
    }
    if (pv.drift > 0.0f) {                      /* var of two one-poles on uniform noise: a^4 (1 + p^2) / (1 - p^2)^3 / 3 */
        const float p = 1.0f - (wa = (float)cr / (DR_SR * (pk->dts > 0.0f ? pk->dts : 4.0f))), q = 1.0f - p * p;
        wn = pv.drift * fm_sqrtf(3.0f * q * q * q / (1.0f + p * p)) / (wa * wa);
    }
    {                                           /* (Bowed) a player's lean: the same, over 1.2 s; the bows' noise */
        const float p = 1.0f - (ba = (float)cr / (DR_SR * 1.2f)), q = 1.0f - p * p;
        bn = fm_sqrtf(3.0f * q * q * q / (1.0f + p * p)) / (ba * ba);
        pv.F += (pv.Ft - pv.F) * fm_minf((float)n * (1.0f / (0.1f * DR_SR)), 1.0f);
        if (pk->force > 0.0f)
            pvs_shape(fm_clampf((0.95f - pv.F) * (1.0f / 0.85f), 0.0f, 1.0f));
        kn = 1.0f - fm_expf(-2.0f * FM_PI * (1500.0f + 4000.0f * pv.F) * (1.0f / DR_SR));
        F = F0;
        dF = (pv.F - F0) * (float)cr / (float)n;
        Fs = fm_fabsf(pv.Ft - pv.F) < 0.002f;    /* (the bow's force still: its players' steering kept mid-stroke) */
    }
#if PV_BUDGET || OM_PROF
    if (pk->force > 0.0f) {                     /* the players' work this block, by what each is doing */
        int u = 0, st = 0;
        for (i = 0; i < DR_PAD_N; i++) {
            pv_t *v = &pv.v[i];
            v->cut &= (uint8_t)~32u;
            if (v->lvl > 0.0f || v->amp > 0.0f) {
                const int rough = (v->cut & 128u) || (v->ta >= 0.0f && v->ta < 0.05f);
                u += 53 + (rough ? 27 : 0) + (v->xm1 > 0.0f ? 26 : 0) + (v->ga > 0.0f ? 22 : 0);
                st += v->hv > 0.0f && v->ta >= 0.0f && v->ta < (float)n * (1.0f / DR_SR);
            }
        }
#if OM_PROF
        dr_prof.cur[16] = (uint32_t)(u > 0 ? u : 0);
        dr_prof.cur[17] = (uint32_t)st;
#endif
#if PV_BUDGET
#if OM_PROF
        if (!(dr_prof.flags & 2u))
#endif
        {
            const int B = PV_BUDGET - (pvd_ran ? PV_BUDGET_SET : 0);
            while (u > B) {                     /* the quietest held old note ends */
                pv_t *w = 0;
                for (i = 0; i < DR_PAD_N; i++)
                    if (pv.v[i].ga > 0.0f && (!w || pv.v[i].ga < w->ga))
                        w = &pv.v[i];
                if (!w)
                    break;
                w->ga = 0.0f;
                u -= 22;
            }
            while (u > B) {                     /* the quietest rough start goes plain, this block */
                pv_t *w = 0;
                for (i = 0; i < DR_PAD_N; i++) {
                    pv_t *v = &pv.v[i];
                    if ((v->lvl > 0.0f || v->amp > 0.0f) && !(v->cut & 32u) &&
                        ((v->cut & 128u) || (v->ta >= 0.0f && v->ta < 0.05f)) && (!w || v->amp < w->amp))
                        w = v;
                }
                if (!w)
                    break;
                w->cut |= 32u;
                u -= 27;
            }
            while (u > B) {                     /* the quietest player letting go stops (its last few ms) */
                pv_t *w = 0;
                for (i = 0; i < DR_PAD_N; i++) {
                    pv_t *v = &pv.v[i];
                    if (v->lvl <= 0.0f && v->amp > 0.0f && (!w || v->amp < w->amp))
                        w = v;
                }
                if (!w)
                    break;
                u -= 53 + ((w->cut & 128u) || (w->ta >= 0.0f && w->ta < 0.05f) ? (w->cut & 32u ? 0 : 27) : 0) +
                     (w->xm1 > 0.0f ? 26 : 0) + (w->ga > 0.0f ? 22 : 0);
                w->amp = 0.0f;
                w->ga = 0.0f;
            }
        }
#endif
#if OM_PROF
        dr_prof.cur[19] = (uint32_t)(u > 0 ? u : 0);
#endif
        pvd_ran = 0;
    }
#endif
    for (j0 = 0; j0 < n; j0 += cr) {
        const uint32_t je = j0 + cr < n ? j0 + cr : n;
        const float dt = (float)(je - j0) * (1.0f / DR_SR), inv = 1.0f / (float)(je - j0);
        float fc, gf, a1, a2, a3;
        int nbg[PVS_N] = {0};                   /* (Bowed) each section's players sounding */
        float nsum[PVS_N] = {0};                /* ... and their notes, summed (pvx_reg) */
        live = nb = 0;
        F += dF;
        for (g = 0; g < PVS_N; g++) {           /* 0: the voices straight into the pad; 1.. each Bowed section */
            float *ol = g ? pvs_t[0] : padl + j0, *orr = g ? pvs_t[1] : padr + j0;   /* (from the step's start) */
            float za = 0.0f, zk = 0.0f, zt = 0.0f, sl = 0.0f, sr = 0.0f;   /* (Bowed) the section's air, rosin,
                                                 * steady rosin; its steady noise's sides, */
            float ns_g = 1.0f;                  /* ... its noise's scaling for one source */
            int pn = 0;                         /* ... its players so far */
            if (g) {
                /* the noise, as the bow's force has it (one source, as its players' own would sum; the sections'
                 * the same, each in its own players' slips):
                 * the rosin's in the slip, more as the bow lightens, half of it steady under 0.4 (a light bow's
                 * hiss); a light bow's air (0.9 .. 5 kHz), -16 dB under the tone at the lightest, gone by 0.4, half
                 * steady; past 0.8 a bite, a short scratch a period */
                const float q0 = fm_clampf(((g == PVS_VIOLIN || g == PVS_VIOLA ? 0.6f : 0.4f) - F) * 2.5f, 0.0f, 1.0f), st = 0.5f * q0;   /* (the violins airier, to mf) */
                const int lo = bwt.lonz >= 0.0f && (g == PVS_CELLO || g == PVS_BASS);
                const float ro = lo ? 0.0045f * bwt.lonz : 0.0045f * (0.3f + 3.2f * fm_maxf(0.4f - F, 0.0f) + 0.9f * (1.0f - F));
                const float ns = fm_rsqrtf((float)(nbg[g] + (nbg[g] == 0)));
                ns_g = ns;
                float *sn = &pv.sn, *sa = pv.sa;
                if (!nb)
                    break;
                zk = ns * (ro * (1.0f - st) + bwt.bite * fm_clampf((F - 0.8f) * 5.0f, 0.0f, 1.0f));
                za = ns * q0 * (0.45f * 0.1584893f * 0.5f * 1.9906f) * (lo ? bwt.loair : 1.0f);
                zt = ns * ro * st;
                if (g == 1)                     /* (the first section: the step's noise, the rosin's and the air's) */
                    for (j = j0; j < je + (je - j0); j++) {
                        pv.nrnd ^= pv.nrnd << 13;
                        pv.nrnd ^= pv.nrnd >> 17;
                        pv.nrnd ^= pv.nrnd << 5;
                        const float w = (float)(int32_t)pv.nrnd * (1.7320508f / 2147483648.0f);
                        *sn += kn * (w - *sn);
                        sa[0] += 0.5096f * (w - sa[0]);     /* 1 - e^(-2 pi 5000 / 44100) */
                        sa[1] += 0.1199f * (sa[0] - sa[1]); /* ... 900 */
                        pvs_n[0][j - j0] = *sn;
                        pvs_n[1][j - j0] = sa[0] - sa[1];
                    }
                sa[0] = fm_flush(sa[0]);
                sa[1] = fm_flush(sa[1]);
                for (j = j0; j < je; j++)
                    pvs_t[0][j - j0] = pvs_t[1][j - j0] = 0.0f;
            }
            for (i = 0; i < DR_PAD_N; i++) {
                pv_t *v = &pv.v[i];
                float a = v->amp, da, inc, ph, gl, gr, cm = 0.0f;
                if (v->lvl <= 0.0f && a <= 0.0f)
                    continue;
                if (v->bg != g) {
                    if (!g) {
                        nb++;
                        nbg[v->bg]++;
                        nsum[v->bg] += v->note;
                    }
                    continue;
                }
                live++;
                {
                    /* the bow's own attack: 0.07 s at fff .. 0.45 at pp (slower up high when quiet), within Snap's,
                     * (bwt.ownatt) or its own from mf up */
                    const float ra = v->wave == PV_BOWED
                                   ? 1.0f / ((bwt.att0 + 0.38f * (1.0f - pv.Ft)) *
                                             (1.0f + 0.8f * (1.0f - pv.Ft) * fm_clampf((v->note - 67.0f) * (1.0f / 12.0f), 0.0f, 1.0f)))
                                   : 0.0f;
                    v->amp = v->lvl > a ? (v->wave == PV_BOWED
                                           ? fm_minf(a + v->lvl * dt * (bwt.ownatt && pv.Ft > 0.5f ? fm_maxf(pv.att, ra) : fm_minf(pv.att, ra)), v->lvl)
                                           : a + (v->lvl - a) * fm_minf(dt * pv.att, 1.0f))
                           : v->cut & 2u ? fm_maxf(a - a * fm_minf(dt * 50.0f, 1.0f) - dt * 4.0f, 0.0f)   /* (let go: ~50 ms) */
                                         : fm_maxf(a - (a - v->lvl) * fm_minf(dt * (v->wave == PV_BOWED && v->lvl <= 0.0f ? pv.relb : pv.rel), 1.0f) - 1e-5f, v->lvl);
                }
                da = (v->amp - a) * inv;
                /* (Bowed, mid-stroke or its bow lifted: its last steering kept a few steps, pv_run's quiet) */
                qt = v->sk && v->gc >= 1.0f && v->ns <= 0.0f && v->xm1 <= 0.0f && (Fs || v->lvl <= 0.0f) && v->fo == 0.0f;
                if (qt)
                    inc = v->cinc;
                else {
                    const float m = (float)(1 + v->sq), dm = dt * m;   /* (the time since its last steering) */
                    v->sq = 0;
                    if (v->ns > 0.0f) {
                        const float st = v->ns * dt, d = v->nt - v->note;
                        v->note = d > st ? v->note + st : d < -st ? v->note - st : v->nt;
                        v->ns = v->note == v->nt ? 0.0f : v->ns;
                    }
                    if (mod) {
                        float c = v->sc;
                        /* (life, Bowed) the section drawing together: its players come into tune over ~1.5 s of a
                         * note, then drift apart again, wider and with more vibrato the longer it's held (a
                         * change coming); an accent dead on */
                        float kl = 1.0f, kv = 1.0f;
                        if (v->wave == PV_BOWED) {
                            const float tn = (v->tn += dm) - 0.4f * pv_each(i, 0.61f);
                            kl = tn < 1.6f ? v->k0 + (bwt.klmin - v->k0) * fm_clampf(tn * (1.0f / 1.6f), 0.0f, 1.0f)
                                           : fm_minf(bwt.klmin + 0.15f * (tn - 1.6f), fm_maxf(1.0f - 0.35f * pv.F, bwt.klmin));
                            v->kl = kl;
                            kv = 0.75f + 0.25f * kl;
                            if (v->ac > 0.0f) {
                                kl *= 1.0f - v->ac;
                                v->ac = fm_maxf(v->ac - dm * (1.0f / 2.5f), 0.0f);
                            }
                            c -= bwt.odx * v->od * (1.0f - bwt.vd[v->ins & 3] * kl);
                            if (bwt.jim) {
                                v->ji += (v->jt - v->ji) * fm_minf(dm * (1.0f / bwt.jitau), 1.0f);
                                c += v->ji;
                            }
                        }
                        if (wn > 0.0f) {                /* (over m steps: the same wander, its noise as their mean) */
                            const float wm = wa * m;
                            float x;
                            pv.rnd ^= pv.rnd << 13;
                            pv.rnd ^= pv.rnd >> 17;
                            pv.rnd ^= pv.rnd << 5;
                            x = (float)(int32_t)pv.rnd * (1.0f / 2147483648.0f);
                            x = m > 1.0f ? x * fm_rsqrtf(m) : x;
                            v->dv += wm * (x - v->dv);
                            v->dr += wm * (v->dv - v->dr);
                            c += bwt.drx * bwt.vb[v->ins & 3][3] * wn * v->dr * fm_maxf(kl, bwt.drmin);
                        }
                        if (pv.vib > 0.0f) {
                            float wr = 1.0f, wd = 1.0f, vw = v->wave == PV_BOWED ? bwt.vb[v->ins & 3][4] : 0.0f;
                            if (vw > 0.0f) {   /* a hand's vibrato never
                                                                            * quite even: its rate and width
                                                                            * wander, each player's own (no state) */
                                const float e1 = pv_each(i, 0.37f), e2 = pv_each(i, 0.83f);
                                wr = 1.0f + (v->wave == PV_BOWED ? bwt.vrw : 1.0f) * vw * fm_sin_turns(pv_tt * (0.5f + 0.6f * e1) + e2);
                                wd = 1.0f + 1.6f * vw * fm_sin_turns(pv_tt * (0.3f + 0.5f * e2) + e1);
                            }
                            if (v->wave == PV_BOWED) {
                                wd *= fm_clampf(1.0f + bwt.mv * bwt.mvi[v->ins & 3][2] * v->gx, 0.5f, 1.8f);   /* (movement:
                                                     * wider as it swells) */
                                wr *= bwt.vb[v->ins & 3][1] * (1.0f + bwt.vrd * fm_maxf(wd - 1.0f, 0.0f));   /* (wider:
                                                     * a little quicker) */
                                wd *= bwt.vb[v->ins & 3][0] * pv_vib_by(pv_int >= 0.0f ? pv_int : pv.F, bwt.vb[v->ins & 3][2]);
                            }
                            v->vph += (v->wave == PV_BOWED ? fm_clampf(pv.vhz * bwt.vhzx * wr * (1.0f + bwt.vs * (pv_each(i, 0.1f) - 0.5f)),
                                                                     bwt.vhlo, bwt.vhhi)   /* (a hand's own limits) */
                                                          : pv.vhz * bwt.vhzx * wr * (1.0f + bwt.vs * (pv_each(i, 0.1f) - 0.5f))) * dm;
                            v->vph -= v->vph >= 1.0f ? 1.0f : 0.0f;
                            v->vo = fm_minf(v->vo + dm * (v->wave == PV_BOWED ? 1.0f / bwt.vramp : 1.0f / 0.8f), 1.0f);
                            float vs = fm_sin_turns(v->vph);
                            if (v->wave == PV_BOWED && bwt.vtop > 0.0f && wd > 1.0f) {   /* (deeper: reaching further above the note than
                                                                    * below it, its middle where it was) */
                                const float h = fm_minf(bwt.vtop * (wd - 1.0f), 0.45f);   /* (under 0.5: one way up, one down) */
                                vs += h * (vs * vs - 0.5f);
                            }
                            c += kv * wd * (bwt.vibx * pv.vib) * (1.0f + bwt.vibh * fm_clampf((v->note - 67.0f) * (1.0f / 12.0f), 0.0f, 1.0f)) * (0.6f + 0.6f * pv_each(i, 0.5f)) * fm_maxf(v->vo, 0.0f) * vs *
                                 (v->wave == PV_BOWED && (int)(v->nt + 0.5f) == PV_OPEN[v->ins & 3][0] ? bwt.vop : 1.0f);   /* (the lowest open string:
                                                 * hardly any) */
                        }
                        v->sc -= v->sc * fm_minf(dm * (v->wave == PV_BOWED ? 1.0f / bwt.intt : 1.0f / 0.05f), 1.0f);
                        cm = c;
                        inc = note_inc(v->note + c * 0.01f);
                    } else
                        inc = note_inc(v->note);
                }
                ph = v->ph;
                gl = v->gl * (PV_GAIN * mx[MX_PAD] * pv.xg);
                gr = v->gr * (PV_GAIN * mx[MX_PAD] * pv.xg);
                if (v->wave == PV_FBFM) {           /* a sine moved by its last two outputs (the DX's way, against
                                                     * squeal): near a sine quiet, saw-like full, as a bow presses; less
                                                     * high up, where it would alias */
                    const float b = (0.5f + 0.9f * fm_minf(v->amp / fm_maxf(v->pk, 0.01f), 1.0f)) *
                                    fm_clampf((0.08f - inc) * 25.0f, 0.3f, 1.0f) * (0.5f / FM_TWO_PI) * pv.xb;
                    float f0 = v->fb0, f1 = v->fb1;
                    for (j = j0; j < je; j++) {
                        const float x = fm_sin_turns(ph + b * (f0 + f1));
                        f1 = f0;
                        f0 = x;
                        a += da;
                        ph = advance(ph, inc);
                        ol[j - j0] += a * gl * x;
                        orr[j - j0] += a * gr * x;
                    }
                    v->fb0 = f0;
                    v->fb1 = f1;
                } else if (v->wave == PV_BOWED) {   /* the force on the bridge (Helmholtz motion): a sawtooth averaged
                     * over the slip, beta of a period (the bow's distance from the bridge as a share of the string:
                     * 1/10, nearer the fingerboard as it lightens), a parabola there; its corner rounded by a light bow
                     * (two one-poles, 3 harmonics) and kept by a heavy one (~70); the section's noise in its slip (a
                     * window there), less up high. As the bow comes down (ta): pressed first, gripping (a little
                     * louder, flat), lightening as it gathers speed; a few periods of irregular slipping (an extra slip
                     * a period: the octave in, beta wider, more noise) before the motion settles: a breath when quiet,
                     * a bite when loud */
                    const float f0 = inc * DR_SR, r0 = fm_rsqrtf(f0 * (1.0f / 220.0f)), lr = fm_minf(r0, 1.0f);
                    float r, w, f, fl, b, ib, k, kc, kr, ka, ru = 0.0f, gw = 0.0f, c = 0.0f, hit = 0.0f, dip, ring, c1 = v->fb0, c2 = v->fb1;
                    if (qt) {                       /* (its steering kept: the time still counted) */
                        v->sk--;
                        v->sq++;
                        v->tb -= dt;
                        if (v->ta < 1.6f) {
                            v->hv = v->ta >= 0.6f ? 0.0f : v->hv;
                            v->ta += dt;
                        }
                        b = v->cb;
                        ib = 1.0f / b;
                        k = (b - 1.0f) * ib;
                        kc = v->ckc;
                        gl *= v->clv;
                        gr *= v->clv;
                    } else {
                        pv.rnd ^= pv.rnd << 13;
                        pv.rnd ^= pv.rnd >> 17;
                        pv.rnd ^= pv.rnd << 5;
                        r = (float)(int32_t)pv.rnd * (1.0f / 2147483648.0f);
                        v->fa += ba * (r - v->fa);
                        v->fb += ba * (v->fa - v->fb);
                        w = bn * v->fb;                 /* leaning in: harder and nearer the bridge */
                        fl = f = fm_clampf(F + 0.06f * w + v->fo, 0.02f, 1.0f);
                        if (v->fo < 0.0f)        /* (the unison back in: its force up to the section's) */
                            v->fo = v->fo > -0.002f ? 0.0f : v->fo - v->fo * fm_minf(dt * (3.0f / bwt.usw), 1.0f);
                        if (bwt.mv > 0.0f) {            /* (movement) the bow's travel: heavier at the frog (the arm's
                                                         * weight over it), lighter at the tip, the player making up for
                                                         * most of it; a swell to the stroke's middle; the section
                                                         * breathing together, slowly; the vibrato following (pv_run) */
                            const float *mi = bwt.mvi[v->ins & 3];
                            const float e = fm_clampf(1.0f - v->tb / fm_maxf(v->tl, 0.001f), 0.0f, 1.0f);
                            const float sw = (fm_sinf(FM_PI * e) - 0.64f) * fm_minf(v->tl * (1.0f / 2.5f), 1.0f);
                            const float e1 = pv_each(i, 0.29f), sr = bwt.mvhz * (0.8f + 0.15f * (float)(v->ins & 3));
                            const float br = 0.7f * fm_sin_turns(pv_tt * sr + 0.23f * (float)(v->ins & 3)) +
                                             0.3f * fm_sin_turns(pv_tt * sr * (1.3f + 0.4f * e1) + e1);
                            v->gx = fm_clampf(0.8f * sw + 0.6f * br, -1.0f, 1.0f);
                            const float d = bwt.mv * (mi[0] * (1.0f - 2.0f * pv_bow_at(v)) + mi[1] * sw + mi[3] * br);
                            f = fm_clampf(f * (1.0f + d), 0.02f, 1.0f);   /* (the tone all of it, the level a share) */
                            fl = fm_clampf(fl * (1.0f + bwt.mvl * d), 0.02f, 1.0f);
                        }
                        float vfd = 1.0f;               /* (the hand's vibrato in the tone: the instrument rocking
                                                         * under the bow, a little heavier and lighter with it, the
                                                         * level a little; the fingertip rolling, its damping twice
                                                         * a cycle; the tone's corner only, not the slip's width,
                                                         * so the noise doesn't pulse with it) */
                        if (bwt.vbf > 0.0f || bwt.vbl > 0.0f || bwt.vbd > 0.0f) {
                            const float on = fm_clampf(v->vo, 0.0f, 1.0f) * (1.0f - v->ac), e3 = pv_each(i, 0.47f);
                            const float s1 = fm_sin_turns(v->vph + 0.15f * e3), s2 = fm_sin_turns(2.0f * v->vph + 0.25f + 0.2f * e3);
                            fl = fm_clampf(fl * (1.0f + on * bwt.vbl * s1), 0.02f, 1.0f);
                            vfd = (1.0f + on * bwt.vbd * s2) * (1.0f + on * bwt.vbf * s1 * 1.5f);   /* (the corner as f^1.5) */
                        }
                        float hd = 0.0f;
                        if (v->gc < 1.0f) {             /* a new note, taken at the turn (pad_voice_set) */
                            if (v->gc < 0.0f) {
                                v->gc += dt;
                                if (v->gc >= 0.0f) {
                                    if (PV_QUICK && v->ga > 0.0f)
                                        v->gH = fm_minf(v->gH, v->gt);
                                    else if (bwt.gh > 0.0f && fm_fabsf(v->nt - v->note) > 0.5f && v->note > bwt.ghlo) {
                                        v->ga = bwt.gh * v->amp * v->clv * fm_minf((v->note - bwt.ghlo) * (1.0f / 7.0f), 1.0f);
                                        v->gt = 0.0f;
                                        v->gi = inc;
                                        v->gp = v->ph;  /* (from where the string is: no step as it starts) */
                                        v->gz1 = v->gz2 = 2.0f * v->ph - 1.0f;
                                        v->gH = bwt.ghh * (1.3f - F) * pvo_rand();
                                        v->gT = bwt.gnt * (1.3f - F) * (0.5f + pvo_rand());
                                    }
                                    v->gn0 = v->xs ? v->nt - v->gs : v->note;
                                    v->note = v->xs ? v->gn0 : v->note;
                                    v->xs = 0;
                                    v->gc = v->gv > 1e5f ? 2.0f : 0.0f;
                                    v->note = v->gv > 1e5f ? v->nt : v->note;
                                    v->sc += v->gv > 1e5f ? pv_inton() : 0.0f;
                                    v->tb = v->cut & 4u ? 0.0f : v->tb;   /* (marcato: a new stroke with it) */
                                }
                            } else {                    /* gliding, quick at first: the bow lightened 15 % through it;
                                                         * a shift's slide hidden: lighter still, quieter */
                                const float x = fm_minf(v->gc, 1.0f), e = 1.0f - x;
                                const float to = v->gs != 0.0f ? v->gn0 + v->gs : v->nt;
                                const float w2 = fm_minf(v->gc * (20.0f / v->gv), 1.0f) * fm_minf(e * 5.0f, 1.0f);
                                const float dn = bwt.shdn * fm_clampf((v->gn0 - to - 2.0f) * 0.2f, 0.0f, 1.0f);   /* (a slide down: the bow
                                                 * let go just before the finger moves, held light, leaning in a
                                                 * little as it nears, then back as the finger lands) */
                                const float ep = dn > 0.0f ? 1.0f - fm_clampf((x - 0.12f) * (1.0f / 0.88f), 0.0f, 1.0f) : e;
                                v->note = v->gn0 + (to - v->gn0) * (1.0f - ep * ep * fm_sqrtf(ep));
                                const float sw = fm_sinf(FM_PI * x), dw = fm_minf(x * 10.0f, 1.0f) *
                                    (1.0f - 0.3f * fm_clampf((x - 0.6f) * 2.5f, 0.0f, 1.0f)) * fm_minf(e * 6.0f, 1.0f);
                                const float wv = dn > 0.0f ? dw : sw;
                                f = fl = fl * (1.0f - (v->gs != 0.0f ? 0.3f : 0.15f) * w2 - 0.4f * dn * wv);
                                hd = fm_minf((v->gs != 0.0f ? bwt.shw + 0.3f * dn : bwt.chd), 0.95f) * (1.0f - 0.5f * F) * wv;
                                gw = wv;                /* (the bow light on the moving string: its slipping
                                                 * unsteady, the fundamental thinner, more noise; gru) */
                                v->gc = v->gc >= 1.0f ? 2.0f : v->gc + dt * v->gv;
                                if (v->gc >= 1.0f) {
                                    v->note = v->nt;    /* (the new finger down) */
                                    v->sc += pv_inton();
                                }
                            }
                            inc = note_inc(v->note + cm * 0.01f);
                        }
                        v->tb -= dt;
                        if (v->tb <= 0.0f && v->ta >= 0.0f && v->lvl > 0.0f) {   /* the bow turns (not lifted): a new
                                                     * stroke the other way, the
                                                     * Helmholtz motion mirrored (pv_run's crossfade) */
                            pv.rnd ^= pv.rnd << 13;
                            pv.rnd ^= pv.rnd >> 17;
                            pv.rnd ^= pv.rnd << 5;
                            r = (float)(pv.rnd >> 8) * (1.0f / 16777216.0f);
                            v->bp = pv_bow_at(v);
                            v->up ^= 1u;
                            v->ta = 0.0f;
                            v->hv = v->cut & 4u ? 0.6f * (0.4f + 0.6f * fl) : 0.0f;   /* (marcato: a heavy one, the
                                                     * string's motion begun anew, not mirrored) */
                            v->sha = !v->up && f > 0.82f && r < 0.4f ? 6.0f + 20.0f * r : 0.0f;
                            v->xm1 = v->cut & 4u || v->xm1 > 0.0f ? v->xm1 : 1e-3f;
                            v->cut = (uint8_t)((v->cut & ~(4u | 8u)) | (v->cut & 8u ? 16u : 0u));   /* (
                                                     * a change's turn: on to its way out) */
                            v->tb = bow_len(fl) * (0.85f + 0.3f * r) * (1.0f + bwt.mv * (bwt.mvi[v->ins & 3][4] - 1.0f));
                            v->tl = v->tb;
                        }
                        {                               /* into the turn and out of it: the bow slower and lighter;
                                                         * a change's turn lighter still, and slower when
                                                         * quiet: from the key into the turn, out of it as a bloom */
                            const int ch = (v->cut & 24u) != 0;
                            const float sg = ch ? 0.05f + 0.1f * (1.0f - F) : 0.09f, u1 = v->ta / sg;
                            float wt;
                            if (v->cut & 8u) {
                                const float x = fm_clampf(1.0f - v->tb / fm_maxf(v->tw, 0.001f), 0.0f, 1.0f);
                                wt = x * x * (3.0f - 2.0f * x);
                            } else {
                                const float u0 = v->tb * (1.0f / 0.09f);
                                wt = v->tb < 0.3f ? fm_expf(-0.5f * u0 * u0) : 0.0f;
                            }
                            wt += v->hv <= 0.0f && v->ta >= 0.0f && v->ta < 4.0f * sg ? fm_expf(-0.5f * u1 * u1) : 0.0f;
                            if ((v->cut & 16u) && v->ta >= 4.0f * sg)
                                v->cut &= (uint8_t)~16u;
                            f *= 1.0f - (ch ? bwt.ctf * (0.35f - 0.1f * F) : 0.2f) * wt;
                            dip = 1.0f - (ch ? bwt.ctd * (0.45f - 0.25f * F) * (1.0f - bwt.ctp * (1.0f - F) * (1.0f - F)) : 0.1f) * wt;
                            dip *= 1.0f - hd;
                            ring = ch ? 1.0f - 0.24f * fm_minf(wt, 1.0f)
                                 : v->tb < 0.012f || (v->hv <= 0.0f && v->ta >= 0.0f && v->ta < 0.03f) ? 0.76f : 1.0f;
                        }
                        if (v->ta < 0.0f) {             /* (not down yet) */
                            v->ta += dt;
                            a = v->amp = 0.0f;
                            da = 0.0f;
                        } else if (v->ta < 0.6f) {      /* a stroke's start: the bow coming down (hv), or a turn: a
                                                         * legato one, the string keeping most of its motion (a period
                                                         * or two of irregular slipping, a small catch in pitch) */
                            const float t = v->ta, e = pv_each(i, 0.9f), tau = 0.06f + 0.12f * (1.0f - f);
                            const float np = v->hv <= 0.0f ? 1.0f + 1.5f * e
                                           : f < 0.4f ? 4.0f + 6.0f * (1.0f - f) : f < 0.75f ? 2.0f + 3.0f * e : 5.0f + 7.0f * e;
                            const float x = t * (v->hv > 0.0f ? f0 : fm_maxf(f0, bwt.rulo)) / np;
                            ru = x < 7.0f ? (v->hv > 0.0f ? 1.0f : bwt.rux * bwt.rui[v->ins & 3]) * fm_expf(-x) *
                                            fm_minf(t * (v->hv > 0.0f ? 1.0f / 0.006f : 1.0f / 0.016f), 1.0f) : 0.0f;
                            if (v->hv > 0.0f) {
                                if (bwt.hit > 0.0f)  /* the stroke's hit: louder for its first moments, loud */
                                    hit = bwt.hit * pv.F * pv.F * (v->hv * (1.0f / 0.6f)) * fm_minf(t * (1.0f / 0.02f), 1.0f) *
                                          fm_expf(-t * (1.0f / bwt.hitt));
                                f += v->hv * 0.7f * (1.0f - f) * fm_expf(-t / tau);
                                c -= v->hv * 8.0f * fm_expf(-t * (1.0f / 0.08f));
                            } else if (t < 0.15f) {
                                const float u = (t - 0.04f) * (1.0f / 0.035f);
                                c -= 4.0f * fm_expf(-0.5f * u * u);
                            }
                            if (v->sha > 0.0f) {        /* fff: pressed sharp for a moment (the string's tension) */
                                const float t0 = 0.1f + 0.3f * pv_each(i, 0.21f), h = 0.2f + 0.4f * pv_each(i, 0.43f);
                                c += v->sha * fm_minf(fm_clampf((t - t0) * (1.0f / 0.12f), 0.0f, 1.0f),
                                                       fm_clampf(1.0f - (t - t0 - 0.12f - h) * (1.0f / 0.3f), 0.0f, 1.0f));
                            }
                            if (v->hv > 0.0f && t < 0.2f) {   /* the grip: a moment's level as it bites, before the envelope
                                                         * (at the step's two ends, so the next goes on from it) */
                                const float t1 = t + dt, gk = v->hv * bwt.grip * v->lvl * pv.F * pv.F, e0 = fm_expf(-t * (1.0f / 0.035f));
                                const float g0 = gk * fm_minf(t * (1.0f / 0.004f), 1.0f) * e0;
                                const float g1 = gk * fm_minf(t1 * (1.0f / 0.004f), 1.0f) * e0 * (1.0f - dt * (1.0f / 0.035f));
                                a = fm_maxf(a, g0);
                                da = (fm_maxf(v->amp, g1) - a) * inv;
                            }
                            v->ta += dt;
                        } else if (v->ta < 1.6f) {
                            if (v->sha > 0.0f) {        /* (the sharp stroke's end) */
                                const float t = v->ta, t0 = 0.1f + 0.3f * pv_each(i, 0.21f), h = 0.2f + 0.4f * pv_each(i, 0.43f);
                                c += v->sha * fm_clampf(1.0f - (t - t0 - 0.12f - h) * (1.0f / 0.3f), 0.0f, 1.0f);
                            }
                            v->hv = 0.0f;               /* (the come-down over: what follows is a turn) */
                            v->ta += dt;
                        }
                        c -= 3.0f * fm_clampf((f - 0.85f) * (1.0f / 0.15f), 0.0f, 1.0f);   /* pressed hard: a little flat */
                        {                               /* (c cents more: 2^(c / 1200), |c| < 40, within 0.01 c) */
                            const float x = c * 5.7762265e-4f;
                            inc *= 1.0f + x * (1.0f + 0.5f * x);
                        }
                        f = fm_minf(f + 0.2f * v->ac, 1.0f);   /* (life: the accent pressed a little harder) */
                        {                               /* its bow's place, its own quick wander: two sines
                                                         * at its own rates (2-5 Hz), so no state */
                            const float e1 = pv_each(i, 0.13f), e2 = pv_each(i, 0.71f);
                            const float bw = 0.6f * fm_sin_turns(pv_tt * (2.0f + 3.0f * e1) + e2) +
                                             0.4f * fm_sin_turns(pv_tt * (2.7f + 2.3f * e2) + e1);
                            b = fm_clampf(0.1f * (1.0f + 0.9f * (0.5f - f)) * (1.0f - 0.15f * w) * (1.0f + 0.6f * ru) *
                                          (1.0f + bwt.bwand * bw) * bwt.bx *
                                          (1.0f + bwt.bxf * 4.0f * fm_maxf(f - 0.5f, 0.0f) * fm_maxf(f - 0.5f, 0.0f)), fm_maxf(0.015f, 2.5f * inc), 0.3f);   /* (a slip
                                                         * of 2.5 samples at the least: against aliasing up high) */
                        }
                        ib = 1.0f / b;
                        k = (b - 1.0f) * ib;
                        {                               /* the corner: f0 x (3 + (37 + 30 f^3) f^1.5) */
                            const float sf = f * fm_rsqrtf(f);
                            kc = 1.0f - fm_expf(-FM_TWO_PI * fm_minf(vfd * ring * inc * (bwt.hc0 + (37.0f + bwt.hc3 * f * f * f) * f * sf), bwt.kc_max));
                        }
                        {                               /* the level follows the bow as played, not its bite: 0.18 +
                                                         * 0.82 f^1.25 */
                            const float s1 = fl * fm_rsqrtf(fl), s2 = s1 * fm_rsqrtf(s1);
                            v->clv = dip * (bwt.lv0 + (1.0f - bwt.lv0) * fl * s2) * (1.0f + 0.4f * v->ac + hit) *
                                     (1.0f - 0.16f * fm_clampf((v->note - 67.0f) * (1.0f / 12.0f), 0.0f, 1.0f));   /* (the high a hair quieter) */
#ifdef PV_TRACE
                            if (v->ta < 0.7f && v->ta > -0.01f) printf("TR t %.3f sha %.1f hv %.2f ru %.2f TR %d ta %.4f amp %.3f a %.3f lvl %.3f clv %.3f dip %.3f fl %.3f hit %.3f F %.3f\n", pv_tt, v->sha, v->hv, ru, i, v->ta, v->amp, a, v->lvl, v->clv, dip, fl, hit, pv.F);
#endif
                            gl *= v->clv;
                            gr *= v->clv;
                        }
                        v->cinc = inc;
                        v->cb = b;
                        v->ckc = kc;
                        /* steady from here a few steps (or lifted: its string only fading): past its start or turn
                         * (and its irregular slipping, sharp stroke), its next turn not near, no new note, the bow's force
                         * still */
                        v->sk = (uint8_t)(v->xm1 > 0.0f || v->gc < 1.0f || v->ns > 0.0f || v->ta < 0.0f ? 0
                                          : v->lvl <= 0.0f ? 15
                                          : v->ta < 0.3f || ru > 0.001f || (v->cut & 24u) || (v->hv > 0.0f && v->ta < 0.6f) ||
                                            (v->sha > 0.0f && v->ta < 1.6f) || !Fs || v->tb < 0.3f + 4.0f * dt ? 0 : 3);
                    }
                    /* (the noise in the slip, the section's after its players (pv_run): each player's share with
                     * the slip of one of its first two, theirs in turn; the rosin more while the slipping is
                     * irregular, both less up high) */
                    if (a <= 0.0f && v->amp <= 0.0f)   /* (not down yet: nothing to hear) */
                        continue;
                    if (v->ga > 0.0f) {             /* the note left: held a moment, then fading (tau
                                                     * bwt.ght); the new one rising from bwt.gn0 */
#if !PV_GHCUT
                        const float t = v->gt, e = t < v->gH ? 1.0f : fm_expf(-(t - v->gH) * (1.0f / bwt.ght));
#else                                               /* (BOWED_FULL 0: down to nothing at three taus, -26 dB) */
                        const float t = v->gt, e = t < v->gH ? 1.0f : fm_maxf(1.0526316f * fm_expf(-(t - v->gH) * (1.0f / bwt.ght)) - 0.0526316f, 0.0f);
#endif
                        const float x = fm_minf(t / fm_maxf(v->gT, 0.001f), 1.0f), nf = bwt.gn0 + (1.0f - bwt.gn0) * x * x * (3.0f - 2.0f * x);
                        const float g0 = v->ga * e * (PV_GAIN * mx[MX_PAD]), hl = g0 * v->gl, hr = g0 * v->gr,
                                    gk = v->ckc * bwt.ghb * (bwt.ghd + (1.0f - bwt.ghd) * e);   /* (darker as it fades) */
                        float p = v->gp, z1 = v->gz1, z2 = v->gz2;
                        for (j = j0; j < je; j++) {
                            z1 += gk * ((2.0f * p - 1.0f) - z1);
#if !PV_GHCUT
                            z2 += gk * (z1 - z2);
#else
                            z2 = z1;                 /* (BOWED_FULL 0: one one-pole) */
#endif
                            p = advance(p, v->gi);
                            ol[j - j0] += hl * z2;
                            orr[j - j0] += hr * z2;
                        }
                        v->gp = p, v->gz1 = z1, v->gz2 = z2;
                        gl *= nf;
                        gr *= nf;
                        v->gt += dt;
                        v->ga = t > v->gH + (PV_GHCUT ? 3.0f : 5.0f) * bwt.ght ? 0.0f : v->ga;
                    }
                    if (bwt.jit > 0.0f) {            /* the slip's own unevenness: each control step a
                                                     * little off in pitch (cents, either way), as a real string's
                                                     * period never quite repeats */
                        pv.rnd ^= pv.rnd << 13;
                        pv.rnd ^= pv.rnd >> 17;
                        pv.rnd ^= pv.rnd << 5;
                        inc *= 1.0f + (bwt.jit * 5.7762265e-4f) * (1.0f + bwt.jith * fm_clampf((v->note - bwt.jitlo) * (1.0f / (79.0f - bwt.jitlo)), 0.0f, 1.0f)) *
                                      ((float)(int32_t)pv.rnd * (1.0f / 2147483648.0f));
                    }
                    ru = fm_maxf(ru, bwt.gru * bwt.rui[v->ins & 3] * gw);
                    kr = lr * (1.0f + bwt.run * ru);
                    ka = g == PVS_VIOLIN || g == PVS_VIOLA ? 1.0f : fm_minf(1.2247449f * r0, 1.0f);   /* (sqrt(330 / f0)) */
                    if (bwt.ppnz > 0.0f && !(bwt.lonz >= 0.0f && (g == PVS_CELLO || g == PVS_BASS))) {   /* the bow's noise up when quiet */
                        const float q = 1.0f + bwt.ppnz * (1.0f - F) * (1.0f - F);
                        kr *= q;
                        ka *= q;
                    }
                    {
                        const float am = a + 0.5f * da * (float)(je - j0);
                        sl += am * gl * lr;         /* (the steady part) */
                        sr += am * gr * lr;
                    }
                    if (g) {           /* its own noise in its own slips, read from its own
                                                     * place in the two steps' noise (no section scaling: the
                                                     * players' own sum as noise does) */
                        const float am = a + 0.5f * da * (float)(je - j0), in = 1.12f / ns_g;   /* (1.12: the level as the shared noise had it) */
                        const float zr = am * kr * zk * in, zz = am * ka * za * in, iw = ib * (bwt.bx / 1.05f);
                        const uint32_t ln = je - j0;
                        uint32_t o = ((uint32_t)i * 23u + (uint32_t)pn * 5u) % ln;
                        float p = ph;
                        const float i2 = 2.0f * inc;   /* (at half the rate, each value twice: the noise is under 6 kHz) */
                        for (j = j0; j + 1 < je; j += 2, o += 2) {
                            float d = p - 0.5f * b, u, q;
                            d = d >= 0.5f ? d - 1.0f : d;
                            u = d * iw;
                            q = fm_maxf(1.0f - u * u, 0.0f);
                            q *= q;
                            q *= q;
                            {
                                const float z = q * (zr * pvs_n[0][o] + zz * pvs_n[1][o]), zl = gl * z, zq = gr * z;
                                pvs_t[0][j - j0] += zl;
                                pvs_t[1][j - j0] += zq;
                                pvs_t[0][j + 1 - j0] += zl;
                                pvs_t[1][j + 1 - j0] += zq;
                            }
                            p = advance(p, i2);
                        }
                    }
                    pn++;
#if PV_BUDGET || OM_PROF
                    v->cut &= (uint8_t)~128u;
#endif
                    if (v->xm1 > 0.0f) {            /* a turn: the motion mirrored, which for this wave is the same
                                                     * a slip's width on (beta of a period): the two crossfaded (two
                                                     * one-poles at 12 Hz), then the phase moved on; any irregular
                                                     * slipping in both */
                        const float m0 = v->xm2, b2 = fm_minf(2.0f * b, 0.5f), k2 = (b2 - 1.0f) / b2;
                        float m = m0, dm;
                        v->xm1 += kx * (1.0f - v->xm1);
                        v->xm2 += kx * (v->xm1 - v->xm2);
                        dm = (v->xm2 - m0) * inv;
                        if (ru > PV_RUMIN && PV_TURNRU) {
                            const float lo = b - 2.0f, lo2 = b2 - 2.0f, i2 = 2.0f * inc, i4 = 4.0f * inc;
                            const float bb = 2.0f * b, b4 = 4.0f * b;   /* (the mirrored motion: ph + b, its u) */
                            const float w2 = 0.5f * ru;
                            float u = b - 2.0f * ph, u2 = b2 - 2.0f * (ph >= 0.5f ? 2.0f * ph - 1.0f : 2.0f * ph);
                            for (j = j0; j < je; j++) {
                                float us = u - bb, uq = u2 - b4;
                                us += us <= lo ? 2.0f : 0.0f;
                                uq += uq <= lo2 ? 2.0f : 0.0f;
                                const float x1 = fm_minf(1.0f + u, k * u), xs = fm_minf(1.0f + us, k * us);
                                const float x2 = fm_minf(1.0f + u2, k2 * u2), xq = fm_minf(1.0f + uq, k2 * uq);
                                const float xa = x1 + m * (xs - x1), xb = x2 + m * (xq - x2);
                                c1 += kc * (xa + w2 * (xb - xa) - c1);
                                c2 += kc * (c1 - c2);
                                a += da;
                                m += dm;
                                u -= i2;
                                u2 -= i4;
                                u += u <= lo ? 2.0f : 0.0f;
                                u2 += u2 <= lo2 ? 2.0f : 0.0f;
                                ol[j - j0] += gl * (a * c2);
                                orr[j - j0] += gr * (a * c2);
                            }
                            ph = fm_clampf(0.5f * (b - u), 0.0f, 0.99999994f);
                        } else {
                            const float lo = b - 2.0f, i2 = 2.0f * inc, bb = 2.0f * b;
                            float u = b - 2.0f * ph;
                            for (j = j0; j < je; j++) {
                                float us = u - bb;
                                us += us <= lo ? 2.0f : 0.0f;
                                const float x1 = fm_minf(1.0f + u, k * u), xs = fm_minf(1.0f + us, k * us);
                                c1 += kc * (x1 + m * (xs - x1) - c1);
                                c2 += kc * (c1 - c2);
                                a += da;
                                m += dm;
                                u -= i2;
                                u += u <= lo ? 2.0f : 0.0f;
                                ol[j - j0] += gl * (a * c2);
                                orr[j - j0] += gr * (a * c2);
                            }
                            ph = fm_clampf(0.5f * (b - u), 0.0f, 0.99999994f);
                        }
                        if (v->xm2 > 0.998f) {      /* (over: the phase on, the crossfade done) */
                            ph += b;
                            ph -= ph >= 1.0f ? 1.0f : 0.0f;
                            v->xm1 = v->xm2 = 0.0f;
                        }
                    } else if (ru > PV_RUMIN && !(PV_BUDGET && (v->cut & 32u))) {   /* irregular slipping: an extra
                                                     * slip a period */
#if PV_BUDGET || OM_PROF
                        v->cut |= 128u;
#endif
                        const float b2 = fm_minf(2.0f * b, 0.5f), k2 = (b2 - 1.0f) / b2;
                        const float lo = b - 2.0f, lo2 = b2 - 2.0f, i2 = 2.0f * inc, i4 = 4.0f * inc;
                        const float w1 = 1.0f - 0.5f * ru, w2 = 0.5f * ru;
                        float u = b - 2.0f * ph, u2 = b2 - 2.0f * (ph >= 0.5f ? 2.0f * ph - 1.0f : 2.0f * ph);
                        for (j = j0; j < je; j++) {
                            const float x1 = fm_minf(1.0f + u, k * u), x2 = fm_minf(1.0f + u2, k2 * u2);
                            c1 += kc * (w1 * x1 + w2 * x2 - c1);
                            c2 += kc * (c1 - c2);
                            a += da;
                            u -= i2;
                            u2 -= i4;
                            u += u <= lo ? 2.0f : 0.0f;
                            u2 += u2 <= lo2 ? 2.0f : 0.0f;
                            ol[j - j0] += gl * (a * c2);
                            orr[j - j0] += gr * (a * c2);
                        }
                        ph = fm_clampf(0.5f * (b - u), 0.0f, 0.99999994f);
                    } else {
                        const pvb_t q = {v, ph, inc, b, k, kc, c1, c2, a, da, gl, gr};
                        pvb_one(&q, ol, orr, je - j0);  /* (steady) */
                        continue;
                    }
                    v->fb0 = fm_flush(c1);
                    v->fb1 = fm_flush(c2);
                } else
                    for (j = j0; j < je; j++) {
                        const float x = osc(v->wave, ph, inc, 0.5f);
                        a += da;
                        ph = advance(ph, inc);
                        ol[j - j0] += a * gl * x;
                        orr[j - j0] += a * gr * x;
                    }
                v->ph = ph;
            }
            if (g) {
                {                               /* the noise in the slips; the steady (under 0.4). Each section
                                                 * reads the step's noise from its own place (a quarter of the step
                                                 * on from the last's), so the sections' noise doesn't add up as one */
                    const float s0 = za > 0.0f ? sl : 0.0f, s1 = za > 0.0f ? sr : 0.0f;
                    const uint32_t ln = je - j0;
                    uint32_t o = (uint32_t)(g - 1) * (ln >> 2);
                    for (j = j0; j < je; j++, o = o + 1u < ln ? o + 1u : 0u) {
                        const float zn = pvs_n[0][o], zs = zt * zn + za * pvs_n[1][o];
                        pvs_t[0][j - j0] += s0 * zs;    /* (the slips' noise: the players' own, pv_run) */
                        pvs_t[1][j - j0] += s1 * zs;
                    }
                }
                if (g == 1) {
                    pvx_reg(nbg, nsum);
                    pvx_mix(F);
                }
#if OM_PROF
                const uint32_t pq_ = PROF_T();
#endif
                pvs_body(g - 1, j0, je);
#if OM_PROF
                dr_prof.cur[9] += PROF_T() - pq_;
#endif
#if !BOWED_FULL
                pvw_any = 1;
#endif
            }
        }
#if !BOWED_FULL
        if (pvw_any) {                          /* (the bodies' width and diffusion: pv_tail) */
            int16_t *q = pvw_q[pvt_p];
            for (j = j0; j < je; j++) {
                q[j] = (int16_t)fm_clampf(pvw_snd[j - j0] * PVW_Q, -32767.0f, 32767.0f);
                pvw_snd[j - j0] = 0.0f;
            }
            t->w |= 1u << (j0 / cr);
            pvw_any = 0;
        }
#endif
        pv_tt = pv_tt + dt >= 600.0f ? pv_tt + dt - 600.0f : pv_tt + dt;   /* (a jump in the wander each 10 min) */
        pv.fc += (pv.fct + pv.fco - pv.fc) * fm_minf(dt * (1.0f / 0.03f), 1.0f);   /* a cutoff glides (30 ms) */
        fc = 440.0f * fm_exp2f((pv.fc - 69.0f) * (1.0f / 12.0f));
        gf = fm_tanf(FM_PI * fm_minf(fc, 0.4f * DR_SR) * (1.0f / DR_SR));
        a1 = 1.0f / (1.0f + gf * (gf + pv.k));
        a2 = gf * a1;
        a3 = gf * a2;
        t->c[j0 / cr][0] = a1;                  /* (the pad's filter: pv_tail) */
        t->c[j0 / cr][1] = a2;
        t->c[j0 / cr][2] = a3;
    }
    t->n = n;
    t->cr = cr;
    t->live = (uint8_t)live;
    t->cht = pv.cht;
    t->bt = pv.bt;
    t->apg = bwt.apg;
    t->on = 1;
    pv.live = live;
    if (!nb && pv.sb)
        pvs_zero();                             /* (the bodies' tails: under the players' release) */
    pv.sb = (uint8_t)(nb > 0);
}

static uint8_t pad_voices = 1;                   /* the voices too (0: the lead alone, as hand() -1 asks) */
static void pvu_set(float shift, int lead, float fo)   /* the unison's players to the lead's note (lead) or the chord's,
                                                  * each as a legato change (or in anew, if it was quiet) */
{
    int j;
    pvl_gen = (uint8_t)(pvl_gen == 255u ? 1u : pvl_gen + 1u);
    pvb_g = 0.0f;
    for (j = 0; j < pvu.n; j++) {
        pv_t *v = &pv.v[pvu.i[j]];
        if (v->wave != PV_BOWED)
            continue;
        pad_voice_set(pvu.i[j], PV_BOWED, lead ? shift + pvu.off[j] : pvu.nt[j], pvu.pan[j], pvu.lv[j], 0.0f, 0.0f, v->bg);
        v->fo = fo;
    }
    pvb_g = -1.0f;
}
static void pvu_run(void)                        /* the pad's unison, at the job's start */
{
    const int on = pvu.mode && padc_on && PAD_KIND[pad_kind].force > 0.0f && pvu.n;
    int j;
    if (on && pvu.g && (!pvu.ag || pvu.note != pvu.an)) {   /* a lead note: with it */
        pvu.ag = 1;
        pvu.out = 0;
        pvu.an = pvu.note;
        pvu_set(pvu.note, 1, 0.0f);
    } else if (pvu.ag && !(on && pvu.g)) {        /* the lead let go: they do too, or with the unison off, back */
        pvu.ag = 0;
        if (on) {
            for (j = 0; j < pvu.n; j++)
                pv.v[pvu.i[j]].lvl = 0.0f;
            pvu.out = 1;
            pvu.tq = 0.0f;
        } else if (padc_on)
            pvu_set(0.0f, 0, 0.0f);
    }
    if (pvu.out && on && pvu.mode == 2 && (pvu.tq += (float)pad_k * (1.0f / DR_SR)) >= bwt.uwt) {
        pvu.out = 0;                             /* back in on the chord's note, from pp */
        pvu_set(0.0f, 0, fm_minf(bwt.upp - pv.Ft, 0.0f));
    } else if (pvu.out && padc_on && !pvu.mode) {   /* (the unison turned off) */
        pvu.out = 0;
        pvu_set(0.0f, 0, 0.0f);
    }
}
/* each part's sends over the drones' (the send - 1: 0 none to add), set before the hand-over: pad, arp, lead in the order
 * they're rendered, delay then reverb; snd_on: any not 0 */
static float snd_k[2][3];
static uint8_t snd_on;
static void snd_sum(const float *l, const float *r, float *d, float *v, float kd, float kr)
{
    uint32_t j;
    for (j = 0; j < pad_k; j++) {
        const float m = 0.5f * (l[j] + r[j]);
        d[j] += m * kd;
        v[j] += m * kr;
    }
}
static void snd_part(int i)                      /* the part i just added to the pad path: the sum so far's mid, at
                                                  * its sends less the next part's (so each adds only its own) */
{
    const float kd = snd_k[0][i] - (i < 2 ? snd_k[0][i + 1] : 0.0f), kr = snd_k[1][i] - (i < 2 ? snd_k[1][i + 1] : 0.0f);
    uint32_t j;
    if (!i)
        for (j = 0; j < pad_k; j++)
            snd_d[j] = snd_r[j] = 0.0f;
    snd_sum(padl, padr, snd_d, snd_r, PAD_AHEAD && !i ? snd_k[0][0] : kd, PAD_AHEAD && !i ? snd_k[1][0] : kr);
}
void dr_pad_run(void)
{
    uint32_t j;
#if OM_PROF
    const uint32_t pj_ = PROF_T();
#endif
    for (j = 0; j < pad_k; j++)
        padl[j] = padr[j] = 0.0f;
    pvd_flush();                                 /* (PV_DEFER: a change's setup, here on the pad's core) */
    if (pvu.ag || pvu.out || (pvu.mode && pvu.g))
        pvu_run();
    if (pad_voices)
        pv_run(pad_k);
    if (pvt[pvt_p].on && !pvt_defer) {          /* its last stage (Bowed's: the first core's, the next block) */
#if OM_PROF
        const uint32_t pw_ = PROF_T();
#endif
        pv_tail(pvt_p, padl, padr);
#if OM_PROF
        dr_prof.cur[10] += PROF_T() - pw_;
#endif
    }
#if OM_PROF
    const uint32_t ps_ = PROF_T();
#endif
    if (snd_on && !pvt_defer)                   /* (pvt_defer: with its last stage, pvt_run) */
        snd_part(0);
#if OM_PROF
    dr_prof.cur[11] += PROF_T() - ps_;
    dr_prof.cur[8] += PROF_T() - pj_;
#endif
#if PAD_AHEAD
    return;                                      /* (the arp and the lead: dr_render, on the other core) */
#endif
    if (ar.play || ar.live)
        arp_run(pad_k);
    if (snd_on)
        snd_part(1);
    lead_run(pad_k);                             /* the lead after the pad's filter: its own two */
    if (snd_on)
        snd_part(2);
}

/* the pad's filter follows the live macros (here, before the hand-over: a block's lag, under its 30 ms glide): DARK
 * closes it up to 2.5 octaves, or opens it 1.5; the LFO's first wave sweeps it, +-4 semitones, to +-12 with MOTION up
 * and still with it down */
static void arp_follow(void)                     /* the arp's tones and its beat, for the block about to be rendered */
{
    const float b = (float)chs_main[0] * 0.01f + 12.0f + ar.shift;   /* the octave over the bass (or a Preset's
                                                     * register) */
    float t[4], x;
    int on[4], i, k, n = 0;
    ar.play = (uint8_t)(ar.on && ch_on && !cr.rest);
    ar.rest = (uint8_t)(ar.on && ch_on && cr.rest);
    ar.wave = ar.wv >= 0 ? (uint8_t)ar.wv : AR_WAVE[pad_kind];
    t[0] = (float)chs_main[0] * 0.01f;
    t[1] = (float)(chs_main[0] + chs_iv[0]) * 0.01f;
    t[2] = (float)chs_main[1] * 0.01f;
    t[3] = (float)(chs_main[1] + chs_iv[1]) * 0.01f;
    on[0] = on[2] = 1;
    on[1] = chs_pon[0];
    on[3] = chs_pon[1] && !ar.triad;             /* (a triad: the voicing's least needed tone left out) */
    for (i = 0; i < 4; i++) {                    /* folded into the octave over the bass (close, not the voicing's
                                                  * spread: its top two octaves up had pierced), ascending, once each,
                                                  * the partners that are off left out */
        if (!on[i])
            continue;
        x = t[i] - b;
        x = b + x - 12.0f * fm_floorf(x * (1.0f / 12.0f));
        for (k = 0; k < n && fm_fabsf(ar.note[k] - x) > 0.01f; k++)
            ;
        if (k < n)
            continue;
        for (k = n; k > 0 && ar.note[k - 1] > x; k--)
            ar.note[k] = ar.note[k - 1];
        ar.note[k] = x;
        n++;
    }
    ar.nn = (uint8_t)n;
    if (dr_ext_spb > 0.0f) {                     /* a MIDI clock: its beat, pulled in gently (half the way a block) */
        float d = ext_beats() * (float)AR_DIV[ar.div];
        d = (d - fm_floorf(d)) - ar.ph;
        d += d > 0.5f ? -1.0f : d < -0.5f ? 1.0f : 0.0f;
        ar.ph = fm_maxf(ar.ph + 0.5f * d, 0.0f);
        ar.inc = (float)AR_DIV[ar.div] / dr_ext_spb;
    } else
        ar.inc = (float)ar.bpm * (float)AR_DIV[ar.div] * (1.0f / (60.0f * DR_SR));
    {                                            /* Length 0 .. 100: a decay of a twentieth of a step .. 2.5 steps */
        const float l = (float)ar.len * 0.01f, steps = 0.05f + 2.5f * l * l;
        ar.dec = 1.0f / (steps / (ar.inc * DR_SR) + 0.02f);
        ar.g = AR_LVL * AR_G[ar.wave] * ar.lg / fm_sqrtf(1.0f + steps) * mx[MX_ARP];   /* (as long tails pile up:
                                                                                       * about the same loudness) */
    }
}

static void ost_follow(void)                     /* the pad's figure: a step on its clock, its moves a legato change */
{
    const int f = ch_on && !cr.rest && padc_on && par[P_PAD_FIG] > 0 && par[P_PAD_FIG] <= DR_OST_N ? par[P_PAD_FIG] - 1 : -1;
    const int dv = AR_DIV[par[P_PAD_FDIV] < 0 ? 0 : par[P_PAD_FDIV] >= DR_ARP_NDIV ? DR_ARP_NDIV - 1 : par[P_PAD_FDIV]];
    int r, ch = 0;
    if (f < 0) {
        if (!ost_on)
            return;
        ost_on = 0;                              /* (off: back to the chord's notes) */
        for (r = 0; r < 4; r++)
            ost_w[r] = 0;
    } else {
        if (dr_ext_spb > 0.0f) {                 /* a MIDI clock: its count's steps */
            const float b = ext_beats() * (float)dv, x = b - fm_floorf(b);
            if (!ost_on)
                ost_step = (uint32_t)b;
            else if (x < ost_ph - 0.5f)
                ost_step++;
            ost_ph = x;
        } else {
            ost_ph += (float)ar.bpm * (float)dv * (1.0f / (60.0f * DR_SR)) * (float)pad_k;
            if (ost_on && ost_ph >= 1.0f)
                ost_step++;
            ost_ph -= fm_floorf(ost_ph);
        }
        ost_on = 1;
        for (r = 0; r < 4; r++)
            ost_w[r] = OST_FIG[f][ost_step % OST_LEN[f]][r];
    }
    for (r = 0; r < 4; r++)
        ch |= ost_w[r] != ost_d[r];
    if (!ch || !padc_on)
        return;
    if (pvd_on)                                  /* (a change's setup still to run: it takes the step with it) */
        for (r = 0; r < 4; r++)
            ost_d[r] = ost_w[r];
    else
        pad_chord_set_at(OST_GL * pad_tf(P_PAD_GLIDE), 0.0f, 0);
}
static void pad_follow(void)
{
    arp_follow();
    ost_follow();
    if (bwt_dirty) {                             /* (the Bowed table changed: its bodies made again; the job is idle) */
        bwt_dirty = 0;
        pvs_x = -1.0f;
        pvs_init();
    }
    ar.ia = par[P_ARP_ATT] ? 1.0f / (0.003f * fm_exp2f((float)par[P_ARP_ATT] * 0.0664386f)) : 1.0f / 0.003f;
    ar.pk = par[P_ARP_PLUCK] == 100 ? 3.0f : 0.03f * (float)par[P_ARP_PLUCK];
    ld.ia = 1.0f / (LD_KIND[ld.kind].att * pad_tf(P_LEAD_ATT));
    ld.ir = 1.0f / (LD_KIND[ld.kind].rel * pad_tf(P_LEAD_REL));
    ld.vhz = par[P_LEAD_VRATE] == 52 ? 5.2f : 0.1f * (float)par[P_LEAD_VRATE];
    ld.fl = (float)par[P_LEAD_FLFO] * (1.0f / 12.0f) * lfo_s[0];   /* (the LFO's first wave, as the pad's filter) */
    ar.fl = (float)par[P_ARP_FLFO] * (1.0f / 12.0f) * lfo_s[0];
    {
        const padkind_t *pk = &PAD_KIND[pad_kind];
        pv.vib = par[P_PAD_VIB] < 0 ? pk->vib : (float)par[P_PAD_VIB];
        pv.vhz = par[P_PAD_VRATE] >= 0 ? 0.1f * (float)par[P_PAD_VRATE] : pk->vhz > 0.0f ? pk->vhz : 5.4f;   /* (a
                                                 * kind with none: a string's) */
        pv.drift = par[P_PAD_DRIFT] < 0 ? pk->drift : (float)par[P_PAD_DRIFT];
    }
    const float dk = (float)base[P_DARK] * 0.01f, mo = (float)base[P_MOTION] * 0.01f;
    const float depth = (mo >= 0.0f ? 4.0f + 8.0f * mo : 4.0f * (1.0f + mo)) *
                        (par[P_PAD_FLFO] == 100 ? 1.0f : 0.01f * (float)par[P_PAD_FLFO]);
    float x;
    int i;
    {                                            /* PLAYERS (Bowed: MOTION), gliding (0.2 s) */
        const float d = pl_t - pl_s;
        if (d != 0.0f) {
            pl_s = d > -1e-3f && d < 1e-3f ? pl_t : pl_s + d * fm_minf((float)pad_k * (1.0f / (0.2f * DR_SR)), 1.0f);
            pl_dirty = 1;
        }
        if (pl_dirty)
            pl_apply();
    }
    for (i = 0; i < 2; i++) {                    /* the expression, gliding (30 ms) */
        const float t = (float)ex_t[i] * 0.01f, d = t - ex_s[i];
        ex_s[i] = d > -1e-3f && d < 1e-3f ? t : ex_s[i] + d * fm_minf((float)pad_k * (1.0f / (0.03f * DR_SR)), 1.0f);
    }
    pv.fco = (dk < 0.0f ? 30.0f : 18.0f) * dk + depth * lfo_s[0];   /* DARK: the tone */
    pvu.mode = (uint8_t)par[P_PAD_UNI];          /* the unison: the lead's note, for the job (pvu_run) */
    pvu.g = (uint8_t)(ld.gate != 0);
    pvu.note = ld.note;
    x = ex_s[0];                                 /* THE EXPRESSION (ALGORITHM, Frej 2026-12-01): each kind its own */
    if (PAD_KIND[pad_kind].force > 0.0f) {       /* Bowed: the bow, pp toward the fingerboard .. fff at the bridge */
        pv.Ft = 0.5f + (x < 0.0f ? 0.42f : 0.48f) * x;
        pv.xg = pv.xb = 1.0f;
        pl_t = mo;                               /* MOTION: PLAYERS, a tight unison .. a loose section */
    } else {                                     /* the others: louder (-12 .. +3 dB); Strings blooms, the rest open
                                                  * their filter (-2 .. +1 octave) */
        pl_t = 0.0f;
        pv.xg = x == 0.0f ? 1.0f : fm_exp2f(x < 0.0f ? 2.0f * x : 0.5f * x);
        if (PAD_KIND[pad_kind].sec[0].wave == PV_FBFM)
            pv.xb = 1.0f + (x < 0.0f ? 0.5f : 0.3f) * x;
        else {
            pv.xb = 1.0f;
            pv.fco += (x < 0.0f ? 24.0f : 12.0f) * x;
        }
    }
    x = ex_s[1];                                 /* the lead: its vibrato and its filters (lead_run); the arp, an
                                                  * accent: louder (-9 .. +3 dB), brighter (an octave either way),
                                                  * a little longer */
    ld.x = x;
    if (x != 0.0f) {
        ar.g *= fm_exp2f(x < 0.0f ? 1.5f * x : 0.5f * x);
        ar.fl += x;
        ar.dec *= fm_exp2f(-0.5f * x);
    }
}

void dr_render(int32_t *out, uint32_t n, uint32_t gain_q12)
{
    /* MASTER: a volume up to 4/5 of its turn (there as loud as the old full turn); past that it drives the
     * soft clip harder (up to 5x) at about the same loudness, as the DS-2's volume knobs push into overdrive: the
     * output comes down by the drive^0.72 (QA 2026-10-20: 1/(1 + 0.6 x) left the top fifth 3-8 dB louder; now the
     * six presets measured are within +-2.3 dB, 0 on average) */
    const float m = (float)gain_q12 * (1.0f / 4096.0f), over = fm_maxf((m - 0.8f) * 5.0f, 0.0f);
    const float gain = fm_minf(m, 0.8f) * 1.78f * (1.0f + 4.0f * over), mout = fm_exp2f(-0.72f * fm_log2f(1.0f + 4.0f * over));
#if OM_PROF
    uint32_t pt_ = PROF_T();
    const uint32_t p0_ = pt_;
    {
        int q_;
        for (q_ = 0; q_ < DR_PROF_N; q_++)
            dr_prof.cur[q_] = 0u;
    }
#endif
    drain();
    if (mac_dirty || mv_moving) {
        macro_apply(n);
#if OM_PROF
        dr_prof.cur[18] = 1u;
#endif
    }
    PROF_LAP(12);
    while (n) {
        uint32_t k = n > BLK ? BLK : n, j;
        int g, pad = 0;                          /* the pad path: off, handed over (1), here (0 .. as hand()) */
        float frate = fade_rate(), md = mx[MX_DRONES], mds;
        for (g = 0; g < MX_N; g++) {             /* the mix toward where it's set, before the pad path's hand-over */
            const float d = mx_t[g] - mx[g];
            mx[g] = d > -2e-4f && d < 2e-4f ? mx_t[g] : mx[g] + d * fm_minf((float)k * (1.0f / (0.05f * DR_SR)), 1.0f);
        }
        mds = (mx[MX_DRONES] - md) * (1.0f / (float)k);
#if PAD_AHEAD
        const int live = ld.gate || ld.amp > 0.0f || pv.live || pvd_on || (ar.on && ch_on) || ar.live;   /* (read before the
                                                 * hand-over: the other core writes them while it renders) */
#endif
        if (ld.gate || ld.amp > 0.0f || pv.live || pvd_on || (ar.on && ch_on) || ar.live) {
            static const uint8_t SP[2][3] = {{P_PAD_DLY, P_ARP_DLY, P_LEAD_DLY}, {P_PAD_REV, P_ARP_REV, P_LEAD_REV}};
            int s, i;
            pad_k = k;
            PROF_LAP(0);
            pad_follow();
            snd_on = 0;
            for (s = 0; s < 2; s++)
                for (i = 0; i < 3; i++) {
                    snd_k[s][i] = pfs[SP[s][i]] * 0.01f - 1.0f;
                    snd_on |= (uint8_t)(snd_k[s][i] != 0.0f);
                }
            PROF_LAP(13);
#if PV_TAIL
            pvt_defer = (uint8_t)(PAD_KIND[pad_kind].force > 0.0f);   /* Bowed's job leaves its last stage here */
            if (pvt_q && !pvt_defer)
                pvt_run();                       /* (the one left before a job that runs its own) */
#endif
            pvt_p ^= 1u;
            pvt[pvt_p].on = 0;
            pvt[pvt_p].w = 0;
            pvt[pvt_p].snd = snd_on;
            pvt[pvt_p].kd = snd_k[0][0];
            pvt[pvt_p].kr = snd_k[1][0];
#if OM_PROF
            if (dr_prof.flags & 1u)              /* (the second core idle: the pad silent, not rendered here) */
                pad_voices = 0;
            else
#endif
            {
                pad = pad_hand ? pad_hand() : 0;
                pad_voices = pad >= 0;
                pad = pad == 1 ? 2 : 1;          /* 2 elsewhere, 1 here */
            }
            PROF_LAP(14);
        }
#if PV_TAIL
        if (pvt_q) {                             /* the block before's last stage, beside this block's job */
            PROF_LAP(0);
            pvt_run();
            PROF_LAP(10);
        }
#endif
        PROF_LAP(0);
        for (j = 0; j < k; j++)
            mixl[j] = mixr[j] = 0.0f;
        pf_run(k);
        lfo_run(k);                              /* runs while stopped too: the rate lights keep moving */
        PROF_LAP(15);
        for (j = 0; j < k; j++) {
            xbuf[j] = 0.0f;
            sbuf[j] = 0;
        }
        PROF_LAP(0);
        if (fade > 0.0f || fade_target > 0.0f) {
            DR_FAR(chord_run)(k);
            for (g = 0; g < DR_NGROUPS; g++)
                DR_FAR(render_group)(g, k);
            sc_clk += k;
            PROF_LAP(1);
        } else {                                 /* stopped: the pitches go straight where they're set, */
            pulse_a = par[P_PULSE] ? 1.0f : 0.0f;    /* and the switches are where they're set */
            pf_run(0);
            dly_rt = dly_rp = (uint8_t)par[P_DLY_LFO];
            dly_rw = 1.0f;
            lfo_wx[0] = lfo_wx[1] = 1.0f;
            for (g = 0; g < DR_NGROUPS; g++) {   /* so the screen shows them, and PLAY starts there */
                grp_t *v = &grp[g];
                int q;
                morph_snap(g);
                for (q = 0; q < DR_SCOPE_N; q++) /* and the drones are drawn flat */
                    dr_scope[g][q] = 0.0f;
                float t = v->con ? v->cp : (float)par[DR_GP(g, GP_PITCH)] * 0.01f;
                if (g == 1 && par[P_PLINK] && !v->con) {
                    v->lofs = (float)par[P_PLINK_OFF] * 0.01f;
                    t = grp[0].pitch + v->lofs;
                }
                v->pitch = v->ps1 = v->ps2 = v->st = t;
                v->slide = v->lslide = 0.0f;
            }
        }
        PROF_LAP(1);
        pulse_run(k);
        for (j = 0; j < k; j++) {                /* the PLAY fade and the pulse, then the effects */
            float a;
            fade = fade_target > fade ? fm_minf(fade + frate, fade_target) : fm_maxf(fade - frate, fade_target);
            a = fade * fade * pgain[j];
            mixl[j] *= a;
            mixr[j] *= a;
        }
        if (mds != 0.0f || md != 1.0f)           /* the Mix page's Drones (untouched: nothing to do) */
            for (j = 0; j < k; j++) {
                md += mds;
                mixl[j] *= md;
                mixr[j] *= md;
            }
#if PAD_AHEAD
        if (padq_on) {                           /* the block before's pad path */
            const uint32_t kq = padq_k < k ? padq_k : k;
            for (j = 0; j < kq; j++) {
                mixl[j] += padq_l[j];
                mixr[j] += padq_r[j];
            }
        }
        PROF_LAP(0);
        {                                        /* the arp and the lead, this block's, here */
            const int sq = padq_on && padq_snd && padq_k >= k, a = ar.play || ar.live, l = ld.gate || ld.amp > 0.0f;
            fx_snd = (uint8_t)sq;
            if (a || l) {
                pad_k = k;
                for (j = 0; j < k; j++)
                    padq_l[j] = padq_r[j] = 0.0f;
                if (snd_on && !sq)
                    for (j = 0; j < k; j++)
                        sndq_d[j] = sndq_r[j] = 0.0f;
                if (a)
                    arp_run(k);
                if (snd_on)
                    snd_sum(padq_l, padq_r, sndq_d, sndq_r, snd_k[0][1] - snd_k[0][2], snd_k[1][1] - snd_k[1][2]);
                lead_run(k);
                if (snd_on)
                    snd_sum(padq_l, padq_r, sndq_d, sndq_r, snd_k[0][2], snd_k[1][2]);
                for (j = 0; j < k; j++) {
                    mixl[j] += padq_l[j];
                    mixr[j] += padq_r[j];
                }
                fx_snd |= (uint8_t)snd_on;
            }
        }
        PROF_LAP(3);
#else
        if (pad == 2 && pad_wait() != 0)
            pad = 0;                             /* dropped: silent this block */
        else if (pad == 1)
            dr_pad_run();
        if (pad)
            for (j = 0; j < k; j++) {
                mixl[j] += padl[j];
                mixr[j] += padr[j];
            }
        fx_snd = (uint8_t)(pad && snd_on);
#endif
        /* the effects, after the fade: the tails ring on when stopped. Stopped, and silent (below -120 dB)
         * for longer than the delay's line (743 ms: an echo still in it would have come out by then), they
         * rest until PLAY */
        if (fade > 0.0f || fade_target > 0.0f || fx_quiet < 160u ||
#if PAD_AHEAD
            live || padq_on) {
#else
            ld.gate || ld.amp > 0.0f || pv.live || ar.live || (ar.on && ch_on)) {
#endif
            float pk = 0.0f;
            PROF_LAP(0);
            DR_FAR(fx_run)(mixl, mixr, k);
            clean_hold(mixl, mixr, k);
            for (j = 0; j < k; j++)
                pk = fm_maxf(pk, fm_maxf(fm_fabsf(mixl[j]), fm_fabsf(mixr[j])));
            fx_quiet = pk < 1e-6f ? fx_quiet + 1u : 0u;
            dr_tail = pk;
        } else {                                 /* resting: the delay goes straight to its knobs */
            fx_rest();
            dr_tail = 0.0f;
        }
        PROF_LAP(4);
#if PAD_AHEAD
        if (pad == 2 && pad_wait() != 0) {       /* this block's pad path, rendered beside the drones and the
                                                  * effects, for the next block */
            pad = 0;                             /* dropped: silent */
#if PV_TAIL
            for (j = 0; j < BLK; j++)            /* (what its bodies left for the width) */
                pvm_mid[pvt_p][j] = 0.0f;
            for (j = 0; j < PV_CRB; j++)
                pvw_snd[j] = 0.0f;
#endif
        } else if (pad == 1)
            dr_pad_run();
        PROF_LAP(5);
        padq_on = (uint8_t)(pad != 0);
        if (pad) {
            for (j = 0; j < k; j++) {
                padq_l[j] = padl[j];
                padq_r[j] = padr[j];
            }
#if PV_TAIL
            pvt_q = (uint8_t)(pvt_defer ? pvt_p + 1u : 0u);
#endif
            if (snd_on && !pvt_defer)
                for (j = 0; j < k; j++) {
                    sndq_d[j] = snd_d[j];
                    sndq_r[j] = snd_r[j];
                }
            padq_k = k;
            padq_snd = snd_on;
        }
#endif
        {                                        /* FEEDBACK: this block's sound, for the drones 256 samples on */
            float pk = 0.0f;
            for (j = 0; j < k; j++) {
                float m = fm_clampf((mixl[j] + mixr[j]) * 0.5f, -2.0f, 2.0f);
                fb_ring[(fb_w + j) & (FB_N - 1u)] = m;
                pk = fm_maxf(pk, fm_fabsf(m));
            }
            fb_w = (fb_w + k) & (FB_N - 1u);
#ifndef SING_COMP
#define SING_COMP 0.25f
#endif
            {   /* the meter: Feedback's share of the sound; Snarl's bend (how far it moves the drones' speed, x3) */
                float m = pfs[P_FEEDBACK] > 0.0f && fb_eosc > 1e-9f ? fm_sqrtf(fb_ein / (fb_eosc + fb_ein)) : 0.0f;
                dr_snarl = fm_maxf(dr_snarl * 0.95f, fm_minf(3.0f * fm_sqrtf(fb_esn / (float)(2u * k)), 1.0f));
                dr_fb = fm_maxf(dr_fb * 0.95f, m);
                (void)pk;
                fb_esn = 0.0f;
            }
            {   /* what you hear, turned down by part of what Sing adds (smoothed, ~60 ms): its power's ratio^0.25, half
                 * the loudness it adds held back (it held all of it: at 100 it was only a change of tone) */
                float sa = fm_maxf(pfs[P_FEEDBACK], 0.0f) * 0.01f;
                float to = sa > 0.0f && fb_eosc > 1e-9f ? fm_exp2f(SING_COMP * fm_log2f(fb_eosc / (fb_eosc + fb_ein))) : 1.0f;
                /* ... and a trim with the knob (the resonance it rings up isn't in what it adds): 1 dB by 70, 5 at the top */
                to *= fm_exp2f(-0.166096f * (sa <= 0.7f ? sa * (1.0f / 0.7f) : 1.0f + (sa - 0.7f) * (4.0f / 0.3f)));
                float c0 = fb_c, dc;
                fb_c += (to - fb_c) * fm_minf((float)k / (0.06f * DR_SR), 1.0f);
                dc = (fb_c - c0) / (float)k;
                if (c0 < 1.0f || fb_c < 1.0f)
                    for (j = 0; j < k; j++) {
                        c0 += dc;
                        mixl[j] *= c0;
                        mixr[j] *= c0;
                    }
                fb_ein = fb_eosc = 0.0f;
            }
            {   /* the next block's loop length: drone I's period, a multiple or a fraction of it, 256 .. 510 */
                float per = DR_SR / (440.0f * fm_exp2f((grp[0].ps2 - 69.0f) * (1.0f / 12.0f))), d;
                d = per >= 256.0f ? per / (float)(int)(per * (1.0f / 256.0f)) : per * (float)(int)(256.0f / per + 0.999f);
                d = fm_clampf(d, 256.0f, 510.0f);
                fb_d += (d - fb_d) * fm_minf((float)k / (0.05f * DR_SR), 1.0f);
            }
        }
        if (!dr_phones || spk_x > 0.0f) {   /* the SPEAKER low cut: 12 dB, ~120 Hz (TPT state-variable), while the
                                             * speaker plays; never with headphones in */
            /* on and off it crossfades (~20 ms: switched at once, its phase shift made a step, a click); its
             * corner follows the knob as it glides, and stays where it was while it fades out */
            const float on = dr_phones ? 0.0f : 1.0f, xs = 1.0f / (0.02f * DR_SR);
            float gc, a1, a2, a3;
            gc = fm_tanf(FM_PI * 40.0f * fm_exp2f(spk_f * 0.0258496f) * (1.0f / DR_SR));
            a1 = 1.0f / (1.0f + gc * (gc + 1.41421356f));
            a2 = gc * a1;
            a3 = gc * a2;
            for (j = 0; j < k; j++) {
                int c;
                spk_x = toward(spk_x, on, xs);
                for (c = 0; c < 2; c++) {
                    float *m = c ? mixr : mixl, v3 = m[j] - spk[c][1];
                    float v1 = a1 * spk[c][0] + a2 * v3, v2 = spk[c][1] + a2 * spk[c][0] + a3 * v3;
                    spk[c][0] = 2.0f * v1 - spk[c][0];
                    spk[c][1] = 2.0f * v2 - spk[c][1];
                    m[j] = m[j] - spk_x * (1.41421356f * v1 + v2);
                }
            }
            if (spk_x <= 0.0f)                   /* off: its states cleared for the next time it's on */
                spk[0][0] = spk[0][1] = spk[1][0] = spk[1][1] = 0.0f;
        }
        if (dr_phones || hpc_x > 0.0f) {    /* the HEADPHONE low cut (HP_CUT_HZ), the speaker's form */
            const float on = dr_phones ? 1.0f : 0.0f, xs = 1.0f / (0.02f * DR_SR);
            const float gc = fm_tanf(FM_PI * HP_CUT_HZ * (1.0f / DR_SR));
            const float a1 = 1.0f / (1.0f + gc * (gc + 1.41421356f)), a2 = gc * a1, a3 = gc * a2;
            for (j = 0; j < k; j++) {
                int c;
                hpc_x = toward(hpc_x, on, xs);
                for (c = 0; c < 2; c++) {
                    float *m = c ? mixr : mixl, v3 = m[j] - hpc[c][1];
                    float v1 = a1 * hpc[c][0] + a2 * v3, v2 = hpc[c][1] + a2 * hpc[c][0] + a3 * v3;
                    hpc[c][0] = 2.0f * v1 - hpc[c][0];
                    hpc[c][1] = 2.0f * v2 - hpc[c][1];
                    m[j] = m[j] - hpc_x * (1.41421356f * v1 + v2);
                }
            }
            if (hpc_x <= 0.0f)
                hpc[0][0] = hpc[0][1] = hpc[1][0] = hpc[1][1] = 0.0f;
        }
        for (j = 0; j < k; j++) {                /* the MASTER (its top fifth drives into the clip), the clip; */
            float o;                             /* the dip after it (a straight line: out 20 ms, back 30 ms) */
            if (duck != duck_to)
                duck = duck_to < duck ? fm_maxf(duck - 1.0f / (0.020f * DR_SR), duck_to)
                                      : fm_minf(duck + 1.0f / (0.030f * DR_SR), duck_to);
            o = mout * 8300000.0f * duck;
            out[2 * j] = (int32_t)(outclip(mixl[j] * gain) * o);
            out[2 * j + 1] = (int32_t)(outclip(mixr[j] * gain) * o);
        }
        out += 2 * k;
        n -= k;
    }
    for (int g = 0; g < DR_NGROUPS; g++) {
        dr_level[g] = grp[g].peak;
        dr_pitch[g] = grp[g].ps2;
    }
    dr_fade = fade;
    dr_duck_level = duck;
#if OM_PROF
    PROF_LAP(6);
    dr_prof.cur[7] = pt_ - p0_;
    if (dr_prof.tpu) {
        uint32_t q_;
        dr_prof.n++;
        for (q_ = 0; q_ < DR_PROF_N; q_++) {
            dr_prof.sum[q_] += q_ < DR_PROF_T ? dr_prof.cur[q_] * 10u / dr_prof.tpu : dr_prof.cur[q_];
            if (dr_prof.cur[q_] > dr_prof.peak[q_])
                dr_prof.peak[q_] = dr_prof.cur[q_];
        }
        if (dr_prof.cur[7] > dr_prof.top[7])     /* the first core's longest render, part by part */
            for (q_ = 0; q_ < DR_PROF_N; q_++)
                dr_prof.top[q_] = dr_prof.cur[q_];
        if (dr_prof.cur[8] > dr_prof.top2[8])    /* the second core's longest job */
            for (q_ = 0; q_ < DR_PROF_N; q_++)
                dr_prof.top2[q_] = dr_prof.cur[q_];
    }
#endif
}
