/******************************************************************************
 * @file           : BMS_test.c
 * @brief          : Jiabaida (JBD / Xiaoxiang) Smart BMS UART test (USART1)
 *
 * Wiring (BMS J2 HY2.0-4P -> NUCLEO-F446RE):
 *   Pin 1 (UART-GND) -> GND
 *   Pin 2 (RXD-BMS)  -> PA9  (USART1_TX / Arduino D8)
 *   Pin 3 (TXD-BMS)  -> PA10 (USART1_RX / Arduino D2)
 *   Pin 4 (VDD)      -> DO NOT CONNECT (BT module power output from BMS)
 *
 * Serial Monitor (ST-LINK USART2): 115200 baud, 8N1
 * BMS UART (USART1):               9600 baud, 8N1 (JBD binary protocol)
 ******************************************************************************/

#include "main.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define JBD_START_BYTE       0xDD
#define JBD_READ_BYTE        0xA5
#define JBD_END_BYTE         0x77
#define JBD_CMD_BASIC_INFO   0x03
#define JBD_CMD_CELL_VOLTS   0x04
#define JBD_CMD_HW_VERSION   0x05

#define JBD_MAX_CELLS        32
#define JBD_MAX_NTCS         8
#define JBD_RX_BUF_SIZE      128

typedef struct {
  float    voltage_v;
  float    current_a;
  float    remain_ah;
  float    nominal_ah;
  uint16_t cycles;
  uint16_t prod_year;
  uint8_t  prod_month;
  uint8_t  prod_day;
  uint32_t balance_mask;
  uint16_t protect_mask;
  uint8_t  sw_version;
  uint8_t  soc_pct;
  bool     chg_fet_on;
  bool     dsg_fet_on;
  uint8_t  num_cells;
  uint8_t  num_ntcs;
  float    temps_c[JBD_MAX_NTCS];
} JBD_BasicInfo_t;

typedef struct {
  uint8_t  num_cells;
  uint16_t cell_mv[JBD_MAX_CELLS];
  uint16_t min_mv;
  uint16_t max_mv;
  uint16_t delta_mv;
} JBD_CellVolts_t;

UART_HandleTypeDef huart1;   /* BMS (PA9 TX, PA10 RX, 9600 8N1) */
UART_HandleTypeDef huart2;   /* ST-LINK PC Debug (PA2 TX, PA3 RX, 115200 8N1) */

void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART2_UART_Init(void);

static int  jbd_query(uint8_t cmd, uint8_t *payload, uint8_t max_len);
static bool jbd_read_basic_info(JBD_BasicInfo_t *info);
static bool jbd_read_cell_volts(JBD_CellVolts_t *cells);
static bool jbd_read_hw_version(char *out, size_t out_size);
static void print_protection_flags(uint16_t mask);

