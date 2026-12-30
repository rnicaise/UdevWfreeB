/*
 * main_v3.c - firmware "version 3" (sans UWB), lot 1 : socle.
 *
 * Une seule image pour les deux boîtiers. Elle :
 *   - garde la sortie de tir (P1.9) à l'état bas, sans jamais l'activer ;
 *   - met la puce UWB en sommeil profond ;
 *   - se rend visible en Bluetooth (service NUS) sous "MAITRE xxxx" ou
 *     "SLAVE xxxx", le rôle étant lu dans le nom du bootloader déjà en place ;
 *   - répond à CFG,GET_ROLE / CFG,GET_FW / CFG,GET_NAME / DIAG,STATUS / PING ;
 *   - passe en mode mise à jour sur BOOT,DFU ;
 *   - envoie les mesures du capteur en direct sur IMU,START,<hz> (lot 3) ;
 *   - relie directement le vélo (slave) à la veste (maître) par radio ESB,
 *     en partageant la radio avec le Bluetooth : le vélo envoie ses mesures
 *     et ses événements (choc, freinage, essai) 100 fois par seconde, la
 *     veste recale les deux horloges et bipe à chaque événement reçu. Le tir
 *     reste bloqué ;
 *   - revient seule en mode mise à jour si elle se bloque ou si le Bluetooth
 *     ne démarre pas (chien de garde).
 *
 * Le contrat avec le portail est décrit dans docs/feuille-de-route-sans-uwb.md
 * (§4.1).
 */

#include "ble_nus_bridge.h"

#include <boards.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "deca_device_api.h"
#include "deca_interface.h"
#include "deca_spi.h"
#include "nrf.h"
#include "nrf_delay.h"
#include "nrf_gpio.h"
#include "nrf_sdh.h"
#include "nrf_soc.h"
#include "port.h"
#include "qio.h"

#include "../accel/accel.h"
#include "../board/pyro_buzzer.h"
#include "link_esb.h"
#include "link_proto.h"
#include "rules.h"

/* Sortie de tir du maître. Le portage Qorvo utilise cette même broche comme
 * "réveil" de la puce UWB et lui envoie une impulsion dans dwt_probe() : ce
 * firmware ne passe jamais par ce chemin (voir uwb_no_wakeup). */
#define V3_FIRING_OUTPUT_PIN      NRF_GPIO_PIN_MAP(1, 9)

#define V3_BOOTLOADER_DFU_START   0xB1u
#define V3_BOOTLOADER_FLASH_START 0x00078000u
#define V3_BOOTLOADER_FLASH_END   0x0007E000u
#define V3_BOOTLOADER_SETTINGS    0x0007F000u

#define V3_WATCHDOG_TIMEOUT_S     10u
#define V3_UWB_IDLE_TIMEOUT_MS    50u
#define V3_TICK_PERIOD_RTC_TICKS  3277u       /* 100 ms @ 32768 Hz */
#define V3_RTC_COUNTER_MASK       0x00FFFFFFu
#define V3_BLE_DOWN_LIMIT_TICKS   50u         /* 5 s sans annonce ni connexion */

/* Mesures en direct : une mesure par notification Bluetooth de 20 octets,
 * soit '#', 18 caractères base64 et '\n'. Les 13 octets codés sont le numéro
 * du battement (8 bits) puis ax, ay, az en mg et gx, gy, gz bruts, en int16
 * petit-boutiste. */
#define V3_STREAM_PAYLOAD_LEN     13u
#define V3_STREAM_FRAME_LEN       20u
#define V3_STREAM_FIFO_LEN        32u
/* Même trame, commencée par '%', pour les paquets de la liaison : envoyés
 * (vélo) ou reçus (veste). Le numéro est celui du paquet. */
#define V3_STREAM_PREFIX_IMU      '#'
#define V3_STREAM_PREFIX_LINK     '%'

/* Liaison vélo -> veste. */
#define V3_LINK_PERIOD_TICKS      328u        /* 99,9 mesures par seconde */
#define V3_LINK_DOWN_TICKS        6554u       /* 200 ms sans paquet : liaison perdue */
#define V3_LINK_EVT_MAX_AGE_TICKS 9830u       /* événement vu à la reprise : 300 ms au plus */
#define V3_LINK_IMU_HZ            100u
#define V3_RULES_PERIOD_TICKS     164u        /* dos : 199,8 mesures par seconde */
#define V3_RULES_IMU_HZ           200u

typedef enum
{
    V3_ROLE_UNKNOWN = 0,
    V3_ROLE_MASTER,
    V3_ROLE_SLAVE
} v3_role_t;

static v3_role_t m_role = V3_ROLE_UNKNOWN;
static char m_name[16] = "V3";
static const char *m_uwb_status = "NOT_RUN";
static bool m_uwb_rx_load = false;
static void rtc_arm_compare(uint32_t channel, uint32_t period);
extern dwt_config_t config_options;
static bool m_imu_ok = false;
static uint32_t m_reset_reason = 0u;
static volatile uint32_t m_ticks = 0u;

static bool m_stream_on = false;
static uint32_t m_stream_period_ticks = 0u;      /* période en battements RTC (1/32768 s) */
static volatile uint32_t m_stream_tick = 0u;     /* périodes écoulées depuis IMU,START */
static uint32_t m_stream_tick_done = 0u;
static uint8_t m_stream_fifo[V3_STREAM_FIFO_LEN][V3_STREAM_FRAME_LEN];
static uint8_t m_stream_fifo_head = 0u;
static uint8_t m_stream_fifo_count = 0u;
static uint32_t m_stream_sampled = 0u;
static uint32_t m_stream_sent = 0u;
static uint32_t m_stream_dropped = 0u;
static uint32_t m_stream_read_fail = 0u;
static uint32_t m_stream_hz = 0u;
static bool m_link_flux = false;                 /* ESB,FLUX,ON */

/* Heure du boîtier sur 32 bits : RTC2 (24 bits) et le nombre de retours à
 * zéro. Bit 0 de m_rtc_state : retour à zéro compté mais pas encore effacé
 * (voir v3_time_now). */
static volatile uint32_t m_rtc_state = 0u;

/* Liaison : commun */
static bool m_link_wanted = false;
static volatile uint32_t m_link_tick = 0u;
static uint32_t m_link_tick_done = 0u;
static uint32_t m_cc2_period = V3_LINK_PERIOD_TICKS;  /* vélo : liaison ; veste : règles */

/* Règles de déclenchement V.01 */
static rules_back_t m_rules_back;
static rules_stem_t m_rules_stem;
static bool m_rules_on = false;               /* veste : échantillonnage des règles du dos */
static bool m_armed = false;                  /* armement envoyé par l'app (GPS) */
static uint32_t m_rules_read_fail = 0u;
static uint32_t m_rules_samples = 0u;
static uint32_t m_decl_count = 0u;
static uint8_t m_trigger_beep = 0u;

/* Liaison : vélo */
static link_detect_t m_detect;
static link_detect_cfg_t m_detect_cfg = LINK_DETECT_CFG_DEFAULT;
static uint8_t m_link_seq = 0u;
static uint8_t m_evt_seq = 0u;
static uint8_t m_evt_type = 0u;
static uint32_t m_evt_t = 0u;
static bool m_test_pending = false;
static uint32_t m_link_read_fail = 0u;

