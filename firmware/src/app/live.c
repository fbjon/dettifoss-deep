/* SPDX-License-Identifier: GPL-3.0-only */
/* THE LIVE PAGE (HOME, where the FM-1 starts; HOME again: the progression, and back): chords on the keys, played with
 * one hand, over the drone.
 *
 *   F3 .. E4       the twelve roots, latching: a tap plays that chord, its key lit while it sounds
 *   F#4 .. F#5     the modifiers, on the black keys above: Minor, Sus2, Sus4, 7, Maj7, Add9. A tap arms or
 *                  disarms one (lit while armed); the next root plays with them, and tapping the lit root applies
 *                  them now. Sus2 and Sus4 exclude each other, as 7 and Maj7 do; a sus wins over Minor
 *   G5             BASS: a tap arms it (blinking), then a root key sets the bass apart from the chord's root (a
 *                  slash chord); the bass holds under chord changes until the lit Bass is tapped again
 *   SEL + the lit root   the chord let go: the drones back to the sound's own pitches
 *   OCT- / OCT+    the chords an octave down / up (-1 .. +1), the one lit where they are
 *   KNOB 1-4       on the PLAY page Dark-Bright, Thickness, Motion, Space (the live macros, a sound's)
 *   SELECT         the knobs' pages: PLAY, CHORDS, ARP, LEAD, MIX (below)
 *   PRESETS        the sound: P1 DETTIFOSS, P2 WIDE, P3 FELT, each with its pad, gliding there; the knobs stay
 *   ARP            a tap: the arp on / off (lit while on): the chord's tones in the octave over the bass, one at
 *                  a time, while a chord sounds. Held, the knobs: Tempo (a MIDI clock wins), Division, Pattern,
 *                  Length (the ARP page's, from any page)
 *   ALGORITHM      the expression, like a mod wheel or a swell pedal: the most important quality of the part it
 *                  is aimed at (Bowed pp .. fff, Strings' swell, the other pads' level and filter, the drones'
 *                  intensity, the lead's vibrato and filter, the arp's accent); 0 the sound as set. SEL + ALGORITHM:
 *                  what it's aimed at, the background (drones and pad), the lead (and arp) or both. MIDI CC 1 and 11
 *                  play it too. The LFO's rate is on the LFO pages (Rate)
 *   CHORDS' KNOB 1 Snap: how a change lands: a wash (a slow glide) .. legato (a short one) .. a pad's attack
 *
 * A chord is a bass and three tones over it: the third (or the sus), the fifth, the extension (or the root). Where they
 * sound is the voicing's (CHORDS' Height, the top note, and Spread: lv_voice); drone I's main note is the bass, drone
 * II's main the tone kept first, its partner the one needed least, drone I's partner the other, so Thickness, turned
 * down, takes the least needed away first.
 *
 * THE PROGRESSION (HOME on the Live page; HOME again: the chords): a progression's chords stepped through, a lead
 * on the keys above:
 *
 *   F3 / F#3       the next / the previous chord, both always lit, taking turns at full each 0.5 s. Two ways
 *                  (SEL + F3): REST: a tap steps; held, the chord is released, and letting go brings in the next
 *                  (air between).
 *                  HOLD: held, the chord plays; let go, it's released, and the next hold brings in the next.
 *                  Either way a quick tap (REST), or a quick lift and press again (HOLD), goes straight on: a
 *                  legato change, no rest (PG_TAP_MS)
 *                  While a chord rests the drones move to the next one's notes, so it comes in on them
 *   SEL + G5       BASS: the bass sounding held under the chords that follow, through rests too (G5 dim, "bass
 *                  held" under it on the screen), till SEL + G5 again (a tap alone was too easy to hit at the top of
 *                  the lead)
 *   G3             FREEZE: while it's held the reverb's tail rings on for ever, with nothing new going into it (on
 *                  another page too, till it's let go)
 *   G#3            the big DRUMS (drum.c), on the chord's bass, struck on the let-go: how hard the key was pressed
 *                  sets the least it strikes with, and the longer it's held the harder, its light coming up with it
 *   A3 .. G5       the lead: one note at a time, the last key pressed; held notes glide; pressed harder,
 *                  brighter, with more vibrato. Its sound is the Preset's: Swell, Glass, Reed
 *   OCT- / OCT+    the lead an octave down / up (-1 .. +1); the chords keep the Live page's octave
 *   SELECT, the knobs, ALGORITHM, PRESETS   as on the Live page
 *
 * SEL + HOME, on either, opens Niagara Drift's Drones and Pitch pages (again: the other), till the sound has its own.
 *
 * For now the progression is the demo's: C, Am, Fmmaj7, Gm7, Cm7. Part of ui.c's unity build (after look.c) */

enum { LM_MIN, LM_SUS2, LM_SUS4, LM_7, LM_MAJ7, LM_ADD9, LM_N };
static const char *const LV_MOD_NAME[LM_N] = {"m", "sus2", "sus4", "7", "maj7", "add9"};
static const uint8_t LV_MOD_K[LM_N] = {13, 15, 17, 20, 22, 25};   /* F#4 G#4 A#4 C#5 D#5 F#5 */
static const char *const LV_PC[12] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
#define LV_BASS_K 26                           /* G5 */
#define LV_NROOT 12                            /* F3 .. E4, keys 0 .. 11 */
#define LV_LOW 41                              /* F3's root: its bass F2 (MIDI) */
#define PG_NEXT 0                              /* F3 */
#define PG_PREV 1                              /* F#3 */
#define PG_FREEZE 2                            /* G3 */
#define PG_DRUM 3                              /* G#3 */
#define PG_LEAD0 4                             /* A3 .. G5: the lead (keys 4 .. 26) */
#define PG_NLEAD 23
#define PG_DRUM_MS 1200u                       /* the drum's key held this long: the full stroke */
typedef struct { int8_t root; uint8_t mods; } pg_chord_t;
static const pg_chord_t PG_DEMO[] = {{7, 0}, {4, 1u << LM_MIN}, {0, 1u << LM_MIN | 1u << LM_MAJ7}, {2, 1u << LM_MIN | 1u << LM_7},
                                     {7, 1u << LM_MIN | 1u << LM_7}};   /* (as roots and modifiers: pg_demo) */
#define PG_NDEMO ((int)(sizeof PG_DEMO / sizeof PG_DEMO[0]))
#define ST song.st                           /* every section's steps, one after another */
#define PG_N ((int)song.secn[lv.sec])       /* the section's (the one played or edited) */
#define PG (&ST[sec0(lv.sec)])
#define SG(i) (sec0(lv.sec) + (i))              /* its step i, in ST */

static struct {
    int8_t root;                               /* the chord sounding: its root key (0 .. 11), or -1 */
    uint8_t mods;                              /* the modifiers armed (bit LM_*) */
    uint8_t smods;                             /* ... the chord sounding's */
    int8_t bass;                               /* the bass set apart: its root key, or -1 (the chord's root) */
    uint8_t bass_arm;                          /* Bass tapped: the next root key sets the bass */
    int8_t oct;                                /* the register, octaves */
    int8_t top;                                /* the top note sounding (MIDI), 0 none yet: Height's next step */
    uint8_t snap;
    int16_t note[4];                           /* the chord's notes as sent, MIDI: bass, fifth, third, extension */
    uint8_t prog;                              /* the progression's page */
    uint8_t hold;                              /* ... its way: 0 REST (held, released), 1 HOLD (held, played) */
    int16_t step;                              /* the step sounding (or last sounded), -1 none yet */
    int32_t to;                                /* the step a held key goes to (pg_pos), -1 none */
    uint8_t rest;                              /* the chord released */
    int8_t pbass;                              /* ... a bass held under it (a root key), -1 none */
    int16_t pnote;                             /* ... its note, MIDI, at no octave shift: it stays put */
    uint8_t mode;                              /* the chords' keys: LV_P, LV_Q, LV_R (SEL) */
    int8_t height;                             /* HEIGHT: the top note, MIDI, the octave's shift aside (CHORDS' KNOB 2) */
    int8_t spread;                             /* SPREAD: how far down from it the other two reach, semitones */
    uint16_t shape;                            /* Q: the right hand's shape, its tones over C (bit 0 C .. 11 B); 0
                                                * none yet (a major triad) */
    uint32_t rkeys;                            /* R: the keys of the chord (latched) */
    uint32_t rtap;                             /* ... those pressed again while others were held: a tap takes them out */
    uint8_t lh;                                /* Q: the left hand plays 0 the root and bass, 1 the bass (the root
                                                * held), 2 the root (the bass held) */
    uint8_t croot;                             /* Q and R: the chord's root, a pitch class (C 0), for its name */
    char cname[16];                            /* ... its name */
    int8_t lead[PG_NLEAD];                     /* the progression: the lead's keys held, the last pressed last */
    uint8_t nlead;
    int8_t lnote;                              /* ... the note sounding or last sounded, MIDI */
    int8_t loct;                               /* ... its octave (OCT on the progression), -1 .. 1 */
    uint8_t preset;                            /* the PRESET encoder's last Preset (0 .. LV_NPRESET - 1) */
    uint8_t lpress;                            /* the lead's key's pressure, as last sent */
    uint8_t arp, abpm, adiv, apat, alen;       /* the arp: on; its tempo, division, pattern, length (the engine's too) */
    uint8_t page;                              /* the knobs' page (SELECT): KP_PLAY .. KP_MIX */
    uint8_t lsnd, lpk;                         /* the lead's Sound (0 the Preset's, 1.. a kind + 1); the Preset's kind */
    uint8_t lglide, lvib, lpr;                 /* ... its Glide (10 ms), Vibrato, Press (%) */
    int8_t mix[4];                             /* the Mix page: the drones', pad's, lead's, arp's levels (dB, -31 off) */
    uint8_t edit;                              /* the song edited: 1 a section's steps (EDIT; the keys play chords as Live's),
                                                * 2 its order (SEL + EDIT; the keys F4 .. E5 its sections) */
    int16_t cur;                               /* ... the step or place edited (0 .. n, n: a new one after the last) */
    uint8_t sec;                               /* the section played (and SAVE's), 0 A .. 11 L */
    int16_t si;                                /* ... its place in the song, -1 none */
    uint8_t pick;                              /* the song's order edited: the section tried */
    uint16_t cm;                               /* the chord sent last: its pitch classes over its root (lv_place) */
    uint8_t cr;                                /* ... its root, a pitch class */
    uint32_t save_t;                           /* when SAVE went down (a tap stores a step, a hold saves the project) */
    uint8_t save_sel;                          /* ... SEL held with it */
    uint32_t rest_t;                           /* a rest to come (pg_rest_soon): when, 0 none */
    int32_t rest_to;                           /* ... the step it moves the drones to */
    int8_t ex[2];                              /* ALGORITHM, the expression: the background's, the lead's (-100..100) */
    uint8_t etg;                               /* ... what it's aimed at (LV_EX_*) */
    uint8_t dip;                               /* Dip, % (SEL + Snap) */
    uint8_t hmode;                             /* Height's mode (SEL + Height): LV_HM_* */
    uint8_t vx;                                /* the chord sounding voiced by Height's clicks: its upper three in vu,
                                                * by rank as lv_voice gives them (1 Fewest, Average; 2 Pairs, the
                                                * sections' own notes in ps too); 0 lv_voice's */
    int16_t vu[3];
    int16_t ps[DR_PAD_NSEC];                   /* Pairs: each Bowed section's note (MIDI) */
    int8_t pc;                                 /* ... the clicks up since the chord (down: fewer) */
    uint8_t frz;                               /* the song: FREEZE held */
    uint8_t dheld, dpress;                     /* ... the DRUMS' key held, its hardest pressure since */
    uint32_t dt;                               /* ... since when */
    int8_t dk[DR_DK_N];                        /* ... their sound (DR_DK_*) */
} lv = {-1, 0, 0, -1, 0, 0, 0, 50, {0, 0, 0, 0}, 0, 0, -1, -1, 0, -1, 0, 0, 60, 12, 0, 0, 0, 0, 0, "", {0}, 0, 0, 0,
        0, 0, 0, 90, 1, 0, 40, 0, 0, 0, 7, 100, 100, {0, 0, 0, 0}, 0, 0, 0, -1, 0, 0, 0, 0, 0};

/* THE THREE WAYS TO PLAY CHORDS (the chords' Keys, CHORDS' KNOB 4; a SEL tap on the Live page goes round them):
 *   P  roots and modifiers, as above
 *   Q  root and shape: the left hand (F3 .. E4) the root, as P's; the right hand (F4 .. F#5) a chord's shape, its
 *      keys read as over C (C E G a major chord, C Eb G Bb a minor seventh, whatever the root). Keys held together
 *      make one shape, latched; the next touch after letting go starts a new one. The left hand plays the root and
 *      the bass; OCT- lit, the bass alone (the chord's root held); OCT+ lit, the root alone (the bass held): a
 *      three-way switch, the lit one tapped again back to both. (No octave: Height places the chord)
 *   R  the whole keyboard: the keys held together are the chord, latched as Q's shape; the lowest the bass (an octave
 *      down, no higher than E3), the rest its tones. One key alone: its fifth and octave over it. While a key is held,
 *      a tap of a key in the chord takes it out (one held on while another is let go stays: the hand moved on)
 * In Q and R the tones aren't played where the keys are: up to three of them (the third and seventh kept first, the
 * root and fifth dropped first) are placed by the voicing below, as P's are */
enum { LV_P, LV_Q, LV_R, LV_NMODE };
#define LV_ZQ 0x03FFF000u                      /* Q's right hand: F4 .. F#5, keys 12 .. 25 */
#define LV_ALL 0x07FFFFFFu                     /* every key, F3 .. G5 */
#define LV_H_LO 52                             /* Height: E3 .. C7 */
#define LV_H_HI 96
#define LV_H_DEF 72                            /* ... C5 */
#define LV_S_HI 36
enum { LV_HM_TOP, LV_HM_FEWEST, LV_HM_AVG, LV_HM_PAIRS, LV_HM_N };   /* Height's modes: the top note (its shape rebuilt under it), the
                                                * top a chord tone up with the fewest others moving, the upper
                                                * three's average a little up with the fewest moving, the sections in
                                                * pairs (violins 1 and the violas, then violins 2 and the celli) each a
                                                * chord tone up, the basses holding */
#define LV_U_LO 48                             /* Fewest, Average: no upper note under C3 (the violas' lowest) */
static int pg_play(void) { return lv.prog && !lv.edit; }   /* the progression played (not its steps edited) */
static int live_qr(void) { return lv.mode != LV_P && !pg_play(); }
static int live_q(void) { return lv.mode == LV_Q && !pg_play(); }

static char *lv_end(char *t)
{
    while (*t)
        t++;
    return t;
}
static void scat(char *t, const char *s) { scopy(lv_end(t), s); }
static int lv_third(uint8_t m) { return m >> LM_SUS2 & 1u ? 2 : m >> LM_SUS4 & 1u ? 5 : m >> LM_MIN & 1u ? 3 : 4; }
static int lv_ext(uint8_t m) { return m >> LM_MAJ7 & 1u ? 11 : m >> LM_7 & 1u ? 10 : m >> LM_ADD9 & 1u ? 14 : 24; }

