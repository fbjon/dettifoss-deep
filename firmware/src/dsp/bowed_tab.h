/* SPDX-License-Identifier: GPL-3.0-only */
/* The Bowed pad's table: every constant its sound was tuned with, in RAM (bwt, drone.c) so it can be changed while
 * it plays. BW(name, default) is one value, BWA(name, dims, defaults...) a table; drone.c includes this file three
 * times: for the struct, its defaults and its keys (names, for the host's "bowed" command). */
BW(hc0, 10.0f)               /* a light bow's corner: harmonics it keeps at the least */
BW(bx, 0.5f)                 /* the slip's width in the waveform, x */
BW(bxf, 0.6f)                /* a heavy bow's slip, wider by this at fff */
BW(hc3, 30.0f)               /* how much a heavy bow's corner grows */
BW(kc_max, 0.4f)             /* the bow's corner at the most (a one-pole's coefficient) */
BW(acc, 0.07f)               /* a note from E4 up: how often a player plays it accented (louder, dead on, no vibrato) */
BW(slur, 0.3f)               /* a legato change slurred, not turned: share at pp (+0.1 at fff) */
BW(slur_t, 0.008f)           /* ... the finger's change, s (to twice) */
BW(same, 0.25f)              /* up the neck, a step slid on the same finger: lower strings */
BW(same_top, 0.6f)           /* ... the top string */
BW(ct0, 0.06f)               /* ... a change's turn after the key, s (x 0.4 at fff .. 1.4 at pp) */
BW(ctd, 2.0f)                /* ... its dip's depth, x */
BW(inton, 0.0f)              /* a new note's first pitch, up to this many cents off */
BW(intt, 0.1f)               /* ... set right over this (s) */
BW(ownatt, 0.0f)             /* the bow's own attack, not Snap's, when loud */
BW(grip, 0.35f)              /* the bow's bite at a stroke's start */
BW(stag, 1.0f)               /* the players' come-down apart, x */
BW(hit, 0.0f)                /* a loud stroke's hit, x level at its height */
BW(hitt, 0.2f)               /* ... its fall (s) */
BW(odx, 1.0f)                /* how far the players come into tune as they draw together, x */
BW(detx, 1.0f)               /* the players' spread in tune about their section's middle, x */
BW(drx, 1.0f)                /* their drift, x */
BW(ji, 0.0f)                 /* just intonation, 0..1 */
BW(rux, 1.0f)                /* a turn's irregular slipping, x */
BW(bite, 0.06f)              /* a heavy bow's scratch in the slips (past 0.8) */
BW(jith, 1.5f)               /* the slips' jitter up high: x (1 + this) by G5 */
BW(vibh, 0.5f)               /* the vibrato up high: x (1 + this) by G5 */
BW(run, 2.0f)                /* the rosin's noise in irregular slips, x (1 + this) */
BW(gltop, 64.0f)             /* a glide's top: none from this note up (MIDI) */
BW(lv0, 0.015f)              /* a player's level at the lightest bow, of its loudest */
BW(jim, 0.0f)                /* just intonation drifted toward: thirds (and sixths) to the bass and the fifths
                              * over them, not every tone, over jitau s */
