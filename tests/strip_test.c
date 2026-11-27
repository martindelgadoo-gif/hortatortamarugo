/* SPDX-License-Identifier: GPL-3.0-only
 * Sampler fork: 2026 (Tamarugo) */
/* The channel strip (strip.c): PUNCH and EQ per track, the master bus. At their power-on values nothing changes, bit for
 * bit; the EQ's responses; PUNCH's attack, tail, compressor and MIX; its cap (6 tracks: the knob, the editor, a load);
 * the master bus' compressor, makeup and clipper; no signed overflow at the extremes (UBSan); projects keep them and an
 * older record loads them at their power-on values; LOCK / MOTION / MIDI LEARN take the knobs (not PUNCH's ON); the
 * pages, their screens (build/ui_shots/strip). The firmware's real project.c on a host flash. */
#define FELUCCA_FLASH 1
#include <stdint.h>
static uint8_t hflash[0x100000];
#define SMP_USER_XIP(k) ((const uint8_t *)hflash + 0xA0000u + (k) * 0x14000u)
#define VAR_XIP(off) ((const void *)(hflash + (off)))
#include "ui_host.h"
#include <sys/stat.h>

static int fails;
static void check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}
#define SECS(s) ((uint32_t)((s) * FS) / CTL * CTL)
static int32_t wa[SECS(2)], wb[SECS(2)], wc[SECS(2)], wd[SECS(2)];

static void power_cycle(void)
{
    memset(&mo, 0, sizeof mo);
    memset(proj_slot, 0, sizeof proj_slot);
    memset(lk_slot, 0, sizeof lk_slot);
    memset(var_buf, 0, sizeof var_buf);
    memset(var_who, 0, sizeof var_who);
    var_play = var_dirty = var_lost = lk_lost = 0;
    persist_note = 0;
    host_init();
    memset(&ui, 0, sizeof ui);
    transport_req = 0;
    persist_boot();
}
static void fresh(void)
{
    memset(hflash, 0xFF, sizeof hflash);
    power_cycle();
}
static double rms(const int32_t *x, uint32_t a, uint32_t b)
{
    double s = 0;
    uint32_t i;
    for (i = a; i < b; i++)
        s += (double)x[i] * x[i];
    return sqrt(s / (double)(b - a));
}
static int32_t peak(const int32_t *x, uint32_t a, uint32_t b)
{
    int32_t p = 0;
    uint32_t i;
    for (i = a; i < b; i++)
        p = abs(x[i]) > p ? abs(x[i]) : p;
    return p;
}
static double db(double a, double b) { return 20.0 * log10(a / b); }

/* ---------------------------------------------------------------- power-on values: nothing changes */
static void t_defaults(void)
{
    uint32_t i, k, same = 1;
    int32_t b[CTL], c[CTL], rng = 7;
    host_init();
    check("power-on: PUNCH OFF, EQ flat, the master bus OFF", !punch_on(&trk[0]) && !eq_on(&trk[0]) && !mbus_on());
    for (k = 0; k < 64u; k++) {
        for (i = 0; i < CTL; i++)
            b[i] = c[i] = (int32_t)(noise32(&rng) >> 13) - (1 << 18);
        track_punch(&trk[0], b, CTL);
        track_eq(&trk[0], b, CTL);
        same &= !memcmp(b, c, sizeof b);
    }
    check("PUNCH and EQ at their power-on values leave a block as it is, bit for bit", same);
    trk[0].p[P_PATK] = 40;                             /* knobs moved, PUNCH OFF: still nothing */
    trk[0].p[P_PCOMP] = 90;
    for (i = 0; i < CTL; i++)
        b[i] = c[i] = (int32_t)(noise32(&rng) >> 13) - (1 << 18);
    track_punch(&trk[0], b, CTL);
    check("PUNCH's knobs with PUNCH OFF: nothing", !memcmp(b, c, sizeof b));
    trk[0].p[P_PON] = 1;
    trk[0].p[P_PMIX] = 0;
    check("PUNCH ON at MIX 0: off (dry)", !punch_on(&trk[0]));
    host_init();                                       /* the mix with every stage at its default = the mix */
    for (i = 0; i < NTRK; i++)
        trk[i].step[0].on = trk[i].step[4].on = trk[i].step[10].on = 1;
    transport_req = 1;
    render_mix(wa, wb, SECS(1));
    host_init();
    for (i = 0; i < NTRK; i++) {
        trk[i].step[0].on = trk[i].step[4].on = trk[i].step[10].on = 1;
        trk[i].p[P_PATK] = 30;                         /* (moved, every stage OFF) */
        trk[i].p[P_EHPF] = 0;
    }
    song.g[G_BTHR] = 20;
    song.g[G_BATK] = 3;
    song.g[G_MFRQ] = 100;
    transport_req = 1;
    render_mix(wc, wd, SECS(1));
    check("the mix with every strip stage OFF (knobs moved) = the mix, bit for bit",
          !memcmp(wa, wc, sizeof wa) && !memcmp(wb, wd, sizeof wb));
}

