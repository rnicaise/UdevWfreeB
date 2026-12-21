/*
 * link_esb.c - voir link_esb.h.
 *
 * Déroulé d'un créneau radio (rappel slot_signal_cb, priorité 0) :
 *   START  : TIMER0 part de 0 à 1 MHz. On arme la fin du créneau (CC0) et un
 *            réveil toutes les millisecondes (CC1), puis on configure l'ESB :
 *            la veste se met en écoute, le vélo émet le paquet en attente.
 *   RADIO  : interruption radio transmise par le SoftDevice -> pilote ESB.
 *   TIMER0 : CC1 relance l'émission si un paquet attend ; CC0 coupe l'ESB
 *            et demande le créneau suivant.
 * Si le Bluetooth a besoin de la radio, le SoftDevice refuse ou annule la
 * demande (NRF_EVT_RADIO_BLOCKED / CANCELED) : on la renouvelle.
 */

#include "link_esb.h"

#include <string.h>

#include "nrf.h"
#include "nrf_sdh_soc.h"
#include "nrf_soc.h"
#include "esb/nrf_esb.h"

#define SLOT_LENGTH_US          8000u   /* tient entre deux échanges Bluetooth */
#define SLOT_END_MARGIN_US      700u    /* radio coupée avant la fin du créneau */
#define SLOT_POLL_US            1000u   /* vélo : un paquet attend au plus 1 ms */
#define SLOT_REQUEST_TIMEOUT_US 200000u

#define LINK_RF_CHANNEL         76u     /* 2476 MHz : au-dessus du Wi-Fi, sous la voie 39 du Bluetooth */
#define LINK_RETRANSMIT_DELAY   500u
#define LINK_RETRANSMIT_COUNT   6u

#define TX_QUEUE_LEN            8u
#define RX_QUEUE_LEN            16u
#define LINK_SOC_OBSERVER_PRIO  1

typedef struct
{
    uint8_t len;
    uint8_t data[LINK_ESB_MAX_LEN];
    uint32_t t_rx;
} link_slot_t;

static bool m_receiver;
static volatile bool m_running;
static volatile bool m_stopping;
static volatile bool m_in_slot;
static bool m_tx_inflight;

/* File vélo : écrite par la boucle principale (head), vidée par le rappel
 * (tail), retirée seulement après accusé ou abandon. */
static link_slot_t m_txq[TX_QUEUE_LEN];
static volatile uint8_t m_txq_head;
static volatile uint8_t m_txq_tail;

/* File veste : écrite par le rappel, lue par la boucle principale. */
static link_slot_t m_rxq[RX_QUEUE_LEN];
static volatile uint8_t m_rxq_head;
static volatile uint8_t m_rxq_tail;

static volatile link_esb_stats_t m_stats;
static uint32_t m_radio_irq_time;
static uint32_t m_poll_count;

static nrf_radio_request_t m_request =
{
    .request_type = NRF_RADIO_REQ_TYPE_EARLIEST,
    .params.earliest =
    {
        .hfclk = NRF_RADIO_HFCLK_CFG_XTAL_GUARANTEED,
        .priority = NRF_RADIO_PRIORITY_NORMAL,
        .length_us = SLOT_LENGTH_US,
        .timeout_us = SLOT_REQUEST_TIMEOUT_US
    }
};

static nrf_radio_signal_callback_return_param_t m_signal_return;

/* ------------------------------------------------------------------ ESB */

static void tx_kick(void)
{
    nrf_esb_payload_t payload;
    link_slot_t *slot;

    if (m_receiver || m_tx_inflight || (m_txq_tail == m_txq_head))
    {
        return;
    }

    slot = &m_txq[m_txq_tail % TX_QUEUE_LEN];
    memset(&payload, 0, sizeof(payload));
    payload.pipe = 0u;
    payload.noack = false;
    payload.length = slot->len;
    memcpy(payload.data, slot->data, slot->len);
    /* Heure d'émission, pour le recalage des horloges côté veste. */
    {
        uint32_t t = v3_time_now();

        payload.data[4] = (uint8_t)(t & 0xFFu);
        payload.data[5] = (uint8_t)((t >> 8) & 0xFFu);
        payload.data[6] = (uint8_t)((t >> 16) & 0xFFu);
        payload.data[7] = (uint8_t)(t >> 24);
    }

    if (nrf_esb_write_payload(&payload) == NRF_SUCCESS)
    {
        m_stats.writes++;
        m_tx_inflight = true;
    }
    else
    {
        m_stats.errors++;
    }
}

