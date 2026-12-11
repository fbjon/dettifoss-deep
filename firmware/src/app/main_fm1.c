/* SPDX-License-Identifier: GPL-3.0-only
 * Boot, audio ISR and main loop adapted from Felucca's main.c / audio.c, Copyright (C) 2026
 * Leo Kuroshita (@kurogedelic), Hugelton Instruments. */
/* FoMni on the FM-1 (from X0X's): boot (WDT first, boot-loop guard, guards), LCD, input (TIMER5
 * 10 kHz), audio (ALNK0), USB; then the main loop: UI at ~60 frames/s, input polled in between. */
extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[];

/* --------------------------------------------------------------- audio --- */
/* Felucca's 256-frame halves (5.8 ms): FoMni's render is light, and a strum wants the short latency */
#define HALF_FRAMES 256u                    /* I2S half buffer: 5.8 ms at 44.1 kHz */
#define HALF_WORDS (HALF_FRAMES * 2u)
#define FS 44100u
#define REND_FRAMES 256u                    /* dr_render's frames per call */
#if FELUCCA_UAC
_Static_assert(REND_FRAMES == UA_HALF, "usb.c sizes the USB audio ring band for this block");
#endif
static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(4)));

#define DBG_MAGIC 0x44424731u                       /* "DBG1": read with `fm1t memr` */
struct om_dbg {
    uint32_t magic, halves, max_us, nested, in_audio, late, timer_irqs, ui_frames;
    uint32_t last_us, cpu_q8, boots, stage;
    uint32_t crash_seen;                            /* the crash count already reported at a boot */
} om_dbg __attribute__((section(".noinit")));
static uint8_t safe_mode;                           /* two failed boots: no audio, USB on (safe_main) */

#if OM_CPU2
/* THE SECOND CORE (felucca-bsp's fm1_cpu1.h; 0.4's strings are its job): started at power-on, with no work of its own
 * yet. Its tests run only when a debug query asks (tools/fm1_cpu.py --cores), never in normal use:
 * - the soak (0x79 1): each audio block a job that keeps CPU1 busy ~2 ms (the strings' share), summing a 256 B table
 *   CPU0 wrote (a misread counts a bad sum) and writing a pattern CPU0 checks after its wait (the cores see each
 *   other's writes: a bad echo); 0x79 0 stops it;
 * - the failures, one job each (0x79 2 a misread: the check word spoiled; 3 late: the job runs 7 ms; 4 a fault: the
 *   job calls through a bad pointer): CPU1 is retired, the audio plays on, and it stays retired until power-off.
 * A misread, a fault or a late job retires CPU1 (FM1_CPU1_FALLBACK: one core until power-off) and is counted. */
#define C2_WORDS 64u
#define C2_ECHO 16u
#define C2_BUSY_US 2000u
enum { C2_IDLE, C2_SOAK, C2_MISREAD, C2_LATE, C2_FAULT };
static uint32_t c2_table[C2_WORDS];
static uint32_t c2_sum;                             /* the table's, as CPU0 made it */
static struct {                                     /* the job's (CPU1 writes, CPU0 reads after the wait) */
    volatile uint32_t passes, bad, last_us, max_us;
    volatile uint32_t echo[C2_ECHO];
} c2_job __attribute__((aligned(32)));
static struct {                                     /* CPU0's */
    uint32_t two, off_ms, wait_max_us, rails_boot, bad_echo, seed;
    volatile uint32_t mode;                         /* the debug query's (C2_*): the next blocks' test */
} c2;

static uint32_t c2_table_sum(void)
{
    uint32_t i, s = 0;
    for (i = 0; i < C2_WORDS; i++)
        s = (s << 1 | s >> 31) ^ c2_table[i];
    return s;
}

static void c2_work(uint32_t arg)                   /* on CPU1, from the flash, as a real job is */
{
    uint32_t t0 = fm1_ticks(), n = 0, us, i, busy = arg == C2_LATE ? 7000u : C2_BUSY_US;
    if (arg == C2_FAULT)
        ((void (*)(void))(uintptr_t)0x00000004u)(); /* a call outside any code: CPU1 faults */
    do {
        if (c2_table_sum() != c2_sum)
            c2_job.bad++;
        n++;
        us = (fm1_ticks() - t0) / FM1_TICKS_PER_US;
    } while (us < busy);
    for (i = 0; i < C2_ECHO; i++)                   /* the echo: CPU0 reads it after its wait */
        c2_job.echo[i] = c2.seed * 2654435761u + i;
    c2_job.passes += n;
    c2_job.last_us = us;
    if (us > c2_job.max_us)
        c2_job.max_us = us;
}

/* the pad path (drone.h): each block it sounds in, CPU1 renders it while CPU0 renders the drones; CPU0 waits for
 * it before the effects. CPU1 off (retired, barred, or busy with a test job): CPU0 renders the lead alone, which is
 * light, and the pad's voices are silent; a job dropped by a retirement is a silent pad path for that one block */
static uint32_t c2_pad_t0;
static void c2_pad_job(uint32_t arg)                /* on CPU1, from the flash */
{
    uint32_t us;
    (void)arg;
    dr_pad_run();
    us = (fm1_ticks() - c2_pad_t0) / FM1_TICKS_PER_US;   /* from the hand-over */
    c2_job.passes++;
    c2_job.last_us = us;
    if (us > c2_job.max_us)
        c2_job.max_us = us;
}

#if OM_PROF
static uint32_t prof_tick(void) { return fm1_ticks(); }
#endif
static int c2_pad_hand(void)
{
    c2_pad_t0 = fm1_ticks();
    return fm1_cpu1_run(c2_pad_job, 0) ? 1 : -1;
}

static int c2_pad_wait(void)
{
    uint32_t w0 = fm1_ticks(), w;
    const int r = fm1_cpu1_wait();
    w = (fm1_ticks() - w0) / FM1_TICKS_PER_US;
    if (w > c2.wait_max_us)
        c2.wait_max_us = w;
    return r;
}

