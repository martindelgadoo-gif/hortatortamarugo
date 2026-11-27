/* SPDX-License-Identifier: GPL-3.0-only
 * Sampler fork: 2026 (Tamarugo), on Hortator (DEADACTIVE) and Felucca (Hügelton Instruments) */
/* The channel strip: PUNCH and EQ on each track, the master bus before the limiter. Fixed point throughout; every
 * stage at its power-on value is skipped, so a project without them sounds bit for bit as before.
 *
 * Per track (fx.c mix_part): ... RESON, FILTER, SRR -> PUNCH -> DIST -> INSERT -> EQ -> SLICER -> LEVEL, PAN, sends.
 * PUNCH: a transient shaper and a light compressor in one gain, on 6 tracks at most (PUNCH_MAXTRK: the owner's cap,
 *   like ACID's). Two envelopes of |x| (fast: 0.2 ms attack / 12 ms release; slow: 23 ms / 93 ms); every STRIP_SUB
 *   samples their difference in octaves (log2, comp.c) is the transient: ATK scales it where the fast one leads (the
 *   hit), SUS where it trails (the tail); COMP compresses the slow one 3:1 above a threshold it lowers (0 .. -18 dB
 *   under a full voice), with half the reduction back as makeup; the sum, -24 .. +12 dB, becomes the gain (comp_exp2),
 *   ramped over the STRIP_SUB samples; MIX blends it with the dry (the gain's way from unity). The output is clamped
 *   to the track's range (filter.c FLT_OMAX), where mix_part's level product fits.
 * EQ: HPF (2 poles, 20 Hz .. 2 kHz; 0 OFF), a LOW shelf (around 150 Hz) and a HIGH shelf (around 4 kHz) of +-12 dB, LPF (2 poles,
 *   200 Hz .. 20 kHz; 127 OFF): trapezoidal one-pole sections (12 dB / octave for the filters), their states 8 bits
 *   below the signal (no dead band to speak of), one pass over the block. After the last voice it rings out for EQ_TAIL
 *   blocks (8.7 ms; the track keeps mixing: filter.c trk_inserts, strip_live), then its states are cleared.
 * Master bus (fx.c mix_block): the dry + wet sum, before the MASTER level (so the knob never changes how it
 *   compresses) and the limiter: a 3-band EQ (low below FREQ / 3, high above FREQ x 3, mid the rest; +-12 dB each),
 *   a stereo-linked glue compressor (peak, 8-sample blocks; THRSH -36 .. 0 dBFS, RATIO 1:1 (OFF) .. 20:1, ATK 0.1 ..
 *   100 ms, REL 30 ms .. 2 s) and its MKUP (0 .. +18 dB), then the clipper: DRIVE 1x .. 8x into a soft (tanh) or hard
 *   clip at the limiter's threshold (-5.2 dBFS at the full level: the clip shapes the peaks, the limiter is left little
 *   to do). */
/* (strip_tables.h: included by params.c, which formats these knobs) */
#define PUNCH_MAXTRK 6u                  /* PUNCH on 6 tracks at most (owner 2026-11-27: ~0.7 % CPU a track) */
#define STRIP_OMAX 524287                /* the track's range (filter.c FLT_OMAX) */
#define STRIP_XMAX (1 << 20)             /* a stage's input clamp: x << 8 and its difference with a state fit 32 bits */
#define PUNCH_UNITY 16384                /* Q14 */
#ifndef PUNCH_FA
#define PUNCH_FA 3                       /* the envelopes: one-pole steps 2^-k a sample (44.1 kHz): fast attack 0.18 ms, */
#define PUNCH_FR 10                      /* .. fast release 23 ms, */
#define PUNCH_SA 8                       /* .. slow attack 5.8 ms, */
#define PUNCH_SR 13                      /* .. slow release 186 ms */
#endif
#define PUNCH_FLOOR 64                   /* the envelopes' floor (~ -51 dB under a full voice): no gain moves below */
#define PUNCH_L0 950272                  /* log2 of a full voice (23170, VOICE_FS's peak), Q16 */
#define PUNCH_CTHR 1548                  /* COMP: the threshold falls 3 octaves (18 dB) over 0..127, Q16 a step */
#define PUNCH_CMK 258                    /* .. and the makeup rises half of that (0 .. +9 dB) */
#define PUNCH_GMIN (-4 * 65536)            /* the gain's range, log2 Q16: -24 dB .. +12 dB */
#define PUNCH_GMAX (2 * 65536)