static void lv_name(int root, uint8_t m, int bass, char *t)   /* "Am7", "Csus4/G", "Fmaj7" */
{
    const int pc = (5 + root) % 12;
    scopy(t, LV_PC[pc]);
    if ((m >> LM_MIN & 1u) && !(m & (1u << LM_SUS2 | 1u << LM_SUS4)))
        scat(t, "m");
    if (m >> LM_MAJ7 & 1u)
        scat(t, "maj7");
    else if (m >> LM_7 & 1u)
        scat(t, "7");
    if (m >> LM_SUS2 & 1u)
        scat(t, "sus2");
    else if (m >> LM_SUS4 & 1u)
        scat(t, "sus4");
    if ((m >> LM_ADD9 & 1u) && !(m & (1u << LM_7 | 1u << LM_MAJ7)))
        scat(t, "add9");
    if (bass >= 0 && bass != root) {
        scat(t, "/");
        scat(t, LV_PC[(5 + bass) % 12]);
    }
}

/* Q and R: the chord's name from its pitch classes (bit 0 C), and its tones for the voicing */
static const char *const LV_IV[12] = {"1", "b2", "2", "b3", "3", "4", "b5", "5", "b6", "6", "b7", "7"};
static const struct { uint16_t m; char s[6]; } LV_KIND[] = {
    {0x091, ""}, {0x089, "m"}, {0x085, "sus2"}, {0x0A1, "sus4"}, {0x491, "7"}, {0x891, "maj7"}, {0x489, "m7"},
    {0x4A1, "7sus4"}, {0x095, "add9"}, {0x08D, "madd9"}, {0x291, "6"}, {0x289, "m6"}, {0x495, "9"}, {0x895, "maj9"},
    {0x48D, "m9"}, {0x889, "mmaj7"}, {0x049, "dim"}, {0x111, "aug"}, {0x249, "dim7"}, {0x449, "m7b5"}, {0x081, "5"},
    {0x001, ""}};
static const uint8_t LV_KEEP[12] = {4, 3, 10, 11, 2, 9, 5, 6, 8, 1, 7, 0};   /* the tones kept first, over the root */
static uint16_t lv_rot(uint16_t m, int r)      /* pitch classes as over r (r's bit 0) */
{
    r = (r % 12 + 12) % 12;
    return (uint16_t)((m >> r | m << (12 - r)) & 0xFFFu);
}
static int lv_kind(uint16_t m)                 /* its kind over its root, the fifth left out allowed; -1 none */
{
    int i;
    for (i = 0; i < (int)(sizeof LV_KIND / sizeof LV_KIND[0]); i++)
        if (LV_KIND[i].m == m || (!(m & 0x080u) && LV_KIND[i].m == (m | 0x080u) && m != 0x001u))
            return i;
    return -1;
}
static int lv_qr_name_to(int r, int b, uint16_t pcs, char *t)   /* over root r, bass b (pitch classes): its name
                                                                  * ("C:2 b6" if no kind) into t; the root it names */
{
    int k = lv_kind(lv_rot(pcs, r) | 1u), i;
    if (k < 0 && r == b)                       /* the bass as the root names nothing: another root, over it */
        for (i = 0; i < 12 && k < 0; i++)
            if (i != b && pcs >> i & 1u && (k = lv_kind(lv_rot(pcs, i))) >= 0)
                r = i;
    scopy(t, LV_PC[r]);
    if (k >= 0)
        scat(t, LV_KIND[k].s);
    else {
        const uint16_t m = lv_rot(pcs, r);
        scat(t, ":");
        for (i = 1; i < 12 && text_w(&LK_F_TAG, t) < 150; i++)
            if (m >> i & 1u) {
                if (lv_end(t)[-1] != ':')
                    scat(t, " ");
                scat(t, LV_IV[i]);
            }
    }
    if (b != r) {
        scat(t, "/");
        scat(t, LV_PC[b]);
    }
    return r;
}
static void lv_qr_name(int r, int b, uint16_t pcs) { lv.croot = (uint8_t)lv_qr_name_to(r, b, pcs, lv.cname); }
static int lv_near(int pc, int t)              /* pitch class pc's note nearest note t */
{
    const int n = t - ((t - pc) % 12 + 12) % 12;
    return t - n > 6 ? n + 12 : n;
}
/* THE VOICING (every way to play chords, and the progression): the chord's three upper tones (the third, the seventh,
 * the ninth kept first: LV_KEEP) placed under HEIGHT, the top note, and reaching down by SPREAD. The top is the tone
 * nearest Height (so a chord change lands its top nearest the last one's: the voices lead); the other two below it,
 * near Spread / 2 and Spread under it (0: close under it, the nearest below; 12 an octave from the top to the lowest;
 * 36 three octaves), each as near as its pitch class goes, never the top's note or each other's. All of them over the
 * bass. u[] by the tones' rank, not their height: u[0] the one kept first (drone II's main), u[1] drone I's partner,
 * u[2] drone II's partner (so Thickness, turned down, takes the least needed away first) */
static int lv_below(int pc, int t, int under)   /* pc's note nearest t, under note under */
{
    int v = lv_near(pc, t);
    while (v >= under)
        v -= 12;
    return v;
}
static int lv_tones(uint16_t m, int r, int *tone)   /* up to three of pitch classes m (over root r: bit 0 r), by rank */
{
    int n = 0, i;
    for (i = 0; i < 12 && n < 3; i++)
        if (m >> LV_KEEP[i] & 1u)
            tone[n++] = (r + LV_KEEP[i]) % 12;
    if (!n)
        tone[n++] = r;
    return n;
}
static int lv_dist(int a, int b) { return a > b ? a - b : b - a; }
static void lv_voice(int *tone, int n, int bass, int16_t *u)   /* tone[3]: n of them (fewer: doubled) */
{
    const int h = lv.height + 12 * lv.oct;
    int i, t = 0, best = 1 << 30, v[3], o0, o1, m, l, a0, a1, b0, b1;
    for (i = n; i < 3; i++)                    /* fewer than three: doubled (an octave apart, below) */
        tone[i] = tone[i - n];
    for (i = 0; i < n; i++) {                  /* the top: the tone nearest Height (the lower of two as near) */
        const int x = lv_near(tone[i], h), d = lv_dist(x, h) * 2 + (x > h);
        if (d < best) {
            best = d;
            t = i;
        }
    }
    v[t] = lv_near(tone[t], h);
    o0 = t == 0 ? 1 : 0;                       /* the other two */
    o1 = t == 2 ? 1 : 2;
    m = v[t] - (lv.spread + 1) / 2;            /* their places: the middle, the lowest */
    l = v[t] - lv.spread;
    a0 = lv_below(tone[o0], m, v[t]);          /* o0 the middle, o1 the lowest ... */
    a1 = lv_below(tone[o1], l, a0 + 1);
    b1 = lv_below(tone[o1], m, v[t]);          /* ... or the other way round */
    b0 = lv_below(tone[o0], l, b1 + 1);
    if (a1 == a0)
        a1 -= 12;
    if (b0 == b1)
        b0 -= 12;
    if (lv_dist(a0, m) + lv_dist(a1, l) <= lv_dist(b1, m) + lv_dist(b0, l)) {
        v[o0] = a0;
        v[o1] = a1;
    } else {
        v[o0] = b0;
        v[o1] = b1;
    }
    for (i = 0; i < 3; i++) {                  /* over the bass */
        while (v[i] <= bass)
            v[i] += 12;
        u[i] = (int16_t)v[i];
    }
    lv.top = (int8_t)(v[0] > v[1] ? (v[0] > v[2] ? v[0] : v[2]) : (v[1] > v[2] ? v[1] : v[2]));
}

static int lv_low(uint32_t m)                  /* the lowest key of m */
{
    int k = 0;
    while (k < 31 && !(m >> k & 1u))
        k++;
    return k;
}
/* HEIGHT'S CLICKS IN FEWEST AND AVERAGE: from the notes sounding, the voicing that moves the fewest of them (a note
 * leaving its place in the order counts: the pad's sections play the upper three low to high). Fewest: the top to
 * the chord's next tone up or down, the two under it chosen. Average: the three's average 0.5 to 3 semitones up or
 * down, any of them moving. Either keeps the chord's colour (its third or fourth, its seventh), the fifth and doubled
 * tones less needed, no two neighbours more than an octave apart. Costs: a note moving 50, a semitone 1, a missing
 * colour tone 150, a missing fifth 15, a doubled tone 20, the root doubled in a chord of four 5, a gap 150 */
static int lv_rel(int x, int r) { return ((x - r) % 12 + 12) % 12; }
static int lv_pen(uint16_t m, int r, int b, const int *v)   /* v[3] low to high, over bass b; m over root r */
{
    static const uint8_t COL[5] = {3, 4, 5, 10, 11};
    uint16_t have = (uint16_t)(1u << lv_rel(b, r));
    int p = 0, i, j;
    for (i = 0; i < 3; i++)
        have |= (uint16_t)(1u << lv_rel(v[i], r));
    for (i = 0; i < 5; i++)
        if ((m >> COL[i] & 1u) && !(have >> COL[i] & 1u))
            p += 150;
    if ((m >> 7 & 1u) && !(have >> 7 & 1u))
        p += 15;
    for (i = 0; i < 3; i++)
        for (j = i + 1; j < 3; j++)
            p += v[i] % 12 == v[j] % 12 ? 20 : 0;
    for (i = 0, j = 0; i < 12; i++)
        j += (int)(m >> i & 1u);
    for (i = 0; i < 3 && j > 3; i++)
        p += lv_rel(v[i], r) == 0 ? 5 : 0;
    p += (v[1] - v[0] > 12 ? 150 : 0) + (v[2] - v[1] > 12 ? 150 : 0);
    return p;
}
static void lv_rank(const int *old, const int *best)   /* best (low to high) into vu by rank: a note staying keeps
                                                * its place (old, by rank), the moved ones fill the rest */
{
    int used[3] = {0, 0, 0}, put[3] = {0, 0, 0}, i, k;
    for (i = 0; i < 3; i++)
        for (k = 0; k < 3; k++)
            if (!used[k] && best[k] == old[i]) {
                lv.vu[i] = (int16_t)best[k];
                used[k] = put[i] = 1;
                break;
            }
    for (i = 0, k = 0; i < 3; i++) {
        if (put[i])
            continue;
        while (used[k])
            k++;
        lv.vu[i] = (int16_t)best[k];
        used[k] = 1;
    }
}
static void lv_secs(int on)                    /* Pairs: the sections' own notes to the pad (0: the chord's again) */
{
    int k;
    for (k = 0; k < DR_PAD_NSEC; k++)
        dr_pad_sec(k, on ? lv.ps[k] * 100 : 0);
}
/* PAIRS: Bowed's sections step in two groups by turns, each section to the chord's next tone its own way: a click up
 * moves violins 1 and both violas, the next violins 2 and the celli; down undoes them in turn, so as many down come
 * back where they began. The basses hold. Predictable, and some steps leave unisons or the chord inverted over the
 * basses' note. The drones and another pad take the bass and the violas' and violins 2's notes */
static int lv_pairs(int up)
{
    static const int8_t HPG[2][3] = {{4, 1, 2}, {3, 0, -1}};   /* (sections: dr_pad_sec's) */
    const uint16_t m = lv.cm;
    const int r = lv.cr, b = lv.note[0], o = 12 * lv.oct;
    int old[3] = {lv.note[2], lv.note[1], lv.note[3]}, s[3], i, j, x, moved = 0;
    if (lv.vx != 2) {                          /* (the first click on this chord: where the sections are) */
        for (i = 0; i < 3; i++)
            s[i] = old[i];
        for (i = 0; i < 2; i++)
            for (j = i + 1; j < 3; j++)
                if (s[j] < s[i]) {
                    x = s[i];
                    s[i] = s[j];
                    s[j] = x;
                }
        lv.ps[0] = (int16_t)b;
        lv.ps[1] = (int16_t)s[0];
        lv.ps[2] = (int16_t)s[1];
        lv.ps[3] = (int16_t)s[2];
        lv.ps[4] = (int16_t)(s[2] + 12);
        lv.ps[5] = (int16_t)(b - 12);
        lv.pc = 0;
    }
    const int g = (up ? lv.pc : lv.pc - 1) & 1;
    for (i = 0; i < 3 && HPG[g][i] >= 0; i++) {
        const int k = HPG[g][i], hi = LV_H_HI + o + (k == 4 ? 12 : 0);
        x = lv.ps[k] + (up ? 1 : -1);
        while (x > 24 && x <= hi && !(m >> lv_rel(x, r) & 1u))
            x += up ? 1 : -1;
        if (x > 24 && x <= hi && x > b - 12) {
            lv.ps[k] = (int16_t)x;
            moved = 1;
        }
    }
    if (!moved)
        return 0;
    lv.pc = (int8_t)(lv.pc + (up ? 1 : -1));
    {
        int best[3] = {lv.ps[1], lv.ps[2], lv.ps[3]};
        for (i = 0; i < 2; i++)
            for (j = i + 1; j < 3; j++)
                if (best[j] < best[i]) {
                    x = best[i];
                    best[i] = best[j];
                    best[j] = x;
                }
        lv_rank(old, best);
        lv.top = (int8_t)best[2];
        x = best[2] - o;
    }
    lv.vx = 2;
    lv.height = (int8_t)(x < LV_H_LO ? LV_H_LO : x > LV_H_HI ? LV_H_HI : x);
    lv_secs(1);
    return 1;
}
static int lv_click(int up)                    /* a Height click in Fewest, Average or Pairs: 1 the notes moved */
{
    if (lv.hmode == LV_HM_PAIRS)
        return lv_pairs(up);

    const uint16_t m = lv.cm;
    const int r = lv.cr, b = lv.note[0], o = 12 * lv.oct;
    const int lo = b + 1 > LV_U_LO + o ? b + 1 : LV_U_LO + o, hi = LV_H_HI + o;
    int old[3] = {lv.note[2], lv.note[1], lv.note[3]}, s[3], best[3] = {0, 0, 0}, bc = 1 << 30, x, y, z, i, j;
    for (i = 0; i < 3; i++)                    /* (old by rank; s low to high) */
        s[i] = old[i];
    for (i = 0; i < 2; i++)
        for (j = i + 1; j < 3; j++)
            if (s[j] < s[i]) {
                x = s[i];
                s[i] = s[j];
                s[j] = x;
            }
    if (lv.hmode == LV_HM_FEWEST) {
        z = s[2] + (up ? 1 : -1);              /* the top: the chord's next tone */
        while (z >= lo && z <= hi && !(m >> lv_rel(z, r) & 1u))
            z += up ? 1 : -1;
        if (z < lo + 2 || z > hi)
            return 0;
        for (x = lo; x < z; x++) {
            if (!(m >> lv_rel(x, r) & 1u))
                continue;
            for (y = x + 1; y < z; y++) {
                if (!(m >> lv_rel(y, r) & 1u))
                    continue;
                const int v[3] = {x, y, z};
                const int c = 50 * ((x != s[0]) + (y != s[1])) + (x > s[0] ? x - s[0] : s[0] - x) +
                              (y > s[1] ? y - s[1] : s[1] - y) + lv_pen(m, r, b, v);
                if (c < bc) {
                    bc = c;
                    best[0] = x, best[1] = y, best[2] = z;
                }
            }
        }
    } else {
        const int s0 = s[0] + s[1] + s[2];
        for (x = lo; x <= hi; x++) {
            if (!(m >> lv_rel(x, r) & 1u))
                continue;
            for (y = x + 1; y <= hi; y++) {
                if (!(m >> lv_rel(y, r) & 1u))
                    continue;
                for (z = y + 1; z <= hi; z++) {
                    if (!(m >> lv_rel(z, r) & 1u))
                        continue;
                    const int d = (x + y + z - s0) * (up ? 1 : -1);
                    if (d < 2 || d > 9)      /* (the average 0.5 to 3 semitones on) */
                        continue;
                    const int v[3] = {x, y, z};
                    int c = 150 * ((x != s[0]) + (y != s[1]) + (z != s[2])) + 3 * lv_pen(m, r, b, v) + 5 * d;
                    for (i = 0; i < 3; i++)
                        c += 3 * (v[i] > s[i] ? v[i] - s[i] : s[i] - v[i]);
                    if (c < bc) {
                        bc = c;
                        best[0] = x, best[1] = y, best[2] = z;
                    }
                }
            }
        }
    }
    if (bc == 1 << 30)
        return 0;
    lv_rank(old, best);
    if (lv.vx == 2)                            /* (from Pairs: the sections the chord's again) */
        lv_secs(0);
    lv.vx = 1;
    lv.top = (int8_t)best[2];
    x = best[2] - o;
    lv.height = (int8_t)(x < LV_H_LO ? LV_H_LO : x > LV_H_HI ? LV_H_HI : x);
    return 1;
}
static void lv_place(uint16_t m, int r, int b)   /* the chord's notes from its pitch classes (over r) and bass b */
{
    int tone[3], n = lv_tones(m, r, tone);
    int16_t u[3];
    if (lv.vx && (m != lv.cm || r != lv.cr || b != lv.note[0])) {
        if (lv.vx == 2)
            lv_secs(0);
        lv.vx = 0;                             /* (another chord: Height's own voicing) */
    }
    if (lv.vx) {                               /* (the same chord, as Height's clicks left it) */
        u[0] = lv.vu[0];
        u[1] = lv.vu[1];
        u[2] = lv.vu[2];
    } else
        lv_voice(tone, n, b, u);
    lv.cm = m;
    lv.cr = (uint8_t)r;
    lv.note[0] = (int16_t)b;
    lv.note[1] = u[1];
    lv.note[2] = u[0];
    lv.note[3] = u[2];
    dr_chord(0, lv.note[0] * 100, (lv.note[1] - lv.note[0]) * 100, 1);
    dr_chord(1, lv.note[2] * 100, (lv.note[3] - lv.note[2]) * 100, 1);
}
static void lv_notes_qr(void)
{
    int b, r, k;
    uint16_t pcs = 0;
    if (lv.mode == LV_Q) {
        const int lo = LV_LOW + lv.root + 12 * lv.oct;
        r = (5 + lv.root) % 12;
        b = lv.bass >= 0 ? LV_LOW + lv.bass + 12 * lv.oct : lo;
        if (b > lo)
            b -= 12;
        pcs = lv_rot(lv.shape ? lv.shape : 0x091u, 12 - r);
        lv_qr_name(r, b % 12, (uint16_t)(pcs | 1u << r));
    } else {
        const int low = lv_low(lv.rkeys);
        b = LV_LOW + low + 12 * lv.oct;
        while (b > 52 + 12 * lv.oct)
            b -= 12;
        for (k = low + 1; k < 27; k++)
            if (lv.rkeys >> k & 1u)
                pcs |= (uint16_t)(1u << (5 + k) % 12);
        if (!pcs)                              /* one key: its fifth and octave */
            pcs = (uint16_t)(1u << b % 12 | 1u << (b + 7) % 12);
        r = b % 12;
        lv_qr_name(r, r, (uint16_t)(pcs | 1u << r));
    }
    lv_place(lv_rot(pcs, r), r, b);
}

