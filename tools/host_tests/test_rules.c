/* Tests des règles de déclenchement V.01 (src/v3/rules.c), sur des
 * mouvements simulés. Pas de matériel. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "rules.h"

#define DT_BACK (164.0f / 32768.0f)   /* dos : 200 mesures/s */
#define DT_STEM (328.0f / 32768.0f)   /* potence : 100 mesures/s */

static int16_t dps(float v) { return (int16_t)lrintf(v / RULES_GYRO_DPS_PER_LSB); }
static int16_t mg(float g) { return (int16_t)lrintf(g * 1000.0f); }

/* Fait tourner le dos pendant dur s avec une mesure constante ; renvoie les
 * règles déclenchées et l'heure de la première. */
static uint8_t back_run(rules_back_t *s, float dur, float ax, float ay, float az,
                        float gx, float gy, float gz, float *t_first)
{
    const int16_t a[3] = { mg(ax), mg(ay), mg(az) };
    const int16_t g[3] = { dps(gx), dps(gy), dps(gz) };
    uint8_t all = 0u;

    for (int i = 0; i < (int)lrintf(dur / s->dt); i++)
    {
        uint8_t f = rules_back_step(s, a, g);

        if (f && !all && t_first) { *t_first = s->t; }
        all |= f;
    }
    return all;
}

static uint8_t stem_run(rules_stem_t *s, float dur, float gy, float *t_first)
{
    const int16_t a[3] = { 0, 0, 1000 };
    const int16_t g[3] = { 0, dps(gy), 0 };
    uint8_t all = 0u;

    for (int i = 0; i < (int)lrintf(dur / s->dt); i++)
    {
        uint8_t f = rules_stem_step(s, a, g);

        if (f && !all && t_first) { *t_first = s->t; }
        all |= f;
    }
    return all;
}