static void c2_start(void)                          /* power-on, before the audio and the timers */
{
    static const char when[] = __DATE__ " " __TIME__;
    uint32_t i, x = 0x12345678u, id = 2166136261u;
    for (i = 0; i < C2_WORDS; i++)
        c2_table[i] = x = x * 1664525u + 1013904223u;
    c2_sum = c2_table_sum();
    for (i = 0; when[i]; i++)
        id = (id ^ (uint8_t)when[i]) * 16777619u;
    fm1_cpu1_bar_build(id);                         /* a bar a crash set for an earlier build is lifted */
    if (!bootguard.failed && !safe_mode)            /* not after a failed start: one core */
        c2.two = fm1_cpu1_start() == 0;
#if OM_PROF
    dr_prof.tpu = FM1_TICKS_PER_US;
    dr_prof.tick = prof_tick;
#endif
    dr_pad_hooks(c2_pad_hand, c2_pad_wait);         /* on one core too: the hand-over fails, and the pad's voices
                                                     * rest (they don't fit beside the drones on the first core) */
}

static int c2_hand_over(void)                       /* the audio block's start: a test job, if one is asked for */
{
    const uint32_t m = c2.mode;
    if (m == C2_IDLE || !fm1_cpu1_on)
        return 0;
    if (m != C2_SOAK)
        c2.mode = C2_IDLE;                          /* a failure is tried once */
    c2.seed++;
    if (m == C2_MISREAD)                            /* the check word spoiled by the bit the units that misread get
                                                     * wrong (0x00200000): CPU1 refuses the job, CPU0 retires it */
        return fm1_cpu1_run_x(c2_work, C2_SOAK, 0x00200000u);
    return fm1_cpu1_run(c2_work, m);
}

static void c2_collect(void)                        /* after the drones: wait for it, check its echo */
{
    uint32_t w0 = fm1_ticks(), w, i;
    if (fm1_cpu1_wait() == 0)
        for (i = 0; i < C2_ECHO; i++)
            if (c2_job.echo[i] != c2.seed * 2654435761u + i)
                c2.bad_echo++;
    w = (fm1_ticks() - w0) / FM1_TICKS_PER_US;
    if (w > c2.wait_max_us)
        c2.wait_max_us = w;
}
#endif

static void render_block(int32_t *o)                /* ALNK0: one half, measured */
{
    uint32_t t0 = fm1_ticks(), us, budget = HALF_FRAMES * 1000000u / FS;
#if OM_CPU2
    int on2 = c2_hand_over();
#endif
    om_dbg.in_audio = 1;
#if FELUCCA_UAC
    uac_render_start();
#endif
    {
        uint32_t k;
        for (k = 0; k < HALF_FRAMES; k += REND_FRAMES) {
            dr_render(o + 2u * k, REND_FRAMES, master_q12);
#if FELUCCA_UAC
            uac_tap(o + 2u * k, REND_FRAMES);       /* the USB audio input: the same master output */
#endif
        }
    }
#if OM_CPU2
    if (on2)
        c2_collect();
    if (fm1_cpu1_outstanding())                     /* the backstop: no job outlives this interrupt (CPU1's jobs run
                                                     * from the flash, which the main loop may turn off); a refused or
                                                     * faulted one retires CPU1 here, so the flash isn't held */
        fm1_cpu1_wait();
    if (c2.two && fm1_cpu1_gave_up && !c2.off_ms)
        c2.off_ms = fm1_ms | 1u;                    /* when it was retired */
#endif
    us = (fm1_ticks() - t0) / FM1_TICKS_PER_US;
    om_dbg.cpu_q8 = (om_dbg.cpu_q8 * 15u + (us * 256u) / budget) / 16u;
    audio_cpu_pct = (om_dbg.cpu_q8 * 100u) >> 8;
    om_dbg.halves++;
    om_dbg.last_us = us;
    if (us > om_dbg.max_us)
        om_dbg.max_us = us;
    om_dbg.in_audio = 0;
}

void fm1_alnk0_irq(void)                            /* via isr_alnk0 (hal/fm1_isr.S) */
{
    uint8_t p = fm1_audio_pending();
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half();
        render_block(&abuf[half * HALF_WORDS]);
        fm1_audio_ack_half();
        if (fm1_audio_free_half() != half) {
            om_dbg.late++;                         /* the DMA moved on while we rendered */
            audio_xruns++;
        }
    }
}
extern void isr_alnk0(void);

static void audio_init(void)
{
    uint32_t i;
    for (i = 0; i < 2u * HALF_WORDS; i++)
        abuf[i] = 0;
    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);
}

static void audio_silence(void)                     /* IRQs off (flash erase): the DMA would loop stale audio */
{
    uint32_t i;
    for (i = 0; i < sizeof abuf / sizeof abuf[0]; i++)
        abuf[i] = 0;
}

/* ------------------------------------------------------------ timer --- */
static uint8_t usb_due;
void fm1_timer5_irq(void)
{
    static uint32_t sub;
    fm1_timer5_ack();
    om_dbg.timer_irqs++;
    if (om_dbg.in_audio)
        om_dbg.nested++;
    fm1_input_tick();
    /* 2 kHz: all USB SIE traffic lives here. This ISR now nests into the audio render (so the key
     * matrix keeps its rhythm, below); USB shares the MIDI queues with the audio ISR, so a poll that
     * falls inside the render waits for the first tick outside it, as it did before the nesting. */
    if (sub % 5u == 0u) {
        usb_due = 1;
#if FELUCCA_UAC
        /* the USB audio stream cannot wait for the render (one packet per 1 ms frame, a render takes
         * up to ~11.6 ms): it runs nested too. It touches only EP4 (INDEX is set on every access) and
         * the consumer side of its ring, and usb_poll never runs nested, so the two never interleave */
        if (om_dbg.in_audio)
            uac_service();
#endif
    }
    if (usb_due && !om_dbg.in_audio) {
        usb_due = 0;
        usb_poll();
#if OM_TRS
        uart_midi_poll();                           /* the TRS jack: same context, same queue */
#endif
    }
    if (++sub == 10u)
        sub = 0;
    {
        static uint32_t last, acc, uacc;
        uint32_t now = fm1_ticks();
        acc += now - last;
        uacc += now - last;
        last = now;
        fm1_us += uacc / FM1_TICKS_PER_US;      /* the microseconds, from the same ticks (MQ_NOW_US) */
        uacc %= FM1_TICKS_PER_US;
        fm1_us_t = now - uacc;
        while (acc >= 1000u * FM1_TICKS_PER_US) {
            acc -= 1000u * FM1_TICKS_PER_US;
            fm1_ms++;
        }
    }
}
extern void isr_timer5(void);