static int16_t pg_at = -1;                      /* the step lv_notes places (pg_load; in ST), -1 none */
static int sec0(int s)                         /* section s's first step in ST */
{
    int i, n = 0;
    for (i = 0; i < s; i++)
        n += song.secn[i];
    return n;
}
static void lv_notes(void)                     /* the chord's notes to the drones (taken up by dr_chord_go / a rest) */
{
    if (lv.prog && pg_at >= 0 && pg_at < song.n) {   /* a step of a section (played, or tried while the song is
                                                * edited): as it was played (a step saved without its voicing: in the
                                                * octave of now) */
        const pg_step_t *st = &ST[pg_at];
        int b = st->b + (st->h ? 0 : 12 * lv.oct);
        if (pg_play() && lv.pbass >= 0)        /* the progression's held bass: where it was */
            b = lv.pnote + 12 * lv.oct;
        lv_place(st->m, st->r, b);
        return;
    }
    if (live_qr()) {
        lv_notes_qr();
        return;
    }
    const int lo = LV_LOW + lv.root + 12 * lv.oct;
    int b = lv.bass >= 0 ? LV_LOW + lv.bass + 12 * lv.oct : lo;
    if (b > lo)                                /* a bass set apart goes under the chord */
        b -= 12;
    lv_place((uint16_t)(1u << lv_third(lv.smods) | 1u << 7 | 1u << lv_ext(lv.smods) % 12), (5 + lv.root) % 12, b);
}
static void lv_send(void)                      /* the chord sounding to the drones, as Snap says */
{
    lv.rest_t = 0;
    lv_notes();
    dr_chord_go(1, lv.snap);
    lv.rest = 0;
}

static int pg_name(int g, int b, char *t)      /* step g's name (in ST) into t, over bass b (a pitch class; -1 its
                                                * own); the root it names (a pitch class) */
{
    const pg_step_t *st = &ST[g];
    return lv_qr_name_to(st->r, b >= 0 ? b : st->b % 12, (uint16_t)(lv_rot(st->m, 12 - st->r) | 1u << st->r), t);
}
static void pg_voicing(int g)                  /* step g's Height and Spread to the knobs (a step saved with them) */
{
    const pg_step_t *st = &ST[g];
    if (!st->h)
        return;
    lv.height = (int8_t)(st->h - 12 * lv.oct);
    lv.spread = (int8_t)(st->s < 0 ? 0 : st->s > LV_S_HI ? LV_S_HI : st->s);
}
/* THE HARMONISER (EDIT · LEAD: Harmony, Timing; P_HARM, P_HARM_WHEN): while the song plays, the chord moved to go
 * with the lead's note, a legato change. Its chords are the key's (the section's first step's root its tonic): the
 * tonic's major and minor chords and their neighbours', 22 of them, as below
 *   Clash     the step's chord as played; a note a semitone off one of its tones pulls the nearest upper voice to it,
 *             and a note of the chord (or one further off) brings the step's voicing back
 *   Contains  the note in the chord already: it stays. Else the key's chord holding it that moves the voices least
 *             (each semitone 10, the bass's too; a chord of four 8 more; the chord sounding 30 less)
 *   Next      ... each tone it shares with the next step's chord 20 less
 *   Pedal     ... the bass on the tonic, no chord with the tonic's flat second, nor its tritone but over its second
 * A note counts once it has settled (the newest held, no key pressed for HZ_SETTLE_MS) and, on the beat or two (the
 * arp's Tempo, or a MIDI clock), if it was played on one (within HZ_ON_MS after, HZ_EARLY_MS before); one played off
 * it counts at the next if still held, an eighth at least, so passing notes and mishit keys move nothing. A step
 * stepped to: its own chord, the held note counted again over it */
#define HZ_SETTLE_MS 80u
#define HZ_ON_MS 120.0f
#define HZ_EARLY_MS 40.0f
static const struct { uint8_t r; uint16_t m; } HZ_LIB[] = {   /* over the tonic: its root, its tones over it */
    {0, 0x091}, {0, 0x089}, {0, 0x489}, {0, 0x891}, {2, 0x089}, {2, 0x489}, {3, 0x091}, {3, 0x891}, {4, 0x089},
    {5, 0x091}, {5, 0x089}, {5, 0x891}, {7, 0x091}, {7, 0x089}, {7, 0x489}, {7, 0x4A1}, {8, 0x091}, {8, 0x891},
    {9, 0x089}, {9, 0x489}, {10, 0x091}, {10, 0x891}};
#define HZ_NLIB ((int)(sizeof HZ_LIB / sizeof HZ_LIB[0]))
static struct {
    uint32_t down;                             /* the last key pressed: when */
    uint32_t since;                            /* the note counted next: when it came */
    float b0, bl;                              /* ... the beat then; the beat at the last look */
    int8_t note;                               /* ... the note (MIDI), 0 none */
    uint8_t done;                              /* ... counted */
    int16_t base[4];                           /* the step's own notes, as lv.note */
} hz;
static int hz_has(uint16_t m, int r, int pc) { return m >> ((pc - r + 24) % 12) & 1u; }
static int hz_tonic(void)                      /* the key: the section's first step's root (a pitch class) */
{
    return sec0(lv.sec) < song.n ? ST[sec0(lv.sec)].r : lv.cr;
}
static int hz_bass(int pc)                     /* pc's note in the bass's octave (E2 .. E3 and the register) */
{
    const int lb = 40 + 12 * lv.oct;
    int b = lv_near(pc, lv.note[0]);
    while (b < lb)
        b += 12;
    while (b > lb + 12)
        b -= 12;
    return b;
}
static void hz_step(void)                      /* a step loaded: its notes Clash's, the held note to count again;
                                                * Pedal: over the tonic */
{
    int i;
    if (pg_play() && proj.par[P_HARM] - 1 == DR_HARM_PEDAL && lv.pbass < 0) {
        const int b = hz_bass(hz_tonic());
        if (b != lv.note[0]) {
            lv.note[0] = (int16_t)b;
            for (i = 1; i < 4; i++)
                while (lv.note[i] <= b)
                    lv.note[i] = (int16_t)(lv.note[i] + 12);
            lv_qr_name(lv.cr, b % 12, (uint16_t)(lv_rot(lv.cm, 12 - lv.cr) | 1u << lv.cr));
            dr_chord(0, lv.note[0] * 100, (lv.note[1] - lv.note[0]) * 100, 1);
            dr_chord(1, lv.note[2] * 100, (lv.note[3] - lv.note[2]) * 100, 1);
        }
    }
    for (i = 0; i < 4; i++)
        hz.base[i] = lv.note[i];
    hz.done = 0;
}
static int hz_fold(int note, int x)            /* note's pitch class nearest x */
{
    return lv_near(note % 12, x);
}
static void hz_sort(int *v)
{
    int i, j, t;
    for (i = 1; i < 3; i++)
        for (j = i; j > 0 && v[j] < v[j - 1]; j--) {
            t = v[j];
            v[j] = v[j - 1];
            v[j - 1] = t;
        }
}
static int hz_voice(uint16_t m, int r, const int *was, int lo, int hi, int *v)   /* the upper three of m (over r)
                                                * in lo .. hi nearest was (low to high), into v: its cost, -1 none */
{
    int c[24], n = 0, i, j, k, best = -1, x, third = -1, sev = -1, cnt = 0;
    for (i = 1; i < 12; i++)
        if (m >> i & 1u) {
            cnt++;
            if (i == 3 || i == 4 || i == 5)
                third = i;
            if (i == 10 || i == 11)
                sev = i;
        }
    for (x = lo; x <= hi && n < 24; x++)
        if (hz_has(m, r, x % 12))
            c[n++] = x;
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
            for (k = j + 1; k < n; k++) {
                const int a = c[i], b = c[j], d = c[k];
                int e, f, cost;
                if (b - a > 12 || d - b > 12 || d - a < 5)
                    continue;
                e = 1 << lv_rel(a, r) | 1 << lv_rel(b, r) | 1 << lv_rel(d, r);
                if ((third >= 0 && !(e >> third & 1)) || (cnt >= 3 && sev >= 0 && !(e >> sev & 1)))
                    continue;           /* (its third or fourth kept, a chord of four its seventh) */
                f = (e & 1) + (e >> 1 & 1) + (e >> 2 & 1) + (e >> 3 & 1) + (e >> 4 & 1) + (e >> 5 & 1) + (e >> 6 & 1) +
                    (e >> 7 & 1) + (e >> 8 & 1) + (e >> 9 & 1) + (e >> 10 & 1) + (e >> 11 & 1);
                cost = 10 * (lv_dist(a, was[0]) + lv_dist(b, was[1]) + lv_dist(d, was[2])) + (f < 3 ? 5 : 0);
                if (best < 0 || cost < best) {
                    best = cost;
                    v[0] = a;
                    v[1] = b;
                    v[2] = d;
                }
            }
    return best;
}
static void hz_send(int b, const int *v, uint16_t m, int r)   /* bass b, upper v (low to high): the chord, legato */
{
    const int old[3] = {lv.note[2], lv.note[1], lv.note[3]};
    if (lv.vx == 2)
        lv_secs(0);
    lv.vx = 0;
    lv_rank(old, v);                           /* (by rank, a note staying in its place) */
    lv.note[0] = (int16_t)b;
    lv.note[1] = lv.vu[1];
    lv.note[2] = lv.vu[0];
    lv.note[3] = lv.vu[2];
    if (m != lv.cm || r != lv.cr) {
        lv.cm = m;
        lv.cr = (uint8_t)r;
        lv_qr_name(r, b % 12, (uint16_t)(lv_rot(m, 12 - r) | 1u << r));
    }
    lv.top = (int8_t)v[2];
    dr_chord(0, lv.note[0] * 100, (lv.note[1] - lv.note[0]) * 100, 1);
    dr_chord(1, lv.note[2] * 100, (lv.note[3] - lv.note[2]) * 100, 1);
    dr_chord_go(1, lv.snap < DR_SNAP_LEGATO ? lv.snap : DR_SNAP_LEGATO);
}
static int pg_pos(int dir);
static void hz_count(int way, int note)        /* the lead's note counted: the chord as the way says */
{
    const int pc = note % 12, h = lv.height + 12 * lv.oct;
    int was[3] = {lv.note[1], lv.note[2], lv.note[3]}, v[3], i, best = -1, bb = 0, bv[3] = {0, 0, 0};
    int hi = note - 2, lo = h - 20, t, nx = -1;
    uint16_t bm = 0, nm = 0;
    uint8_t br = 0, nr = 0;
    hz_sort(was);
    if (way == DR_HARM_CLASH) {                /* the step's chord, one voice pulled to a clashing note */
        const int sr = pg_at >= 0 ? ST[pg_at].r : lv.cr;
        const uint16_t sm = pg_at >= 0 ? ST[pg_at].m : lv.cm;
        int u[3] = {hz.base[1], hz.base[2], hz.base[3]}, k = 0, d, near = 0;
        hz_sort(u);
        for (i = 0; i < 12; i++)
            if (sm >> i & 1u && ((sr + i - pc + 25) % 12 == 0 || (sr + i - pc + 23) % 12 == 0))
                near = 1;
        if (!hz_has(sm, sr, pc) && near) {
            for (i = 1, d = lv_dist(hz_fold(note, u[0]), u[0]); i < 3; i++)
                if (lv_dist(hz_fold(note, u[i]), u[i]) < d) {
                    d = lv_dist(hz_fold(note, u[i]), u[i]);
                    k = i;
                }
            u[k] = hz_fold(note, u[k]);
            hz_sort(u);
        }
        if (u[0] == was[0] && u[1] == was[1] && u[2] == was[2] && hz.base[0] == lv.note[0])
            return;
        hz_send(hz.base[0], u, sm, sr);
        return;
    }
    if (hz_has(lv.cm, lv.cr, pc))              /* the note in the chord: it stays */
        return;
    t = hz_tonic();
    if (way == DR_HARM_NEXT && (nx = pg_pos(1)) >= 0) {
        const pg_step_t *st = &ST[sec0((nx >> 8) & 15) + (nx & 255)];
        nm = st->m;
        nr = st->r;
    }
    hi = hi < h - 10 ? h - 10 : hi > h ? h : hi;
    if (lo <= lv.note[0])
        lo = lv.note[0] + 1;
    for (i = 0; i < HZ_NLIB; i++) {
        const int r = (t + HZ_LIB[i].r) % 12;
        const uint16_t m = HZ_LIB[i].m;
        int b, c, k;
        if (!hz_has(m, r, pc))
            continue;
        if (way == DR_HARM_PEDAL) {
            if (hz_has(m, r, t + 1) || (hz_has(m, r, t + 6) && HZ_LIB[i].r != 2))
                continue;
            b = hz_bass(t);
        } else
            b = hz_bass(r);
        if ((c = hz_voice(m, r, was, b + 1 > lo ? b + 1 : lo, hi > lo + 12 ? hi : lo + 12, v)) < 0)
            continue;
        c += (way == DR_HARM_PEDAL ? 0 : 10 * lv_dist(b, lv.note[0])) + (HZ_LIB[i].m >> 10 ? 8 : 0) -
             (m == lv.cm && r == lv.cr ? 30 : 0);
        if (nx >= 0)
            for (k = 0; k < 12; k++)
                c -= hz_has(m, r, k) && hz_has(nm, nr, k) ? 20 : 0;
        if (best < 0 || c < best) {
            best = c;
            bb = b;
            bm = m;
            br = (uint8_t)r;
            bv[0] = v[0];
            bv[1] = v[1];
            bv[2] = v[2];
        }
    }
    if (best >= 0)
        hz_send(bb, bv, bm, br);
}
static void hz_run(void)                       /* each frame, the song played: a lead note to count */
{
    const int way = proj.par[P_HARM] - 1, when = proj.par[P_HARM_WHEN];
    const uint32_t now = plat_ms();
    const float b = dr_beat_now, g = when == DR_HT_2BEATS ? 2.0f : 1.0f;
    const float ms = dr_ext_spb > 0.0f ? dr_ext_spb * (1000.0f / DR_SR) : 60000.0f / (float)lv.abpm;   /* a beat */
    int ok;
    if (!lv.nlead) {
        hz.note = 0;
        hz.bl = b;
        return;
    }
    if (lv.lnote != hz.note) {                 /* the newest held: a note to count */
        hz.note = lv.lnote;
        hz.since = now;
        hz.b0 = b;
        hz.done = 0;
    }
    ok = !hz.done && way >= 0 && way < DR_HARM_N && lv.root >= 0 && !lv.rest && now - hz.down >= HZ_SETTLE_MS;
    if (ok && when != DR_HT_SETTLED) {
        const float x = (hz.b0 - (float)(int)(hz.b0 / g) * g) * ms;   /* (how far after its beat it came, ms) */
        const int on = x < HZ_ON_MS || x > g * ms - HZ_EARLY_MS;
        const int cross = (int)(b / g) != (int)(hz.bl / g);
        ok = on || (cross && (float)(now - hz.since) >= 0.5f * ms);
    }
    hz.bl = b;
    if (!ok)
        return;
    hz.done = 1;
    hz_count(way, hz.note);
}
static void pg_load(int g)                     /* step g (in ST) as the chord (its notes sent, not yet taken up) */
{
    char t[24];
    lv.croot = (uint8_t)pg_name(g, -1, t);
    lv.root = (int8_t)((ST[g].r + 7) % 12);    /* (its root's key, F3 .. E4) */
    lv.bass = lv.pbass;
    pg_voicing(g);
    pg_at = (int16_t)g;
    lv_notes();
    hz_step();
}
/* WHERE THE SONG GOES: a place as one number, ((the song's place + 1) * 16 + section) * 256 + step. With places in the
 * song, the last step of one goes on to the first of the next (an empty section skipped; from the last, round to
 * the first); with none, round the section played */
