/*
 * Test sur Mac de src/v3/link_proto.c : paquets, détection côté vélo,
 * recalage des horloges côté veste.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "link_proto.h"

static int failures = 0;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            failures++;                                   \
            printf("ÉCHEC ligne %d : ", __LINE__);       \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

static uint32_t ms(uint32_t v) { return (v * LINK_TICKS_PER_S) / 1000u; }

static void test_packet(void)
{
    link_data_t in = { 0 };
    link_data_t out;
    uint8_t buf[LINK_PKT_DATA_LEN];

    in.seq = 200; in.slave_id = 0xBEEF; in.t_tx = 0xFFFFFFF0u; in.t_sample = 123456789u;
    in.evt_seq = 7; in.evt_type = LINK_EVT_CHOC | LINK_EVT_FREIN; in.evt_t = 42u;
    in.acc_mg[0] = -8000; in.acc_mg[1] = 1; in.acc_mg[2] = 7999;
    in.gyro_raw[0] = -32768; in.gyro_raw[1] = 32767; in.gyro_raw[2] = -1;
    link_pack(&in, buf);
    link_set_t_tx(buf, 0x01020304u);
    CHECK(link_unpack(buf, sizeof(buf), &out), "unpack");
    in.t_tx = 0x01020304u;
    CHECK(memcmp(&in, &out, sizeof(in)) == 0 ||
          (in.seq == out.seq && in.slave_id == out.slave_id && in.t_tx == out.t_tx &&
           in.t_sample == out.t_sample && in.evt_seq == out.evt_seq && in.evt_type == out.evt_type &&
           in.evt_t == out.evt_t && memcmp(in.acc_mg, out.acc_mg, 6) == 0 &&
           memcmp(in.gyro_raw, out.gyro_raw, 6) == 0), "aller-retour du paquet");
    CHECK(!link_unpack(buf, LINK_PKT_DATA_LEN - 1u, &out), "paquet court refusé");
    buf[0] = 0x7F;
    CHECK(!link_unpack(buf, sizeof(buf), &out), "type inconnu refusé");
}

/* Fait tourner le détecteur à 100 Hz sur une durée, avec une accélération
 * donnée par une fonction du temps. Retourne les événements cumulés et leur
 * nombre. */
typedef void (*accel_fn)(uint32_t t_ms, int16_t a[3]);

static uint32_t run(link_detect_t *s, const link_detect_cfg_t *cfg, uint32_t t0_ms, uint32_t dur_ms,
                    accel_fn fn, uint8_t *all, uint32_t *first_ms)
{
    uint32_t count = 0;

    for (uint32_t t = t0_ms; t < t0_ms + dur_ms; t += 10u)
    {
        int16_t a[3];
        uint8_t ev;

        fn(t, a);
        ev = link_detect_step(s, cfg, ms(t), a);
        if (ev != 0u)
        {
            if ((count == 0u) && (first_ms != NULL)) { *first_ms = t; }
            *all |= ev;
            count++;
        }
    }
    return count;
}

/* Boîtier incliné, immobile : 1 g réparti sur x et z. */
static void still(uint32_t t, int16_t a[3]) { (void)t; a[0] = 600; a[1] = 0; a[2] = 800; }
/* Un choc de 5 g pendant un seul échantillon à 1000 ms, puis à 1200 et 1800. */
static void shocks(uint32_t t, int16_t a[3])
{
    still(t, a);
    if ((t == 1000u) || (t == 1200u) || (t == 1800u)) { a[0] = 3000; a[2] = 4000; }
}
/* Freinage : 0,8 g vers -y pendant 300 ms à partir de 1000 ms. */
static void brake_long(uint32_t t, int16_t a[3])
{
    still(t, a);
    if ((t >= 1000u) && (t < 1300u)) { a[1] = -800; }
}
/* Secousse brève : 0,8 g pendant 100 ms seulement. */
static void brake_short(uint32_t t, int16_t a[3])
{
    still(t, a);
    if ((t >= 1000u) && (t < 1100u)) { a[1] = -800; }
}