/* Liaison : veste */
static link_sync_t m_sync;
static bool m_link_up = false;
static bool m_have_evt_seq = false;
static uint8_t m_last_evt_seq = 0u;
static uint8_t m_last_seq = 0u;
static uint32_t m_last_rx_t = 0u;
static uint32_t m_link_lost = 0u;
static uint32_t m_link_other = 0u;
static uint32_t m_link_dup = 0u;
static uint16_t m_peer_id = 0u;
static uint16_t m_lock_id = 0u;               /* 0 : tout vélo accepté */
static uint32_t m_evt_count = 0u;
static int32_t m_last_latency_us = -1;
static uint8_t m_beep_pending = 0u;

/* Appelée par des sources du SDK Qorvo. */
void test_run_info(unsigned char *data)
{
#ifdef DEBUG
    printf("%s\n", data);
#else
    (void)data;
#endif
}

/* ---------------------------------------------------------------- sécurité */

static void firing_output_hold_low(void)
{
    nrf_gpio_pin_clear(V3_FIRING_OUTPUT_PIN);
    nrf_gpio_cfg_output(V3_FIRING_OUTPUT_PIN);
}

static void watchdog_feed(void)
{
    for (uint32_t i = 0u; i < 8u; i++)
    {
        if ((NRF_WDT->RREN & (1uL << i)) != 0u)
        {
            NRF_WDT->RR[i] = WDT_RR_RR_Reload;
        }
    }
}

/* Le chien de garde survit à un redémarrage logiciel : s'il tourne déjà
 * (retour du bootloader), sa configuration est figée et on se contente de le
 * recharger. Le bootloader Nordic le recharge lui-même pendant une mise à
 * jour. */
static void watchdog_start(void)
{
    if (NRF_WDT->RUNSTATUS == 0u)
    {
        NRF_WDT->CONFIG = (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos) |
                          (WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos);
        NRF_WDT->CRV = (V3_WATCHDOG_TIMEOUT_S * 32768u) - 1u;
        NRF_WDT->RREN = WDT_RREN_RR0_Msk;
        NRF_WDT->TASKS_START = 1u;
    }
    watchdog_feed();
}

/* Un redémarrage par le chien de garde signifie que le lancement précédent
 * s'est bloqué ou que le Bluetooth n'a pas tenu. On rend alors la main au
 * bootloader en mode mise à jour : le boîtier reste joignable (TIR_DFU ou
 * UWBR_DFU) pendant son délai d'inactivité, puis ce firmware est relancé. */
static void recover_after_watchdog_reset(void)
{
    m_reset_reason = NRF_POWER->RESETREAS;
    NRF_POWER->RESETREAS = m_reset_reason;

    if ((m_reset_reason & POWER_RESETREAS_DOG_Msk) != 0u)
    {
        NRF_POWER->GPREGRET = V3_BOOTLOADER_DFU_START;
        NVIC_SystemReset();
    }
}

/* Une faute bloque le boîtier au lieu de le redémarrer : le chien de garde
 * le fait alors repartir en mode mise à jour, toujours joignable. */
void app_error_fault_handler(uint32_t id, uint32_t pc, uint32_t info)
{
    (void)id;
    (void)pc;
    (void)info;
    __disable_irq();
    firing_output_hold_low();
    for (;;)
    {
    }
}

/* ---------------------------------------------------------------- identité */

static bool bootloader_contains(const char *needle)
{
    size_t len = strlen(needle);
    const uint8_t *p = (const uint8_t *)V3_BOOTLOADER_FLASH_START;
    const uint8_t *last = (const uint8_t *)V3_BOOTLOADER_FLASH_END - len;

    for (; p <= last; p++)
    {
        if ((*p == (uint8_t)needle[0]) && (memcmp(p, needle, len) == 0))
        {
            return true;
        }
    }
    return false;
}

static const char *role_name(void)
{
    switch (m_role)
    {
        case V3_ROLE_MASTER: return "MAITRE";
        case V3_ROLE_SLAVE:  return "SLAVE";
        default:             return "INCONNU";
    }
}

static void identity_init(void)
{
    bool has_master_name = bootloader_contains("TIR_DFU");
    bool has_slave_name = bootloader_contains("UWBR_DFU");
    unsigned id = (unsigned)(NRF_FICR->DEVICEADDR[0] & 0xFFFFu);

    if (has_master_name && !has_slave_name)
    {
        m_role = V3_ROLE_MASTER;
    }
    else if (has_slave_name && !has_master_name)
    {
        m_role = V3_ROLE_SLAVE;
    }
    else
    {
        m_role = V3_ROLE_UNKNOWN;
    }

    if (m_role == V3_ROLE_UNKNOWN)
    {
        (void)snprintf(m_name, sizeof(m_name), "V3 %04X", id);
    }
    else
    {
        (void)snprintf(m_name, sizeof(m_name), "%s %04X", role_name(), id);
    }
}

static uint32_t firmware_version(void)
{
    const uint32_t *bl_settings = (const uint32_t *)V3_BOOTLOADER_SETTINGS;

    /* Page de réglages du bootloader : mot 2 = version de l'application. */
    return (bl_settings[0] == 0xFFFFFFFFu) ? 0u : bl_settings[2];
}

/* ------------------------------------------------------------------- UWB */

static void uwb_no_wakeup(void)
{
    /* Volontairement vide : la broche de réveil du portage est la sortie de
     * tir. */
}

/* Interface du pilote propre à ce firmware. Celle du SDK
 * (dw3000_probe_interf) pointe sur wakeup_device_with_io(), qui met P1.9 à
 * l'état haut : elle n'est pas utilisée, et cette fonction n'est donc pas
 * liée dans l'image. */
extern const struct dwt_driver_s dw3000_driver;
extern const struct dwt_driver_s dw3720_driver;

static const struct dwt_driver_s *m_uwb_drivers[] = { &dw3000_driver, &dw3720_driver };

static const struct dwt_spi_s m_uwb_spi =
{
    .readfromspi = readfromspi,
    .writetospi = writetospi,
    .writetospiwithcrc = writetospiwithcrc,
    .setslowrate = port_set_dw_ic_spi_slowrate,
    .setfastrate = port_set_dw_ic_spi_fastrate
};