static void tx_pop(void)
{
    m_txq_tail = (uint8_t)(m_txq_tail + 1u);
    m_tx_inflight = false;
}

static void esb_event_handler(nrf_esb_evt_t const *evt)
{
    nrf_esb_payload_t payload;

    switch (evt->evt_id)
    {
        case NRF_ESB_EVENT_TX_SUCCESS:
            if (m_tx_inflight)
            {
                m_stats.tx_ok++;
                tx_pop();
            }
            break;

        case NRF_ESB_EVENT_TX_FAILED:
            /* Pas d'accusé : la veste est souvent entre deux créneaux
             * d'écoute (Bluetooth). Le paquet est relancé tout de suite, pour
             * passer dès qu'elle écoute à nouveau, au lieu d'attendre la
             * mesure suivante 10 ms plus tard. Il n'est abandonné que si un
             * paquet plus récent attend : celui-ci porte de toute façon le
             * dernier événement. */
            (void)nrf_esb_flush_tx();
            if (m_tx_inflight)
            {
                if ((uint8_t)(m_txq_head - m_txq_tail) > 1u)
                {
                    m_stats.tx_fail++;
                    tx_pop();
                }
                else
                {
                    m_stats.tx_retry++;
                    m_tx_inflight = false;
                }
            }
            break;

        case NRF_ESB_EVENT_RX_RECEIVED:
            while (nrf_esb_read_rx_payload(&payload) == NRF_SUCCESS)
            {
                uint8_t next = (uint8_t)(m_rxq_head + 1u);
                link_slot_t *slot;

                if ((uint8_t)(next - m_rxq_tail) > RX_QUEUE_LEN)
                {
                    m_stats.queue_drop++;
                    continue;
                }
                slot = &m_rxq[m_rxq_head % RX_QUEUE_LEN];
                slot->len = (payload.length > LINK_ESB_MAX_LEN) ? LINK_ESB_MAX_LEN : payload.length;
                memcpy(slot->data, payload.data, slot->len);
                slot->t_rx = m_radio_irq_time;
                m_rxq_head = next;
                m_stats.rx++;
            }
            break;

        default:
            break;
    }
}

static void esb_drain_events(void)
{
    while (nrf_esb_take_event_pending())
    {
        nrf_esb_event_process();
    }
}

static bool esb_configure(void)
{
    static const uint8_t base_addr[4] = { 0x46u, 0x4Au, 0x56u, 0x33u };  /* "FJV3" */
    static const uint8_t prefixes[1] = { 0xA5u };
    nrf_esb_config_t config = NRF_ESB_DEFAULT_CONFIG;

    config.protocol = NRF_ESB_PROTOCOL_ESB_DPL;
    config.mode = m_receiver ? NRF_ESB_MODE_PRX : NRF_ESB_MODE_PTX;
    config.bitrate = NRF_ESB_BITRATE_2MBPS;
    config.crc = NRF_ESB_CRC_16BIT;
    config.tx_output_power = NRF_ESB_TX_POWER_4DBM;
    config.retransmit_delay = LINK_RETRANSMIT_DELAY;
    config.retransmit_count = LINK_RETRANSMIT_COUNT;
    config.tx_mode = NRF_ESB_TXMODE_AUTO;
    config.selective_auto_ack = false;
    config.event_handler = esb_event_handler;

    if ((nrf_esb_init(&config) != NRF_SUCCESS) ||
        (nrf_esb_set_base_address_0(base_addr) != NRF_SUCCESS) ||
        (nrf_esb_set_prefixes(prefixes, 1u) != NRF_SUCCESS) ||
        (nrf_esb_set_rf_channel(LINK_RF_CHANNEL) != NRF_SUCCESS))
    {
        return false;
    }
    return true;
}