/* ---------------------------------------------------------------- EQ */
static double eq_gain(track_t *t, double hz)
{
    int32_t b[CTL], in[CTL];
    uint32_t n, i;
    double ei = 0, eo = 0, ph = 0, inc = 2.0 * M_PI * hz / FS;
    memset(t->st.s, 0, sizeof t->st.s);
    for (n = 0; n < FS / CTL; n++) {
        for (i = 0; i < CTL; i++) {
            b[i] = in[i] = (int32_t)(100000.0 * sin(ph));
            ph += inc;
        }
        track_eq(t, b, CTL);
        if (n > FS / CTL / 2u)
            for (i = 0; i < CTL; i++) {
                ei += (double)in[i] * in[i];
                eo += (double)b[i] * b[i];
            }
    }
    return 10.0 * log10(eo / ei);
}
static void eq_set(track_t *t, int hp, int lo, int hi, int lp)
{
    t->p[P_EHPF] = (int16_t)hp;
    t->p[P_ELOW] = (int16_t)lo;
    t->p[P_EHIGH] = (int16_t)hi;
    t->p[P_ELPF] = (int16_t)lp;
}
static void t_eq(void)
{
    track_t *t = &trk[0];
    double fc;
    host_init();
    eq_set(t, 64, 0, 0, 127);
    fc = EQ_HP_HZ[64];
    check("EQ HPF: -6 dB at its corner (2 one-poles), -14 dB an octave below, flat 3 octaves above",
          fabs(eq_gain(t, fc) + 6.0) < 1.0 && eq_gain(t, fc / 2) < -13.0 && fabs(eq_gain(t, fc * 8)) < 0.5);
    eq_set(t, 0, 0, 0, 64);
    fc = EQ_LP_HZ[64];
    check("EQ LPF: -6 dB at its corner, -14 dB an octave above, flat 3 octaves below",
          fabs(eq_gain(t, fc) + 6.0) < 1.0 && eq_gain(t, fc * 2) < -13.0 && fabs(eq_gain(t, fc / 8)) < 0.5);
    eq_set(t, 0, 63, 0, 127);
    check("EQ LOW +12: about +11 dB at 30 Hz, +6 at 150 Hz, flat from 1.5 kHz",
          eq_gain(t, 30) > 10.0 && fabs(eq_gain(t, 150) - 6.0) < 1.5 && fabs(eq_gain(t, 1500)) < 0.5);
    eq_set(t, 0, -64, 0, 127);
    check("EQ LOW -12: about -11 dB at 30 Hz, -6 at 150 Hz", eq_gain(t, 30) < -10.0 && fabs(eq_gain(t, 150) + 6.0) < 1.5);
    eq_set(t, 0, 0, 63, 127);
    check("EQ HIGH +12: about +11 dB at 16 kHz, +6 near 4 kHz, flat at 400 Hz",
          eq_gain(t, 16000) > 10.5 && fabs(eq_gain(t, 4000) - 6.0) < 2.0 && fabs(eq_gain(t, 400)) < 0.5);
    eq_set(t, 0, 0, -64, 127);
    check("EQ HIGH -12: about -11 dB at 16 kHz", eq_gain(t, 16000) < -10.5);
    eq_set(t, 1, 0, 0, 126);
    check("EQ at its widest (HPF 20 Hz, LPF 20 kHz): 100 Hz .. 5 kHz flat (0.5 dB)",
          fabs(eq_gain(t, 100)) < 0.5 && fabs(eq_gain(t, 1000)) < 0.5 && fabs(eq_gain(t, 5000)) < 0.5);
}