static const char *uwb_enter_deep_sleep(void)
{
    struct dwt_probe_s probe =
    {
        .dw = NULL,
        .spi = (void *)&m_uwb_spi,
        .wakeup_device_with_io = uwb_no_wakeup,
        .driver_list = (struct dwt_driver_s **)m_uwb_drivers,
        .dw_driver_num = 2
    };
    uint32_t waited_ms = 0u;

    port_set_dw_ic_spi_fastrate();
    reset_DWIC();
    Sleep(2);

    if (dwt_probe(&probe) == DWT_ERROR)
    {
        return "PROBE_FAIL";
    }

    /* Borné en temps : une puce UWB muette ne doit pas retarder le démarrage
     * au point de déclencher le chien de garde. */
    while (!dwt_checkidlerc())
    {
        if (waited_ms >= V3_UWB_IDLE_TIMEOUT_MS)
        {
            return "IDLE_TIMEOUT";
        }
        nrf_delay_ms(1);
        waited_ms++;
    }

    if (dwt_initialise(DWT_READ_OTP_ALL) == DWT_ERROR)
    {
        return "INIT_FAIL";
    }

    /* Veste : la puce reste en réception permanente, sans rien exploiter.
     * Elle tire assez de courant pour que les batteries externes ne se
     * coupent pas (essai 314). */
    if (m_role == V3_ROLE_MASTER)
    {
        if (dwt_configure(&config_options) != DWT_SUCCESS)
        {
            return "RX_CONFIG_FAIL";
        }
        dwt_setrxtimeout(0u);
        (void)dwt_rxenable(DWT_START_RX_IMMEDIATE);
        m_uwb_rx_load = true;
        return "RX_CHARGE";
    }

    /* Sommeil profond. Le réveil se ferait sur la ligne CS, que plus rien
     * n'actionne ensuite. */
    dwt_configuresleep(DWT_CONFIG, DWT_PRES_SLEEP | DWT_WAKE_CSN | DWT_SLP_EN);
    dwt_entersleep(DWT_DW_IDLE);

    return "SLEEP_SENT";
}

/* Garde-fou : une comparaison active qui n'a rien compté depuis 300 ms est
 * réarmée. Ses périodes font au plus 10 ms. */
static uint32_t m_rtc_rearm = 0u;

static void rtc_watch_one(uint32_t channel, uint32_t period, uint32_t count,
                          uint32_t *last_count, uint32_t *still)
{
    if ((NRF_RTC2->INTENSET & (RTC_INTENSET_COMPARE0_Msk << channel)) == 0u)
    {
        *still = 0u;
        *last_count = count;
        return;
    }
    if (count != *last_count)
    {
        *last_count = count;
        *still = 0u;
        return;
    }
    if (++(*still) >= 3u)
    {
        *still = 0u;
        m_rtc_rearm++;
        rtc_arm_compare(channel, period);
    }
}

static void rtc_watch(void)
{
    static uint32_t last_tick = 0u;
    static uint32_t c1 = 0u, s1 = 0u, c2 = 0u, s2 = 0u;
    uint32_t now = m_ticks;

    if (now == last_tick)
    {
        return;
    }
    last_tick = now;
    rtc_watch_one(1u, m_stream_period_ticks, m_stream_tick, &c1, &s1);
    rtc_watch_one(2u, m_cc2_period, m_link_tick, &c2, &s2);
}

/* Relance la réception toutes les 100 ms : une trame reçue ou une erreur
 * l'arrête. Rien n'est lu ni exploité. */
static void uwb_load_service(void)
{
    static uint32_t last_tick = 0u;
    uint32_t now = m_ticks;

    if (!m_uwb_rx_load || now == last_tick)
    {
        return;
    }
    last_tick = now;
    dwt_forcetrxoff();
    dwt_writesysstatuslo(SYS_STATUS_ALL_RX_GOOD | SYS_STATUS_ALL_RX_ERR);
    (void)dwt_rxenable(DWT_START_RX_IMMEDIATE);
}

/* ------------------------------------------------------------------ bips */

static void boot_beeps(void)
{
    /* Maître : deux bips. Slave : un bip. Rôle inconnu : trois bips graves. */
    uint32_t count = (m_role == V3_ROLE_MASTER) ? 2u : ((m_role == V3_ROLE_SLAVE) ? 1u : 3u);
    uint16_t freq_hz = (m_role == V3_ROLE_UNKNOWN) ? 800u : 2000u;

    for (uint32_t i = 0u; i < count; i++)
    {
        pyro_buzzer_beep(freq_hz, 80u);
        nrf_delay_ms(100);
    }
}

/* --------------------------------------------------------------- horloge */

/* Heure du boîtier sur 32 bits, appelable à toute priorité, y compris dans
 * le rappel radio (priorité 0) qui peut interrompre RTC2_IRQHandler. */
uint32_t v3_time_now(void)
{
    uint32_t s1;
    uint32_t s2;
    uint32_t counter;
    uint32_t pending;
    uint32_t wraps;

    do
    {
        s1 = m_rtc_state;
        counter = NRF_RTC2->COUNTER;
        pending = NRF_RTC2->EVENTS_OVRFLW;
        s2 = m_rtc_state;
    } while (s1 != s2);

    wraps = s1 >> 1;
    /* Retour à zéro survenu mais pas encore compté par l'interruption. */
    if ((pending != 0u) && ((s1 & 1u) == 0u) && (counter < 0x00800000u))
    {
        wraps++;
    }
    return (wraps << 24) | counter;
}

static void rtc_next_compare(uint32_t channel, uint32_t period, volatile uint32_t *count)
{
    uint32_t late = (NRF_RTC2->COUNTER - NRF_RTC2->CC[channel]) & V3_RTC_COUNTER_MASK;
    uint32_t steps = 1u + (late / period);
    uint32_t next = NRF_RTC2->CC[channel] + (steps * period);

    /* Une comparaison à moins de 2 battements du compteur peut être
     * manquée : viser alors la période suivante. */
    if (((next - NRF_RTC2->COUNTER) & V3_RTC_COUNTER_MASK) < 3u)
    {
        next += period;
        steps++;
    }
    NRF_RTC2->CC[channel] = next & V3_RTC_COUNTER_MASK;
    *count += steps;
}

/* Arme une comparaison périodique. L'événement est effacé AVANT d'écrire
 * la cible : une comparaison qui tombe pendant la suite reste en attente
 * et lève l'interruption dès qu'elle est autorisée. Dans l'ordre inverse,
 * elle était effacée et la suivante n'arrivait qu'au tour complet du
 * compteur, 512 s plus tard (trou de 517 s vu le 30/12). */
static void rtc_arm_compare(uint32_t channel, uint32_t period)
{
    NRF_RTC2->EVENTS_COMPARE[channel] = 0u;
    (void)NRF_RTC2->EVENTS_COMPARE[channel];
    NRF_RTC2->CC[channel] = (NRF_RTC2->COUNTER + period) & V3_RTC_COUNTER_MASK;
    NRF_RTC2->INTENSET = RTC_INTENSET_COMPARE0_Msk << channel;
}