static void test_detect(void)
{
    link_detect_cfg_t cfg = LINK_DETECT_CFG_DEFAULT;
    link_detect_t s;
    uint8_t all;
    uint32_t n;
    uint32_t first = 0;

    link_detect_reset(&s); all = 0;
    n = run(&s, &cfg, 0, 5000, still, &all, NULL);
    CHECK(n == 0, "immobile : %u événements", n);

    link_detect_reset(&s); all = 0;
    n = run(&s, &cfg, 0, 3000, shocks, &all, &first);
    /* 1000 : choc ; 1200 : ignoré (réarmement 500 ms) ; 1800 : choc. */
    CHECK(n == 2 && (all & LINK_EVT_CHOC) && first == 1000, "chocs : %u événements, premier à %u, bits %02X", n, first, all);

    link_detect_reset(&s); all = 0;
    n = run(&s, &cfg, 0, 3000, brake_long, &all, &first);
    CHECK(n == 1 && all == LINK_EVT_FREIN && first >= 1150 && first <= 1170,
          "freinage tenu : %u événements, à %u ms, bits %02X", n, first, all);

    link_detect_reset(&s); all = 0;
    n = run(&s, &cfg, 0, 3000, brake_short, &all, NULL);
    CHECK(n == 0, "secousse brève : %u événements", n);

    /* Retour à zéro de l'horloge pendant un choc. */
    link_detect_reset(&s); all = 0;
    {
        int16_t a[3];
        uint32_t t = 0xFFFFFFFFu - ms(500);
        for (uint32_t i = 0; i < 200; i++, t += ms(10))
        {
            still(0, a);
            if (i == 100) { a[0] = 3000; a[2] = 4000; }
            all |= link_detect_step(&s, &cfg, t, a);
        }
        CHECK(all == LINK_EVT_CHOC, "choc au retour à zéro : bits %02X", all);
    }
}

/* Vélo et veste : horloges décalées et qui dérivent. Les paquets partent
 * toutes les 10 ms et arrivent avec un retard positif aléatoire. */
static void test_sync(int32_t drift_ppm, uint32_t start_master)
{
    link_sync_t s;
    const int64_t offset0 = -123456789;      /* veste - vélo au départ */
    uint32_t windows = 0;
    int32_t worst = 0;
    srand(1);
    link_sync_reset(&s);

    for (uint32_t k = 0; k < 3000; k++)          /* 30 s */
    {
        double t_m = (double)start_master + (double)k * 327.68;     /* heure veste à l'émission */
        double t_s = t_m - (double)offset0 - (t_m - start_master) * drift_ppm / 1e6;
        uint32_t delay = LINK_AIR_DELAY_TICKS + (uint32_t)((rand() % 4 == 0) ? (rand() % 200) : (rand() % 2));
        uint32_t t_rx = (uint32_t)(int64_t)t_m + delay;
        uint32_t t_tx = (uint32_t)(int64_t)t_s;

        if (link_sync_add(&s, t_rx, t_tx))
        {
            windows++;
            if (windows > 3)
            {
                /* Heure veste d'un instant vélo situé 5 ms avant. */
                uint32_t probe_s = t_tx - 164u;
                double true_m = (double)(int64_t)t_m - 164.0 * (1.0 + drift_ppm / 1e6);
                int32_t err = (int32_t)(link_sync_to_master(&s, probe_s) - (uint32_t)(int64_t)true_m);
                if (abs(err) > abs(worst)) { worst = err; }
            }
        }
    }
    CHECK(s.valid && s.drift_valid, "recalage calculé");
    CHECK(abs(worst) <= 3, "dérive %d ppm : erreur max %d battements (%d us)",
          drift_ppm, worst, link_ticks_to_us(worst));
    CHECK(abs(s.drift_ppm - drift_ppm) <= 40, "dérive estimée %d ppm au lieu de %d", s.drift_ppm, drift_ppm);
    printf("  dérive %+4d ppm : erreur max %d battements (%d us), dérive lue %d ppm\n",
           drift_ppm, worst, link_ticks_to_us(worst), s.drift_ppm);
}

int main(void)
{
    test_packet();
    test_detect();
    test_sync(0, 1000u);
    test_sync(300, 1000u);
    test_sync(-500, 0xFFFF0000u);   /* retour à zéro de l'horloge veste */
    if (failures != 0)
    {
        printf("link_proto : %d échec(s)\n", failures);
        return 1;
    }
    printf("OK link_proto (paquets, détection, recalage des horloges)\n");
    return 0;
}