static void slot_begin(void)
{
    m_in_slot = true;
    m_stats.slots++;
    m_tx_inflight = false;

    /* Le SoftDevice rend la radio hors tension : sans cela, toutes les
     * écritures dans ses registres sont ignorées (vu le 2026-12-21). */
    NRF_RADIO->POWER = RADIO_POWER_POWER_Enabled << RADIO_POWER_POWER_Pos;

    /* TIMER0 est remis à zéro et lancé à 1 MHz par le SoftDevice. */
    NRF_TIMER0->EVENTS_COMPARE[0] = 0u;
    NRF_TIMER0->EVENTS_COMPARE[1] = 0u;
    NRF_TIMER0->CC[0] = SLOT_LENGTH_US - SLOT_END_MARGIN_US;
    NRF_TIMER0->CC[1] = SLOT_POLL_US;
    NRF_TIMER0->INTENSET = TIMER_INTENSET_COMPARE0_Msk | TIMER_INTENSET_COMPARE1_Msk;

    /* Pendant le créneau, le SoftDevice transmet au rappel les interruptions
     * TIMER0 et RADIO, mais c'est à l'application de les activer (vu le
     * 2026-12-21 : sans cela, le vélo n'émettait jamais). */
    NVIC_ClearPendingIRQ(TIMER0_IRQn);
    NVIC_EnableIRQ(TIMER0_IRQn);
    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);

    if (!esb_configure())
    {
        m_stats.errors++;
        return;
    }

    if (m_receiver)
    {
        if (nrf_esb_start_rx() != NRF_SUCCESS)
        {
            m_stats.errors++;
        }
    }
    else
    {
        tx_kick();
        m_stats.dbg_after_write = NRF_RADIO->STATE | (NRF_RADIO->INTENSET << 8);
    }
    esb_drain_events();
    m_poll_count = 0u;
}

static void slot_end(void)
{
    m_stats.radio_state = NRF_RADIO->STATE;
    m_stats.radio_inten = NRF_RADIO->INTENSET;
    NRF_TIMER0->INTENCLR = 0xFFFFFFFFu;

    NRF_RADIO->INTENCLR = 0xFFFFFFFFu;
    NRF_RADIO->SHORTS = 0u;
    NRF_RADIO->TASKS_DISABLE = 1u;
    NRF_ESB_SYS_TIMER->TASKS_SHUTDOWN = 1u;
    (void)nrf_esb_disable();
    (void)nrf_esb_take_event_pending();

    /* Un paquet coupé en cours d'envoi reste en file : il repart au
     * créneau suivant, avec une heure d'émission neuve. */
    m_tx_inflight = false;
    m_in_slot = false;
}

static nrf_radio_signal_callback_return_param_t *slot_signal_cb(uint8_t signal_type)
{
    m_signal_return.callback_action = NRF_RADIO_SIGNAL_CALLBACK_ACTION_NONE;

    switch (signal_type)
    {
        case NRF_RADIO_CALLBACK_SIGNAL_TYPE_START:
            slot_begin();
            break;

        case NRF_RADIO_CALLBACK_SIGNAL_TYPE_RADIO:
            m_radio_irq_time = v3_time_now();
            m_stats.sig_radio++;
            nrf_esb_radio_irq_handler();
            esb_drain_events();
            if (!m_receiver)
            {
                tx_kick();
                esb_drain_events();
            }
            break;

        case NRF_RADIO_CALLBACK_SIGNAL_TYPE_TIMER0:
            m_stats.sig_timer++;
            if (NRF_TIMER0->EVENTS_COMPARE[1] != 0u)
            {
                NRF_TIMER0->EVENTS_COMPARE[1] = 0u;
                NRF_TIMER0->CC[1] += SLOT_POLL_US;
                if (m_poll_count++ == 0u)
                {
                    m_stats.dbg_poll1 = NRF_RADIO->STATE | (NRF_RADIO->EVENTS_READY << 8) |
                                        (NRF_RADIO->EVENTS_END << 9) | (NRF_RADIO->EVENTS_DISABLED << 10) |
                                        ((NVIC_GetEnableIRQ(RADIO_IRQn) ? 1u : 0u) << 12) |
                                        ((NVIC_GetPendingIRQ(RADIO_IRQn) ? 1u : 0u) << 13);
                }
                tx_kick();
                esb_drain_events();
            }
            if (NRF_TIMER0->EVENTS_COMPARE[0] != 0u)
            {
                NRF_TIMER0->EVENTS_COMPARE[0] = 0u;
                slot_end();
                if (m_stopping)
                {
                    m_signal_return.callback_action = NRF_RADIO_SIGNAL_CALLBACK_ACTION_END;
                }
                else
                {
                    m_signal_return.callback_action = NRF_RADIO_SIGNAL_CALLBACK_ACTION_REQUEST_AND_END;
                    m_signal_return.params.request.p_next = &m_request;
                }
            }
            break;

        default:
            break;
    }

    return &m_signal_return;
}

