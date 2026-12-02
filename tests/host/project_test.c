/* SPDX-License-Identifier: GPL-3.0-only */
/* The project's formats: a 0.1 project (19, 16 scenes) and v0.2's first (20) load as banks: scenes 1-12 in
 * bank A, 13-16 as B1-B4, the noise Colour (0 / 1 in 19) turned into the blend (0 / 100). A saved v0.2
 * project (21) and its banks come back as they were; older formats give the defaults. */
#include <stdio.h>
#include <string.h>
#include "../../firmware/src/app/app.h"

static uint8_t store[OBJ_NOBJ][PLAT_STORE_MAX];
static int store_n[OBJ_NOBJ] = {0};
static uint32_t store_buf[PLAT_STORE_MAX / 4u];
void *plat_store_buf(void) { return store_buf; }
int plat_store_load(uint32_t obj, void *dst, uint32_t max)
{
    int n = store_n[obj];
    if (!n)
        return -1;
    if ((uint32_t)n > max)
        n = (int)max;
    memcpy(dst, store[obj], (size_t)n);
    return n;
}
static int fail_obj = -1;                       /* a save of this object fails (a power cut, say) */
int plat_store_save(uint32_t obj, const void *src, uint32_t len)
{
    if ((int)obj == fail_obj)
        return -1;
    memcpy(store[obj], src, len);
    store_n[obj] = (int)len;
    return 0;
}

#include "../../firmware/src/app/project.c"

/* the layouts from 41 on, with fewer values a sound (project.c reads them by their count) */
#define OLD_PROJ(np)                                                                                                    \
    struct {                                                                                                            \
        uint32_t magic, format;                                                                                         \
        int16_t par[np];                                                                                                \
        uint8_t leds, bank, mtime;                                                                                      \
        uint8_t gkey_old[4];                                                                                            \
        uint8_t seen[2];                                                                                                \
        int8_t tun_off[3];                                                                                              \
        uint8_t rsv[4];                                                                                                 \
        uint16_t scene_used;                                                                                            \
        int16_t scene[NSCENES][np];                                                                                     \
        player_t pl;                                                                                                    \
    }
#define OLD_BANK(n, np)                                                                                                 \
    struct {                                                                                                            \
        uint32_t magic, format;                                                                                         \
        uint16_t used, rsv;                                                                                             \
        int16_t scene[n][np];                                                                                           \
    }
typedef OLD_PROJ(NP46) proj_v46_t;
typedef OLD_BANK(NSCENES, NP46) bank_v46_t;
typedef OLD_BANK(NPLAY, NP46) bank8_v46_t;
typedef OLD_PROJ(NP47) proj_v47_t;
typedef OLD_BANK(NSCENES, NP47) bank_v47_t;
typedef OLD_BANK(NPLAY, NP47) bank8_v47_t;
typedef OLD_PROJ(NP48) proj_v48_t;

/* a project as 23-31 saved it: 98 values a sound (before the delay's drive) */
static void store_v31(const project_t *p)
{
    static proj_v31_t o;
    int i;
    memset(&o, 0, sizeof o);
    o.magic = p->magic;
    o.format = p->format;
    memcpy(o.par, p->par, sizeof o.par);
    o.leds = p->leds;
    o.bank = p->bank;
    o.mtime = p->mtime;
    o.scene_used = p->scene_used;
    for (i = 0; i < NSCENES; i++)
        memcpy(o.scene[i], p->scene[i], sizeof o.scene[i]);
    memcpy(store[OBJ_PROJ], &o, sizeof o);
    store_n[OBJ_PROJ] = (int)sizeof o;
}

static int fails;
static void check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static void old_project(uint32_t format)       /* 16 scenes of 78 values, as 0.1 saved them; scene n's pitch 3000 + n */
{
    static proj_v20_t o;
    int i, k;
    memset(&o, 0, sizeof o);
    o.magic = PROJ_MAGIC;
    o.format = format;
    for (k = 0; k < NP21; k++)
        o.par[k] = dr_param_info(k)->def;
    o.par[DR_GP(0, GP_PITCH)] = 4321;
    o.par[DR_GP(0, GP_NCOLOR)] = format == 19u ? 1 : 100;
    o.par[DR_GP(1, GP_NCOLOR)] = 0;
    o.leds = 1;
    o.scene_used = 1u << 0 | 1u << 11 | 1u << 12 | 1u << 15;
    for (i = 0; i < 16; i++) {
        for (k = 0; k < NP21; k++)
            o.scene[i][k] = o.par[k];
        o.scene[i][DR_GP(0, GP_PITCH)] = (int16_t)(3000 + i);
        o.scene[i][DR_GP(1, GP_NCOLOR)] = format == 19u ? 1 : 100;
    }
    memset(store_n, 0, sizeof store_n);
    memcpy(store[OBJ_PROJ], &o, sizeof o);
    store_n[OBJ_PROJ] = (int)sizeof o;
}

