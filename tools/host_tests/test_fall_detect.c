/* Host test of the vest fall logic (src/common/fall_detect.c).
 *
 * A rigid body is moved in a world frame (x forward, y left, z up); its IMU
 * readings are computed from the motion, converted to the sensor frame of a
 * given mounting, quantised like the firmware inputs and fed to the module.
 * The firing time is compared with a reference that applies the written
 * definition of the rules, in continuous time, directly to the world-frame
 * quantities (no attitude estimation, no sampling). */
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fall_detect.h"

#define PI  3.14159265358979323846
#define D2R (PI / 180.0)

/* --- saddle-box command block, extracted verbatim from main_initiator.c --- */
#define POLL_MSG_FIRE_VEST_DISARM 4u
#define POLL_MSG_FIRE_VEST_ARM    0x40u
static uint8_t fire_request_frames_remaining;
static uint8_t fire_request_code;
static const char *last_log;
static void app_log_write(const char *line) { last_log = line; }
#include "vest_axis.inc"
static bool vest_cmd(const char *cmd)
{
#include "vest_cmd.inc"
    return false;
}

/* --- scenarios ------------------------------------------------------------ */
typedef struct
{
    double roll, pitch, yaw; /* deg/s about the world x, y, z axes */
    double f[3];             /* specific force in g, world frame (rest = 0,0,1) */
} motion_t;
typedef void (*scenario_fn)(double t, motion_t *m);

static bool in(double t, double a, double b) { return (t >= a) && (t < b); }
static void rest(motion_t *m) { memset(m, 0, sizeof(*m)); m->f[2] = 1.0; }

static void scn_rest(double t, motion_t *m) { (void)t; rest(m); }
/* Hard braking, then the forward tip starts before the braking ends. */
static void scn_otb(double t, motion_t *m)
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = -1.3;
    if (in(t, 1.1, 1.5)) m->pitch = 200.0;
}
static void scn_otb_weak(double t, motion_t *m) /* 0.8 g is not enough */
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = -0.8;
    if (in(t, 1.1, 1.5)) m->pitch = 200.0;
}
static void scn_otb_in_time(double t, motion_t *m) /* tip ~0.55 s after the braking */
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = -1.3;
    if (in(t, 1.55, 1.95)) m->pitch = 200.0;
}
static void scn_otb_too_late(double t, motion_t *m) /* tip ~0.65 s after the braking */
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = -1.3;
    if (in(t, 1.65, 2.05)) m->pitch = 200.0;
}
static void scn_otb_backward(double t, motion_t *m)
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = -1.3;
    if (in(t, 1.1, 1.5)) m->pitch = -200.0;
}
static void scn_accel_then_tip(double t, motion_t *m) /* acceleration, not braking */
{
    rest(m);
    if (in(t, 1.0, 1.15)) m->f[0] = 1.3;
    if (in(t, 1.1, 1.5)) m->pitch = 200.0;
}
static void scn_tip_only(double t, motion_t *m) /* bending forward fast, no braking */
{
    rest(m);
    if (in(t, 1.0, 1.4)) m->pitch = 200.0;
}
static void scn_brake_only(double t, motion_t *m)
{
    rest(m);
    if (in(t, 1.0, 1.5)) m->f[0] = -1.3;
}
static void scn_low3(double t, motion_t *m) /* very low support + fast roll */
{
    rest(m);
    if (t >= 1.0) m->f[2] = 0.2;
    if (in(t, 1.0, 1.4)) m->roll = 100.0;
}
static void scn_low2(double t, motion_t *m) /* reduced support, roll comes later */
{
    rest(m);
    if (t >= 1.0) m->f[2] = 0.6;
    if (in(t, 1.5, 2.0)) m->roll = 40.0;
}
static void scn_low2_together(double t, motion_t *m)
{
    rest(m);
    if (t >= 1.0) m->f[2] = 0.6;
    if (in(t, 1.0, 1.6)) m->roll = -40.0;
}
static void scn_low2_interrupted(double t, motion_t *m) /* support comes back for 30 ms */
{
    rest(m);
    if ((t >= 1.0) && !in(t, 1.15, 1.18)) m->f[2] = 0.6;
    if (in(t, 1.0, 1.6)) m->roll = 40.0;
}
static void scn_roll_normal_g(double t, motion_t *m) /* leaning into turns, 1 g */
{
    rest(m);
    m->roll = 60.0 * sin(2.0 * PI * 1.5 * t);
}
static void scn_low_g_no_roll(double t, motion_t *m) /* a jump */
{
    rest(m);
    if (in(t, 1.0, 1.6)) m->f[2] = 0.05;
}
/* Roll about the horizontal forward axis with the back leaning: the sensor's
 * own forward axis only sees 32 * cos(45) = 22.6 deg/s, below the threshold. */