int main(void)
{
  HAL_Init();
  SystemClock_Config();
  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_USART1_UART_Init();

  HAL_Delay(200);
  printf("\r\n========================================\r\n");
  printf("  JBD (Jiabaida) Smart BMS Test (USART1)\r\n");
  printf("  PA9 (TX)->BMS Pin2 RXD | PA10 (RX)->BMS Pin3 TXD | GND->Pin1\r\n");
  printf("  USART1: 9600 8N1 | Debug USART2: 115200 8N1\r\n");
  printf("========================================\r\n");

  char hw_ver[40] = {0};
  if (jbd_read_hw_version(hw_ver, sizeof(hw_ver)))
  {
    printf("BMS Hardware/Model: %s\r\n", hw_ver);
  }
  else
  {
    printf("BMS Hardware/Model: (no response yet — retrying in loop)\r\n");
  }

  JBD_BasicInfo_t info;
  JBD_CellVolts_t cells;
  uint32_t sample = 0;

  while (1)
  {
    bool ok_basic = jbd_read_basic_info(&info);
    HAL_Delay(50);
    bool ok_cells = jbd_read_cell_volts(&cells);

    if (ok_basic)
    {
      HAL_GPIO_TogglePin(LD2_GPIO_Port, LD2_Pin);
      sample++;

      printf("\r\n--- BMS Sample #%lu ---\r\n", (unsigned long)sample);
      printf("Pack   : %.2f V | Current: %.2f A | Power: %.1f W | SOC: %u%%\r\n",
             info.voltage_v, info.current_a, info.voltage_v * info.current_a, info.soc_pct);
      printf("Cap    : %.2f / %.2f Ah | Cycles: %u | Cells: %uS | SW: v%u.%u\r\n",
             info.remain_ah, info.nominal_ah, info.cycles, info.num_cells,
             (info.sw_version >> 4) & 0x0FU, info.sw_version & 0x0FU);
      printf("MOSFET : CHG=%s  DSG=%s | BalanceMask: 0x%08lX\r\n",
             info.chg_fet_on ? "ON" : "OFF",
             info.dsg_fet_on ? "ON" : "OFF",
             (unsigned long)info.balance_mask);

      printf("Protect: 0x%04X (", info.protect_mask);
      print_protection_flags(info.protect_mask);
      printf(")\r\n");

      printf("Temps  :");
      for (uint8_t i = 0; i < info.num_ntcs; i++)
      {
        printf(" T%u=%.1fC", (unsigned)(i + 1U), info.temps_c[i]);
      }
      printf("\r\n");
    }
    else
    {
      HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);
      printf("[BMS] No valid Basic Info (0x03) reply. Check GND, TX/RX swap, and BMS wake state.\r\n");
    }

    if (ok_cells && cells.num_cells > 0U)
    {
      printf("Cells  : min=%u mV | max=%u mV | delta=%u mV\r\n",
             cells.min_mv, cells.max_mv, cells.delta_mv);
      for (uint8_t i = 0; i < cells.num_cells; i++)
      {
        printf("  C%02u: %.3f V", (unsigned)(i + 1U), cells.cell_mv[i] * 0.001f);
        if (((i + 1U) % 4U == 0U) || (i + 1U == cells.num_cells))
        {
          printf("\r\n");
        }
      }
    }

    HAL_Delay(1000);
  }
}

/* ============================================================================
 * JBD Smart BMS Protocol Implementation
 * Request : [0xDD] [0xA5] [CMD] [0x00] [CHK_H] [CHK_L] [0x77]
 * Response: [0xDD] [CMD] [STATUS] [LEN] [DATA...] [CHK_H] [CHK_L] [0x77]
 * Checksum: (0x10000 - sum) & 0xFFFF
 *   Request sum  = CMD + LEN + sum(DATA)
 *   Response sum = STATUS + LEN + sum(DATA)
 * ============================================================================ */