BW(jitau, 2.0f)              /* ... over this (s) */
BW(ctf, 1.0f)                /* a change's turn: how much lighter the bow's tone, x */
BW(a0q, 1.0f)                /* the violins' and violas' A0 peak's Q, x */
BW(k0in, 0.4f)               /* a player coming in: how far from in tune (1: the most) */
BW(von, 0.3f)                /* its vibrato's delay, x */
BW(vonf, 0.8f)               /* ... shorter by this much when loud */
BW(vramp, 0.3f)              /* ... and its rise (s) */
BW(drmin, 0.6f)              /* the players' drift kept at least this as they tune in */
BW(klmin, 0.5f)              /* how close in tune a section draws (1: not at all) */
BW(ppnz, 1.2f)               /* the bow's noise up when quiet, x (1 + this (1 - F)^2) */
BW(att0, 0.07f)              /* the attack at fff (s) */
BW(gh, 0.0f)                 /* the note left, still heard at a change: its level, x */
BW(ghh, 0.3f)                /* ... held up to (s, x 1.3 - F) */
BW(ght, 0.12f)               /* ... then fading (tau, s) */
BW(gn0, 0.4f)                /* ... the new note's level as it starts, rising */
BW(gnt, 0.5f)                /* ... over (s, x 1.3 - F, x 0.5 .. 1.5) */
BW(jitlo, 67.0f)             /* the slips' jitter grows from this note (MIDI) to G5 */
BW(ghlo, 36.0f)              /* the note left: none from this note down, full 7 over */
BW(landw, 1.0f)              /* the players' spread in time at a change, x */
BW(fallx, 1.8f)              /* the bodies' fall, x */
BW(b1f, 1.25f)               /* the violins' B1 peak's frequency, x */
BW(b1q, 0.5f)                /* ... its Q, x */
BW(hillf, 1.0f)              /* ... the bridge hill's frequency, x */
BW(a0x, 1.0f)                /* ... the A0 peak's dB, x */
BW(b1x, 1.0f)                /* ... the B1 peak's dB, x */
BW(hillx, 1.0f)              /* ... the bridge hill's dB, x */
BW(bwand, 0.15f)             /* each player's bow place wandering on its own, 2-5 Hz */
BW(vhzx, 1.15f)              /* the players' vibrato rate, x the pad's */
BW(vibx, 1.8f)                /* ... its depth, x the pad's */
BW(jit, 12.0f)               /* the slips' jitter, cents */
BW(apg, 0.6f)                /* the bodies' diffusion: its allpasses' gain */
BW(apx, 1.0f)                /* ... their times, x (read as the pad starts) */
/* each instrument's vibrato (violins, violas, celli, basses): its depth x, its rate x, its depth by the
 * intensity (x 1 - this x it: below 0, wider as it grows; vir), its players' drift x, its rate and width's wander */
BWA(vb, [4][5], {0.656f, 0.913f, -0.6f, 1.0f, 0.25f}, {0.656f, 0.913f, -0.6f, 1.0f, 0.25f}, {0.656f, 0.913f, -0.6f, 1.0f, 0.25f}, {0.656f, 0.913f, -0.6f, 1.0f, 0.25f})
BW(vs, 0.24f)                /* the vibrato rates' spread across players */
BWA(vd, [4], 1.0f, 1.0f, 1.0f, 1.0f)   /* each instrument's players' detune, x */
/* the low sections' noise (celli, basses): the rosin even across the dynamics (x the light bow's base level; < 0: as
 * the others, more as the bow lightens), its air x */
BW(lonz, 16.0f)
BW(loair, 0.1f)
/* each section's level, x: halfway to Muse's balance */
BWA(secg, [8], 1.3259f, 0.8082f, 0.8082f, 0.6346f, 0.7371f, 1.2303f, 1.0f, 1.0f)
/* each body's width (pvs_body) */
BWA(sw, [4], 0.25f, 0.9f, 0.55f, 0.9f)
/* each body's own EQ, quiet (eq) and loud (eql, mixed by force: pvx_mix): up to PVX_N filters (type 0 off, 1 peak,
 * 2 low shelf, 3 high shelf; Hz, dB, Q) */
#if BOWED_FULL
/* (fitted to Muse Strings' sections on the reference voicing, 2026-12-07; basses, celli, violins, violas;
 * 2026-12-08: the violins' and violas' refitted at pp and mf, with a loud set for fff in pvx_q) */
