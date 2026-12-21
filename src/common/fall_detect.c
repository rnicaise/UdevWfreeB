#include "fall_detect.h"

#include <math.h>
#include <string.h>

/* Signal chain: values of the simulation the thresholds were tuned on. */
#define FALL_FILTER_HZ         15.0f  /* low-pass cut-off */
#define FALL_ANGLE_MEMORY_S    1.0f   /* memory of the recent-rotation angles */
#define FALL_UP_ACC_WINDOW_G   0.25f  /* accelerometer trusted within this of 1 g... */
#define FALL_UP_ACC_GAIN_PER_S 0.5f   /* ...and followed at this rate (2 s) */
#define FALL_WARMUP_MS         100.0f /* rules ignored while the filters settle */
/* Samples further apart than this restart the signal chain: the rotation in
 * between is unknown. */
#define FALL_MAX_DT_US         20000u

/* Rule 1, OTB */
#define FALL_OTB_DECEL_G         0.9f
#define FALL_OTB_DECEL_MEMORY_MS 600.0f
#define FALL_OTB_PITCH_DEG       26.0f
#define FALL_OTB_PITCH_DPS       88.0f
#define FALL_OTB_HOLD_MS         5.0f
/* Rule 2, low side with reduced support */
#define FALL_DROP_ACC_G          0.78f
#define FALL_DROP_HOLD_MS        210.0f
#define FALL_DROP_ROLL_DEG       5.0f
#define FALL_DROP_ROLL_DPS       26.0f
/* Rule 3, low side with very low support */
#define FALL_LOW_ACC_G           0.39f
#define FALL_LOW_ROLL_DEG        5.0f
#define FALL_LOW_ROLL_DPS        26.0f
#define FALL_LOW_HOLD_MS         80.0f

#define FALL_AGE_NONE_MS 1.0e6f /* deceleration memory: never happened */
#define FALL_TWO_PI      6.28318531f
#define FALL_DEG_TO_RAD  0.0174532925f

/* Body frame of the signal chain: X forward (belly), Y left, Z up (spine). */
typedef struct
{
    bool  started;
    float up[3];        /* estimated vertical, unit vector */
    float gyro_lp[3];   /* filtered rotation rate, deg/s */
    float acc_lp[3];    /* filtered acceleration, g */
    float acc_norm_lp;  /* filtered total acceleration, g */
    float roll_sum;     /* recent roll, deg */
    float pitch_sum;    /* recent forward tip, deg */
    float age_ms;       /* time since the restart, stops at the warm-up */
    float decel_age_ms; /* time since the deceleration was last above its threshold */
    float otb_hold_ms;
    float drop_hold_ms;
    float low_hold_ms;
} fall_state_t;

static fall_state_t fall_state;
/* Mounting: body axis i (0 forward, 1 left, 2 up) = sign * sensor axis. */
static uint8_t fall_mount_axis[3];
static int8_t fall_mount_sign[3];

