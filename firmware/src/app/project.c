/* SPDX-License-Identifier: GPL-3.0-only */
/* Niagara Drift project (from FoMni's): the sound and bank A in one flash object (OBJ_PROJ), banks B and C in
 * one each (OBJ_BANKB, OBJ_BANKC); the Presets bank is the firmware's, fixed (Evan, 2026-10-19); the song in its own
 * (OBJ_SONG). A project of another format, or none, gives the defaults; Dettifoss Deep's own from 44 on are converted.
 * Part of the unity build, after app.h. */
#include <stddef.h>
project_t proj;
static bank_t bank_bc[2];                  /* banks B and C */
static bank8_t bank_x[3];                  /* banks D, E, F (v0.3; 8 scenes each, 5.4 KB of RAM) */
static uint8_t bank_dirty;                 /* bit 1 B, bit 2 C, bits 4-6 D-F: to be written
                                            * with the next save */
static const uint8_t BANKX_OBJ[3] = {OBJ_BANKD, OBJ_BANKE, OBJ_BANKF};
#define BX(b) ((b) - BANK_D)               /* bank D, E, F (4-6) -> 0..2 */
#define BANK_X(b) ((b) >= BANK_D && (b) < BANK_D + 3)
static const uint8_t BANK_OBJ[2] = {OBJ_BANKB, OBJ_BANKC};
song_t song;
static uint32_t proj_h, song_h;            /* a hash of the project (the song) as on the flash, 0 = unknown: a save
                                            * that would write the same bytes skips it (each write is a late block) */
