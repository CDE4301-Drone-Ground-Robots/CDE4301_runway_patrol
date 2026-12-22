/* ros_link.h - micro-ROS plumbing toolbox (transport, node/topics, time sync, publish).
 * Does: connect to agent, sync clock, create/destroy topics, spin executor, publish messages.
 * Does NOT: run task loops, own reconnect state machine, or touch main.c data. */

#ifndef ROS_LINK_H
#define ROS_LINK_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "main.h"
#include "bms_jbd.h"
#include "imu_bno085.h"
#include <rclc/executor.h>
#include <geometry_msgs/msg/twist.h>

/* ============================================================
 * PUBLIC CONSTANTS
 * ============================================================ */

/* /stm32/state (std_msgs/msg/Int32MultiArray) element index layout:
 *   [0]  control_mode     : 0=ROS, 1=CONTROLLER
 *   [1]  drive_state      : 0=INIT, 1=STOPPED, 2=RUNNING, 3=ESTOP, 4=FAULT
 *   [2]  ros_connected    : 0/1
 *   [3]  pad_connected    : 0/1
 *   [4]  left_rpm_cmd     : ramped left wheel command (RPM)
 *   [5]  right_rpm_cmd    : ramped right wheel command (RPM)
 *   [6]  left_rpm_actual  : ZLAC actual left RPM, or -9999 if unavailable
 *   [7]  right_rpm_actual : ZLAC actual right RPM, or -9999 if unavailable
 *   [8]  motor_fault      : ZLAC fault code (0 if none)
 *   [9]  can_error_count  : cumulative CAN1 error count
 *   [10] bms_ok           : 0/1 (last BMS read succeeded) */
#define STATE_IDX_CONTROL_MODE     0U
#define STATE_IDX_DRIVE_STATE      1U
#define STATE_IDX_ROS_CONNECTED    2U
#define STATE_IDX_PAD_CONNECTED    3U
#define STATE_IDX_LEFT_RPM_CMD     4U
#define STATE_IDX_RIGHT_RPM_CMD    5U
#define STATE_IDX_LEFT_RPM_ACTUAL  6U
#define STATE_IDX_RIGHT_RPM_ACTUAL 7U
#define STATE_IDX_MOTOR_FAULT      8U
#define STATE_IDX_CAN_ERROR_COUNT  9U
#define STATE_IDX_BMS_OK           10U
#define STM32_STATE_LEN            11U
#define RPM_ACTUAL_UNAVAILABLE     (-9999)

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Hook up USART2 DMA transport and FreeRTOS memory allocator for micro-ROS */
bool RosLink_SetupTransportAndAllocator(UART_HandleTypeDef *huart);

/* Check if the Jetson micro-ROS agent is responding */
bool RosLink_PingAgent(uint32_t timeout_ms, uint8_t attempts);

/* Sync STM32 epoch clock with the Jetson agent for ROS header timestamps */
bool RosLink_SyncTime(int timeout_ms);

/* Create ROS node, publishers, subscribers (/cmd_vel, /stm32/mode_cmd, /stm32/imu_cal), timer, and executor */
bool RosLink_Create(size_t domain_id, uint32_t heartbeat_period_ms,
                    rclc_subscription_callback_t cmd_vel_cb,
                    rclc_subscription_callback_t mode_cmd_cb,
                    rclc_subscription_callback_t imu_cal_cb);

/* Clean up all ROS entities after a disconnect */
void RosLink_Destroy(void);

/* Process incoming /cmd_vel messages and timers once */
void RosLink_Spin(uint32_t timeout_ms);

/* Publish true/false to /stm32/watchdog */
void RosLink_PublishWatchdog(bool stopped);

/* Echo received /cmd_vel back on /stm32/cmd_echo (latency test only) */
void RosLink_PublishEcho(const geometry_msgs__msg__Twist *msg);

/* Publish pack & cell telemetry to /battery_state */
void RosLink_PublishBattery(const BmsData_t *d, bool present);

/* Publish a plain-text status line to /stm32/debug */
void RosLink_PublishDebug(const char *text);

/* Publish 11-element UGV telemetry array to /stm32/state */
void RosLink_PublishState(const int32_t values[STM32_STATE_LEN]);

/* Publish BNO085 orientation, gyro, and accel to /imu/data */
void RosLink_PublishImu(const ImuData_t *d);

#ifdef __cplusplus
}
#endif

#endif /* ROS_LINK_H */