void RTC2_IRQHandler(void)
{
    if (NRF_RTC2->EVENTS_OVRFLW != 0u)
    {
        /* Une seule écriture compte le retour à zéro et lève le bit 0 ;
         * l'événement est effacé ensuite, puis le bit 0. */
        m_rtc_state = (((m_rtc_state >> 1) + 1u) << 1) | 1u;
        NRF_RTC2->EVENTS_OVRFLW = 0u;
        (void)NRF_RTC2->EVENTS_OVRFLW;
        m_rtc_state &= ~1u;
    }

    if (NRF_RTC2->EVENTS_COMPARE[2] != 0u)
    {
        NRF_RTC2->EVENTS_COMPARE[2] = 0u;
        (void)NRF_RTC2->EVENTS_COMPARE[2];
        rtc_next_compare(2u, m_cc2_period, &m_link_tick);
    }

    if (NRF_RTC2->EVENTS_COMPARE[0] != 0u)
    {
        NRF_RTC2->EVENTS_COMPARE[0] = 0u;
        (void)NRF_RTC2->EVENTS_COMPARE[0];
        /* Relatif au compteur courant : un battement en retard ne peut pas
         * arrêter l'horloge. */
        NRF_RTC2->CC[0] = (NRF_RTC2->COUNTER + V3_TICK_PERIOD_RTC_TICKS) & V3_RTC_COUNTER_MASK;
        m_ticks++;
    }

    if (NRF_RTC2->EVENTS_COMPARE[1] != 0u)
    {
        NRF_RTC2->EVENTS_COMPARE[1] = 0u;
        (void)NRF_RTC2->EVENTS_COMPARE[1];
        /* m_stream_tick compte les périodes réellement écoulées : la page
         * en déduit l'heure de chaque mesure. Un traitement en retard saute
         * donc des numéros au lieu de décaler l'horloge. */
        rtc_next_compare(1u, m_stream_period_ticks, &m_stream_tick);
    }
}

static void tick_start(void)
{
    NRF_RTC2->PRESCALER = 0u;
    NRF_RTC2->TASKS_CLEAR = 1u;
    NRF_RTC2->CC[0] = V3_TICK_PERIOD_RTC_TICKS;
    NRF_RTC2->EVENTS_COMPARE[0] = 0u;
    NRF_RTC2->EVENTS_OVRFLW = 0u;
    NRF_RTC2->INTENSET = RTC_INTENSET_COMPARE0_Msk | RTC_INTENSET_OVRFLW_Msk;
    NVIC_SetPriority(RTC2_IRQn, 6);
    NVIC_ClearPendingIRQ(RTC2_IRQn);
    NVIC_EnableIRQ(RTC2_IRQn);
    NRF_RTC2->TASKS_START = 1u;
}

/* ------------------------------------------------------------- commandes */

static void reply(const char *line)
{
    (void)ble_nus_bridge_send_line_wait(line);
}

static void link_stop(void);

static void enter_dfu(void)
{
    reply("ACK,BOOT_DFU");
    link_stop();
    nrf_delay_ms(150);
    ble_nus_bridge_disconnect_and_stop_advertising();
    nrf_delay_ms(150);
    watchdog_feed();

    (void)sd_power_gpregret_clr(0u, 0xFFu);
    (void)sd_power_gpregret_set(0u, (uint32_t)V3_BOOTLOADER_DFU_START);
    (void)sd_nvic_SystemReset();
    NVIC_SystemReset();
}

/* ------------------------------------------------------ mesures en direct */

static void stream_encode_frame(char prefix, const uint8_t *payload, uint8_t *frame)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t *out = frame;
    uint32_t v;

    *out++ = (uint8_t)prefix;
    /* 13 octets = 4 groupes de 3 octets, puis 1 octet (2 caractères). */
    for (uint32_t i = 0u; i < 12u; i += 3u)
    {
        v = ((uint32_t)payload[i] << 16) | ((uint32_t)payload[i + 1u] << 8) | payload[i + 2u];
        *out++ = (uint8_t)alphabet[(v >> 18) & 0x3Fu];
        *out++ = (uint8_t)alphabet[(v >> 12) & 0x3Fu];
        *out++ = (uint8_t)alphabet[(v >> 6) & 0x3Fu];
        *out++ = (uint8_t)alphabet[v & 0x3Fu];
    }
    v = (uint32_t)payload[12] << 16;
    *out++ = (uint8_t)alphabet[(v >> 18) & 0x3Fu];
    *out++ = (uint8_t)alphabet[(v >> 12) & 0x3Fu];
    *out = (uint8_t)'\n';
}

static void stream_halt(void)
{
    NRF_RTC2->INTENCLR = RTC_INTENCLR_COMPARE1_Msk;
    m_stream_on = false;
    m_stream_hz = 0u;
}

static uint32_t imu_rate_needed(void)
{
    uint32_t hz = (m_stream_hz < 50u) ? 50u : m_stream_hz;

    if (link_esb_is_running() && (m_role == V3_ROLE_SLAVE) && (hz < V3_LINK_IMU_HZ))
    {
        hz = V3_LINK_IMU_HZ;
    }
    if (m_rules_on && (hz < V3_RULES_IMU_HZ))
    {
        hz = V3_RULES_IMU_HZ;
    }
    return hz;
}

/* Met une trame dans la file d'envoi Bluetooth. */
static void stream_push_frame(char prefix, uint8_t seq, const int16_t v[6])
{
    uint8_t payload[V3_STREAM_PAYLOAD_LEN];

    payload[0] = seq;
    for (uint32_t i = 0u; i < 6u; i++)
    {
        payload[1u + (2u * i)] = (uint8_t)((uint16_t)v[i] & 0xFFu);
        payload[2u + (2u * i)] = (uint8_t)((uint16_t)v[i] >> 8);
    }

    /* File pleine : la mesure la plus ancienne est abandonnée, pour que
     * l'affichage reste en direct. Le trou se voit dans les numéros. */
    if (m_stream_fifo_count == V3_STREAM_FIFO_LEN)
    {
        m_stream_fifo_head = (uint8_t)((m_stream_fifo_head + 1u) % V3_STREAM_FIFO_LEN);
        m_stream_fifo_count--;
        m_stream_dropped++;
    }
    stream_encode_frame(prefix, payload,
                        m_stream_fifo[(m_stream_fifo_head + m_stream_fifo_count) % V3_STREAM_FIFO_LEN]);
    m_stream_fifo_count++;
}

static void stream_push_sample(uint8_t seq)
{
    accel_data_t acc;
    gyro_data_t gyro;
    int16_t v[6];

    m_stream_sampled++;
    if (!accel_read(&acc) || !accel_read_gyro(&gyro))
    {
        m_stream_read_fail++;
        return;
    }

    v[0] = acc.x;  v[1] = acc.y;  v[2] = acc.z;
    v[3] = gyro.x; v[4] = gyro.y; v[5] = gyro.z;
    stream_push_frame(V3_STREAM_PREFIX_IMU, seq, v);
}

/* Liaison : copie d'un paquet vers la page, si elle l'a demandé. */
static void link_flux_push(const link_data_t *d)
{
    int16_t v[6];

    if (!m_link_flux)
    {
        return;
    }
    v[0] = d->acc_mg[0];   v[1] = d->acc_mg[1];   v[2] = d->acc_mg[2];
    v[3] = d->gyro_raw[0]; v[4] = d->gyro_raw[1]; v[5] = d->gyro_raw[2];
    stream_push_frame(V3_STREAM_PREFIX_LINK, d->seq, v);
}

