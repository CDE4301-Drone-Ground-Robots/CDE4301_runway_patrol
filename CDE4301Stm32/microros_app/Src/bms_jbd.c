/* bms_jbd.c - JBD Smart BMS UART toolbox (USART1, non-blocking IT + semaphore).
 * Does: talk JBD 0x03/0x04 protocol and sleep while waiting for reply.
 * Does NOT: run tasks, decide when to poll, or touch main.c shared data. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "bms_jbd.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <stddef.h>

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
#define BMS_RX_BUF_SIZE         160U    /* Enough for 32S cells + framing */

static UART_HandleTypeDef *s_huart = NULL;
static SemaphoreHandle_t   s_rx_sem = NULL;
static uint8_t             s_tx_buf[7];
static uint8_t             s_rx_buf[BMS_RX_BUF_SIZE];
static volatile uint16_t   s_rx_len = 0U;
static volatile bool       s_rx_err = false;

static uint16_t be16_u(const uint8_t *p);
static int16_t  be16_s(const uint8_t *p);
static void     flush_uart_rx_flags(void);
static int      jbd_transact(uint8_t cmd, uint32_t timeout_ms,
                             const uint8_t **out_payload);

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Save the BMS UART handle and create the RX wake-up semaphore */
bool Bms_Init(UART_HandleTypeDef *huart)
{
  if (huart == NULL) {
    return false;
  }

  s_huart = huart;
  if (s_rx_sem == NULL) {
    s_rx_sem = xSemaphoreCreateBinary();
  }
  return (s_rx_sem != NULL);
}

/* Ask BMS for pack voltage, current, SOC, temps, and fault flags (cmd 0x03) */
bool Bms_ReadBasic(BmsData_t *out, uint32_t timeout_ms)
{
  const uint8_t *d = NULL;
  int len = jbd_transact(0x03, timeout_ms, &d);
  if (out == NULL || len < 23 || d == NULL) {
    return false;
  }

  out->voltage_v    = be16_u(&d[0]) * 0.01f;  /* 10 mV -> V */
  out->current_a    = be16_s(&d[2]) * 0.01f;  /* 10 mA -> A */
  out->remain_ah    = be16_u(&d[4]) * 0.01f;  /* 10 mAh -> Ah */
  out->nominal_ah   = be16_u(&d[6]) * 0.01f;  /* 10 mAh -> Ah */
  out->protect_mask = be16_u(&d[16]);
  out->soc_pct      = d[19];
  out->chg_fet_on   = (d[20] & 0x01U) != 0U;
  out->dsg_fet_on   = (d[20] & 0x02U) != 0U;
  out->num_cells    = d[21];

  uint8_t ntcs = (d[22] <= BMS_MAX_NTCS) ? d[22] : BMS_MAX_NTCS;
  out->num_ntcs = ntcs;

  for (uint8_t i = 0; i < ntcs; i++) {
    int idx = 23 + (2 * i);
    out->temps_c[i] = ((idx + 1) < len)
        ? ((float)be16_u(&d[idx]) - 2731.0f) * 0.1f   /* 0.1 K -> deg C */
        : 0.0f;
  }

  return true;
}

/* Ask BMS for individual cell voltages in volts (cmd 0x04) */
bool Bms_ReadCells(BmsData_t *out, uint32_t timeout_ms)
{
  const uint8_t *d = NULL;
  int len = jbd_transact(0x04, timeout_ms, &d);
  if (out == NULL || len < 2 || (len % 2) != 0 || d == NULL) {
    return false;
  }

  uint8_t count = (uint8_t)(len / 2);
  if (count > BMS_MAX_CELLS) {
    count = BMS_MAX_CELLS;
  }

  out->num_cells = count;
  for (uint8_t i = 0; i < count; i++) {
    out->cell_v[i] = be16_u(&d[2 * i]) * 0.001f;  /* mV -> V */
  }

  return true;
}

/* ============================================================
 * HAL UART INTERRUPT CALLBACKS (USART1 BMS + USART2 micro-ROS error restart)
 * ============================================================ */

/* Wake SensorTask when a full USART1 BMS reply arrives */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
  if (huart->Instance == USART1 && s_rx_sem != NULL) {
    BaseType_t higher_woken = pdFALSE;
    s_rx_len = Size;
    xSemaphoreGiveFromISR(s_rx_sem, &higher_woken);
    portYIELD_FROM_ISR(higher_woken);
  }
}

/* micro-ROS transport hook (dma_transport.c): restarts USART2 RX DMA */
void cubemx_transport_on_uart_error(UART_HandleTypeDef *huart);