/* the EQ rings out after the last voice, then the track goes idle and its states are cleared */
static void t_eq_tail(void)
{
    track_t *t = &trk[0];
    uint32_t b, rung = 0, idle = 0;
    host_init();
    eq_set(t, 70, 40, 0, 127);
    drum_hit(t, 127);
    for (b = 0; b < 2000u && (t->v[0].active || t->v[1].active); b++)
        render_mix(0, 0, CTL);
    for (b = 0; b < 40u; b++) {
        render_mix(0, 0, CTL);
        rung += t->st.ring != 0;
        idle |= !t->st.ring && !t->st.s[0] && !t->st.s[1] && !t->st.s[4];
    }
    check("EQ: the track keeps mixing EQ_TAIL blocks after its last voice, then idle, its states cleared",
          rung == EQ_TAIL - 1u && idle);
}

/* ---------------------------------------------------------------- PUNCH */
static void hit_wave(int32_t *x, uint32_t n, int kind)   /* a kick (55 Hz, its pitch falling) or a snare (noise) */
{
    uint32_t i;
    int32_t rng = 1234;
    for (i = 0; i < n; i++) {
        double t = (double)i / FS;
        if (!kind)
            x[i] = (int32_t)(20000.0 * exp(-t / 0.12) * sin(2.0 * M_PI * (55.0 + 120.0 * exp(-t / 0.02)) * t) +
                             (i < 40u ? 8000.0 * exp(-(double)i / 8.0) : 0.0));
        else
            x[i] = (int32_t)(14000.0 * exp(-t / 0.09) * ((int32_t)noise32(&rng) >> 16) / 32768.0 +
                             9000.0 * exp(-t / 0.05) * sin(2.0 * M_PI * 190.0 * t));
    }
}
static void punch_run(track_t *t, int32_t *y, const int32_t *x, uint32_t n, int atk, int sus, int cmp, int mix)
{
    uint32_t j;
    memset(&t->st, 0, sizeof t->st);
    t->p[P_PON] = 1;
    t->p[P_PATK] = (int16_t)atk;
    t->p[P_PSUS] = (int16_t)sus;
    t->p[P_PCOMP] = (int16_t)cmp;
    t->p[P_PMIX] = (int16_t)mix;
    memcpy(y, x, n * sizeof *x);
    for (j = 0; j < n; j += CTL)
        track_punch(t, y + j, CTL);
}
static void t_punch(void)
{
    track_t *t = &trk[0];
    uint32_t n = SECS(0.5), k, i;
    int32_t g0, h;
    double mx = 0, mn = 1e9;
    int ok_a = 1, ok_s = 1, ok_c = 1, ok_m = 1;
    host_init();
    for (k = 0; k < 2u; k++) {
        double r0, rt;
        int32_t p0;
        hit_wave(wa, n, (int)k);
        p0 = peak(wa, 0, FS / 200u);
        r0 = rms(wa, FS / 10u, FS * 3u / 10u);
        punch_run(t, wb, wa, n, 63, 0, 0, 127);
        rt = rms(wb, FS / 10u, FS * 3u / 10u);
        ok_a &= db(peak(wb, 0, FS / 200u), p0) > 9.0 && fabs(db(rt, r0)) < 1.0;   /* the hit up, the tail as it was */
        punch_run(t, wb, wa, n, -64, 0, 0, 127);
        ok_a &= db(peak(wb, 0, FS / 200u), p0) < -3.0;
        punch_run(t, wb, wa, n, 0, 63, 0, 127);
        ok_s &= db(rms(wb, FS / 10u, FS * 3u / 10u), r0) > 2.5 && peak(wb, 0, FS / 200u) == p0;
        punch_run(t, wb, wa, n, 0, -64, 0, 127);
        ok_s &= db(rms(wb, FS / 10u, FS * 3u / 10u), r0) < -2.5;
        punch_run(t, wb, wa, n, 0, 0, 127, 127);       /* COMP: the body under the hit (3:1), the makeup lifts both */
        ok_c &= db(peak(wb, 0, FS / 200u), p0) > 2.0 && db(rms(wb, FS * 3u / 100u, FS * 8u / 100u),
                                                             rms(wa, FS * 3u / 100u, FS * 8u / 100u)) < -1.0;
        punch_run(t, wc, wa, n, 63, -40, 80, 127);
        punch_run(t, wb, wa, n, 63, -40, 80, 64);       /* MIX 50 %: between the dry and the full */
        h = peak(wb, 0, FS / 200u);
        ok_m &= h > p0 && h < peak(wc, 0, FS / 200u);
    }
    check("PUNCH ATK +100 %: the hit's first 5 ms +9 dB or more, the tail within 1 dB; ATK -100 %: the hit -3 dB or more",
          ok_a);
    check("PUNCH SUS +100 % / -100 %: the tail (100..300 ms) +-2.5 dB or more, the hit as it was", ok_s);
    check("PUNCH COMP 100 %: the hit's peak up (makeup), the body under it (30..80 ms) down", ok_c);
    check("PUNCH MIX 50 %: between the dry and the full", ok_m);
    for (i = 0; i < SECS(1); i++)                      /* a steady 55 Hz tone: no transient, almost no ripple */
        wa[i] = (int32_t)(15000.0 * sin(2.0 * M_PI * 55.0 * i / FS));
    punch_run(t, wb, wa, SECS(1), 63, 63, 0, 127);
    for (i = SECS(0.5); i < SECS(1); i++)
        if (abs(wa[i]) > 3000) {
            double g = (double)wb[i] / wa[i];
            mx = g > mx ? g : mx;
            mn = g < mn ? g : mn;
        }
    check("PUNCH ATK and SUS +100 % on a steady 55 Hz tone: its gain ripples under 1 dB", db(mx, mn) < 1.0);
    g0 = t->st.g;                                      /* OFF: the gain back to unity over a block, no step */
    t->p[P_PON] = 0;
    for (i = 0; i < CTL; i++)
        wb[i] = 20000;
    track_punch(t, wb, CTL);
    check("PUNCH switched OFF: one block glides its gain back to unity (no step), then nothing",
          t->st.g == PUNCH_UNITY && !t->st.pon && abs(wb[0] - (int32_t)(((int64_t)20000 * g0) >> 14)) < 2000);
}

