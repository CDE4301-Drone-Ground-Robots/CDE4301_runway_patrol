/* ugv_motors.c - CAN1 and ZLAC8015D motor driver toolbox.
 * Does: start CAN1, wake front/rear ZLACs, send RPMs (left negated), poll RX, report CAN/fault status.
 * Does NOT: run tasks, own state machines, or reset software ramps. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "ugv_motors.h"
#include "ugv_settings.h"
#include "main.h"
#include "cmsis_os.h"
#include "zlac8015d.h"

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
static CAN_HandleTypeDef s_hcan1;
static uint8_t           s_front_node_id   = 1;
static uint8_t           s_rear_node_id    = 2;
static uint32_t          s_can_error_count = 0U;

static void zlac_init_node_rtos(uint8_t node_id, uint32_t accel_ms, uint32_t decel_ms);

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Start CAN1 at 500 kbps with an accept-all RX filter */
bool Motors_CAN_Init(void)
{
  /* 42 MHz APB1 / (6 * 14 tq) = 500 kbps */
  s_hcan1.Instance                  = CAN1;
  s_hcan1.Init.Prescaler            = 6;
  s_hcan1.Init.Mode                 = CAN_MODE_NORMAL;
  s_hcan1.Init.SyncJumpWidth        = CAN_SJW_1TQ;
  s_hcan1.Init.TimeSeg1             = CAN_BS1_10TQ;
  s_hcan1.Init.TimeSeg2             = CAN_BS2_3TQ;
  s_hcan1.Init.TimeTriggeredMode    = DISABLE;
  s_hcan1.Init.AutoBusOff           = ENABLE;
  s_hcan1.Init.AutoWakeUp           = DISABLE;
  s_hcan1.Init.AutoRetransmission   = DISABLE;
  s_hcan1.Init.ReceiveFifoLocked    = DISABLE;
  s_hcan1.Init.TransmitFifoPriority = DISABLE;
  if (HAL_CAN_Init(&s_hcan1) != HAL_OK) {
    s_can_error_count++;
    return false;
  }

  CAN_FilterTypeDef filter = {0};
  filter.FilterBank           = 0;
  filter.FilterMode           = CAN_FILTERMODE_IDMASK;
  filter.FilterScale          = CAN_FILTERSCALE_32BIT;
  filter.FilterFIFOAssignment = CAN_RX_FIFO0;
  filter.FilterActivation     = CAN_FILTER_ENABLE;
  filter.SlaveStartFilterBank = 14;
  if (HAL_CAN_ConfigFilter(&s_hcan1, &filter) != HAL_OK) {
    s_can_error_count++;
    return false;
  }

  if (HAL_CAN_Start(&s_hcan1) != HAL_OK) {
    s_can_error_count++;
    return false;
  }
  return true;
}

/* Wake and enable both ZLAC8015D motor drivers in velocity mode */
void Motors_BringUp(uint8_t front_node_id, uint8_t rear_node_id)
{
  s_front_node_id = front_node_id;
  s_rear_node_id  = rear_node_id;

  ZLAC8015D_Init(&s_hcan1, s_front_node_id);
  zlac_init_node_rtos(s_front_node_id, g_zlac_accel_ms, g_zlac_decel_ms);
  zlac_init_node_rtos(s_rear_node_id,  g_zlac_accel_ms, g_zlac_decel_ms);
}

/* Send left/right wheel RPMs to both ZLACs (left negated, 1 ms between frames) */
void Motors_SetRPM(int32_t left_rpm, int32_t right_rpm)
{
  ZLAC8015D_Write32_Node(s_front_node_id, ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH1_LEFT,  -left_rpm);
  osDelay(1);
  ZLAC8015D_Write32_Node(s_front_node_id, ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH2_RIGHT,  right_rpm);
  osDelay(1);
  ZLAC8015D_Write32_Node(s_rear_node_id,  ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH1_LEFT,  -left_rpm);
  osDelay(1);
  ZLAC8015D_Write32_Node(s_rear_node_id,  ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH2_RIGHT,  right_rpm);
}

/* Send 0 RPM to all four wheels */
void Motors_Stop(void)
{
  Motors_SetRPM(0, 0);
}

/* Send CiA 402 Quick Stop (0x0002) to halt both ZLAC drivers immediately */
void Motors_EmergencyStop(void)
{
  ZLAC8015D_EmergencyStop_Node(s_front_node_id);
  osDelay(1);
  ZLAC8015D_EmergencyStop_Node(s_rear_node_id);
}

