/*
 * link_proto.h - liaison radio directe vélo -> veste (ESB), partie sans
 * matériel : format des paquets, détection d'événements côté vélo, recalage
 * des horloges côté veste. Compilé aussi sur Mac (tools/host_tests).
 *
 * Toutes les heures sont en battements de l'horloge de chaque boîtier
 * (RTC2, 32768 par seconde), sur 32 bits ; les différences se calculent en
 * entiers signés, ce qui supporte le retour à zéro (toutes les 36 h).
 */

#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#include <stdbool.h>
#include <stdint.h>

#define LINK_TICKS_PER_S        32768u

/* Paquet "données", envoyé par le vélo 100 fois par seconde. */
#define LINK_PKT_DATA           0x01u
#define LINK_PKT_DATA_LEN       30u
#define LINK_PKT_T_TX_OFFSET    4u      /* position de t_tx, réécrite à l'émission */

/* Événements vus par le vélo (bits de evt_type). */
#define LINK_EVT_TEST           0x01u   /* demandé à la main (ESB,TEST) */
#define LINK_EVT_CHOC           0x02u   /* pic d'accélération totale */
#define LINK_EVT_FREIN          0x04u   /* accélération hors gravité forte et tenue */
#define LINK_EVT_OTB            0x08u   /* règle de la potence V.01 : déclenchement */

/* Délai entre l'heure écrite par le vélo et la réception par la veste :
 * montée de la radio (130 us) et durée du paquet de 30 octets à 2 Mbit/s
 * (environ 160 us). Estimé, pas mesuré. */
#define LINK_AIR_DELAY_TICKS    10

typedef struct
{
    uint8_t seq;            /* +1 à chaque paquet : un saut = paquets perdus */
    uint16_t slave_id;      /* identifiant du vélo (fin de son adresse) */
    uint32_t t_tx;          /* heure du vélo au moment de l'émission */
    uint32_t t_sample;      /* heure du vélo au moment de la mesure */
    uint8_t evt_seq;        /* +1 à chaque nouvel événement */
    uint8_t evt_type;       /* LINK_EVT_* du dernier événement */
    uint32_t evt_t;         /* heure du vélo du dernier événement */
    int16_t acc_mg[3];      /* accélération, mg, repère du capteur */
    int16_t gyro_raw[3];    /* rotation brute (x 500/32768 pour des deg/s) */
} link_data_t;

void link_pack(const link_data_t *d, uint8_t out[LINK_PKT_DATA_LEN]);
bool link_unpack(const uint8_t *buf, uint8_t len, link_data_t *d);
void link_set_t_tx(uint8_t *buf, uint32_t t_tx);

/* ---- Détection côté vélo ------------------------------------------------ */

typedef struct
{
    uint16_t choc_mg;       /* accélération totale au-delà : CHOC */
    uint16_t frein_mg;      /* accélération hors gravité au-delà ... */
    uint16_t frein_ms;      /* ... pendant au moins ce temps : FREIN */
    uint16_t rearm_ms;      /* même événement ignoré pendant ce temps */
} link_detect_cfg_t;

#define LINK_DETECT_CFG_DEFAULT { 4000u, 500u, 150u, 500u }

typedef struct
{
    bool started;
    float g[3];             /* gravité estimée (mg), filtre de 1 s */
    uint32_t last_t;        /* heure de la mesure précédente */
    uint32_t frein_since;   /* heure du début du dépassement, 0 = aucun */
    bool frein_active;
    bool frein_done;        /* déjà signalé pour ce dépassement */
    uint32_t last_evt_t[3]; /* par type : TEST, CHOC, FREIN */
    bool fired_once[3];
} link_detect_t;

void link_detect_reset(link_detect_t *s);
/* Une mesure prise à l'heure t. Retourne les événements nouveaux (bits). */
uint8_t link_detect_step(link_detect_t *s, const link_detect_cfg_t *cfg,
                         uint32_t t, const int16_t acc_mg[3]);
/* Vrai si l'événement de ce type peut être émis à l'heure t (réarmement). */
bool link_detect_can_fire(link_detect_t *s, const link_detect_cfg_t *cfg,
                          uint8_t evt_bit, uint32_t t);

/* ---- Recalage des horloges côté veste ----------------------------------- */

/* L'écart heure veste - heure vélo se lit sur chaque paquet. Les retards
 * (réémissions, attente) ne font que l'augmenter : on garde le plus petit
 * écart sur une fenêtre de LINK_SYNC_WINDOW paquets. Les horloges des deux
 * boîtiers dérivent l'une par rapport à l'autre (oscillateur RC, jusqu'à
 * quelques centaines de millionièmes) : l'écart est donc recalculé à chaque
 * fenêtre, et la dérive en est déduite. */
#define LINK_SYNC_WINDOW        32u
#define LINK_SYNC_HIST_LEN      8u
#define LINK_SYNC_HIST_EVERY    4u

typedef struct
{
    bool valid;
    int32_t offset;         /* heure veste - heure vélo, en battements */
    uint32_t at_master;     /* heure veste du dernier calcul */
    int32_t drift_ppm;      /* dérive mesurée entre deux calculs */
    bool drift_valid;
    int32_t win_min;
    uint32_t win_count;
    uint32_t win_last_rx;
    /* Écarts passés, un toutes les LINK_SYNC_HIST_EVERY fenêtres : la dérive
     * se mesure sur environ 10 s, pas d'une fenêtre à l'autre. */
    int32_t hist_offset[LINK_SYNC_HIST_LEN];
    uint32_t hist_at[LINK_SYNC_HIST_LEN];
    uint32_t hist_count;
    uint32_t hist_next;
    uint32_t windows;
} link_sync_t;

void link_sync_reset(link_sync_t *s);
/* Retourne vrai quand un nouvel écart vient d'être calculé. */
bool link_sync_add(link_sync_t *s, uint32_t t_rx_master, uint32_t t_tx_slave);
/* Heure veste correspondant à une heure vélo (écart courant). */
uint32_t link_sync_to_master(const link_sync_t *s, uint32_t t_slave);

/* Battements -> microsecondes (signé). */
int32_t link_ticks_to_us(int32_t ticks);

#endif /* LINK_PROTO_H */