/* Unit vector, or zero when the vector is too small to have a direction. */
static void fall_normalize(float v[3])
{
    float norm = sqrtf((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
    float scale = (norm > 1.0e-5f) ? (1.0f / norm) : 0.0f;

    v[0] *= scale;
    v[1] *= scale;
    v[2] *= scale;
}

void fall_detect_invalidate(void)
{
    memset(&fall_state, 0, sizeof(fall_state));
    fall_state.acc_norm_lp = 1.0f;
    fall_state.decel_age_ms = FALL_AGE_NONE_MS;
}

bool fall_detect_reset(uint8_t left_axis, uint8_t up_axis)
{
    int8_t left[3] = { 0, 0, 0 };
    int8_t up[3] = { 0, 0, 0 };
    int8_t forward[3];

    if ((left_axis >= FALL_AXIS_COUNT) || (up_axis >= FALL_AXIS_COUNT) ||
        ((left_axis >> 1) == (up_axis >> 1)))
    {
        return false;
    }

    left[left_axis >> 1] = ((left_axis & 1u) != 0u) ? -1 : 1;
    up[up_axis >> 1] = ((up_axis & 1u) != 0u) ? -1 : 1;
    /* Right-handed frame: forward = left x up. */
    forward[0] = (int8_t)((left[1] * up[2]) - (left[2] * up[1]));
    forward[1] = (int8_t)((left[2] * up[0]) - (left[0] * up[2]));
    forward[2] = (int8_t)((left[0] * up[1]) - (left[1] * up[0]));

    for (uint8_t i = 0u; i < 3u; i++)
    {
        if (forward[i] != 0)
        {
            fall_mount_axis[0] = i;
            fall_mount_sign[0] = forward[i];
        }
        if (left[i] != 0)
        {
            fall_mount_axis[1] = i;
            fall_mount_sign[1] = left[i];
        }
        if (up[i] != 0)
        {
            fall_mount_axis[2] = i;
            fall_mount_sign[2] = up[i];
        }
    }

    fall_detect_invalidate();
    return true;
}

uint8_t fall_detect_step(uint32_t dt_us, const int16_t accel_mg[3], const int32_t gyro_mdps[3])
{
    fall_state_t *s = &fall_state;
    float acc[3];
    float acc_dir[3];
    float gyro[3];
    float forward[3];
    float acc_norm;
    float dt;
    float ms;
    float alpha;
    float leak;
    float roll;
    float pitch;
    float decel;
    float roll_abs;
    float roll_sum_same;

    /* Sensor frame to body frame, in g and deg/s. */
    for (uint32_t i = 0u; i < 3u; i++)
    {
        acc[i] = (float)fall_mount_sign[i] * (float)accel_mg[fall_mount_axis[i]] * 0.001f;
        gyro[i] = (float)fall_mount_sign[i] * (float)gyro_mdps[fall_mount_axis[i]] * 0.001f;
        acc_dir[i] = acc[i];
    }
    acc_norm = sqrtf((acc[0] * acc[0]) + (acc[1] * acc[1]) + (acc[2] * acc[2]));
    fall_normalize(acc_dir);

    if (dt_us > FALL_MAX_DT_US)
    {
        fall_detect_invalidate();
    }
    if (!s->started)
    {
        /* First sample: it gives the vertical. */
        s->started = true;
        for (uint32_t i = 0u; i < 3u; i++)
        {
            s->up[i] = acc_dir[i];
            s->acc_lp[i] = acc[i];
        }
        return FALL_RULE_NONE;
    }
    if (dt_us == 0u)
    {
        return FALL_RULE_NONE;
    }

    dt = (float)dt_us * 1.0e-6f;
    ms = (float)dt_us * 1.0e-3f;

    alpha = 1.0f - expf(-FALL_TWO_PI * FALL_FILTER_HZ * dt);
    for (uint32_t i = 0u; i < 3u; i++)
    {
        s->gyro_lp[i] += (gyro[i] - s->gyro_lp[i]) * alpha;
        s->acc_lp[i] += (acc[i] - s->acc_lp[i]) * alpha;
    }
    s->acc_norm_lp += (acc_norm - s->acc_norm_lp) * alpha;

    /* Vertical: a direction fixed in the world moves as (up x rate) in the
     * body frame; then a slow pull toward the accelerometer near 1 g. */
    {
        const float w[3] = { gyro[0] * FALL_DEG_TO_RAD, gyro[1] * FALL_DEG_TO_RAD, gyro[2] * FALL_DEG_TO_RAD };
        const float d[3] = {
            (s->up[1] * w[2]) - (s->up[2] * w[1]),
            (s->up[2] * w[0]) - (s->up[0] * w[2]),
            (s->up[0] * w[1]) - (s->up[1] * w[0])
        };
        for (uint32_t i = 0u; i < 3u; i++)
        {
            s->up[i] += d[i] * dt;
        }
    }
    if (fabsf(s->acc_norm_lp - 1.0f) < FALL_UP_ACC_WINDOW_G)
    {
        for (uint32_t i = 0u; i < 3u; i++)
        {
            s->up[i] += (acc_dir[i] - s->up[i]) * (FALL_UP_ACC_GAIN_PER_S * dt);
        }
    }
    fall_normalize(s->up);

    /* Forward horizontal axis = left x up = (0, 1, 0) x up. When the left
     * axis is nearly vertical it has no direction: use the body forward axis. */
    forward[0] = s->up[2];
    forward[1] = 0.0f;
    forward[2] = -s->up[0];
    if (((forward[0] * forward[0]) + (forward[2] * forward[2])) > 0.02f)
    {
        fall_normalize(forward);
    }
    else
    {
        forward[0] = 1.0f;
        forward[2] = 0.0f;
    }

    roll = (s->gyro_lp[0] * forward[0]) + (s->gyro_lp[2] * forward[2]);
    pitch = s->gyro_lp[1];
    decel = (s->acc_lp[0] * forward[0]) + (s->acc_lp[2] * forward[2]);

    leak = expf(-dt / FALL_ANGLE_MEMORY_S);
    s->roll_sum = (s->roll_sum + (roll * dt)) * leak;
    s->pitch_sum = (s->pitch_sum + (pitch * dt)) * leak;

    if (s->age_ms < FALL_WARMUP_MS)
    {
        s->age_ms += ms;
        if (s->age_ms < FALL_WARMUP_MS)
        {
            return FALL_RULE_NONE;
        }
    }

    /* Rule 1: a hard deceleration in the last 600 ms, then the forward tip. */
    if (decel < -FALL_OTB_DECEL_G)
    {
        s->decel_age_ms = 0.0f;
    }
    else if (s->decel_age_ms < FALL_AGE_NONE_MS)
    {
        s->decel_age_ms += ms;
    }
    s->otb_hold_ms = ((s->decel_age_ms <= FALL_OTB_DECEL_MEMORY_MS) &&
                      (pitch > FALL_OTB_PITCH_DPS) && (s->pitch_sum > FALL_OTB_PITCH_DEG))
                     ? (s->otb_hold_ms + ms) : 0.0f;
    if (s->otb_hold_ms >= FALL_OTB_HOLD_MS)
    {
        return 1u;
    }

    /* Rules 2 and 3: the roll angle only counts in the direction of the roll rate. */
    roll_abs = fabsf(roll);
    roll_sum_same = (roll < 0.0f) ? -s->roll_sum : s->roll_sum;

    s->drop_hold_ms = (s->acc_norm_lp < FALL_DROP_ACC_G) ? (s->drop_hold_ms + ms) : 0.0f;
    if ((s->drop_hold_ms >= FALL_DROP_HOLD_MS) &&
        (roll_abs > FALL_DROP_ROLL_DPS) && (roll_sum_same > FALL_DROP_ROLL_DEG))
    {
        return 2u;
    }

    s->low_hold_ms = ((s->acc_norm_lp < FALL_LOW_ACC_G) &&
                      (roll_abs > FALL_LOW_ROLL_DPS) && (roll_sum_same > FALL_LOW_ROLL_DEG))
                     ? (s->low_hold_ms + ms) : 0.0f;
    if (s->low_hold_ms >= FALL_LOW_HOLD_MS)
    {
        return 3u;
    }

    return FALL_RULE_NONE;
}