/* ---------------------------------------------------------------- PUNCH's cap */
static void t_cap(void)
{
    uint32_t k, n = 0;
    project_t *p = &proj_slot[1];
    fresh();
    for (k = 0; k < PUNCH_MAXTRK; k++)
        trk[k].p[P_PON] = 1;
    check("PUNCH: a 7th track is refused (6 TRACKS MAX), the 6 keep it",
          punch_refused(&trk[6], 0, 1) != 0 && punch_refused(&trk[5], 1, 0) == 0 && punch_refused(&trk[6], 0, 0) == 0);
    check(".. its message", !strcmp(punch_refused(&trk[7], 0, 1), "PUNCH: 6 TRACKS MAX"));
    for (k = 0; k < NTRK; k++)
        trk[k].p[P_PON] = 1;                           /* (8, set past the cap: a record from elsewhere) */
    project_save(1);
    power_cycle();
    project_load(1);
    for (k = 0; k < NTRK; k++)
        n += trk[k].p[P_PON] != 0;
    check("a project with PUNCH on 8 tracks loads it on its first 6", n == PUNCH_MAXTRK && trk[0].p[P_PON] &&
                                                                      trk[5].p[P_PON] && !trk[6].p[P_PON] &&
                                                                      !trk[7].p[P_PON]);
    (void)p;
}

/* the knob on the panel: FX > PUNCH, KNOB 1 */
static void t_cap_panel(void)
{
    uint32_t k, i;
    ui_host_init();
    for (k = 0; k < PUNCH_MAXTRK; k++)
        trk[k].p[P_PON] = 1;
    song.sel = 6;
    for (i = 0; i < NPAGES && !(cur_page()->graph == GR_PUNCH && page_id(cur_page(), 0) == P_PON) ; i++) {
        press(B_FX);
        ui_frame();
        release_all();
        ui_frame();
    }
    check("FX opens PUNCH (after RESON)", !ui.home && cur_page()->graph == GR_PUNCH && page_id(cur_page(), 0) == P_PON);
    turn(EN_K1, 1);
    ui_frame();
    check("PUNCH ON on a 7th track from the panel: refused, it stays OFF", !trk[6].p[P_PON]);
    trk[0].p[P_PON] = 0;
    turn(EN_K1, 1);
    ui_frame();
    check(".. with a track free: ON", trk[6].p[P_PON] == 1);
}

