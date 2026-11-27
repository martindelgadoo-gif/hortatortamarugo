/* SPDX-License-Identifier: GPL-3.0-only
 * Sampler fork: 2026 (Tamarugo)
 * tests/cost_grind.c's channel-strip scenarios (COST_EXTRA): the heavy SAMPLE kit, or the extreme one (8 x SAMPL,
 * every FX), with PUNCH on np tracks (2: its cap; 8: past it, set directly, to measure), EQ on every track (all four
 * stages) and the master bus (EQ, glue, clipper). Names: heavy_smpl / x_SAMPL + "_p2", "_p8", "_eq", "_mb" in any
 * combination, e.g. heavy_smpl_p2_eq_mb. */
static void strip_on(uint32_t np, int eq, int mbus)
{
    uint32_t i;
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        if (i < np) {
            t->p[P_PON] = 1;
            t->p[P_PATK] = 40;
            t->p[P_PSUS] = -24;
            t->p[P_PCOMP] = 70;
            t->p[P_PMIX] = 127;
        }
        if (eq) {
            t->p[P_EHPF] = 30;
            t->p[P_ELOW] = 20;
            t->p[P_EHIGH] = 20;
            t->p[P_ELPF] = 110;
        }
    }
    if (mbus) {
        song.g[G_MLOW] = 16;
        song.g[G_MMID] = -10;
        song.g[G_MHIGH] = 16;
        song.g[G_BTHR] = 70;
        song.g[G_BRAT] = 60;
        song.g[G_BMKUP] = 30;
        song.g[G_BDRV] = 40;
    }
}

/* a sample beat as the sampler is meant for: 8 x SAMPLE on the demo pattern, no layers, no SLICER, no RESON; DIST on
 * 2 tracks, the reverb send on 3, the delay on 2 */
static void beat_kit(void)
{
    uint32_t i, k;
    host_init();
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        drum_set_model(t, DM_SMPL);
        t->p[P_E5] = (int16_t)(36 + (int32_t)i);
        for (k = 0; k < 16; k++)
            t->step[k].on = PAT[i][k] == 'x';
        t->p[P_DIST] = (int16_t)(i < 2u ? 40 : 0);
        t->p[P_REV] = (int16_t)(i >= 1u && i <= 3u ? 40 : 0);
        t->p[P_DLY] = (int16_t)(i == 3u || i == 6u ? 40 : 0);
    }
}

static int extra_scenario(const char *s)
{
    uint32_t np = strstr(s, "_p8") ? 8u : strstr(s, "_p2") ? 2u : 0u;
    if (!strcmp(s, "beat") || !strncmp(s, "beat_", 5))
        beat_kit();
    else if (!strncmp(s, "heavy_smpl_", 11))
        heavy_kit(1);
    else if (!strncmp(s, "x_SAMPL_", 8))
        extreme_kit(DM_SMPL, 0, 0);
    else if (!strncmp(s, "xl_SAMPL_", 9))
        extreme_kit(DM_SMPL, 1, 0);
    else
        return 0;
    strip_on(np, strstr(s, "_eq") != 0, strstr(s, "_mb") != 0);
    return 1;
}
