/* ugv_kinematics.c - Pure diff-drive math and smooth wheel RPM ramping.
 * Does: turn (vx, wz) into left/right wheel RPMs with scaling and ramping.
 * Does NOT: touch HAL, FreeRTOS, CAN, or main.c shared data. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "ugv_kinematics.h"
#include "ugv_settings.h"
#include <math.h>

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
#ifdef UGV_DRIVE_HOST_TEST
/* Default settings for standalone host PC unit tests */
__attribute__((weak)) volatile float    g_wheel_radius_m    = 0.1315f;
__attribute__((weak)) volatile float    g_track_width_m     = 0.575f;
__attribute__((weak)) volatile int32_t  g_max_wheel_rpm     = 25;
__attribute__((weak)) volatile float    g_accel_rpm_per_s   = 40.0f;
__attribute__((weak)) volatile float    g_decel_rpm_per_s   = 40.0f;
__attribute__((weak)) volatile uint32_t g_zlac_accel_ms     = 300U;
__attribute__((weak)) volatile uint32_t g_zlac_decel_ms     = 200U;
__attribute__((weak)) volatile uint32_t g_cmd_timeout_ms    = 300U;
__attribute__((weak)) volatile float    g_turn_rate_radps   = 0.45f;
__attribute__((weak)) volatile float    g_min_turn_radius_m = 0.50f;
#endif

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Turn chassis speed (vx, wz) into left/right wheel RPMs for a given drive mode */
void Drive_UGV_With_Mode(float vx_mps, float wz_radps, Drive_Mode_t mode,
                         int32_t *out_left_rpm, int32_t *out_right_rpm)
{
  if (mode == DRIVE_MODE_STOP) {
    if (out_left_rpm)  *out_left_rpm  = 0;
    if (out_right_rpm) *out_right_rpm = 0;
    return;
  }

  if (mode == DRIVE_MODE_STRAIGHT) {
    wz_radps = 0.0f;
  } else if (mode == DRIVE_MODE_SPOT_TURN) {
    vx_mps = 0.0f;
  }

  /* Wheel linear speeds (m/s), REP 103 (+wz turns left) */
  float half_track_wz = wz_radps * g_track_width_m * 0.5f;
  float v_left_mps    = vx_mps - half_track_wz;
  float v_right_mps   = vx_mps + half_track_wz;

  /* Convert m/s to wheel RPM */
  float wheel_circ_m  = 2.0f * 3.14159265f * g_wheel_radius_m;
  float rpm_left      = (v_left_mps  * 60.0f) / wheel_circ_m;
  float rpm_right     = (v_right_mps * 60.0f) / wheel_circ_m;

  /* If either side exceeds max RPM, scale both together to keep the turn radius */
  float max_rpm       = (float)g_max_wheel_rpm;
  float peak_rpm      = fmaxf(fabsf(rpm_left), fabsf(rpm_right));
  if (peak_rpm > max_rpm && peak_rpm > 0.0001f) {
    float scale = max_rpm / peak_rpm;
    rpm_left  *= scale;
    rpm_right *= scale;
  }

  if (mode == DRIVE_MODE_STRAIGHT) {
    rpm_right = rpm_left;
  } else if (mode == DRIVE_MODE_SPOT_TURN) {
    rpm_right = -rpm_left;
  }

  if (out_left_rpm)  *out_left_rpm  = (int32_t)lroundf(rpm_left);
  if (out_right_rpm) *out_right_rpm = (int32_t)lroundf(rpm_right);
}

/* Pick drive mode from /cmd_vel and compute scaled wheel RPMs (no R_min clamp) */
void Robot_Set_CmdVel(float vx_mps, float wz_radps,
                      int32_t *out_left_rpm, int32_t *out_right_rpm,
                      Drive_Mode_t *out_mode)
{
  Drive_Mode_t mode;

  if (fabsf(vx_mps) < 0.001f && fabsf(wz_radps) < 0.001f) {
    mode = DRIVE_MODE_STOP;
  } else if (fabsf(wz_radps) < 0.001f) {
    mode = DRIVE_MODE_STRAIGHT;
  } else if (fabsf(vx_mps) < 0.001f) {
    mode = DRIVE_MODE_SPOT_TURN;
  } else {
    mode = DRIVE_MODE_ARC_TURN;
  }

  Drive_UGV_With_Mode(vx_mps, wz_radps, mode, out_left_rpm, out_right_rpm);

  if (out_mode) {
    *out_mode = mode;
  }
}

/* Smoothly ramp one wheel's RPM toward target over dt_s seconds */
float Update_Ramp_Channel(float current_rpm, float target_rpm, float dt_s)
{
  if (dt_s <= 0.0f) {
    return current_rpm;
  }

  const float accel_max_rpm = g_accel_rpm_per_s * dt_s;
  const float decel_max_rpm = g_decel_rpm_per_s * dt_s;

  /* Target is zero: decelerate smoothly to a complete stop */
  if (target_rpm == 0.0f) {
    if (current_rpm > 0.0f) {
      current_rpm -= decel_max_rpm;
      if (current_rpm < 0.0f) current_rpm = 0.0f;
    } else if (current_rpm < 0.0f) {
      current_rpm += decel_max_rpm;
      if (current_rpm > 0.0f) current_rpm = 0.0f;
    }
    return current_rpm;
  }

  /* Direction reversal: brake through zero before accelerating opposite way */
  if ((current_rpm > 0.0f && target_rpm < 0.0f) ||
      (current_rpm < 0.0f && target_rpm > 0.0f)) {
    if (current_rpm > 0.0f) {
      current_rpm -= decel_max_rpm;
      if (current_rpm < 0.0f) {
        const float remainder_rpm = -current_rpm;
        current_rpm = -fminf(remainder_rpm, accel_max_rpm);
        if (current_rpm < target_rpm) current_rpm = target_rpm;
      }
    } else {
      current_rpm += decel_max_rpm;
      if (current_rpm > 0.0f) {
        const float remainder_rpm = current_rpm;
        current_rpm = fminf(remainder_rpm, accel_max_rpm);
        if (current_rpm > target_rpm) current_rpm = target_rpm;
      }
    }
    return current_rpm;
  }

  /* Same direction or starting from zero */
  float diff_rpm = target_rpm - current_rpm;
  float lim_rpm  = (fabsf(target_rpm) > fabsf(current_rpm)) ? accel_max_rpm : decel_max_rpm;
  if (diff_rpm >  lim_rpm) diff_rpm =  lim_rpm;
  if (diff_rpm < -lim_rpm) diff_rpm = -lim_rpm;
  return current_rpm + diff_rpm;
}

/* Ramp both left and right wheels one step and output rounded RPMs */
void Motor_Ramp_Update(float *ramped_left_rpm, float *ramped_right_rpm,
                       int32_t target_left_rpm, int32_t target_right_rpm,
                       float dt_s,
                       int32_t *out_left_rpm, int32_t *out_right_rpm)
{
  *ramped_left_rpm  = Update_Ramp_Channel(*ramped_left_rpm,  (float)target_left_rpm,  dt_s);
  *ramped_right_rpm = Update_Ramp_Channel(*ramped_right_rpm, (float)target_right_rpm, dt_s);

  if (out_left_rpm)  *out_left_rpm  = (int32_t)lroundf(*ramped_left_rpm);
  if (out_right_rpm) *out_right_rpm = (int32_t)lroundf(*ramped_right_rpm);
}
