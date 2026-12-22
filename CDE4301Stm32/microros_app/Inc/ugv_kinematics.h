/* ugv_kinematics.h - Pure diff-drive math and smooth wheel RPM ramping.
 * Does: turn (vx, wz) into left/right wheel RPMs with scaling and ramping.
 * Does NOT: touch HAL, FreeRTOS, CAN, or main.c shared data. */

#ifndef UGV_KINEMATICS_H
#define UGV_KINEMATICS_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include <stdint.h>

/* ============================================================
 * TYPES
 * ============================================================ */
typedef enum {
  DRIVE_MODE_STOP = 0,       /* Zero motion / neutral */
  DRIVE_MODE_STRAIGHT,       /* Symmetric wheel speeds, wz = 0 */
  DRIVE_MODE_ARC_TURN,       /* Combined linear + angular velocity */
  DRIVE_MODE_SPOT_TURN       /* In-place pivot, vx = 0 */
} Drive_Mode_t;

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Turn chassis speed (vx, wz) into left/right wheel RPMs for a given drive mode */
void Drive_UGV_With_Mode(float vx_mps, float wz_radps, Drive_Mode_t mode,
                         int32_t *out_left_rpm, int32_t *out_right_rpm);

/* Pick drive mode from /cmd_vel and compute scaled wheel RPMs (no R_min clamp) */
void Robot_Set_CmdVel(float vx_mps, float wz_radps,
                      int32_t *out_left_rpm, int32_t *out_right_rpm,
                      Drive_Mode_t *out_mode);

/* Smoothly ramp one wheel's RPM toward target over dt_s seconds */
float Update_Ramp_Channel(float current_rpm, float target_rpm, float dt_s);

/* Ramp both left and right wheels one step and output rounded RPMs */
void Motor_Ramp_Update(float *ramped_left_rpm, float *ramped_right_rpm,
                       int32_t target_left_rpm, int32_t target_right_rpm,
                       float dt_s,
                       int32_t *out_left_rpm, int32_t *out_right_rpm);

#ifdef __cplusplus
}
#endif

#endif /* UGV_KINEMATICS_H */
