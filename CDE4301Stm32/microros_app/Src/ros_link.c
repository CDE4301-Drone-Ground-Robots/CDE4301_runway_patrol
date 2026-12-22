/* ros_link.c - micro-ROS plumbing toolbox (transport, node/topics, time sync, publish).
 * Does: connect to agent, sync clock, create/destroy topics, spin executor, publish messages.
 * Does NOT: run task loops, own reconnect state machine, or touch main.c data. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "ros_link.h"
#include <math.h>
#include <string.h>
#include <rcl/rcl.h>
#include <rcl/error_handling.h>
#include <rclc/rclc.h>
#include <uxr/client/transport.h>
#include <rmw_microxrcedds_c/config.h>
#include <rmw_microros/rmw_microros.h>
#include <std_msgs/msg/u_int32.h>
#include <std_msgs/msg/u_int8.h>
#include <std_msgs/msg/bool.h>
#include <std_msgs/msg/string.h>
#include <std_msgs/msg/int32_multi_array.h>
#include <sensor_msgs/msg/battery_state.h>
#include <sensor_msgs/msg/imu.h>

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
#define RCCHECK(fn)       do { rcl_ret_t _rc = (fn); if (_rc != RCL_RET_OK) { return false; } } while (0)
#define RCSOFTCHECK(fn)   do { rcl_ret_t _rc = (fn); (void)_rc; } while (0)

#define TOPIC_HEARTBEAT   "stm32/heartbeat"
#define TOPIC_CMD_ECHO    "stm32/cmd_echo"
#define TOPIC_WATCHDOG    "stm32/watchdog"
#define TOPIC_BATTERY     "battery_state"
#define TOPIC_DEBUG       "stm32/debug"
#define TOPIC_STATE       "stm32/state"
#define TOPIC_IMU         "imu/data"
#define TOPIC_CMD_VEL     "cmd_vel"
#define TOPIC_MODE_CMD    "stm32/mode_cmd"
#define TOPIC_IMU_CAL     "stm32/imu_cal"

/* Custom UART DMA transport and FreeRTOS allocator hooks */
bool   cubemx_transport_open (struct uxrCustomTransport *t);
bool   cubemx_transport_close(struct uxrCustomTransport *t);
size_t cubemx_transport_write(struct uxrCustomTransport *t, const uint8_t *buf, size_t len, uint8_t *err);
size_t cubemx_transport_read (struct uxrCustomTransport *t, uint8_t *buf, size_t len, int timeout, uint8_t *err);
void  *microros_allocate(size_t size, void *state);
void   microros_deallocate(void *ptr, void *state);
void  *microros_reallocate(void *ptr, size_t size, void *state);
void  *microros_zero_allocate(size_t n, size_t size, void *state);

/* micro-ROS entities and message storage (7 publishers, 2 subscriptions) */
static rclc_support_t            s_support;
static rcl_allocator_t           s_allocator;
static rcl_node_t                s_node;
static rcl_publisher_t           s_hb_pub;
static rcl_publisher_t           s_echo_pub;
static rcl_publisher_t           s_wd_pub;
static rcl_publisher_t           s_batt_pub;
static rcl_publisher_t           s_debug_pub;
static rcl_publisher_t           s_state_pub;
static rcl_publisher_t           s_imu_pub;
static rcl_subscription_t        s_cmd_sub;
static rcl_subscription_t        s_mode_sub;
static rcl_subscription_t        s_imu_cal_sub;
static rcl_timer_t               s_hb_timer;
static rclc_executor_t           s_executor;

static std_msgs__msg__UInt32          s_hb_msg;
static std_msgs__msg__UInt8           s_mode_msg;
static std_msgs__msg__UInt8           s_imu_cal_msg;
static std_msgs__msg__Bool            s_wd_msg;
static std_msgs__msg__String          s_debug_msg;
static std_msgs__msg__Int32MultiArray s_state_msg;
static sensor_msgs__msg__BatteryState s_batt_msg;
static sensor_msgs__msg__Imu          s_imu_msg;
static geometry_msgs__msg__Twist      s_cmd_msg;

