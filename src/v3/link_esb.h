/*
 * link_esb.h - liaison radio directe vélo -> veste en ESB (Nordic), partagée
 * avec le Bluetooth par les créneaux radio (timeslot) du SoftDevice.
 *
 * Le vélo (slave) émet, la veste (maître) écoute et accuse réception. Les
 * deux restent joignables en Bluetooth : la radio sert à l'ESB entre les
 * échanges Bluetooth.
 *
 * Les fonctions de ce module s'appellent depuis la boucle principale. Le
 * travail radio se fait dans le rappel du créneau (priorité 0) ; les deux
 * côtés échangent par des files à un écrivain et un lecteur.
 */

#ifndef LINK_ESB_H
#define LINK_ESB_H

#include <stdbool.h>
#include <stdint.h>

#define LINK_ESB_MAX_LEN 32u

typedef struct
{
    uint32_t slots;         /* créneaux obtenus */
    uint32_t blocked;       /* demandes refusées (Bluetooth prioritaire) */
    uint32_t canceled;
    uint32_t tx_ok;         /* vélo : paquets acquittés par la veste */
    uint32_t tx_fail;       /* vélo : paquets abandonnés sans accusé (un plus récent attendait) */
    uint32_t tx_retry;      /* vélo : relances d'un paquet resté sans accusé */
    uint32_t rx;            /* veste : paquets reçus */
    uint32_t queue_drop;    /* file pleine */
    uint32_t errors;        /* incidents du SoftDevice ou de l'ESB */
    /* Diagnostic */
    uint32_t sig_radio;     /* interruptions radio reçues dans les créneaux */
    uint32_t sig_timer;     /* interruptions TIMER0 reçues */
    uint32_t writes;        /* paquets remis au pilote ESB */
    uint32_t radio_state;   /* NRF_RADIO->STATE à la dernière fin de créneau */
    uint32_t radio_inten;   /* NRF_RADIO->INTENSET à la dernière fin de créneau */
    uint32_t dbg_after_write;  /* STATE | INTENSET<<8 juste après l'écriture */
    uint32_t dbg_poll1;        /* STATE | READY<<8 | END<<9 | DISABLED<<10 | NVIC en<<12 | pend<<13 à 1 ms */
} link_esb_stats_t;

/* Heure du boîtier (RTC2 étendue à 32 bits), fournie par main_v3.c.
 * Appelable depuis toute priorité. */
uint32_t v3_time_now(void);

/* Démarre la liaison : receiver = true pour la veste. Retourne false si le
 * SoftDevice refuse la session radio. */
bool link_esb_start(bool receiver);
void link_esb_stop(void);
bool link_esb_is_running(void);

/* Vélo : met un paquet en file. Les octets 4 à 7 (t_tx) sont réécrits avec
 * l'heure du boîtier juste avant chaque émission. */
bool link_esb_send(const uint8_t *data, uint8_t len);

/* Veste : lit le paquet suivant et l'heure de sa réception. */
bool link_esb_receive(uint8_t *data, uint8_t *len, uint32_t *t_rx);

void link_esb_get_stats(link_esb_stats_t *out);

#endif /* LINK_ESB_H */