#define POS(si, s, i) ((((si) + 1) * 16 + (s)) * 256 + (i))
#define POS_SEC(pos) ((pos) >> 8 & 15)
#define POS_STEP(pos) ((pos) & 255)
static int pg_song_at(int s)                   /* the song's first place of section s, -1 none */
{
    int i;
    for (i = 0; i < song.nplace; i++)
        if ((song.place[i] & SONG_SEC) == (unsigned)s)
            return i;
    return -1;
}
static int pg_pos(int dir)                     /* the step after (dir 1) or before (-1) the one played, -1 none */
{
    const int ns = song.nplace, n = PG_N;
    int si = lv.si, i, k;
    if (n && lv.step >= 0 && lv.step + dir >= 0 && lv.step + dir < n)
        return POS(si, lv.sec, lv.step + dir);
    if (!ns)
        return n ? POS(-1, lv.sec, lv.step < 0 || dir > 0 ? 0 : n - 1) : -1;
    if (si < 0 || si >= ns || (song.place[si] & SONG_SEC) != lv.sec) {   /* (not on the song's way: from the start) */
        si = -1;
        dir = 1;
    }
    for (k = 0; k < ns; k++) {
        si = ((si < 0 ? -1 : si) + dir + ns) % ns;
        i = song.place[si] & SONG_SEC;
        if (song.secn[i])
            return POS(si, i, dir > 0 ? 0 : song.secn[i] - 1);
    }
    return -1;
}
static void pg_place(int pos)                  /* the song at place pos (the screen's: what plays) */
{
    lv.si = (int16_t)((pos >> 12) - 1);
    lv.sec = (uint8_t)POS_SEC(pos);
    lv.step = (int16_t)POS_STEP(pos);
}
static void pg_go(int pos)                     /* the step at pos in */
{
    lv.rest_t = 0;                             /* (a rest to come: never; the change legato, as Snap says) */
    pg_place(pos);
    pg_load(SG(lv.step));
    dr_chord_go(1, lv.snap);
    lv.rest = 0;
}
static int live_prog(void) { return lv.prog ? 1 + lv.edit + 4 * lv.sec : 0; }   /* (the header's: what it says) */
static void live_title(char *t)                /* the song's header: "SONG A", "EDIT A", "EDIT SONG" */
{
    scopy(t, lv.edit == 2 ? "EDIT SONG" : lv.edit ? "EDIT A" : "SONG A");
    if (lv.edit != 2)
        lv_end(t)[-1] = (char)('A' + lv.sec);
}
static void pg_rest(int pos)                   /* released, the drones moving to the notes of the step at pos */
{
    int16_t was[4];
    int i;
    if (lv.root < 0 || lv.rest)
        return;
    for (i = 0; i < 4; i++)
        was[i] = lv.note[i];
    pg_load(sec0(POS_SEC(pos)) + POS_STEP(pos));
    for (i = 0; i < 4; i++)                    /* (the screen still shows the chord resting) */
        lv.note[i] = was[i];
    dr_chord_rest(lv.snap, lv.pbass >= 0);     /* (a held bass sounds on through it) */
    lv.rest = 1;
}
/* a key's rest a moment late, PG_TAP_MS: a quick tap (REST) or a quick lift and press again (HOLD) goes straight on
 * to the next chord, a legato change as Snap says, not a release and a new attack */
#define PG_TAP_MS 150u
static void pg_rest_soon(int pos)
{
    lv.rest_to = pos;
    lv.rest_t = plat_ms() + PG_TAP_MS;
    if (!lv.rest_t)
        lv.rest_t = 1;
}
static void pg_jump(int s)                     /* SEL + a key, F4 .. E5: section s (its first step) */
{
    char t[16];
    lv.sec = (uint8_t)s;
    lv.si = (int16_t)pg_song_at(s);
    lv.to = -1;
    scopy(t, "SECTION ");
    t[8] = (char)('A' + s);
    t[9] = 0;
    if (!PG_N) {
        lv.step = -1;
        say(t, "EMPTY");
        return;
    }
    say(t, 0);
    pg_go(POS(lv.si, s, 0));
}
static void pg_lead(uint32_t keys, uint32_t ch)   /* the lead: one note, the last key pressed of those held */
{
    int k, i, j;
    for (k = PG_LEAD0; k < PG_LEAD0 + PG_NLEAD; k++) {
        if (!(ch >> k & 1u))
            continue;
        for (i = j = 0; i < lv.nlead; i++)     /* (out of the list, pressed or let go) */
            if (lv.lead[i] != k)
                lv.lead[j++] = lv.lead[i];
        lv.nlead = (uint8_t)j;
        if (keys >> k & 1u) {
            lv.lead[lv.nlead++] = (int8_t)k;
            hz.down = plat_ms();
        }
    }
    if (lv.nlead) {
        lv.lnote = (int8_t)(53 + lv.lead[lv.nlead - 1] + 12 * lv.loct);
        dr_lead(lv.lnote * 100, 1);
    } else if (lv.lnote)
        dr_lead(lv.lnote * 100, 0);
}
static void pg_freeze(int on)
{
    if (lv.frz != on)
        dr_rev_freeze(lv.frz = (uint8_t)on);
}
static int pg_drum_level(void)                 /* the stroke the drum's key would give now, 0 .. 100 */
{
    const uint32_t ms = plat_ms() - lv.dt;
    const int from = 25 + lv.dpress * 50 / 127;
    return from + (int)((uint32_t)(100 - from) * (ms < PG_DRUM_MS ? ms : PG_DRUM_MS) / PG_DRUM_MS);
}
static void pg_drum(int down)
{
    if (down) {
        lv.dt = plat_ms();
        lv.dpress = 0;
    } else if (lv.dheld)                       /* the bass's note, F#1 .. F2 (no chord yet: the section's first) */
        dr_drum(pg_drum_level(), 30 + ((lv.root >= 0 ? lv.note[0] : hz_tonic()) + 120 - 30) % 12);
    lv.dheld = (uint8_t)down;
}
static void pg_lead_off(void)                  /* the page left: the lead let go, a drum not struck */
{
    lv.dheld = 0;
    lv.nlead = 0;
    if (lv.lnote)
        dr_lead(lv.lnote * 100, 0);
}
#define SEC_K0 12                              /* F4 .. E5: the sections, A .. L */
static void pg_keys(uint32_t keys, uint32_t ch)
{
    int k;
    const int bass = (ch & keys) >> LV_BASS_K & 1u && ui.btn >> B_SEL & 1u;
    if (bass) {
        ui.btn_used |= 1u << B_SEL;
        ch &= ~(1u << LV_BASS_K);              /* (not a lead note) */
    }
    for (k = 0; k < SEC_N && (ui.btn >> B_SEL & 1u); k++)   /* SEL + F4 .. E5: to a section */
        if (ch >> (SEC_K0 + k) & 1u) {
            ch &= ~(1u << (SEC_K0 + k));           /* (not a lead note) */
            if (keys >> (SEC_K0 + k) & 1u) {
                ui.btn_used |= 1u << B_SEL;
                pg_jump(k);
            }
        }
    if (ch >> PG_FREEZE & 1u)
        pg_freeze((int)(keys >> PG_FREEZE & 1u));
    if (ch >> PG_DRUM & 1u)
        pg_drum((int)(keys >> PG_DRUM & 1u));
    if (ch & (((1u << PG_NLEAD) - 1u) << PG_LEAD0))
        pg_lead(keys, ch);
    if (bass) {                                /* SEL + G5: the bass sounding held under the next chords, or let go */
        if (lv.pbass >= 0) {
            const int was = lv.bass;
            lv.pbass = lv.bass = -1;
            if (lv.root >= 0 && !lv.rest && was >= 0 && was != lv.root)
                lv_send();                     /* (under a chord of another root: back on its own) */
        } else if (lv.root >= 0) {
            lv.pbass = lv.bass = lv.bass >= 0 ? lv.bass : lv.root;   /* (sounding already: nothing to send) */
            lv.pnote = (int16_t)(lv.note[0] - 12 * lv.oct);
        }
    }
    for (k = PG_NEXT; k <= PG_PREV; k++) {
        const int dir = k == PG_NEXT ? 1 : -1;
        if (!(ch >> k & 1u))
            continue;
        if (keys >> k & 1u) {                  /* the press */
            if (ui.btn >> B_SEL & 1u) {        /* SEL + F3: the way */
                ui.btn_used |= 1u << B_SEL;
                if (k == PG_NEXT) {
                    lv.hold ^= 1u;
                    say("SONG", lv.hold ? "HOLD TO PLAY" : "HOLD TO REST");
                }
                continue;
            }
            lv.to = (int32_t)pg_pos(dir);
            if (lv.to < 0)                     /* no steps yet: SAVE them on the Live page */
                continue;
            if (lv.hold)
                pg_go(lv.to);
            else
                pg_rest_soon(lv.to);
        } else if (lv.to >= 0) {               /* let go */
            if (lv.hold) {
                lv.to = (int32_t)pg_pos(dir);
                if (lv.to >= 0)
                    pg_rest_soon(lv.to);
                lv.to = -1;
            } else {
                pg_go(lv.to);
                lv.to = -1;
            }
        }
    }
}

/* WRITING THE SONG, as it is played:
 *   on the Live page  SAVE (a tap) keeps the chord sounding as the next step of the section played, after its last
 *   on the song       EDIT: the section's steps edited. The keys play chords as on the Live page; SELECT goes from
 *                     step to step (each heard as it was played) and on to a new one after the last; SAVE keeps the
 *                     chord sounding there and goes on to the next; SEL + SAVE takes the step out; EDIT again: done
 *                     SEL + EDIT: the song's order edited. A key, F4 .. E5, tries a section (A .. L: its first
 *                     chord heard); SELECT goes from place to place (each heard) and on to a new one after the last;
 *                     SAVE puts the section tried there and goes on; SEL + SAVE takes the place out; F3 a stop after
 *                     the place (or the last), or not; EDIT again: done
 * A step keeps its chord as voiced: its notes' pitch classes, its bass, and Height and Spread as they were. Played,
 * it sets those knobs; turned, they change it while it sounds (not the step). SAVE held: the project, as anywhere */