/* Preallocated static backing buffers (micro-ROS cannot malloc at publish time) */
static float   s_batt_cell_v_buf[BMS_MAX_CELLS];
static float   s_batt_cell_t_buf[BMS_MAX_NTCS];
static char    s_batt_frame_id_buf[] = "battery";
static char    s_batt_location_buf[] = "ugv_main_pack";
static char    s_batt_serial_buf[]   = "JBD-16S-20Ah";
static char    s_imu_frame_id_buf[]  = "imu_link";
static char    s_debug_buf[128]      = "";
static int32_t s_state_buf[STM32_STATE_LEN];
static bool    s_msg_buffers_ready   = false;

static void    hb_timer_cb(rcl_timer_t *timer, int64_t last_call_time);
static void    init_static_msg_buffers(void);
static uint8_t map_battery_status(float current_a);
static uint8_t map_battery_health(uint16_t protect_mask);

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Hook up USART2 DMA transport and FreeRTOS memory allocator for micro-ROS */
bool RosLink_SetupTransportAndAllocator(UART_HandleTypeDef *huart)
{
  rmw_uros_set_custom_transport(true, (void *)huart,
      cubemx_transport_open, cubemx_transport_close,
      cubemx_transport_write, cubemx_transport_read);

  rcl_allocator_t custom_alloc = rcutils_get_zero_initialized_allocator();
  custom_alloc.allocate      = microros_allocate;
  custom_alloc.deallocate    = microros_deallocate;
  custom_alloc.reallocate    = microros_reallocate;
  custom_alloc.zero_allocate = microros_zero_allocate;

  return rcutils_set_default_allocator(&custom_alloc);
}

/* Check if the Jetson micro-ROS agent is responding */
bool RosLink_PingAgent(uint32_t timeout_ms, uint8_t attempts)
{
  return rmw_uros_ping_agent((int)timeout_ms, attempts) == RMW_RET_OK;
}

/* Sync STM32 epoch clock with the Jetson agent for ROS header timestamps */
bool RosLink_SyncTime(int timeout_ms)
{
  return rmw_uros_sync_session(timeout_ms) == RMW_RET_OK;
}

/* Create ROS node, publishers, subscribers (/cmd_vel, /stm32/mode_cmd, /stm32/imu_cal), timer, and executor */
bool RosLink_Create(size_t domain_id, uint32_t heartbeat_period_ms,
                    rclc_subscription_callback_t cmd_vel_cb,
                    rclc_subscription_callback_t mode_cmd_cb,
                    rclc_subscription_callback_t imu_cal_cb)
{
  s_allocator = rcl_get_default_allocator();

  rcl_init_options_t init_opts = rcl_get_zero_initialized_init_options();
  RCCHECK(rcl_init_options_init(&init_opts, s_allocator));
  RCCHECK(rcl_init_options_set_domain_id(&init_opts, domain_id));
  RCCHECK(rclc_support_init_with_options(&s_support, 0, NULL, &init_opts, &s_allocator));
  RCSOFTCHECK(rcl_init_options_fini(&init_opts));  /* rcl_init keeps its own copy */

  RCCHECK(rclc_node_init_default(&s_node, "stm32_node", "", &s_support));

  RCCHECK(rclc_publisher_init_default(&s_hb_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt32), TOPIC_HEARTBEAT));
  RCCHECK(rclc_publisher_init_default(&s_echo_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist), TOPIC_CMD_ECHO));
  RCCHECK(rclc_publisher_init_default(&s_wd_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, Bool), TOPIC_WATCHDOG));
  RCCHECK(rclc_publisher_init_default(&s_batt_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, BatteryState), TOPIC_BATTERY));
  RCCHECK(rclc_publisher_init_default(&s_debug_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, String), TOPIC_DEBUG));
  RCCHECK(rclc_publisher_init_default(&s_state_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, Int32MultiArray), TOPIC_STATE));
  RCCHECK(rclc_publisher_init_default(&s_imu_pub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, Imu), TOPIC_IMU));
  init_static_msg_buffers();

  RCCHECK(rclc_subscription_init_default(&s_cmd_sub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist), TOPIC_CMD_VEL));
  RCCHECK(rclc_subscription_init_default(&s_mode_sub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8), TOPIC_MODE_CMD));
  RCCHECK(rclc_subscription_init_default(&s_imu_cal_sub, &s_node,
          ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8), TOPIC_IMU_CAL));

  RCCHECK(rclc_timer_init_default2(&s_hb_timer, &s_support,
          RCL_MS_TO_NS(heartbeat_period_ms), hb_timer_cb, true));

  s_executor = rclc_executor_get_zero_initialized_executor();
  RCCHECK(rclc_executor_init(&s_executor, &s_support.context, 4, &s_allocator)); /* 3 subs + 1 timer */
  RCCHECK(rclc_executor_add_subscription(&s_executor, &s_cmd_sub, &s_cmd_msg, cmd_vel_cb, ON_NEW_DATA));
  RCCHECK(rclc_executor_add_subscription(&s_executor, &s_mode_sub, &s_mode_msg, mode_cmd_cb, ON_NEW_DATA));
  RCCHECK(rclc_executor_add_subscription(&s_executor, &s_imu_cal_sub, &s_imu_cal_msg, imu_cal_cb, ON_NEW_DATA));
  RCCHECK(rclc_executor_add_timer(&s_executor, &s_hb_timer));

  return true;
}

