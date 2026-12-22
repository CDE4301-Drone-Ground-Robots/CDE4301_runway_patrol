/* imu_bno085.h - Adafruit BNO085 9-DOF IMU driver toolbox (SH-2 / SHTP over I2C1).
 * Does: reset/init BNO085, enable 20 Hz rotation vector/accel/gyro reports, and read samples.
 * Does NOT: run task loops, own FreeRTOS mutexes, or touch main.c shared data. */

#ifndef IMU_BNO085_H
#define IMU_BNO085_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include <stdbool.h>
#include <stdint.h>
#include "main.h"

/* ============================================================
 * PUBLIC TYPES
 * ============================================================ */

typedef struct {
  float quat_w;
  float quat_x;
  float quat_y;
  float quat_z;
  float gyro_x_radps;
  float gyro_y_radps;
  float gyro_z_radps;
  float accel_x_mps2;
  float accel_y_mps2;
  float accel_z_mps2;
  bool  valid;
} ImuData_t;

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Probe 0x4A/0x4B on I2C1, soft-reset BNO085, and enable 20 Hz sensor reports */
bool ImuBno085_Init(I2C_HandleTypeDef *hi2c);

/* Drain pending SHTP sensor reports and copy latest reading into out_data */
bool ImuBno085_Poll(ImuData_t *out_data);

/* Zero/tare current orientation as level reference (0 deg roll/pitch) */
void ImuBno085_Tare(void);

#ifdef __cplusplus
}
#endif

#endif /* IMU_BNO085_H */