static void pg_keep(pg_step_t *st)             /* the chord sounding, as a step */
{
    st->m = lv.cm;
    st->r = lv.cr;
    st->b = (int8_t)lv.note[0];
    st->h = (int8_t)(lv.height + 12 * lv.oct);
    st->s = lv.spread;
}
static void pg_said(const char *a, int n, const char *b)   /* "STEP 3" + b */
{
    char t[16];
    scopy(t, a);
    itoa_u((uint32_t)n, lv_end(t));
    say(t, b);
}
static int pg_ins(int i)                       /* a new step i in the section (in ST; the rest moved on): 0 if full */
{
    const int g = SG(i);
    int k;
    if (song.n >= PG_MAX) {
        say("NO ROOM", "240 STEPS IN ALL");
        return 0;
    }
    for (k = song.n; k > g; k--)
        ST[k] = ST[k - 1];
    song.n++;
    song.secn[lv.sec]++;
    return 1;
}
static void pg_del(int i)                      /* step i of the section out */
{
    int k;
    for (k = SG(i); k < song.n - 1; k++)
        ST[k] = ST[k + 1];
    song.n--;
    song.secn[lv.sec]--;
}
static int pg_save(void)                       /* SAVE tapped on the Live page: the chord kept as the next step */
{
    if (lv.root < 0) {
        say("NO CHORD", "PLAY ONE, THEN SAVE");
        return 1;
    }
    if (!pg_ins(PG_N))
        return 1;
    pg_keep(&PG[PG_N - 1]);
    {
        char t[16];
        scopy(t, "STEP ");
        t[5] = (char)('A' + lv.sec);
        itoa_u((uint32_t)PG_N, t + 6);
        say(t, "SAVED");
    }
    mark_dirty();
    return 1;
}
static void pg_edit_save(int cut)              /* the steps edited, SAVE: the chord kept at the step (SEL: taken out) */
{
    if (cut) {
        if (lv.cur >= PG_N)
            return;
        pg_del(lv.cur);
        pg_said("STEP ", lv.cur + 1, "TAKEN OUT");
        pg_at = -1;
    } else {
        if (lv.root < 0) {
            say("NO CHORD", "PLAY ONE, THEN SAVE");
            return;
        }
        if (lv.cur >= PG_N && !pg_ins(lv.cur))
            return;
        pg_keep(&PG[lv.cur]);
        pg_said("STEP ", lv.cur + 1, "SAVED");
        pg_at = (int16_t)SG(lv.cur);
        if (lv.cur < PG_N)
            lv.cur++;
    }
    mark_dirty();
}
static void sg_try(int s)                      /* the song's order edited: section s tried (its first chord heard) */
{
    lv.pick = (uint8_t)s;
    if (!song.secn[s])
        return;
    lv.sec = (uint8_t)s;
    pg_load(sec0(s));
    dr_chord_go(1, lv.snap);
    lv.rest = 0;
}
static void sg_save(int cut)                   /* the song's order edited, SAVE: the section tried at the place (SEL:
                                                * the place taken out) */
{
    uint8_t *sg = song.place;
    int k;
    const int ns = song.nplace;
    if (cut) {
        if (lv.cur >= ns)
            return;
        for (k = lv.cur; k < ns - 1; k++)
            sg[k] = sg[k + 1];
        song.nplace--;
        pg_said("PLACE ", lv.cur + 1, "TAKEN OUT");
    } else {
        if (lv.cur >= ns && ns >= SONG_MAX) {
            say("NO ROOM", "128 PLACES");
            return;
        }
        if (lv.cur >= ns)
            song.nplace++;
        sg[lv.cur] = (uint8_t)((lv.cur < ns ? sg[lv.cur] & SONG_STOP : 0u) | lv.pick);
        pg_said("PLACE ", lv.cur + 1, "SAVED");
        if (lv.cur < song.nplace)
            lv.cur++;
    }
    mark_dirty();
}
static void sg_stop(void)                      /* F3, the song's order edited: a stop after the place (or the last) */
{
    const int i = lv.cur < song.nplace ? lv.cur : song.nplace - 1;
    if (i < 0)
        return;
    song.place[i] ^= SONG_STOP;
    pg_said("PLACE ", i + 1, song.place[i] & SONG_STOP ? "A STOP AFTER IT" : "NO STOP");
    mark_dirty();
}
static void sg_keys(uint32_t keys, uint32_t ch)   /* the song's order edited: the keys */
{
    const uint32_t dn = ch & keys;
    int k;
    for (k = 0; k < SEC_N; k++)
        if (dn >> (SEC_K0 + k) & 1u)
            sg_try(k);
    if (dn >> PG_NEXT & 1u)
        sg_stop();
}
static void pg_cursor(int32_t e)               /* SELECT, the song edited: the next or previous step or place, heard */
{
    const int n = lv.edit == 2 ? song.nplace : PG_N;
    int v = lv.cur + (e > 0 ? 1 : -1);
    v = v < 0 ? 0 : v > n ? n : v;
    if (v == lv.cur)
        return;
    lv.cur = (int16_t)v;
    if (lv.edit == 2) {
        if (v < n)
            sg_try(song.place[v] & SONG_SEC);
    } else if (v < n) {
        pg_load(SG(v));
        dr_chord_go(1, lv.snap);
        lv.rest = 0;
    }
}
static void pg_edit_end(void)                  /* the song edited: done (the step or place there played) */
{
    if (lv.edit == 2) {
        lv.si = (int16_t)(lv.cur < song.nplace ? lv.cur : song.nplace - 1);
        lv.sec = lv.si >= 0 ? (uint8_t)(song.place[lv.si] & SONG_SEC) : lv.pick;
        lv.cur = 0;
    }
    lv.edit = 0;
    lv.step = (int16_t)(lv.cur < PG_N ? lv.cur : PG_N - 1);
    lv.to = -1;
    if (lv.step >= 0 && lv.root >= 0)
        pg_go(POS(lv.si, lv.sec, lv.step));
}
static void live_edit(void)                    /* EDIT on the song: a section's steps edited (SEL: the song's order),
                                                * or done */
{
    const int order = (int)(ui.btn >> B_SEL & 1u);
    if (!lv.prog)
        return;
    if (lv.edit) {
        pg_edit_end();
        say("SONG", lv.hold ? "HOLD TO PLAY" : "HOLD TO REST");
        return;
    }
    if (order)
        ui.btn_used |= 1u << B_SEL;
    pg_lead_off();
    lv.edit = (uint8_t)(order ? 2 : 1);
    if (order) {
        lv.cur = (int16_t)(lv.si >= 0 ? lv.si : song.nplace);
        lv.pick = lv.sec;
        say("EDIT THE SONG", "F4-E5: A SECTION; SAVE");
        return;
    }
    lv.cur = (int16_t)(lv.step >= 0 && lv.step < PG_N ? lv.step : PG_N);
    lv.bass_arm = 0;
    if (lv.mode == LV_R)
        lv.rkeys = lv.root >= 0 ? 1u << lv.root : 0u;
    say("EDIT SECTION", "PLAY, THEN SAVE");
}
static int live_save(int sel)                  /* SAVE let go on the Live pages (a tap): 1 if it was theirs */
{
    sel |= lv.save_sel;
    if (plat_ms() - lv.save_t >= HOLD_MS)      /* (held: the project) */
        return 0;
    if (lv.edit == 2) {
        sg_save(sel);
        return 1;
    }
    if (lv.edit) {
        pg_edit_save(sel);
        return 1;
    }
    if (sel || lv.prog)
        return 0;
    return pg_save();
}
static void pg_demo(void)                      /* the song as at the start: the demo's chords in A, voiced by the knobs */
{
    int i;
    memset(&song, 0, sizeof song);
    song.magic = SONG_MAGIC;
    song.format = SONG_FORMAT;
    song.n = song.secn[0] = PG_NDEMO;
    for (i = 0; i < PG_NDEMO; i++) {
        const uint8_t m = PG_DEMO[i].mods;
        ST[i].m = (uint16_t)(1u << lv_third(m) | 1u << 7 | 1u << lv_ext(m) % 12);
        ST[i].r = (uint8_t)((5 + PG_DEMO[i].root) % 12);
        ST[i].b = (int8_t)(LV_LOW + PG_DEMO[i].root);
    }
}

/* THE KNOBS' PAGES (SELECT on the Live page and the progression; the keys and the chord on screen stay as they are):
 *   1 PLAY     Dark-Bright, Thickness, Motion, Space (the live macros)
 *   2 CHORDS   Snap, Height (the top note), Spread (how far down the others reach), the chords' Keys P / Q / R (on the
 *              progression its Way, REST / HOLD)
 *   3 ARP      Tempo, Division, Pattern, Length (as ARP held, from any page)
 *   4 LEAD     the lead's Sound (the Preset's, or Swell, Glass, Reed whatever the Preset), Glide, Vibrato, Press
 *              (how much the key's pressure opens the filter and deepens the vibrato)
 *   5 MIX      the drones', the pad's, the lead's and the arp's levels, each in dB over its own (0 as the sound has
 *              it), down to off
 *   6 DRUMS    the big drums' Level (dB), Tune (semitones from the chord's bass), Length, Hall (their own)
 *   7 STROKE   ... and their stroke: Beater (soft .. hard), Bend (how far a hard one falls), Drive, Vary (how much one
 *              differs from the next, the answers too). Both: 0 the drums as made
 * SELECT stops at either end (a quick turn left: PLAY); HOME on another page back to PLAY. The page is the Live
 * page's and the progression's both */
enum { KP_PLAY, KP_CHORDS, KP_ARP, KP_LEAD, KP_MIX, KP_DRUMS, KP_STROKE, KP_N };
static const char *const KP_NAME[KP_N] = {"PLAY", "CHORDS", "ARP", "LEAD", "MIX", "DRUMS", "STROKE"};
static int live_page(void) { return lv.page; }
static const char *live_page_name(void) { return KP_NAME[lv.page]; }
static int live_npage(void) { return KP_N; }
static void pg_cursor(int32_t e);
static void live_page_turn(int32_t e)          /* SELECT on the page (the steps edited: the step) */
{
    int v = (int)lv.page + (e > 0 ? 1 : -1);
    if (lv.edit) {
        pg_cursor(e);
        return;
    }
    v = v < 0 ? 0 : v >= KP_N ? KP_N - 1 : v;
    if (v == lv.page)
        return;
    lv.page = (uint8_t)v;
    ui.sig[0] = ui.sig[2] = 0;                 /* (the header and the cards anew) */
}

static void live_home(void)                    /* HOME: back to the Live page as it was, and on it the other */
{
    grid_leave();
    if (ui.view == V_LIVE && lv.page != KP_PLAY) {   /* another page: back to PLAY */
        lv.page = KP_PLAY;
        return;
    }
    lv.to = -1;
    pg_lead_off();
    if (lv.edit)                               /* (the steps edited: done) */
        pg_edit_end();
    if (ui.view == V_LIVE)
        lv.prog ^= 1u;
    else
        set_view(V_LIVE);
    if (lv.prog)
        say("SONG", lv.hold ? "HOLD TO PLAY" : "HOLD TO REST");
    else
        say("LIVE", "CHORDS ON THE KEYS");
}

static void live_keys(uint32_t keys, uint32_t ch)   /* the keys, on the press */
{
    const uint32_t dn = ch & keys;
    int k;
    if (pg_play()) {
        pg_keys(keys, ch);
        return;
    }
    if (lv.edit == 2) {
        sg_keys(keys, ch);
        return;
    }
    if (dn & (lv.mode == LV_R ? LV_ALL : lv.mode == LV_Q ? 0xFFFu | LV_ZQ : 0xFFFu))
        pg_at = -1;                            /* (a chord played: no step's) */
    if (lv.mode == LV_R) {                     /* R: the keys held together the chord */
        const uint32_t up = ch & ~keys & LV_ALL;
        if (up) {                              /* let go: a tap of a key already in the chord takes it out, unless
                                                * another key was let go while it was held (the hand moved on) */
            const uint32_t out = up & lv.rtap & lv.rkeys;
            lv.rtap &= ~up & ~(keys & LV_ALL);
            if (out && lv.root >= 0) {
                lv.rkeys &= ~out;
                if (lv.rkeys) {
                    lv.root = (int8_t)(lv_low(lv.rkeys) % 12);
                    lv_send();
                } else {
                    lv.root = -1;
                    dr_chord_go(0, lv.snap);
                }
            }
        }
        if (!(dn & LV_ALL))
            return;
        if (ui.btn >> B_SEL & 1u) {            /* SEL + a key: the chord let go */
            ui.btn_used |= 1u << B_SEL;
            if (lv.root >= 0) {
                lv.root = -1;
                dr_chord_go(0, lv.snap);
            }
            return;
        }
        if ((keys ^ ch) & LV_ALL & ~up) {      /* other keys held: added, or one in the chord marked (a tap takes
                                                * it out) */
            lv.rtap |= dn & LV_ALL & lv.rkeys;
            if (!(dn & LV_ALL & ~lv.rkeys))
                return;
            lv.rkeys |= dn & LV_ALL;
        } else {                               /* the first after letting go of all: a new chord */
            lv.rkeys = dn & LV_ALL;
            lv.rtap = 0;
        }
        lv.root = (int8_t)(lv_low(lv.rkeys) % 12);
        lv_send();
        return;
    }
    if (lv.mode == LV_Q && (dn & LV_ZQ)) {     /* Q: the right hand's shape */
        uint16_t m = 0;
        for (k = 12; k < 26; k++)
            if (dn >> k & 1u)
                m |= (uint16_t)(1u << (5 + k) % 12);
        lv.shape = ((keys ^ ch) & LV_ZQ) ? (uint16_t)(lv.shape | m) : m;
        if (lv.root >= 0)
            lv_send();
    }
    for (k = 0; k < LV_NROOT; k++) {
        if (!(dn >> k & 1u))
            continue;
        if (ui.btn >> B_SEL & 1u) {             /* SEL + the lit root: the chord let go */
            ui.btn_used |= 1u << B_SEL;
            if (k == lv.root) {
                lv.root = -1;
                dr_chord_go(0, lv.snap);
            }
            continue;
        }
        if (lv.mode == LV_Q) {                 /* Q: the root and bass, the bass alone, or the root alone */
            const int to = lv.lh;
            if (to == 1) {                     /* the bass, the chord's root held (none yet: both) */
                lv.bass = (int8_t)k;
                if (lv.root < 0)
                    lv.root = (int8_t)k;
            } else if (to == 2) {              /* the root, the bass held */
                if (lv.bass < 0)
                    lv.bass = lv.root >= 0 ? lv.root : (int8_t)k;
                lv.root = (int8_t)k;
            } else {
                lv.root = (int8_t)k;
                lv.bass = -1;
            }
        } else if (lv.bass_arm) {              /* Bass armed: this key the bass */
            lv.bass = (int8_t)k;
            lv.bass_arm = 0;
            if (lv.root < 0) {
                lv.root = (int8_t)k;
                lv.smods = lv.mods;
            }
        } else {
            lv.root = (int8_t)k;
            lv.smods = lv.mods;
        }
        lv_send();
    }
    for (k = 0; k < LM_N && lv.mode == LV_P; k++) {
        if (!(dn >> LV_MOD_K[k] & 1u))
            continue;
        lv.mods ^= (uint8_t)(1u << k);
        if (lv.mods >> k & 1u) {               /* the pairs that exclude each other */
            if (k == LM_SUS2 || k == LM_SUS4)
                lv.mods &= (uint8_t)~(1u << (k == LM_SUS2 ? LM_SUS4 : LM_SUS2));
            if (k == LM_7 || k == LM_MAJ7)
                lv.mods &= (uint8_t)~(1u << (k == LM_7 ? LM_MAJ7 : LM_7));
        }
    }
    if ((dn >> LV_BASS_K & 1u) && lv.mode != LV_Q) {
        if (lv.bass >= 0) {                    /* the lit Bass: let go, the bass the root again */
            lv.bass = -1;
            lv.bass_arm = 0;
            if (lv.root >= 0)
                lv_send();
        } else
            lv.bass_arm = (uint8_t)!lv.bass_arm;
    }
}

static int live_oct_lit(int up)                /* OCT's lights on the page: Q the left hand's (OCT- the bass alone, OCT+
                                                * the root alone); else the octave, the lead's on the progression (OCT-
                                                * lit an octave down, OCT+ up, both dark as the keys) */
{
    const int o = pg_play() ? lv.loct : lv.oct;
    if (live_q())
        return lv.lh == (up ? 2 : 1);
    return up ? o > 0 : o < 0;
}
static void live_oct(int up)                   /* OCT- / OCT+ on the page: the register; Q: the left hand's; the
                                                * progression: the lead's */
{
    if (pg_play()) {
        const int o = lv.loct + (up ? 1 : -1);
        if (o < -1 || o > 1)
            return;
        lv.loct = (int8_t)o;
        say("LEAD", o > 0 ? "AN OCTAVE UP" : o < 0 ? "AN OCTAVE DOWN" : "AS THE KEYS");
        if (lv.nlead)
            pg_lead(0, 0);                     /* (the note held, there now: a glide) */
        return;
    }
    if (live_q()) {                            /* the bass alone (OCT-), the root alone (OCT+), the lit one: both */
        lv.lh = (uint8_t)(lv.lh == (up ? 2 : 1) ? 0 : up ? 2 : 1);
        say("LEFT HAND", lv.lh == 1 ? "THE BASS ALONE" : lv.lh == 2 ? "THE ROOT ALONE" : "ROOT AND BASS");
        return;
    }
    const int o = lv.oct + (up ? 1 : -1);
    if (o < -1 || o > 1)
        return;
    lv.oct = (int8_t)o;
    if (lv.root >= 0 && !lv.rest)
        lv_send();
}