static int punch_on(const track_t *t)
{
    return t->p[P_PON] && (t->p[P_PATK] | t->p[P_PSUS] | t->p[P_PCOMP]) && t->p[P_PMIX] > 0;
}
static int eq_on(const track_t *t)
{
    return t->p[P_EHPF] > 0 || t->p[P_ELPF] < 127 || t->p[P_ELOW] || t->p[P_EHIGH];
}

/* PUNCH's cap: the tracks with it ON, other than except; the ON knob from -> to on t: 0 allowed, else why not */
static uint32_t punch_tracks(const track_t *except)
{
    uint32_t i, n = 0;
    for (i = 0; i < NTRK; i++)
        n += &trk[i] != except && trk[i].p[P_PON] != 0;
    return n;
}
static const char *punch_refused(const track_t *t, int32_t from, int32_t to)
{
    if (to && !from && punch_tracks(t) >= PUNCH_MAXTRK)
        return "PUNCH: 6 TRACKS MAX";
    return 0;
}
/* the PUNCH gain for the envelopes now (Q14, MIX applied) */
static int32_t punch_gain(const track_t *t, int32_t ef, int32_t es)
{
    int32_t lf = comp_log2(ef + PUNCH_FLOOR), ls = comp_log2(es + PUNCH_FLOOR), d = lf - ls, g, gt, cmp, mix;
    g = d > 0 ? (d * clamp(t->p[P_PATK], -64, 63)) >> 6 : (-d * clamp(t->p[P_PSUS], -64, 63)) >> 6;
    cmp = clamp(t->p[P_PCOMP], 0, 127);
    if (cmp) {
        int32_t over = ls - (PUNCH_L0 - cmp * PUNCH_CTHR);
        if (over > 0)
            g -= (over * 171) >> 8;                         /* 3:1: two thirds of the excess */
        g += cmp * PUNCH_CMK;
    }
    gt = comp_exp2(clamp(g, PUNCH_GMIN, PUNCH_GMAX)) >> 2;  /* Q16 -> Q14 */
    mix = clamp(t->p[P_PMIX], 0, 127);
    mix += mix >> 6;                                        /* 0..128 */
    return PUNCH_UNITY + (((gt - PUNCH_UNITY) * mix) >> 7);
}

/* PUNCH on track t's block b (fx.c mix_part, before DIST). Off: nothing, after a last block that takes the gain back
 * to unity (no step) */
static __attribute__((noinline)) void track_punch(track_t *t, int32_t *b, uint32_t n)
{
    strip_t *s = &t->st;
    int32_t ef = s->ef, es = s->es, g = s->g;
    uint32_t j, i, on = (uint32_t)punch_on(t);
    if (!on && !s->pon)
        return;
    if (!s->pon)
        ef = es = 0, g = PUNCH_UNITY;                       /* switched on: from rest */
    for (j = 0; j < n; j += STRIP_SUB) {
        uint32_t m = n - j < STRIP_SUB ? n - j : STRIP_SUB;
        int32_t gt = on ? punch_gain(t, ef, es) : PUNCH_UNITY;
        int32_t step = m == STRIP_SUB ? (gt - g) >> 3 : (gt - g) / (int32_t)m;   /* (no divide in the usual case) */
        for (i = j; i < j + m; i++) {
            int32_t x = b[i], a = x < 0 ? -x : x;
            if (a > STRIP_XMAX)
                a = STRIP_XMAX;
            ef += a > ef ? (a - ef) >> PUNCH_FA : (a - ef) >> PUNCH_FR;
            es += a > es ? (a - es) >> PUNCH_SA : (a - es) >> PUNCH_SR;
            g += step;
            b[i] = clamp((int32_t)(((int64_t)x * g) >> 14), -STRIP_OMAX, STRIP_OMAX);
        }
        g = gt;
    }
    s->ef = ef;
    s->es = es;
    s->g = g;
    s->pon = (uint8_t)on;
}

