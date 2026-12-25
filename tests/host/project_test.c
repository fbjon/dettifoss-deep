/* SPDX-License-Identifier: GPL-3.0-only */
/* The project's formats: Dettifoss Deep's own (44 on) load, converted; older ones, and Niagara Drift's, give the
 * defaults. Banks B-F and the song in their own objects. */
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
int plat_store_held(void) { return 0; }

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
typedef OLD_PROJ(NP49) proj_v49_t;
typedef OLD_PROJ(NP50) proj_v50_t;

static int fails;
static void check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

int main(void)
{
    memset(store_n, 0, sizeof store_n);
    dr_init();                                 /* (the engine's tables as at the start: the Bowed table saves only its
                                                * changes) */
    check("nothing saved: the defaults", project_load() == -1 && proj.format == 51u && PROJ_FORMAT == 51u &&
                                             proj.bank == BANK_PRESETS && proj.mtime == MTIME_DEF);
    proj.bank = 0;
    proj.par[DR_GP(0, GP_PITCH)] = 3000;
    check("a scene into A1", scene_put(0, 0) == 0);
    proj.par[DR_GP(0, GP_PITCH)] = 3015;
    check("... and B4", scene_put(1, 3) == 0 && scene_get(1, 3)[DR_GP(0, GP_PITCH)] == 3015);
    check("empty ones stay empty (A3, B2, C1, F1)", !scene_get(0, 2) && !scene_get(1, 1) && !scene_get(2, 0) &&
                                                         !scene_has(BANK_D + 2, 0));
    check("saved: the project and bank B written, C not", project_save() == 0 &&
                                                       store_n[OBJ_PROJ] == (int)sizeof(project_t) &&
                                                       store_n[OBJ_BANKB] == (int)sizeof(bank_t) && !store_n[OBJ_BANKC]);
    proj.par[DR_GP(0, GP_PITCH)] = 5000;
    check("a scene into C3", scene_put(2, 2) == 0 && scene_get(2, 2) && project_save() == 0 && store_n[OBJ_BANKC]);
    check("no Preset can be saved over (P3, P16)", scene_put(BANK_PRESETS, 2) != 0 &&
                                                       scene_put(BANK_PRESETS2, PRESET_LOCKED - NPLAY) != 0 &&
                                                       scene_get(BANK_PRESETS2, PRESET_LOCKED - NPLAY)[DR_GP(0, GP_WAVE)] == 50);
    proj.bank = 2;
    project_save();
    song.magic = SONG_MAGIC;                   /* the song: an object of its own */
    song.format = SONG_FORMAT;
    song.n = song.secn[11] = 2;
    song.nplace = 1;
    song.place[0] = 11 | SONG_STOP;
    song.st[1].m = 0x91;
    check("the song saved with the project", project_save() == 0 && store_n[OBJ_SONG] == (int)sizeof song &&
                                                 ((song_t *)store[OBJ_SONG])->st[1].m == 0x91);
    memset(&proj, 0, sizeof proj);
    memset(&song, 0, sizeof song);
    check("reloaded: as saved", project_load() == 0 && proj.bank == 2 && scene_get(1, 3) &&
                                    scene_get(1, 3)[DR_GP(0, GP_PITCH)] == 3015 && scene_get(2, 2) &&
                                    scene_get(2, 2)[DR_GP(0, GP_PITCH)] == 5000 && scene_get(0, 0));
    check("... the song too", song.n == 2 && song.secn[11] == 2 && song.nplace == 1 &&
                                  song.place[0] == (11 | SONG_STOP) && song.st[1].m == 0x91);
    {   /* the old Presets object's sectors hold no song: none (the demo's chords, live.c) */
        static bank_t bp;
        memset(&bp, 0, sizeof bp);
        bp.magic = BANK_MAGIC;
        bp.format = PROJ_FORMAT;
        memcpy(store[OBJ_SONG], &bp, sizeof bp);
        store_n[OBJ_SONG] = (int)sizeof bp;
        check("a bank where the song goes: no song", project_load() == 0 && song.magic == 0 && song.n == 0 &&
                                                         proj.bank == 2);
        check("... saved: none to save, the object as it was", project_save() == 0 &&
                                                         ((bank_t *)store[OBJ_SONG])->magic == BANK_MAGIC);
    }
    {   /* a format before 44 (Niagara Drift's, under Dettifoss Deep's magic: none was ever saved): the defaults */
        static project_t o;
        project_defaults();
        o = proj;
        o.format = 43u;
        o.par[DR_GP(0, GP_PITCH)] = 4321;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        check("format 43 gives the defaults", project_load() == -1 &&
              proj.par[DR_GP(0, GP_PITCH)] == dr_param_info(DR_GP(0, GP_PITCH))->def);
    }
    {   /* a Preset is built when it's asked for: the same values as the table, each time */
        const int16_t *a = scene_get(BANK_PRESETS, 4);
        int16_t p5[DR_NPARAMS];
        memcpy(p5, a, sizeof p5);
        scene_get(BANK_PRESETS, 9);
        check("a Preset built again is the same", memcmp(scene_get(BANK_PRESETS, 4), p5, sizeof p5) == 0 &&
                                                     scene_has(BANK_PRESETS, 7) && !scene_has(BANK_PRESETS, 8));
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
        check("... and saved as 51", project_save() == 0 && ((const project_t *)store[OBJ_PROJ])->format == 51u &&
                                     ((const bank_t *)store[OBJ_BANKB])->format == 51u &&
                                     ((const bank8_t *)store[BANKX_OBJ[0]])->format == 51u);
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
    {   /* 49: 128 values a sound; the pad's figure new in 50, off */
        static proj_v49_t o;
        int k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 49u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP49; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_ARP_FLFO] = 7;
        o.pl.set = PLAYER_SET;
        o.pl.lvib = 40;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        check("a format-49 project loads: its own kept, the pad's figure off, the player's settings",
              project_load() == 0 && proj.par[P_ARP_FLFO] == 7 && proj.par[P_PAD_FIG] == 0 && proj.par[P_PAD_FDIV] == 0 &&
              proj.pl.lvib == 40);
    }
    {   /* 50: 130 values a sound; the harmoniser new in 51, off, on the beat */
        static proj_v50_t o;
        int k;
        memset(store_n, 0, sizeof store_n);
        project_defaults();
        memset(&o, 0, sizeof o);
        o.magic = PROJ_MAGIC;
        o.format = 50u;
        o.mtime = MTIME_DEF;
        for (k = 0; k < NP50; k++)
            o.par[k] = dr_param_info(k)->def;
        o.par[P_PAD_FIG] = 3;
        o.pl.set = PLAYER_SET;
        o.pl.lvib = 40;
        memcpy(store[OBJ_PROJ], &o, sizeof o);
        store_n[OBJ_PROJ] = (int)sizeof o;
        check("a format-50 project loads: its figure kept, the harmoniser off, the player's settings",
              project_load() == 0 && proj.par[P_PAD_FIG] == 3 && proj.par[P_HARM] == 0 &&
              proj.par[P_HARM_WHEN] == DR_HT_BEAT && proj.pl.lvib == 40);
    }
    printf("project: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