static int live_snap(int32_t e)                /* Snap (CHORDS' KNOB 1); 1: the top bar says it */
{
    int v;
    if (ui.btn >> B_SEL & 1u) {                /* SEL held: Dip, the drones' level through a change's glide */
        ui.btn_used |= 1u << B_SEL;
        v = (int)lv.dip + (int)e * 5;
        lv.dip = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
        dr_chord_dip(lv.dip);
        scopy(ui.glab[0], "DIP");
        itoa_u(lv.dip, ui.glab[1]);
        scat(ui.glab[1], "%");
        ui.glab_until = plat_ms() + 1500u;
        ui.act_t = plat_ms();
        return 1;
    }
    v = (int)lv.snap + (int)e * 5;
    lv.snap = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
    scopy(ui.glab[0], lv.snap < DR_SNAP_LEGATO ? "SNAP: WASH" : lv.snap < DR_SNAP_PAD ? "SNAP: LEGATO" : "SNAP: PAD");
    itoa_u(lv.snap, ui.glab[1]);
    ui.glab_until = plat_ms() + 1500u;
    ui.act_t = plat_ms();
    return 0;
}

#define LV_NPRESET 16                           /* the PRESET encoder's: every Preset (two banks of NPLAY) */
static void live_preset(int32_t e)             /* PRESETS on the page: the next or previous Preset */
{
    const int at = ui.scene_at < 0 || ui.scene_at >= NPLAY ? -1
                   : proj.bank == BANK_PRESETS ? ui.scene_at : proj.bank == BANK_PRESETS2 ? NPLAY + ui.scene_at : -1;
    int n = at >= 0 ? at : lv.preset;
    char *q = ui.glab[1];
    n += e > 0 ? 1 : -1;
    n = n < 0 ? 0 : n >= LV_NPRESET ? LV_NPRESET - 1 : n;
    if (n != lv.preset || at != n)
        preset_go(n);
    lv.preset = (uint8_t)n;
    scopy(ui.glab[0], "PRESET");
    *q++ = 'P';
    itoa_u((uint32_t)n + 1u, q);
    while (*q)
        q++;
    *q++ = ' ';
    scopy(q, preset_name(n));
    ui.glab_until = plat_ms() + 1500u;
    ui.act_t = plat_ms();
}

static const char *const ARP_DIV_NAME[DR_ARP_NDIV] = {"1/4", "1/8", "1/8T", "1/16"};
static const char *const ARP_KIND_NAME[DR_ARP_NKIND] = {   /* (with " 2 OCT" or " 2 LOW": 15 at most) */
    "UP", "DOWN", "UP-DOWN", "UP-DOWN+", "RANDOM", "WALK", "THIRDS UP", "THIRDS DN", "THIRDS UD", "THIRDS DU",
    "CASCADE", "CASC. UP", "CASC. U-D", "ALBERTI", "CONVERGE", "DIVERGE", "TOP PEDAL", "LOW PEDAL", "CHORD"};
static const char *const ARP_OCT_NAME[DR_ARP_NOCT] = {"", " 2 OCT", " 2 LOW"};
static void live_arp(void)                     /* ARP tapped on the page: the arp on / off */
{
    lv.arp ^= 1u;
    dr_arp(lv.arp);
    scopy(ui.glab[0], "ARP");
    scopy(ui.glab[1], lv.arp ? "ON" : "OFF");
    ui.glab_until = plat_ms() + 1500u;
    ui.act_t = plat_ms();
}
static int live_arp_on(void) { return lv.arp; }
static void live_arp_knob(int i, int32_t e)    /* ARP held, a knob: Tempo, Division, Pattern, Length */
{
    char *q = ui.glab[1];
    int v;
    switch (i) {
    case 0:
        v = (int)lv.abpm + (int)e;
        lv.abpm = (uint8_t)(v < DR_ARP_BPM_MIN ? DR_ARP_BPM_MIN : v > DR_ARP_BPM_MAX ? DR_ARP_BPM_MAX : v);
        dr_arp_set(0, lv.abpm);
        scopy(ui.glab[0], "ARP TEMPO");
        if (dr_ext_spb > 0.0f)
            scopy(q, "MIDI CLOCK");
        else {
            itoa_u(lv.abpm, q);
            while (*q)
                q++;
            scopy(q, " BPM");
        }
        break;
    case 1:
        v = (int)lv.adiv + (e > 0 ? 1 : -1);
        lv.adiv = (uint8_t)(v < 0 ? 0 : v >= DR_ARP_NDIV ? DR_ARP_NDIV - 1 : v);
        dr_arp_set(1, lv.adiv);
        scopy(ui.glab[0], "ARP DIVISION");
        scopy(q, ARP_DIV_NAME[lv.adiv]);
        break;
    case 2:
        v = (int)lv.apat + (e > 0 ? 1 : -1);
        lv.apat = (uint8_t)(v < 0 ? 0 : v >= DR_ARP_NPAT ? DR_ARP_NPAT - 1 : v);
        dr_arp_set(2, lv.apat);
        scopy(ui.glab[0], "ARP PATTERN");
        scopy(q, ARP_KIND_NAME[lv.apat / DR_ARP_NOCT]);
        while (*q)
            q++;
        scopy(q, ARP_OCT_NAME[lv.apat % DR_ARP_NOCT]);
        break;
    default:
        v = (int)lv.alen + (int)e * 2;
        lv.alen = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
        dr_arp_set(3, lv.alen);
        scopy(ui.glab[0], "ARP LENGTH");
        itoa_u(lv.alen, q);
        break;
    }
    ui.glab_until = plat_ms() + 1500u;
    ui.act_t = plat_ms();
}

static void live_mode_step(int dir)           /* the chords' Keys: P, Q, R in turn (dir 1) or back (-1); the chord kept */
{
    static const char *const SAY[LV_NMODE] = {"ROOTS + MODIFIERS", "ROOT + SHAPE", "WHOLE KEYBOARD"};
    char t[8];
    if (pg_play())
        return;
    if (lv.mode == LV_R && lv.root >= 0)       /* the bass's key, as a root */
        lv.root = (int8_t)(lv_low(lv.rkeys) % 12);
    lv.mode = (uint8_t)((lv.mode + LV_NMODE + dir) % LV_NMODE);
    lv.bass_arm = 0;
    if (lv.mode == LV_R) {
        lv.bass = -1;
        lv.rkeys = lv.root >= 0 ? 1u << lv.root : 0u;
    }
    if (lv.root >= 0 && !lv.rest)
        lv_send();
    scopy(t, "LIVE ");
    t[5] = (char)('P' + lv.mode);
    t[6] = 0;
    say(t, SAY[lv.mode]);
}

static void live_sel(void) { live_mode_step(1); }   /* SEL (a tap) on the chords: the next Keys */

static void lv_way(int hold)                   /* the progression's way: 0 REST, 1 HOLD */
{
    lv.hold = (uint8_t)hold;
    say("SONG", lv.hold ? "HOLD TO PLAY" : "HOLD TO REST");
}
/* THE LEAD PAGE: the lead's Sound (the Preset's kind, or one chosen whatever the Preset), Glide, Vibrato, Press */
#define LV_MIX_OFF 31                          /* the Mix page: -31 dB is off */
#define LV_GLIDE_HI 100                        /* Glide: up to 1 s, in 10 ms */
static const char *const LEAD_NAME[DR_LEAD_KINDS] = {"Swell", "Glass", "Reed"};
static void live_lead_kind(int k)              /* a Preset's lead kind (-1: not a Preset's, the last one stays) */
{
    if (k >= 0 && k < DR_LEAD_KINDS)
        lv.lpk = (uint8_t)k;
    dr_lead_kind(lv.lsnd ? lv.lsnd - 1 : lv.lpk);
}
static void live_arp_preset(const int8_t *a)    /* a Preset's arp (preset_arp; 0: not a Preset's, it stays) */
{
    int i;
    if (!a)
        return;
    lv.adiv = (uint8_t)a[0];
    lv.apat = (uint8_t)a[1];
    lv.alen = (uint8_t)a[2];
    for (i = 1; i < 9; i++)
        dr_arp_set(i, i == 1 ? lv.adiv : i == 2 ? lv.apat : i == 3 ? lv.alen : a[i - 1]);
}
static int lv_step(int v, int32_t e, int d, int hi) /* v moved e detents of d, held in 0..hi */
{
    v += (int)e * d;
    return v < 0 ? 0 : v > hi ? hi : v;
}
static void live_lead_knob(int i, int32_t e)
{
    switch (i) {
    case 0:
        lv.lsnd = (uint8_t)lv_step(lv.lsnd, e > 0 ? 1 : -1, 1, DR_LEAD_KINDS);
        live_lead_kind(-1);
        break;
    case 1:
        lv.lglide = (uint8_t)lv_step(lv.lglide, e, 1, LV_GLIDE_HI);
        dr_lead_set(0, lv.lglide * 10);
        break;
    case 2:
        lv.lvib = (uint8_t)lv_step(lv.lvib, e, 10, 200);
        dr_lead_set(1, lv.lvib);
        break;
    default:
        lv.lpr = (uint8_t)lv_step(lv.lpr, e, 10, 200);
        dr_lead_set(2, lv.lpr);
        break;
    }
}

static int lv_db(int v, int32_t e)             /* a level, a dB a detent, 6 at most, off under -30 */
{
    const int x = v == -LV_MIX_OFF && e > 0 ? -30 + (int)e - 1 : v + (int)e;
    return x < -LV_MIX_OFF ? -LV_MIX_OFF : x > 6 ? 6 : x;
}
static int lv_drum_clamp(int i, int v)
{
    const int lo = i == DR_DK_LEVEL ? -LV_MIX_OFF : i == DR_DK_TUNE ? -12 : -100;
    const int hi = i == DR_DK_LEVEL ? 6 : -(lo);
    return v < lo ? lo : v > hi ? hi : v;
}
static int live_knob(int i, int32_t e)         /* a knob on a page but PLAY (PLAY's are the macros: 0) */
{
    int v;
    switch (lv.page) {
    case KP_PLAY: return 0;
    case KP_ARP:
        live_arp_knob(i, e);
        ui.glab_until = 0;                     /* (the cards say it) */
        return 1;
    case KP_CHORDS: break;
    case KP_LEAD:
        live_lead_knob(i, e);
        ui.glab_until = 0;
        return 1;
    case KP_DRUMS:
    case KP_STROKE:
        i += lv.page == KP_STROKE ? DR_DK_BEATER : 0;
        lv.dk[i] = (int8_t)(i == DR_DK_LEVEL ? lv_db(lv.dk[i], e) : lv_drum_clamp(i, lv.dk[i] + (int)e * (i == DR_DK_TUNE ? 1 : 5)));
        dr_drum_set(i, lv.dk[i]);
        ui.glab_until = 0;
        return 1;
    default:                                   /* MIX: a layer's level, a dB a detent (under -30: off) */
        lv.mix[i] = (int8_t)lv_db(lv.mix[i], e);
        dr_mix(i, lv.mix[i]);
        ui.glab_until = 0;
        return 1;
    }
    if (i == 0) {
        if (!live_snap(e))
            ui.glab_until = 0;                 /* (its card says it) */
        return 1;
    }
    if (i == 3) {                              /* Keys (on the progression: the Way) */
        if (pg_play())
            lv_way(e > 0);
        else
            live_mode_step(e > 0 ? 1 : -1);
        return 1;
    }
    if (i == 1 && (ui.btn >> B_SEL & 1u)) {   /* SEL held: Height's mode */
        static const char *const HM_SAY[LV_HM_N] = {"HEIGHT: TOP", "HEIGHT: FEWEST", "HEIGHT: AVERAGE", "HEIGHT: PAIRS"};
        ui.btn_used |= 1u << B_SEL;
        v = (int)lv.hmode + (e > 0 ? 1 : -1);
        lv.hmode = (uint8_t)(v < 0 ? 0 : v >= LV_HM_N ? LV_HM_N - 1 : v);
        scopy(ui.glab[0], HM_SAY[lv.hmode]);
        ui.glab[1][0] = 0;
        ui.glab_until = plat_ms() + 1500u;
        ui.act_t = plat_ms();
        return 1;
    }
    if (i == 1 && lv.hmode != LV_HM_TOP && lv.root >= 0 && lv.top && !lv.rest) {   /* Fewest, Average: from the
                                                * notes sounding (at the end of the range: nothing) */
        if (lv_click(e > 0)) {
            lv_notes();
            dr_chord_go(1, lv.snap < DR_SNAP_LEGATO ? lv.snap : DR_SNAP_LEGATO);
        }
        return 1;
    }
    if (lv.vx == 2)                            /* (Top's Height or Spread: the shape rebuilt) */
        lv_secs(0);
    lv.vx = 0;
    if (i == 1) {                              /* Height: the top to the chord's next tone up or down (none
                                                * sounding: a semitone) */
        v = lv.root >= 0 && lv.top ? lv.top - 12 * lv.oct : lv.height;
        if (lv.root >= 0 && lv.top) {
            const uint16_t pcs = (uint16_t)(1u << lv.note[1] % 12 | 1u << lv.note[2] % 12 | 1u << lv.note[3] % 12);
            int k = e > 0 ? 1 : -1;
            v += k;
            while (!(pcs >> ((v + 12 * lv.oct) % 12 + 12) % 12 & 1u))
                v += k;
        } else
            v += (int)e;
        lv.height = (int8_t)(v < LV_H_LO ? LV_H_LO : v > LV_H_HI ? LV_H_HI : v);
    } else {
        v = lv.spread + (int)e;
        lv.spread = (int8_t)(v < 0 ? 0 : v > LV_S_HI ? LV_S_HI : v);
    }
    if (lv.root >= 0 && !lv.rest) {            /* a glide, never a pad's attack */
        lv_notes();
        dr_chord_go(1, lv.snap < DR_SNAP_LEGATO ? lv.snap : DR_SNAP_LEGATO);
    }
    return 1;
}
static void live_knob_at(int pk, int32_t e)    /* a Live page's knob from elsewhere (a grid page): page * 4 + knob */
{
    const uint8_t was = lv.page;
    lv.page = (uint8_t)(pk / 4);
    live_knob(pk % 4, e);
    lv.page = was;
}
static uint32_t lv_dk_sig(void)
{
    uint32_t h = 0;
    int i;
    for (i = 0; i < DR_DK_N; i++)
        h = h * 31u + (uint8_t)lv.dk[i];
    return h * 2654435761u;
}
static uint32_t live_sig(void)                 /* what the knobs' cards show of the page */
{
    return (uint32_t)(uint8_t)lv.height | (uint32_t)(uint8_t)lv.spread << 8 | (uint32_t)lv.mode << 16 |
           (uint32_t)lv.prog << 18 | (uint32_t)lv.hold << 19 | (uint32_t)(uint8_t)lv.top << 7 | (uint32_t)lv.page << 20 |
           (uint32_t)(dr_ext_spb > 0.0f) << 23 | ((uint32_t)lv.snap << 24 ^
           ((uint32_t)lv.abpm | (uint32_t)lv.adiv << 8 | (uint32_t)lv.apat << 12 | (uint32_t)lv.alen << 16 |
            (uint32_t)lv.lsnd << 24 | (uint32_t)lv.lpk << 27) * 2654435761u ^
           ((uint32_t)(uint8_t)lv.mix[0] | (uint32_t)(uint8_t)lv.mix[1] << 8 | (uint32_t)(uint8_t)lv.mix[2] << 16 |
            (uint32_t)(uint8_t)lv.mix[3] << 24) * 2246822519u ^
           ((uint32_t)lv.lglide | (uint32_t)lv.lvib << 8 | (uint32_t)lv.lpr << 16 | (uint32_t)lv.hmode << 24) * 40503u) ^ lv_dk_sig();
}
static int live_mode(void) { return pg_play() ? -1 : lv.mode; }

