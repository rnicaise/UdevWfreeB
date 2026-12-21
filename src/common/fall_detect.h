#ifndef FALL_DETECT_H
#define FALL_DETECT_H

#include <stdbool.h>
#include <stdint.h>

/* Vest trigger logic n°1: fall rules evaluated on the vest IMU. One rule is
 * enough to fire; all the conditions of a rule must be true together.
 *
 *   1 OTB: deceleration above 0.9 g at some point in the previous 600 ms,
 *     forward tip above 26 deg and above 88 deg/s, for 5 ms.
 *   2 Low side, reduced support: total acceleration below 0.78 g for 210 ms
 *     without interruption, then roll above 5 deg and above 26 deg/s.
 *   3 Low side, very low support: total acceleration below 0.39 g, roll
 *     above 5 deg and above 26 deg/s, all for 80 ms without interruption.
 *
 * The signal chain is the one of the simulation the thresholds were tuned
 * on (FreeJump, FallDetector.cs), in the body frame X forward (belly),
 * Y left, Z up (along the spine):
 *   - 1st-order 15 Hz low-pass on the gyroscope, on the three accelerometer
 *     axes and on the total acceleration (norm taken before the filter);
 *   - vertical estimated by integrating the gyroscope, slowly pulled toward
 *     the accelerometer while the total acceleration is within 0.25 g of 1 g;
 *   - forward horizontal axis = left axis x vertical;
 *   - forward tip = rotation about the left axis, positive forward;
 *   - roll = rotation about the forward horizontal axis; angle and rate must
 *     have the same direction;
 *   - deceleration = filtered acceleration along the forward horizontal
 *     axis, rule 1 looks for a value below -0.9 g;
 *   - angles = recent rotation with a 1 s memory:
 *     angle = (angle + rate * dt) * exp(-dt / 1 s).
 * Every step uses the real time elapsed since the previous sample. The
 * rules are ignored during the first 100 ms after a restart. */

/* Signed sensor axes, to describe how the IMU is mounted in the vest. */
#define FALL_AXIS_POS_X 0u
#define FALL_AXIS_NEG_X 1u
#define FALL_AXIS_POS_Y 2u
#define FALL_AXIS_NEG_Y 3u
#define FALL_AXIS_POS_Z 4u
#define FALL_AXIS_NEG_Z 5u
#define FALL_AXIS_COUNT 6u

#define FALL_RULE_NONE 0u

/* Restart the logic. left_axis is the sensor axis (FALL_AXIS_*) pointing to
 * the wearer's left, up_axis the one pointing up along the spine. Returns
 * false, without restarting, when the two do not describe a mounting. */
bool fall_detect_reset(uint8_t left_axis, uint8_t up_axis);

/* A sample is missing: the signal chain and every rule start over. */
void fall_detect_invalidate(void);

/* Feed one IMU sample (sensor frame) taken dt_us after the previous one.
 * Returns the rule that fires (1..3) or FALL_RULE_NONE. */
uint8_t fall_detect_step(uint32_t dt_us, const int16_t accel_mg[3], const int32_t gyro_mdps[3]);

#endif /* FALL_DETECT_H */
