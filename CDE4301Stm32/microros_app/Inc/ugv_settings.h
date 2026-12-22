/* ugv_settings.h - Shared settings declared here, actual values live in main.c.
 * Does: let toolbox files read robot size, speed, safety, and BMS settings.
 * Does NOT: set values or contain any code. */

#ifndef UGV_SETTINGS_H
#define UGV_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include <stdint.h>

/* ============================================================
 * TUNABLE SETTINGS (VALUES LIVE IN main.c)
 * ============================================================ */

/* Geometry */
extern volatile float    g_wheel_radius_m;
extern volatile float    g_track_width_m;

/* Speed and ramp limits */
extern volatile int32_t  g_max_wheel_rpm;
extern volatile float    g_accel_rpm_per_s;
extern volatile float    g_decel_rpm_per_s;
extern volatile uint32_t g_zlac_accel_ms;
extern volatile uint32_t g_zlac_decel_ms;

/* Safety */
extern volatile uint32_t g_cmd_timeout_ms;

/* BMS */
extern volatile uint32_t g_bms_poll_ms;
extern volatile uint32_t g_bms_stale_ms;
extern volatile uint32_t g_bms_timeout_ms;

/* IMU */
extern volatile uint32_t g_imu_poll_ms;

/* Gamepad */
extern volatile float    g_turn_rate_radps;
extern volatile float    g_min_turn_radius_m;
extern volatile float    g_steering_expo;
extern volatile float    g_gamepad_normal_scale;
extern volatile uint32_t g_gamepad_timeout_ms;

#ifdef __cplusplus
}
#endif

#endif /* UGV_SETTINGS_H */