/* one step of the trapezoidal one-pole low-pass (Zavalishin's TPT: v = (x - s) G, y = v + s, s = y + v): the state s
 * is Q8 (x 256), G Q16 (strip_tables.h); returns the low-pass, rounded */
static inline __attribute__((always_inline)) int32_t eq_lp1(int32_t x, int32_t *z, uint32_t k)
{
    int32_t v = (int32_t)(((int64_t)(x * 256 - *z) * k) >> 16), y = v + *z;
    *z = y + v;
    return (y + 128) >> 8;
}

/* EQ on track t's block b (fx.c mix_part, after the INSERT, before the SLICER): one pass, the stages in use. Each
 * stage's output is clamped to the track's range, so the next one's x * 256 and its difference with a state fit */
static __attribute__((noinline)) void track_eq(track_t *t, int32_t *b, uint32_t n)
{
    strip_t *s = &t->st;
    int32_t hp = clamp(t->p[P_EHPF], 0, 127), lp = clamp(t->p[P_ELPF], 0, 127);
    int32_t il = clamp(t->p[P_ELOW], -64, 63) + 64, ih = clamp(t->p[P_EHIGH], -64, 63) + 64, gl = EQ_G1[il], gh = EQ_G1[ih];
    uint32_t kl = EQ_LO_K[il], kh = EQ_HI_K[ih];
    int32_t z0 = s->s[0], z1 = s->s[1], z2 = s->s[2], z3 = s->s[3], z4 = s->s[4], z5 = s->s[5];
    uint32_t i, hk = EQ_HP_K[hp], lk = lp < 127 ? EQ_LP_K[lp] : 0u;
    if (!eq_on(t)) {
        s->s[0] = s->s[1] = s->s[2] = s->s[3] = s->s[4] = s->s[5] = 0;
        return;
    }
    for (i = 0; i < n; i++) {
        int32_t x = clamp(b[i], -STRIP_OMAX, STRIP_OMAX);
        if (hk) {                                           /* HPF: x - LP(x), twice */
            x -= eq_lp1(x, &z0, hk);
            x -= eq_lp1(x, &z1, hk);
        }
        if (gl)                                             /* LOW: x + g1 LP(x) */
            x = clamp(x + (int32_t)(((int64_t)eq_lp1(x, &z4, kl) * gl) >> 12), -STRIP_OMAX, STRIP_OMAX);
        if (gh)                                             /* HIGH: x + g1 (x - LP(x)) */
            x = clamp(x + (int32_t)(((int64_t)(x - eq_lp1(x, &z5, kh)) * gh) >> 12), -STRIP_OMAX, STRIP_OMAX);
        if (lk) {                                           /* LPF: LP(LP(x)) */
            x = eq_lp1(x, &z2, lk);
            x = eq_lp1(x, &z3, lk);
        }
        b[i] = clamp(x, -STRIP_OMAX, STRIP_OMAX);
    }
    s->s[0] = z0, s->s[1] = z1, s->s[2] = z2, s->s[3] = z3, s->s[4] = z4, s->s[5] = z5;
}

/* filter.c trk_inserts, every block of track t (snd: its voices, RESON or FILTER sound): PUNCH's envelopes start again
 * from the next hit once nothing sounds; the EQ rings out EQ_TAIL blocks after the sound (the track keeps mixing),
 * then its states are cleared (the next hit starts from silence). Returns the track's "sounding" for mix_part */