/* Clean up all ROS entities after a disconnect */
void RosLink_Destroy(void)
{
  rmw_context_t *rmw_ctx = rcl_context_get_rmw_context(&s_support.context);
  (void)rmw_uros_set_context_entity_destroy_session_timeout(rmw_ctx, 0); /* Don't wait if agent is gone */

  RCSOFTCHECK(rcl_subscription_fini(&s_cmd_sub, &s_node));
  RCSOFTCHECK(rcl_subscription_fini(&s_mode_sub, &s_node));
  RCSOFTCHECK(rcl_subscription_fini(&s_imu_cal_sub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_hb_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_echo_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_wd_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_batt_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_debug_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_state_pub, &s_node));
  RCSOFTCHECK(rcl_publisher_fini(&s_imu_pub, &s_node));
  RCSOFTCHECK(rcl_timer_fini(&s_hb_timer));
  RCSOFTCHECK(rclc_executor_fini(&s_executor));
  RCSOFTCHECK(rcl_node_fini(&s_node));
  RCSOFTCHECK(rclc_support_fini(&s_support));
}

/* Process incoming /cmd_vel messages and timers once */
void RosLink_Spin(uint32_t timeout_ms)
{
  RCSOFTCHECK(rclc_executor_spin_some(&s_executor, RCL_MS_TO_NS(timeout_ms)));
}

/* Publish true/false to /stm32/watchdog */
void RosLink_PublishWatchdog(bool stopped)
{
  s_wd_msg.data = stopped;
  RCSOFTCHECK(rcl_publish(&s_wd_pub, &s_wd_msg, NULL));
}

/* Echo received /cmd_vel back on /stm32/cmd_echo (latency test only) */
void RosLink_PublishEcho(const geometry_msgs__msg__Twist *msg)
{
  RCSOFTCHECK(rcl_publish(&s_echo_pub, msg, NULL));
}