/* ------------------------------------------------------------- boot --- */
#define BOOTGUARD_MAGIC 0x42475244u
struct bootguard_s bootguard __attribute__((section(".noinit")));   /* declared in main.c (ota_commit) */

static void hexs(char *b, uint32_t v)
{
    uint32_t i;
    for (i = 0; i < 8u; i++)
        b[i] = "0123456789ABCDEF"[(v >> (28u - 4u * i)) & 15u];
    b[8] = 0;
}

static void fm1_fault(const fm1_crash_t *c)
{
    char b[12];
    uint32_t t0;
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, RGB(160, 0, 0));
    draw_text_box(0, 8, 240, &FONT_S, "CRASH", C_WHITE, 1);
    hexs(b, c->vec);
    draw_text_box(10, 40, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->pc);
    draw_text_box(10, 60, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->emu);
    draw_text_box(10, 84, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->dbg);
    draw_text_box(10, 102, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->rets);
    draw_text_box(10, 120, 220, &FONT_S, b, C_WHITE, 0);
    t0 = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - t0) < 4000u * 1000u * FM1_TICKS_PER_US)
        ;
    fm1_reboot();
}

static void enter_uboot(const char *why)
{
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 110, 240, &FONT_S, why, C_WHITE, 1);
    fm1_delay_ms(20);
    usb_detach();
    fm1_delay_ms(30);
    bootguard.pending = 0;                          /* intentional reset: not a failed boot */
    fm1_enter_uboot();
}

/* FACTORY RESET: SEL + SAVE held (and nothing else) while it's switched on. It asks first: PLAY erases the sound, the
 * scene banks and the song, and it starts again as a new FM-1 (the panel's calibration stays: it belongs to the
 * unit); any other button, or half a minute without one, keeps everything and starts as usual. Over USB,
 * tools/fm1_install.py --reset (0x7D, below) */
static __attribute__((noinline)) void factory_reset(void)   /* (out of the start's own frame) */
{
    uint32_t t0 = fm1_ms, p;
    const uint32_t play = 1u << panel.btn[B_PLAY];
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 18, 240, &FONT_B, "FACTORY RESET", C_HI, 1);
    draw_text_box(0, 62, 240, &FONT_S, "ERASES THE SOUND,", C_WHITE, 1);
    draw_text_box(0, 82, 240, &FONT_S, "THE SCENES AND THE SONG.", C_WHITE, 1);
    draw_text_box(0, 102, 240, &FONT_S, "THE CALIBRATION STAYS.", C_GRAY, 1);
    draw_text_box(0, 150, 240, &FONT_S, "PLAY: ERASE", C_HI, 1);
    draw_text_box(0, 172, 240, &FONT_S, "ANY OTHER: KEEP", C_WHITE, 1);
    while (fm1_in.buttons && fm1_ms - t0 < 30000u)  /* let go first */
        fm1_wdt_feed();
    fm1_input_edges(0);
    t0 = fm1_ms;
    for (p = 0; !p && fm1_ms - t0 < 30000u;) {
        fm1_wdt_feed();
        p = fm1_input_edges(0);
    }
    if (p != play) {                                /* kept */
        lcd_fill(0, 0, 240, 240, C_BLACK);
        return;
    }
    fm1_audio_stop();
    draw_text_box(0, 150, 240, &FONT_S, "ERASING...", C_HI, 1);
    draw_text_box(0, 172, 240, &FONT_S, plat_store_clear() ? "FLASH ERROR" : "", C_WHITE, 1);
    fm1_delay_ms(800);
    bootguard.pending = 0;                          /* meant: not a failed start */
    fm1_reboot();
}

/* SAFE MODE: it crashed (or hung) twice while starting. Nothing that makes sound runs: no audio,
 * no engine, no UI; USB is on, so the web installer (FoMni, or the stock firmware) and M-UPGRADE can
 * reach it. PLAY tries again. The chip's own update mode stays the last resort (fm1_cstart). */
static void safe_main(void)
{
    char b[24];
    uint32_t t0, play;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 18, 240, &FONT_B, "SAFE MODE", C_HI, 1);
    draw_text_box(0, 52, 240, &FONT_S, "IT CRASHED TWICE", C_WHITE, 1);
    draw_text_box(0, 72, 240, &FONT_S, "WHILE STARTING.", C_WHITE, 1);
    draw_text_box(0, 102, 240, &FONT_S, "NO SOUND. USB IS ON:", C_WHITE, 1);
    draw_text_box(0, 122, 240, &FONT_S, "REINSTALL FROM THE", C_WHITE, 1);
    draw_text_box(0, 142, 240, &FONT_S, "WEB INSTALLER.", C_WHITE, 1);
    draw_text_box(0, 172, 240, &FONT_S, "PLAY: TRY AGAIN", C_HI, 1);
    if (fm1_crash.magic == FM1_CRASH_MAGIC) {
        b[0] = 'P';
        b[1] = 'C';
        b[2] = ' ';
        hexs(b + 3, fm1_crash.pc);
        draw_text_box(0, 208, 240, &FONT_S, b, C_GRAY, 1);
    }
    fm1_input_init();
    panel_init();
    usb_start();
    fm1_timer5_start(isr_timer5, 1);
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    play = 1u << panel.btn[B_PLAY];
    t0 = fm1_ms;
    for (;;) {
        fm1_wdt_feed();
        usb_retry(fm1_ms);
        if (bootguard.pending && fm1_ms - t0 > 10000u)
            bootguard.pending = 0;                  /* safe mode itself is up: not another failed boot */
        if ((fm1_in.buttons & play) && fm1_ms - t0 > 500u) {
            bootguard.failed = 0;                   /* try again, from scratch */
            bootguard.pending = 0;
            draw_text_box(0, 172, 240, &FONT_S, "STARTING...", C_HI, 1);
            usb_detach();
            fm1_delay_ms(30);
            fm1_reboot();
        }
        ota_service();
        if (usb.ota_req) {
            usb.ota_req = 0;
            ota_session();                          /* an install commits and resets; else back here (whatever
                                                     * the flash: ota.c checks every write, commits only on success) */
        }
        if (usb.uboot_req)
            enter_uboot("UBOOT (USB)");
    }
}