int main(void)
{
    rules_back_t b;
    rules_stem_t st;
    float t0 = 0, t1 = -1;

    /* Debout, immobile : avant = -Z, rien. */
    rules_back_reset(&b, DT_BACK);
    assert(back_run(&b, 5, 1, 0, 0, 0, 0, 0, NULL) == 0);
    assert(fabsf(b.fwd[2] + 1.0f) < 1e-3f);
    assert(fabsf(b.up[0] - 1.0f) < 1e-3f);

    /* La verticale suit une rotation : bascule de 45° vers l'avant (Y+),
     * capteur immobile ensuite penché, la gravité confirme. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 1, 1, 0, 0, 0, 0, 0, NULL);
    back_run(&b, 0.5f, 1, 0, 0, 0, 90, 0, NULL);  /* acc mal mise à jour exprès */
    /* up tourné de 45° autour de Y : de X vers -Z... vu du boîtier, la
     * verticale part vers +Z (le haut du dos penche vers l'avant). */
    assert(b.up[2] > 0.5f && b.up[0] > 0.5f);

    /* 1. OTB : freinage puis bascule vers l'avant. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    assert(back_run(&b, 0.3f, 0.45f, 0, 1.0f, 0, 0, 0, NULL) == 0);   /* long = -1 g */
    assert(b.lng < -0.9f);
    {
        uint8_t f = back_run(&b, 0.5f, 1, 0, 0, 0, 150, 0, &t1);

        assert(f & RULE_BACK_OTB);
    }
    /* Bascule identique sans freinage : rien. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    assert((back_run(&b, 0.5f, 1, 0, 0, 0, 150, 0, NULL) & RULE_BACK_OTB) == 0);
    /* Freinage trop ancien (plus de 600 ms avant la bascule) : rien. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    back_run(&b, 0.3f, 0.45f, 0, 1.0f, 0, 0, 0, NULL);
    back_run(&b, 0.8f, 1, 0, 0, 0, 0, 0, NULL);
    assert((back_run(&b, 0.5f, 1, 0, 0, 0, 150, 0, NULL) & RULE_BACK_OTB) == 0);
    /* Bascule lente (60 °/s) après freinage : rien. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    back_run(&b, 0.3f, 0.45f, 0, 1.0f, 0, 0, 0, NULL);
    assert((back_run(&b, 0.5f, 1, 0, 0, 0, 60, 0, NULL) & RULE_BACK_OTB) == 0);

    /* 2. Low side, appui réduit : 0,6 g et roulis à droite (gyro Z < 0 :
     * roulis = gyro . avant = -gz). */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    t0 = b.t;
    {
        uint8_t f = back_run(&b, 0.6f, 0.6f, 0, 0, 0, 0, -60, &t1);

        assert(f & RULE_BACK_LOW_REDUCED);
        assert(!(f & RULE_BACK_LOW_VERY));
        assert(t1 - t0 > 0.21f && t1 - t0 < 0.30f);   /* filtre + 210 ms */
    }
    /* Même chute vers la gauche : aussi. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    assert(back_run(&b, 0.6f, 0.6f, 0, 0, 0, 0, 60, NULL) & RULE_BACK_LOW_REDUCED);
    /* Appui réduit sans roulis : rien. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    assert(back_run(&b, 1.0f, 0.6f, 0, 0, 0, 0, 0, NULL) == 0);
    /* Appui réduit trop court (150 ms) : rien. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    assert(back_run(&b, 0.15f, 0.6f, 0, 0, 0, 0, -60, NULL) == 0);
    assert(back_run(&b, 0.5f, 1, 0, 0, 0, 0, 0, NULL) == 0);

    /* 3. Low side, appui très faible : 0,2 g, roulis, tenu 80 ms. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    t0 = b.t;
    {
        uint8_t f = back_run(&b, 0.3f, 0.2f, 0, 0, 0, 0, -80, &t1);

        assert(f & RULE_BACK_LOW_VERY);
        assert(t1 - t0 < 0.21f);    /* avant la règle 2 */
    }

    /* Silence de 2 s après un déclenchement. */
    rules_back_reset(&b, DT_BACK);
    back_run(&b, 2, 1, 0, 0, 0, 0, 0, NULL);
    {
        int n = 0;
        const int16_t a[3] = { mg(0.2f), 0, 0 }, g[3] = { 0, 0, dps(-80) };

        for (int i = 0; i < (int)(3.0f / DT_BACK); i++)
        {
            if (rules_back_step(&b, a, g) & RULE_BACK_LOW_VERY) { n++; }
        }
        assert(n == 2);   /* à ~0,1 s puis ~2,1 s */
    }

    /* Vibrations de route (bruit fort, sans chute) : rien sur 60 s. */
    rules_back_reset(&b, DT_BACK);
    srand(1);
    for (int i = 0; i < (int)(60.0f / DT_BACK); i++)
    {
        float r[6];
        int16_t a[3], g[3];

        for (int k = 0; k < 6; k++) { r[k] = ((float)rand() / (float)RAND_MAX) * 2.0f - 1.0f; }
        a[0] = mg(1.0f + 0.4f * r[0]); a[1] = mg(0.3f * r[1]); a[2] = mg(0.3f * r[2]);
        g[0] = dps(40 * r[3]); g[1] = dps(40 * r[4]); g[2] = dps(40 * r[5]);
        assert(rules_back_step(&b, a, g) == 0);
    }

    /* Potence : nez qui plonge à 150 °/s, tenu : déclenche vers 20° cumulés. */
    rules_stem_reset(&st, DT_STEM);
    stem_run(&st, 2, 0, NULL);
    t0 = st.t;
    assert(stem_run(&st, 0.5f, 150, &t1) & RULE_STEM_OTB);
    assert(t1 - t0 > 0.12f && t1 - t0 < 0.25f);
    /* Coup bref (100 ms à 150 °/s, ~15°) : rien. */
    rules_stem_reset(&st, DT_STEM);
    stem_run(&st, 2, 0, NULL);
    assert(stem_run(&st, 0.1f, 150, NULL) == 0);
    assert(stem_run(&st, 1, 0, NULL) == 0);
    /* Cabré (gyro Y négatif) : rien. */
    rules_stem_reset(&st, DT_STEM);
    assert(stem_run(&st, 1, -200, NULL) == 0);
    /* Rotation lente (80 °/s) longue : rien. */
    rules_stem_reset(&st, DT_STEM);
    assert(stem_run(&st, 1, 80, NULL) == 0);

    printf("OK rules V01 (dos : OTB, low side x2 ; potence : OTB)\n");
    return 0;
}