int main(void)
{
    const int16_t *a1, *a12, *b1, *b4;
    old_project(19u);
    check("a 0.1 project loads", project_load() == 0);
    check("now format 49, on bank A", proj.format == 49u && PROJ_FORMAT == 49u && proj.bank == 0 && proj.mtime == MTIME_DEF);
    check("a value 0.1 didn't have (Weight's depth) at its default", proj.par[P_PAD_ATT] == dr_param_info(P_PAD_ATT)->def);
    check("its sound is kept", proj.par[DR_GP(0, GP_PITCH)] == 4321);
    check("Colour pink (1) becomes 100, white stays 0",
          proj.par[DR_GP(0, GP_NCOLOR)] == 100 && proj.par[DR_GP(1, GP_NCOLOR)] == 0);
    a1 = scene_get(0, 0);
    a12 = scene_get(0, 1);                     /* (v0.3: keys 9-12 are gestures, so A12 moved to A2) */
    b1 = scene_get(1, 0);
    b4 = scene_get(1, 3);
    check("scene 1 is A1; scene 12 moved to A2 (keys 9-12 are gestures)", a1 && a12 && a1[DR_GP(0, GP_PITCH)] == 3000 &&
                                                 a12[DR_GP(0, GP_PITCH)] == 3011 && !scene_has(0, 11));
    check("scenes 13 and 16 are B1 and B4", b1 && b4 && b1[DR_GP(0, GP_PITCH)] == 3012 &&
                                                b4[DR_GP(0, GP_PITCH)] == 3015);
    check("empty ones stay empty (A3, B2, C1); 0.2's six dropped Presets in F1-F6",
          !scene_get(0, 2) && !scene_get(1, 1) && !scene_get(2, 0) && scene_has(BANK_D + 2, 0) &&
              scene_has(BANK_D + 2, 5) && !scene_has(BANK_D + 2, 6) && proj_note_presets == 6);
    check("the scenes' Colours converted, B's too", a1[DR_GP(1, GP_NCOLOR)] == 100 && b4[DR_GP(1, GP_NCOLOR)] == 100);
    check("saved: the project and banks B and C written", project_save() == 0 && store_n[OBJ_PROJ] == (int)sizeof(project_t) &&
                                                       store_n[OBJ_BANKB] == (int)sizeof(bank_t) &&
                                                       store_n[OBJ_BANKC] == (int)sizeof(bank_t));
    proj.par[DR_GP(0, GP_PITCH)] = 5000;
    check("a scene into C3", scene_put(2, 2) == 0 && scene_get(2, 2) && project_save() == 0 && store_n[OBJ_BANKC]);
    check("no Preset can be saved over (P3, P16)", scene_put(BANK_PRESETS, 2) != 0 &&
                                                       scene_put(BANK_PRESETS2, PRESET_LOCKED - NPLAY) != 0 &&
                                                       scene_get(BANK_PRESETS2, PRESET_LOCKED - NPLAY)[DR_GP(0, GP_WAVE)] == 50);
    proj.bank = 2;
    project_save();
    {   /* a P3 saved over before 2026-10-19 (OBJ_BANKP): moved to C's first empty slot (C1: C3 stored over), P3 the
         * firmware's */
        static bank_t bp;
        int i;
        memset(&bp, 0, sizeof bp);
        bp.magic = BANK_MAGIC;
        bp.format = PROJ_FORMAT;
        bp.used = 1u << 2;
        for (i = 0; i < DR_NPARAMS; i++)
            bp.scene[2][i] = dr_param_info(i)->def;
        bp.scene[2][DR_GP(0, GP_PITCH)] = 4321;
        memcpy(store[OBJ_BANKP], &bp, sizeof bp);
        store_n[OBJ_BANKP] = (int)sizeof bp;
    }
    memset(&proj, 0, sizeof proj);
    check("reloaded: as saved", project_load() == 0 && proj.bank == 2 && scene_get(1, 3) &&
                                    scene_get(1, 3)[DR_GP(0, GP_PITCH)] == 3015 && scene_get(2, 2) &&
                                    scene_get(2, 2)[DR_GP(0, GP_PITCH)] == 5000 && scene_get(0, 1));
    check("... the P3 saved over now in C1, P3 the firmware's", scene_get(2, 0) &&
                                                     scene_get(2, 0)[DR_GP(0, GP_PITCH)] == 4321 &&
                                                     scene_get(BANK_PRESETS, 2)[DR_GP(0, GP_PITCH)] != 4321);
    check("... and saved: C and the emptied Presets object", project_save() == 0 &&
                                                     ((bank_t *)store[OBJ_BANKP])->used == 0 &&
                                                     (((bank_t *)store[OBJ_BANKC])->used & (1u << 0)));
    {   /* PR #14's (23): the same layout, the gestures Beat, Heat, Converge, Wash */
        static project_t p23;
        p23 = proj;
        p23.format = 23u;
        p23.par[P_WANDER] = 40;                /* Bloom then: gone */
        p23.par[P_FEEDBACK] = 40;
        p23.par[P_PAD_REL] = 70;              /* Heat's depth then; out of Shift's range now */
        p23.par[P_GL_0] = 100;            /* Beat latched then */
        store_v31(&p23);
        check("PR #14's project (23) loads: its sound kept, the gestures at their defaults, the set macros gone",
              project_load() == 0 && proj.par[P_FEEDBACK] == 40 && proj.par[P_WANDER] == 0 && proj.par[P_PAD_REL] == dr_param_info(P_PAD_REL)->def &&
                  proj.par[P_SHIFT_MOVE] == 1400 &&
                  proj.par[P_GL_0] == 0 && proj.par[P_SPACE] == 0);
        p23 = proj;                            /* PR #18's (24): the long swells */
        p23.format = 24u;
        p23.par[P_THICK] = 70;                 /* a swell's time then: the live macros' slot now */
        p23.par[P_PAD_REL] = 2;                   /* Shift's move then (a 4th down) */
        p23.par[P_GL_3] = 100;
        store_v31(&p23);
        check("PR #18's project (24) loads: the old swells' slots at rest, Shift's move moved, the latches let go",
              project_load() == 0 && proj.par[P_THICK] == 0 &&
                  proj.par[P_SHIFT_MOVE] == 200 && proj.par[P_PAD_REL] == dr_param_info(P_PAD_REL)->def &&
                  proj.par[P_GL_3] == 0);
    }
    {   /* PR #24's (29): Tuning was one setting; now each Interval has its just one */
        static project_t p29;
        p29 = proj;
        p29.format = 29u;
        p29.par[DR_GP(0, GP_INTERVAL)] = 7;    /* +5th then */
        p29.par[DR_GP(1, GP_INTERVAL)] = 3;    /* unison then */
        p29.par[P_II_OUT] = 1;
        store_v31(&p29);
        check("PR #24's project (29) loads: a just +5th stays just, unison stays unison, Tuning folded in",
              project_load() == 0 && proj.par[DR_GP(0, GP_INTERVAL)] == 13 &&
                  proj.par[DR_GP(1, GP_INTERVAL)] == DR_IV_UNISON && proj.par[P_II_OUT] == 0);
    }
    {   /* 0.2-beta's (30): Level was linear; now squared, the same loudness at 10 sqrt(v), the scenes' too */
        static project_t p30;
        p30 = proj;
        p30.format = 30u;
        p30.par[DR_GP(0, GP_LEVEL)] = 57;
        p30.par[DR_GP(1, GP_LEVEL)] = 37;
        p30.scene_used |= 1u;
        p30.scene[0][DR_GP(0, GP_LEVEL)] = 100;
        p30.scene[0][DR_GP(1, GP_LEVEL)] = 1;
        store_v31(&p30);
        check("0.2-beta's project (30) loads: Level 57 / 37 is 75 / 61 on the new taper, a scene's 100 / 1 is 100 / 10",
              project_load() == 0 && proj.par[DR_GP(0, GP_LEVEL)] == 75 && proj.par[DR_GP(1, GP_LEVEL)] == 61 &&
                  proj.scene[0][DR_GP(0, GP_LEVEL)] == 100 && proj.scene[0][DR_GP(1, GP_LEVEL)] == 10);
    }
    {   /* 0.2's (31): 98 values a sound; the delay's drive comes in at 0 (off), everything else kept, bank B's too */
        static project_t p31;
        static bank_v31_t b31;
        p31 = proj;
        p31.format = 31u;
        p31.par[P_PRESS_SENS] = 63;
        p31.par[DR_GP(1, GP_CUTOFF)] = 432;
        p31.scene_used |= 1u << 4;
        p31.scene[4][P_DLY_TIME] = 77;
        p31.scene[4][P_PRESS_SENS] = 21;
        store_v31(&p31);
        memset(&b31, 0, sizeof b31);
        b31.magic = BANK_MAGIC;
        b31.format = 31u;
        b31.used = 1u << 2;
        memcpy(b31.scene[2], p31.par, sizeof b31.scene[2]);
        b31.scene[2][P_REV_LEN] = 91;
        memcpy(store[OBJ_BANKB], &b31, sizeof b31);
        store_n[OBJ_BANKB] = (int)sizeof b31;
        check("0.2's project (31) loads: its sound and A5 kept, the delay's drive off",
              project_load() == 0 && proj.par[P_PRESS_SENS] == 63 && proj.par[DR_GP(1, GP_CUTOFF)] == 432 &&
                  proj.par[P_DLY_DRIVE] == 0 && scene_get(0, 4) && scene_get(0, 4)[P_DLY_TIME] == 77 &&
                  scene_get(0, 4)[P_PRESS_SENS] == 21 && scene_get(0, 4)[P_DLY_DRIVE] == 0);
        check("... B3 as it was, its drive off", scene_get(1, 2) && scene_get(1, 2)[P_REV_LEN] == 91 &&
                                                   scene_get(1, 2)[P_DLY_DRIVE] == 0 &&
                                                   scene_get(1, 2)[P_PRESS_SENS] == 63);
        check("... the tips on the knobs 0.3 moved still to come (a new FM-1 starts with them seen)",
              !(proj.seen[1] & SEEN1_MOVED) && (project_defaults(), (proj.seen[1] & SEEN1_MOVED) == SEEN1_MOVED));
        project_load();
        store_n[OBJ_BANKB] = 0;
    }
    {   /* PR #10's (21): bank A in the project, B in its own object, 78 values each */
        static proj_v21_t p21;
        static bank_v21_t b21;
        int k;
        memset(&p21, 0, sizeof p21);
        memset(&b21, 0, sizeof b21);
        p21.magic = PROJ_MAGIC;
        p21.format = 21u;
        for (k = 0; k < NP21; k++)
            p21.par[k] = b21.scene[2][k] = p21.scene[5][k] = dr_param_info(k)->def;
        p21.par[DR_GP(1, GP_PITCH)] = 4444;
        p21.bank = 1;
        p21.scene_used = 1u << 5;
        p21.scene[5][DR_GP(0, GP_PITCH)] = 3333;
        b21.magic = BANK_MAGIC;
        b21.format = 21u;
        b21.used = 1u << 2;
        b21.scene[2][DR_GP(0, GP_PITCH)] = 2222;
        memset(store_n, 0, sizeof store_n);
        memcpy(store[OBJ_PROJ], &p21, sizeof p21);
        store_n[OBJ_PROJ] = (int)sizeof p21;
        memcpy(store[OBJ_BANKB], &b21, sizeof b21);
        store_n[OBJ_BANKB] = (int)sizeof b21;
        check("PR #10's project (21) loads, its sound and bank kept",
              project_load() == 0 && proj.par[DR_GP(1, GP_PITCH)] == 4444 && proj.bank == 1);
        check("... A6 and B3 as they were, the macros at their defaults",
              scene_get(0, 5) && scene_get(0, 5)[DR_GP(0, GP_PITCH)] == 3333 && scene_get(1, 2) &&
                  scene_get(1, 2)[DR_GP(0, GP_PITCH)] == 2222 && scene_get(1, 2)[P_WANDER] == 0 &&
                  scene_get(1, 2)[P_PAD_REL] == dr_param_info(P_PAD_REL)->def);
        check("... and B written again in the new layout on the next save",
              project_save() == 0 && store_n[OBJ_BANKB] == (int)sizeof(bank_t));
    }
    {   /* PR #12's (22): the macros, 94 values a sound; the effects' four take their defaults */
        static proj_v22_t p22;
        static bank_v22_t b22;
        int k;
        memset(&p22, 0, sizeof p22);
        memset(&b22, 0, sizeof b22);
        p22.magic = PROJ_MAGIC;
        p22.format = 22u;
        for (k = 0; k < NP22; k++)
            p22.par[k] = b22.scene[0][k] = p22.scene[1][k] = dr_param_info(k)->def;
        p22.par[P_WANDER] = 60;
        p22.par[P_FEEDBACK] = 60;
        p22.par[P_REV_TYPE] = 1;
        p22.bank = 2;
        p22.scene_used = 1u << 1;
        p22.scene[1][P_GL_3] = 100;
        b22.magic = BANK_MAGIC;
        b22.format = 22u;
        b22.used = 1u;
        b22.scene[0][P_CHAR] = 77;
        memset(store_n, 0, sizeof store_n);
        memcpy(store[OBJ_PROJ], &p22, sizeof p22);
        store_n[OBJ_PROJ] = (int)sizeof p22;
        memcpy(store[OBJ_BANKC], &b22, sizeof b22);
        store_n[OBJ_BANKC] = (int)sizeof b22;
        check("PR #12's project (22) loads: its sound, reverb type and bank kept, the set macros gone, Gesture time at its default",
              project_load() == 0 && proj.par[P_FEEDBACK] == 60 && proj.par[P_WANDER] == 0 && proj.par[P_REV_TYPE] == 1 && proj.bank == 2 &&
                  proj.mtime == MTIME_DEF && proj.par[P_REV_LEN] == dr_param_info(P_REV_LEN)->def);
        check("... A2 and C1 as they were, the new values and the gestures at their defaults",
              scene_get(0, 1) && scene_get(0, 1)[P_GL_3] == 0 && scene_get(2, 0) &&
                  scene_get(2, 0)[P_CHAR] == 77 && scene_get(2, 0)[P_DLY_TYPE] == 3 &&
                  scene_get(2, 0)[P_PRESS_SENS] == 50);
        check("... and C written again in the new layout on the next save",
              project_save() == 0 && store_n[OBJ_BANKC] == (int)sizeof(bank_t));
    }
    old_project(20u);
    check("v0.2's first (20) loads, Colours as they were",
          project_load() == 0 && proj.par[DR_GP(0, GP_NCOLOR)] == 100 && scene_get(1, 0) &&
              scene_get(1, 0)[DR_GP(1, GP_NCOLOR)] == 100);
    {   /* 32 (#38, #39): 99 values a sound, the delay types then Tape, Wide, Ping-pong, Clean, Grain, Self; now Clean,
         * Wide, Ping-pong, Tape, Grain, Self */
        static proj_v32_t p32;
        static bank_v32_t b32;
        int i;
        memset(&p32, 0, sizeof p32);
        memset(&b32, 0, sizeof b32);
        p32.magic = PROJ_MAGIC;
        p32.format = 32u;
        b32.magic = BANK_MAGIC;
        b32.format = 32u;
        for (i = 0; i < NP32; i++)
            p32.par[i] = p32.scene[0][i] = p32.scene[1][i] = b32.scene[0][i] = dr_param_info(i)->def;
        p32.par[P_DLY_TYPE] = 3;                   /* Clean then */
        p32.scene[0][P_DLY_TYPE] = 0;              /* Tape */
        p32.scene[1][P_DLY_TYPE] = 4;              /* Grain: the same */
        p32.scene_used = 3u;
        b32.scene[0][P_DLY_TYPE] = 1;              /* Wide: the same */
        b32.used = 1u;
        memset(store_n, 0, sizeof store_n);
        memcpy(store[OBJ_PROJ], &p32, sizeof p32);
        store_n[OBJ_PROJ] = (int)sizeof p32;
        memcpy(store[OBJ_BANKB], &b32, sizeof b32);
        store_n[OBJ_BANKB] = (int)sizeof b32;
        check("32's delay types, in the new order: Clean and Tape trade places, the others stay",
              project_load() == 0 && proj.par[P_DLY_TYPE] == 0 && scene_get(0, 0)[P_DLY_TYPE] == 3 &&
                  scene_get(0, 1)[P_DLY_TYPE] == 4 && scene_get(1, 0)[P_DLY_TYPE] == 1);
        check("... the reverb's route (new in 33) as it was: both the drones and their echoes into it",
              proj.par[P_DLY_ROUTE] == 0 && scene_get(0, 0)[P_DLY_ROUTE] == 0 && scene_get(1, 0)[P_DLY_ROUTE] == 0);
        check("... and written again in 33 on the next save", project_save() == 0 && store_n[OBJ_BANKB] == (int)sizeof(bank_t));
    }
    {   /* 34 (#43): 101 values a sound, before the LFO's, the delay's and the scenes' clock values */
        static proj_v34_t p34;
        int i;
        memset(&p34, 0, sizeof p34);
        p34.magic = PROJ_MAGIC;
        p34.format = 34u;
        for (i = 0; i < NP34; i++)
            p34.par[i] = dr_param_info(i)->def;
        p34.par[P_PULSE_DIV] = 6;
        memset(store_n, 0, sizeof store_n);
        memcpy(store[OBJ_PROJ], &p34, sizeof p34);
        store_n[OBJ_PROJ] = (int)sizeof p34;
        check("34 loads: the Swell's division kept, the new clock values at their defaults (4 bars, 1/4, 4 bars)",
              project_load() == 0 && proj.par[P_PULSE_DIV] == 6 && proj.par[P_LFO_DIV] == 3 && proj.par[P_DLY_NOTE] == 5 &&
                  proj.par[P_SCENE_BARS] == 2);
    }
    {   /* 33 (#40-#42): 100 values a sound, before the Swell's division */
        static proj_v33_t p33;
        int i;
        memset(&p33, 0, sizeof p33);
        p33.magic = PROJ_MAGIC;
        p33.format = 33u;
        for (i = 0; i < NP33; i++)
            p33.par[i] = p33.scene[0][i] = dr_param_info(i)->def;
        p33.par[P_PULSE_RATE] = 40;
        p33.par[P_DLY_ROUTE] = 2;
        p33.scene_used = 1u;
        memset(store_n, 0, sizeof store_n);
        memcpy(store[OBJ_PROJ], &p33, sizeof p33);
        store_n[OBJ_PROJ] = (int)sizeof p33;
        check("33 loads: its values kept, the Swell's division at its default (8 bars)",
              project_load() == 0 && proj.par[P_PULSE_RATE] == 40 && proj.par[P_DLY_ROUTE] == 2 &&
                  proj.par[P_PULSE_DIV] == 2 && scene_get(0, 0)[P_PULSE_DIV] == 2);
    }
    old_project(18u);
    check("format 18 gives the defaults", project_load() == -1 && !scene_get(0, 0) && !scene_get(1, 0));
    {   /* a P2 saved over before 2026-10-19 in an older format (31): moved scene by scene from the load buffer; and the
         * old Presets object is rewritten only once the scene's new home is on the flash (2026-10-27) */
        static bank_v31_t bp;
        int i;
        project_defaults();
        proj.bank = 0;
        project_save();
        memset(&bp, 0, sizeof bp);
        bp.magic = BANK_MAGIC;
        bp.format = 31u;
        bp.used = 1u << 1;
        for (i = 0; i < NP31; i++)
            bp.scene[1][i] = dr_param_info(i)->def;
        bp.scene[1][DR_GP(0, GP_PITCH)] = 4444;
        memcpy(store[OBJ_BANKP], &bp, sizeof bp);
        store_n[OBJ_BANKP] = (int)sizeof bp;
        check("an old-format P2 saved over loads into C1 (a new FM-1's C is empty: P9-P12 in their own bank)",
              project_load() == 0 && scene_get(2, 0) && scene_get(2, 0)[DR_GP(0, GP_PITCH)] == 4444);
        fail_obj = OBJ_BANKC;
        check("... C's save failing: the old Presets object keeps P2", project_save() != 0 &&
                                                         (((bank_v31_t *)store[OBJ_BANKP])->used & (1u << 1)));
        fail_obj = -1;
        check("... saved: C holds it, then the old Presets object lets it go", project_save() == 0 &&
                                                         (((bank_t *)store[OBJ_BANKC])->used & (1u << 0)) &&
                                                         ((bank_v31_t *)store[OBJ_BANKP])->used == 0);
        memset(&proj, 0, sizeof proj);
        check("... and reloaded: in C1 once, not moved again", project_load() == 0 && scene_get(2, 0) &&
                                                         scene_get(2, 0)[DR_GP(0, GP_PITCH)] == 4444 && !scene_has(2, 1));
    }
    {   /* a Preset is built when it's asked for: the same values as the table, each time */
        const int16_t *a = scene_get(BANK_PRESETS, 4);
        int16_t p5[DR_NPARAMS];
        memcpy(p5, a, sizeof p5);
        scene_get(BANK_PRESETS, 9);
        check("a Preset built again is the same", memcmp(scene_get(BANK_PRESETS, 4), p5, sizeof p5) == 0 &&
                                                     scene_has(BANK_PRESETS, 7) && !scene_has(BANK_PRESETS, 8));
    }
    {   /* 0.3: keys 9-12 are gestures. A format-35 project with scenes on A10, A11 and B12: they move to the first
         * empty keys 1-8 (A's own first, then B's); P9-P12 are copied into C's empty keys; nothing over a scene */
        static proj_v35_t o;
        static bank_v35_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 35u;
        o.bank = 0;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP35; k++)
            o.par[k] = dr_param_info(k)->def;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP35; k++)
                o.scene[i][k] = dr_param_info(k)->def;
        o.scene_used = 0x0FFu | 1u << 9 | 1u << 10;    /* A1-A8 full, and A10, A11 */
        o.scene[9][DR_GP(0, GP_PITCH)] = 4100;
        o.scene[10][DR_GP(0, GP_PITCH)] = 4200;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 35u;
        bb.used = 1u << 11 | 1u << 0;                  /* B1 and B12 */
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP35; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[11][DR_GP(0, GP_PITCH)] = 4300;
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("0.3: a format-35 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... A10, A11 to B2, B3 (A full); B12 to B4", scene_get(1, 1) && scene_get(1, 1)[DR_GP(0, GP_PITCH)] == 4100 &&
                                                       scene_get(1, 2)[DR_GP(0, GP_PITCH)] == 4200 &&
                                                       scene_get(1, 3)[DR_GP(0, GP_PITCH)] == 4300 &&
                                                       !scene_has(0, 9) && !scene_has(1, 11) && proj_note_moved == 3);
        {
            static int16_t f1[DR_NPARAMS], f6[DR_NPARAMS];
            changes_build(f1, OLD02_CHANGES[0], OLD02_N);
            changes_build(f6, OLD02_CHANGES[5], OLD02_N);
            check("... 0.2's dropped Presets into F1-F6 (Eerie .. Metal), C untouched", proj_note_presets == 6 &&
                      memcmp(scene_get(BANK_D + 2, 0), f1, sizeof f1) == 0 &&
                      memcmp(scene_get(BANK_D + 2, 5), f6, sizeof f6) == 0 && !scene_has(BANK_D + 2, 6) &&
                      !scene_has(2, 0) && f1[DR_GP(1, GP_MODE)] == DR_BP && f6[P_SYNC] == 1);
        }
        check("... the new latches at their defaults", proj.par[P_GL_4] == 0 && proj.par[P_GL_7] == 0);
        check("... saved and reloaded: as moved, nothing moved again", project_save() == 0 && project_load() == 0 &&
                                                       proj_note_moved == 0 && proj_note_presets == 0 &&
                                                       scene_get(1, 3)[DR_GP(0, GP_PITCH)] == 4300 &&
                                                       scene_has(BANK_D + 2, 5) && !scene_has(BANK_D + 2, 6));
    }
    {   /* the same, its first save cut short after the banks (the review, 2026-10-28): the project still 35 on the
         * flash, B, C and F already written. Loaded again: A's scenes move within A only, F isn't filled twice */
        static proj_v35_t o;
        int i, k;
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 35u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP35; k++)
            o.par[k] = dr_param_info(k)->def;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP35; k++)
                o.scene[i][k] = dr_param_info(k)->def;
        o.scene_used = 0x07Fu | 1u << 9;               /* A1-A7, and A10 (moved to B before the cut) */
        o.scene[9][DR_GP(0, GP_PITCH)] = 4100;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;             /* B and C as the save before left them (format 36) */
        check("a cut-short first save: loads", project_load() == 0);
        check("... A10 to A8 (within A), not to B again", scene_has(0, 7) && scene_get(0, 7)[DR_GP(0, GP_PITCH)] == 4100 &&
                                                         proj_note_moved == 1 && proj_note_presets == 0);
        check("... F holds 0.2's Presets once (F7 empty)", scene_has(BANK_D + 2, 5) && !scene_has(BANK_D + 2, 6));
    }
    {   /* A, B and C full on keys 1-8 (Evan, 2026-11-14): A10, B11 and C12 go to D1-D3, none left unplayed. The first
         * save cut short after D, E and F: loaded again, the three found in D, not copied twice; nothing lost */
        static proj_v35_t o;
        static bank_v35_t bb;
        int i, k, j;
        memset(store_n, 0, sizeof store_n);
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 35u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP35; k++)
            o.par[k] = dr_param_info(k)->def;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP35; k++)
                o.scene[i][k] = dr_param_info(k)->def;
        o.scene_used = 0x0FFu | 1u << 9;               /* A1-A8 and A10 */
        o.scene[9][DR_GP(0, GP_PITCH)] = 4100;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        for (j = 0; j < 2; j++) {                      /* B1-B8 and B11; C1-C8 and C12 */
            memset(&bb, 0, sizeof bb);
            bb.magic = BANK_MAGIC;
            bb.format = 35u;
            bb.used = (uint16_t)(0x0FFu | 1u << (10 + j));
            for (i = 0; i < NSCENES; i++)
                for (k = 0; k < NP35; k++)
                    bb.scene[i][k] = dr_param_info(k)->def;
            bb.scene[10 + j][DR_GP(0, GP_PITCH)] = (int16_t)(4200 + 100 * j);
            memcpy(store[j ? OBJ_BANKC : OBJ_BANKB], &bb, sizeof bb);
            store_n[j ? OBJ_BANKC : OBJ_BANKB] = (int)sizeof bb;
        }
        check("banks 1-3 full: loads", project_load() == 0);
        check("... A10, B11, C12 to D1, D2, D3, none unplayed",
              scene_has(BANK_D, 0) && scene_get(BANK_D, 0)[DR_GP(0, GP_PITCH)] == 4100 &&
              scene_has(BANK_D, 1) && scene_get(BANK_D, 1)[DR_GP(0, GP_PITCH)] == 4200 &&
              scene_has(BANK_D, 2) && scene_get(BANK_D, 2)[DR_GP(0, GP_PITCH)] == 4300 && !scene_has(BANK_D, 3) &&
              !scene_has(BANK_D + 1, 0) && proj_note_moved == 3 && proj_note_stored == 0 &&
              !scene_has(0, 9) && !scene_has(1, 10) && !scene_has(2, 11));
        fail_obj = OBJ_BANKB;                          /* the power goes as B is written */
        check("... the first save cut short after D, E and F", project_save() != 0 && store_n[OBJ_BANKD] > 0 &&
                                                          ((const bank_v35_t *)store[OBJ_BANKB])->format == 35u);
        fail_obj = -1;
        check("... loaded again: the three found in D, not copied twice",
              project_load() == 0 && proj_note_moved == 3 && proj_note_stored == 0 &&
              scene_get(BANK_D, 2)[DR_GP(0, GP_PITCH)] == 4300 && !scene_has(BANK_D, 3) && !scene_has(BANK_D + 1, 0) &&
              !scene_has(0, 9) && !scene_has(1, 10) && !scene_has(2, 11));
        check("... saved and reloaded: nothing moves, all three in D", project_save() == 0 && project_load() == 0 &&
                                                          proj_note_moved == 0 && scene_has(BANK_D, 2) &&
                                                          !scene_has(BANK_D, 3) && scene_has(1, 7) && scene_has(2, 7));
    }
    {   /* format 36 (108 values): loads, its sounds kept, each drone's sub wave the square it was (2026-10-28) */
        static proj_v36_t o;
        static bank_v36_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 36u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP36; k++)
            o.par[k] = dr_param_info(k)->def;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP36; k++)
                o.scene[i][k] = dr_param_info(k)->def;
        o.par[DR_GP(1, GP_PITCH)] = 6100;
        o.par[P_GL_7] = 40;
        o.scene_used = 0x003u;
        o.scene[1][DR_GP(0, GP_PITCH)] = 4400;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 36u;
        bb.used = 1u << 2;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP36; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[2][DR_GP(0, GP_PITCH)] = 4500;
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("a format-36 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... its sound and scenes kept", proj.par[DR_GP(1, GP_PITCH)] == 6100 && proj.par[P_GL_7] == 40 &&
                                               scene_get(0, 1)[DR_GP(0, GP_PITCH)] == 4400 &&
                                               scene_get(1, 2)[DR_GP(0, GP_PITCH)] == 4500 && proj_note_moved == 0);
        check("... the subs square, as they were", proj.par[P_SUBW_0] == DR_SUBW_SQUARE &&
                                                  proj.par[P_SUBW_1] == DR_SUBW_SQUARE &&
                                                  scene_get(1, 2)[P_SUBW_1] == DR_SUBW_SQUARE);
    }
    {   /* format 37 (110 values): loads, the Swell's Shape turned round, so it sounds the same (2026-10-30) */
        static proj_v38_t o;
        static bank_v38_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 37u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP38; k++)
            o.par[k] = dr_param_info(k)->def;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP38; k++)
                o.scene[i][k] = dr_param_info(k)->def;
        o.par[P_PULSE_SHAPE] = 25;                     /* 37's default: a little firmer */
        o.par[P_SUBW_1] = DR_SUBW_SAW;
        o.scene_used = 0x003u;
        o.scene[1][P_PULSE_SHAPE] = -60;               /* a ramp */
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 37u;
        bb.used = 1u << 2;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP38; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[2][P_PULSE_SHAPE] = 100;              /* the hard gate */
        bb.scene[2][P_SUBW_0] = DR_SUBW_SAW;
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("a format-37 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... the Shape turned round: firmer to the left, the ramp to the right",
              proj.par[P_PULSE_SHAPE] == -25 && scene_get(0, 1)[P_PULSE_SHAPE] == 60 &&
              scene_get(1, 2)[P_PULSE_SHAPE] == -100 && dr_param_info(P_PULSE_SHAPE)->def == -25);
        check("... the rest kept, the subs too", proj.par[P_SUBW_1] == DR_SUBW_SAW && scene_get(1, 2)[P_SUBW_0] == DR_SUBW_SAW &&
                                                 scene_has(0, 1) && scene_has(1, 2));
        check("... the Tuning 12-tone, no offsets (39, 2026-10-30)", proj.par[P_TUNING] == DR_TUN_12 &&
              scene_get(1, 2)[P_TUNING] == DR_TUN_12 && !proj.tun_off[0] && !proj.tun_off[1] && !proj.tun_off[2]);
        check("... and saved as 49", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 49u);
    }
    {   /* 40: the Tunings reordered, simplest to richest (Evan, 2026-10-30): a 39 sound keeps its Tuning */
        static proj_v40_t o;
        static bank_v40_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 39u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP40; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_TUNING] = 6;                           /* 39's LMY */
        for (k = 0; k < NP40; k++)
            o.scene[0][k] = dr_param_info(k)->def;
        o.scene_used = 0x001u;
        o.scene[0][P_TUNING] = 8;                      /* 39's Shruti */
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 39u;
        bb.used = 1u << 1;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP40; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[1][P_TUNING] = 7;                     /* 39's Harmonics */
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("a format-39 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... each keeps its Tuning: LMY, Shruti, Harmonics", proj.par[P_TUNING] == DR_TUN_LMY &&
              scene_get(0, 0) && scene_get(0, 0)[P_TUNING] == DR_TUN_SHRUTI && scene_get(1, 1) &&
              scene_get(1, 1)[P_TUNING] == DR_TUN_HARM);
        check("... and saved as 49", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 49u);
    }
    {   /* 41: Tune in Hz, Sync (Evan, 2026-11-01): a 40 Tune in cents becomes the nearest 0.1 Hz; Sync on */
        static proj_v40_t o;
        static bank_v40_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 40u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP40; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_TUNE] = -32;                           /* ~432 Hz, as players set it */
        o.tun_off[1] = 7;
        for (k = 0; k < NP40; k++)
            o.scene[0][k] = dr_param_info(k)->def;
        o.scene_used = 0x001u;
        o.scene[0][P_TUNE] = 50;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 40u;
        bb.used = 1u << 3;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP40; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[3][P_TUNE] = -50;
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("a format-40 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... Tune -32 cents is 431.9 Hz, +50 452.9, -50 427.5", proj.par[P_TUNE] == -81 &&
              scene_get(0, 0)[P_TUNE] == 129 && scene_get(1, 3)[P_TUNE] == -125);
        check("... Sync on, the fine tuning kept", proj.par[P_CLK_SYNC] == 1 && scene_get(1, 3)[P_CLK_SYNC] == 1 &&
                                                   proj.tun_off[1] == 7);
        check("... and saved as 49", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 49u);
    }
    {   /* 43: the LFO rate 0..152, every second from 100 s to 10 s (Evan, 2026-11-07): a 41 rate (the project) and a 42
         * one (bank B, #78's test build) become the nearest step of the same speed */
        static proj_v46_t o;
        static bank_v46_t bb;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 41u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP46; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_LFO_RATE] = 8;
        o.tun_off[1] = 7;
        for (k = 0; k < NP46; k++)
            o.scene[0][k] = dr_param_info(k)->def;
        o.scene_used = 0x001u;
        o.scene[0][P_LFO_RATE] = 0;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 42u;
        bb.used = 3u << 3;
        for (i = 0; i < NSCENES; i++)
            for (k = 0; k < NP46; k++)
                bb.scene[i][k] = dr_param_info(k)->def;
        bb.scene[3][P_LFO_RATE] = 54;              /* 42: 0.53 Hz */
        bb.scene[4][P_LFO_RATE] = 100;             /* 42: 70 Hz */
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        check("a format-41 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        printf("    LFO rate 41: 8 -> %d, 0 -> %d; 42: 54 -> %d, 100 -> %d\n", proj.par[P_LFO_RATE], scene_get(0, 0)[P_LFO_RATE],
               scene_get(1, 3)[P_LFO_RATE], scene_get(1, 4)[P_LFO_RATE]);
        check("... 26 s is 74, 50 s 50, 0.53 Hz 106, 70 Hz 152", proj.par[P_LFO_RATE] == 74 &&
              scene_get(0, 0)[P_LFO_RATE] == 50 && scene_get(1, 3)[P_LFO_RATE] == 106 && scene_get(1, 4)[P_LFO_RATE] == 152);
        check("... the rest kept", proj.tun_off[1] == 7 && proj.par[P_TUNE] == 0 && scene_get(1, 3)[P_CLK_SYNC] == 1);
        check("... and saved as 49", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 49u);
    }
    {   /* format 43 (Evan, 2026-11-08): the LFO on X-Wave and the resonance turns at their ends, its depth 100 their
         * whole range; a saved sound keeps the range it reached */
        static proj_v46_t o;
        static bank8_v46_t bx;
        int k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 43u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP46; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_MOVE] = 50;
        o.par[DR_GP(0, GP_OLFO_DEST)] = DR_TO_XWAVE;     /* saw (67), depth 40: reached 51..83 */
        o.par[DR_GP(0, GP_OLFO_DEPTH)] = 40;
        o.par[DR_GP(1, GP_OLFO_DEST)] = DR_TO_XWAVE;     /* sine (0), depth -65: reached 0..42 */
        o.par[DR_GP(1, GP_WAVE)] = 0;
        o.par[DR_GP(1, GP_OLFO_DEPTH)] = -65;
        o.par[DR_GP(0, GP_FLFO_DEST)] = DR_TO_RESO;      /* Reso 250, depth 100: reached 0..100 % */
        o.par[DR_GP(0, GP_FLFO_DEPTH)] = 100;
        o.par[DR_GP(1, GP_FLFO_DEPTH)] = -85;            /* to the cutoff: kept */
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bx, 0, sizeof bx);
        bx.magic = BANK_MAGIC;
        bx.format = 43u;
        bx.used = 3u;
        for (k = 0; k < NP46; k++)
            bx.scene[0][k] = bx.scene[1][k] = dr_param_info(k)->def;
        bx.scene[0][DR_GP(0, GP_FLFO_DEST)] = DR_TO_RESO;   /* Reso 250, depth 20: reached 5..45 % */
        bx.scene[0][DR_GP(0, GP_FLFO_DEPTH)] = 20;
        bx.scene[1][P_MOVE] = 0;                            /* Movement 0 (reached nothing): as at 50 (#84's review) */
        bx.scene[1][DR_GP(0, GP_OLFO_DEST)] = DR_TO_XWAVE;  /* ... saw, 40: 57, as above */
        bx.scene[1][DR_GP(0, GP_OLFO_DEPTH)] = 40;
        bx.scene[1][DR_GP(1, GP_FLFO)] = DR_LFO_BOTH;       /* ... both LFOs (twice the swing), -30, Reso 500: reached */
        bx.scene[1][DR_GP(1, GP_FLFO_DEST)] = DR_TO_RESO;   /* 0..100 %, so -50 */
        bx.scene[1][DR_GP(1, GP_FLFO_DEPTH)] = -30;
        bx.scene[1][DR_GP(1, GP_RESO)] = 500;
        memcpy(store[BANKX_OBJ[0]], &bx, sizeof bx);
        store_n[BANKX_OBJ[0]] = (int)sizeof bx;
        check("a format-43 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        printf("    X-Wave depth 40 on saw -> %d, -65 on sine -> %d; Reso 100 -> %d, D1's 20 -> %d; cutoff -85 -> %d\n",
               proj.par[DR_GP(0, GP_OLFO_DEPTH)], proj.par[DR_GP(1, GP_OLFO_DEPTH)], proj.par[DR_GP(0, GP_FLFO_DEPTH)],
               scene_get(BANK_D, 0)[DR_GP(0, GP_FLFO_DEPTH)], proj.par[DR_GP(1, GP_FLFO_DEPTH)]);
        check("... X-Wave 40 in the middle is 57 (the same reach), -65 at the sine end is -65 (it reached the same)",
              proj.par[DR_GP(0, GP_OLFO_DEPTH)] == 57 && proj.par[DR_GP(1, GP_OLFO_DEPTH)] == -65);
        check("... resonance 100 (held at both ends) is 100, D1's 20 is 40; the cutoff's -85 kept",
              proj.par[DR_GP(0, GP_FLFO_DEPTH)] == 100 && scene_get(BANK_D, 0)[DR_GP(0, GP_FLFO_DEPTH)] == 40 &&
                  proj.par[DR_GP(1, GP_FLFO_DEPTH)] == -85);
        printf("    D2 (Movement 0): X-Wave 40 -> %d, Reso -30 on both LFOs -> %d\n", scene_get(BANK_D, 1)[DR_GP(0, GP_OLFO_DEPTH)],
               scene_get(BANK_D, 1)[DR_GP(1, GP_FLFO_DEPTH)]);
        check("... Movement 0 converted as at 50 (X-Wave 40 is 57), a negative send on both LFOs keeps its sign (-30 is -50)",
              scene_get(BANK_D, 1)[DR_GP(0, GP_OLFO_DEPTH)] == 57 && scene_get(BANK_D, 1)[DR_GP(1, GP_FLFO_DEPTH)] == -50);
        check("... and saved as 49, D too", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                              ((const bank8_t *)store[BANKX_OBJ[0]])->format == 49u);
    }
    {   /* 0.3's eight banks (Evan, 2026-11-07): D, E, F yours, keys 1-8, an object each; the Presets' second bank
         * P9-P16 on keys 1-8, fixed; a new FM-1's C and F empty (nothing copied into them) */
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        check("a new FM-1: C empty, the Presets' second bank P9-P16 on keys 1-8",
              !scene_has(2, 0) && scene_has(BANK_PRESETS2, 0) && scene_has(BANK_PRESETS2, 7) &&
                  !scene_has(BANK_PRESETS2, 8) &&
                  memcmp(scene_get(BANK_PRESETS2, 0), preset_get(8), sizeof(int16_t) * DR_NPARAMS) == 0 &&
                  memcmp(scene_get(BANK_PRESETS2, 7), preset_get(15), sizeof(int16_t) * DR_NPARAMS) == 0 &&
                  scene_get(BANK_PRESETS2, 7)[DR_GP(0, GP_WAVE)] == 50);
        check("... fixed, as the first: none saved over", scene_put(BANK_PRESETS2, 0) != 0 && scene_put(BANK_PRESETS, 0) != 0);
        check("D, E, F start empty", !scene_has(BANK_D, 0) && !scene_has(BANK_D + 1, 0) && !scene_has(BANK_D + 2, 7));
        proj.par[DR_GP(0, GP_PITCH)] = 4100;
        check("a scene into D1", scene_put(BANK_D, 0) == 0 && scene_get(BANK_D, 0)[DR_GP(0, GP_PITCH)] == 4100);
        proj.par[DR_GP(0, GP_PITCH)] = 4200;
        check("... and F8", scene_put(BANK_D + 2, 7) == 0 && scene_get(BANK_D + 2, 7)[DR_GP(0, GP_PITCH)] == 4200);
        check("... not key 9 (a gesture there)", scene_put(BANK_D + 1, NPLAY) != 0 && !scene_has(BANK_D + 1, NPLAY));
        proj.bank = BANK_D + 2;
        check("saved: D and F written, E not", project_save() == 0 && store_n[OBJ_BANKD] == (int)sizeof(bank8_t) &&
                                               store_n[OBJ_BANKF] == (int)sizeof(bank8_t) && store_n[OBJ_BANKE] == 0);
        memset(&proj, 0, sizeof proj);
        check("... reloaded: D1 and F8 as stored, on bank F", project_load() == 0 && proj.bank == BANK_D + 2 &&
              scene_get(BANK_D, 0) && scene_get(BANK_D, 0)[DR_GP(0, GP_PITCH)] == 4100 && scene_get(BANK_D + 2, 7) &&
              scene_get(BANK_D + 2, 7)[DR_GP(0, GP_PITCH)] == 4200 && !scene_has(BANK_D + 1, 0));
        ((bank8_t *)store[OBJ_BANKD])->scene[0][DR_GP(0, GP_PITCH)] = 32000;   /* out of range */
        check("... a scene out of range dropped, not the bank", project_load() == 0 && !scene_has(BANK_D, 0) &&
              scene_has(BANK_D + 2, 7));
        proj.bank = 9;
        project_save();
        check("a bank past the eight: A", project_load() == 0 && proj.bank == 0);
    }
    {   /* Niagara Drift saves to the same sectors under its own magics: they are left alone */
        static project_t nd;
        static bank_t nb;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        nd = proj;
        nd.magic = 0x314E5244u;                /* "DRN1" */
        nd.par[DR_GP(0, GP_PITCH)] = 4321;
        nd.scene_used = 1;
        memcpy(store[OBJ_PROJ], &nd, sizeof nd);
        store_n[OBJ_PROJ] = (int)sizeof nd;
        memset(&nb, 0, sizeof nb);
        nb.magic = 0x314B4E42u;                /* "BNK1" */
        nb.format = PROJ_FORMAT;
        nb.used = 1;
        memcpy(store[OBJ_BANKB], &nb, sizeof nb);
        store_n[OBJ_BANKB] = (int)sizeof nb;
        check("a Niagara Drift project isn't read: the defaults", project_load() != 0 &&
              proj.par[DR_GP(0, GP_PITCH)] == dr_param_info(DR_GP(0, GP_PITCH))->def && !scene_has(0, 0));
        check("... nor its banks", !scene_has(1, 0));
    }
    {   /* 44: the live macros' slots held the gesture keys' old times; at rest now, the rest kept */
        static proj_v46_t p44;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&p44, 0, sizeof p44);
        p44.magic = PROJ_MAGIC;
        p44.mtime = MTIME_DEF;
        memcpy(p44.par, proj.par, sizeof p44.par);
        p44.format = 44u;
        p44.par[P_DARK] = 30;
        p44.par[P_SPACE] = 35;
        p44.par[P_FEEDBACK] = 40;
        memcpy(p44.scene[0], p44.par, sizeof p44.scene[0]);
        p44.scene[0][P_MOTION] = 40;
        p44.scene_used = 1;
        memcpy(store[OBJ_PROJ], &p44, sizeof p44);
        store_n[OBJ_PROJ] = (int)sizeof p44;
        check("a 44 project loads: the live macros at rest, the sound kept", project_load() == 0 &&
              proj.par[P_DARK] == 0 && proj.par[P_SPACE] == 0 && proj.par[P_FEEDBACK] == 40 &&
              scene_has(0, 0) && scene_get(0, 0)[P_MOTION] == 0);
    }
    {   /* 45: the pad's envelope's slots held three gesture keys' old depths (70, 100, 100); as Snap sets it now */
        static proj_v46_t p45;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&p45, 0, sizeof p45);
        p45.magic = PROJ_MAGIC;
        p45.mtime = MTIME_DEF;
        memcpy(p45.par, proj.par, sizeof p45.par);
        p45.format = 45u;
        p45.par[P_PAD_ATT] = 70;
        p45.par[P_PAD_REL] = p45.par[P_PAD_GLIDE] = 100;
        p45.par[P_FEEDBACK] = 40;
        memcpy(p45.scene[0], p45.par, sizeof p45.scene[0]);
        p45.scene_used = 1;
        p45.pl.set = PLAYER_SET;
        p45.pl.snap = 77;
        memcpy(store[OBJ_PROJ], &p45, sizeof p45);
        store_n[OBJ_PROJ] = (int)sizeof p45;
        check("a 45 project loads: the pad's envelope as Snap sets it, the sound kept", project_load() == 0 &&
              proj.par[P_PAD_ATT] == 0 && proj.par[P_PAD_REL] == 0 && proj.par[P_PAD_GLIDE] == 0 &&
              proj.par[P_FEEDBACK] == 40 && scene_has(0, 0) && scene_get(0, 0)[P_PAD_GLIDE] == 0);
        check("... the parts' sends (new in 47) as the drones', the player's settings kept after the shorter scenes",
              proj.par[P_PAD_DLY] == 100 && proj.par[P_ARP_REV] == 100 && scene_get(0, 0)[P_LEAD_DLY] == 100 &&
              proj.pl.snap == 77);
    }
    {   /* 47: 118 values a sound; the lead's attack's slot held G5's old depth (70); D, B and the player's settings
         * after the shorter sounds */
        static proj_v47_t o;
        static bank_v47_t bb;
        static bank8_v47_t bx;
        int i, k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 47u;
        o.mtime = MTIME_DEF;
        o.bank = 2;
        for (k = 0; k < NP47; k++)
            o.par[k] = o.scene[3][k] = dr_param_info(k)->def;
        o.par[P_LEAD_ATT] = o.scene[3][P_LEAD_ATT] = 70;
        o.par[P_PAD_REV] = 150;
        o.scene[3][P_ARP_DLY] = 20;
        o.scene_used = 1u << 3;
        o.tun_off[2] = -5;
        o.pl.set = PLAYER_SET;
        o.pl.alen = 66;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        memset(&bb, 0, sizeof bb);
        bb.magic = BANK_MAGIC;
        bb.format = 47u;
        bb.used = 1u << 11;
        for (k = 0; k < NP47; k++)
            bb.scene[11][k] = dr_param_info(k)->def;
        bb.scene[11][P_LEAD_DLY] = 180;
        memcpy(store[OBJ_BANKB], &bb, sizeof bb);
        store_n[OBJ_BANKB] = (int)sizeof bb;
        memset(&bx, 0, sizeof bx);
        bx.magic = BANK_MAGIC;
        bx.format = 47u;
        bx.used = 1u << 7;
        for (i = 0; i < NPLAY; i++)
            for (k = 0; k < NP47; k++)
                bx.scene[i][k] = dr_param_info(k)->def;
        bx.scene[7][P_ARP_REV] = 0;
        memcpy(store[BANKX_OBJ[0]], &bx, sizeof bx);
        store_n[BANKX_OBJ[0]] = (int)sizeof bx;
        check("a format-47 project loads", project_load() == 0 && proj.format == PROJ_FORMAT);
        check("... its sends kept, the lead's attack its Sound's, the new values their defaults",
              proj.par[P_PAD_REV] == 150 && proj.par[P_LEAD_ATT] == 0 && proj.par[P_ARP_PLUCK] == 100 &&
              scene_has(0, 3) && scene_get(0, 3)[P_ARP_DLY] == 20 && scene_get(0, 3)[P_LEAD_ATT] == 0 &&
              scene_get(0, 3)[P_LEAD_REL] == 0);
        check("... B12 and D8 from their own objects", scene_has(1, 11) && scene_get(1, 11)[P_LEAD_DLY] == 180 &&
              scene_has(BANK_D, 7) && scene_get(BANK_D, 7)[P_ARP_REV] == 0 && !scene_has(BANK_D, 6));
        check("... the player's settings and the fine tuning kept", proj.pl.alen == 66 && proj.tun_off[2] == -5 &&
              proj.bank == 2);
        check("... and saved as 49", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 49u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 49u &&
                                     ((const bank8_t *)store[BANKX_OBJ[0]])->format == 49u);
    }
    {   /* 48: 121 values a sound; the parts' LFOs new in 49, as they were (the pad's the Sound's) */
        static proj_v48_t o;
        int k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 48u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP48; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_ARP_PLUCK] = 150;
        o.pl.set = PLAYER_SET;
        o.pl.lvib = 40;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        check("a format-48 project loads: its own kept, the LFOs as they were, the player's settings",
              project_load() == 0 && proj.par[P_ARP_PLUCK] == 150 && proj.par[P_PAD_VIB] == -1 &&
              proj.par[P_PAD_FLFO] == 100 && proj.par[P_LEAD_VRATE] == 52 && proj.par[P_ARP_FLFO] == 0 &&
              proj.pl.lvib == 40);
    }
    printf("project: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
