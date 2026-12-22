/* main.c - Brain of the STM32 UGV firmware.
 * Does: own all tunable settings, state machines, shared mailboxes/mutexes, and the 4 FreeRTOS tasks:
 *   1) RosTask     - micro-ROS link on USART2 (921600), /cmd_vel, /battery_state, /stm32/state, /stm32/debug
 *   2) ControlTask - 50 Hz drive state machine, ramps, LED indicator, and CAN1 ZLAC control
 *   3) SensorTask  - 1 Hz JBD BMS polling on USART1 (9600)
 *   4) GamepadTask - 1 kHz USB XInput controller polling on PA11/PA12 (Y = mode, B = E-stop, A = re-arm)
 * Does NOT: implement low-level CAN, BMS, USB, kinematics, or micro-ROS plumbing (those live in toolboxes).
 * No printf on USART2 (reserved for micro-ROS). */

/* ============================================================
 * 1. INCLUDES
 * ============================================================ */
#include "main.h"
#include "FreeRTOS.h"
#include "bms_jbd.h"
#include "cmsis_os.h"
#include "controller.h"
#include "imu_bno085.h"
#include "ros_link.h"
#include "semphr.h"
#include "task.h"
#include "ugv_kinematics.h"
#include "ugv_motors.h"
#include "ugv_settings.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <std_msgs/msg/u_int8.h>

/* ============================================================
 * 2. USER SETTINGS
 * ============================================================ */

/* Default: Preset 1 (48 V battery operation).
 * Define USE_POWER_PRESET_3 via build flags or here for 32 V / 10.4 A bench supply limits. */
#if !defined(USE_POWER_PRESET_1) && !defined(USE_POWER_PRESET_3)
#define USE_POWER_PRESET_1
#endif

/* Geometry */
volatile float g_wheel_radius_m = 0.1315f; /* Wheel radius: 263 mm / 2 (m) */
volatile float g_track_width_m = 0.575f;   /* Left-to-right track width (m) */

/* Speed limits and gamepad limits (selected by active power preset) */
#if defined(USE_POWER_PRESET_1)
/* PRESET 1: Full 48 V high-current battery operation */
volatile int32_t g_max_wheel_rpm = 400;      /* Top wheel speed (~5.51 m/s) */
volatile float g_accel_rpm_per_s = 100.0f;   /* Software accel ramp (RPM/s) */
volatile float g_decel_rpm_per_s = 220.0f;   /* Software decel ramp (RPM/s) */
volatile uint32_t g_zlac_accel_ms = 100U;    /* ZLAC HW accel profile (ms) */
volatile uint32_t g_zlac_decel_ms = 150U;    /* ZLAC HW decel profile (ms) */
volatile float g_turn_rate_radps = 1.40f;    /* Max spot-turn yaw rate (rad/s) */
volatile float g_min_turn_radius_m = 1.50f;  /* Gamepad arc R_min (m) */
volatile float g_steering_expo = 0.30f;      /* Gamepad stick expo curve */
#elif defined(USE_POWER_PRESET_3)
/* PRESET 3: 32 V / 10.4 A benchtop power supply (current-safe bench limits) */
volatile int32_t g_max_wheel_rpm = 25;       /* Safe top speed (~0.34 m/s) */
volatile float g_accel_rpm_per_s = 40.0f;    /* Software accel ramp (RPM/s) */
volatile float g_decel_rpm_per_s = 40.0f;    /* Software decel ramp (RPM/s) */
volatile uint32_t g_zlac_accel_ms = 300U;    /* ZLAC HW accel profile (ms) */
volatile uint32_t g_zlac_decel_ms = 200U;    /* ZLAC HW decel profile (ms) */
volatile float g_turn_rate_radps = 0.45f;    /* Scrub-safe yaw rate (rad/s) */
volatile float g_min_turn_radius_m = 0.50f;  /* Gamepad arc R_min (m) */
volatile float g_steering_expo = 0.45f;      /* Gamepad stick expo curve */
#else
#error "Select USE_POWER_PRESET_1 or USE_POWER_PRESET_3."
#endif

/* Safety */
volatile uint32_t g_cmd_timeout_ms = 300U;     /* Stop wheels if /cmd_vel older than 300 ms */
volatile uint32_t g_gamepad_timeout_ms = 250U; /* Stop wheels if gamepad silent for 250 ms */
volatile float    g_gamepad_normal_scale = 0.50f; /* Normal gamepad speed cap (50%); hold X for 100% sprint */

/* BMS */
volatile uint32_t g_bms_poll_ms = 1000U;   /* SensorTask BMS poll period (ms) */
volatile uint32_t g_bms_stale_ms = 3000U;  /* Mark battery absent if older (ms) */
volatile uint32_t g_bms_timeout_ms = 300U; /* Per-query BMS RX timeout (ms) */

/* IMU */
volatile uint32_t g_imu_poll_ms = 50U;     /* ImuTask BNO085 poll period (ms, 20 Hz) */

/* ============================================================
 * 3. FIXED CONSTANTS
 * ============================================================ */