BWA(eq, [PVS_NB][PVX_N][4], \
    {{2.0f, 69.1f, 8.16f, 0.70f}, {3.0f, 935.5f, 2.78f, 0.70f}, {1.0f, 180.9f, -5.10f, 8.00f}, {1.0f, 257.6f, -7.97f, 8.00f}, {1.0f, 703.3f, -5.46f, 1.55f}, {1.0f, 1279.3f, 5.79f, 8.00f}, {1.0f, 1051.8f, 3.08f, 2.75f}, {1.0f, 1628.5f, 2.08f, 7.42f}, {0.0f, 0.0f, 0.00f, 0.00f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 176.7f, -9.46f, 0.70f}, {3.0f, 1817.8f, 4.10f, 0.70f}, {1.0f, 112.3f, -6.56f, 4.99f}, {1.0f, 524.7f, -5.98f, 5.38f}, {1.0f, 1169.1f, -9.73f, 5.30f}, {1.0f, 3246.4f, -8.16f, 8.00f}, {1.0f, 2099.2f, 6.13f, 1.98f}, {1.0f, 7210.9f, -0.05f, 1.27f}, {1.0f, 1900.0f, -7.00f, 0.80f}, {3.0f, 8000.0f, 5.00f, 0.70f}}, \
    {{2.0f, 594.3f, -1.85f, 0.70f}, {3.0f, 2776.6f, -0.54f, 0.70f}, {1.0f, 2828.4f, -5.20f, 6.70f}, {1.0f, 659.2f, -5.00f, 4.35f}, {1.0f, 659.2f, -5.00f, 4.35f}, {1.0f, 1020.4f, 8.72f, 8.00f}, {1.0f, 1724.1f, 3.40f, 1.37f}, {1.0f, 3397.7f, 3.22f, 4.94f}, {1.0f, 190.0f, -14.00f, 2.50f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 190.4f, -12.00f, 0.70f}, {3.0f, 1577.1f, 0.36f, 0.70f}, {1.0f, 134.0f, -12.00f, 2.41f}, {1.0f, 369.1f, 12.00f, 1.97f}, {1.0f, 538.6f, -12.00f, 3.57f}, {1.0f, 1130.9f, -9.95f, 8.00f}, {1.0f, 2133.8f, 2.33f, 4.36f}, {1.0f, 2572.1f, -4.83f, 7.99f}, {1.0f, 135.0f, -10.00f, 1.20f}, {3.0f, 3000.0f, 1.50f, 0.70f}},)
BWA(eql, [PVS_NB][PVX_N][4], \
    {{2.0f, 69.1f, 8.16f, 0.70f}, {3.0f, 935.5f, 2.78f, 0.70f}, {1.0f, 180.9f, -5.10f, 8.00f}, {1.0f, 257.6f, -7.97f, 8.00f}, {1.0f, 703.3f, -5.46f, 1.55f}, {1.0f, 1279.3f, 5.79f, 8.00f}, {1.0f, 1051.8f, 3.08f, 2.75f}, {1.0f, 1628.5f, 2.08f, 7.42f}, {0.0f, 0.0f, 0.00f, 0.00f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 176.7f, -9.46f, 0.70f}, {3.0f, 1817.8f, 4.10f, 0.70f}, {1.0f, 112.3f, -6.56f, 4.99f}, {1.0f, 524.7f, -5.98f, 5.38f}, {1.0f, 1169.1f, -9.73f, 5.30f}, {1.0f, 3246.4f, -8.16f, 8.00f}, {1.0f, 2099.2f, 6.13f, 1.98f}, {1.0f, 7210.9f, -0.05f, 1.27f}, {1.0f, 1900.0f, -7.00f, 0.80f}, {3.0f, 8000.0f, 5.00f, 0.70f}}, \
    {{2.0f, 581.6f, -0.11f, 0.70f}, {3.0f, 7505.6f, 0.53f, 0.70f}, {1.0f, 5184.1f, -2.44f, 8.00f}, {1.0f, 2278.3f, 1.31f, 8.00f}, {1.0f, 2873.1f, -0.85f, 8.00f}, {1.0f, 2974.3f, -1.02f, 0.40f}, {1.0f, 2197.1f, 1.29f, 3.67f}, {1.0f, 3188.5f, 0.24f, 8.00f}, {1.0f, 190.0f, -14.00f, 2.50f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 429.0f, -9.23f, 0.70f}, {3.0f, 3744.7f, -0.57f, 0.70f}, {1.0f, 201.7f, 7.74f, 8.00f}, {1.0f, 404.2f, 12.00f, 8.00f}, {1.0f, 644.9f, -6.70f, 8.00f}, {1.0f, 1997.4f, -4.66f, 0.90f}, {1.0f, 1819.7f, 6.50f, 8.00f}, {1.0f, 201.7f, 7.74f, 8.00f}, {1.0f, 135.0f, -10.00f, 1.20f}, {3.0f, 3000.0f, 1.50f, 0.70f}},)