/* a page's card but PLAY's (those are the macros, the parameters' own): its name, its value as large as fits, a word
 * under it; gray when it does nothing here (Height and Spread in P; the pages to come); a dot row for 0..100 */
static const char *const KP_CARD[KP_N][4] = {{"", "", "", ""}, {"Snap", "Height", "Spread", "Keys"},
                                             {"Tempo", "Division", "Pattern", "Length"},
                                             {"Sound", "Glide", "Vibrato", "Press"}, {"Drones", "Pad", "Lead", "Arp"},
                                             {"Level", "Tune", "Length", "Hall"}, {"Beater", "Bend", "Drive", "Vary"}};
static const char *const ARP_PAT_CARD[DR_ARP_NKIND] = {
    "Up", "Down", "Up-dn", "Up-dn+", "Rand", "Walk", "3rds up", "3rds dn", "3rds ud", "3rds du", "Casc", "Casc up",
    "Casc u-d", "Alberti", "Conv", "Diverge", "Top", "Low", "Chord"};
static const char *const ARP_OCT_CARD[DR_ARP_NOCT] = {"1 octave", "2 octaves", "2, lower"};
static const char *lv_top_name(void)           /* the top note's place in the chord: "3rd on top" */
{
    static const char *const ON[12] = {"root on top", "b9 on top", "9th on top", "b3 on top", "3rd on top",
                                       "4th on top", "b5 on top", "5th on top", "#5 on top", "6th on top",
                                       "b7 on top", "7th on top"};
    const int r = live_qr() || pg_play() ? lv.croot : (5 + lv.root) % 12;
    return ON[((lv.top - r) % 12 + 12) % 12];
}
static void lk_live_card(int i, int32_t x, int32_t cx, int on)
{
    static const char *const KEYS_SUB[LV_NMODE] = {"roots", "shape", "keyboard"};
    const char *name = KP_CARD[lv.page][i], *sub = "";
    const uint16_t acc = LK_DRONE[LK_G];
    const felucca_font_t *fn, *fb;
    int dim = 0, frac = -1;
    char t[12];
    if (lv.page == KP_PLAY)
        return;
    if (lv.page == KP_CHORDS && i == 3 && pg_play())
        name = "Way";
    t[0] = 0;
    switch (lv.page * 4 + i) {
    case KP_CHORDS * 4:
        itoa_u(lv.snap, t);
        sub = lv.snap < DR_SNAP_LEGATO ? "wash" : lv.snap < DR_SNAP_PAD ? "legato" : "pad";
        frac = lv.snap;
        break;
    case KP_CHORDS * 4 + 1:
        {                                      /* the top note sounding, and which of the chord's tones it is */
            const int top = lv.root >= 0 && lv.top ? lv.top : lv.height + 12 * lv.oct;
            scopy(t, LV_PC[top % 12]);
            itoa_u((uint32_t)(top / 12 - 1), lv_end(t));
            sub = lv.hmode == LV_HM_FEWEST ? "fewest" : lv.hmode == LV_HM_AVG ? "average" : lv.hmode == LV_HM_PAIRS ? "pairs"
                  : lv.root >= 0 && lv.top ? lv_top_name() : "top note";
        }
        break;
    case KP_CHORDS * 4 + 2:
        itoa_u((uint32_t)lv.spread, t);
        sub = "semis";
        break;
    case KP_CHORDS * 4 + 3:
        if (pg_play()) {
            scopy(t, lv.hold ? "HOLD" : "REST");
            sub = lv.hold ? "held: plays" : "held: rests";
        } else {
            t[0] = (char)('P' + lv.mode);
            t[1] = 0;
            sub = KEYS_SUB[lv.mode];
        }
        break;
    case KP_ARP * 4:
        if (dr_ext_spb > 0.0f) {
            scopy(t, "MIDI");
            sub = "clock";
        } else {
            itoa_u(lv.abpm, t);
            sub = "BPM";
        }
        break;
    case KP_ARP * 4 + 1: scopy(t, ARP_DIV_NAME[lv.adiv]); break;
    case KP_ARP * 4 + 2:
        scopy(t, ARP_PAT_CARD[lv.apat / DR_ARP_NOCT]);
        sub = ARP_OCT_CARD[lv.apat % DR_ARP_NOCT];
        break;
    case KP_ARP * 4 + 3:
        itoa_u(lv.alen, t);
        frac = lv.alen;
        break;
    case KP_LEAD * 4:
        scopy(t, LEAD_NAME[lv.lsnd ? lv.lsnd - 1 : lv.lpk]);
        sub = lv.lsnd ? "own" : "preset's";
        break;
    case KP_LEAD * 4 + 1:
        itoa_u(lv.lglide * 10u, t);
        sub = "ms";
        break;
    case KP_LEAD * 4 + 2:
    case KP_LEAD * 4 + 3:
        {
            const uint8_t v = i == 2 ? lv.lvib : lv.lpr;
            if (v)
                itoa_u(v, t);
            else
                scopy(t, "Off");
            sub = v ? "%" : "";
        }
        break;
    default:                                   /* MIX, DRUMS, STROKE */
        {
            const int m = lv.page == KP_MIX, k = lv.page == KP_STROKE ? DR_DK_BEATER + i : i, d = m ? lv.mix[i] : lv.dk[k];
            if (d <= -LV_MIX_OFF && (m || k == DR_DK_LEVEL))
                scopy(t, "Off");
            else {
                if (d > 0)
                    scopy(t, "+");
                if (d < 0)
                    scopy(t, "-");
                itoa_u((uint32_t)(d < 0 ? -d : d), lv_end(t));
                sub = m || k == DR_DK_LEVEL ? "dB" : k == DR_DK_TUNE ? "semis" : "";
            }
            if (!m && k > DR_DK_TUNE)
                frac = (d + 100) / 2;
        }
        break;
    }
    if (on && !dim) {
        cv_round(x + 1, 4, 54, 81, 5, acc);
        cv_round(x + 2, 5, 52, 79, 4, LK_BG);
    }
    fn = lk_name_font(name);
    text_c(cx, 7 + (int32_t)(FONT_T20.h - fn->h) / 2, fn, name, on && !dim ? acc : LK_LABEL);
    fb = on ? &FONT_N1 : &FONT_N2;
    if (text_w(fb, t) > 50)
        fb = &FONT_N2;
    if (text_w(fb, t) > 54)
        fb = &FONT_U1;
    text_c(cx, 32, fb, t, dim ? LK_LABEL : LK_WHITE);
    if (*sub)
        text_c(cx, 32 + (int32_t)fb->h, &FONT_U2, sub, LK_LABEL);
    else if (frac >= 0)
        lk_dots(cx, 70, (float)frac / 100.0f, LK_G, 0);
}
static void lk_live_card_at(int pk, int32_t x, int32_t cx, int on)   /* ... its card */
{
    const uint8_t was = lv.page;
    lv.page = (uint8_t)(pk / 4);
    lk_live_card(pk % 4, x, cx, on);
    lv.page = was;
}

static int song_ok(void)                       /* the song as loaded holds together */
{
    int i, n = 0;
    if (song.magic != SONG_MAGIC || song.n > PG_MAX || song.nplace > SONG_MAX)
        return 0;
    for (i = 0; i < SEC_N; i++)
        n += song.secn[i];
    for (i = 0; i < song.nplace; i++)
        if ((song.place[i] & SONG_SEC) >= SEC_N)
            return 0;
    return n == song.n;
}
/* ALGORITHM, THE EXPRESSION (Frej, 2026-12-01): the player's, saved with these settings, not with the sound */
enum { LV_EX_BG, LV_EX_LEAD, LV_EX_BOTH, LV_EX_N };
static const char *const LV_EX_NAME[LV_EX_N] = {"BACKGROUND", "LEAD", "BOTH"};
static int lv_ex_on(int part) { return lv.etg == LV_EX_BOTH || lv.etg == part; }
static void live_expr_show(int aim)            /* the top bar: EXPRESSION, and the value or what it's aimed at */
{
    char t[16], *q = t;
    const int v = lv.ex[lv.etg == LV_EX_LEAD];
    if (!aim) {
        *q++ = v > 0 ? '+' : v < 0 ? '-' : ' ';
        itoa_u((uint32_t)(v < 0 ? -v : v), q);
        q = lv_end(q);
        *q++ = ' ';
    }
    scopy(q, LV_EX_NAME[lv.etg]);
    scopy(ui.glab[0], "EXPRESSION");
    scopy(ui.glab[1], t);
    ui.glab_until = plat_ms() + 1500u;
    ui.act_t = plat_ms();
}
static void live_expr_set(int v, int by)       /* each part aimed at to v, or moved by v (by), -100..100 */
{
    int i;
    for (i = 0; i < 2; i++)
        if (lv_ex_on(i)) {
            const int x = by ? lv.ex[i] + v : v;
            lv.ex[i] = (int8_t)(x < -100 ? -100 : x > 100 ? 100 : x);
            dr_expr(i, lv.ex[i]);
        }
}
static void live_expr_turn(int32_t e)          /* ALGORITHM turned; with SEL held, what it's aimed at, round */
{
    if (ui.btn >> B_SEL & 1u) {
        ui.btn_used |= 1u << B_SEL;
        lv.etg = (uint8_t)(((int)lv.etg + LV_EX_N + (e > 0 ? 1 : -1)) % LV_EX_N);
        live_expr_show(1);
        return;
    }
    live_expr_set(accel(EN_ALGO, e, 200), 1);
    live_expr_show(0);
}
static void live_expr_cc(int v)                /* MIDI CC 1 or 11, 0..127: 64 the sound as set */
{
    live_expr_set(v >= 64 ? (v - 64) * 100 / 63 : (v - 64) * 100 / 64, 0);
    live_expr_show(0);
}
/* THE PLAYER'S SETTINGS (the project's pl): taken up at the start, kept as they change (each frame: whatever moved
 * them), saved with the project */
static void live_apply(void)                   /* the settings as the project has them, taken up */
{
    const int c = proj.pl.height;
    int k;
    lv.snap = proj.pl.snap > 100 ? 100 : proj.pl.snap;
    lv.dip = proj.pl.dip > 100 ? 100 : proj.pl.dip;
    dr_chord_dip(lv.dip);
    lv.hmode = proj.pl.hmode < LV_HM_N ? proj.pl.hmode : (uint8_t)LV_HM_TOP;
    lv.mode = proj.pl.mode < LV_NMODE ? proj.pl.mode : LV_P;
    lv.hold = proj.pl.hold ? 1u : 0u;
    lv.height = (int8_t)(c < LV_H_LO ? LV_H_LO : c > LV_H_HI ? LV_H_HI : c);
    lv.spread = (int8_t)(proj.pl.spread < 0 ? 0 : proj.pl.spread > LV_S_HI ? LV_S_HI : proj.pl.spread);
    lv.oct = (int8_t)(proj.pl.oct < -1 ? -1 : proj.pl.oct > 1 ? 1 : proj.pl.oct);
    lv.loct = (int8_t)(proj.pl.loct < -1 ? -1 : proj.pl.loct > 1 ? 1 : proj.pl.loct);
    lv.abpm = proj.pl.abpm < DR_ARP_BPM_MIN ? DR_ARP_BPM_MIN : proj.pl.abpm > DR_ARP_BPM_MAX ? DR_ARP_BPM_MAX : proj.pl.abpm;
    lv.adiv = proj.pl.adiv < DR_ARP_NDIV ? proj.pl.adiv : 1u;
    lv.apat = proj.pl.apat < DR_ARP_NPAT ? proj.pl.apat : 0u;
    lv.alen = proj.pl.alen > 100 ? 100 : proj.pl.alen;
    dr_arp_set(0, lv.abpm);
    dr_arp_set(1, lv.adiv);
    dr_arp_set(2, lv.apat);
    dr_arp_set(3, lv.alen);
    lv.lsnd = proj.pl.lsnd <= DR_LEAD_KINDS ? proj.pl.lsnd : 0u;
    lv.lglide = proj.pl.lglide > LV_GLIDE_HI ? LV_GLIDE_HI : proj.pl.lglide;
    lv.lvib = proj.pl.lvib > 200 ? 200 : proj.pl.lvib;
    lv.lpr = proj.pl.lpress > 200 ? 200 : proj.pl.lpress;
    live_lead_kind(lv.lpk);
    dr_lead_set(0, lv.lglide * 10);
    dr_lead_set(1, lv.lvib);
    dr_lead_set(2, lv.lpr);
    for (k = 0; k < 4; k++) {
        const int d = proj.pl.mix[k];
        lv.mix[k] = (int8_t)(d < -LV_MIX_OFF ? -LV_MIX_OFF : d > 6 ? 6 : d);
        dr_mix(k, lv.mix[k]);
    }
    for (k = 0; k < 2; k++) {
        const int x = proj.pl.ex[k];
        lv.ex[k] = (int8_t)(x < -100 ? -100 : x > 100 ? 100 : x);
        dr_expr(k, lv.ex[k]);
    }
    for (k = 0; k < DR_DK_N; k++) {
        lv.dk[k] = (int8_t)lv_drum_clamp(k, proj.pl.dk[k]);
        dr_drum_set(k, lv.dk[k]);
    }
    lv.etg = proj.pl.etg < LV_EX_N ? proj.pl.etg : (uint8_t)LV_EX_BG;
}
static void live_restore(void)
{
    if (!song_ok()) {                          /* (none saved: the demo's, saved once changed) */
        pg_demo();
        song_as_saved();
    }
    lv.page = KP_PLAY;                         /* (the start: on PLAY) */
    live_apply();
}
static void live_keep(void)
{
    if (proj.pl.snap == lv.snap && proj.pl.dip == lv.dip && proj.pl.hmode == lv.hmode && proj.pl.mode == lv.mode && proj.pl.hold == lv.hold && proj.pl.height == lv.height &&
        proj.pl.spread == lv.spread && proj.pl.oct == lv.oct && proj.pl.loct == lv.loct && proj.pl.abpm == lv.abpm &&
        proj.pl.adiv == lv.adiv && proj.pl.apat == lv.apat && proj.pl.alen == lv.alen && proj.pl.lsnd == lv.lsnd &&
        proj.pl.lglide == lv.lglide && proj.pl.lvib == lv.lvib && proj.pl.lpress == lv.lpr &&
        !memcmp(proj.pl.mix, lv.mix, sizeof lv.mix) && !memcmp(proj.pl.ex, lv.ex, sizeof lv.ex) && proj.pl.etg == lv.etg &&
        !memcmp(proj.pl.dk, lv.dk, sizeof lv.dk))
        return;
    proj.pl.snap = lv.snap;
    proj.pl.dip = lv.dip;
    proj.pl.hmode = lv.hmode;
    proj.pl.mode = lv.mode;
    proj.pl.hold = lv.hold;
    proj.pl.height = lv.height;
    proj.pl.spread = lv.spread;
    proj.pl.oct = lv.oct;
    proj.pl.loct = lv.loct;
    proj.pl.abpm = lv.abpm;
    proj.pl.adiv = lv.adiv;
    proj.pl.apat = lv.apat;
    proj.pl.alen = lv.alen;
    proj.pl.lsnd = lv.lsnd;
    proj.pl.lglide = lv.lglide;
    proj.pl.lvib = lv.lvib;
    proj.pl.lpress = lv.lpr;
    memcpy(proj.pl.mix, lv.mix, sizeof lv.mix);
    memcpy(proj.pl.ex, lv.ex, sizeof lv.ex);
    proj.pl.etg = lv.etg;
    memcpy(proj.pl.dk, lv.dk, sizeof lv.dk);
    mark_dirty();
}