/* the update handshake, and the audio's load for tools/fm1_cpu.py: cmd 0x7E (an empty M-UPGRADE-framed
 * message) answers eight words: the smoothed load (x256), the longest render and its budget (us), late
 * halves, halves, timer IRQs nested in the render, boots, the last render (us). Read-only.
 * BACKUP / RESTORE (v0.2, tools/fm1_install.py --backup / --restore, and before every install): the stored
 * objects (the sound and bank A, the panel calibration, banks B and C) as they are on the flash.
 *   0x70 [obj, off lo, off hi]           -> 0x70 [obj, off lo, off hi, len lo, len hi, up to 24 bytes]
 *                                           (off 0 reads the object afresh; len 0: none stored)
 *   0x71 [obj, off lo, off hi, bytes...] -> 0x71 [obj, off lo, off hi, 0 ok / 1 refused]   (into a buffer)
 *   0x72 [obj, len lo, len hi]           -> 0x72 [obj, 0 written / 1 refused]   (the buffer to the flash)
 *   0x73 []                              -> restart (the restored objects load as at power-on)
 * THE SAFE RESTORE (v0.3, Evan 2026-10-30; storage.c): 0x72 writes an object at once, so a cut between two left a
 * mix. Now each object goes through 0x71 into the buffer, then is staged (nothing changes yet), then the FM-1 asks:
 *   0x74 [obj, len lo, len hi, crc32 LE x4] -> 0x74 [obj, 0 staged / 1 refused / 2 CRC wrong / 3 flash]
 *                                           (the buffer's first len bytes, checked against the file's CRC-32, into
 *                                           the object's spare copy without its header, read back: fm1-base's
 *                                           rs_stage, restore_core.c; len 0: the backup hasn't it, it's emptied;
 *                                           from the first, saves wait)
 *   0x75 [mask]                          -> 0x75 [0xFF asking], then, answered: 0x75 [0 restored / 1 no / 2 failed]
 *                                           (mask: every object of the backup, all staged; RESTORE FROM USB? on the
 *                                           screen, SEL yes, HOME no, a minute without either no; yes, fm1-base's
 *                                           rs_commit: the set changes whole or not at all; then it restarts)
 * A restore staged and not asked for in a minute is dropped (the saves go on). */
#define bk_buf bu_buf                                /* a restore's object on its way in: the store's own buffer
                                                     * (restore_core.c), so saves wait from its first byte (rx_fill) */
static int bk_n;                                    /* a backup's object: its length, -1 none ... */
static uint32_t bk_at;                              /* ... and where its payload lies on the flash: read from there
                                                     * a piece at a time, no buffer (a save meanwhile takes the other
                                                     * copy; the installer reads each object twice and compares) */
static uint8_t rx_fill;                             /* a restore's object is in the buffer, not yet staged */
static uint32_t rx_staged, rx_t, rx_restart;       /* the restore: the objects staged (bu_objs' order), when (ms); the
                                                    * restart due */
static uint8_t rx_asking;
static void rx_drop(void)                           /* nothing restored: the staged copies stay headerless (unseen) */
{
    rx_staged = 0;
    rx_asking = 0;
    rx_fill = 0;
    st_hold = 0;
}
static int rx_index(uint32_t obj)                   /* obj's place in the journal record, -1 none */
{
    uint32_t i;
    for (i = 0; i < BU_NOBJ; i++)
        if (bu_obj(i) == obj)
            return (int)i;
    return -1;
}
static void rx_run(void)                            /* the main loop: the answer, the minute, the restart */
{
    if (rx_restart && fm1_ms >= rx_restart) {
        bootguard.pending = 0;                      /* meant: not a failed start, however soon after the last */
        fm1_reboot();
    } else if (rx_asking) {
        int a = ui_restore_answer();
        if (a) {
            uint8_t r = 1;
            if (a == 1) {
                int rc = rs_commit();               /* fm1-base's: the record, the headers, the record erased */
                r = rc ? 2 : 0;
                ui_restore_said(!rc);
            } else {
                ui_restore_said(-1);
            }
            ota_send_msg(0x75, &r, 1u);
            if (!r || r == 2) {
                rx_asking = 0;
                rx_restart = fm1_ms + 2500u;        /* restored (or the headers half there: the record finishes them
                                                     * at power-on: RS_E_COMMIT), then the flash's sound loads; saves
                                                     * wait */
            } else {
                rx_drop();
            }
        }
    } else if ((rx_staged || rx_fill) && fm1_ms - rx_t > 60000u) {
        rx_drop();
    }
}
static void backup_cmd(uint32_t cmd, const uint8_t *b, uint32_t n)
{
    uint8_t r[29];
    uint32_t obj = n ? b[0] : 0xFFu, off = n >= 3u ? b[1] | (uint32_t)b[2] << 8 : 0u, k;
    r[0] = (uint8_t)obj;
    r[1] = (uint8_t)off;
    r[2] = (uint8_t)(off >> 8);
    if (cmd == 0x70u && n >= 3u && obj < OBJ_NOBJ) {
        if (off == 0u) {
            st_hdr_t h;
            const int c = flash_ok ? st_pick(obj, &h, 0) : -1;   /* the current copy, checked; the buffer untouched */
            bk_n = c < 0 ? -1 : (int)h.len;
            bk_at = st_sector(obj, c > 0) + ST_PAYLOAD_OFF;
        }
        k = bk_n > (int)off ? (uint32_t)bk_n - off : 0u;
        if (k > 24u)
            k = 24u;
        if (k && st_read(bk_at + off, r + 5, k)) {
            bk_n = -1;
            k = 0;
        }
        r[3] = (uint8_t)(bk_n > 0 ? bk_n : 0);
        r[4] = (uint8_t)((bk_n > 0 ? bk_n : 0) >> 8);
        ota_send_msg(0x70, r, 5u + k);
    } else if (cmd == 0x71u && n >= 3u) {
        int ok = obj < OBJ_NOBJ && off + (n - 3u) <= sizeof bk_buf && !rx_asking && !rx_restart;
        if (ok) {
            st_hold = 1;                            /* the buffer is the store's: no save may take it meanwhile */
            rx_fill = 1;
            rx_t = fm1_ms;
        }
        for (k = 0; ok && k < n - 3u; k++)
            bk_buf[off + k] = b[3 + k];
        r[3] = (uint8_t)!ok;
        ota_send_msg(0x71, r, 4u);
    } else if (cmd == 0x72u && n >= 3u) {
        int ok = obj < OBJ_NOBJ && off >= 8u && off <= sizeof bk_buf && !rx_staged && !rx_asking && !rx_restart;
        if (ok) {
            rx_drop();                              /* (the hold its bytes took) */
            ok = plat_store_save(obj, bk_buf, off) == 0;
        }
        r[1] = (uint8_t)!ok;
        ota_send_msg(0x72, r, 2u);
    } else if (cmd == 0x74u && n >= 7u) {         /* stage the buffer as obj (fm1-base's rs_stage) */
        uint32_t len = off, crc = b[3] | (uint32_t)b[4] << 8 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 24;
        int i = rx_index(obj);
        uint8_t code = 0;
        if (i < 0 || len > sizeof bk_buf || rx_asking || rx_restart)
            code = 1;
        else if (bu_crc(0, bk_buf, len) != crc)
            code = 2;
        if (!code) {
            rs_ent_t *e = &rs_rec.e[i];
            if (!rx_staged)
                st_hold = 1;                        /* a restore begins: no saves (they'd take the staged copies) */
            e->obj = (uint16_t)obj;
            e->len = len;
            e->crc = crc;
            if (rs_stage(e)) {
                code = 3;                           /* (rx_fill stays: the minute lets the saves go on) */
            } else {
                rx_staged |= 1u << i;
                rx_fill = 0;
            }
            rx_t = fm1_ms;
        }
        r[1] = code;
        ota_send_msg(0x74, r, 2u);
    } else if (cmd == 0x75u && n >= 1u) {          /* ask: every object staged (a backup's missing one as empty) */
        uint8_t code = 0xFFu;
        uint32_t i, mask = 0;
        for (i = 0; i < BU_NOBJ; i++)
            mask |= 1u << bu_obj(i);
        if (rx_staged != (1u << BU_NOBJ) - 1u || b[0] != mask || rx_asking || rx_restart)
            code = 2;
        ota_send_msg(0x75, &code, 1u);
        if (code == 0xFFu) {
            rx_asking = 1;
            ui_restore_ask();
        }
    } else if (cmd == 0x73u) {
        fm1_delay_ms(50);                           /* the reply to the last commit out first */
        bootguard.pending = 0;
        fm1_reboot();
    } else if (cmd == 0x7Du) {                      /* factory reset (above): "ERASE" -> 0x7D [0 erased, it restarts /
                                                     * 1 refused (a restore under way) / 2 flash error] */
        uint8_t code = n == 5u && b[0] == 'E' && b[1] == 'R' && b[2] == 'A' && b[3] == 'S' && b[4] == 'E' &&
                       !rx_staged && !rx_asking && !rx_restart && !st_hold ? 0u : 1u;
        if (!code) {
            fm1_audio_stop();
            code = plat_store_clear() ? 2u : 0u;
            rx_restart = fm1_ms + 300u;             /* (rx_run) as a new FM-1: nothing saved but the calibration */
        }
        ota_send_msg(0x7D, &code, 1u);
    }
}