static void stream_service(void)
{
    uint32_t tick;

    if (!ble_nus_bridge_is_client_ready())
    {
        if (m_stream_on)
        {
            stream_halt();
        }
        m_link_flux = false;
        m_stream_fifo_head = 0u;
        m_stream_fifo_count = 0u;
        return;
    }

    tick = m_stream_tick;
    if (m_stream_on && (tick != m_stream_tick_done))
    {
        m_stream_tick_done = tick;
        stream_push_sample((uint8_t)tick);
    }

    while (m_stream_fifo_count > 0u)
    {
        if (!ble_nus_bridge_send_packet(m_stream_fifo[m_stream_fifo_head], V3_STREAM_FRAME_LEN))
        {
            break;
        }
        m_stream_fifo_head = (uint8_t)((m_stream_fifo_head + 1u) % V3_STREAM_FIFO_LEN);
        m_stream_fifo_count--;
        m_stream_sent++;
    }
}

static void stream_start(const char *rate_text)
{
    char line[48];
    uint32_t hz = 0u;

    stream_halt();

    if ((strcmp(rate_text, "25") == 0) || (strcmp(rate_text, "50") == 0))
    {
        hz = (rate_text[0] == '2') ? 25u : 50u;
    }
    else if (strcmp(rate_text, "100") == 0)
    {
        hz = 100u;
    }
    else if (strcmp(rate_text, "200") == 0)
    {
        hz = 200u;
    }
    else
    {
        reply("ERR,IMU_RATE");
        return;
    }

    if (!m_imu_ok)
    {
        m_imu_ok = accel_init();
    }
    /* Le capteur ne descend pas sous 50 mesures par seconde ici, ni sous
     * celle de la liaison vélo -> veste quand elle tourne. */
    m_stream_hz = hz;
    if (!m_imu_ok || !accel_set_output_rate_hz((uint16_t)imu_rate_needed()))
    {
        reply("ERR,IMU_UNAVAILABLE");
        return;
    }

    m_stream_period_ticks = (32768u + (hz / 2u)) / hz;
    m_stream_tick = 0u;
    m_stream_tick_done = 0u;
    m_stream_fifo_head = 0u;
    m_stream_fifo_count = 0u;
    m_stream_sampled = 0u;
    m_stream_sent = 0u;
    m_stream_dropped = 0u;
    m_stream_read_fail = 0u;

    /* Le dernier champ est l'heure du boîtier au départ : la mesure numéro
     * n est prise vers départ + n périodes. */
    (void)snprintf(line, sizeof(line), "IMU,ON,%lu,%lu,%lu",
                   (unsigned long)hz, (unsigned long)m_stream_period_ticks,
                   (unsigned long)v3_time_now());
    m_stream_on = true;
    rtc_arm_compare(1u, m_stream_period_ticks);
    reply(line);
}

static void stream_stop(void)
{
    char line[64];

    stream_halt();
    (void)snprintf(line, sizeof(line), "IMU,OFF,%lu,%lu,%lu,%lu,%lu",
                   (unsigned long)m_stream_tick, (unsigned long)m_stream_sampled,
                   (unsigned long)m_stream_sent, (unsigned long)m_stream_dropped,
                   (unsigned long)m_stream_read_fail);
    reply(line);
}


/* ------------------------------------------------- liaison vélo -> veste */

static void notify(const char *line)
{
    if (ble_nus_bridge_is_client_ready())
    {
        reply(line);
    }
}

static void evt_type_text(uint8_t type, char *out, size_t size)
{
    out[0] = '\0';
    if ((type & LINK_EVT_TEST) != 0u)  { (void)strncat(out, "TEST+", size - strlen(out) - 1u); }
    if ((type & LINK_EVT_CHOC) != 0u)  { (void)strncat(out, "CHOC+", size - strlen(out) - 1u); }
    if ((type & LINK_EVT_FREIN) != 0u) { (void)strncat(out, "FREIN+", size - strlen(out) - 1u); }
    if ((type & LINK_EVT_OTB) != 0u)   { (void)strncat(out, "OTB_POTENCE+", size - strlen(out) - 1u); }
    if (out[0] == '\0')
    {
        (void)strncat(out, "AUCUN+", size - 1u);
    }
    out[strlen(out) - 1u] = '\0';
}

static bool link_start(void)
{
    bool ok;

    if (m_role == V3_ROLE_UNKNOWN)
    {
        return false;
    }
    if (link_esb_is_running())
    {
        return true;
    }

    m_link_seq = 0u;
    link_detect_reset(&m_detect);
    rules_stem_reset(&m_rules_stem, (float)V3_LINK_PERIOD_TICKS / 32768.0f);
    link_sync_reset(&m_sync);
    m_link_up = false;
    m_link_lost = 0u;
    m_link_other = 0u;
    m_link_dup = 0u;
    m_link_read_fail = 0u;

    ok = link_esb_start(m_role == V3_ROLE_MASTER);
    if (ok && (m_role == V3_ROLE_SLAVE))
    {
        if (m_imu_ok)
        {
            (void)accel_set_output_rate_hz((uint16_t)imu_rate_needed());
        }
        m_cc2_period = V3_LINK_PERIOD_TICKS;
        m_link_tick_done = m_link_tick;
        rtc_arm_compare(2u, V3_LINK_PERIOD_TICKS);
    }
    return ok;
}

static void link_stop(void)
{
    if (m_role == V3_ROLE_SLAVE)
    {
        NRF_RTC2->INTENCLR = RTC_INTENCLR_COMPARE2_Msk;
    }
    link_esb_stop();
    m_link_up = false;
}

/* Vélo : une mesure, détection, envoi. */
static void link_slave_sample(void)
{
    accel_data_t acc;
    gyro_data_t gyro;
    link_data_t d;
    uint8_t pkt[LINK_PKT_DATA_LEN];
    uint8_t fired;
    uint32_t t = v3_time_now();

    if (!m_imu_ok || !accel_read(&acc) || !accel_read_gyro(&gyro))
    {
        m_link_read_fail++;
        return;
    }

    d.acc_mg[0] = acc.x;  d.acc_mg[1] = acc.y;  d.acc_mg[2] = acc.z;
    d.gyro_raw[0] = gyro.x; d.gyro_raw[1] = gyro.y; d.gyro_raw[2] = gyro.z;

    fired = link_detect_step(&m_detect, &m_detect_cfg, t, d.acc_mg);
    if (rules_stem_step(&m_rules_stem, d.acc_mg, d.gyro_raw) != 0u)
    {
        fired |= LINK_EVT_OTB;
    }
    if (m_test_pending)
    {
        m_test_pending = false;
        fired |= LINK_EVT_TEST;
    }
    if (fired != 0u)
    {
        char text[24];
        char line[48];

        m_evt_seq++;
        m_evt_type = fired;
        m_evt_t = t;
        evt_type_text(fired, text, sizeof(text));
        (void)snprintf(line, sizeof(line), "ESB,EVT,%s,%u", text, (unsigned)m_evt_seq);
        notify(line);
    }

    d.seq = m_link_seq++;
    d.slave_id = (uint16_t)(NRF_FICR->DEVICEADDR[0] & 0xFFFFu);
    d.t_tx = 0u;
    d.t_sample = t;
    d.evt_seq = m_evt_seq;
    d.evt_type = m_evt_type;
    d.evt_t = m_evt_t;
    link_pack(&d, pkt);
    (void)link_esb_send(pkt, (uint8_t)sizeof(pkt));
    link_flux_push(&d);
}