#else
/* (BOWED_FULL 0) each body's three peaks (pvs_shape, by force) and its fitted EQ above as one cascade */
BWA(eq, [PVS_NB][PVX_N][4], \
    {{2.0f, 69.2f, 8.16f, 0.70f}, {3.0f, 671.0f, 2.77f, 0.70f}, {1.0f, 257.6f, -7.94f, 8.00f}, {1.0f, 1239.9f, 6.34f, 2.38f}, {1.0f, 60.0f, 6.00f, 6.01f}, {1.0f, 180.9f, -5.09f, 8.08f}, {1.0f, 117.0f, 6.01f, 3.50f}, {1.0f, 679.9f, -4.84f, 1.83f}, {0.0f, 0.0f, 0.00f, 0.00f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 209.2f, -9.76f, 0.70f}, {3.0f, 943.8f, 4.12f, 0.70f}, {1.0f, 200.3f, 8.17f, 3.24f}, {1.0f, 2092.0f, 6.17f, 1.84f}, {1.0f, 1167.4f, -9.36f, 5.67f}, {1.0f, 3244.0f, -8.16f, 7.99f}, {1.0f, 525.8f, -6.01f, 6.22f}, {3.0f, 8000.0f, 5.00f, 0.70f}, {1.0f, 1900.0f, -7.00f, 0.80f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 981.0f, -1.86f, 0.70f}, {3.0f, 815.2f, -0.68f, 0.70f}, {1.0f, 2471.0f, 4.35f, 0.68f}, {1.0f, 275.0f, 6.00f, 8.09f}, {1.0f, 603.9f, 7.54f, 1.94f}, {1.0f, 654.4f, -9.44f, 4.52f}, {1.0f, 1018.0f, 9.15f, 6.98f}, {1.0f, 1782.8f, 3.17f, 1.47f}, {1.0f, 190.0f, -14.00f, 2.50f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 544.8f, -12.40f, 0.70f}, {3.0f, 500.1f, -0.37f, 0.70f}, {1.0f, 372.5f, 12.68f, 3.52f}, {1.0f, 1738.6f, 4.55f, 0.41f}, {1.0f, 421.1f, 4.07f, 0.35f}, {1.0f, 278.0f, 11.48f, 2.30f}, {1.0f, 131.7f, -12.32f, 2.72f}, {1.0f, 1152.8f, -11.92f, 3.86f}, {1.0f, 135.0f, -10.00f, 1.20f}, {3.0f, 3000.0f, 1.50f, 0.70f}},)