/* THE FIRST CORE'S STACKS, measured (tools/fm1_stack.py): both marked at power-on, below wherever the start is running;
 * how deep each has gone since is the part whose marks are gone. 0x78 [] -> 0x78 [8 words: the program's stack used
 * and its size, the interrupts' used and its size, ms up, 0, 0, 0] */
#define STK_MARK 0x57AC4B1Du
extern char _ustack_top[];                          /* (the others: fm1_guard.h) */
#define STK_U0 ((uint32_t *)(uintptr_t)_ustack_lo)
#define STK_U1 ((uint32_t *)(uintptr_t)_ustack_top)
#define STK_S0 ((uint32_t *)(uintptr_t)_sstack_lo)
#define STK_S1 ((uint32_t *)(uintptr_t)_sstack_top)
static void stk_mark1(uint32_t *lo, uint32_t *top)
{
    volatile uint32_t here;
    uint32_t *p = (uint32_t *)(uintptr_t)&here;
    if (p >= lo && p < top)
        top = p - 64;                               /* (this stack is the one in use: 256 B under here stay) */
    for (p = lo; p < top; p++)
        *p = STK_MARK;
}
static void stk_mark(void)
{
    stk_mark1(STK_U0, STK_U1);
    stk_mark1(STK_S0, STK_S1);
}
static uint32_t stk_used(const uint32_t *lo, const uint32_t *top)
{
    const uint32_t *p = lo;
    while (p < top && *p == STK_MARK)
        p++;
    return (uint32_t)(top - p) * 4u;
}

/* THE BOWED TABLE (drone.h's dr_bowed_*), read and set by name; floats as 4 bytes, low first:
 *   0x6B [0 key]                  -> [0 key keys len_lo len_hi name...] (the table's keys, each one value or more)
 *   0x6B [1 key k] / [2 key k]    -> [1|2 key k c values...] up to 6 values from k: as now / as the firmware has them
 *   0x6B [3 key k c values...]    -> [3 key k 0 ok / 1 no such kept_lo kept_hi] set, saved with the song
 *   0x6B [4]                      -> [4 0 kept_lo kept_hi] all as the firmware has them */
static void bowed_cmd(const uint8_t *b, uint32_t n)
{
    uint8_t r[32];
    uint32_t i, c = 0u, j;
    const int key = n >= 2u ? b[1] : -1, k = n >= 3u ? b[2] : 0;
    r[0] = b[0];
    r[1] = (uint8_t)key;
    r[2] = (uint8_t)k;
    if (b[0] == 0u && n >= 2u) {
        const char *nm = dr_bowed_name(key);
        const int len = dr_bowed_len(key);
        r[2] = (uint8_t)dr_bowed_nkeys();
        r[3] = (uint8_t)len;
        r[4] = (uint8_t)(len >> 8);
        for (i = 0; i < 27u; i++)
            r[5 + i] = nm && i < 26u ? (uint8_t)nm[i] : 0u;
        for (i = 5; i < 32u && r[i]; i++)
            ;
        ota_send_msg(0x6B, r, i < 32u ? i + 1u : 32u);
    } else if ((b[0] == 1u || b[0] == 2u) && n >= 3u) {
        for (c = 0u; c < 6u && k + (int)c < dr_bowed_len(key); c++) {
            union { float f; uint32_t u; } x;
            x.f = b[0] == 1u ? dr_bowed_get(key, k + (int)c) : dr_bowed_def(key, k + (int)c);
            for (j = 0; j < 4u; j++)
                r[4u + 4u * c + j] = (uint8_t)(x.u >> (8u * j));
        }
        r[3] = (uint8_t)c;
        ota_send_msg(0x6B, r, 4u + 4u * c);
    } else if (b[0] == 3u && n >= 4u && n >= 4u + 4u * b[3]) {
        int bad = 0, kept;
        for (c = 0u; c < b[3]; c++) {
            union { float f; uint32_t u; } x;
            x.u = 0u;
            for (j = 0; j < 4u; j++)
                x.u |= (uint32_t)b[4u + 4u * c + j] << (8u * j);
            bad |= x.f != x.f || bowed_edit(key, k + (int)c, x.f);   /* (not a number: refused) */
        }
        ui_mark_dirty();
        kept = bowed_kept();
        r[3] = (uint8_t)(bad != 0);
        r[4] = (uint8_t)kept;
        r[5] = (uint8_t)(kept >> 8);
        ota_send_msg(0x6B, r, 6u);
    } else if (b[0] == 4u) {
        bowed_reset();
        ui_mark_dirty();
        r[1] = 0u;
        r[2] = r[3] = 0u;
        ota_send_msg(0x6B, r, 4u);
    }
}

