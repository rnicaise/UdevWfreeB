/*
 * link_proto.c - voir link_proto.h.
 */

#include "link_proto.h"

#include <math.h>
#include <string.h>

/* ---------------------------------------------------------------- paquets */

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Disposition (petit-boutiste) :
 *   0 type | 1 seq | 2-3 slave_id | 4-7 t_tx | 8-11 t_sample |
 *   12 evt_seq | 13 evt_type | 14-17 evt_t | 18-23 acc x y z | 24-29 gyro x y z */
void link_pack(const link_data_t *d, uint8_t out[LINK_PKT_DATA_LEN])
{
    out[0] = LINK_PKT_DATA;
    out[1] = d->seq;
    put16(&out[2], d->slave_id);
    put32(&out[LINK_PKT_T_TX_OFFSET], d->t_tx);
    put32(&out[8], d->t_sample);
    out[12] = d->evt_seq;
    out[13] = d->evt_type;
    put32(&out[14], d->evt_t);
    for (uint32_t i = 0u; i < 3u; i++)
    {
        put16(&out[18u + (2u * i)], (uint16_t)d->acc_mg[i]);
        put16(&out[24u + (2u * i)], (uint16_t)d->gyro_raw[i]);
    }
}

bool link_unpack(const uint8_t *buf, uint8_t len, link_data_t *d)
{
    if ((len < LINK_PKT_DATA_LEN) || (buf[0] != LINK_PKT_DATA))
    {
        return false;
    }
    d->seq = buf[1];
    d->slave_id = get16(&buf[2]);
    d->t_tx = get32(&buf[LINK_PKT_T_TX_OFFSET]);
    d->t_sample = get32(&buf[8]);
    d->evt_seq = buf[12];
    d->evt_type = buf[13];
    d->evt_t = get32(&buf[14]);
    for (uint32_t i = 0u; i < 3u; i++)
    {
        d->acc_mg[i] = (int16_t)get16(&buf[18u + (2u * i)]);
        d->gyro_raw[i] = (int16_t)get16(&buf[24u + (2u * i)]);
    }
    return true;
}

void link_set_t_tx(uint8_t *buf, uint32_t t_tx)
{
    put32(&buf[LINK_PKT_T_TX_OFFSET], t_tx);
}

int32_t link_ticks_to_us(int32_t ticks)
{
    return (int32_t)(((int64_t)ticks * 1000000) / (int64_t)LINK_TICKS_PER_S);
}

static uint32_t ms_to_ticks(uint32_t ms)
{
    return (ms * LINK_TICKS_PER_S + 500u) / 1000u;
}

/* ---------------------------------------------------------------- détection */

static uint32_t evt_index(uint8_t evt_bit)
{
    return (evt_bit == LINK_EVT_TEST) ? 0u : ((evt_bit == LINK_EVT_CHOC) ? 1u : 2u);
}

void link_detect_reset(link_detect_t *s)
{
    memset(s, 0, sizeof(*s));
}

bool link_detect_can_fire(link_detect_t *s, const link_detect_cfg_t *cfg,
                          uint8_t evt_bit, uint32_t t)
{
    uint32_t i = evt_index(evt_bit);

    if (s->fired_once[i] && ((t - s->last_evt_t[i]) < ms_to_ticks(cfg->rearm_ms)))
    {
        return false;
    }
    s->fired_once[i] = true;
    s->last_evt_t[i] = t;
    return true;
}