static void scn_horizontal_roll(double t, motion_t *m)
{
    rest(m);
    if (t >= 1.0) m->f[2] = 0.2;
    if (in(t, 1.0, 1.6)) m->roll = 32.0;
}
/* Turning about the vertical with the back leaning: the sensor's own forward
 * axis sees 100 * sin(45) = 71 deg/s, but there is no roll. */
static void scn_yaw_leaning(double t, motion_t *m)
{
    rest(m);
    if (t >= 1.0) m->f[2] = 0.2;
    if (in(t, 1.0, 2.0)) m->yaw = 100.0;
}
/* Roll one way at 1 g, then support is lost while rolling back: rate and
 * recent angle have opposite directions until the angle changes sign. */
static void scn_reverse(double t, motion_t *m)
{
    rest(m);
    if (in(t, 1.0, 1.5)) m->roll = 100.0;
    if (t >= 1.5) m->f[2] = 0.2;
    if (in(t, 1.5, 2.6)) m->roll = -40.0;
}
static void scn_from_start(double t, motion_t *m) /* conditions already true at restart */
{
    (void)t;
    rest(m);
    m->f[2] = 0.2;
    m->roll = 100.0;
}

/* --- rigid body ----------------------------------------------------------- */
static void mat_mul(const double a[9], const double b[9], double out[9])
{
    double r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r[3 * i + j] = a[3 * i] * b[j] + a[3 * i + 1] * b[3 + j] + a[3 * i + 2] * b[6 + j];
    memcpy(out, r, sizeof(r));
}

/* Rotation matrix of the rotation vector w (rad). */
static void rot_exp(const double w[3], double out[9])
{
    double angle = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    double k[3] = { 0, 0, 0 };
    double c = cos(angle), s = sin(angle), v = 1.0 - c;
    if (angle > 1e-12) { k[0] = w[0] / angle; k[1] = w[1] / angle; k[2] = w[2] / angle; }
    out[0] = c + k[0] * k[0] * v;        out[1] = k[0] * k[1] * v - k[2] * s; out[2] = k[0] * k[2] * v + k[1] * s;
    out[3] = k[1] * k[0] * v + k[2] * s; out[4] = c + k[1] * k[1] * v;        out[5] = k[1] * k[2] * v - k[0] * s;
    out[6] = k[2] * k[0] * v - k[1] * s; out[7] = k[2] * k[1] * v + k[0] * s; out[8] = c + k[2] * k[2] * v;
}

/* World vector to body frame: R is body -> world. */
static void to_body(const double R[9], const double w[3], double b[3])
{
    for (int i = 0; i < 3; i++) b[i] = R[i] * w[0] + R[3 + i] * w[1] + R[6 + i] * w[2];
}

/* Body vector (x forward, y left, z up) to the sensor frame of a mounting,
 * computed without the module's own cross product: the missing sensor axis
 * gets the sign that makes the sensor frame right-handed. */
static void to_sensor(uint8_t left, uint8_t up, const double body[3], double sensor[3])
{
    int la = left >> 1, ua = up >> 1, fa = 3 - la - ua;
    double e[3][3] = { { 0 } }; /* sensor axes in body coordinates */
    double det;
    e[la][1] = (left & 1) ? -1.0 : 1.0;
    e[ua][2] = (up & 1) ? -1.0 : 1.0;
    e[fa][0] = 1.0;
    det = e[0][0] * (e[1][1] * e[2][2] - e[1][2] * e[2][1])
        - e[0][1] * (e[1][0] * e[2][2] - e[1][2] * e[2][0])
        + e[0][2] * (e[1][0] * e[2][1] - e[1][1] * e[2][0]);
    if (det < 0) e[fa][0] = -1.0;
    for (int i = 0; i < 3; i++) sensor[i] = e[i][0] * body[0] + e[i][1] * body[1] + e[i][2] * body[2];
}