static uint16_t be16_u(const uint8_t *p)
{
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int16_t be16_s(const uint8_t *p)
{
  return (int16_t)be16_u(p);
}

static void uart1_flush_rx(void)
{
  /* Clear any overrun/framing/noise flags and drain stale bytes */
  __HAL_UART_CLEAR_OREFLAG(&huart1);
  __HAL_UART_CLEAR_FEFLAG(&huart1);
  __HAL_UART_CLEAR_NEFLAG(&huart1);
  uint8_t dummy;
  while (HAL_UART_Receive(&huart1, &dummy, 1, 2) == HAL_OK)
  {
  }
}

static int jbd_query(uint8_t cmd, uint8_t *payload, uint8_t max_len)
{
  uint16_t req_chk = (uint16_t)(0x10000U - (uint16_t)cmd);
  uint8_t req[7] = {
    JBD_START_BYTE,
    JBD_READ_BYTE,
    cmd,
    0x00,
    (uint8_t)(req_chk >> 8),
    (uint8_t)(req_chk & 0xFFU),
    JBD_END_BYTE
  };

  uart1_flush_rx();

  if (HAL_UART_Transmit(&huart1, req, sizeof(req), 100) != HAL_OK)
  {
    printf("[BMS] UART1 TX error\r\n");
    return -1;
  }

  /* Wait for start byte 0xDD */
  uint8_t b = 0;
  uint32_t t0 = HAL_GetTick();
  bool got_start = false;
  while ((HAL_GetTick() - t0) < 300U)
  {
    if (HAL_UART_Receive(&huart1, &b, 1, 20) == HAL_OK)
    {
      if (b == JBD_START_BYTE)
      {
        got_start = true;
        break;
      }
    }
  }
  if (!got_start)
  {
    return -1;
  }

  /* Receive header: [CMD] [STATUS] [LEN] */
  uint8_t hdr[3] = {0};
  if (HAL_UART_Receive(&huart1, hdr, 3, 150) != HAL_OK)
  {
    printf("[BMS] Timeout reading header for cmd 0x%02X\r\n", cmd);
    return -1;
  }

  uint8_t rx_cmd    = hdr[0];
  uint8_t rx_status = hdr[1];
  uint8_t rx_len    = hdr[2];

  if (rx_cmd != cmd || rx_status != 0x00U || rx_len > max_len)
  {
    printf("[BMS] Bad header: cmd=0x%02X (exp 0x%02X) status=0x%02X len=%u\r\n",
           rx_cmd, cmd, rx_status, rx_len);
    return -1;
  }

  /* Receive payload + 2-byte checksum + 0x77 end marker */
  uint8_t tail[JBD_RX_BUF_SIZE + 3];
  uint16_t rem = (uint16_t)rx_len + 3U;
  if (HAL_UART_Receive(&huart1, tail, rem, 300) != HAL_OK)
  {
    printf("[BMS] Timeout reading %u bytes for cmd 0x%02X\r\n", rem, cmd);
    return -1;
  }

  if (tail[rx_len + 2U] != JBD_END_BYTE)
  {
    printf("[BMS] Bad end byte: 0x%02X (exp 0x77)\r\n", tail[rx_len + 2U]);
    return -1;
  }

  /* Verify JBD response checksum over STATUS + LEN + DATA */
  uint16_t sum = (uint16_t)rx_status + (uint16_t)rx_len;
  for (uint8_t i = 0; i < rx_len; i++)
  {
    sum += tail[i];
  }
  uint16_t calc_chk = (uint16_t)(0x10000U - sum);
  uint16_t rx_chk   = be16_u(&tail[rx_len]);

  if (calc_chk != rx_chk)
  {
    printf("[BMS] Checksum mismatch for cmd 0x%02X: got 0x%04X, calc 0x%04X\r\n",
           cmd, rx_chk, calc_chk);
    return -1;
  }

  memcpy(payload, tail, rx_len);
  return (int)rx_len;
}

static bool jbd_read_basic_info(JBD_BasicInfo_t *info)
{
  uint8_t d[JBD_RX_BUF_SIZE];
  int len = jbd_query(JBD_CMD_BASIC_INFO, d, sizeof(d));
  if (len < 23)
  {
    return false;
  }

  memset(info, 0, sizeof(*info));
  info->voltage_v  = be16_u(&d[0]) * 0.01f;
  info->current_a  = be16_s(&d[2]) * 0.01f;
  info->remain_ah  = be16_u(&d[4]) * 0.01f;
  info->nominal_ah = be16_u(&d[6]) * 0.01f;
  info->cycles     = be16_u(&d[8]);

  uint16_t pdate   = be16_u(&d[10]);
  info->prod_year  = (uint16_t)(2000U + (pdate >> 9));
  info->prod_month = (uint8_t)((pdate >> 5) & 0x0FU);
  info->prod_day   = (uint8_t)(pdate & 0x1FU);

  uint16_t bal_lo    = be16_u(&d[12]);
  uint16_t bal_hi    = be16_u(&d[14]);
  info->balance_mask = ((uint32_t)bal_hi << 16) | bal_lo;

  info->protect_mask = be16_u(&d[16]);
  info->sw_version   = d[18];
  info->soc_pct      = d[19];
  info->chg_fet_on   = (d[20] & 0x01U) != 0U;
  info->dsg_fet_on   = (d[20] & 0x02U) != 0U;
  info->num_cells    = d[21];
  info->num_ntcs     = d[22];

  if (info->num_ntcs > JBD_MAX_NTCS)
  {
    info->num_ntcs = JBD_MAX_NTCS;
  }

  for (uint8_t i = 0; i < info->num_ntcs; i++)
  {
    int idx = 23 + (2 * (int)i);
    if (idx + 1 < len)
    {
      uint16_t raw_k = be16_u(&d[idx]);
      info->temps_c[i] = ((float)raw_k - 2731.0f) * 0.1f;
    }
  }

  return true;
}

static bool jbd_read_cell_volts(JBD_CellVolts_t *cells)
{
  uint8_t d[JBD_RX_BUF_SIZE];
  int len = jbd_query(JBD_CMD_CELL_VOLTS, d, sizeof(d));
  if (len < 2)
  {
    return false;
  }

  memset(cells, 0, sizeof(*cells));
  uint8_t n = (uint8_t)(len / 2);
  if (n > JBD_MAX_CELLS)
  {
    n = JBD_MAX_CELLS;
  }

  cells->num_cells = n;
  cells->min_mv    = 0xFFFFU;
  cells->max_mv    = 0U;

  for (uint8_t i = 0; i < n; i++)
  {
    uint16_t mv = be16_u(&d[2U * i]);
    cells->cell_mv[i] = mv;
    if (mv < cells->min_mv) cells->min_mv = mv;
    if (mv > cells->max_mv) cells->max_mv = mv;
  }

  cells->delta_mv = (cells->max_mv >= cells->min_mv) ? (uint16_t)(cells->max_mv - cells->min_mv) : 0U;
  return true;
}

static bool jbd_read_hw_version(char *out, size_t out_size)
{
  uint8_t d[JBD_RX_BUF_SIZE];
  int len = jbd_query(JBD_CMD_HW_VERSION, d, sizeof(d));
  if (len <= 0 || out_size < 2U)
  {
    return false;
  }

  size_t copy_len = ((size_t)len < (out_size - 1U)) ? (size_t)len : (out_size - 1U);
  memcpy(out, d, copy_len);
  out[copy_len] = '\0';
  return true;
}

static void print_protection_flags(uint16_t mask)
{
  if (mask == 0U)
  {
    printf("OK");
    return;
  }

  static const char *const names[13] = {
    "CellOV", "CellUV", "PackOV", "PackUV",
    "ChgOT",  "ChgUT",  "DsgOT",  "DsgUT",
    "ChgOC",  "DsgOC",  "Short",  "IC_Err",
    "SwLockMOS"
  };

  bool first = true;
  for (uint8_t bit = 0; bit < 13U; bit++)
  {
    if ((mask & (1U << bit)) != 0U)
    {
      if (!first) printf(",");
      printf("%s", names[bit]);
      first = false;
    }
  }
}

/* ============================================================================
 * STM32 Hardware Init (USART2 debug printf, USART1 BMS 9600, LD2, 84 MHz Clock)
 * ============================================================================ */
int __io_putchar(int ch)
{
  HAL_UART_Transmit(&huart2, (uint8_t *)&ch, 1, HAL_MAX_DELAY);
  return ch;
}

static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_GPIOA_CLK_ENABLE();
  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);
  g.Pin   = LD2_Pin;
  g.Mode  = GPIO_MODE_OUTPUT_PP;
  g.Pull  = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD2_GPIO_Port, &g);
}

