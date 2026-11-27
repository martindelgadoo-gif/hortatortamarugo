/* SPDX-License-Identifier: GPL-3.0-only
 * Sampler fork: 2026 (Tamarugo) */
/* WAV renders of the channel strip for listening: one beat (8 SAMPLE tracks on the GM kit, 92 BPM, 4 bars and a tail)
 * through the whole mix, four ways: dry, PUNCH, EQ, and PUNCH + EQ + the master bus. Also each file's peak and RMS.
 *   strip_render OUTDIR */
#include "drum_host.h"
#include <sys/stat.h>

#define SECS(s) ((uint32_t)((s) * FS) / CTL * CTL)
#define LEN SECS(11.5)
static int32_t L[LEN], R[LEN];

static void wav(const char *dir, const char *name, uint32_t n)
{
    char path[256];
    FILE *f;
    uint32_t v, i;
    uint16_t a = 1, ch = 2, ba = 4, bits = 16;
    uint32_t sr = FS, br = FS * 4;
    double s = 0;
    int32_t pk = 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "wb");
    fwrite("RIFF", 1, 4, f); v = 36 + n * 4; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
    fwrite(&a, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); v = n * 4; fwrite(&v, 4, 1, f);
    for (i = 0; i < n; i++) {
        int16_t x[2] = {(int16_t)clamp(L[i], -32768, 32767), (int16_t)clamp(R[i], -32768, 32767)};
        fwrite(x, 2, 2, f);
        s += (double)L[i] * L[i] + (double)R[i] * R[i];
        pk = abs(L[i]) > pk ? abs(L[i]) : pk;
        pk = abs(R[i]) > pk ? abs(R[i]) : pk;
    }
    fclose(f);
    printf("%-22s peak %6.1f dBFS  rms %6.1f dBFS\n", name, 20.0 * log10(pk / 32768.0 + 1e-9),
           10.0 * log10(s / (2.0 * n) / (32768.0 * 32768.0) + 1e-12));
}

/* the beat: track, GM note, 16 steps ('X' accent, 'x' a hit) */
static const struct { uint8_t note; const char *pat; } BEAT[NTRK] = {
    {36, "X.....x.x.X....."},   /* kick */
    {38, "....X.......X..."},   /* snare */
    {42, "x.x.x.x.x.x.x.x."},   /* closed hat */
    {46, "..............x."},   /* open hat */
    {37, ".......x......x."},   /* rim */
    {39, "............x..."},   /* clap, on the second snare */
    {45, ".............x.x"},   /* tom */
    {49, "X..............."},   /* crash */
};

static void beat(void)
{
    uint32_t i, k;
    host_init_live();
    song.g[G_BPM] = 92;
    song.master_q12 = MASTER_FULL;
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        drum_set_model(t, DM_SMPL);
        t->p[P_NOTE] = BEAT[i].note;
        t->p[P_E5] = BEAT[i].note;
        for (k = 0; k < 16u; k++) {
            t->step[k].on = BEAT[i].pat[k] != '.';
            t->step[k].acc = BEAT[i].pat[k] == 'X';
        }
        t->p[P_SLEN] = 16;
    }
    trk[2].p[P_LEVEL] = 92;                            /* the hats under the drums */
    trk[3].p[P_LEVEL] = 88;
    trk[7].p[P_LEVEL] = 90;
    trk[1].p[P_REV] = 34;                              /* a room on the snare and the clap */
    trk[5].p[P_REV] = 40;
    trk[2].p[P_PAN] = 14;
    trk[3].p[P_PAN] = 14;
    trk[4].p[P_PAN] = -18;
    trk[6].p[P_PAN] = -24;
}

static void punch(void)
{
    static const int8_t P[5][4] = {   /* track, ATK, SUS, COMP */
        {0, 40, -20, 40}, {1, 30, 10, 50}, {2, 25, -35, 0}, {5, 24, -10, 30}, {4, 20, -20, 0},
    };
    uint32_t i;
    for (i = 0; i < 5u; i++) {
        track_t *t = &trk[(uint32_t)P[i][0]];
        t->p[P_PON] = 1;
        t->p[P_PATK] = P[i][1];
        t->p[P_PSUS] = P[i][2];
        t->p[P_PCOMP] = P[i][3];
    }
}

static void eq(void)
{
    trk[0].p[P_EHPF] = 9;                              /* kick: 27 Hz, +3 dB lows, 8 kHz top */
    trk[0].p[P_ELOW] = 16;
    trk[0].p[P_ELPF] = 101;
    trk[1].p[P_EHPF] = 50;                             /* snare: 115 Hz, +3 dB air */
    trk[1].p[P_EHIGH] = 16;
    trk[2].p[P_EHPF] = 83;                             /* hats: 410 Hz up, +2 dB */
    trk[2].p[P_EHIGH] = 11;
    trk[3].p[P_EHPF] = 83;
    trk[5].p[P_EHPF] = 64;                             /* clap: 200 Hz */
    trk[6].p[P_ELPF] = 90;                             /* tom: 5 kHz top */
    trk[7].p[P_EHPF] = 89;                             /* crash: 500 Hz .. 12 kHz */
    trk[7].p[P_ELPF] = 112;
}

static void master(void)
{
    song.g[G_MLOW] = 11;                               /* +2 dB lows, -1 dB mids, +2 dB highs */
    song.g[G_MMID] = -5;
    song.g[G_MHIGH] = 11;
    song.g[G_BTHR] = 78;                               /* -14 dBFS, 3:1, 10 ms, 200 ms, no makeup */
    song.g[G_BRAT] = 47;
    song.g[G_BATK] = 85;
    song.g[G_BREL] = 57;
    song.g[G_BMKUP] = 0;
    song.g[G_BDRV] = 14;                               /* +2 dB into the soft clip */
    song.g[G_BCLIP] = 0;
}

static void render(const char *dir, const char *name)
{
    transport_req = 1;
    render_mix(L, R, SECS(10.43));                     /* 4 bars at 92 BPM */
    transport_req = 2;                                 /* STOP: the tails ring out */
    render_mix(L + SECS(10.43), R + SECS(10.43), LEN - SECS(10.43));
    wav(dir, name, LEN);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "build/strip_renders";
    mkdir(dir, 0755);
    beat();
    render(dir, "01_seco.wav");
    beat();
    punch();
    render(dir, "02_punch.wav");
    beat();
    eq();
    render(dir, "03_eq.wav");
    beat();
    punch();
    eq();
    master();
    render(dir, "04_master_completo.wav");
    return 0;
}