typedef struct { double t; int rule; } fire_t;

/* One optional irregularity in the sampling. */
static int gap_at_sample = -1;
static uint32_t gap_dt_us;

#define SUB_US 50u

static fire_t run_module(scenario_fn scn, double lean_deg, uint8_t data_left, uint8_t data_up,
                         uint8_t cfg_left, uint8_t cfg_up,
                         const uint32_t *pattern, int n_pattern, double duration)
{
    const double lean[3] = { 0.0, lean_deg * D2R, 0.0 }; /* back leaning forward */
    double R[9];
    uint64_t t_us = 0;
    uint32_t dt_us = pattern[0];
    fire_t out = { -1.0, 0 };

    rot_exp(lean, R);
    assert(fall_detect_reset(cfg_left, cfg_up));

    for (int k = 0; (double)t_us * 1e-6 <= duration; k++)
    {
        motion_t m;
        double w_world[3], w_body[3], f_body[3], w_sensor[3], f_sensor[3];
        int16_t acc_mg[3];
        int32_t gyr_mdps[3];
        uint8_t rule;

        scn((double)t_us * 1e-6, &m);
        w_world[0] = m.roll; w_world[1] = m.pitch; w_world[2] = m.yaw;
        to_body(R, w_world, w_body);
        to_body(R, m.f, f_body);
        to_sensor(data_left, data_up, w_body, w_sensor);
        to_sensor(data_left, data_up, f_body, f_sensor);
        for (int i = 0; i < 3; i++)
        {
            acc_mg[i] = (int16_t)lround(f_sensor[i] * 1000.0);
            gyr_mdps[i] = (int32_t)lround(w_sensor[i] * 1000.0);
        }

        rule = fall_detect_step(dt_us, acc_mg, gyr_mdps);
        if (rule != FALL_RULE_NONE)
        {
            out.t = (double)t_us * 1e-6;
            out.rule = rule;
            return out;
        }

        dt_us = (k == gap_at_sample) ? gap_dt_us : pattern[k % n_pattern];
        for (uint32_t s = 0; s < dt_us; s += SUB_US)
        {
            double step[3], E[9];
            scn((double)t_us * 1e-6, &m);
            step[0] = m.roll * D2R * SUB_US * 1e-6;
            step[1] = m.pitch * D2R * SUB_US * 1e-6;
            step[2] = m.yaw * D2R * SUB_US * 1e-6;
            rot_exp(step, E);
            mat_mul(E, R, R); /* rates are given about the world axes */
            t_us += SUB_US;
        }
    }
    return out;
}

/* The rules as written, in continuous time, on the world-frame quantities.
 * Valid for the scenarios above (no heading change while rolling or tipping):
 * roll = rate about world x, forward tip = rate about world y, deceleration
 * = specific force along world x. */
static fire_t run_reference(scenario_fn scn, double duration)
{
    const double h = 1e-5, a = 2.0 * PI * 15.0, k = 1.0 - exp(-a * h);
    double roll_f = 0, pitch_f = 0, acc_f = 1, decel_f, roll_sum = 0, pitch_sum = 0;
    double decel_age = 1e9, otb = 0, drop = 0, low = 0;
    fire_t out = { -1.0, 0 };
    motion_t m;

    scn(0.0, &m);
    decel_f = m.f[0];
    for (double t = 0.0; t <= duration; t += h)
    {
        double roll_abs, sum_same;
        scn(t, &m);
        roll_f += (m.roll - roll_f) * k;
        pitch_f += (m.pitch - pitch_f) * k;
        acc_f += (sqrt(m.f[0] * m.f[0] + m.f[1] * m.f[1] + m.f[2] * m.f[2]) - acc_f) * k;
        decel_f += (m.f[0] - decel_f) * k;
        roll_sum += (roll_f - roll_sum / 1.0) * h;
        pitch_sum += (pitch_f - pitch_sum / 1.0) * h;
        if (t < 0.1) continue;

        decel_age = (decel_f < -0.9) ? 0.0 : decel_age + h;
        otb = ((decel_age <= 0.6) && (pitch_f > 88.0) && (pitch_sum > 26.0)) ? otb + h : 0.0;
        if (otb >= 0.005) { out.t = t; out.rule = 1; return out; }

        roll_abs = fabs(roll_f);
        sum_same = (roll_f < 0) ? -roll_sum : roll_sum;
        drop = (acc_f < 0.78) ? drop + h : 0.0;
        if ((drop >= 0.210) && (roll_abs > 26.0) && (sum_same > 5.0)) { out.t = t; out.rule = 2; return out; }
        low = ((acc_f < 0.39) && (roll_abs > 26.0) && (sum_same > 5.0)) ? low + h : 0.0;
        if (low >= 0.080) { out.t = t; out.rule = 3; return out; }
    }
    return out;
}