/* ---------------------------------------------------------------- the master bus */
static void bus_sine(double amp, double hz, uint32_t n, int32_t *l)   /* through mbus_block at the full MASTER level */
{
    int32_t a[CTL], b[CTL], w[CTL];
    uint32_t j, i;
    double ph = 0;
    memset(w, 0, sizeof w);
    memset(&mb, 0, sizeof mb);
    for (j = 0; j < n; j += CTL) {
        for (i = 0; i < CTL; i++) {
            a[i] = b[i] = (int32_t)(amp * 8192.0 * 4.0 * sin(ph));   /* (x4: mix_block's >> 2) */
            ph += 2.0 * M_PI * hz / FS;
        }
        mbus_block(a, b, w, CTL, MASTER_FULL);
        memcpy(l + j, a, sizeof a);
    }
}
static void t_mbus(void)
{
    uint32_t n = SECS(1);
    double in_db = -6.0, thr_db, out_db, want;
    host_init();
    song.g[G_BRAT] = 85;                               /* ~ 7.5:1 */
    song.g[G_BTHR] = 60;                               /* -19 dBFS */
    song.g[G_BATK] = 40;
    song.g[G_BREL] = 40;
    bus_sine(pow(10.0, in_db / 20.0), 1000.0, n, wa);
    thr_db = -(127 - 60) * 36.0 / 127.0;
    out_db = db(peak(wa, n / 2u, n), 32768.0);
    want = thr_db + (in_db - thr_db) / (MB_RAT_X10[85] / 10.0);
    check("GLUE: a steady sine 13 dB over THRSH comes out at THRSH + 13 dB / RATIO (within 1 dB)", fabs(out_db - want) < 1.0);
    check(".. its meter shows the reduction (within 1 dB)", fabs(mbus_gr_db10() / 10.0 - (in_db - want)) < 1.0);
    song.g[G_BMKUP] = 127;
    bus_sine(pow(10.0, in_db / 20.0), 1000.0, n, wb);
    check("MKUP 127: +18 dB on top (within 0.5 dB)", fabs(db(peak(wb, n / 2u, n), peak(wa, n / 2u, n)) - 18.0) < 0.5);
    host_init();
    song.g[G_BDRV] = 127;
    song.g[G_BCLIP] = 1;
    bus_sine(1.0, 100.0, n, wa);
    check("CLIP HARD: the peaks at the ceiling exactly (the limiter's threshold at the full level)",
          peak(wa, 0, n) == MB_CEIL * 4);
    song.g[G_BCLIP] = 0;
    bus_sine(1.0, 100.0, n, wb);
    check("CLIP SOFT: under the same ceiling, rounder (its peak under the hard one's)",
          peak(wb, 0, n) <= MB_CEIL * 4 && peak(wb, 0, n) > MB_CEIL * 3 && rms(wb, 0, n) < rms(wa, 0, n));
    host_init();
    song.g[G_MLOW] = 63;
    bus_sine(0.1, 60.0, n, wa);
    song.g[G_MLOW] = 0;
    song.g[G_MHIGH] = 1;                               /* (on, ~0 dB) */
    bus_sine(0.1, 60.0, n, wb);
    check("M.EQ LOW +12: a 60 Hz tone about +11 dB", fabs(db(rms(wa, n / 2u, n), rms(wb, n / 2u, n)) - 11.0) < 1.5);
    song.g[G_MHIGH] = 0;
    song.g[G_MMID] = -64;
    bus_sine(0.1, 1000.0, n, wa);
    song.g[G_MMID] = 1;
    bus_sine(0.1, 1000.0, n, wb);
    check("M.EQ MID -12 at FREQ 1 kHz: a 1 kHz tone about -10 dB", db(rms(wa, n / 2u, n), rms(wb, n / 2u, n)) < -8.0);
}