static uint32_t hash_of(const void *v, uint32_t n)
{
    const uint8_t *p = (const uint8_t *)v;
    uint32_t h = 2166136261u, i;               /* FNV-1a */
    for (i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h | 1u;                             /* never 0 */
}
#define proj_hash() hash_of(&proj, sizeof proj)

/* the Presets (0.3, Evan, 2026-11-09, after eight audition rounds): two banks of eight, P1 the starting sound, P16 the
 * bare one (one oscillator, everything off); between them sounds that move and show what the synth can do, in
 * different moods. P1-P3 are Dettifoss Deep's, the PRESET encoder's on the Live page (2026-11-27: a start on its own
 * presets; Niagara's EMBERS and VESPERS made way); the rest Niagara's. Each a list of changes from the defaults, ended by -1; all fixed. The drones' levels set so each
 * one's loud moments meet P1's (the mean of A-weighted and 200 Hz high-passed power, 95th percentile of 0.4 s);
 * Dreamhouse and Ashram 3 dB under that, Tape 2 dB: loud on headphones, where bass counts (Evan, 2026-11-14) */
#define I_(p) DR_GP(0, p)
#define II_(p) DR_GP(1, p)
#define PRESET_N 100
static const int16_t PRESET_CHANGES[][PRESET_N + 1] = {
    /* P1 DETTIFOSS: the starting sound, a soft pad for chords: Niagara's (P2) without its eerie side. No Swell (its
     * breath had been most of the movement under a held chord), the filters breathing gently and less resonant (their
     * sweeps through each note's harmonics whistled), sine subs and none under drone II (its square had put a low
     * hum under the third), both waves a softer saw at one level, little delay wobble and Drift. Measured on a held
     * Amaj7 against Niagara: the same loudness, half the movement (each third-octave band's spread over time, 2.2 dB
     * against 5.5), 2 dB less over 3 kHz. Under its Bowed pad (Frej, 2026-12-10): the pad at Thickness 100, the drones
     * about 12 dB under it, a short light Hall and no delay, as the Bowed pad was tuned; the expression knob plays
     * its dynamics */
    {P_PULSE, 0, I_(GP_FLFO_DEPTH), 35, II_(GP_FLFO_DEPTH), -35, I_(GP_RESO), 100, II_(GP_RESO), 100, P_SUBW_0, 1,
     P_SUBW_1, 1, II_(GP_MIX), 0, I_(GP_WAVE), 60, II_(GP_WAVE), 60, I_(GP_LEVEL), 35, II_(GP_LEVEL), 35,
     P_DLY_LFO_DEPTH, 5, P_DLY_MIX, 0, P_REV_TYPE, 1, P_REV_MIX, 18, P_REV_LEN, 35, P_DRIFT, 15, P_LFO_W2, 1,
     P_THICK, 100, -1},
    /* P2 WIDE: Niagara's starting sound (0.2's P1) without its Swell, whose breath had dipped the level by 12 dB
     * under a chord; the filters still breathe against each other. Levels 3 dB under Niagara's, with P1 */
    {P_PULSE, 0, I_(GP_LEVEL), 68, II_(GP_LEVEL), 55, -1},
    /* P3 FELT: soft and close: near-triangles with sine subs (SIBYL's soft waves, Niagara's P8), the filters low and
     * barely resonant, breathing slowly; a short dark Hall, little delay, Character for softer edges */
    {P_PULSE, 0, I_(GP_FLFO_DEPTH), 20, II_(GP_FLFO_DEPTH), -20, I_(GP_RESO), 40, II_(GP_RESO), 40, P_SUBW_0, 1,
     P_SUBW_1, 1, II_(GP_MIX), 0, I_(GP_WAVE), 28, II_(GP_WAVE), 25, I_(GP_DETUNE), 15, II_(GP_DETUNE), 12,
     I_(GP_CUTOFF), 520, II_(GP_CUTOFF), 540, I_(GP_LEVEL), 66, II_(GP_LEVEL), 63, P_WIDTH, 45, P_DLY_MIX, 10,
     P_DLY_LFO_DEPTH, 5, P_REV_TYPE, 1, P_REV_MIX, 38, P_REV_LEN, 55, P_REV_DAMP, 70, P_CHAR, 30, P_DRIFT, 20,
     P_LFO_RATE, 66, P_LFO_W2, 1, -1},
    /* P4 SIBYL: a voice: D4 and F#5, sines, the LFO morphing each wave (the "ah"), a gentle Swell, a Cathedral
     * (0.2's Heaven, moving more); its tail shorter and darker, the delay's repeats fewer, so the last chord doesn't
     * hang under the next (in tune with the chord: 85 % of the sound before, 96 % after) */
    {I_(GP_PITCH), 6200, I_(GP_WAVE), 0, I_(GP_INTERVAL), 9, I_(GP_DETUNE), 15, I_(GP_MIX), 0, I_(GP_CUTOFF), 950,
     I_(GP_RESO), 50, I_(GP_LEVEL), 65, I_(GP_OLFO_DEPTH), 65, I_(GP_OLFO_DEST), 1, II_(GP_PITCH), 7800,
     II_(GP_WAVE), 10, II_(GP_INTERVAL), 13, II_(GP_DETUNE), 15, II_(GP_MIX), 0, II_(GP_CUTOFF), 950,
     II_(GP_RESO), 50, II_(GP_LEVEL), 61, II_(GP_OLFO_DEPTH), 75, II_(GP_OLFO_DEST), 1, P_DRIFT, 40, P_PULSE_RATE, 8,
     P_PULSE_DEPTH, 30, P_PULSE_SHAPE, 0, P_DLY_TIME, 80, P_DLY_REPEATS, 30, P_REV_MIX, 65, P_MOVE, 55,
     P_DLY_TYPE, 1, P_REV_LEN, 70, P_REV_DAMP, 45, -1},
    /* P5 HAZE (P2 WIDE before): P1 spread out: both waves saws, their partners detuned wide (18 and 14 cents), the
     * drones apart in the stereo, a Wide delay and EMBERS' chorus hall (Niagara's P2), the Wide saws pad */
    {P_PULSE, 0, I_(GP_FLFO_DEPTH), 30, II_(GP_FLFO_DEPTH), -30, I_(GP_RESO), 100, II_(GP_RESO), 100, P_SUBW_0, 1,
     P_SUBW_1, 1, II_(GP_MIX), 0, I_(GP_WAVE), 67, II_(GP_WAVE), 67, I_(GP_DETUNE), 60, II_(GP_DETUNE), 45,
     I_(GP_CUTOFF), 640, II_(GP_CUTOFF), 660,
     I_(GP_LEVEL), 58, II_(GP_LEVEL), 58, P_WIDTH, 100, P_DLY_TYPE, 1, P_DLY_MIX, 20, P_DLY_LFO_DEPTH, 8,
     P_REV_TYPE, 3, P_REV_MIX, 45, P_DRIFT, 25, P_LFO_W2, 1, -1},
    /* P6 SONAR: drone I at 2.7 Hz: a click each cycle through the delay, drone II's resonant filter singing as it
     * sweeps */
    {I_(GP_PITCH), -1900, I_(GP_MIX), 0, I_(GP_CUTOFF), 900, I_(GP_LEVEL), 64, I_(GP_PARTNER), 0,
     II_(GP_PITCH), 4500, II_(GP_WAVE), 67, II_(GP_CUTOFF), 620, II_(GP_RESO), 850, II_(GP_LEVEL), 88,
     P_LFO_RATE, 94, P_PULSE, 0, P_DLY_TIME, 45, P_DLY_MIX, 40, P_REV_TYPE, 1, P_DLY_TYPE, 0, P_REV_LEN, 55,
     P_DLY_DRIVE, 25, -1},
    /* P7 CISTERN: reeds (Deep Listening's cistern): saw-square drones, drone I rounder with a sine sub, a bellows
     * Swell, a Tape delay a second long, the Shimmer reverb */
    {I_(GP_WAVE), 45, I_(GP_WIDTH), 0, I_(GP_MIX), 35, I_(GP_CUTOFF), 600, I_(GP_RESO), 150, I_(GP_DRIVE), 10,
     I_(GP_LEVEL), 87, I_(GP_FLFO_DEPTH), 45, II_(GP_PITCH), 5702, II_(GP_WAVE), 65, II_(GP_DETUNE), 6,
     II_(GP_MIX), 0, II_(GP_CUTOFF), 690, II_(GP_RESO), 300, II_(GP_DRIVE), 25, II_(GP_LEVEL), 77,
     II_(GP_FLFO_DEPTH), -45, P_LFO_RATE, 30, P_PULSE_RATE, 18, P_PULSE_SHAPE, 0, P_DLY_TIME, 145, P_DLY_REPEATS, 55,
     P_DLY_MIX, 28, P_REV_MIX, 60, P_REV_TYPE, 4, P_DLY_LFO_DEPTH, 22, P_MOVE, 40, P_REV_LEN, 99, P_REV_DAMP, 35,
     P_SUBW_0, 1, -1},
    /* P8 DREAMHOUSE: on Harmonics: A1 and its 7th harmonic, sines, partners pure fifths, the resonance swelling, a
     * little Feedback */
    {I_(GP_PITCH), 3300, I_(GP_WAVE), 20, I_(GP_INTERVAL), 13, I_(GP_DETUNE), 0, I_(GP_MIX), 0, I_(GP_CUTOFF), 700,
     I_(GP_RESO), 350, I_(GP_LEVEL), 56, I_(GP_FLFO_DEPTH), 70, I_(GP_FLFO_DEST), 1, II_(GP_PITCH), 6669,
     II_(GP_WAVE), 0, II_(GP_INTERVAL), 13, II_(GP_DETUNE), 0, II_(GP_MIX), 0, II_(GP_CUTOFF), 680,
     II_(GP_RESO), 300, II_(GP_LEVEL), 40, II_(GP_FLFO_DEPTH), -60, II_(GP_FLFO_DEST), 1, P_LFO_RATE, 50,
     P_GLIDE, 16, P_PULSE, 0, P_DLY_MIX, 15, P_REV_MIX, 55, P_FEEDBACK, 25, P_WSCALE, 5, P_REV_LEN, 85, P_TUNING, 6,
     -1},
    /* P9 TAPE: worn: D3 and F3, a wide square and a saw, Age and Character, a 0.54 Hz wow (0.2's P7, more worn); a
     * tired breath of its own (29 s, ~7 dB; Evan, 2026-11-14) */
    {I_(GP_WAVE), 100, I_(GP_WIDTH), 35, I_(GP_CUTOFF), 720, I_(GP_LEVEL), 78, I_(GP_OLFO_DEPTH), 7,
     I_(GP_FLFO_DEPTH), 40, I_(GP_NOISE), 18, II_(GP_PITCH), 5300, II_(GP_WAVE), 67, II_(GP_CUTOFF), 700,
     II_(GP_LEVEL), 78, II_(GP_OLFO), 1, II_(GP_OLFO_DEPTH), 6, II_(GP_FLFO_DEPTH), -40, II_(GP_NOISE), 12,
     P_LFO_RATE, 106, P_DLY_REPEATS, 55, P_DLY_MIX, 35, P_REV_MIX, 25, P_REV_TYPE, 0, P_FEEDBACK, 15, P_CHAR, 67,
     P_AGE, 45, P_REV_LEN, 35, P_PULSE_RATE, 2, P_PULSE_DEPTH, 20, -1},
    /* P10 ABYSS: dark: D3 over B2, a third's subharmonic, closed resonant filters swept slowly on their resonance
     * (0.2's P2); its own Swell, a slow deep tide (33 s, 18 dB; Evan, 2026-11-14) */
    {I_(GP_INTERVAL), 0, I_(GP_MIX), 45, I_(GP_SUBOCT), 3, I_(GP_CUTOFF), 650, I_(GP_RESO), 450, I_(GP_DRIVE), 70,
     I_(GP_LEVEL), 100, I_(GP_FLFO_DEPTH), 100, I_(GP_FLFO_DEST), 1, I_(GP_NOISE), 8, II_(GP_PITCH), 4700,
     II_(GP_WAVE), 100, II_(GP_WIDTH), 70, II_(GP_DETUNE), 30, II_(GP_CUTOFF), 610, II_(GP_RESO), 450,
     II_(GP_DRIVE), 60, II_(GP_LEVEL), 100, II_(GP_FLFO_DEPTH), -100, II_(GP_FLFO_DEST), 1, P_LFO_RATE, 61,
     P_DLY_TIME, 85, P_DLY_REPEATS, 45, P_DLY_MIX, 15, P_REV_MIX, 40, P_REV_TYPE, 1, P_FEEDBACK, 30, P_CHAR, 27,
     P_DLY_TYPE, 1, P_REV_LEN, 75, P_REV_DAMP, 80, P_PULSE_RATE, 0, P_PULSE_DEPTH, 60, P_PULSE_SHAPE, 0, -1},
    /* P11 ASHRAM: a warm organ on Eb: a filtered pulse with a sine sub, a second voice ~24 c sharp, the bass wandering
     * in Dorian on the Shruti Tuning, a chorus hall */
    {I_(GP_PITCH), 5100, I_(GP_WAVE), 85, I_(GP_WIDTH), 20, I_(GP_DETUNE), 80, I_(GP_MIX), 25, I_(GP_CUTOFF), 500,
     I_(GP_RESO), 100, I_(GP_DRIVE), 10, I_(GP_LEVEL), 84, I_(GP_FLFO_DEPTH), 20, II_(GP_PITCH), 3900,
     II_(GP_WAVE), 50, II_(GP_INTERVAL), 13, II_(GP_DETUNE), 6, II_(GP_MIX), 30, II_(GP_CUTOFF), 480,
     II_(GP_RESO), 60, II_(GP_DRIVE), 0, II_(GP_LEVEL), 84, II_(GP_FLFO_DEPTH), -15, P_LFO_RATE, 40, P_GLIDE, 20,
     P_DRIFT, 35, P_PULSE_RATE, 25, P_PULSE_DEPTH, 25, P_PULSE_SHAPE, 0, P_DLY_TIME, 120, P_DLY_REPEATS, 35,
     P_DLY_MIX, 10, P_REV_TYPE, 3, P_DLY_LFO_DEPTH, 0, P_CHAR, 20, P_WANDER, 35, P_AGE, 20, P_WSCALE, 4,
     P_REV_LEN, 75, P_REV_DAMP, 50, P_SUBW_0, 1, P_SUBW_1, 1, P_TUNING, 9, -1},
    /* P12 TELEGRAPH: a stepped figure (OR 3) on drone II's pitch and filter over a low D; Wander moves the whole
     * figure every ~20 s */
    {I_(GP_PITCH), 3800, I_(GP_CUTOFF), 600, I_(GP_LEVEL), 88, I_(GP_FLFO_DEPTH), 0, II_(GP_WAVE), 100,
     II_(GP_RESO), 720, II_(GP_DRIVE), 50, II_(GP_LEVEL), 100, II_(GP_PARTNER), 0, II_(GP_OLFO), 1,
     II_(GP_OLFO_DEPTH), -70, II_(GP_FLFO), 1, II_(GP_FLFO_DEPTH), 40, P_LFO_RATE, 113, P_LFO_W1, 10, P_GLIDE, 0,
     P_PULSE_RATE, 9, P_PULSE_DEPTH, 35, P_PULSE_SHAPE, 0, P_DLY_TIME, 103, P_DLY_REPEATS, 45, P_DLY_MIX, 30,
     P_REV_MIX, 20, P_WANDER, 10, P_WSCALE, 2, P_DLY_TYPE, 2, -1},
    /* P13 FALLING: on LMY: sines on E4 and G3, the filters opening, a slow falling top, Feedback 64, Wander slow in
     * the bass */
    {I_(GP_PITCH), 6429, I_(GP_WAVE), 0, I_(GP_INTERVAL), 9, I_(GP_DETUNE), 15, I_(GP_MIX), 33, I_(GP_CUTOFF), 300,
     I_(GP_RESO), 50, I_(GP_DRIVE), 21, I_(GP_LEVEL), 94, I_(GP_OLFO), 3, I_(GP_OLFO_DEPTH), 65, I_(GP_FLFO), 2,
     II_(GP_PITCH), 5469, II_(GP_WAVE), 10, II_(GP_INTERVAL), 13, II_(GP_DETUNE), 15, II_(GP_MIX), 39,
     II_(GP_CUTOFF), 380, II_(GP_RESO), 50, II_(GP_DRIVE), 38, II_(GP_LEVEL), 88, II_(GP_OLFO), 3,
     II_(GP_OLFO_DEPTH), 70, II_(GP_OLFO_DEST), 1, P_XMOD, 1, P_XMOD_AMT, 41, P_LFO_RATE, 50, P_GLIDE, 0,
     P_DRIFT, 60, P_PULSE_DEPTH, 21, P_PULSE_SHAPE, 76, P_DLY_TIME, 80, P_DLY_REPEATS, 60, P_REV_MIX, 45,
     P_DLY_LFO_DEPTH, 28, P_LFO_RMOD, -100, P_LFO_RMOD_SRC, 3, P_MOVE, 35, P_FEEDBACK, 64, P_WANDER, 8,
     P_DLY_TYPE, 1, P_REV_LEN, 92, P_REV_DAMP, 20, P_SUBW_0, 1, P_SUBW_1, 1, P_TUNING, 7, -1},
    /* P14 PISTON: the low D stepping a whole tone up and back every two seconds (AND 3; once a second before),
     * driving drone II's cutoff; a slow, shallow Swell */
    {I_(GP_PITCH), 3800, I_(GP_CUTOFF), 620, I_(GP_RESO), 600, I_(GP_DRIVE), 40, I_(GP_LEVEL), 86, I_(GP_PARTNER), 0,
     I_(GP_OLFO_DEPTH), 29, I_(GP_FLFO_DEPTH), 0, II_(GP_CUTOFF), 640, II_(GP_RESO), 400, II_(GP_LEVEL), 74,
     II_(GP_FLFO_DEPTH), 0, P_XMOD, 1, P_XMOD_AMT, 45, P_LFO_RATE, 105, P_LFO_W1, 9, P_LFO_W2, 0, P_PULSE_RATE, 10,
     P_PULSE_DEPTH, 30, P_PULSE_SHAPE, 0, P_DLY_TIME, 55, P_DLY_MIX, 30, P_REV_MIX, 25, P_FEEDBACK, 20,
     P_DLY_TYPE, 2, -1},
    /* P15 HOWL: D2 and Eb2 grinding, Feedback 60 (85 before: it buried a chord), a random LFO on the filters, quick
     * enough that the grind comes back however Howl is started (Evan, 2026-11-10; 0.2's P9); no Swell (2026-11-14) */
    {I_(GP_PITCH), 3800, I_(GP_CUTOFF), 740, I_(GP_RESO), 600, I_(GP_DRIVE), 75, I_(GP_LEVEL), 86,
     I_(GP_FLFO_DEPTH), 100, I_(GP_FLFO_DEST), 1, II_(GP_PITCH), 3900, II_(GP_CUTOFF), 780, II_(GP_RESO), 600,
     II_(GP_MODE), 1, II_(GP_DRIVE), 75, II_(GP_LEVEL), 86, P_LFO_RATE, 100, P_LFO_W1, 8, P_DLY_TIME, 20,
     P_DLY_REPEATS, 45, P_DLY_MIX, 40, P_REV_MIX, 50, P_REV_TYPE, 0, P_MOVE, 40, P_FEEDBACK, 60, P_CHAR, 21,
     P_REV_LEN, 40, P_PULSE, 0, -1},
    /* P16 BARE: a reset to build from: both drones and their partners, one soft wave each (between triangle and
     * saw), open filters, no sub, LFOs, Swell, delay or reverb */
    {I_(GP_WAVE), 50, I_(GP_MIX), 0, I_(GP_CUTOFF), 1000, I_(GP_RESO), 0, I_(GP_DRIVE), 0, I_(GP_LEVEL), 58,
     I_(GP_FLFO_DEPTH), 0, II_(GP_WAVE), 50, II_(GP_MIX), 0, II_(GP_CUTOFF), 1000, II_(GP_RESO), 0, II_(GP_DRIVE), 0,
     II_(GP_LEVEL), 58, II_(GP_FLFO_DEPTH), 0, P_DRIFT, 0, P_PULSE, 0, P_DLY_MIX, 0, P_REV_MIX, 0, P_DLY_LFO_DEPTH, 0,
     P_MOVE, 0, -1},
};
#define NPRESETS ((int)(sizeof PRESET_CHANGES / sizeof PRESET_CHANGES[0]))
static const char *const PRESET_NAME[] = {"DETTIFOSS", "WIDE", "FELT", "SIBYL", "HAZE", "SONAR", "CISTERN",
                                          "DREAMHOUSE", "TAPE", "ABYSS", "ASHRAM", "TELEGRAPH", "FALLING", "PISTON", "HOWL", "BARE"};
_Static_assert(sizeof PRESET_NAME / sizeof PRESET_NAME[0] == NPRESETS, "a name for each Preset");
/* the pad Thickness brings in under a chord and the lead's sound, a Preset's (drone.h's DR_PAD_KINDS and
 * DR_LEAD_KINDS; fixed for now, not saved: a sound recalled from a bank keeps the one before) */
static const uint8_t PRESET_PAD[] = {4, 0, 2, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t PRESET_LEAD[] = {0, 0, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
_Static_assert(sizeof PRESET_PAD == NPRESETS && sizeof PRESET_LEAD == NPRESETS, "a pad and a lead for each Preset");
int preset_pad(int bank, int n)
{
    n += bank == BANK_PRESETS2 ? NPLAY : 0;
    return BANK_IS_PRESETS(bank) && n >= 0 && n < NPRESETS ? PRESET_PAD[n] : -1;
}
int preset_lead(int bank, int n)
{
    n += bank == BANK_PRESETS2 ? NPLAY : 0;
    return BANK_IS_PRESETS(bank) && n >= 0 && n < NPRESETS ? PRESET_LEAD[n] : -1;
}
/* the arp a Preset sets on its page (Division, Pattern, Length, as the knobs) and its sound (dr_arp_set 4-8: wave,
 * brightness, register, triad, level); the knobs move it from there, the Tempo stays the player's. Each heard over
 * the demo progression (Frej, 2026-11-29) */
#define PA(kind, oct) (DR_ARP_##kind * DR_ARP_NOCT + (oct))   /* a pattern: drone.h's, its octaves */
#define PA_DEF {1, PA(UP, 0), 40, -1, 0, 0, 0, 0}   /* eighths, up an octave, the pad's wave */
static const int8_t PRESET_ARP[][8] = {
    PA_DEF,
    {3, PA(UP, 2), 40, -1, 0, 0, 0, 0},             /* P2 WIDE: sixteenths, up two octaves, the first under */
    {3, PA(RANDOM, 0), 40, -1, 0, 0, 0, 0},         /* P3 FELT: sixteenths, random */
    {3, PA(DOWN, 0), 40, DR_TRI, 0, 12, 0, 6},      /* P4 SIBYL: sixteenths down, a triangle an octave over the voice */
    {3, PA(TOP, 0), 40, -1, 0, 0, 0, 0},            /* P5 HAZE: sixteenths, the top note between the others */
    PA_DEF,
    {1, PA(UPDOWN, 1), 40, DR_SQUARE, 0, 0, 0, -2}, /* P7 CISTERN: a square, up and down two octaves */
    {0, PA(RANDOM, 1), 60, DR_TRI, -6, 0, 0, -3},   /* P8 DREAMHOUSE: quarters, random over two, soft, longer */
    {3, PA(CASC, 1), 40, -1, 0, 0, 1, 0},           /* P9 TAPE: sixteenths of a triad, down two and up one */
    PA_DEF,
    {1, PA(UPDOWN, 0), 40, DR_TRI, -12, 12, 0, 0},  /* P11 ASHRAM: up and down an octave higher, near a sine */
    {1, PA(UP, 0), 25, DR_SQUARE, 0, 12, 0, 3},     /* P12 TELEGRAPH: a square, short, an octave up; the delay a dotted
                                                     * eighth at 90 BPM, a little less */
    {1, PA(UP, 0), 15, DR_TRI, -6, 0, 0, 0},        /* P13 FALLING: a soft triangle, short */
    {2, PA(UP, 0), 40, DR_SQUARE, 0, 0, 0, 3},      /* P14 PISTON: a square in triplets */
    PA_DEF,
    {1, PA(UPDOWN, 0), 40, DR_TRI, 6, 0, 0, 5},     /* P16 BARE: a triangle up and down */
};
_Static_assert(sizeof PRESET_ARP / sizeof PRESET_ARP[0] == NPRESETS, "an arp for each Preset");
const int8_t *preset_arp(int bank, int n)
{
    n += bank == BANK_PRESETS2 ? NPLAY : 0;
    return BANK_IS_PRESETS(bank) && n >= 0 && n < NPRESETS ? PRESET_ARP[n] : 0;
}
const char *preset_name(int n)             /* a Preset's name */
{
    return n >= 0 && n < NPRESETS ? PRESET_NAME[n] : 0;
}

_Static_assert(NPRESETS == 2 * NPLAY && PRESET_LOCKED < NPRESETS, "a Preset for every key of the two banks, the bare one locked");
static int16_t preset[DR_NPARAMS];         /* one Preset, built when it's asked for (all twelve were 2.4 KB of RAM) */
static int preset_n = -1;                  /* ... which */

static void changes_build(int16_t *d, const int16_t *c, int max)   /* the defaults, then a list of changes */
{
    int k;
    for (k = 0; k < DR_NPARAMS; k++)
        d[k] = dr_param_info(k)->def;
    for (k = 0; k < max && c[k] >= 0; k += 2)
        d[c[k]] = c[k + 1];
}

int preset_value(int n, int p)             /* Preset n's parameter p, without building it */
{
    int k;
    for (k = 0; k < PRESET_N && PRESET_CHANGES[n][k] >= 0; k += 2)
        if (PRESET_CHANGES[n][k] == p)
            return PRESET_CHANGES[n][k + 1];
    return dr_param_info(p)->def;
}

static const int16_t *preset_get(int n)
{
    if (n != preset_n) {
        changes_build(preset, PRESET_CHANGES[n], PRESET_N);
        preset_n = n;
    }
    return preset;
}

static void bank_blank(bank_t *b)
{
    memset(b, 0, sizeof *b);
    b->magic = BANK_MAGIC;
    b->format = PROJ_FORMAT;
}
static void bankx_blank(bank8_t *b)
{
    memset(b, 0, sizeof *b);
    b->magic = BANK_MAGIC;
    b->format = PROJ_FORMAT;
}

static void player_lead_defaults(void)         /* the Lead page's: the lead as each Preset has it */
{
    proj.pl.lsnd = 0;
    proj.pl.lglide = 7;                        /* 70 ms */
    proj.pl.lvib = 100;
    proj.pl.lpress = 100;
}
static void player_defaults(void)              /* the Live pages' settings as at the start */
{
    memset(&proj.pl, 0, sizeof proj.pl);
    proj.pl.set = PLAYER_SET;
    proj.pl.snap = 50;
    proj.pl.height = 72;                       /* the top note, C5 */
    proj.pl.spread = 12;
    proj.pl.abpm = 90;
    proj.pl.adiv = 1;                          /* eighths */
    proj.pl.alen = 40;
    player_lead_defaults();
}

void project_defaults(void)
{
    int i;
    proj_h = 0;
    memset(&proj, 0, sizeof proj);
    proj.magic = PROJ_MAGIC;
    proj.format = PROJ_FORMAT;
    changes_build(proj.par, PRESET_CHANGES[0], PRESET_N);   /* P1, the starting sound */
    proj.leds = 1;
    proj.mtime = MTIME_DEF;
    proj.seen[1] = SEEN1_MOVED;
    player_defaults();
    bank_blank(&bank_bc[0]);
    bank_blank(&bank_bc[1]);
    for (i = 0; i < 3; i++)
        bankx_blank(&bank_x[i]);
    memset(&song, 0, sizeof song);             /* (live.c: the demo's chords) */
    song_h = 0;
    proj.bank = BANK_PRESETS;                  /* a new FM-1: the keys play the Presets (P9-P16 in their second bank) */
}

int scene_has(int bank, int n)                 /* scene n of a bank holds a sound (builds nothing) */
{
    if (n < 0 || n >= NSCENES)
        return 0;
    switch (bank) {
    case 0: return proj.scene_used >> n & 1u;
    case 1: case 2: return bank_bc[bank - 1].used >> n & 1u;
    case BANK_D: case BANK_D + 1: case BANK_D + 2: return n < NPLAY && (bank_x[BX(bank)].used >> n & 1u);
    case BANK_PRESETS: return n < NPLAY;   /* P1-P8 on keys */
    case BANK_PRESETS2: return n < NPRESETS - NPLAY;   /* P9 .. on keys 1 .. */
    default: return 0;
    }
}

const int16_t *scene_get(int bank, int n)      /* a Preset's stays as given until another Preset is asked for */
{
    if (n < 0 || n >= NSCENES)
        return 0;
    switch (bank) {
    case 0: return proj.scene_used >> n & 1u ? proj.scene[n] : 0;
    case 1: case 2: return bank_bc[bank - 1].used >> n & 1u ? bank_bc[bank - 1].scene[n] : 0;
    case BANK_D: case BANK_D + 1: case BANK_D + 2:
        return n < NPLAY && (bank_x[BX(bank)].used >> n & 1u) ? bank_x[BX(bank)].scene[n] : 0;
    case BANK_PRESETS:                         /* the firmware's, fixed (2026-10-19) */
        return n < NPRESETS ? preset_get(n) : 0;
    case BANK_PRESETS2:
        return n < NPRESETS - NPLAY ? preset_get(NPLAY + n) : 0;
    default: return 0;
    }
}

int scene_put(int bank, int n)
{
    int16_t *d;
    int k;
    if (n < 0 || n >= NSCENES || bank < 0 || bank >= NBANKS || BANK_IS_PRESETS(bank) ||   /* the Presets are fixed */
        (BANK_X(bank) && n >= NPLAY))
        return -1;
    if (BANK_X(bank)) {
        d = bank_x[BX(bank)].scene[n];
        bank_x[BX(bank)].used |= (uint16_t)(1u << n);
        bank_dirty |= (uint8_t)(1u << (bank - BANK_D + 4));
    } else if (bank == 0) {
        d = proj.scene[n];
        proj.scene_used |= (uint16_t)(1u << n);
    } else {
        d = bank_bc[bank - 1].scene[n];
        bank_bc[bank - 1].used |= (uint16_t)(1u << n);
        bank_dirty |= (uint8_t)(1u << bank);
    }
    for (k = 0; k < DR_NPARAMS; k++)
        d[k] = proj.par[k];
    for (k = 0; k < 4; k++)                    /* a scene keeps no gesture latched (a latch is played live) */
        d[P_GL_0 + k] = d[P_GL_4 + k] = 0;
    return 0;
}

/* one scene (or the sound) from an older format to this one (44 the first Dettifoss Deep saved: Niagara Drift's
 * saves, in the same sectors, have their own magic and aren't read) */
static void convert(int16_t *v, uint32_t from)
{
    int g;
    if (from <= 47u)                            /* the lead's attack in G5's old depth's slot: its Sound's */
        v[P_LEAD_ATT] = 0;
    if (from <= 45u)                            /* the pad's envelope in the slots of the gesture keys' old depths: as
                                                 * Snap sets it */
        for (g = P_PAD_ATT; g <= P_PAD_GLIDE; g++)
            v[g] = 0;
    if (from <= 44u)                            /* the live macros in the slots of the gesture keys' old times: at rest */
        for (g = P_DARK; g <= P_SPACE; g++)
            v[g] = 0;
}

static int in_range(const int16_t *v)
{
    int k;
    for (k = 0; k < DR_NPARAMS; k++) {
        const dr_param_t *p = dr_param_info(k);
        if (v[k] < p->lo || v[k] > p->hi)
            return 0;
    }
    return 1;
}

/* the older layouts: as now, with fewer values a sound: 44-46 112 (before the parts' sends), 47 118 (before the
 * lead's release and the arp's envelope), 48 121 (before the parts' LFOs), 49 128 (before the pad's figure), 50 130 (before the pad's
 * unison). A value
 * added since takes its default */
#define NP46 112                               /* 41 to 46 */
#define NP47 118                               /* 47 */
#define NP48 121                               /* 48 */
#define NP49 128                               /* 49 */
#define NP50 130                               /* 50 */
_Static_assert(DR_NPARAMS >= NP50, "the values only grow");
typedef union {
    project_t p;
    bank_t b;
    bank8_t x;
    uint8_t raw[PLAT_STORE_MAX];
} ld_t;
/* a stored object as read, in the store's own buffer (on the FM-1 storage.c's: 3.75 KB of RAM less, for the strings);
 * read through before the next store call, which reuses it */
#define ld (*(ld_t *)plat_store_buf())
_Static_assert(sizeof(ld_t) == PLAT_STORE_MAX, "ld: one object, the store's buffer");

static void widen(int16_t *dst, const int16_t *src, uint32_t from)   /* an old sound: the new values' defaults */
{
    int k;
    const int np = from >= 51u ? DR_NPARAMS : from >= 50u ? NP50 : from >= 49u ? NP49 : from >= 48u ? NP48 : from >= 47u ? NP47 : NP46;
    for (k = 0; k < DR_NPARAMS; k++)
        dst[k] = k < np ? src[k] : dr_param_info(k)->def;
    convert(dst, from);
}

/* the layouts from 44 on: as now, np values a sound (44-46: 112, 47: 118, 48: 121, 49: 128, 50: 130). Where a part of a project or bank is in
 * one with fewer values: each array of sounds before it comes 2 * (DR_NPARAMS - np) bytes sooner a sound */
static int ld_np(uint32_t from) { return from >= 50u ? NP50 : from >= 49u ? NP49 : from >= 48u ? NP48 : from >= 47u ? NP47 : NP46; }
static const int16_t *ld_at(size_t off, int sounds_before, uint32_t from)
{
    return (const int16_t *)(ld.raw + off - (size_t)sounds_before * 2u * (size_t)(DR_NPARAMS - ld_np(from)));
}
static const int16_t *ld_bank_scene(int n, uint32_t from)   /* scene n of a bank (B, C, D-F) in ld */
{
    return ld_at(offsetof(bank_t, scene) + (size_t)n * sizeof(int16_t) * DR_NPARAMS, n, from);
}

static void bank_load(int b)                   /* B (1) or C (2): from its object, if it's sound */
{
    bank_t *k = &bank_bc[b - 1];
    int i;
    bank_blank(k);
    memset(ld.raw, 0, sizeof ld.raw);
    if (plat_store_load(BANK_OBJ[b - 1], ld.raw, sizeof ld.raw) < 8 || ld.b.magic != BANK_MAGIC)
        return;
    if (ld.b.format == PROJ_FORMAT) {
        *k = ld.b;
    } else if (ld.b.format >= 44u && ld.b.format < PROJ_FORMAT) {   /* 44-50: fewer values a sound, the live
                                                                       * macros' slots (44), the pad's envelope (45) */
        k->used = ld.b.used;
        for (i = 0; i < NSCENES; i++)
            widen(k->scene[i], ld_bank_scene(i, ld.b.format), ld.b.format);
        bank_dirty |= (uint8_t)(1u << b);
    } else {
        return;
    }
    k->format = PROJ_FORMAT;
    for (i = 0; i < NSCENES; i++)
        if ((k->used >> i & 1u) && !in_range(k->scene[i]))
            k->used &= (uint16_t)~(1u << i);
}

/* D, E or F (j 0..2) from its object: read in 44-50 (fewer values a sound, converted) and 51 (a later
 * format converts it here too, as bank_load does B and C) */
_Static_assert(PROJ_FORMAT == 51, "bankx_load reads D-F only in formats 44 to 51: add their conversion (as bank_load "
                                  "does B and C) before raising PROJ_FORMAT, or everyone's D, E and F are dropped");
static void bankx_load(int j)
{
    bank8_t *k = &bank_x[j];
    int i;
    bankx_blank(k);
    memset(ld.raw, 0, sizeof ld.raw);
    const int n = plat_store_load(BANKX_OBJ[j], ld.raw, sizeof ld.raw);
    const uint32_t f = ld.x.format;
    if (ld.x.magic != BANK_MAGIC || f < 44u || f > PROJ_FORMAT ||
        n < (int)(sizeof *k - (size_t)NPLAY * 2u * (size_t)(DR_NPARAMS - (f == PROJ_FORMAT ? DR_NPARAMS : ld_np(f)))))
        return;
    if (f == PROJ_FORMAT) {
        *k = ld.x;
    } else {                                   /* 44-50: fewer values a sound; 44 the macros' slots, 45 the pad's
                                                * envelope */
        k->used = ld.x.used;
        for (i = 0; i < NPLAY; i++)
            widen(k->scene[i], ld_bank_scene(i, f), f);
        k->format = PROJ_FORMAT;
        bank_dirty |= (uint8_t)(1u << (j + 4));     /* (bits 4-6: D-F) */
    }
    k->used &= (uint16_t)((1u << NPLAY) - 1u);
    for (i = 0; i < NPLAY; i++)
        if ((k->used >> i & 1u) && !in_range(k->scene[i]))
            k->used &= (uint16_t)~(1u << i);
}

static int proj_load(void)
{
    int n, i;
    uint32_t from;
    preset_n = -1;
    bank_dirty = 0;
    bank_blank(&bank_bc[0]);
    bank_blank(&bank_bc[1]);
    for (i = 0; i < 3; i++)
        bankx_blank(&bank_x[i]);
    memset(ld.raw, 0, sizeof ld.raw);
    n = plat_store_load(OBJ_PROJ, ld.raw, sizeof ld.raw);
    from = ld.p.format;
    if (n < 8 || ld.p.magic != PROJ_MAGIC || from < 44u || from > PROJ_FORMAT) {
        project_defaults();
        return -1;
    }
    if (from == PROJ_FORMAT) {
        proj = ld.p;
    } else {                                   /* 44-50: fewer values a sound, the live macros' slots (44), the pad's
                                                * envelope (45) */
        const size_t f0 = offsetof(project_t, leds), f1 = offsetof(project_t, scene);   /* (leds .. scene_used) */
        memset(&proj, 0, sizeof proj);
        widen(proj.par, ld_at(offsetof(project_t, par), 0, from), from);
        memcpy((uint8_t *)&proj + f0, ld_at(f0, 1, from), f1 - f0);
        proj.scene_used &= (uint16_t)((1u << NSCENES) - 1u);
        for (i = 0; i < NSCENES; i++)
            widen(proj.scene[i], ld_at(offsetof(project_t, scene) + (size_t)i * sizeof(int16_t) * DR_NPARAMS, 1 + i, from),
                  from);
        memcpy(&proj.pl, ld_at(offsetof(project_t, pl), 1 + NSCENES, from), sizeof proj.pl);
    }
    bank_load(1);
    bank_load(2);
    for (i = 0; i < 3; i++)                    /* D, E, F (v0.3): none before */
        bankx_load(i);
    proj.magic = PROJ_MAGIC;
    proj.format = PROJ_FORMAT;
    if (proj.bank >= NBANKS)
        proj.bank = 0;
    if (proj.mtime > 100u)
        proj.mtime = MTIME_DEF;
    memset(proj.gkey_old, 0, sizeof proj.gkey_old);
    for (i = 0; i < 4; i++)                    /* no gesture latched at the start (saves before they weren't kept
                                                * have them) */
        proj.par[P_GL_0 + i] = proj.par[P_GL_4 + i] = 0;
    if (proj.pl.set == 1u) {                   /* saved before the lead's: those as at the start */
        player_lead_defaults();
        proj.pl.set = 2u;
    }
    if (proj.pl.set == 2u) {                   /* saved before the arp's nineteen kinds: its pattern (kind, two
                                                * octaves in one bit then) moved to its place */
        static const uint8_t K[4] = {DR_ARP_UP, DR_ARP_DOWN, DR_ARP_UPDOWN, DR_ARP_RANDOM};
        proj.pl.apat = (uint8_t)(proj.pl.apat < 8u ? K[proj.pl.apat >> 1] * DR_ARP_NOCT + (proj.pl.apat & 1u) : 0u);
        proj.pl.set = PLAYER_SET;
    }
    if (proj.pl.set != PLAYER_SET)             /* saved before the player's settings: as at the start */
        player_defaults();
    if (!in_range(proj.par)) {
        project_defaults();
        return -1;
    }
    for (i = 0; i < NSCENES; i++)              /* a scene out of range is dropped, not the project */
        if ((proj.scene_used >> i & 1u) && !in_range(proj.scene[i]))
            proj.scene_used &= (uint16_t)~(1u << i);
    proj_h = from == PROJ_FORMAT ? proj_hash() : 0u;   /* converted: not yet on the flash in this format */
    return 0;
}
void song_as_saved(void) { song_h = hash_of(&song, sizeof song); }
/* THE BOWED TABLE, saved after the song in its object: the values changed from the firmware's, each by a hash of its
 * name, so a firmware with more or fewer of them still reads the rest. Not kept in RAM: written into the store's
 * buffer as the song saves, read from it as the song loads */
typedef struct {
    uint16_t key;
    uint8_t k, rsv;
    float v;
} bw_rec_t;
typedef struct {
    uint32_t magic;
    uint16_t n, rsv;
} bw_head_t;
#define BW_MAGIC 0x31424444u                   /* "DDB1" */
#define BW_AT ((sizeof(song_t) + 3u) & ~3u)    /* (in the object, after the song) */
#define BW_MAX ((PLAT_STORE_MAX - BW_AT - sizeof(bw_head_t)) / sizeof(bw_rec_t))
_Static_assert(BW_MAX >= 256, "the Bowed table's changes: room for both its bodies' EQ sets at least");
static uint32_t bw_gen, bw_saved;              /* (a change to the table since the last save) */
static uint16_t bw_hash(const char *n)
{
    uint32_t x = 2166136261u;
    while (*n)
        x = (x ^ (uint8_t)*n++) * 16777619u;
    return (uint16_t)(x ^ x >> 16);
}
static uint32_t bowed_put(uint8_t *o)          /* the changed values after the song in o: the bytes in all */
{
    bw_head_t *h = (bw_head_t *)(void *)(o + BW_AT);
    bw_rec_t *r = (bw_rec_t *)(void *)(h + 1);
    int key, k;
    uint32_t n = 0;
    for (key = 0; key < dr_bowed_nkeys(); key++)
        for (k = 0; k < dr_bowed_len(key); k++) {
            const float v = dr_bowed_get(key, k);
            if (v != dr_bowed_def(key, k) && n < BW_MAX) {
                r[n].key = bw_hash(dr_bowed_name(key));
                r[n].k = (uint8_t)k;
                r[n].rsv = 0;
                r[n++].v = v;
            }
        }
    if (!n)
        return sizeof song;
    h->magic = BW_MAGIC;
    h->n = (uint16_t)n;
    h->rsv = 0;
    return BW_AT + sizeof *h + n * sizeof *r;
}
static void bowed_get(const uint8_t *o, int len)   /* the table from an object as loaded (len bytes) */
{
    const bw_head_t *h = (const bw_head_t *)(const void *)(o + BW_AT);
    const bw_rec_t *r = (const bw_rec_t *)(const void *)(h + 1);
    int i, key;
    if (len < (int)(BW_AT + sizeof *h) || h->magic != BW_MAGIC || h->n > BW_MAX ||
        len < (int)(BW_AT + sizeof *h + h->n * sizeof *r))
        return;
    for (i = 0; i < h->n; i++)
        for (key = 0; key < dr_bowed_nkeys(); key++)
            if (bw_hash(dr_bowed_name(key)) == r[i].key) {
                dr_bowed_set(key, r[i].k, r[i].v);
                break;
            }
}
int bowed_edit(int key, int k, float v)
{
    if (dr_bowed_set(key, k, v))
        return -1;
    bw_gen++;
    return 0;
}
void bowed_reset(void)
{
    dr_bowed_defaults();
    bw_gen++;
}
int bowed_kept(void)
{
    int key, k, n = 0;
    for (key = 0; key < dr_bowed_nkeys(); key++)
        for (k = 0; k < dr_bowed_len(key); k++)
            n += dr_bowed_get(key, k) != dr_bowed_def(key, k);
    return n;
}
int project_load(void)                         /* the project, then the song (whatever the project was) */
{
    const int rc = proj_load();
    uint8_t *o = (uint8_t *)plat_store_buf();
    const int all = plat_store_load(OBJ_SONG, o, PLAT_STORE_MAX), n = all < (int)sizeof song ? all : (int)sizeof song;
    if (n > 0)
        memcpy(&song, o, (uint32_t)n);
    bowed_get(o, all);                         /* (the Bowed table's changes, after the song) */
    bw_saved = bw_gen;
    if (n < (int)offsetof(song_t, st) || song.magic != SONG_MAGIC || song.format != SONG_FORMAT) {
        memset(&song, 0, sizeof song);
        song_h = 0;
    } else {
        if (n < (int)sizeof song)              /* (a shorter one: zeros after it) */
            memset((uint8_t *)&song + n, 0, sizeof song - (uint32_t)n);
        song_h = hash_of(&song, sizeof song);
    }
    return rc;
}

int project_save(void)                         /* the banks, the project, the song */
{
    int rc = 0, b;
    uint32_t h;
    for (b = 0; b < 3; b++)                    /* D, E, F */
        if (!rc && (bank_dirty >> (b + 4) & 1u)) {
            rc = plat_store_save(BANKX_OBJ[b], &bank_x[b], sizeof bank_x[b]);
            if (!rc)
                bank_dirty &= (uint8_t)~(1u << (b + 4));
        }
    for (b = 1; b <= 2; b++)
        if (!rc && (bank_dirty >> b & 1u)) {
            rc = plat_store_save(BANK_OBJ[b - 1], &bank_bc[b - 1], sizeof bank_bc[b - 1]);
            if (!rc)
                bank_dirty &= (uint8_t)~(1u << b);
        }
    if (rc)
        return rc;
    {   /* saved with no gesture latched: a latch is played live, never kept (the sound as it was, after) */
        int16_t gl[8];
        int i;
        for (i = 0; i < 4; i++) {
            gl[i] = proj.par[P_GL_0 + i];
            gl[4 + i] = proj.par[P_GL_4 + i];
            proj.par[P_GL_0 + i] = proj.par[P_GL_4 + i] = 0;
        }
        h = proj_hash();
        if (h != proj_h) {                     /* (the flash has it already otherwise) */
            rc = plat_store_save(OBJ_PROJ, &proj, sizeof proj);
            proj_h = rc ? 0u : h;
        }
        for (i = 0; i < 4; i++) {
            proj.par[P_GL_0 + i] = gl[i];
            proj.par[P_GL_4 + i] = gl[4 + i];
        }
        if (rc)
            return rc;
    }
    h = hash_of(&song, sizeof song);
    if (song.magic == SONG_MAGIC && (h != song_h || bw_gen != bw_saved)) {   /* (none yet: nothing to save) */
        const uint32_t g = bw_gen;
        uint8_t *o = (uint8_t *)plat_store_buf();
        if (plat_store_held())                 /* (the buffer holds a restore's object: saves wait) */
            return -10;
        memcpy(o, &song, sizeof song);
        rc = plat_store_save(OBJ_SONG, o, bowed_put(o));
        song_h = rc ? 0u : h;
        bw_saved = rc ? bw_saved : g;
    }
    return rc;
}

void project_apply(void)
{
    int i;
    for (i = 0; i < DR_NPARAMS; i++)
        dr_set(i, proj.par[i]);
}