/* SysEx 0x6C, the settings (ui.c's ui_setting_*, web/fm1-sound.html): [0 i] -> [0 i n kind lo hi def (each 16 bits,
 * little-endian) name], [1 i] -> [1 i value text], [2 i value] sets it -> as [1 i]; [3] -> [3 preset its name] */
static void settings_cmd(const uint8_t *b, uint32_t n)
{
    uint8_t r[32];
    const int i = n >= 2u ? b[1] : 0;
    const char *t = 0;
    char tx[20];
    uint32_t k = 0u, j;
    int lo, hi, def, kind, v;
    r[0] = b[0];
    r[1] = (uint8_t)i;
    if (b[0] == 0u && n >= 2u) {
        kind = ui_setting_info(i, &t, &lo, &hi, &def);
        r[2] = (uint8_t)ui_setting_n();
        r[3] = (uint8_t)kind;
        r[4] = (uint8_t)lo;
        r[5] = (uint8_t)((uint32_t)lo >> 8);
        r[6] = (uint8_t)hi;
        r[7] = (uint8_t)((uint32_t)hi >> 8);
        r[8] = (uint8_t)def;
        r[9] = (uint8_t)((uint32_t)def >> 8);
        k = 10u;
    } else if ((b[0] == 1u && n >= 2u) || (b[0] == 2u && n >= 4u)) {
        if (b[0] == 2u && i < ui_setting_n())
            ui_setting_set(i, (int16_t)(b[2] | b[3] << 8));
        v = ui_setting_get(i);
        r[0] = 1u;
        r[2] = (uint8_t)v;
        r[3] = (uint8_t)((uint32_t)v >> 8);
        ui_setting_text(i, v, tx);
        t = tx;
        k = 4u;
    } else if (b[0] == 3u) {
        r[1] = (uint8_t)ui_setting_preset();
        t = preset_name(r[1]);
        k = 2u;
    } else
        return;
    for (j = 0; t && t[j] && k < 31u; j++)
        r[k++] = (uint8_t)t[j];
    r[k++] = 0u;
    ota_send_msg(0x6C, r, k);
}