#define EQ_TAIL 12u                      /* 8.7 ms */
static uint32_t strip_live(track_t *t, uint32_t snd)
{
    strip_t *s = &t->st;
    if (snd) {
        s->ring = (uint8_t)(eq_on(t) ? EQ_TAIL : 0u);
        return snd;
    }
    s->ef = s->es = 0;
    if (!s->ring)
        return 0;
    if (!--s->ring)
        s->s[0] = s->s[1] = s->s[2] = s->s[3] = s->s[4] = s->s[5] = 0;
    return 1;
}

/* ------------------------------------------------------------- the master bus --- */
#define MB_MAX 524287                    /* mix_block's range before the MASTER level (its product fits) */
#define MB_T0 (13 << 16)                 /* 0 dBFS at the full MASTER level: 8192 here, log2 Q16 */
#define MB_TSTEP 3096                    /* THRSH: 6 octaves (36 dB) over 0..127 */
#define MB_MKSTEP 1548                   /* MKUP: 3 octaves (18 dB) over 0..127 */
#define MB_CEIL (LIM_T / 4)              /* the clip's ceiling: the limiter's threshold at the full MASTER level (fx.c,
                                          * x 4 there: -5.2 dBFS), so it is left little to do */
#define MB_CEIL_IN 7457                  /* the soft clip's input scale: 32768 / MB_CEIL, Q10 */
static struct {
    int32_t e[4];                        /* the EQ split's states (Q8): left low, left high, right low, right high */
    int32_t gr;                          /* the compressor's reduction, log2 Q16 (>= 0) */
    int32_t g;                           /* the bus gain playing (Q14) */
    uint8_t live;                        /* ran the last block (else from rest) */
} mb;

static int mbus_on(void)
{
    return (song.g[G_MLOW] | song.g[G_MMID] | song.g[G_MHIGH] | song.g[G_BRAT] | song.g[G_BMKUP] | song.g[G_BDRV]) != 0;
}
static int32_t strip_db10(int32_t l2)              /* log2 Q16 -> 0.1 dB (60.2 an octave) */
{
    return (int32_t)(((int64_t)l2 * 3853) >> 22);
}
static int32_t mbus_gr_db10(void) { return strip_db10(mb.gr); }   /* the meter */

static inline __attribute__((always_inline)) int32_t mb_split(int32_t x, int32_t *el, int32_t *eh, uint32_t kl,
                                                              uint32_t kh, int32_t gl, int32_t gm, int32_t gh)
{
    int32_t lo = eq_lp1(x, el, kl), hi = x - eq_lp1(x, eh, kh), mid = x - lo - hi;
    return clamp(x + (int32_t)(((int64_t)lo * gl + (int64_t)mid * gm + (int64_t)hi * gh) >> 12), -MB_MAX, MB_MAX);
}

static __attribute__((noinline)) void mb_eq(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i, f = (uint32_t)clamp(song.g[G_MFRQ], 0, 127), kl = MB_LO_K[f], kh = MB_HI_K[f];
    int32_t gl = EQ_G1[clamp(song.g[G_MLOW], -64, 63) + 64], gm = EQ_G1[clamp(song.g[G_MMID], -64, 63) + 64];
    int32_t gh = EQ_G1[clamp(song.g[G_MHIGH], -64, 63) + 64];
    for (i = 0; i < n; i++) {
        l[i] = mb_split(l[i], &mb.e[0], &mb.e[1], kl, kh, gl, gm, gh);
        r[i] = mb_split(r[i], &mb.e[2], &mb.e[3], kl, kh, gl, gm, gh);
    }
}