/* every stage at its most on a loud kit: no signed overflow (UBSan aborts), the output bounded */
static void t_extremes(void)
{
    uint32_t i;
    int32_t pk;
    host_init();
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        drum_set_model(t, DM_SMPL);
        t->p[P_E5] = (int16_t)(36 + (int32_t)i);
        t->p[P_LEVEL] = 127;
        t->p[P_DIST] = 127;
        t->p[P_LLEVEL] = 127;
        t->p[P_PON] = i < PUNCH_MAXTRK;
        t->p[P_PATK] = 63;
        t->p[P_PSUS] = 63;
        t->p[P_PCOMP] = 127;
        eq_set(t, 1, 63, 63, 126);
        t->step[0].on = t->step[1].on = 1;
        t->p[P_SLEN] = 2;
        t->p[P_SDIV] = 3;
    }
    song.g[G_MLOW] = song.g[G_MHIGH] = song.g[G_MMID] = 63;
    song.g[G_BRAT] = 127;
    song.g[G_BTHR] = 0;
    song.g[G_BATK] = 0;
    song.g[G_BMKUP] = 127;
    song.g[G_BDRV] = 127;
    song.master_q12 = MASTER_FULL;
    transport_req = 1;
    render_mix(wa, wb, SECS(2));
    pk = peak(wa, 0, SECS(2));
    check("every stage at its most, 8 loud tracks: no overflow, the output within the soft clip", pk <= 32767 && pk > 1000);
}

/* ---------------------------------------------------------------- projects, LOCK / MOTION / MIDI LEARN */
static void t_project(void)
{
    uint32_t i;
    int ok = 1;
    fresh();
    trk[2].p[P_PON] = 1;
    trk[2].p[P_PATK] = -30;
    trk[2].p[P_PSUS] = 63;
    trk[2].p[P_PCOMP] = 100;
    trk[2].p[P_PMIX] = 0;
    eq_set(&trk[5], 127, -64, 63, 0);
    song.g[G_MLOW] = -64;
    song.g[G_MMID] = 63;
    song.g[G_MFRQ] = 0;
    song.g[G_MHIGH] = 12;
    song.g[G_BTHR] = 0;
    song.g[G_BRAT] = 127;
    song.g[G_BATK] = 127;
    song.g[G_BREL] = 0;
    song.g[G_BMKUP] = 127;
    song.g[G_BDRV] = 77;
    song.g[G_BCLIP] = 1;
    project_save(0);
    power_cycle();
    project_load(0);
    check("a project keeps PUNCH (ON ATK SUS COMP MIX)", trk[2].p[P_PON] == 1 && trk[2].p[P_PATK] == -30 &&
                                                         trk[2].p[P_PSUS] == 63 && trk[2].p[P_PCOMP] == 100 &&
                                                         trk[2].p[P_PMIX] == 0);
    check(".. and the EQ at its extremes", trk[5].p[P_EHPF] == 127 && trk[5].p[P_ELOW] == -64 && trk[5].p[P_EHIGH] == 63 &&
                                           trk[5].p[P_ELPF] == 0);
    check(".. and the master bus", song.g[G_MLOW] == -64 && song.g[G_MMID] == 63 && song.g[G_MFRQ] == 0 &&
                                   song.g[G_MHIGH] == 12 && song.g[G_BTHR] == 0 && song.g[G_BRAT] == 127 &&
                                   song.g[G_BATK] == 127 && song.g[G_BREL] == 0 && song.g[G_BMKUP] == 127 &&
                                   song.g[G_BDRV] == 77 && song.g[G_BCLIP] == 1);
    check(".. the other parameters past the block where they were (xp, xp2, xp3)",
          proj_xp_get(&proj_slot[0], 2, P_IMIX) == 127 && proj_xp_get(&proj_slot[0], 2, P_SREL) == 40 &&
              proj_xp_get(&proj_slot[0], 2, P_SPLAY) == 0 && proj_g(&proj_slot[0], G_DMODE) == 0);
    check("the record keeps its size (3840 B: one flash sector's payload)", sizeof(project_t) == 3840u);
    memset(proj_slot[0].xp4, 0, sizeof proj_slot[0].xp4);   /* a record from before them: 0 there */
    memset(proj_slot[0].xg, 0, sizeof proj_slot[0].xg);
    proj_slot[0].sum = proj_sum(&proj_slot[0]);
    proj_load(0, 0);
    for (i = 0; i < NTRK; i++)
        ok &= !trk[i].p[P_PON] && trk[i].p[P_PMIX] == 127 && !eq_on(&trk[i]);
    check("a project from before them: PUNCH OFF (MIX 100 %), EQ flat, the master bus OFF at its defaults",
          ok && !mbus_on() && song.g[G_BTHR] == GP[G_BTHR].def && song.g[G_MFRQ] == 64 && song.g[G_BATK] == 85);
}
static void t_learn(void)
{
    uint32_t id;
    int ok = 1;
    for (id = P_PATK; id <= P_ELPF; id++)
        ok &= motion_param(id) && ml_param_ok(id);
    check("PUNCH's ATK SUS COMP MIX, the EQ's four: LOCK / MOTION and MIDI LEARN take them", ok);
    check("PUNCH's ON: not (capped, as RESON's MODEL)", !motion_param(P_PON) && !ml_param_ok(P_PON));
    host_init();
    old_set_model(&trk[0], DM_SMPL);
    memset(&mo.b, 0, sizeof mo.b);
    trk[0].step[3].on = 1;
    lk_put(&mo.b, lk_key(0, 3, P_EHPF), 90, 1);
    lk_put(&mo.b, lk_key(0, 3, P_PATK), -50, 1);
    motion_step(&trk[0], 3, MS_ALL);
    check("a step's LOCK of HPF and ATK plays on its step", trk[0].p[P_EHPF] == 90 && trk[0].p[P_PATK] == -50);
    motion_step(&trk[0], 4, MS_ALL);
    check(".. and lets go after it", trk[0].p[P_EHPF] == 0 && trk[0].p[P_PATK] == 0);
    memset(&mo.b, 0, sizeof mo.b);
}