#define ROS_DOMAIN_ID         42U
#define HEARTBEAT_PERIOD_MS   1000U
#define BATTERY_PUB_PERIOD_MS 1000U
#define DEBUG_PUB_PERIOD_MS   1000U
#define STATE_PUB_PERIOD_MS   200U    /* 5 Hz /stm32/state telemetry */
#define IMU_PUB_PERIOD_MS     50U     /* 20 Hz /imu/data telemetry */
#define TIME_SYNC_PERIOD_MS   60000U
#define PING_CHECK_PERIOD_MS  500U
#define PING_TIMEOUT_MS       100U    /* Per-ping wait while connected */
#define PING_MISS_LIMIT       3U      /* 3 misses in a row (~1.5 s) = agent gone */

#define CONTROL_PERIOD_MS     20U     /* 50 Hz drive loop */
#define ZLAC_NODE_ID_1        1U      /* Front axle dual motor driver */
#define ZLAC_NODE_ID_2        2U      /* Rear axle dual motor driver */

#define USART1_BAUD_RATE      9600U   /* JBD BMS */
#define USART2_BAUD_RATE      921600U /* micro-ROS link to Jetson */
#define I2C1_CLOCK_HZ         100000U /* Adafruit BNO085 IMU */
#define MODE_CMD_ROS          0U      /* /stm32/mode_cmd: switch to Auto (ROS) */
#define MODE_CMD_GAMEPAD      1U      /* /stm32/mode_cmd: switch to Gamepad */
#define MODE_CMD_TOGGLE       2U      /* /stm32/mode_cmd: toggle ROS <-> Gamepad */

/* ============================================================
 * 4. STATE MACHINES
 * ============================================================ */

typedef enum {
  WAITING_AGENT = 0,
  AGENT_AVAILABLE,
  AGENT_CONNECTED,
  AGENT_DISCONNECTED
} AgentState_t;

typedef enum {
  DRIVE_INIT = 0,
  DRIVE_STOPPED,
  DRIVE_RUNNING,
  DRIVE_ESTOP,
  DRIVE_FAULT
} DriveState_t;

typedef enum {
  CONTROL_ROS = 0,     /* Jetson /cmd_vel drives the robot (boot default) */
  CONTROL_GAMEPAD      /* USB GameSir controller drives the robot */
} ControlSource_t;

/* ============================================================
 * 5. SHARED DATA
 * ============================================================ */

typedef struct {
  float vx_mps;
  float wz_radps;
  TickType_t timestamp_ticks;
  bool has_cmd;
  bool link_up;
} CmdMailbox_t;

typedef struct {
  BmsData_t data;
  TickType_t last_ok_ticks;
  bool valid;
  bool last_read_ok;
} BmsSnapshot_t;

typedef struct {
  ControllerState_t pad;
  TickType_t last_rx_ticks;
  bool has_report;
  bool estop_pressed;   /* B pressed (always stops robot) */
  bool rearm_pressed;   /* A pressed (clears E-stop when neutral) */
  bool toggle_pressed;  /* Y pressed (switches ROS <-> Gamepad) */
} GamepadMailbox_t;

typedef struct {
  DriveState_t drive_state;
  int32_t left_rpm_cmd;
  int32_t right_rpm_cmd;
  int32_t motor_fault;
  uint32_t can_error_count;
} DriveTelemetry_t;

/* Peripheral handles referenced by stm32f4xx_hal_msp_microros.c &
 * stm32f4xx_it_microros.c */
I2C_HandleTypeDef hi2c1;
UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;
DMA_HandleTypeDef hdma_usart2_rx;
DMA_HandleTypeDef hdma_usart2_tx;

/* FreeRTOS task settings (stack sizes in bytes = words * 4) */
static const osThreadAttr_t s_ros_task_attr = {
    .name = "RosTask",
    .stack_size = 3000 * 4,
    .priority = (osPriority_t)osPriorityNormal,
};

static const osThreadAttr_t s_control_task_attr = {
    .name = "ControlTask",
    .stack_size = 512 * 4,
    .priority = (osPriority_t)osPriorityHigh,
};

static const osThreadAttr_t s_sensor_task_attr = {
    .name = "SensorTask",
    .stack_size = 384 * 4,
    .priority = (osPriority_t)osPriorityBelowNormal,
};

static const osThreadAttr_t s_gamepad_task_attr = {
    .name = "GamepadTask",
    .stack_size = 384 * 4,
    .priority = (osPriority_t)osPriorityNormal,
};

static const osThreadAttr_t s_imu_task_attr = {
    .name = "ImuTask",
    .stack_size = 384 * 4,
    .priority = (osPriority_t)osPriorityBelowNormal,
};

/* Shared command mailbox, watchdog event, and mutex (only main.c touches these)
 */
static SemaphoreHandle_t s_cmd_mutex = NULL;
static CmdMailbox_t s_cmd_mailbox = {0};
static bool s_wd_event_pending = false;
static bool s_wd_event_stopped = true;
static bool s_mode_req_pending = false;
static uint8_t s_mode_req_value = MODE_CMD_TOGGLE;

/* Shared BMS snapshot and its dedicated mutex (only main.c touches these) */
static SemaphoreHandle_t s_bms_mutex = NULL;
static BmsSnapshot_t s_bms = {0};

/* Shared IMU snapshot and its dedicated mutex (only main.c touches these) */
static SemaphoreHandle_t s_imu_mutex = NULL;
static ImuData_t s_imu = {0};
static bool s_imu_tare_pending = false;

/* Shared gamepad mailbox and its dedicated mutex (only main.c touches these) */
static SemaphoreHandle_t s_gamepad_mutex = NULL;
static GamepadMailbox_t s_gamepad = {0};