/* --- checks --------------------------------------------------------------- */
#define LEFT FALL_AXIS_POS_Y
#define UP   FALL_AXIS_POS_Z

static const uint32_t P_1K[] = { 1000 };
static const uint32_t P_500[] = { 2000 };
static const uint32_t P_400[] = { 2500 };
static const uint32_t P_MIX[] = { 2000, 2500 };
static const uint32_t P_VEST[] = { 2500, 2500, 3500, 2000, 2000 };

static double worst_gap_ms;

/* Module at one sampling pattern against the reference. */
static fire_t check(const char *name, scenario_fn scn, double lean, const uint32_t *pattern, int n,
                    double duration, bool same_rule)
{
    fire_t ref = run_reference(scn, duration);
    fire_t mod = run_module(scn, lean, LEFT, UP, LEFT, UP, pattern, n, duration);
    uint32_t dt_max = 0;
    for (int i = 0; i < n; i++) if (pattern[i] > dt_max) dt_max = pattern[i];

    if ((ref.rule == 0) != (mod.rule == 0))
    {
        printf("FAIL %s: reference rule %d at %.4f, module rule %d at %.4f\n", name, ref.rule, ref.t, mod.rule, mod.t);
        assert(0);
    }
    if (ref.rule != 0)
    {
        double gap_ms = (mod.t - ref.t) * 1000.0;
        if (fabs(gap_ms) > (dt_max * 1e-3 + 3.0) || (same_rule && (mod.rule != ref.rule)))
        {
            printf("FAIL %s: reference rule %d at %.4f, module rule %d at %.4f\n", name, ref.rule, ref.t, mod.rule, mod.t);
            assert(0);
        }
        if (fabs(gap_ms) > worst_gap_ms) worst_gap_ms = fabs(gap_ms);
    }
    return mod;
}

static void check_all_rates(const char *name, scenario_fn scn, double lean, double duration, bool same_rule)
{
    check(name, scn, lean, P_1K, 1, duration, same_rule);
    check(name, scn, lean, P_500, 1, duration, same_rule);
    check(name, scn, lean, P_400, 1, duration, same_rule);
    check(name, scn, lean, P_MIX, 2, duration, same_rule);
    check(name, scn, lean, P_VEST, 5, duration, same_rule);
}

static void expect_ref(scenario_fn scn, double duration, int rule, double t, double tol)
{
    fire_t ref = run_reference(scn, duration);
    if ((ref.rule != rule) || ((rule != 0) && (fabs(ref.t - t) > tol)))
    {
        printf("FAIL reference: rule %d at %.4f, expected rule %d at %.4f\n", ref.rule, ref.t, rule, t);
        assert(0);
    }
}

