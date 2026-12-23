/* Règles de déclenchement V.01 : voir rules.h. */
#include "rules.h"

#include <math.h>

#define DEG2RAD 0.017453292f

/* Seuils du dos */
#define BACK_BRAKE_G            (-0.9f)
#define BACK_BRAKE_WINDOW_S     0.600f
#define BACK_OTB_PITCH_DPS      88.0f
#define BACK_OTB_PITCH_CUM_DEG  26.0f
#define BACK_OTB_HOLD_S         0.005f
#define BACK_ROLL_DPS           26.0f
#define BACK_ROLL_CUM_DEG       5.0f
#define BACK_LOW_REDUCED_G      0.78f
#define BACK_LOW_REDUCED_HOLD_S 0.210f
#define BACK_LOW_VERY_G         0.39f
#define BACK_LOW_VERY_HOLD_S    0.080f
#define BACK_UP_FIX_BAND_G      0.25f
#define BACK_UP_FIX_GAIN        0.5f
#define BACK_FWD_MIN            0.1f    /* |Y x up| sous ce seuil : avant = -Z */

/* Seuils de la potence */
#define STEM_OTB_DPS            100.0f
#define STEM_OTB_CUM_DEG        20.0f
#define STEM_OTB_HOLD_S         0.010f

#define HOLD_EPS_S              0.0001f

static float lp_alpha(float dt)
{
    float rc = 1.0f / (2.0f * 3.14159265f * RULES_LP_HZ);

    return dt / (rc + dt);
}

static void hold_reset(rules_hold_t *h)
{
    h->since = -1.0f;
    h->last_fire = -1000.0f;
}

/* Vrai au moment où la condition est tenue assez longtemps, hors période
 * de silence après un déclenchement. */
static bool hold_step(rules_hold_t *h, bool cond, float t, float hold_s)
{
    if (!cond)
    {
        h->since = -1.0f;
        return false;
    }
    if (h->since < 0.0f)
    {
        h->since = t;
    }
    if (((t - h->since) + HOLD_EPS_S) < hold_s)
    {
        return false;
    }
    if ((t - h->last_fire) < RULES_REFRACTORY_S)
    {
        return false;
    }
    h->last_fire = t;
    h->since = -1.0f;
    return true;
}