/* ---------------------------------------------------------------- the pages and their screens */
static void snap(const char *name)
{
    char path[96];
    uint32_t i;
    for (i = 0; i < 3u; i++)
        ui_frame();
    snprintf(path, sizeof path, "build/ui_shots/%s.ppm", name);
    shot(path);
}
static void t_pages(void)
{
    static const char *const T[] = {"PUNCH", "PUNCH", "EQ", "M.EQ", "GLUE", "M.OUT"};
    uint32_t i, k, found = 0, pos;
    char path[96];
    ui_host_init();
    mkdir("build", 0755);
    mkdir("build/ui_shots", 0755);
    mkdir("build/ui_shots/strip", 0755);
    trk[0].p[P_PON] = 1;
    trk[0].p[P_PATK] = 40;
    trk[0].p[P_PSUS] = -24;
    trk[0].p[P_PCOMP] = 60;
    eq_set(&trk[0], 40, 20, 24, 100);
    song.g[G_MLOW] = 10;
    song.g[G_MMID] = -8;
    song.g[G_MHIGH] = 14;
    song.g[G_BRAT] = 60;
    song.g[G_BTHR] = 80;
    song.g[G_BMKUP] = 24;
    song.g[G_BDRV] = 40;
    trk[0].step[0].on = trk[0].step[8].on = 1;
    transport_req = 1;
    for (i = 0; i < 40u; i++)
        render_mix(0, 0, CTL);
    for (i = 0; i < NPAGES; i++) {
        for (k = 0; k < 6u; k++)
            if (!strcmp(PAGES[i].title, T[k]) && (k != 1u || PAGES[i].id[0] == P_PMIX) && (k != 0u || PAGES[i].id[0] == P_PON)) {
                ui.page = (uint8_t)i;
                ui.home = 0;
                page_entered();
                snprintf(path, sizeof path, "strip/%u_%s%s", (unsigned)k, T[k], k == 1u ? "2" : "");
                snap(path);
                found |= 1u << k;
            }
    }
    check("the pages: PUNCH 1/2, 2/2, EQ (FX), M.EQ, GLUE, M.OUT (HOME); screens: build/ui_shots/strip", found == 63u);
    ui.page = (uint8_t)page_first(FAM_HOME);
    ui.home = 0;
    check("HOME has 6 pages now (HOME, COMP 2, the master bus 3)", fam_pages(FAM_HOME, &pos) == 5u && pos == 1u);
    for (i = 0; i < NPAGES; i++)
        if (PAGES[i].fam == FAM_FX && PAGES[i].graph == GR_EQ)
            break;
    ui.page = (uint8_t)i;
    check("FX: 11 pages (FILTER 2, FX, INSERT 2, SLICER, RESON 2, PUNCH 2, EQ), EQ the last", fam_pages(FAM_FX, &pos) == 11u &&
                                                                                       pos == 11u);
}

int main(void)
{
    t_defaults();
    t_eq();
    t_eq_tail();
    t_punch();
    t_cap();
    t_cap_panel();
    t_mbus();
    t_extremes();
    t_project();
    t_learn();
    t_pages();
    printf("strip_test: %s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
    return fails ? 1 : 0;
}