/* ------------------------------------------ règles de déclenchement V.01 */

/* Un déclenchement, vu par la veste (règle du dos ou de la potence). Le tir
 * n'est pas branché en version 3 (décision D1) : la ligne le dit, et la
 * veste ne bipe que si l'app l'a armée. Désarmée, le déclenchement est
 * seulement noté, pour l'analyse. */
static void rules_trigger(const char *rule, const char *details)
{
    char line[160];

    m_decl_count++;
    (void)snprintf(line, sizeof(line), "DECL,%s,%s,%lu,%s,TIR_BLOQUE",
                   rule, m_armed ? "ARME" : "DESARME", (unsigned long)v3_time_now(), details);
    notify(line);
    if (m_armed)
    {
        m_trigger_beep = 1u;
    }
}

/* Veste : 200 mesures par seconde pour les règles du dos, que la liaison
 * tourne ou non. */
static void rules_start(void)
{
    if ((m_role != V3_ROLE_MASTER) || !m_imu_ok)
    {
        return;
    }
    m_rules_on = true;
    rules_back_reset(&m_rules_back, (float)V3_RULES_PERIOD_TICKS / 32768.0f);
    (void)accel_set_output_rate_hz((uint16_t)imu_rate_needed());
    m_cc2_period = V3_RULES_PERIOD_TICKS;
    m_link_tick_done = m_link_tick;
    rtc_arm_compare(2u, V3_RULES_PERIOD_TICKS);
}

static void rules_master_sample(void)
{
    accel_data_t acc;
    gyro_data_t gyro;
    int16_t a[3], g[3];
    uint8_t fired;
    char details[96];
    const rules_back_t *s = &m_rules_back;

    if (!accel_read(&acc) || !accel_read_gyro(&gyro))
    {
        m_rules_read_fail++;
        return;
    }
    a[0] = acc.x;  a[1] = acc.y;  a[2] = acc.z;
    g[0] = gyro.x; g[1] = gyro.y; g[2] = gyro.z;
    m_rules_samples++;
    fired = rules_back_step(&m_rules_back, a, g);
    if (fired == 0u)
    {
        return;
    }
    /* Valeurs au moment du déclenchement : °/s, °, g x 100. */
    (void)snprintf(details, sizeof(details),
                   "bascule=%d,bascule_cum=%d,roulis=%d,roulis_cum=%d,long_cg=%d,norme_cg=%d",
                   (int)s->pitch, (int)s->pitch_cum, (int)s->roll, (int)s->roll_cum,
                   (int)(s->lng * 100.0f), (int)(s->norm * 100.0f));
    if ((fired & RULE_BACK_OTB) != 0u)         { rules_trigger("DOS_OTB", details); }
    if ((fired & RULE_BACK_LOW_REDUCED) != 0u) { rules_trigger("DOS_LOW_SIDE_REDUIT", details); }
    if ((fired & RULE_BACK_LOW_VERY) != 0u)    { rules_trigger("DOS_LOW_SIDE_TRES_FAIBLE", details); }
}

static void rules_service(void)
{
    uint32_t tick;

    if (m_rules_on)
    {
        tick = m_link_tick;
        if (tick != m_link_tick_done)
        {
            m_link_tick_done = tick;
            rules_master_sample();
        }
    }
    if (m_trigger_beep != 0u)
    {
        m_trigger_beep = 0u;
        /* Déclenchement armé : trois bips aigus rapides. */
        for (uint32_t i = 0u; i < 3u; i++)
        {
            pyro_buzzer_beep(4000u, 50u);
            nrf_delay_ms(40);
        }
    }
}

static void rules_status(void)
{
    char line[160];

    (void)snprintf(line, sizeof(line),
                   "REGLES,%s,%s,ARME=%u,decl=%lu,mes=%lu,lect=%lu,up_c=%d;%d;%d",
                   RULES_VERSION, (m_role == V3_ROLE_MASTER) ? "DOS" : "POTENCE",
                   m_armed ? 1u : 0u, (unsigned long)m_decl_count, (unsigned long)m_rules_samples,
                   (unsigned long)m_rules_read_fail,
                   (int)(m_rules_back.up[0] * 100.0f), (int)(m_rules_back.up[1] * 100.0f),
                   (int)(m_rules_back.up[2] * 100.0f));
    reply(line);
}

/* Veste : un événement du vélo. Le tir n'est pas branché en version 3 : on
 * bipe et on prévient la page. C'est ici que la logique de chute recevra
 * cette donnée en plus de ses propres mesures. */
static void link_master_event(const link_data_t *d, uint32_t t_rx)
{
    char text[24];
    char line[64];

    m_evt_count++;
    if (m_sync.valid)
    {
        int32_t ticks = (int32_t)(t_rx - link_sync_to_master(&m_sync, d->evt_t));

        m_last_latency_us = link_ticks_to_us(ticks);
    }
    else
    {
        m_last_latency_us = -1;
    }

    evt_type_text(d->evt_type, text, sizeof(text));
    (void)snprintf(line, sizeof(line), "ESB,EVT,%s,%u,%ld,TIR_BLOQUE",
                   text, (unsigned)d->evt_seq, (long)m_last_latency_us);
    notify(line);
    m_beep_pending |= (uint8_t)(d->evt_type & (uint8_t)~LINK_EVT_OTB);
    if ((d->evt_type & LINK_EVT_OTB) != 0u)
    {
        (void)snprintf(line, sizeof(line), "evt=%u,lat_us=%ld", (unsigned)d->evt_seq, (long)m_last_latency_us);
        rules_trigger("POTENCE_OTB", line);
    }
}

static void link_master_service(void)
{
    uint8_t buf[LINK_ESB_MAX_LEN];
    uint8_t len;
    uint32_t t_rx;
    link_data_t d;

    while (link_esb_receive(buf, &len, &t_rx))
    {
        if (!link_unpack(buf, len, &d))
        {
            m_link_other++;
            continue;
        }
        if ((m_lock_id != 0u) && (d.slave_id != m_lock_id))
        {
            m_link_other++;
            continue;
        }
        if (d.slave_id != m_peer_id)
        {
            /* Autre vélo : on repart de zéro. */
            m_peer_id = d.slave_id;
            link_sync_reset(&m_sync);
            m_have_evt_seq = false;
            m_link_up = false;
        }

        if (!m_link_up)
        {
            char line[40];

            m_link_up = true;
            (void)snprintf(line, sizeof(line), "ESB,LINK,UP,%04X", (unsigned)d.slave_id);
            notify(line);
        }
        else
        {
            uint8_t step = (uint8_t)(d.seq - m_last_seq);

            /* Même numéro : le vélo n'a pas eu l'accusé (créneau coupé) et a
             * renvoyé le paquet. Numéro en arrière : paquet en retard. */
            if ((step == 0u) || (step > 128u))
            {
                m_link_dup++;
                continue;
            }
            m_link_lost += (uint32_t)step - 1u;
        }
        m_last_seq = d.seq;
        m_last_rx_t = t_rx;

        (void)link_sync_add(&m_sync, t_rx, d.t_tx);

        if (!m_have_evt_seq)
        {
            /* Premier paquet de ce vélo : son dernier événement est ancien. */
            m_have_evt_seq = true;
            m_last_evt_seq = d.evt_seq;
        }
        else if (d.evt_seq != m_last_evt_seq)
        {
            m_last_evt_seq = d.evt_seq;
            /* À la reprise après une coupure, un événement trop vieux n'est
             * plus d'actualité. */
            if (!m_sync.valid ||
                ((int32_t)(t_rx - link_sync_to_master(&m_sync, d.evt_t)) < (int32_t)V3_LINK_EVT_MAX_AGE_TICKS))
            {
                link_master_event(&d, t_rx);
            }
        }
        link_flux_push(&d);
    }

    if (m_link_up && ((v3_time_now() - m_last_rx_t) > V3_LINK_DOWN_TICKS))
    {
        m_link_up = false;
        notify("ESB,LINK,DOWN");
    }
}