int main(void)
{
    fire_t f;

    /* The reference itself against values derived by hand from the rules. */
    expect_ref(scn_otb, 3.0, 1, 1.256, 0.006);           /* tip angle 26 deg ~151 ms after 1.1 s, + 5 ms */
    expect_ref(scn_low3, 3.0, 3, 1.142, 0.006);          /* roll 5 deg at ~62 ms, + 80 ms */
    expect_ref(scn_low2_together, 3.0, 2, 1.2185, 0.004); /* below 0.78 g at 8.5 ms, + 210 ms */
    expect_ref(scn_from_start, 3.0, 3, 0.180, 0.004);    /* 100 ms warm-up + 80 ms */
    expect_ref(scn_otb_too_late, 3.0, 0, 0, 0);
    expect_ref(scn_otb_in_time, 3.0, 1, 1.706, 0.006);

    /* Each rule fires when and only when the reference says so, at the
     * simulation rate, at the vest rates and with irregular sampling. */
    check_all_rates("otb", scn_otb, 40, 3.0, true);
    check_all_rates("otb upright", scn_otb, 0, 3.0, true);
    check_all_rates("otb in time", scn_otb_in_time, 40, 3.0, true);
    check_all_rates("otb too late", scn_otb_too_late, 40, 3.0, true);
    check_all_rates("otb weak", scn_otb_weak, 40, 3.0, true);
    check_all_rates("otb backward", scn_otb_backward, 40, 3.0, true);
    check_all_rates("accel then tip", scn_accel_then_tip, 40, 3.0, true);
    check_all_rates("tip only", scn_tip_only, 40, 3.0, true);
    check_all_rates("brake only", scn_brake_only, 40, 3.0, true);
    check_all_rates("low3", scn_low3, 40, 3.0, true);
    check_all_rates("low2", scn_low2, 40, 3.0, true);
    check_all_rates("low2 together", scn_low2_together, 40, 3.0, true);
    check_all_rates("low2 interrupted", scn_low2_interrupted, 40, 3.0, true);
    check_all_rates("roll at 1 g", scn_roll_normal_g, 40, 10.0, true);
    check_all_rates("low g, no roll", scn_low_g_no_roll, 40, 3.0, true);
    check_all_rates("horizontal roll", scn_horizontal_roll, 45, 3.0, false);
    check_all_rates("yaw leaning", scn_yaw_leaning, 45, 3.0, true);
    check_all_rates("reverse", scn_reverse, 40, 4.0, false);
    check_all_rates("from start", scn_from_start, 40, 1.0, true);
    check_all_rates("rest", scn_rest, 40, 20.0, true);
    check_all_rates("rest upright", scn_rest, 0, 20.0, true);

    /* What the tests above must have exercised. */
    assert(run_reference(scn_horizontal_roll, 3.0).rule != 0);
    assert(run_reference(scn_yaw_leaning, 3.0).rule == 0);
    f = run_module(scn_reverse, 40, LEFT, UP, LEFT, UP, P_1K, 1, 4.0);
    assert(f.rule != 0 && f.t > 1.9); /* not while angle and rate disagree */

    /* Every possible mounting gives the same result at the same sample. */
    {
        fire_t otb = run_module(scn_otb, 40, LEFT, UP, LEFT, UP, P_1K, 1, 3.0);
        fire_t low3 = run_module(scn_low3, 40, LEFT, UP, LEFT, UP, P_1K, 1, 3.0);
        fire_t low2 = run_module(scn_low2, 40, LEFT, UP, LEFT, UP, P_1K, 1, 3.0);
        int valid = 0;
        for (uint8_t l = 0; l < 8; l++)
        {
            for (uint8_t u = 0; u < 8; u++)
            {
                bool ok = (l < 6) && (u < 6) && ((l >> 1) != (u >> 1));
                assert(fall_detect_reset(l, u) == ok);
                if (!ok) continue;
                valid++;
                f = run_module(scn_otb, 40, l, u, l, u, P_1K, 1, 3.0);
                assert(f.rule == 1 && f.t == otb.t);
                f = run_module(scn_low3, 40, l, u, l, u, P_1K, 1, 3.0);
                assert(f.rule == 3 && f.t == low3.t);
                f = run_module(scn_low2, 40, l, u, l, u, P_1K, 1, 3.0);
                assert(f.rule == 2 && f.t == low2.t);
            }
        }
        assert(valid == 24);
        assert(otb.rule == 1 && low3.rule == 3 && low2.rule == 2);
    }

    /* A wrong mounting breaks rule 1: left axis declared the wrong way round
     * (forward tip and deceleration both change sign). */
    f = run_module(scn_otb, 40, LEFT, UP, FALL_AXIS_NEG_Y, UP, P_1K, 1, 3.0);
    assert(f.rule == 0);
    f = run_module(scn_accel_then_tip, 40, LEFT, UP, FALL_AXIS_NEG_Y, UP, P_1K, 1, 3.0);
    assert(f.rule == 0); /* the tip is seen backward */

    /* A 20 ms hole in the samples is accepted, a longer one restarts
     * everything: 100 ms warm-up, then the 210 ms again. */
    gap_at_sample = 1100; gap_dt_us = 20000;
    f = run_module(scn_low2_together, 40, LEFT, UP, LEFT, UP, P_1K, 1, 3.0);
    assert(f.rule == 2 && fabs(f.t - 1.2185) < 0.023);
    gap_at_sample = 1100; gap_dt_us = 20050;
    f = run_module(scn_low2_together, 40, LEFT, UP, LEFT, UP, P_1K, 1, 3.0);
    assert(f.rule == 2 && f.t > 1.42 && f.t < 1.44);
    gap_at_sample = -1;

    /* A missing sample restarts everything too. */
    {
        const int16_t acc[3] = { 0, 0, 200 };
        const int32_t gyr[3] = { 100000, 0, 0 };
        uint8_t rule = 0;
        int n = 0;
        assert(fall_detect_reset(LEFT, UP));
        for (int i = 0; i < 150; i++) assert(fall_detect_step(1000, acc, gyr) == FALL_RULE_NONE);
        fall_detect_invalidate();
        for (n = 0; n < 1000 && rule == 0; n++) rule = fall_detect_step(1000, acc, gyr);
        assert(rule == 3 && n >= 180 && n <= 183);
        /* A zero time step changes nothing. */
        assert(fall_detect_reset(LEFT, UP));
        for (int i = 0; i < 1000; i++) assert(fall_detect_step(0, acc, gyr) == FALL_RULE_NONE);
    }

    /* Saddle-box command -> relay code -> vest mounting. */
    assert(vest_cmd("VEST,ARM,1,+Y,+Z") && fire_request_code == 0x54u && fire_request_frames_remaining == 200u);
    assert(strcmp(last_log, "ACK,VEST_ARM_FORWARD_ARMED") == 0);
    assert(((fire_request_code >> 3) & 0x7u) == FALL_AXIS_POS_Y && (fire_request_code & 0x7u) == FALL_AXIS_POS_Z);
    assert(vest_cmd("VEST,ARM,1,-X,+Y") && fire_request_code == 0x4Au);
    assert(vest_cmd("VEST,ARM,1,-Z,-X") && fire_request_code == 0x69u);
    assert(vest_cmd("VEST,DISARM") && fire_request_code == 4u);
    assert(strcmp(last_log, "ACK,VEST_DISARM_FORWARD_ARMED") == 0);
    for (int l = 0; l < 6; l++)
    {
        for (int u = 0; u < 6; u++)
        {
            char cmd[32];
            snprintf(cmd, sizeof(cmd), "VEST,ARM,1,%c%c,%c%c", (l & 1) ? '-' : '+', 'X' + (l >> 1), (u & 1) ? '-' : '+', 'X' + (u >> 1));
            fire_request_code = 0u;
            assert(vest_cmd(cmd));
            if ((l >> 1) == (u >> 1))
            {
                assert(strcmp(last_log, "ERR,VEST_AXIS_INVALID") == 0 && fire_request_code == 0u);
            }
            else
            {
                /* Same decoding as the vest, and it accepts the mounting. */
                assert((fire_request_code & 0xC0u) == 0x40u);
                assert(((fire_request_code >> 3) & 0x7u) == (unsigned)l && (fire_request_code & 0x7u) == (unsigned)u);
                assert(fall_detect_reset((uint8_t)((fire_request_code >> 3) & 0x7u), (uint8_t)(fire_request_code & 0x7u)));
            }
        }
    }
    {
        static const char *const bad[] = {
            "VEST,ARM,1,", "VEST,ARM,1,+", "VEST,ARM,1,+X", "VEST,ARM,1,+X,", "VEST,ARM,1,+X,+", "VEST,ARM,1,+X,+Y,",
            "VEST,ARM,1,+X,+Y,+Z", "VEST,ARM,1,X,Y", "VEST,ARM,1,+X+Y", "VEST,ARM,1,+W,+Y", "VEST,ARM,1,+x,+Y",
            "VEST,ARM,1,+X,Y", "VEST,ARM,1, X,+Y", "VEST,ARM,1,+X,+YZ", "VEST,ARM,1,+[,+Y", "VEST,ARM,1,+X,+T"
        };
        for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        {
            fire_request_code = 0u;
            fire_request_frames_remaining = 0u;
            assert(vest_cmd(bad[i]));
            assert(strcmp(last_log, "ERR,VEST_AXIS_INVALID") == 0);
            assert(fire_request_code == 0u && fire_request_frames_remaining == 0u);
        }
    }
    assert(!vest_cmd("VEST,ARM,2,+X,+Y"));
    assert(!vest_cmd("VEST,DISARMX"));

    printf("ALL OK (worst gap between module and reference: %.1f ms)\n", worst_gap_ms);
    return 0;
}