/* Release CiA 402 Quick Stop (0x000F) so both ZLAC drivers can drive again */
void Motors_ReleaseEmergencyStop(void)
{
  ZLAC8015D_ReleaseEmergencyStop_Node(s_front_node_id);
  osDelay(1);
  ZLAC8015D_ReleaseEmergencyStop_Node(s_rear_node_id);
}

/* Read incoming CAN frames and return true if CAN bus-off happened */
bool Motors_PollCAN(void)
{
  CAN_RxHeaderTypeDef rx_hdr;
  uint8_t rx_data[8];

  while (HAL_CAN_GetRxFifoFillLevel(&s_hcan1, CAN_RX_FIFO0) > 0U) {
    if (HAL_CAN_GetRxMessage(&s_hcan1, CAN_RX_FIFO0, &rx_hdr, rx_data) == HAL_OK) {
      ZLAC8015D_ProcessRxMessage(&rx_hdr, rx_data);
    }
  }

  uint32_t can_err = HAL_CAN_GetError(&s_hcan1);
  if (can_err != HAL_CAN_ERROR_NONE) {
    s_can_error_count++;
    HAL_CAN_ResetError(&s_hcan1);
    if ((can_err & HAL_CAN_ERROR_BOF) != 0U) {
      return true;
    }
  }

  return false;
}

/* Return active ZLAC fault code across both drivers (0 if no fault) */
int32_t Motors_GetFaultCode(void)
{
  const ZLAC_NodeStatus_t *front = ZLAC8015D_GetNodeStatus(s_front_node_id);
  const ZLAC_NodeStatus_t *rear  = ZLAC8015D_GetNodeStatus(s_rear_node_id);

  if (front != NULL && front->error_code != 0U) {
    return (int32_t)front->error_code;
  }
  if (rear != NULL && rear->error_code != 0U) {
    return (int32_t)rear->error_code;
  }
  if ((front != NULL && front->has_fault) || (rear != NULL && rear->has_fault)) {
    return 1;
  }
  return 0;
}

/* Return cumulative CAN1 error count since startup */
uint32_t Motors_GetErrorCount(void)
{
  return s_can_error_count;
}

/* ============================================================
 * PRIVATE HELPERS
 * ============================================================ */

/* Clear errors, set velocity mode + ramps, and enable one ZLAC driver */
static void zlac_init_node_rtos(uint8_t node_id, uint32_t accel_ms, uint32_t decel_ms)
{
  ZLAC8015D_ClearError_Node(node_id);
  osDelay(20);

  ZLAC8015D_SendNMT_Node(node_id, 0x01); /* NMT Start Operational */
  osDelay(50);

  ZLAC8015D_Write16_Node(node_id, ZLAC_OBJ_SYNC_ASYNC_FLAG, ZLAC_SUB_ALL, ZLAC_CONTROL_ASYNC);
  osDelay(30);

  ZLAC8015D_Write8_Node(node_id, ZLAC_OBJ_MODES_OF_OPERATION, ZLAC_SUB_ALL, ZLAC_MODE_PROFILE_VELOCITY);
  osDelay(30);

  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_PROFILE_ACCEL, ZLAC_SUB_CH1_LEFT,  (int32_t)accel_ms);
  osDelay(30);
  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_PROFILE_ACCEL, ZLAC_SUB_CH2_RIGHT, (int32_t)accel_ms);
  osDelay(30);

  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_PROFILE_DECEL, ZLAC_SUB_CH1_LEFT,  (int32_t)decel_ms);
  osDelay(30);
  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_PROFILE_DECEL, ZLAC_SUB_CH2_RIGHT, (int32_t)decel_ms);
  osDelay(30);

  /* Enable drive: Shutdown -> Switch On -> Enable Operation */
  ZLAC8015D_Write16_Node(node_id, ZLAC_OBJ_CONTROLWORD, ZLAC_SUB_ALL, ZLAC_CMD_SHUTDOWN);
  osDelay(30);
  ZLAC8015D_Write16_Node(node_id, ZLAC_OBJ_CONTROLWORD, ZLAC_SUB_ALL, ZLAC_CMD_SWITCH_ON);
  osDelay(30);
  ZLAC8015D_Write16_Node(node_id, ZLAC_OBJ_CONTROLWORD, ZLAC_SUB_ALL, ZLAC_CMD_ENABLE_OPERATION);
  osDelay(50);

  /* Start with 0 RPM on both channels */
  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH1_LEFT,  0);
  osDelay(20);
  ZLAC8015D_Write32_Node(node_id, ZLAC_OBJ_TARGET_VELOCITY, ZLAC_SUB_CH2_RIGHT, 0);
  osDelay(20);
}
