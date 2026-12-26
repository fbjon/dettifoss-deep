/* SPDX-License-Identifier: GPL-3.0-only */
/* THE BIG DRUMS: a deep drum struck beside the lead (dr_drum), tuned to a note, with a dark hall of its own. Included by
 * drone.c (one compilation unit).
 *
 * Two banks of six ringing modes, struck in turn. A stroke only adds force to its bank: strokes ring over each other
 * with no voices to run out of, and the cost never passes both banks ringing. All of it runs at a quarter of the rate
 * (nothing in it is over ~2 kHz) and is brought up in straight lines.
 *   The stroke     half a sine of force (the beater's time on the skin: harder, shorter, so brighter) and a burst of
 *                  noise through two low-passes. Hard, the skin is stretched: it starts sharp and falls to its note
 *   The hall       decaying noise that keeps the modes ringing (a hall's tail is its sound, blurred), and a dark wash,
 *                  each side its own. The reverb gets its share too
 *   The variation  each stroke's level, pitch, place on the skin (the middle rounder, the rim more tone), brightness
 *                  and side; one soon after another moves between the note and the fifth over it; every third big one
 *                  is answered, softer, a third of a second later. Its own random numbers: the same strokes, the same
 *                  sound
 * THE PLAYER'S OWN (dr_drum_set, the DRUMS and STROKE pages): each 0 the drum as made */
#define DM_M 6
#define DM_Q 4u                                  /* the rate, divided */
#define DM_SR (DR_SR / (float)DM_Q)
#define DM_LVL 0.42f
#define DM_REV 2.0f                              /* into the reverb, on top of what the mix sends */
#define DM_SOFT 26.0f                            /* the softest stroke, dB under the hardest */
#define DM_HALL_S 5.0f                           /* the hall's decay (to -60 dB) */
#define DM_HALL_RING 0.024f                      /* ... into the modes */
#define DM_HALL_WASH 0.46f                       /* ... the wash */
#define DM_ANS_EVERY 3u
static const float DM_RAT[DM_M] = {1.0f, 1.5f, 1.99f, 2.44f, 2.92f, 4.10f};    /* a kettledrum's, about */
static const float DM_T60[DM_M] = {2.2f, 1.3f, 0.9f, 0.6f, 0.4f, 0.25f};       /* s */
static const float DM_W[2][DM_M] = {{1.0f, 0.42f, 0.26f, 0.18f, 0.12f, 0.07f},     /* struck in the middle */
                                    {0.70f, 0.72f, 0.56f, 0.42f, 0.30f, 0.18f}};   /* ... by the rim */
typedef struct {
    float re[DM_M], im[DM_M], w[DM_M];           /* the modes, and what each takes of the stroke */
    float inc, bend;                             /* the note (radians a sample), semitones over it now */
    float ph, dph, amp;                          /* the beater: 0..1 through its push, done at 1 */
    float nz, dnz, lp1, lp2, lpk;                /* the noise: its level, its fall, its low-passes */
    float drv, lvl, gl, gr;
    uint8_t live;
} drum_t;
static drum_t dm[2];
static struct {
    float te, tk, t[2][2];                       /* the hall: its level, the wash's low-pass and states, a side each */
    float ql, qr;                                /* the last sample out */
    float as, an;                                /* the answer to come: its strength, its note */
    uint32_t seed, since;                        /* samples since the last stroke */
    int32_t ans;                                 /* ... till the answer, -1 none */
    uint8_t last, high, nbig, live;              /* the bank struck last; on the fifth; the big strokes so far */
} dh = {.seed = 0x2F6E2B1u, .since = 0xFFFFFFu, .ans = -1};