BWA(eql, [PVS_NB][PVX_N][4], \
    {{2.0f, 69.2f, 8.16f, 0.70f}, {3.0f, 671.0f, 2.77f, 0.70f}, {1.0f, 257.6f, -7.94f, 8.00f}, {1.0f, 1239.9f, 6.34f, 2.38f}, {1.0f, 60.0f, 6.00f, 6.01f}, {1.0f, 180.9f, -5.09f, 8.08f}, {1.0f, 117.0f, 6.01f, 3.50f}, {1.0f, 679.9f, -4.84f, 1.83f}, {0.0f, 0.0f, 0.00f, 0.00f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 209.2f, -9.76f, 0.70f}, {3.0f, 943.8f, 4.12f, 0.70f}, {1.0f, 200.3f, 8.17f, 3.24f}, {1.0f, 2092.0f, 6.17f, 1.84f}, {1.0f, 1167.4f, -9.36f, 5.67f}, {1.0f, 3244.0f, -8.16f, 7.99f}, {1.0f, 525.8f, -6.01f, 6.22f}, {3.0f, 8000.0f, 5.00f, 0.70f}, {1.0f, 1900.0f, -7.00f, 0.80f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 387.4f, -0.10f, 0.70f}, {3.0f, 859.0f, 0.61f, 0.70f}, {1.0f, 3332.9f, 2.94f, 3.60f}, {1.0f, 275.0f, 6.00f, 7.97f}, {1.0f, 503.1f, 7.27f, 3.59f}, {1.0f, 2693.2f, 0.59f, 7.06f}, {1.0f, 3013.8f, -2.24f, 0.58f}, {1.0f, 2292.4f, 6.65f, 2.11f}, {1.0f, 190.0f, -14.00f, 2.50f}, {0.0f, 0.0f, 0.00f, 0.00f}}, \
    {{2.0f, 671.0f, -9.26f, 0.70f}, {3.0f, 6507.6f, -0.95f, 0.70f}, {1.0f, 404.3f, 14.41f, 5.92f}, {1.0f, 1961.9f, 15.00f, 1.13f}, {1.0f, 505.3f, 10.47f, 4.26f}, {1.0f, 275.8f, 5.34f, 5.06f}, {1.0f, 201.6f, 12.56f, 7.44f}, {1.0f, 1904.7f, -13.28f, 1.00f}, {1.0f, 135.0f, -10.00f, 1.20f}, {3.0f, 3000.0f, 1.50f, 0.70f}},)
#endif
/* PLAYERS (MOTION, when the pad is Bowed: -100 a tight unison .. 100 a loose section): each of klmin, detx, drx, k0in,
 * inton, vs, landw and stag moves from its value above toward its value at -100 (pl_lo) or at 100 (pl_hi) */
BWA(pl_lo, [8], 0.15f, 0.4f, 0.3f, 0.1f, 0.0f, 0.08f, 0.3f, 0.4f)
BWA(pl_hi, [8], 0.9f, 1.7f, 2.0f, 0.8f, 12.0f, 0.5f, 2.0f, 1.8f)
/* MOVEMENT: the players' bows and hands as they play a held note, 0 none .. 1 as below */
BW(mv, 1.0f)
BW(mvhz, 0.09f)              /* ... the sections' breathing, Hz (each a little apart) */
BW(mvl, 0.5f)                /* ... the level's share of it (the tone takes all of it) */
BW(vrd, 0.1f)                /* the vibrato wider: quicker, by this x its widening */
BW(vrw, 0.25f)               /* ... its rate's own wander, x (each player's rate its own, a little unsteady) */
BW(vhlo, 4.0f)               /* ... its rate kept within these, Hz */
BW(vhhi, 8.0f)
BW(vbf, 0.06f)               /* ... in the tone: the bow's force with it, +- this (the instrument rocking) */
BW(vbl, 0.03f)               /* ... the level with it, +- this */
BW(vbd, 0.0f)                /* ... the fingertip's damping, twice a cycle: the bow's corner +- this (a flutter: off) */
BW(vir, 0.5f)                /* ... from senza at no intensity to its whole width at this (the dynamic's, or its own:
                              * dr_bowed_intensity) */
