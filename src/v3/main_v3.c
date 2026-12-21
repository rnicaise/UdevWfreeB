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

typedef enum
{
    V3_ROLE_UNKNOWN = 0,
    V3_ROLE_MASTER,
    V3_ROLE_SLAVE
} v3_role_t;

static v3_role_t m_role = V3_ROLE_UNKNOWN;
static char m_name[16] = "V3";
static const char *m_uwb_status = "NOT_RUN";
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

    /* Sommeil profond. Le réveil se ferait sur la ligne CS, que plus rien
     * n'actionne ensuite. */
    dwt_configuresleep(DWT_CONFIG, DWT_PRES_SLEEP | DWT_WAKE_CSN | DWT_SLP_EN);
    dwt_entersleep(DWT_DW_IDLE);

    return "SLEEP_SENT";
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

void RTC2_IRQHandler(void)
{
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
        uint32_t late;
        uint32_t steps;
        uint32_t next;

        NRF_RTC2->EVENTS_COMPARE[1] = 0u;
        (void)NRF_RTC2->EVENTS_COMPARE[1];
        /* m_stream_tick compte les périodes réellement écoulées : la page
         * en déduit l'heure de chaque mesure. Un traitement en retard saute
         * donc des numéros au lieu de décaler l'horloge. */
        late = (NRF_RTC2->COUNTER - NRF_RTC2->CC[1]) & V3_RTC_COUNTER_MASK;
        steps = 1u + (late / m_stream_period_ticks);
        next = NRF_RTC2->CC[1] + (steps * m_stream_period_ticks);
        /* Une comparaison à moins de 2 battements du compteur peut être
         * manquée : viser alors la période suivante. */
        if (((next - NRF_RTC2->COUNTER) & V3_RTC_COUNTER_MASK) < 3u)
        {
            next += m_stream_period_ticks;
            steps++;
        }
        NRF_RTC2->CC[1] = next & V3_RTC_COUNTER_MASK;
        m_stream_tick += steps;
    }
}

static void tick_start(void)
{
    NRF_RTC2->PRESCALER = 0u;
    NRF_RTC2->TASKS_CLEAR = 1u;
    NRF_RTC2->CC[0] = V3_TICK_PERIOD_RTC_TICKS;
    NRF_RTC2->EVENTS_COMPARE[0] = 0u;
    NRF_RTC2->INTENSET = RTC_INTENSET_COMPARE0_Msk;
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

static void enter_dfu(void)
{
    reply("ACK,BOOT_DFU");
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

static void stream_encode_frame(const uint8_t *payload, uint8_t *frame)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t *out = frame;
    uint32_t v;

    *out++ = (uint8_t)'#';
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
}

static void stream_push_sample(uint8_t seq)
{
    accel_data_t acc;
    gyro_data_t gyro;
    uint8_t payload[V3_STREAM_PAYLOAD_LEN];
    int16_t v[6];

    m_stream_sampled++;
    if (!accel_read(&acc) || !accel_read_gyro(&gyro))
    {
        m_stream_read_fail++;
        return;
    }

    v[0] = acc.x;  v[1] = acc.y;  v[2] = acc.z;
    v[3] = gyro.x; v[4] = gyro.y; v[5] = gyro.z;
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
    stream_encode_frame(payload,
                        m_stream_fifo[(m_stream_fifo_head + m_stream_fifo_count) % V3_STREAM_FIFO_LEN]);
    m_stream_fifo_count++;
}

static void stream_service(void)
{
    uint32_t tick;

    if (!m_stream_on)
    {
        return;
    }
    if (!ble_nus_bridge_is_client_ready())
    {
        stream_halt();
        return;
    }

    tick = m_stream_tick;
    if (tick != m_stream_tick_done)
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
    /* Le capteur ne descend pas sous 50 mesures par seconde ici. */
    if (!m_imu_ok || !accel_set_output_rate_hz((uint16_t)((hz < 50u) ? 50u : hz)))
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

    (void)snprintf(line, sizeof(line), "IMU,ON,%lu,%lu",
                   (unsigned long)hz, (unsigned long)m_stream_period_ticks);
    reply(line);

    NRF_RTC2->CC[1] = (NRF_RTC2->COUNTER + m_stream_period_ticks) & V3_RTC_COUNTER_MASK;
    NRF_RTC2->EVENTS_COMPARE[1] = 0u;
    NRF_RTC2->INTENSET = RTC_INTENSET_COMPARE1_Msk;
    m_stream_on = true;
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
        (void)snprintf(line, sizeof(line), "DIAG,UWB=%s,IMU=%s,RESET=0x%lX",
                       m_uwb_status, m_imu_ok ? "OK" : "FAIL",
                       (unsigned long)m_reset_reason);
        reply(line);
        return;
    }

    if (strcmp(cmd, "PING") == 0)
    {
        reply("PONG");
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
    m_uwb_status = uwb_enter_deep_sleep();
    watchdog_feed();
    m_imu_ok = accel_init();
    watchdog_feed();
    boot_beeps();
    watchdog_feed();

    ble_nus_bridge_set_device_name(m_name);
    ble_nus_bridge_init();
    tick_start();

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

        (void)sd_app_evt_wait();
    }
}