uint8_t link_detect_step(link_detect_t *s, const link_detect_cfg_t *cfg,
                         uint32_t t, const int16_t acc_mg[3])
{
    float a[3] = { (float)acc_mg[0], (float)acc_mg[1], (float)acc_mg[2] };
    float norm = sqrtf((a[0] * a[0]) + (a[1] * a[1]) + (a[2] * a[2]));
    float dyn;
    uint8_t fired = 0u;

    if (!s->started)
    {
        s->started = true;
        for (uint32_t i = 0u; i < 3u; i++)
        {
            s->g[i] = a[i];
        }
        s->last_t = t;
    }
    else
    {
        /* Gravité : filtre passe-bas d'une seconde, pas réel entre mesures. */
        float dt = (float)(t - s->last_t) / (float)LINK_TICKS_PER_S;
        float k = (dt >= 1.0f) ? 1.0f : dt;

        for (uint32_t i = 0u; i < 3u; i++)
        {
            s->g[i] += (a[i] - s->g[i]) * k;
        }
        s->last_t = t;
    }

    if ((norm > (float)cfg->choc_mg) && link_detect_can_fire(s, cfg, LINK_EVT_CHOC, t))
    {
        fired |= LINK_EVT_CHOC;
    }

    dyn = sqrtf(((a[0] - s->g[0]) * (a[0] - s->g[0])) +
                ((a[1] - s->g[1]) * (a[1] - s->g[1])) +
                ((a[2] - s->g[2]) * (a[2] - s->g[2])));
    if (dyn > (float)cfg->frein_mg)
    {
        if (!s->frein_active)
        {
            s->frein_active = true;
            s->frein_done = false;
            s->frein_since = t;
        }
        else if (!s->frein_done && ((t - s->frein_since) >= ms_to_ticks(cfg->frein_ms)))
        {
            s->frein_done = true;
            if (link_detect_can_fire(s, cfg, LINK_EVT_FREIN, t))
            {
                fired |= LINK_EVT_FREIN;
            }
        }
    }
    else
    {
        s->frein_active = false;
    }

    return fired;
}

/* ---------------------------------------------------------------- horloges */

void link_sync_reset(link_sync_t *s)
{
    memset(s, 0, sizeof(*s));
}

bool link_sync_add(link_sync_t *s, uint32_t t_rx_master, uint32_t t_tx_slave)
{
    int32_t sample = (int32_t)(t_rx_master - t_tx_slave) - LINK_AIR_DELAY_TICKS;

    if ((s->win_count == 0u) || (sample < s->win_min))
    {
        s->win_min = sample;
    }
    s->win_count++;
    s->win_last_rx = t_rx_master;

    if (s->win_count < LINK_SYNC_WINDOW)
    {
        return false;
    }

    s->offset = s->win_min;
    s->at_master = t_rx_master;
    s->valid = true;
    s->win_count = 0u;

    /* Dérive : depuis le plus ancien écart gardé (jusqu'à ~10 s). */
    if (s->hist_count > 0u)
    {
        uint32_t oldest = (s->hist_count < LINK_SYNC_HIST_LEN) ? 0u : s->hist_next;
        int32_t elapsed = (int32_t)(t_rx_master - s->hist_at[oldest]);

        if (elapsed >= (int32_t)(2u * LINK_TICKS_PER_S))
        {
            s->drift_ppm = (int32_t)(((int64_t)(s->offset - s->hist_offset[oldest]) * 1000000) / elapsed);
            s->drift_valid = true;
        }
    }
    if ((s->windows % LINK_SYNC_HIST_EVERY) == 0u)
    {
        s->hist_offset[s->hist_next] = s->offset;
        s->hist_at[s->hist_next] = t_rx_master;
        s->hist_next = (s->hist_next + 1u) % LINK_SYNC_HIST_LEN;
        if (s->hist_count < LINK_SYNC_HIST_LEN)
        {
            s->hist_count++;
        }
    }
    s->windows++;
    return true;
}

uint32_t link_sync_to_master(const link_sync_t *s, uint32_t t_slave)
{
    uint32_t t = t_slave + (uint32_t)s->offset;

    if (s->drift_valid)
    {
        int32_t since = (int32_t)(t - s->at_master);

        t += (uint32_t)(int32_t)(((int64_t)since * s->drift_ppm) / 1000000);
    }
    return t;
}