static void live_run(void)                     /* each frame: the lead's pressure; the settings kept */
{
    static uint8_t sv;
    if ((ui.btn >> B_SAVE & 1u) && !sv) {     /* (when SAVE went down, and SEL with it: live_save) */
        lv.save_t = plat_ms();
        lv.save_sel = (uint8_t)(ui.btn >> B_SEL & 1u);
    }
    if (ui.btn >> B_SAVE & 1u)
        lv.save_sel |= (uint8_t)(ui.btn >> B_SEL & 1u);
    sv = (uint8_t)(ui.btn >> B_SAVE & 1u);
    if (lv.rest_t && (int32_t)(plat_ms() - lv.rest_t) >= 0) {   /* (a key's rest, its moment come) */
        lv.rest_t = 0;
        if (pg_play())
            pg_rest(lv.rest_to);
    }
    if (pg_play() && lv.nlead) {               /* the lead's key pressed harder: brighter, more vibrato */
        const int p = plat_pressure((uint32_t)lv.lead[lv.nlead - 1]);
        if (p >= 0 && (p - lv.lpress > 1 || lv.lpress - p > 1)) {
            lv.lpress = (uint8_t)p;
            dr_lead_press(p);
        }
    } else
        lv.lpress = 0;                         /* (let go, the engine's back at 0) */
    if (lv.dheld) {
        const int p = plat_pressure(PG_DRUM);
        if (p > lv.dpress)
            lv.dpress = (uint8_t)p;
    }
    if (lv.frz && !(ui.keys >> PG_FREEZE & 1u))   /* (let go on another page) */
        pg_freeze(0);
    if (pg_play())
        hz_run();
    live_keep();
}

static int live_led(int k)                     /* a key's light on the page, 0..255; -1 not the page's */
{
    int m;
    if (lv.edit == 2) {                        /* the song's order edited: the sections (the one tried lit, those with
                                                * chords dim), F3 a stop */
        for (m = 0; m < SEC_N; m++)
            if (k == SEC_K0 + m)
                return m == lv.pick ? 255 : song.secn[m] ? LED_DIM : 0;
        return k == PG_NEXT ? LED_DIM : 0;
    }
    if (pg_play())                             /* the progression: next and previous, taking turns at full */
        return k == LV_BASS_K && lv.pbass >= 0 && !(lv.nlead && k == lv.lead[lv.nlead - 1]) ? LED_DIM
               : k == PG_FREEZE ? (lv.frz ? 255 : LED_DIM)
               : k == PG_DRUM ? (lv.dheld ? LED_DIM + (255 - LED_DIM) * pg_drum_level() / 100 : LED_DIM)
               : k > PG_PREV ? (lv.nlead && k == lv.lead[lv.nlead - 1] ? 255 : 0)
                             : (int)(plat_ms() / 500u & 1u) == k ? 255 : 96;
    if (lv.mode == LV_R)                       /* R: the chord's keys */
        return lv.root >= 0 && (lv.rkeys >> k & 1u) ? 255 : 0;
    if (lv.mode == LV_Q && (LV_ZQ >> k & 1u))  /* Q: the shape's keys (none yet: a major triad's, dim) */
        return lv.shape ? (lv.shape >> (5 + k) % 12 & 1u ? 255 : 0) : (0x091u >> (5 + k) % 12 & 1u ? LED_DIM : 0);
    if (k < LV_NROOT)
        return k == lv.root ? 255 : k == lv.bass ? LED_DIM : 0;
    for (m = 0; m < LM_N; m++)
        if (k == LV_MOD_K[m])
            return lv.mods >> m & 1u ? 255 : 0;
    if (k == LV_BASS_K && lv.mode == LV_Q)
        return 0;
    if (k == LV_BASS_K)
        return lv.bass >= 0 ? 255 : lv.bass_arm ? (blink(400u) ? 255 : 0) : 0;
    return 0;
}

/* the progression's steps in a line from x (as many as fit, the one at at among them): at in gold (edit 1: coral,
 * a new step after the last "+ SAVE"; edit 2: only the last two and "+ SAVE", the Live page's) */
static int32_t pg_strip(int32_t x, int32_t y, int at, int edit)
{
    const uint16_t hi = edit ? LK_CORAL : LK_GOLD;
    int i;
    int32_t w = edit ? text_w(&LK_F_TAG, "+ SAVE") : 0;
    char c[24];
    if (song.nplace || lv.sec) {             /* (more than one section: which) */
        c[0] = (char)('A' + lv.sec);
        c[1] = ' ';
        c[2] = 0;
        x = cv_text(x, y, &LK_F_TAG, c, LK_VIOLET);
    }
    for (i = 0; i < PG_N && w < 200 - x; i++) {   /* (all of them if they fit, else from two before at) */
        pg_name(SG(i), -1, c);
        w += text_w(&LK_F_TAG, c) + text_w(&LK_F_TAG, " ");
    }
    i = w < 200 - x ? 0 : edit == 2 ? PG_N - 2 : at - 2;
    i = i < 0 ? 0 : i;
    if (i > 0)
        x = cv_text(x, y, &LK_F_TAG, "... ", LK_LABEL);
    for (; i < PG_N && x < 200; i++) {
        pg_name(SG(i), -1, c);
        x = cv_text(x, y, &LK_F_TAG, c, i == at ? hi : LK_LABEL);
        x = cv_text(x, y, &LK_F_TAG, " ", LK_LABEL);
    }
    if (edit && i >= PG_N && x < 200)
        x = cv_text(x, y, &LK_F_TAG, "+ SAVE", at >= PG_N ? hi : LK_LABEL);
    return x;
}

/* the song's order in a line from x, the place at at in coral, a stop after a place as "|", "+ SAVE" after the last */
static int32_t sg_strip(int32_t x, int32_t y, int at)
{
    const int ns = song.nplace;
    int i = at - 4 < 0 ? 0 : at - 4;
    char c[4];
    if (i > 0)
        x = cv_text(x, y, &LK_F_TAG, "... ", LK_LABEL);
    for (; i < ns && x < 200; i++) {
        c[0] = (char)('A' + (song.place[i] & SONG_SEC));
        c[1] = ' ';
        c[2] = 0;
        x = cv_text(x, y, &LK_F_TAG, c, i == at ? LK_CORAL : LK_LABEL);
        if (song.place[i] & SONG_STOP)
            x = cv_text(x, y, &LK_F_TAG, "| ", LK_GOLD);
    }
    if (i >= ns && x < 200)
        x = cv_text(x, y, &LK_F_TAG, "+ SAVE", at >= ns ? LK_CORAL : LK_LABEL);
    return x;
}
/* THE KEYS' HINT, the picture's last line: what the keys and buttons do here, the most useful first; the longest of
 * a mode's lines that fits. Each pair: a key, then what it does */
#define LK_HINT_Y (LK_PIC_H - (int32_t)FONT_U2.h - 2)
#define LK_LINE_Y (LK_HINT_Y - (int32_t)LK_F_TAG.h - 1)   /* the line over it: the steps, the octave, Snap */
static const char *const HINT_LIVE[] = {"SAVE", "a step in section A", "HOME", "the song", 0,
                                        "SAVE", "a step in A", "HOME", "the song", 0, 0};
static const char *const HINT_SONG[] = {"F3", "next", "G3", "freeze", "G#3", "drum", "EDIT", "steps", 0,
                                        "F3", "next", "G3", "freeze", "G#3", "drum", 0, 0};
static const char *const HINT_EDIT[] = {"SELECT", "step", "SAVE", "keep", "SEL+SAVE", "cut", "EDIT", "done", 0,
                                        "SELECT", "step", "SAVE", "keep", "SEL+SAVE", "cut", 0, 0};
static const char *const HINT_ORDER[] = {"F4-E5", "section", "SAVE", "place", "SEL+SAVE", "cut", "F3", "stop", 0,
                                         "F4-E5", "section", "SAVE", "place", "SEL+SAVE", "cut", 0, 0};
static int32_t lk_hint_w(const char *const *h)
{
    int32_t w = 0;
    for (; *h; h += 2)
        w += text_w(&FONT_U2, h[0]) + text_w(&FONT_U2, h[1]) + 14;
    return w - 10;
}
static void lk_hint(void)
{
    const char *const *h = lv.edit == 2 ? HINT_ORDER : lv.edit ? HINT_EDIT : lv.prog ? HINT_SONG : HINT_LIVE, *const *p;
    char a[16];
    int32_t x = 10;
    while (lk_hint_w(h) > 220) {               /* too long: the mode's next line */
        for (p = h; *p; p += 2)
            ;
        if (!p[1])
            break;
        h = p + 1;
    }
    for (; *h; h += 2) {
        char *q = scopy(a, h[1]);
        if (q - a >= 2 && q[-2] == ' ' && q[-1] == 'A')   /* "a step in A": the section played */
            q[-1] = (char)('A' + lv.sec);
        x = cv_text(x, LK_HINT_Y, &FONT_U2, h[0], LK_WHITE);
        x = cv_text(x + 4, LK_HINT_Y, &FONT_U2, a, LK_LABEL) + 10;
    }
}

static void lk_pic_song(void)                  /* the song's order edited: the section tried, its chords, the order */
{
    char t[24];
    int i, n = song.secn[lv.pick], g = sec0(lv.pick);
    int32_t x = 10;
    scopy(t, "Section ");
    t[8] = (char)('A' + lv.pick);
    t[9] = 0;
    text_c(120, 4, &FONT_L, t, LK_WHITE);
    if (!n)
        text_c(120, 60, &LK_F_SMALL, "empty: SAVE chords on Live", LK_LABEL);
    for (i = 0; i < n && x < 220; i++) {       /* its chords */
        pg_name(g + i, -1, t);
        x = cv_text(x, 60, &LK_F_TAG, t, LK_WHITE);
        x = cv_text(x, 60, &LK_F_TAG, " ", LK_LABEL);
    }
    sg_strip(10, LK_LINE_Y, lv.cur);
    lk_hint();
}

/* the picture: the chord's name large, the four notes under it (dimmed as Thickness takes them away), the
 * modifiers armed for the next chord, the bass, the octave and Snap */
static void lk_pic_live(void)
{
    char t[24];
    int i;
    const float th = (float)proj.par[P_THICK] * 0.01f;
    const int ps = pg_play() ? (lv.step >= 0 && lv.step < PG_N ? SG(lv.step) : -1) : lv.prog ? pg_at : -1;   /* the
                                                * step shown (played, or tried; in ST), -1 none */
    int r = 0;
    if (lv.edit == 2) {
        lk_pic_song();
        return;
    }
    if (lv.root >= 0 && ps >= 0 && ps < song.n)
        r = pg_name(ps, pg_play() && lv.pbass >= 0 ? lv.pnote % 12 : -1, t);
    else if (lv.root >= 0 && live_qr()) {
        scopy(t, lv.cname);
        r = lv.croot;
    } else if (lv.root >= 0) {
        lv_name(lv.root, lv.smods, lv.bass, t);
        r = (5 + lv.root) % 12;
    } else
        scopy(t, "no chord");
    text_c(120, 4, lv.root >= 0 && text_w(&FONT_L, t) <= 220 ? &FONT_L : &LK_F_SOUND, t,
           lv.root >= 0 && !lv.rest ? LK_WHITE : LK_LABEL);
    if (lv.root >= 0) {                        /* the bass, then the three over it low to high, each named by its
                                                * place in the chord */
        static const char *const ROLE[12] = {"root", "b9", "9th", "b3", "3rd", "4th", "b5", "5th", "#5", "6th", "b7", "7th"};
        uint8_t at[4] = {0, 1, 2, 3}, c;
        for (i = 1; i < 3; i++) {              /* the upper three by height */
            int j;
            for (j = 1; j < 4 - i; j++)
                if (lv.note[at[j]] > lv.note[at[j + 1]]) {
                    c = at[j];
                    at[j] = at[j + 1];
                    at[j + 1] = c;
                }
        }
        for (i = 0; i < 4; i++) {
            /* Thickness's fades (drone.c LIVE_MV), by the drones' voices: drone II's partner (u[2], the tone needed
             * least) 0 .. -35, its main (the one kept first) -35 .. -70, drone I's partner -70 .. -100 */
            const int v = at[i];
            const float lo = v == 3 ? 0.0f : v == 2 ? 0.35f : 0.70f, hi = v == 3 ? 0.35f : v == 2 ? 0.70f : 1.0f;
            const float left = v == 0 || th >= -lo ? 1.0f : 1.0f - fm_clampf((-th - lo) / (hi - lo), 0.0f, 1.0f);
            const int32_t cx = 30 + 60 * i;
            const int n = lv.note[v];
            char nn[8];
            scopy(nn, LV_PC[n % 12]);
            itoa_u((uint32_t)(n / 12 - 1), lv_end(nn));
            text_c(cx, 40, &FONT_T22, nn, lk_mix(0x5A566Bu, 0xFFFFFFu, left));
            if (!v && pg_play() && lv.pbass >= 0)   /* held under the chords (SEL + G5) */
                cv_text(2, 63, &LK_F_SMALL, "bass held", LK_GOLD);   /* (from the edge: wider than a column) */
            else
                text_c(cx, 63, &LK_F_SMALL, v ? ROLE[(n - r + 120) % 12] : "bass", LK_LABEL);
        }
    }
    {   /* the line under: what the next chord takes, the bass, the octave, Snap */
        int32_t x = 10;
        const int32_t y = LK_LINE_Y;
        lk_hint();
        if (lv.prog && !PG_N && !lv.edit)      /* none yet */
            x = cv_text(x, y, &LK_F_TAG, "no steps: SAVE chords on Live", LK_LABEL);
        else if (lv.prog)                      /* the progression's steps, the one sounding in gold; edited, the step
                                                * there in coral, or a new one after the last */
            x = pg_strip(x, y, lv.edit ? lv.cur : lv.step, lv.edit);
        else if (!lv.mods && !lv.bass_arm && PG_N)   /* the Live page: what SAVE keeps the chord as, after the last */
            x = pg_strip(x, y, PG_N, 2);
        else if (live_qr() && !lv.bass_arm)
            x = cv_text(x, y, &LK_F_TAG, lv.mode == LV_R ? "R whole keyboard" : lv.lh == 1 ? "Q left: bass" : lv.lh == 2 ? "Q left: root" : "Q root + shape", LK_LABEL);
        else if (lv.bass_arm)
            x = cv_text(x, y, &LK_F_TAG, "bass: tap a root", LK_GOLD);
        else if (lv.mods) {
            x = cv_text(x, y, &LK_F_TAG, "next ", LK_LABEL);
            for (i = 0; i < LM_N; i++)
                if (lv.mods >> i & 1u) {
                    x = cv_text(x, y, &LK_F_TAG, LV_MOD_NAME[i], LK_GOLD);
                    x = cv_text(x, y, &LK_F_TAG, " ", LK_LABEL);
                }
        }
        t[0] = 0;
        if (pg_play())
            scat(t, lv.hold ? "hold  " : "rest  ");
        if (lv.oct)
            scat(t, lv.oct > 0 ? "oct +1  " : "oct -1  ");
        scat(t, "snap ");
        itoa_u(lv.snap, lv_end(t));
        if (230 - text_w(&LK_F_TAG, t) < x + 6)   /* no room: the octave alone (Snap shows as it turns) */
            scopy(t, lv.oct > 0 ? "oct +1" : lv.oct < 0 ? "oct -1" : "");
        cv_text(230 - text_w(&LK_F_TAG, t), y, &LK_F_TAG, t, LK_LABEL);
    }
}
