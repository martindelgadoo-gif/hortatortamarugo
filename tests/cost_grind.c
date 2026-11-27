/* SPDX-License-Identifier: GPL-3.0-only
 * Sampler fork: 2026 (Tamarugo)
 * Host cost of the mix by scenario, where the host has no instruction counter (a Linux VM, CI): each scenario runs
 * alone under callgrind (tools/cost_grind.sh), which counts only the measured render (CALLGRIND_TOGGLE_COLLECT). The
 * scenarios are tests/drum_test.c test_cost's (the realistic heavy kit, the extreme kit) and the sampler's own.
 *   build/host/cost_grind SCENARIO          prints "SCENARIO SAMPLES"; the instructions are callgrind's
 *   build/host/cost_grind --list            the scenarios */
#include "drum_host.h"
#define SECS(s) ((uint32_t)((s) * FS) / CTL * CTL)
#include <valgrind/callgrind.h>

static int32_t wl[SECS(4)], wr[SECS(4)];

static const char *const PAT[NTRK] = {
    "x...x...x...x..x", "....x.......x...", "....x.......x..x", "x.x.x.x.x.x.x.x.",
    "..x...x...x...x.", "......x....x....", ".x.....x..x.....", "x...............",
};

/* test_cost's realistic heavy kit: the demo pattern, layer / DIST / SLICER / sends on 8, RESON CHORD + STRNG */
static void heavy_kit(int sampler)
{
    uint32_t i, k;
    host_init();
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        if (sampler) {                                 /* the same pattern and FX, every track the SAMPLE model */
            drum_set_model(t, DM_SMPL);
            t->p[P_E5] = (int16_t)(36 + (int32_t)i);   /* (the GM kit's sounds) */
        }
        for (k = 0; k < 16; k++)
            t->step[k].on = PAT[i][k] == 'x';
        t->p[P_LLEVEL] = 100;
        t->p[P_LKEY] = 38;
        t->p[P_DIST] = 40;
        t->p[P_SLCR] = 1;
        t->p[P_CHOR] = t->p[P_DLY] = t->p[P_REV] = 40;
        t->p[P_RMODEL] = (int16_t)(i == 1u ? RS_CHORD : i == 3u ? RS_STRNG : RS_OFF);
    }
}

/* test_cost's extreme kit (kit_cost): 8 tracks of model mi kept busy, every FX */
static void extreme_kit(uint32_t mi, int layers, int filter)
{
    uint32_t i;
    host_init();
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        old_set_model(t, mi);
        t->p[P_CHOKE] = (int16_t)(mi == DM_HATC || mi == DM_HATO || mi == DM_HMETL || mi == DM_HNOIS || mi == DM_CHTRX ||
                                  mi == DM_OHTRX || mi == DM_HHEFM);
        t->p[P_E1] = 127;
        if (mi == DM_SMPL) {
            t->p[P_E0] = 24;
            t->p[P_E3] = 127;
            t->p[P_E5] = 38;
        }
        t->p[P_LLEVEL] = layers ? 100 : 0;
        t->p[P_LKEY] = 38;
        t->p[P_DIST] = 60;
        t->p[P_CHOR] = t->p[P_DLY] = t->p[P_REV] = 60;
        t->p[P_SLCR] = 1;
        t->p[P_SDIV] = 3;
        t->p[P_RDECAY] = 127;
        if (filter) {
            t->p[P_FTYPE] = FT_LP;
            t->p[P_FCUT] = 70;
            t->p[P_FRESO] = 60;
            t->p[P_FENV] = 30;
        }
        memset(t->step, 0, sizeof t->step);
        t->step[0].on = t->step[1].on = 1;
        t->p[P_SLEN] = 2;
    }
    song.g[G_BPM] = 240;
}

#ifdef COST_EXTRA
#include COST_EXTRA                                    /* the sampler's scenarios (tests/cost_sampler.h) */
#endif

static int scenario(const char *s)
{
    uint32_t mi;
    if (!strcmp(s, "idle")) {
        host_init();
        return 1;
    }
    if (!strcmp(s, "heavy")) {
        heavy_kit(0);
        return 1;
    }
    if (!strcmp(s, "heavy_smpl")) {
        heavy_kit(1);
        return 1;
    }
    for (mi = 0; mi < NMODELS; mi++) {
        char n[32];
        snprintf(n, sizeof n, "x_%s", N_MODEL[mi]);
        if (!strcmp(s, n)) {
            extreme_kit(mi, 0, 0);
            return 1;
        }
        snprintf(n, sizeof n, "xl_%s", N_MODEL[mi]);
        if (!strcmp(s, n)) {
            extreme_kit(mi, 1, 0);
            return 1;
        }
        snprintf(n, sizeof n, "xlf_%s", N_MODEL[mi]);
        if (!strcmp(s, n)) {
            extreme_kit(mi, 1, 1);
            return 1;
        }
    }
#ifdef COST_EXTRA
    return extra_scenario(s);
#else
    return 0;
#endif
}

int main(int argc, char **argv)
{
    uint32_t n = SECS(2), mi;
    if (argc < 2)
        return 2;
    if (!strcmp(argv[1], "--list")) {
        printf("idle\nheavy\nheavy_smpl\n");
        for (mi = 0; mi < NMODELS; mi++)
            printf("x_%s\nxl_%s\n", N_MODEL[mi], N_MODEL[mi]);
        return 0;
    }
    if (!scenario(argv[1])) {
        fprintf(stderr, "cost_grind: no scenario %s\n", argv[1]);
        return 2;
    }
    transport_req = 1;
    render_mix(0, 0, SECS(0.5));
    CALLGRIND_TOGGLE_COLLECT;
    render_mix(wl, wr, n);
    CALLGRIND_TOGGLE_COLLECT;
    printf("%s %u\n", argv[1], n);
    return 0;
}