/* Latest drive telemetry written by ControlTask, read by RosTask under s_cmd_mutex */
static DriveTelemetry_t s_drive_telem = { .drive_state = DRIVE_INIT };

/* Active control source and ROS link flag (only main.c touches these) */
volatile ControlSource_t g_control_source = CONTROL_ROS;
volatile bool g_ros_connected = false;

/* ============================================================
 * 6. FUNCTION PROTOTYPES
 * ============================================================ */

/* Tasks */
static void RosTask(void *argument);
static void ControlTask(void *argument);
static void SensorTask(void *argument);
static void GamepadTask(void *argument);
static void ImuTask(void *argument);

/* Callbacks */
static void cmd_vel_cb(const void *msgin);
static void mode_cmd_cb(const void *msgin);
static void imu_cal_cb(const void *msgin);

/* Small helpers */
static void set_link_state(bool link_up);
static void post_watchdog_event(bool stopped);
static bool consume_watchdog_event(bool *out_stopped);
static bool consume_mode_request(uint8_t *out_mode_cmd);
static void copy_cmd_mailbox(CmdMailbox_t *out_cmd);
static bool is_cmd_stale(const CmdMailbox_t *cmd, TickType_t now_ticks);
static void copy_bms_snapshot(BmsSnapshot_t *out);
static bool is_bms_stale(const BmsSnapshot_t *snap, TickType_t now_ticks);
static void copy_imu_snapshot(ImuData_t *out);
static void copy_and_clear_gamepad(GamepadMailbox_t *out);
static void copy_gamepad_snapshot(GamepadMailbox_t *out);
static bool is_gamepad_stale(const GamepadMailbox_t *gp, TickType_t now_ticks);
static void save_drive_telem(DriveState_t state, int32_t left_rpm,
                             int32_t right_rpm, int32_t motor_fault,
                             uint32_t can_errors);
static void copy_drive_telem(DriveTelemetry_t *out);
static void stop_motors(float *ramped_left_rpm, float *ramped_right_rpm,
                        int32_t *out_left_rpm, int32_t *out_right_rpm);
static void update_status_led(TickType_t now_ticks, bool estop);
static void publish_debug_status(void);
static void publish_state_telemetry(void);

/* Hardware init */
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_I2C1_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART2_UART_Init(void);

/* ============================================================
 * 7. main()
 * ============================================================ */

/* Start clocks, UARTs, mutexes, tasks, and FreeRTOS scheduler */
int main(void) {
  HAL_Init();
  SystemClock_Config();

  MX_GPIO_Init();
  MX_DMA_Init();
  MX_I2C1_Init();
  MX_USART1_UART_Init();
  MX_USART2_UART_Init();

  osKernelInitialize();
  s_cmd_mutex = xSemaphoreCreateMutex();
  s_bms_mutex = xSemaphoreCreateMutex();
  s_imu_mutex = xSemaphoreCreateMutex();
  s_gamepad_mutex = xSemaphoreCreateMutex();
  osThreadNew(RosTask, NULL, &s_ros_task_attr);
  osThreadNew(ControlTask, NULL, &s_control_task_attr);
  osThreadNew(SensorTask, NULL, &s_sensor_task_attr);
  osThreadNew(GamepadTask, NULL, &s_gamepad_task_attr);
  osThreadNew(ImuTask, NULL, &s_imu_task_attr);
  osKernelStart();

  /* Scheduler never returns */
  while (1) {
  }
}

/* ============================================================
 * 8. TASKS
 * ============================================================ */

/* ------------------------------------------------------------
 * RosTask: micro-ROS agent connection and topic servicing
 * ------------------------------------------------------------ */