BW(vtop, 0.6f)               /* ... and reaching further above the note than below, by this x its widening */
/* ... each instrument's (violins, violas, celli, basses): the frog's weight against the tip's (the force, +- this);
 * the swell to a stroke's middle (x); the vibrato's width following it and the breathing (+- this); the section
 * breathing together (the force, +- this); its strokes' length, x */
BWA(mvi, [4][5], {0.10f, 0.12f, 0.6f, 0.08f, 1.0f}, {0.10f, 0.12f, 0.6f, 0.08f, 1.0f}, {0.06f, 0.12f, 1.0f, 0.08f, 1.1f}, {0.05f, 0.08f, 0.4f, 0.08f, 0.75f})
/* CHANGES: glides by the interval: whole up to this (semitones), none from this, but still this share of the
 * players gliding on a leap */
BW(gli0, 2.0f)
BW(gli1, 7.0f)
BW(glbig, 0.1f)
BW(glq, 0.6f)                /* a change this soon after the last (s), a run: no glide, slurred this often */
BW(slq, 0.9f)
BWA(rui, [4], 1.0f, 1.0f, 0.2f, 0.2f)   /* a turn's irregular slipping, each instrument's, x rux */
BW(shl, 0.012f)              /* a shift's slide: longer by this (s) a semitone past a fourth */
BW(shs, 0.6f)                /* onto another string with the hand moving: how often heard as a slide on the new one */
BW(shw, 0.5f)                /* a slide's bow: lighter and quieter by this (less when loud) */
BW(ghd, 0.3f)                /* the note left: its corner down to this x as it fades */
BWA(lgp, [4], 0.5f, 0.15f, 0.15f, 0.35f)   /* a leap from gli1 on, legato: the share of players sliding the whole way (violins, violas, celli, basses) */
BW(ghb, 0.6f)                /* ... its corner, x the player's as it starts */
BW(fol, 0.9f)                /* a section's players making a change the way its leader did (the first of them): how often */
BW(gru, 1.2f)                /* a change, a slide or a glide: the slipping unsteady through it (as rux: the octave over the
                              * fundamental, more noise; up to 1.8) */
BW(gsl, 0.8f)                /* a glide in the same bow (not turned): how often */
BW(xct, 0.035f)              /* a change onto another string: the bow rolling over (s, x 0.75 .. 1.25) */
BW(chd, 0.35f)               /* a change's dip as it moves (less when loud; a slide's own: shw) */
BW(rulo, 140.0f)             /* a turn's irregular slipping lasts its periods, but on a low note as at this pitch at most (Hz) */
BW(shdn, 1.0f)               /* a slide down: the bow let go as it starts, held light and darker, leaning in a little near the end (past a whole tone, full from a fifth; 0: as up) */
BW(rlt, 0.22f)               /* a player letting go: the bow lifted, its sound falling (tau, s, x the pad's Release; 0: as Snap) */
BWA(rgn, [4][3], {0.0f, 0.0f, 1.0f}, {40.0f, 52.0f, -0.6f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f})   /* each body's ninth filter (eq, eql) by its players' notes: x the third value up to the first note, full from the second (basses, celli, violins, violas; first = second: always full) */
BW(vop, 0.1f)                /* the lowest open string's vibrato, x (only what rocking the hand gives it; nothing else can take its note) */
BWA(csx, [4][6], {1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f}, {1.5f, 0.75f, 0.75f, 0.0f, 2.0f, 1.4f}, {1.8f, 0.65f, 0.65f, 0.0f, 2.5f, 1.6f}, {2.2f, 0.5f, 0.55f, 0.0f, 3.0f, 1.8f})   /* each instrument's changes (violins, violas, celli, basses): the turn's bloom out of it, x; its dip, x; its lighter tone, x; slurred more often, + this share; the finger's change, x its time; a glide, x its time */
BW(ctp, 0.7f)                /* a change's turn when quiet: its dip shallower by this x (1 - F)^2 (a light, slow bow turns almost unheard) */