/* Wake SensorTask on a USART1 line error; restart micro-ROS RX on a USART2 error */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART2) {
    cubemx_transport_on_uart_error(huart);
    return;
  }
  if (huart->Instance == USART1 && s_rx_sem != NULL) {
    BaseType_t higher_woken = pdFALSE;
    s_rx_len = 0U;
    s_rx_err = true;
    xSemaphoreGiveFromISR(s_rx_sem, &higher_woken);
    portYIELD_FROM_ISR(higher_woken);
  }
}

/* ============================================================
 * PRIVATE HELPERS
 * ============================================================ */

/* Read unsigned 16-bit big-endian value from 2 bytes */
static uint16_t be16_u(const uint8_t *p)
{
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/* Read signed 16-bit big-endian value from 2 bytes */
static int16_t be16_s(const uint8_t *p)
{
  return (int16_t)be16_u(p);
}

/* Clear old USART1 error flags and throw away leftover RX bytes */
static void flush_uart_rx_flags(void)
{
  __HAL_UART_CLEAR_OREFLAG(s_huart);
  __HAL_UART_CLEAR_FEFLAG(s_huart);
  __HAL_UART_CLEAR_NEFLAG(s_huart);
  __HAL_UART_CLEAR_IDLEFLAG(s_huart);
  while (__HAL_UART_GET_FLAG(s_huart, UART_FLAG_RXNE) != RESET) {
    (void)s_huart->Instance->DR;
  }
}

/* Send one JBD query, sleep for the reply, and check start/end/checksum */
static int jbd_transact(uint8_t cmd, uint32_t timeout_ms,
                        const uint8_t **out_payload)
{
  if (s_huart == NULL || s_rx_sem == NULL || out_payload == NULL) {
    return -1;
  }

  /* Ensure clean UART state and clear any leftover semaphore signal */
  (void)HAL_UART_AbortReceive(s_huart);
  flush_uart_rx_flags();
  (void)xSemaphoreTake(s_rx_sem, 0);
  s_rx_len = 0U;
  s_rx_err = false;

  /* Build 7-byte JBD request: DD A5 <cmd> 00 <chk_hi> <chk_lo> 77 */
  uint16_t req_chk = (uint16_t)(0x10000U - cmd);
  s_tx_buf[0] = 0xDD;
  s_tx_buf[1] = 0xA5;
  s_tx_buf[2] = cmd;
  s_tx_buf[3] = 0x00;
  s_tx_buf[4] = (uint8_t)(req_chk >> 8);
  s_tx_buf[5] = (uint8_t)(req_chk & 0xFFU);
  s_tx_buf[6] = 0x77;

  /* Arm ReceiveToIdle BEFORE TX so the first reply byte cannot be missed */
  if (HAL_UARTEx_ReceiveToIdle_IT(s_huart, s_rx_buf, BMS_RX_BUF_SIZE) != HAL_OK) {
    return -1;
  }

  if (HAL_UART_Transmit_IT(s_huart, s_tx_buf, 7) != HAL_OK) {
    (void)HAL_UART_AbortReceive(s_huart);
    return -1;
  }

  /* Sleep until IDLE/buffer-full/error ISR gives the semaphore, or timeout */
  if (xSemaphoreTake(s_rx_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
    (void)HAL_UART_AbortReceive(s_huart);
    (void)HAL_UART_AbortTransmit(s_huart);
    return -1;
  }

  if (s_rx_err) {
    (void)HAL_UART_AbortReceive(s_huart);
    return -1;
  }

  /* Reply format: DD <cmd> <status> <len> <data...> <chk_hi> <chk_lo> 77 (min 7 B) */
  uint16_t rx_len = s_rx_len;
  if (rx_len < 7 || rx_len > BMS_RX_BUF_SIZE) {
    return -1;
  }

  /* Find 0xDD start byte (skips any glitch byte on cable replug) */
  uint16_t start = 0;
  while ((start + 7) <= rx_len && s_rx_buf[start] != 0xDD) {
    start++;
  }
  if ((start + 7) > rx_len || s_rx_buf[start] != 0xDD) {
    return -1;
  }

  const uint8_t *frame = &s_rx_buf[start];
  uint8_t rx_cmd      = frame[1];
  uint8_t rx_status   = frame[2];
  uint8_t payload_len = frame[3];
  uint16_t frame_len  = 4U + payload_len + 3U;

  if (rx_cmd != cmd || rx_status != 0x00 || (start + frame_len) > rx_len) {
    return -1;
  }

  if (frame[4 + payload_len + 2] != 0x77) {
    return -1;
  }

  /* Checksum = 0x10000 - sum(status + len + data) */
  uint16_t sum = (uint16_t)rx_status + payload_len;
  for (uint8_t i = 0; i < payload_len; i++) {
    sum = (uint16_t)(sum + frame[4 + i]);
  }
  if ((uint16_t)(0x10000U - sum) != be16_u(&frame[4 + payload_len])) {
    return -1;
  }

  *out_payload = &frame[4];
  return (int)payload_len;
}