static float norm3(const float v[3])
{
    return sqrtf((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
}

static bool normalize3(float v[3])
{
    float n = norm3(v);

    if (n < 1e-6f)
    {
        return false;
    }
    v[0] /= n; v[1] /= n; v[2] /= n;
    return true;
}

static void cross3(const float a[3], const float b[3], float out[3])
{
    out[0] = (a[1] * b[2]) - (a[2] * b[1]);
    out[1] = (a[2] * b[0]) - (a[0] * b[2]);
    out[2] = (a[0] * b[1]) - (a[1] * b[0]);
}

static float dot3(const float a[3], const float b[3])
{
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

static float leak(float sum, float rate, float dt)
{
    return (sum + (rate * dt)) * expf(-dt / RULES_LEAK_TAU_S);
}

/* ------------------------------------------------------------------- dos */

void rules_back_reset(rules_back_t *s, float dt)
{
    *s = (rules_back_t){ 0 };
    s->dt = dt;
    s->alpha = lp_alpha(dt);
    s->last_brake = -1000.0f;
    hold_reset(&s->otb);
    hold_reset(&s->low_reduced);
    hold_reset(&s->low_very);
}

uint8_t rules_back_step(rules_back_t *s, const int16_t acc_mg[3], const int16_t gyro_raw[3])
{
    static const float y_axis[3] = { 0.0f, 1.0f, 0.0f };
    float acc[3], gyro[3], n, a_hat[3], w[3], d[3];
    uint8_t fired = 0u;
    bool same_sense;

    for (int k = 0; k < 3; k++)
    {
        acc[k] = (float)acc_mg[k] / 1000.0f;
        gyro[k] = (float)gyro_raw[k] * RULES_GYRO_DPS_PER_LSB;
    }
    n = norm3(acc);

    if (!s->init)
    {
        for (int k = 0; k < 3; k++) { s->acc[k] = acc[k]; s->gyro[k] = gyro[k]; s->up[k] = acc[k]; }
        s->norm = n;
        if (!normalize3(s->up))
        {
            s->up[0] = 1.0f; s->up[1] = 0.0f; s->up[2] = 0.0f;
        }
        s->init = true;
    }
    else
    {
        s->t += s->dt;
        for (int k = 0; k < 3; k++)
        {
            s->acc[k] += s->alpha * (acc[k] - s->acc[k]);
            s->gyro[k] += s->alpha * (gyro[k] - s->gyro[k]);
        }
        s->norm += s->alpha * (n - s->norm);

        /* Verticale : up += up x w dt, puis recalage vers acc/|acc| quand
         * la norme est proche de 1 g. */
        for (int k = 0; k < 3; k++) { w[k] = s->gyro[k] * DEG2RAD; }
        cross3(s->up, w, d);
        for (int k = 0; k < 3; k++) { s->up[k] += d[k] * s->dt; }
        (void)normalize3(s->up);
        {
            float an = norm3(s->acc);

            if ((fabsf(an - 1.0f) < BACK_UP_FIX_BAND_G) && (an > 1e-3f))
            {
                for (int k = 0; k < 3; k++)
                {
                    a_hat[k] = s->acc[k] / an;
                    s->up[k] += BACK_UP_FIX_GAIN * s->dt * (a_hat[k] - s->up[k]);
                }
                (void)normalize3(s->up);
            }
        }
    }

    /* Avant = Y x up ; repli sur -Z quand le boîtier est couché sur le côté. */
    cross3(y_axis, s->up, s->fwd);
    if ((norm3(s->fwd) < BACK_FWD_MIN) || !normalize3(s->fwd))
    {
        s->fwd[0] = 0.0f; s->fwd[1] = 0.0f; s->fwd[2] = -1.0f;
    }

    s->roll = dot3(s->gyro, s->fwd);
    s->pitch = s->gyro[1];
    s->lng = dot3(s->acc, s->fwd);
    s->roll_cum = leak(s->roll_cum, s->roll, s->dt);
    s->pitch_cum = leak(s->pitch_cum, s->pitch, s->dt);

    if (s->lng < BACK_BRAKE_G)
    {
        s->last_brake = s->t;
    }

    /* 1. OTB */
    if (hold_step(&s->otb,
                  ((s->t - s->last_brake) <= BACK_BRAKE_WINDOW_S) &&
                  (s->pitch > BACK_OTB_PITCH_DPS) && (s->pitch_cum > BACK_OTB_PITCH_CUM_DEG),
                  s->t, BACK_OTB_HOLD_S))
    {
        fired |= RULE_BACK_OTB;
    }

    /* Roulis fort et cumul dans le même sens, à droite ou à gauche. */
    same_sense = ((s->roll > BACK_ROLL_DPS) && (s->roll_cum > BACK_ROLL_CUM_DEG)) ||
                 ((s->roll < -BACK_ROLL_DPS) && (s->roll_cum < -BACK_ROLL_CUM_DEG));

    /* 2. Low side, appui réduit : la norme est tenue 210 ms, le roulis est
     * vu au moment où elle l'est. */
    if (s->norm < BACK_LOW_REDUCED_G)
    {
        if (s->low_reduced.since < 0.0f)
        {
            s->low_reduced.since = s->t;
        }
        if (same_sense && (((s->t - s->low_reduced.since) + HOLD_EPS_S) >= BACK_LOW_REDUCED_HOLD_S) &&
            ((s->t - s->low_reduced.last_fire) >= RULES_REFRACTORY_S))
        {
            s->low_reduced.last_fire = s->t;
            s->low_reduced.since = -1.0f;
            fired |= RULE_BACK_LOW_REDUCED;
        }
    }
    else
    {
        s->low_reduced.since = -1.0f;
    }

    /* 3. Low side, appui très faible : tout tenu 80 ms. */
    if (hold_step(&s->low_very, (s->norm < BACK_LOW_VERY_G) && same_sense, s->t, BACK_LOW_VERY_HOLD_S))
    {
        fired |= RULE_BACK_LOW_VERY;
    }

    return fired;
}

/* --------------------------------------------------------------- potence */

void rules_stem_reset(rules_stem_t *s, float dt)
{
    *s = (rules_stem_t){ 0 };
    s->dt = dt;
    s->alpha = lp_alpha(dt);
    hold_reset(&s->otb);
}

uint8_t rules_stem_step(rules_stem_t *s, const int16_t acc_mg[3], const int16_t gyro_raw[3])
{
    float gy = (float)gyro_raw[1] * RULES_GYRO_DPS_PER_LSB;

    (void)acc_mg;
    if (!s->init)
    {
        s->gy = gy;
        s->init = true;
    }
    else
    {
        s->t += s->dt;
        s->gy += s->alpha * (gy - s->gy);
    }
    s->gy_cum = leak(s->gy_cum, s->gy, s->dt);

    return hold_step(&s->otb, (s->gy > STEM_OTB_DPS) && (s->gy_cum > STEM_OTB_CUM_DEG),
                     s->t, STEM_OTB_HOLD_S) ? RULE_STEM_OTB : 0u;
}