/* Connect to the Jetson micro-ROS agent, sync clock, spin topics, and publish telemetry */
static void RosTask(void *argument) {
  (void)argument;

  if (!RosLink_SetupTransportAndAllocator(&huart2)) {
    Error_Handler();
  }

  AgentState_t agent_state = WAITING_AGENT;
  uint32_t last_ping_tick = 0U;
  uint32_t last_batt_tick = 0U;
  uint32_t last_debug_tick = 0U;
  uint32_t last_state_tick = 0U;
  uint32_t last_imu_tick = 0U;
  uint32_t last_sync_tick = 0U;
  uint8_t ping_misses_in_row = 0U; /* Drop link only after PING_MISS_LIMIT misses in a row */

  for (;;) {
    uint32_t now_ms = osKernelGetTickCount();

    /* ------------------------------------------------------------
     * AGENT STATE MACHINE: micro-ROS link to the Jetson agent
     *   WAITING_AGENT      : ping every 200 ms until agent responds
     *   AGENT_AVAILABLE    : create ROS entities and sync session clock
     *   AGENT_CONNECTED    : spin, ping, publish watchdog/battery/state/debug, re-sync
     *   AGENT_DISCONNECTED : mark link down and tear down ROS entities
     * ------------------------------------------------------------ */
    switch (agent_state) {
    /* WAITING_AGENT: ping agent every 200 ms.
     * Leaves when ping succeeds -> AGENT_AVAILABLE */
    case WAITING_AGENT:
      if (RosLink_PingAgent(50, 2)) {
        agent_state = AGENT_AVAILABLE;
      } else {
        osDelay(200);
      }
      break;

    /* AGENT_AVAILABLE: create all ROS entities, sync clock, and mark link up.
     * Leaves on success -> AGENT_CONNECTED, or on failure -> WAITING_AGENT */
    case AGENT_AVAILABLE:
      if (RosLink_Create(ROS_DOMAIN_ID, HEARTBEAT_PERIOD_MS, cmd_vel_cb, mode_cmd_cb, imu_cal_cb)) {
        (void)RosLink_SyncTime(100); /* Leave header.stamp at 0 if sync fails */
        agent_state = AGENT_CONNECTED;
        ping_misses_in_row = 0U;
        last_ping_tick = now_ms;
        last_batt_tick = now_ms;
        last_debug_tick = now_ms;
        last_state_tick = now_ms;
        last_imu_tick = now_ms;
        last_sync_tick = now_ms;
        set_link_state(true);
      } else {
        RosLink_Destroy();
        agent_state = WAITING_AGENT;
      }
      break;

    /* AGENT_CONNECTED: spin executor, publish watchdog changes, publish
     * /stm32/state at 5 Hz, /battery_state and /stm32/debug at 1 Hz,
     * re-sync clock every 60 s, and ping agent every 500 ms.
     * Leaves when periodic ping fails -> AGENT_DISCONNECTED */
    case AGENT_CONNECTED:
      if ((now_ms - last_ping_tick) >= PING_CHECK_PERIOD_MS) {
        last_ping_tick = now_ms;
        if (RosLink_PingAgent(PING_TIMEOUT_MS, 1)) {
          ping_misses_in_row = 0U;
        } else if (++ping_misses_in_row >= PING_MISS_LIMIT) {
          agent_state = AGENT_DISCONNECTED;
          break;
        }
      }

      RosLink_Spin(2);

      bool wd_stopped = false;
      if (consume_watchdog_event(&wd_stopped)) {
        RosLink_PublishWatchdog(wd_stopped);
      }

      if ((now_ms - last_state_tick) >= STATE_PUB_PERIOD_MS) {
        last_state_tick = now_ms;
        publish_state_telemetry();
      }

      if ((now_ms - last_imu_tick) >= IMU_PUB_PERIOD_MS) {
        ImuData_t imu_snap = {0};
        last_imu_tick = now_ms;
        copy_imu_snapshot(&imu_snap);
        RosLink_PublishImu(&imu_snap);
      }

      if ((now_ms - last_batt_tick) >= BATTERY_PUB_PERIOD_MS) {
        BmsSnapshot_t snap = {0};
        last_batt_tick = now_ms;
        copy_bms_snapshot(&snap);
        RosLink_PublishBattery(&snap.data,
                               !is_bms_stale(&snap, xTaskGetTickCount()));
      }

      if ((now_ms - last_debug_tick) >= DEBUG_PUB_PERIOD_MS) {
        last_debug_tick = now_ms;
        publish_debug_status();
      }

      if ((now_ms - last_sync_tick) >= TIME_SYNC_PERIOD_MS) {
        last_sync_tick = now_ms;
        (void)RosLink_SyncTime(100);
      }
      break;

    /* AGENT_DISCONNECTED: clear link flag and destroy ROS entities.
     * Leaves immediately -> WAITING_AGENT */
    case AGENT_DISCONNECTED:
      set_link_state(false);
      RosLink_Destroy();
      agent_state = WAITING_AGENT;
      break;
    }

    osDelay(1);
  }
}

/* ------------------------------------------------------------
 * ControlTask: 50 Hz drive state machine, ramping, and CAN
 * ------------------------------------------------------------ */