/* Publish pack & cell telemetry to /battery_state */
void RosLink_PublishBattery(const BmsData_t *d, bool present)
{
  if (d == NULL) {
    return;
  }

  if (!s_msg_buffers_ready) {
    init_static_msg_buffers();
  }

  /* Populate ROS timestamp if micro-ROS epoch time has been synced */
  if (rmw_uros_epoch_synchronized()) {
    int64_t epoch_ns = rmw_uros_epoch_nanos();
    s_batt_msg.header.stamp.sec     = (int32_t)(epoch_ns / 1000000000LL);
    s_batt_msg.header.stamp.nanosec = (uint32_t)(epoch_ns % 1000000000LL);
  } else {
    s_batt_msg.header.stamp.sec     = 0;
    s_batt_msg.header.stamp.nanosec = 0;
  }

  s_batt_msg.voltage         = d->voltage_v;
  s_batt_msg.current         = d->current_a;
  s_batt_msg.charge          = d->remain_ah;
  s_batt_msg.capacity        = d->nominal_ah;
  s_batt_msg.design_capacity = d->nominal_ah;
  s_batt_msg.percentage      = (float)d->soc_pct / 100.0f; /* ROS expects 0.0 to 1.0 */
  s_batt_msg.temperature     = (d->num_ntcs > 0U) ? d->temps_c[0] : NAN;
  s_batt_msg.present         = present;

  s_batt_msg.power_supply_technology =
      sensor_msgs__msg__BatteryState__POWER_SUPPLY_TECHNOLOGY_LIFE;
  s_batt_msg.power_supply_status = map_battery_status(d->current_a);
  s_batt_msg.power_supply_health = map_battery_health(d->protect_mask);

  uint8_t n_cells = (d->num_cells <= BMS_MAX_CELLS) ? d->num_cells : BMS_MAX_CELLS;
  if (n_cells > 0U) {
    memcpy(s_batt_cell_v_buf, d->cell_v, (size_t)n_cells * sizeof(float));
  }
  s_batt_msg.cell_voltage.size = n_cells;

  uint8_t n_ntcs = (d->num_ntcs <= BMS_MAX_NTCS) ? d->num_ntcs : BMS_MAX_NTCS;
  if (n_ntcs > 0U) {
    memcpy(s_batt_cell_t_buf, d->temps_c, (size_t)n_ntcs * sizeof(float));
  }
  s_batt_msg.cell_temperature.size = n_ntcs;

  RCSOFTCHECK(rcl_publish(&s_batt_pub, &s_batt_msg, NULL));
}

/* Publish a plain-text status line to /stm32/debug */
void RosLink_PublishDebug(const char *text)
{
  if (text == NULL) {
    return;
  }

  if (!s_msg_buffers_ready) {
    init_static_msg_buffers();
  }

  size_t len = strlen(text);
  if (len >= sizeof(s_debug_buf)) {
    len = sizeof(s_debug_buf) - 1U;
  }
  memcpy(s_debug_buf, text, len);
  s_debug_buf[len]      = '\0';
  s_debug_msg.data.size = len;

  RCSOFTCHECK(rcl_publish(&s_debug_pub, &s_debug_msg, NULL));
}

/* Publish 11-element UGV telemetry array to /stm32/state (see ros_link.h for index map) */
void RosLink_PublishState(const int32_t values[STM32_STATE_LEN])
{
  if (values == NULL) {
    return;
  }

  if (!s_msg_buffers_ready) {
    init_static_msg_buffers();
  }

  memcpy(s_state_buf, values, sizeof(s_state_buf));
  s_state_msg.data.size = STM32_STATE_LEN;

  RCSOFTCHECK(rcl_publish(&s_state_pub, &s_state_msg, NULL));
}

/* Publish BNO085 orientation, gyro, and accel to /imu/data */
void RosLink_PublishImu(const ImuData_t *d)
{
  if (d == NULL || !d->valid) {
    return;
  }

  if (!s_msg_buffers_ready) {
    init_static_msg_buffers();
  }

  if (rmw_uros_epoch_synchronized()) {
    int64_t epoch_ns = rmw_uros_epoch_nanos();
    s_imu_msg.header.stamp.sec     = (int32_t)(epoch_ns / 1000000000LL);
    s_imu_msg.header.stamp.nanosec = (uint32_t)(epoch_ns % 1000000000LL);
  } else {
    s_imu_msg.header.stamp.sec     = 0;
    s_imu_msg.header.stamp.nanosec = 0;
  }

  s_imu_msg.orientation.w         = (double)d->quat_w;
  s_imu_msg.orientation.x         = (double)d->quat_x;
  s_imu_msg.orientation.y         = (double)d->quat_y;
  s_imu_msg.orientation.z         = (double)d->quat_z;
  s_imu_msg.angular_velocity.x    = (double)d->gyro_x_radps;
  s_imu_msg.angular_velocity.y    = (double)d->gyro_y_radps;
  s_imu_msg.angular_velocity.z    = (double)d->gyro_z_radps;
  s_imu_msg.linear_acceleration.x = (double)d->accel_x_mps2;
  s_imu_msg.linear_acceleration.y = (double)d->accel_y_mps2;
  s_imu_msg.linear_acceleration.z = (double)d->accel_z_mps2;

  RCSOFTCHECK(rcl_publish(&s_imu_pub, &s_imu_msg, NULL));
}