/* ------------------------------------------------------- événements SoC */

static void link_soc_evt_handler(uint32_t evt_id, void *p_context)
{
    (void)p_context;

    if (!m_running)
    {
        return;
    }

    switch (evt_id)
    {
        case NRF_EVT_RADIO_BLOCKED:
            m_stats.blocked++;
            if (!m_stopping && (sd_radio_request(&m_request) != NRF_SUCCESS))
            {
                m_stats.errors++;
            }
            break;

        case NRF_EVT_RADIO_CANCELED:
            m_stats.canceled++;
            if (!m_stopping && (sd_radio_request(&m_request) != NRF_SUCCESS))
            {
                m_stats.errors++;
            }
            break;

        case NRF_EVT_RADIO_SIGNAL_CALLBACK_INVALID_RETURN:
            m_stats.errors++;
            break;

        case NRF_EVT_RADIO_SESSION_IDLE:
            if (m_stopping)
            {
                (void)sd_radio_session_close();
            }
            else if (sd_radio_request(&m_request) != NRF_SUCCESS)
            {
                m_stats.errors++;
            }
            break;

        case NRF_EVT_RADIO_SESSION_CLOSED:
            m_running = false;
            m_stopping = false;
            break;

        default:
            break;
    }
}

NRF_SDH_SOC_OBSERVER(m_link_soc_observer, LINK_SOC_OBSERVER_PRIO, link_soc_evt_handler, NULL);

/* ------------------------------------------------------------------ API */

bool link_esb_start(bool receiver)
{
    if (m_running)
    {
        return true;
    }

    m_receiver = receiver;
    m_stopping = false;
    m_tx_inflight = false;
    m_txq_head = m_txq_tail = 0u;
    m_rxq_head = m_rxq_tail = 0u;
    memset((void *)&m_stats, 0, sizeof(m_stats));

    if (sd_radio_session_open(slot_signal_cb) != NRF_SUCCESS)
    {
        return false;
    }
    m_running = true;
    if (sd_radio_request(&m_request) != NRF_SUCCESS)
    {
        m_running = false;
        (void)sd_radio_session_close();
        return false;
    }
    return true;
}

void link_esb_stop(void)
{
    if (!m_running || m_stopping)
    {
        return;
    }
    m_stopping = true;
    /* Le créneau en cours va jusqu'à son terme (END, sans nouvelle demande) ;
     * une demande en attente est abandonnée. m_running repasse à faux sur
     * NRF_EVT_RADIO_SESSION_CLOSED. */
    (void)sd_radio_session_close();
}

bool link_esb_is_running(void)
{
    return m_running;
}

bool link_esb_send(const uint8_t *data, uint8_t len)
{
    uint8_t next = (uint8_t)(m_txq_head + 1u);
    link_slot_t *slot;

    if ((len == 0u) || (len > LINK_ESB_MAX_LEN) || !m_running || m_receiver)
    {
        return false;
    }
    if ((uint8_t)(next - m_txq_tail) > TX_QUEUE_LEN)
    {
        m_stats.queue_drop++;
        return false;
    }
    slot = &m_txq[m_txq_head % TX_QUEUE_LEN];
    slot->len = len;
    memcpy(slot->data, data, len);
    m_txq_head = next;
    return true;
}

bool link_esb_receive(uint8_t *data, uint8_t *len, uint32_t *t_rx)
{
    link_slot_t *slot;

    if (m_rxq_tail == m_rxq_head)
    {
        return false;
    }
    slot = &m_rxq[m_rxq_tail % RX_QUEUE_LEN];
    memcpy(data, slot->data, slot->len);
    *len = slot->len;
    *t_rx = slot->t_rx;
    m_rxq_tail = (uint8_t)(m_rxq_tail + 1u);
    return true;
}

void link_esb_get_stats(link_esb_stats_t *out)
{
    memcpy(out, (const void *)&m_stats, sizeof(*out));
}