static void dbg_service(void)
{
    uint32_t d = ota_take();
    if (d >= 7u && ((ota_dec[2] >= 0x70 && ota_dec[2] <= 0x75) || ota_dec[2] == 0x7D)) {
        backup_cmd(ota_dec[2], ota_dec + 6, d - 7u);
    } else if (d == 7u && ota_dec[2] == 0x11) {
        ota_reply_identity();
    } else if ((d == 7u || d == 8u) && ota_dec[2] == 0x76) {   /* the build's name (app.h), 31 characters a page:
                                                                 * [page] -> [page] and those, 0 past its end */
        static const char name[] = OM_VERSION " " OM_BUILD;
        const uint32_t pg = d == 8u ? ota_dec[6] : 0u;
        uint8_t b[32];
        uint32_t i, k;
        b[0] = (uint8_t)pg;
        for (i = 1; i < 32u; i++) {
            k = 31u * pg + i - 1u;
            b[i] = k < sizeof name ? (uint8_t)name[k] : 0u;
        }
        ota_send_msg(0x76, b, sizeof b);
    } else if (d >= 8u && ota_dec[2] == 0x6B) {     /* the Bowed table (web/fm1-sound.html) */
        bowed_cmd(ota_dec + 6, d - 7u);
    } else if (d >= 8u && ota_dec[2] == 0x6C) {      /* the settings (above) */
        settings_cmd(ota_dec + 6, d - 7u);
    } else if (d == 7u && ota_dec[2] == 0x7C) {     /* the MIDI clock in (v0.3, step 3): ui_clock_stats */
        uint32_t w[8];
        uint8_t b[32];
        uint32_t i;
        ui_clock_stats(w);
        for (i = 0; i < 32u; i++)
            b[i] = (uint8_t)(w[i / 4u] >> (8u * (i % 4u)));
        ota_send_msg(0x7C, b, sizeof b);
    } else if (d == 7u && ota_dec[2] == 0x78) {     /* the first core's stacks (above) */
        const uint32_t w[8] = {stk_used(STK_U0, STK_U1), (uint32_t)(STK_U1 - STK_U0) * 4u,
                               stk_used(STK_S0, STK_S1), (uint32_t)(STK_S1 - STK_S0) * 4u,
                               fm1_ms, 0, 0, 0};
        uint8_t b[32];
        uint32_t i;
        for (i = 0; i < 32u; i++)
            b[i] = (uint8_t)(w[i / 4u] >> (8u * (i % 4u)));
        ota_send_msg(0x78, b, sizeof b);
    } else if (d == 7u && ota_dec[2] == 0x7E) {
        const uint32_t w[8] = {om_dbg.cpu_q8, om_dbg.max_us, HALF_FRAMES * 1000000u / FS, om_dbg.late,
                               om_dbg.halves, om_dbg.nested, om_dbg.boots, om_dbg.last_us};
        uint8_t b[32];
        uint32_t i;
        for (i = 0; i < 32u; i++)
            b[i] = (uint8_t)(w[i / 4u] >> (8u * (i % 4u)));
        ota_send_msg(0x7E, b, sizeof b);
    }
#if OM_PROF
    else if ((d == 8u || d == 9u) && ota_dec[2] == 0x77) {   /* the block by part (drone.h's dr_prof): [page] reads 8 words of
                                                     * 48 (12 averages, 12 longest, 12 of the longest render, 12 of the
                                                     * header); [page flags] sets the flags and starts the sums again */
        uint32_t w[8], i, n, k;
        uint8_t b[32];
        if (d == 9u) {
            uint32_t f = irq_save();
            dr_prof.flags = ota_dec[7];
            dr_prof.n = 0u;
            for (i = 0; i < DR_PROF_N; i++)
                dr_prof.sum[i] = dr_prof.peak[i] = dr_prof.top[i] = dr_prof.top2[i] = 0u;
            irq_restore(f);
        }
        n = dr_prof.n ? dr_prof.n : 1u;
        for (i = 0; i < 8u; i++) {                  /* (times in 0.1 us; the counts as they are) */
            const uint32_t N = DR_PROF_N, r = (8u * ota_dec[6] + i) / N, q = (8u * ota_dec[6] + i) % N;
            const uint32_t x = q < DR_PROF_T ? 10u : 1u, y = q < DR_PROF_T ? FM1_TICKS_PER_US : 1u;
            k = 8u * ota_dec[6] + i - 4u * N;
            w[i] = r == 0u ? (q < DR_PROF_T ? dr_prof.sum[q] / n                 /* (counts: in hundredths) */
                              : dr_prof.sum[q] / n * 100u + dr_prof.sum[q] % n * 100u / n)
                 : r == 1u ? dr_prof.peak[q] * x / y
                 : r == 2u ? dr_prof.top[q] * x / y
                 : r == 3u ? dr_prof.top2[q] * x / y
                 : k == 0u ? dr_prof.n : k == 1u ? dr_prof.flags : k == 2u ? om_dbg.max_us : k == 3u ? om_dbg.late
                 : k == 4u ? c2.wait_max_us : k == 5u ? fm1_ms : k == 6u ? DR_PROF_N : 0u;
        }
        for (i = 0; i < 32u; i++)
            b[i] = (uint8_t)(w[i / 4u] >> (8u * (i % 4u)));
        ota_send_msg(0x77, b, sizeof b);
    }
#endif
#if OM_CPU2
    else if (d == 8u && ota_dec[2] == 0x79) {       /* the second core's tests (above): 0 off, 1 the soak, 2-4 a failure */
        if (ota_dec[6] <= C2_FAULT)
            c2.mode = ota_dec[6];
        ota_send_msg(0x79, ota_dec + 6, 1u);
    } else if (d == 7u && (ota_dec[2] == 0x7B || ota_dec[2] == 0x7A)) {   /* its report: 0x7B and 0x7A, 8 words each */
        uint32_t w[8], i;
        uint8_t b[32];
        if (ota_dec[2] == 0x7B) {
            uint32_t f = irq_save();
            fm1_cpu1_check();                       /* (a misread or fault while idle: retired now, so reported) */
            irq_restore(f);
            w[0] = c2.two, w[1] = fm1_cpu1_on, w[2] = fm1_cpu1_gave_up, w[3] = fm1_cpu1_mb.jobs;
            w[4] = fm1_cpu1_mb.rejected, w[5] = fm1_cpu1_fault.count, w[6] = c2_job.bad, w[7] = c2.off_ms;
        } else {
            w[0] = c2_job.max_us, w[1] = c2_job.last_us, w[2] = c2_job.passes, w[3] = c2.wait_max_us | fl_refused << 16;
            w[4] = c2.two ? fm1_cpu1_stack_used() : 0u, w[5] = c2.rails_boot | c2.bad_echo << 16;
            w[6] = fm1_vdc14() << 8 | fm1_sysvdd(), w[7] = fm1_ms;
        }
        for (i = 0; i < 32u; i++)
            b[i] = (uint8_t)(w[i / 4u] >> (8u * (i % 4u)));
        ota_send_msg(ota_dec[2], b, sizeof b);
    }
#endif
}

/* black from power-on until the UI's own animation, which fades in from black (FoMni's splash was here) */
static void splash(void)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    lcd_sync();
}