static struct { float lvl, tune, len, hall, bright, bend, drive, vary; } dk = {1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
static float dm_g = 1.0f;                        /* the level, gliding */
static void drum_set(int i, int v)               /* (dr_drum_set, from the queue) */
{
    const float x = (float)v * 0.01f;
    switch (i) {
    case DR_DK_LEVEL: dk.lvl = v <= -31 ? 0.0f : fm_db2lin((float)v); break;
    case DR_DK_TUNE: dk.tune = (float)v; break;
    case DR_DK_LENGTH: dk.len = fm_exp2f(1.6f * x); break;                      /* a third .. three times */
    case DR_DK_HALL: dk.hall = x < 0.0f ? 1.0f + x : 1.0f + 1.5f * x; break;    /* none .. 2.5 times */
    case DR_DK_BEATER: dk.bright = fm_exp2f(1.5f * x); break;
    case DR_DK_BEND: dk.bend = x < 0.0f ? 1.0f + x : 1.0f + 2.0f * x; break;    /* none .. three times */
    case DR_DK_DRIVE: dk.drive = fm_exp2f(2.5f * x); break;
    default: dk.vary = 1.0f + x; break;                                         /* none .. twice */
    }
}
static float dm_rnd(void)                        /* -1 .. 1 */
{
    dh.seed = dh.seed * 1664525u + 1013904223u;
    return (float)(int32_t)dh.seed * (1.0f / 2147483648.0f);
}
static void dm_hit(float s, float note)          /* a stroke on the next bank, s 0 .. 1 */
{
    drum_t *d;
    const float rim = fm_clampf(0.35f + 0.3f * dk.vary * dm_rnd() + 0.1f * s, 0.0f, 1.0f);
    const float a = fm_db2lin(-DM_SOFT * (1.0f - s) + 1.2f * dk.vary * dm_rnd());
    float pan;
    int i;
    dh.last ^= 1u;
    d = &dm[dh.last];
    pan = (dh.last ? 0.16f : -0.16f) + 0.1f * dk.vary * dm_rnd();
    d->inc = note_inc(note + dk.tune + 0.12f * dk.vary * dm_rnd()) * (float)DM_Q * 2.0f * FM_PI;
    d->bend = (0.5f + 2.2f * s) * dk.bend;
    d->ph = 0.0f;
    d->dph = fm_minf(dk.bright / ((0.011f - 0.007f * s) * DM_SR), 0.5f);
    d->amp = a * d->dph * (0.5f * FM_PI);        /* (the push's area: the same whatever its time) */
    d->nz = a * (0.35f + 0.25f * s) * dk.bright;
    d->dnz = fm_exp2f(-10.0f / ((0.16f + 0.14f * s) * DM_SR));
    d->lpk = fm_minf(2.0f * FM_PI * (260.0f + 1500.0f * s * s + 120.0f * dk.vary * dm_rnd()) * dk.bright * (1.0f / DM_SR), 0.9f);
    d->drv = (0.8f + 0.9f * s) * dk.drive;
    d->lvl = DM_LVL / fm_sqrtf(dk.drive);        /* (more drive: denser, about as loud) */
    for (i = 0; i < DM_M; i++)
        d->w[i] = DM_W[0][i] + (DM_W[1][i] - DM_W[0][i]) * rim;
    d->gl = fm_sqrtf(1.0f - pan);
    d->gr = fm_sqrtf(1.0f + pan);
    dh.te = fm_minf(dh.te + a, 1.4f);
    dh.tk = 2.0f * FM_PI * (120.0f + 330.0f * s) * (1.0f / DM_SR);
    d->live = dh.live = 1;
}
static void drum_strike(int strength, int note)  /* (dr_drum, from the queue) */
{
    float s = fm_clampf((float)strength * 0.01f, 0.0f, 1.0f), n = (float)note;
    if (dh.since < (uint32_t)(0.9f * DR_SR)) {   /* soon after the last: the note and its fifth in turn */
        dh.high = dk.vary > 0.0f && !dh.high;
        s *= 0.92f;
    } else
        dh.high = dh.since < (uint32_t)(2.5f * DR_SR) && dm_rnd() > 0.45f && dk.vary > 0.0f;
    dm_hit(s, n + (dh.high ? 7.0f : 0.0f));
    dh.since = 0;
    dh.ans = -1;
    if (s > 0.7f && dk.vary > 0.5f && ++dh.nbig % (dk.vary > 1.5f ? DM_ANS_EVERY - 1u : DM_ANS_EVERY) == 0) {
        dh.ans = (int32_t)((0.30f + 0.05f * dm_rnd()) * DR_SR);
        dh.as = 0.72f * s;
        dh.an = n + (dh.high ? 0.0f : 7.0f);
    }
}
static void drum_clock(uint32_t n)
{
    dh.since += dh.since < 0xFFFFFFu ? n : 0u;
    if (dh.ans >= 0 && (dh.ans -= (int32_t)n) < 0)
        dm_hit(dh.as, dh.an);
}
static void drum_bank(drum_t *d, float *ql, float *qr, uint32_t nq)   /* one bank's block, added */
{
    const float ring = dh.te * DM_HALL_RING * dk.hall;
    float c[DM_M], s[DM_M], pk = 0.0f, f;
    uint32_t j;
    int i;
    d->bend -= d->bend * fm_minf((float)nq * (1.0f / (0.055f * DM_SR)), 1.0f);
    f = d->inc * fm_exp2f(d->bend * (1.0f / 12.0f));
    for (i = 0; i < DM_M; i++) {
        const float k = fm_exp2f(-9.9657843f / (DM_T60[i] * dk.len * DM_SR));
        c[i] = k * fm_cosf(f * DM_RAT[i]);
        s[i] = k * fm_sinf(f * DM_RAT[i]);
    }
    for (j = 0; j < nq; j++) {
        float x = ring * dm_rnd(), o = 0.0f;
        if (d->ph < 1.0f) {
            x += d->amp * fm_sin_pi(FM_PI * d->ph);
            d->ph += d->dph;
        }
        if (d->nz > 1e-6f) {
            d->lp1 += d->lpk * (d->nz * dm_rnd() - d->lp1);
            d->lp2 += d->lpk * (d->lp1 - d->lp2);
            d->nz *= d->dnz;
            o = d->lp2;
        }
        for (i = 0; i < DM_M; i++) {
            const float a = d->re[i] + x * d->w[i], b = d->im[i];
            d->re[i] = a * c[i] - b * s[i];
            d->im[i] = a * s[i] + b * c[i];
            o += d->im[i];
        }
        o = fm_tanhf(o * d->drv) * d->lvl;
        pk = fm_maxf(pk, fm_fabsf(o));
        ql[j] += o * d->gl;
        qr[j] += o * d->gr;
    }
    if (pk < 1e-5f && dh.te < 1e-4f && d->ph >= 1.0f) {   /* rung out */
        for (i = 0; i < DM_M; i++)
            d->re[i] = d->im[i] = 0.0f;
        d->lp1 = d->lp2 = d->nz = 0.0f;
        d->live = 0;
    }
}
/* a block, added to l, r and the reverb's send v; ql, qr: scratch, n / DM_Q long */
static __attribute__((noinline)) void drum_run(float *l, float *r, float *v, uint32_t n, float *ql, float *qr)
{
    const uint32_t nq = n / DM_Q;
    const float g = dh.te * (DM_HALL_WASH * DM_LVL) * dk.hall, up = 1.0f / (float)DM_Q, dr = 0.5f * DM_REV;
    const float dg = (dk.lvl - dm_g) * fm_minf((float)n * (1.0f / (0.03f * DR_SR)), 1.0f) / (float)nq;
    float a = dh.ql, b = dh.qr;
    uint32_t j, i;
    for (j = 0; j < nq; j++) {
        dh.t[0][0] += dh.tk * (g * dm_rnd() - dh.t[0][0]);
        dh.t[0][1] += dh.tk * (dh.t[0][0] - dh.t[0][1]);
        dh.t[1][0] += dh.tk * (g * dm_rnd() - dh.t[1][0]);
        dh.t[1][1] += dh.tk * (dh.t[1][0] - dh.t[1][1]);
        ql[j] = dh.t[0][1];
        qr[j] = dh.t[1][1];
    }
    for (i = 0; i < 2u; i++)
        if (dm[i].live)
            drum_bank(&dm[i], ql, qr, nq);
    dh.te *= fm_exp2f(-9.9657843f / (DM_HALL_S * DR_SR) * (float)n);
    dh.tk += (2.0f * FM_PI * 110.0f / DM_SR - dh.tk) * fm_minf((float)n * (1.0f / (1.6f * DR_SR)), 1.0f);
    for (j = 0; j < nq; j++) {
        const float da = (ql[j] * (dm_g + dg) - a) * up, db = (qr[j] * (dm_g + dg) - b) * up;
        dm_g += dg;
        for (i = 0; i < DM_Q; i++) {
            a += da;
            b += db;
            l[DM_Q * j + i] += a;
            r[DM_Q * j + i] += b;
            v[DM_Q * j + i] += (a + b) * dr;
        }
    }
    dh.ql = a;
    dh.qr = b;
    if (!(dh.live = dm[0].live | dm[1].live))
        dh.ql = dh.qr = dh.t[0][0] = dh.t[0][1] = dh.t[1][0] = dh.t[1][1] = dh.te = 0.0f;
}