/* ============================================================
 * PRIVATE HELPERS
 * ============================================================ */

/* Point static ROS messages to backing arrays once (no runtime malloc) */
static void init_static_msg_buffers(void)
{
  s_batt_msg.cell_voltage.data     = s_batt_cell_v_buf;
  s_batt_msg.cell_voltage.size     = 0U;
  s_batt_msg.cell_voltage.capacity = BMS_MAX_CELLS;

  s_batt_msg.cell_temperature.data     = s_batt_cell_t_buf;
  s_batt_msg.cell_temperature.size     = 0U;
  s_batt_msg.cell_temperature.capacity = BMS_MAX_NTCS;

  s_batt_msg.header.frame_id.data     = s_batt_frame_id_buf;
  s_batt_msg.header.frame_id.size     = sizeof(s_batt_frame_id_buf) - 1U;
  s_batt_msg.header.frame_id.capacity = sizeof(s_batt_frame_id_buf);

  s_batt_msg.location.data     = s_batt_location_buf;
  s_batt_msg.location.size     = sizeof(s_batt_location_buf) - 1U;
  s_batt_msg.location.capacity = sizeof(s_batt_location_buf);

  s_batt_msg.serial_number.data     = s_batt_serial_buf;
  s_batt_msg.serial_number.size     = sizeof(s_batt_serial_buf) - 1U;
  s_batt_msg.serial_number.capacity = sizeof(s_batt_serial_buf);

  s_debug_msg.data.data     = s_debug_buf;
  s_debug_msg.data.size     = 0U;
  s_debug_msg.data.capacity = sizeof(s_debug_buf);

  s_state_msg.layout.dim.data     = NULL;
  s_state_msg.layout.dim.size     = 0U;
  s_state_msg.layout.dim.capacity = 0U;
  s_state_msg.layout.data_offset  = 0U;
  s_state_msg.data.data           = s_state_buf;
  s_state_msg.data.size           = STM32_STATE_LEN;
  s_state_msg.data.capacity       = STM32_STATE_LEN;

  memset(&s_imu_msg, 0, sizeof(s_imu_msg));
  s_imu_msg.header.frame_id.data     = s_imu_frame_id_buf;
  s_imu_msg.header.frame_id.size     = sizeof(s_imu_frame_id_buf) - 1U;
  s_imu_msg.header.frame_id.capacity = sizeof(s_imu_frame_id_buf);

  s_msg_buffers_ready = true;
}

/* Pick CHARGING / DISCHARGING / NOT_CHARGING from pack current (+ = charging) */
static uint8_t map_battery_status(float current_a)
{
  if (current_a >  0.05f) return sensor_msgs__msg__BatteryState__POWER_SUPPLY_STATUS_CHARGING;
  if (current_a < -0.05f) return sensor_msgs__msg__BatteryState__POWER_SUPPLY_STATUS_DISCHARGING;
  return sensor_msgs__msg__BatteryState__POWER_SUPPLY_STATUS_NOT_CHARGING;
}

/* Map JBD fault bits to ROS battery health status */
static uint8_t map_battery_health(uint16_t protect_mask)
{
  if (protect_mask == 0U)                                            return sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_GOOD;
  if (protect_mask & (BMS_PROT_CELL_OV | BMS_PROT_PACK_OV))          return sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_OVERVOLTAGE;
  if (protect_mask & (BMS_PROT_CHG_OT  | BMS_PROT_DSG_OT))           return sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_OVERHEAT;
  if (protect_mask & (BMS_PROT_CHG_UT  | BMS_PROT_DSG_UT))           return sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_COLD;
  return sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
}

/* Publish incrementing 1 Hz counter on /stm32/heartbeat */
static void hb_timer_cb(rcl_timer_t *timer, int64_t last_call_time)
{
  (void)last_call_time;
  if (timer != NULL) {
    RCSOFTCHECK(rcl_publish(&s_hb_pub, &s_hb_msg, NULL));
    s_hb_msg.data++;
  }
}