static void fm1_main(void)
{
    int32_t knob = 0;                            /* (MASTER filtered from 0, so nothing sounds before the pot is read) */
    uint32_t last_frame = 0;
    {
        uint32_t f = irq_save();
        flash_ok = (uint8_t)fl_id_ok(FL_FAR(fl_jedec_ram)());   /* a known 1 MiB part, else RAM only */
        irq_restore(f);
        if (flash_ok) {
            rs_boot();                              /* a restore's commit cut short by a power loss: finished (before
                                                     * the cleanup, as fm1-base's) */
            ota_boot_cleanup();
        }
    }

    lcd_init();
    palette_set(1);
    splash();
    if (om_dbg.magic != DBG_MAGIC) {
        memset(&om_dbg, 0, sizeof om_dbg);
        om_dbg.magic = DBG_MAGIC;
    }
    if (safe_mode)
        safe_main();                                /* never returns */
    if (fm1_crash.magic == FM1_CRASH_MAGIC && fm1_crash.count != om_dbg.crash_seen) {
        char b[16];                                 /* a crash since the last boot: say so, a moment */
        om_dbg.crash_seen = fm1_crash.count;
        b[0] = 'P';
        b[1] = 'C';
        b[2] = ' ';
        hexs(b + 3, fm1_crash.pc);
        draw_text_box(0, 176, 240, &FONT_S, "RESTARTED AFTER A CRASH", RGB(255, 80, 60), 1);
        draw_text_box(0, 196, 240, &FONT_S, b, C_GRAY, 1);
        fm1_wdt_feed();
        fm1_delay_ms(2500);
        fm1_wdt_feed();
    }
    om_dbg.boots++;
    om_dbg.max_us = 0;
    fm1_input_init();
    fm1_adc_init();
    panel_init();
    led_pos_init();
    plat_pressure_init();                           /* the scan tick owns the converter from here */
    dr_init();
    project_load();                                 /* defaults when nothing (or another format) is saved */
    project_apply();
#if OM_CPU2
    c2_start();
#endif
    audio_init();
    usb_start();
#if OM_TRS
    uart_midi_init();                               /* before TIMER5: it read-modify-writes port H too */
#endif
    /* above ALNK0 (3): the key / encoder / LED matrix is scanned one column per tick and must keep
     * its rhythm through a render (X0X's finding: below the audio, turns lost steps and LEDs flickered) */
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    fm1_delay_ms(30);
    if ((fm1_in.buttons & 3u) == 3u)
        panel_setup();                              /* OCT- + OCT+ held at power-on */
    else if (fm1_in.buttons == ((1u << panel.btn[B_SEL]) | (1u << panel.btn[B_SAVE])))
        factory_reset();                            /* SEL + SAVE held at power-on */
    fm1_delay_ms(400);
    ui_init();

    for (;;) {
        fm1_wdt_feed();
        usb_retry(fm1_ms);
        if (fm1_ms > 30000u && bootguard.pending) {     /* a crash or hang in the first 30 s counts */
            bootguard.pending = 0;
            bootguard.failed = 0;
        }
        {
            int32_t a = fm1_an.master;              /* sampled by the scan tick (it owns the converter) */
            {
                uint32_t k10;
                knob += (a * 16 - knob) / 8;
                k10 = (uint32_t)(knob / 16);
                master_k10 = k10;
                /* a volume (square law) over the first 4/5 of the turn up to the engine's clean top (3277),
                 * then the drive in a straight line to 4096: the overdrive starts at 4/5 of the travel, as
                 * the README says (a square all the way put it at ~90 %). web/emu/index.html does the same. */
                master_q12 = k10 < 819u ? 3277u * k10 * k10 / (819u * 819u) : 3277u + (k10 - 819u) * 819u / 204u;
            }
        }
        plat_pressure_poll();
#if OM_CPU2
        {   /* on one core (a failed start, or the second core dropped while playing) the pad's voices rest: said
             * once the splash is gone, and each minute after, with the cure */
            static uint32_t said;
            if ((!c2.two || fm1_cpu1_gave_up) && fm1_ms > 4000u && (!said || fm1_ms - said > 60000u)) {
                ui_say("SECOND CORE IS OFF", "NO PAD: TURN OFF AND ON");
                said = fm1_ms;
            }
        }
#endif
        {   /* OCT- + OCT+ held 5 s: update mode (Felucca's, unchanged) */
            static uint32_t t0, shown;
            uint32_t both = (1u << panel.btn[B_OCTDN]) | (1u << panel.btn[B_OCTUP]);
            if ((fm1_in.buttons & both) != both) {
                if (shown)
                    ui_say("UPDATE MODE", "CANCELLED");
                shown = 0;
                t0 = fm1_ms;
            } else if (fm1_ms - t0 > 2000u && fm1_ms - t0 <= 5000u) {
                uint32_t left = (5000u - (fm1_ms - t0) + 999u) / 1000u;
                if (left != shown) {
                    char d[4] = {(char)('0' + left), '.', '.', 0};
                    ui_say("UPDATE MODE IN", d);
                    shown = left;
                }
            } else if (fm1_ms - t0 > 5000u) {
                enter_uboot("UBOOT");
            }
        }
        {   /* a screen reader's SysEx (announce.c) and the emulator's (REMOTE), before the updater and the backup look */
            const uint8_t *p;
            uint32_t n;
            if (ota_frame_get(&p, &n) && (ann_frame(p, n, fm1_ms) || rm_frame(p, n)))
                ota_frame_done();
        }
        rm_poll();                                  /* the panel played into the emulator (plat_fm1.c) */
        dbg_service();                              /* M-UPGRADE handshake, the load (other SysEx is dropped) */
        rx_run();
        if (restart_at && fm1_ms >= restart_at && !fm1_in.buttons) {   /* a soft restart (plat_restart: the build's
                                                    * screen), once let go of: what's held at the start acts there */
            bootguard.pending = 0;
            fm1_reboot();
        }
        if (usb.ota_req) {
            usb.ota_req = 0;
            dr_play(0);
            dr_panic();
            ota_session();                          /* returns only if nothing was committed; an unknown flash
                                                     * too, so an FM-1 can always leave (ota.c checks every write) */
            ui_init();
        }
        if (usb.uboot_req)
            enter_uboot("UBOOT (USB)");
#if OM_CDC
        cdc_task();
#endif
        if (fm1_ms - last_frame >= 16u) {           /* ~60 frames/s at most; input in between */
            last_frame = fm1_ms;
            om_dbg.ui_frames++;
            ui_frame();
        } else {
            ui_input_only();
        }
    }
}

void fm1_cstart(void)
{
    uint32_t *s, *d, p3, src, wdt, rails, tries;
    fm1_cpu1_stop();                                /* a reset that left the second core running: held first */
    stk_mark();
    fm1_time_init();
    fm1_reset_reason();
    p3 = fm1_boot.p3_rst;
    src = fm1_boot.rst_src;
    wdt = fm1_boot.wdt_con;
    fm1_wdt_arm(0x0D);
    rails = fm1_vdc14() << 8 | fm1_sysvdd();        /* as the boot loader left them */
    for (tries = 0; OM_RAILS && tries < 3u && !(fm1_vdc14() == 7u && fm1_sysvdd() == 15u); tries++) {
        fm1_vdc14_raise(7);                         /* M-VAVE's own supplies, before anything loads them: 1.60 V, */
        fm1_sysvdd_raise(15);                       /* then 1.38 V (fm1_sys.h; fm1-base, X0X 1.0.9 and Saadet do the same) */
    }
    if (bootguard.magic != BOOTGUARD_MAGIC) {
        bootguard.magic = BOOTGUARD_MAGIC;
        bootguard.failed = 0;
        bootguard.pending = 0;
    }
    if (bootguard.pending)
        bootguard.failed++;
    bootguard.pending = 1;
    if (bootguard.failed >= 4u) {                   /* safe mode failed too: the chip's own update mode */
        bootguard.failed = 0;
        bootguard.pending = 0;
        fm1_enter_uboot();
    }
    p3 |= (bootguard.failed >= 2u) << 8;            /* two failed boots: safe mode (kept past the .bss clear) */
    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++)
        *d = 0;
    for (d = _pool_start; d < _pool_end; d++)
        *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++)
        *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++)
        *d = *s;
    fm1_mailbox_clear();
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    safe_mode = (uint8_t)(p3 >> 8);
    fm1_boot.p3_rst = (uint8_t)p3;
    fm1_boot.rst_src = src;
    fm1_boot.wdt_con = (uint8_t)wdt;
#if OM_CPU2
    c2.rails_boot = rails;                          /* (after the .bss clear) */
#else
    (void)rails;
#endif
    fm1_main();
    for (;;)
        ;
}
