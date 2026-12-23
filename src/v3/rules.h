/* Règles de déclenchement, version V.01 (2026-12-23).
 *
 * Logique pure, sans matériel : compilée aussi sur le Mac pour les tests
 * (tools/host_tests/test_rules.c). Le texte des règles est dans
 * docs/regles-declenchement-v01.md et dans l'onglet « Protocole » de l'app.
 *
 * Boîtier dos (veste, maître) : axes X haut, Y gauche, Z sort du dos.
 * Boîtier potence (vélo, slave) : axes X avant, Y gauche, Z haut.
 *
 * « Tenu T ms » : la condition est vraie à chaque mesure depuis au moins
 * T ms (heure de la mesure courante moins celle de la première mesure où
 * elle est devenue vraie). Après un déclenchement, la même règle se tait
 * RULES_REFRACTORY_S secondes.
 */
#ifndef V3_RULES_H
#define V3_RULES_H

#include <stdbool.h>
#include <stdint.h>

#define RULES_VERSION           "V01"
#define RULES_LP_HZ             15.0f
#define RULES_LEAK_TAU_S        1.0f
#define RULES_REFRACTORY_S      2.0f
#define RULES_GYRO_DPS_PER_LSB  (500.0f / 32768.0f)

/* Règles du dos (bits du résultat de rules_back_step) */
#define RULE_BACK_OTB           0x01u   /* règle 1 : par-dessus le guidon */
#define RULE_BACK_LOW_REDUCED   0x02u   /* règle 2 : low side, appui réduit */
#define RULE_BACK_LOW_VERY      0x04u   /* règle 3 : low side, appui très faible */

/* Règle de la potence */
#define RULE_STEM_OTB           0x01u

typedef struct
{
    float since;                /* début de la condition tenue, < 0 : fausse */
    float last_fire;            /* dernier déclenchement */
} rules_hold_t;

typedef struct
{
    float dt;                   /* période des mesures, s */
    float alpha;                /* gain du passe-bas */
    bool init;
    float t;                    /* heure depuis le départ, s */

    float gyro[3];              /* filtré, °/s */
    float acc[3];               /* filtré, g */
    float norm;                 /* norme filtrée, g */
    float up[3];                /* verticale estimée, repère du boîtier */
    float fwd[3];               /* avant estimé */

    float roll;                 /* °/s, + vers la droite */
    float pitch;                /* °/s, + vers l'avant */
    float lng;                  /* g, freinage négatif */
    float roll_cum;             /* °, avec fuite */
    float pitch_cum;            /* °, avec fuite */

    float last_brake;           /* dernière mesure avec lng < -0,9 g */
    rules_hold_t otb, low_reduced, low_very;
} rules_back_t;

typedef struct
{
    float dt;
    float alpha;
    bool init;
    float t;
    float gy;                   /* gyro Y filtré, °/s (+ : nez qui plonge) */
    float gy_cum;               /* °, avec fuite */
    rules_hold_t otb;
} rules_stem_t;

void rules_back_reset(rules_back_t *s, float dt);
uint8_t rules_back_step(rules_back_t *s, const int16_t acc_mg[3], const int16_t gyro_raw[3]);

void rules_stem_reset(rules_stem_t *s, float dt);
uint8_t rules_stem_step(rules_stem_t *s, const int16_t acc_mg[3], const int16_t gyro_raw[3]);

#endif