static __attribute__((noinline)) void mb_comp(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t j, i, slope = MB_SLOPE[clamp(song.g[G_BRAT], 0, 127)];
    uint32_t ka = MB_ATK_K[clamp(song.g[G_BATK], 0, 127)], kr = MB_REL_K[clamp(song.g[G_BREL], 0, 127)];
    int32_t thr = MB_T0 - (127 - clamp(song.g[G_BTHR], 0, 127)) * MB_TSTEP, mk = clamp(song.g[G_BMKUP], 0, 127) * MB_MKSTEP;
    int32_t gr = mb.gr, g = mb.g;
    for (j = 0; j < n; j += STRIP_SUB) {
        uint32_t m = n - j < STRIP_SUB ? n - j : STRIP_SUB;
        int32_t pk = 0, tg = 0, gt, step;
        if (slope) {                                        /* the block's peak: its reduction, smoothed */
            for (i = j; i < j + m; i++) {
                int32_t a = l[i] < 0 ? -l[i] : l[i], b = r[i] < 0 ? -r[i] : r[i];
                a = a > b ? a : b;
                pk = a > pk ? a : pk;
            }
            tg = comp_log2(pk + 16) - thr;
            tg = tg > 0 ? (int32_t)(((uint32_t)tg * slope) >> 8) : 0;
        }
        gr += (int32_t)(((int64_t)(tg - gr) * (tg > gr ? ka : kr)) >> 16);
        gt = comp_exp2(clamp(mk - gr, -6 * 65536, 3 * 65536)) >> 2;
        step = m == STRIP_SUB ? (gt - g) >> 3 : (gt - g) / (int32_t)m;
        for (i = j; i < j + m; i++) {
            g += step;
            l[i] = clamp((int32_t)(((int64_t)l[i] * g) >> 14), -MB_MAX, MB_MAX);
            r[i] = clamp((int32_t)(((int64_t)r[i] * g) >> 14), -MB_MAX, MB_MAX);
        }
        g = gt;
    }
    mb.gr = gr;
    mb.g = g;
}

static __attribute__((noinline)) void mb_clip(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i, d = MB_DRV[clamp(song.g[G_BDRV], 1, 127)];
    if (song.g[G_BCLIP]) {                                  /* HARD */
        for (i = 0; i < n; i++) {
            l[i] = clamp((int32_t)(((int64_t)l[i] * d) >> 8), -MB_CEIL, MB_CEIL);
            r[i] = clamp((int32_t)(((int64_t)r[i] * d) >> 8), -MB_CEIL, MB_CEIL);
        }
    } else {                                                /* SOFT: MB_CEIL x tanh(x / MB_CEIL) (dsp.c softclip) */
        for (i = 0; i < n; i++) {
            int32_t a = clamp((int32_t)(((int64_t)l[i] * d) >> 8), -(1 << 18), 1 << 18);
            int32_t b = clamp((int32_t)(((int64_t)r[i] * d) >> 8), -(1 << 18), 1 << 18);
            l[i] = (softclip((a * MB_CEIL_IN) >> 10) * MB_CEIL + 16384) >> 15;
            r[i] = (softclip((b * MB_CEIL_IN) >> 10) * MB_CEIL + 16384) >> 15;
        }
    }
}

/* the master bus (fx.c mix_block, in place of its master level loop when a stage is on): the dry + wet sum as that loop
 * makes it, the EQ, the compressor and its makeup, the clipper, then the MASTER level mg (Q12) */
static __attribute__((noinline)) void mbus_block(int32_t *l, int32_t *r, const int32_t *wet, uint32_t n, int32_t mg)
{
    uint32_t i;
    if (!mb.live) {
        memset(&mb, 0, sizeof mb);
        mb.g = PUNCH_UNITY;
        mb.live = 1;
    }
    for (i = 0; i < n; i++) {
        l[i] = clamp((l[i] + wet[i]) >> 2, -MB_MAX, MB_MAX);
        r[i] = clamp((r[i] + wet[i]) >> 2, -MB_MAX, MB_MAX);
    }
    if (song.g[G_MLOW] | song.g[G_MMID] | song.g[G_MHIGH])
        mb_eq(l, r, n);
    if (song.g[G_BRAT] | song.g[G_BMKUP] | mb.gr)
        mb_comp(l, r, n);
    else
        mb.g = PUNCH_UNITY;
    if (song.g[G_BDRV])
        mb_clip(l, r, n);
    for (i = 0; i < n; i++) {
        l[i] = (l[i] * mg) >> 10;                           /* fits: |x| <= MB_MAX, mg <= Q12 full (as mix_block) */
        r[i] = (r[i] * mg) >> 10;
    }
}