static void MX_USART1_UART_Init(void)
{
  huart1.Instance          = USART1;
  huart1.Init.BaudRate     = 9600;
  huart1.Init.WordLength   = UART_WORDLENGTH_8B;
  huart1.Init.StopBits     = UART_STOPBITS_1;
  huart1.Init.Parity       = UART_PARITY_NONE;
  huart1.Init.Mode         = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK) Error_Handler();
}

static void MX_USART2_UART_Init(void)
{
  huart2.Instance          = USART2;
  huart2.Init.BaudRate     = 115200;
  huart2.Init.WordLength   = UART_WORDLENGTH_8B;
  huart2.Init.StopBits     = UART_STOPBITS_1;
  huart2.Init.Parity       = UART_PARITY_NONE;
  huart2.Init.Mode         = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart2) != HAL_OK) Error_Handler();
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef osc = {0};
  RCC_ClkInitTypeDef clk = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

  osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
  osc.HSIState            = RCC_HSI_ON;
  osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  osc.PLL.PLLState        = RCC_PLL_ON;
  osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
  osc.PLL.PLLM            = 16;
  osc.PLL.PLLN            = 336;
  osc.PLL.PLLP            = RCC_PLLP_DIV4;
  osc.PLL.PLLQ            = 2;
  osc.PLL.PLLR            = 2;
  if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();

  clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
  clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
  clk.APB1CLKDivider = RCC_HCLK_DIV2;
  clk.APB2CLKDivider = RCC_HCLK_DIV1;
  if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2) != HAL_OK) Error_Handler();
  SystemCoreClockUpdate();
}

void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
  GPIO_InitTypeDef g = {0};

  if (huart->Instance == USART1)
  {
    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    g.Pin       = BMS_TX_PIN | BMS_RX_PIN;
    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_PULLUP;   /* Keep RX idle high when BMS cable is unplugged */
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(BMS_TX_PORT, &g);
  }
  else if (huart->Instance == USART2)
  {
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    g.Pin       = USART_TX_Pin | USART_RX_Pin;
    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_NOPULL;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &g);
  }
}

void Error_Handler(void)
{
  __disable_irq();
  while (1) {}
}