static void link_beeps(void)
{
    uint8_t type = m_beep_pending;

    if (type == 0u)
    {
        return;
    }
    m_beep_pending = 0u;
    /* Essai : un bip aigu. Choc : deux bips. Freinage : un bip grave long. */
    if ((type & LINK_EVT_TEST) != 0u)
    {
        pyro_buzzer_beep(3000u, 60u);
    }
    if ((type & LINK_EVT_CHOC) != 0u)
    {
        pyro_buzzer_beep(2500u, 40u);
        nrf_delay_ms(40);
        pyro_buzzer_beep(2500u, 40u);
    }
    if ((type & LINK_EVT_FREIN) != 0u)
    {
        pyro_buzzer_beep(1200u, 150u);
    }
}

static void link_service(void)
{
    if (!link_esb_is_running())
    {
        if (m_link_wanted)
        {
            (void)link_start();
        }
        return;
    }

    if (m_role == V3_ROLE_SLAVE)
    {
        uint32_t tick = m_link_tick;

        if (tick != m_link_tick_done)
        {
            m_link_tick_done = tick;
            link_slave_sample();
        }
    }
    else
    {
        link_master_service();
        link_beeps();
    }
}

static void link_status(void)
{
    link_esb_stats_t st;
    char line[160];

    link_esb_get_stats(&st);
    if (m_role == V3_ROLE_SLAVE)
    {
        (void)snprintf(line, sizeof(line),
                       "ESB,VELO,%s,acq=%lu,echecs=%lu,evt=%u,file=%lu,creneaux=%lu,refus=%lu,err=%lu,lect=%lu,relances=%lu",
                       link_esb_is_running() ? "ON" : "OFF",
                       (unsigned long)st.tx_ok, (unsigned long)st.tx_fail, (unsigned)m_evt_seq,
                       (unsigned long)st.queue_drop, (unsigned long)st.slots,
                       (unsigned long)(st.blocked + st.canceled), (unsigned long)st.errors,
                       (unsigned long)m_link_read_fail, (unsigned long)st.tx_retry);
    }
    else
    {
        (void)snprintf(line, sizeof(line),
                       "ESB,VESTE,%s,%s,velo=%04X,rx=%lu,perdus=%lu,evt=%lu,lat_us=%ld,ecart=%ld,derive_ppm=%ld,creneaux=%lu,refus=%lu,err=%lu,autres=%lu,doublons=%lu",
                       link_esb_is_running() ? "ON" : "OFF", m_link_up ? "UP" : "DOWN",
                       (unsigned)m_peer_id, (unsigned long)st.rx, (unsigned long)m_link_lost,
                       (unsigned long)m_evt_count, (long)m_last_latency_us,
                       (long)(m_sync.valid ? m_sync.offset : 0),
                       (long)(m_sync.drift_valid ? m_sync.drift_ppm : 0),
                       (unsigned long)st.slots, (unsigned long)(st.blocked + st.canceled),
                       (unsigned long)st.errors, (unsigned long)m_link_other, (unsigned long)m_link_dup);
    }
    reply(line);
    (void)snprintf(line, sizeof(line), "ESB,DBG,radio=%lu,timer=%lu,ecrits=%lu,etat=%lu,inten=0x%lX,w=0x%lX,p1=0x%lX",
                   (unsigned long)st.sig_radio, (unsigned long)st.sig_timer, (unsigned long)st.writes,
                   (unsigned long)st.radio_state, (unsigned long)st.radio_inten,
                   (unsigned long)st.dbg_after_write, (unsigned long)st.dbg_poll1);
    reply(line);
}

static bool parse_u16(const char *text, char end, uint16_t *out, const char **next)
{
    uint32_t v = 0u;
    const char *p = text;

    if ((*p < '0') || (*p > '9'))
    {
        return false;
    }
    while ((*p >= '0') && (*p <= '9'))
    {
        v = (v * 10u) + (uint32_t)(*p - '0');
        if (v > 0xFFFFu)
        {
            return false;
        }
        p++;
    }
    if (*p != end)
    {
        return false;
    }
    *out = (uint16_t)v;
    if (next != NULL)
    {
        *next = p + 1;
    }
    return true;
}