/* Run 50 Hz drive loop: CAN setup, 300 ms timeout stop, kinematics, ramp, and motor CAN */
static void ControlTask(void *argument) {
  (void)argument;

  TickType_t last_wake = xTaskGetTickCount();
  const TickType_t period_ticks = pdMS_TO_TICKS(CONTROL_PERIOD_MS);
  const float dt_s = (float)CONTROL_PERIOD_MS / 1000.0f;

  DriveState_t drive_state = DRIVE_INIT;
  float ramped_left_rpm = 0.0f;
  float ramped_right_rpm = 0.0f;
  int32_t left_rpm_cmd = 0;
  int32_t right_rpm_cmd = 0;

  for (;;) {
    vTaskDelayUntil(&last_wake, period_ticks);
    TickType_t now = xTaskGetTickCount();

    /* Read latest gamepad state and button presses once per 20 ms tick */
    GamepadMailbox_t gp = {0};
    if (drive_state != DRIVE_INIT) {
      copy_and_clear_gamepad(&gp);

      /* E-stop (B) ALWAYS wins, in both ROS and Gamepad modes */
      uint8_t ros_mode_cmd = 0U;
      bool ros_mode_req = consume_mode_request(&ros_mode_cmd);

      if (gp.estop_pressed && drive_state != DRIVE_ESTOP && drive_state != DRIVE_FAULT) {
        ramped_left_rpm = 0.0f;
        ramped_right_rpm = 0.0f;
        left_rpm_cmd = 0;
        right_rpm_cmd = 0;
        Motors_EmergencyStop();
        post_watchdog_event(true);
        drive_state = DRIVE_ESTOP;
      } else if (gp.toggle_pressed || ros_mode_req) {
        /* Switch between micro-ROS and Gamepad via GameSir Y or Foxglove /stm32/mode_cmd,
         * always starting from 0 RPM. */
        if (gp.toggle_pressed || ros_mode_cmd == MODE_CMD_TOGGLE) {
          g_control_source = (g_control_source == CONTROL_ROS)
                                 ? CONTROL_GAMEPAD
                                 : CONTROL_ROS;
        } else if (ros_mode_cmd == MODE_CMD_GAMEPAD) {
          g_control_source = CONTROL_GAMEPAD;
        } else {
          g_control_source = CONTROL_ROS;
        }
        if (drive_state == DRIVE_STOPPED || drive_state == DRIVE_RUNNING) {
          stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
          drive_state = DRIVE_STOPPED;
        }
      }
    }

    /* Update board green LED: fast blink = E-stop, slow blink = controller,
     * solid = ROS connected, off = waiting for ROS */
    update_status_led(now, drive_state == DRIVE_ESTOP);

    /* ------------------------------------------------------------
     * DRIVE STATE MACHINE: what the motors are doing right now
     *   DRIVE_INIT    : start CAN and wake both ZLACs (runs once)
     *   DRIVE_STOPPED : no fresh command, so hold 0 RPM
     *   DRIVE_RUNNING : fresh ROS or Gamepad input -> kinematics, ramp, CAN
     *   DRIVE_ESTOP   : quick-stopped by B (press A when neutral to re-arm)
     *   DRIVE_FAULT   : CAN failed to start, so do nothing
     * ------------------------------------------------------------ */
    switch (drive_state) {
    /* INIT: start CAN1 and wake both ZLACs.
     * Leaves on CAN fail -> FAULT, or after bring-up -> STOPPED */
    case DRIVE_INIT:
      if (!Motors_CAN_Init()) {
        drive_state = DRIVE_FAULT;
      } else {
        Motors_BringUp(ZLAC_NODE_ID_1, ZLAC_NODE_ID_2);
        last_wake = xTaskGetTickCount();
        drive_state = DRIVE_STOPPED;
      }
      break;

    /* STOPPED: poll CAN and hold the wheels at 0 RPM.
     * Leaves when active source (ROS or Gamepad) has a fresh command -> RUNNING */
    case DRIVE_STOPPED: {
      (void)Motors_PollCAN();

      bool fresh = false;
      if (g_control_source == CONTROL_ROS) {
        CmdMailbox_t cmd = {0};
        copy_cmd_mailbox(&cmd);
        fresh = !is_cmd_stale(&cmd, now);
      } else {
        fresh = !is_gamepad_stale(&gp, now);
      }

      if (fresh) {
        if (g_control_source == CONTROL_ROS) {
          post_watchdog_event(false);
        }
        drive_state = DRIVE_RUNNING;
      } else {
        stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
      }
      break;
    }

    /* RUNNING: convert active source (ROS or Gamepad) to ramped wheel RPMs over CAN.
     * Leaves on CAN bus-off or stale command -> STOPPED */
    case DRIVE_RUNNING: {
      if (Motors_PollCAN()) { /* true = CAN bus-off fault */
        stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
        drive_state = DRIVE_STOPPED;
        break;
      }

      int32_t target_left = 0, target_right = 0;
      Drive_Mode_t mode = DRIVE_MODE_STOP;

      if (g_control_source == CONTROL_ROS) {
        CmdMailbox_t cmd = {0};
        copy_cmd_mailbox(&cmd);
        if (is_cmd_stale(&cmd, now)) {
          if (cmd.link_up) {
            post_watchdog_event(true);
          }
          stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
          drive_state = DRIVE_STOPPED;
          break;
        }
        Robot_Set_CmdVel(cmd.vx_mps, cmd.wz_radps, &target_left, &target_right, &mode);
      } else {
        if (is_gamepad_stale(&gp, now)) {
          stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
          drive_state = DRIVE_STOPPED;
          break;
        }
        float vx = 0.0f, wz = 0.0f;
        Controller_ToCmdVel(&gp.pad, &vx, &wz, &mode);
        Drive_UGV_With_Mode(vx, wz, mode, &target_left, &target_right);
      }

      Motor_Ramp_Update(&ramped_left_rpm, &ramped_right_rpm,
                        target_left, target_right, dt_s,
                        &left_rpm_cmd, &right_rpm_cmd);
      Motors_SetRPM(left_rpm_cmd, right_rpm_cmd);
      break;
    }

    /* ESTOP: motors halted by Quick Stop (B button).
     * Leaves when controls are neutral and A is pressed -> STOPPED */
    case DRIVE_ESTOP:
      (void)Motors_PollCAN();
      if (gp.rearm_pressed && gp.pad.connected && Controller_IsNeutral(&gp.pad)) {
        Motors_ReleaseEmergencyStop();
        stop_motors(&ramped_left_rpm, &ramped_right_rpm, &left_rpm_cmd, &right_rpm_cmd);
        drive_state = DRIVE_STOPPED;
      }
      break;

    /* FAULT: CAN failed to start, idle without touching motors (LED still updates).
     * Never leaves (requires board reset) */
    case DRIVE_FAULT:
      break;
    }

    /* Share latest drive telemetry for RosTask (/stm32/state and /stm32/debug) */
    save_drive_telem(drive_state, left_rpm_cmd, right_rpm_cmd,
                     Motors_GetFaultCode(), Motors_GetErrorCount());
  }
}

/* ------------------------------------------------------------
 * SensorTask: 1 Hz JBD BMS polling over USART1
 * ------------------------------------------------------------ */