static bool handle_link_command(const char *cmd)
{
    char line[96];

    if (strncmp(cmd, "ESB,", 4) != 0)
    {
        return false;
    }
    cmd += 4;

    if (strcmp(cmd, "STATUS") == 0)
    {
        link_status();
    }
    else if (strcmp(cmd, "ON") == 0)
    {
        m_link_wanted = true;
        reply(link_start() ? "ACK,ESB,ON" : "ERR,ESB_START");
    }
    else if (strcmp(cmd, "OFF") == 0)
    {
        m_link_wanted = false;
        link_stop();
        reply("ACK,ESB,OFF");
    }
    else if ((strcmp(cmd, "FLUX,ON") == 0) || (strcmp(cmd, "FLUX,OFF") == 0))
    {
        /* Copie de chaque paquet vers la page (trames '%'), jusqu'à la
         * déconnexion. */
        m_link_flux = (cmd[6] == 'N');
        reply(m_link_flux ? "ACK,ESB,FLUX,ON" : "ACK,ESB,FLUX,OFF");
    }
    else if (strcmp(cmd, "TEST") == 0)
    {
        if ((m_role != V3_ROLE_SLAVE) || !link_esb_is_running())
        {
            reply("ERR,ESB_ROLE");
        }
        else
        {
            m_test_pending = true;
            reply("ACK,ESB,TEST");
        }
    }
    else if (strcmp(cmd, "SYNC") == 0)
    {
        /* Correspondance des horloges : heure veste maintenant, heure vélo
         * au même instant, dérive. */
        uint32_t now = v3_time_now();

        if ((m_role != V3_ROLE_MASTER) || !m_sync.valid)
        {
            reply("ERR,ESB_SYNC");
        }
        else
        {
            (void)snprintf(line, sizeof(line), "SYNC,%lu,%lu,%ld",
                           (unsigned long)now, (unsigned long)(now - (uint32_t)m_sync.offset),
                           (long)(m_sync.drift_valid ? m_sync.drift_ppm : 0));
            reply(line);
        }
    }
    else if (strncmp(cmd, "LOCK,", 5) == 0)
    {
        uint16_t id = 0u;
        const char *p = cmd + 5;
        uint32_t v = 0u;
        uint32_t n = 0u;

        for (; (*p != '\0') && (n < 4u); p++, n++)
        {
            char c = *p;
            uint32_t digit;

            if ((c >= '0') && (c <= '9')) { digit = (uint32_t)(c - '0'); }
            else if ((c >= 'A') && (c <= 'F')) { digit = (uint32_t)(c - 'A' + 10); }
            else if ((c >= 'a') && (c <= 'f')) { digit = (uint32_t)(c - 'a' + 10); }
            else { break; }
            v = (v << 4) | digit;
        }
        if ((n == 0u) || (*p != '\0') || (m_role != V3_ROLE_MASTER))
        {
            reply("ERR,ESB_LOCK");
        }
        else
        {
            id = (uint16_t)v;
            m_lock_id = id;
            (void)snprintf(line, sizeof(line), "ACK,ESB,LOCK,%04X", (unsigned)id);
            reply(line);
        }
    }
    else if (strcmp(cmd, "CFG") == 0)
    {
        (void)snprintf(line, sizeof(line), "ESB,CFG,%u,%u,%u,%u",
                       (unsigned)m_detect_cfg.choc_mg, (unsigned)m_detect_cfg.frein_mg,
                       (unsigned)m_detect_cfg.frein_ms, (unsigned)m_detect_cfg.rearm_ms);
        reply(line);
    }
    else if (strncmp(cmd, "CFG,", 4) == 0)
    {
        /* ESB,CFG,<choc mg>,<frein mg>,<frein ms>,<réarmement ms> (vélo) */
        link_detect_cfg_t c;
        const char *p = cmd + 4;

        if (parse_u16(p, ',', &c.choc_mg, &p) && parse_u16(p, ',', &c.frein_mg, &p) &&
            parse_u16(p, ',', &c.frein_ms, &p) && parse_u16(p, '\0', &c.rearm_ms, NULL) &&
            (c.choc_mg >= 1000u) && (c.frein_mg >= 100u))
        {
            m_detect_cfg = c;
            (void)snprintf(line, sizeof(line), "ACK,ESB,CFG,%u,%u,%u,%u",
                           (unsigned)c.choc_mg, (unsigned)c.frein_mg,
                           (unsigned)c.frein_ms, (unsigned)c.rearm_ms);
            reply(line);
        }
        else
        {
            reply("ERR,ESB_CFG");
        }
    }
    else
    {
        reply("ERR,UNKNOWN_CMD");
    }
    return true;
}

static void handle_command(const char *cmd)
{
    char line[64];

    if ((strcmp(cmd, "CFG,GET_ROLE") == 0) || (strcmp(cmd, "INFO?") == 0))
    {
        (void)snprintf(line, sizeof(line), "ROLE,%s", role_name());
        reply(line);
        return;
    }

    if (strcmp(cmd, "CFG,GET_FW") == 0)
    {
        (void)snprintf(line, sizeof(line), "FW,%lu,%s %s",
                       (unsigned long)firmware_version(), __DATE__, __TIME__);
        reply(line);
        return;
    }

    if (strcmp(cmd, "CFG,GET_NAME") == 0)
    {
        (void)snprintf(line, sizeof(line), "NAME,%s", m_name);
        reply(line);
        return;
    }

    if (strcmp(cmd, "DIAG,STATUS") == 0)
    {
        (void)snprintf(line, sizeof(line), "DIAG,UWB=%s,IMU=%s,RESET=0x%lX,RTC_REARM=%lu",
                       m_uwb_status, m_imu_ok ? "OK" : "FAIL",
                       (unsigned long)m_reset_reason, (unsigned long)m_rtc_rearm);
        reply(line);
        return;
    }

    if (strcmp(cmd, "PING") == 0)
    {
        reply("PONG");
        return;
    }

    if (strcmp(cmd, "TIME") == 0)
    {
        (void)snprintf(line, sizeof(line), "TIME,%lu", (unsigned long)v3_time_now());
        reply(line);
        return;
    }

    if (handle_link_command(cmd))
    {
        return;
    }

    /* Règles V.01 : REGLES,STATUS ; REGLES,ARME,<0|1> (envoyé par l'app
     * selon le GPS). Désarmé à chaque démarrage. */
    if (strcmp(cmd, "REGLES,STATUS") == 0)
    {
        rules_status();
        return;
    }
    if ((strcmp(cmd, "REGLES,ARME,0") == 0) || (strcmp(cmd, "REGLES,ARME,1") == 0))
    {
        m_armed = (cmd[12] == '1');
        reply(m_armed ? "ACK,REGLES,ARME,1" : "ACK,REGLES,ARME,0");
        return;
    }

    if (strcmp(cmd, "BOOT,DFU") == 0)
    {
        enter_dfu();
        return;
    }

    if (strncmp(cmd, "IMU,START,", 10) == 0)
    {
        stream_start(cmd + 10);
        return;
    }

    if (strcmp(cmd, "IMU,STOP") == 0)
    {
        stream_stop();
        return;
    }

    /* Pas de déconnexion ni de redémarrage sur une commande inconnue : le
     * portail interroge aussi les boîtiers de la gamme UWB. */
    reply("ERR,UNKNOWN_CMD");
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    char cmd[96];
    uint32_t last_ble_up_tick = 0u;

    firing_output_hold_low();
    recover_after_watchdog_reset();
    watchdog_start();

    qio_init();
    bsp_board_init(BSP_INIT_LEDS);
    gpio_init();
    nrf52840_dk_spi_init();
    nrf_delay_ms(2);

    identity_init();
    /* Veste : les 4 LED restent allumées. Elles tirent assez de courant
     * pour que les batteries externes ne se coupent pas (essai 313). */
    if (m_role == V3_ROLE_MASTER)
    {
        bsp_board_leds_on();
    }
    m_uwb_status = uwb_enter_deep_sleep();
    watchdog_feed();
    m_imu_ok = accel_init();
    watchdog_feed();
    boot_beeps();
    watchdog_feed();

    ble_nus_bridge_set_device_name(m_name);
    ble_nus_bridge_init();
    tick_start();

    /* La liaison démarre seule dès que le rôle est connu. */
    m_link_wanted = (m_role != V3_ROLE_UNKNOWN);
    rules_start();

    while (true)
    {
        uint32_t now = m_ticks;

        if (ble_nus_bridge_is_connected() || ble_nus_bridge_is_advertising_active())
        {
            last_ble_up_tick = now;
        }
        /* Sans annonce ni connexion, on cesse de recharger le chien de
         * garde : le boîtier repassera par le mode mise à jour. */
        if ((now - last_ble_up_tick) < V3_BLE_DOWN_LIMIT_TICKS)
        {
            watchdog_feed();
        }

        while (ble_nus_bridge_read_command(cmd, sizeof(cmd)))
        {
            handle_command(cmd);
        }

        stream_service();
        link_service();
        rules_service();
        uwb_load_service();
        rtc_watch();

        (void)sd_app_evt_wait();
    }
}