/* Poll BMS at 1 Hz and share BMS info */
static void SensorTask(void *argument) {
  (void)argument;

  if (!Bms_Init(&huart1)) {
    for (;;) {
      osDelay(1000);
    }
  }

  TickType_t last_wake = xTaskGetTickCount();

  /* Read pack info and cell voltages every 1 s; a missing BMS only delays this task */
  for (;;) {
    vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(g_bms_poll_ms));

    BmsData_t sample = {0};
    bool ok_basic = Bms_ReadBasic(&sample, g_bms_timeout_ms);
    bool ok_cells = false;

    if (ok_basic) {
      osDelay(20);
      ok_cells = Bms_ReadCells(&sample, g_bms_timeout_ms);
    }

    bool bms_ok = ok_basic && ok_cells;
    if (xSemaphoreTake(s_bms_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
      s_bms.last_read_ok = bms_ok;
      if (bms_ok) {
        s_bms.data = sample;
        s_bms.last_ok_ticks = xTaskGetTickCount();
        s_bms.valid = true;
      }
      xSemaphoreGive(s_bms_mutex);
    }
  }
}

/* ------------------------------------------------------------
 * GamepadTask: poll USB GameSir controller every 1 ms
 * ------------------------------------------------------------ */

/* Service USB Host HID and save controller inputs + button presses to s_gamepad */
static void GamepadTask(void *argument) {
  (void)argument;

  if (!Controller_Init()) {
    for (;;) {
      osDelay(1000);
    }
  }

  uint16_t prev_btns = 0;
  for (;;) {
    ControllerState_t pad = {0};
    bool got_report = Controller_Poll(&pad);

    if (xSemaphoreTake(s_gamepad_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
      s_gamepad.pad.connected = pad.connected;
      if (!pad.connected) {
        s_gamepad.has_report = false;
        prev_btns = 0;
      } else if (got_report) {
        uint16_t newly_pressed = pad.buttons & (uint16_t)(~prev_btns);
        prev_btns = pad.buttons;

        s_gamepad.pad = pad;
        s_gamepad.last_rx_ticks = xTaskGetTickCount();
        s_gamepad.has_report = true;

        /* B = E-stop, A = re-arm, Y = toggle ROS/Gamepad (leave BACK/START free for dongle mode switch) */
        if ((newly_pressed & BTN_B) != 0U) {
          s_gamepad.estop_pressed = true;
        }
        if ((newly_pressed & BTN_A) != 0U) {
          s_gamepad.rearm_pressed = true;
        }
        if ((newly_pressed & BTN_Y) != 0U) {
          s_gamepad.toggle_pressed = true;
        }
      }
      xSemaphoreGive(s_gamepad_mutex);
    }

    osDelay(1); /* Must be 1 ms (odd) so USBH_HID_SYNC sees odd phost->Timer ticks */
  }
}

/* ------------------------------------------------------------
 * ImuTask: 20 Hz Adafruit BNO085 IMU polling over I2C1
 * ------------------------------------------------------------ */

/* Initialize BNO085 on I2C1 and publish fresh samples to s_imu at 20 Hz */
static void ImuTask(void *argument) {
  (void)argument;

  while (!ImuBno085_Init(&hi2c1)) {
    osDelay(2000);
  }

  TickType_t last_wake = xTaskGetTickCount();

  for (;;) {
    vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(g_imu_poll_ms));

    bool do_tare = false;
    if (xSemaphoreTake(s_imu_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
      do_tare = s_imu_tare_pending;
      s_imu_tare_pending = false;
      xSemaphoreGive(s_imu_mutex);
    }
    if (do_tare) {
      ImuBno085_Tare();
    }

    ImuData_t sample = {0};
    if (ImuBno085_Poll(&sample)) {
      if (xSemaphoreTake(s_imu_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        s_imu = sample;
        xSemaphoreGive(s_imu_mutex);
      }
    }
  }
}

/* ============================================================
 * 9. CALLBACKS
 * ============================================================ */

/* Save incoming /cmd_vel into the command mailbox and echo it back (no CAN here) */
static void cmd_vel_cb(const void *msgin) {
  const geometry_msgs__msg__Twist *msg = (const geometry_msgs__msg__Twist *)msgin;

  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_cmd_mailbox.vx_mps = (float)msg->linear.x;
    s_cmd_mailbox.wz_radps = (float)msg->angular.z;
    s_cmd_mailbox.timestamp_ticks = xTaskGetTickCount();
    s_cmd_mailbox.has_cmd = true;
    xSemaphoreGive(s_cmd_mutex);
  }

  /* Echo back for latency test (ignored by the drive) */
  RosLink_PublishEcho(msg);
}

/* Queue a ROS/Gamepad mode switch request from /stm32/mode_cmd (0=ROS, 1=Gamepad, 2=Toggle) */
static void mode_cmd_cb(const void *msgin) {
  const std_msgs__msg__UInt8 *msg = (const std_msgs__msg__UInt8 *)msgin;

  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_mode_req_value = msg->data;
    s_mode_req_pending = true;
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Queue an IMU tare/zero request from /stm32/imu_cal */
static void imu_cal_cb(const void *msgin) {
  (void)msgin;

  if (xSemaphoreTake(s_imu_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_imu_tare_pending = true;
    xSemaphoreGive(s_imu_mutex);
  }
}

/* ============================================================
 * 10. SMALL HELPERS
 * ============================================================ */

/* Mark ROS link up/down and clear speed command when disconnected */
static void set_link_state(bool link_up) {
  g_ros_connected = link_up;
  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_cmd_mailbox.link_up = link_up;
    if (!link_up) {
      s_cmd_mailbox.has_cmd = false;
      s_cmd_mailbox.vx_mps = 0.0f;
      s_cmd_mailbox.wz_radps = 0.0f;
    }
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Tell RosTask to publish a new /stm32/watchdog state */
static void post_watchdog_event(bool stopped) {
  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_wd_event_stopped = stopped;
    s_wd_event_pending = true;
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Read and clear any pending watchdog update from ControlTask */
static bool consume_watchdog_event(bool *out_stopped) {
  bool pending = false;

  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    if (s_wd_event_pending) {
      pending = true;
      *out_stopped = s_wd_event_stopped;
      s_wd_event_pending = false;
    }
    xSemaphoreGive(s_cmd_mutex);
  }
  return pending;
}

/* Read and clear any pending /stm32/mode_cmd request from RosTask */
static bool consume_mode_request(uint8_t *out_mode_cmd) {
  bool pending = false;

  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    if (s_mode_req_pending) {
      pending = true;
      *out_mode_cmd = s_mode_req_value;
      s_mode_req_pending = false;
    }
    xSemaphoreGive(s_cmd_mutex);
  }
  return pending;
}

/* Copy the latest /cmd_vel mailbox safely under the command mutex */
static void copy_cmd_mailbox(CmdMailbox_t *out_cmd) {
  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out_cmd = s_cmd_mailbox;
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Return true if link is down, no command yet, or command is older than 300 ms */
static bool is_cmd_stale(const CmdMailbox_t *cmd, TickType_t now_ticks) {
  return (!cmd->link_up) || (!cmd->has_cmd) ||
         ((now_ticks - cmd->timestamp_ticks) >= pdMS_TO_TICKS(g_cmd_timeout_ms));
}

/* Copy the latest BMS snapshot safely under the BMS mutex */
static void copy_bms_snapshot(BmsSnapshot_t *out) {
  if (xSemaphoreTake(s_bms_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out = s_bms;
    xSemaphoreGive(s_bms_mutex);
  }
}

/* Return true if no valid BMS reading yet or last reading is older than 3 s */
static bool is_bms_stale(const BmsSnapshot_t *snap, TickType_t now_ticks) {
  return (!snap->valid) ||
         ((now_ticks - snap->last_ok_ticks) >= pdMS_TO_TICKS(g_bms_stale_ms));
}

/* Copy the latest IMU snapshot safely under the IMU mutex */
static void copy_imu_snapshot(ImuData_t *out) {
  if (xSemaphoreTake(s_imu_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out = s_imu;
    xSemaphoreGive(s_imu_mutex);
  }
}

/* Copy gamepad mailbox and clear one-shot button flags under the gamepad mutex */
static void copy_and_clear_gamepad(GamepadMailbox_t *out) {
  if (xSemaphoreTake(s_gamepad_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out = s_gamepad;
    s_gamepad.estop_pressed = false;
    s_gamepad.rearm_pressed = false;
    s_gamepad.toggle_pressed = false;
    xSemaphoreGive(s_gamepad_mutex);
  }
}

/* Copy gamepad mailbox without clearing button flags (for telemetry reads) */
static void copy_gamepad_snapshot(GamepadMailbox_t *out) {
  if (xSemaphoreTake(s_gamepad_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out = s_gamepad;
    xSemaphoreGive(s_gamepad_mutex);
  }
}

/* Return true if controller is disconnected or silent for longer than 250 ms */
static bool is_gamepad_stale(const GamepadMailbox_t *gp, TickType_t now_ticks) {
  return (!gp->pad.connected) || (!gp->has_report) ||
         ((now_ticks - gp->last_rx_ticks) >= pdMS_TO_TICKS(g_gamepad_timeout_ms));
}

/* Save latest ControlTask drive telemetry under the command mutex */
static void save_drive_telem(DriveState_t state, int32_t left_rpm,
                             int32_t right_rpm, int32_t motor_fault,
                             uint32_t can_errors) {
  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    s_drive_telem.drive_state = state;
    s_drive_telem.left_rpm_cmd = left_rpm;
    s_drive_telem.right_rpm_cmd = right_rpm;
    s_drive_telem.motor_fault = motor_fault;
    s_drive_telem.can_error_count = can_errors;
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Copy latest ControlTask drive telemetry under the command mutex */
static void copy_drive_telem(DriveTelemetry_t *out) {
  if (xSemaphoreTake(s_cmd_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    *out = s_drive_telem;
    xSemaphoreGive(s_cmd_mutex);
  }
}

/* Zero software ramps and send 0 RPM to all wheels */
static void stop_motors(float *ramped_left_rpm, float *ramped_right_rpm,
                        int32_t *out_left_rpm, int32_t *out_right_rpm) {
  *ramped_left_rpm = 0.0f;
  *ramped_right_rpm = 0.0f;
  *out_left_rpm = 0;
  *out_right_rpm = 0;
  Motors_Stop();
}

/* Drive board green LED: fast blink = E-stop, slow blink = controller,
 * solid = ROS connected, off = waiting for ROS */
static void update_status_led(TickType_t now_ticks, bool estop) {
  GPIO_PinState pin = GPIO_PIN_RESET;

  if (estop) {
    pin = ((now_ticks / pdMS_TO_TICKS(100)) & 1U) ? GPIO_PIN_SET : GPIO_PIN_RESET;
  } else if (g_control_source == CONTROL_GAMEPAD) {
    pin = ((now_ticks / pdMS_TO_TICKS(250)) & 1U) ? GPIO_PIN_SET : GPIO_PIN_RESET;
  } else if (g_ros_connected) {
    pin = GPIO_PIN_SET;
  }

  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, pin);
}

/* Format drive state, control source, and USB gamepad stats and publish to /stm32/debug */
static void publish_debug_status(void) {
  DriveTelemetry_t telem = {0};
  ControllerDiag_t c = {0};
  char buf[128];

  copy_drive_telem(&telem);
  Controller_GetDiag(&c);
  (void)snprintf(
      buf, sizeof(buf),
      "ds%u src%u %04X:%04X c%02X h%u u%u cb%lu ok%lu b%04X %02X%02X%02X%02X",
      (unsigned)telem.drive_state, (unsigned)g_control_source, (unsigned)c.vid,
      (unsigned)c.pid, (unsigned)c.itf_class, (unsigned)c.hid_state,
      (unsigned)c.urb_state, (unsigned long)c.cb_count,
      (unsigned long)c.ok_count, (unsigned)c.last_btns, c.raw[0], c.raw[1],
      c.raw[2], c.raw[3]);
  RosLink_PublishDebug(buf);
}

/* Snapshot all mailboxes under their mutexes and publish /stm32/state (5 Hz) */
static void publish_state_telemetry(void) {
  CmdMailbox_t cmd = {0};
  DriveTelemetry_t telem = {0};
  GamepadMailbox_t gp = {0};
  BmsSnapshot_t bms = {0};
  int32_t state[STM32_STATE_LEN] = {0};

  copy_cmd_mailbox(&cmd);
  copy_drive_telem(&telem);
  copy_gamepad_snapshot(&gp);
  copy_bms_snapshot(&bms);

  state[STATE_IDX_CONTROL_MODE]     = (int32_t)g_control_source;
  state[STATE_IDX_DRIVE_STATE]      = (int32_t)telem.drive_state;
  state[STATE_IDX_ROS_CONNECTED]    = cmd.link_up ? 1 : 0;
  state[STATE_IDX_PAD_CONNECTED]    = gp.pad.connected ? 1 : 0;
  state[STATE_IDX_LEFT_RPM_CMD]     = telem.left_rpm_cmd;
  state[STATE_IDX_RIGHT_RPM_CMD]    = telem.right_rpm_cmd;
  state[STATE_IDX_LEFT_RPM_ACTUAL]  = RPM_ACTUAL_UNAVAILABLE;
  state[STATE_IDX_RIGHT_RPM_ACTUAL] = RPM_ACTUAL_UNAVAILABLE;
  state[STATE_IDX_MOTOR_FAULT]      = telem.motor_fault;
  state[STATE_IDX_CAN_ERROR_COUNT]  = (int32_t)telem.can_error_count;
  state[STATE_IDX_BMS_OK]           = bms.last_read_ok ? 1 : 0;

  RosLink_PublishState(state);
}

/* ============================================================
 * 11. HARDWARE INIT AND ERROR HANDLER
 * ============================================================ */

/* Set system clock to 84 MHz from internal HSI oscillator */
void SystemClock_Config(void) {
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 16;
  RCC_OscInitStruct.PLL.PLLN = 336;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV4; /* 84 MHz SysClk */
  RCC_OscInitStruct.PLL.PLLQ = 7;             /* 336 / 7 = 48 MHz USB OTG FS clock */
  RCC_OscInitStruct.PLL.PLLR = 2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK) {
    Error_Handler();
  }
  SystemCoreClockUpdate();
}

/* Enable DMA1 and interrupts for USART2 RX/TX (priority 5 = FreeRTOS-safe) */
static void MX_DMA_Init(void) {
  __HAL_RCC_DMA1_CLK_ENABLE();

  HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

  HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);
}

/* Set up I2C1 at 100 kHz on PB6/PB7 for the Adafruit BNO085 IMU */
static void MX_I2C1_Init(void) {
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = I2C1_CLOCK_HZ;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK) {
    Error_Handler();
  }
}

/* Set up USART1 at 9600 8N1 for the JBD BMS */
static void MX_USART1_UART_Init(void) {
  huart1.Instance = USART1;
  huart1.Init.BaudRate = USART1_BAUD_RATE;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK) {
    Error_Handler();
  }
}

/* Set up USART2 at 921600 8N1 for micro-ROS */
static void MX_USART2_UART_Init(void) {
  huart2.Instance = USART2;
  huart2.Init.BaudRate = USART2_BAUD_RATE;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart2) != HAL_OK) {
    Error_Handler();
  }
}

/* Set up Nucleo green LED LD2 (PA5), starting OFF */
static void MX_GPIO_Init(void) {
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();

  /* Start with LD2 off */
  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD2_GPIO_Port, &GPIO_InitStruct);
}

/* TIM6 1 ms interrupt tick for STM32 HAL (USB Host uses hardware SOF interrupt) */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim) {
  if (htim->Instance == TIM6) {
    HAL_IncTick();
  }
}

/* Halt here on a fatal hardware init error */
void Error_Handler(void) {
  __disable_irq();
  while (1) {
  }
}
