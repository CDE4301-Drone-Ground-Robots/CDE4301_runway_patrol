/* imu_bno085.c - Adafruit BNO085 9-DOF IMU driver toolbox (SH-2 / SHTP over I2C1).
 * Does: reset/init BNO085, enable 20 Hz rotation vector/accel/gyro reports, and read samples.
 * Does NOT: run task loops, own FreeRTOS mutexes, or touch main.c shared data. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "imu_bno085.h"
#include "cmsis_os.h"
#include <string.h>

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
#define BNO085_ADDR_LOW         (0x4AU << 1)
#define BNO085_ADDR_HIGH        (0x4BU << 1)

#define SHTP_CH_EXEC            1U
#define SHTP_CH_CONTROL         2U
#define SHTP_CH_REPORTS         3U

#define SH2_SET_FEATURE_CMD     0xFDU
#define SH2_PRODUCT_ID_REQ      0xF9U
#define SH2_REPORT_ACCEL        0x01U
#define SH2_REPORT_GYRO         0x02U
#define SH2_REPORT_ROT_VEC      0x05U
#define SH2_REPORT_BASE_TS      0xFBU
#define SH2_REPORT_REBASE_TS    0xFAU

#define BNO085_REPORT_US        50000U /* 20 Hz */
#define BNO085_I2C_TIMEOUT_MS   150U
#define SHTP_MAX_PKT_LEN        320U

static I2C_HandleTypeDef *s_hi2c = NULL;
static uint16_t           s_addr_8bit = 0U;
static uint8_t            s_shtp_seq[6] = {0};
static uint8_t            s_rx_buf[SHTP_MAX_PKT_LEN];
static ImuData_t          s_latest = {0};
static float              s_raw_qw = 1.0f;
static float              s_raw_qx = 0.0f;
static float              s_raw_qy = 0.0f;
static float              s_raw_qz = 0.0f;
static float              s_tare_qw = 1.0f;
static float              s_tare_qx = 0.0f;
static float              s_tare_qy = 0.0f;
static float              s_tare_qz = 0.0f;

static int16_t read_le16(const uint8_t *p);
static void    recover_i2c1_bus(void);
static bool    shtp_send(uint8_t channel, const uint8_t *payload, uint16_t len);
static bool    enable_report(uint8_t report_id, uint32_t interval_us);
static void    parse_reports(const uint8_t *buf, uint16_t len);
static bool    shtp_read_one(void);
static bool    try_init_addr(uint16_t addr_8bit);

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Probe 0x4A/0x4B on I2C1, soft-reset BNO085, and enable 20 Hz sensor reports */
bool ImuBno085_Init(I2C_HandleTypeDef *hi2c)
{
  s_hi2c = hi2c;
  memset(&s_latest, 0, sizeof(s_latest));
  if (s_hi2c == NULL) {
    return false;
  }

  recover_i2c1_bus();

  if (try_init_addr(BNO085_ADDR_LOW)) {
    return true;
  }
  if (try_init_addr(BNO085_ADDR_HIGH)) {
    return true;
  }

  s_addr_8bit = 0U;
  return false;
}

/* Drain pending SHTP sensor reports and copy latest reading into out_data */
bool ImuBno085_Poll(ImuData_t *out_data)
{
  if (s_hi2c == NULL || s_addr_8bit == 0U || out_data == NULL) {
    return false;
  }

  for (int i = 0; i < 4; i++) {
    if (!shtp_read_one()) {
      break;
    }
    osDelay(1);
  }

  *out_data = s_latest;
  return s_latest.valid;
}

/* Zero/tare current orientation as level reference (stores conjugate of current quaternion) */
void ImuBno085_Tare(void)
{
  float norm2 = s_raw_qw * s_raw_qw + s_raw_qx * s_raw_qx +
                s_raw_qy * s_raw_qy + s_raw_qz * s_raw_qz;
  if (norm2 > 0.01f) {
    s_tare_qw =  s_raw_qw;
    s_tare_qx = -s_raw_qx;
    s_tare_qy = -s_raw_qy;
    s_tare_qz = -s_raw_qz;
    s_latest.quat_w = 1.0f;
    s_latest.quat_x = 0.0f;
    s_latest.quat_y = 0.0f;
    s_latest.quat_z = 0.0f;
  }
}

/* ============================================================
 * PRIVATE HELPERS
 * ============================================================ */

/* Decode a little-endian signed 16-bit integer */
static int16_t read_le16(const uint8_t *p)
{
  return (int16_t)(((uint16_t)p[1] << 8) | p[0]);
}

/* Clock out any stuck I2C slave on PB6/PB7 and reset I2C1 */
static void recover_i2c1_bus(void)
{
  if (s_hi2c == NULL) {
    return;
  }

  HAL_I2C_DeInit(s_hi2c);

  GPIO_InitTypeDef gpio = {0};
  gpio.Pin   = IMU_SCL_PIN | IMU_SDA_PIN;
  gpio.Mode  = GPIO_MODE_OUTPUT_OD;
  gpio.Pull  = GPIO_PULLUP;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &gpio);

  HAL_GPIO_WritePin(GPIOB, IMU_SDA_PIN, GPIO_PIN_SET);
  HAL_GPIO_WritePin(GPIOB, IMU_SCL_PIN, GPIO_PIN_SET);
  osDelay(1);

  for (int i = 0; i < 9; i++) {
    HAL_GPIO_WritePin(GPIOB, IMU_SCL_PIN, GPIO_PIN_RESET);
    osDelay(1);
    HAL_GPIO_WritePin(GPIOB, IMU_SCL_PIN, GPIO_PIN_SET);
    osDelay(1);
  }

  HAL_GPIO_WritePin(GPIOB, IMU_SDA_PIN, GPIO_PIN_RESET);
  osDelay(1);
  HAL_GPIO_WritePin(GPIOB, IMU_SCL_PIN, GPIO_PIN_SET);
  osDelay(1);
  HAL_GPIO_WritePin(GPIOB, IMU_SDA_PIN, GPIO_PIN_SET);
  osDelay(1);

  __HAL_RCC_I2C1_FORCE_RESET();
  osDelay(1);
  __HAL_RCC_I2C1_RELEASE_RESET();

  HAL_I2C_Init(s_hi2c);
}

/* Send one SHTP packet to the BNO085 over I2C1 */
static bool shtp_send(uint8_t channel, const uint8_t *payload, uint16_t len)
{
  uint16_t total = (uint16_t)(4U + len);
  uint8_t buf[32];
  if (total > sizeof(buf)) {
    return false;
  }

  buf[0] = (uint8_t)(total & 0xFFU);
  buf[1] = (uint8_t)((total >> 8) & 0x7FU);
  buf[2] = channel;
  buf[3] = s_shtp_seq[channel]++;
  if (len > 0U && payload != NULL) {
    memcpy(&buf[4], payload, len);
  }

  return HAL_I2C_Master_Transmit(s_hi2c, s_addr_8bit, buf, total,
                                 BNO085_I2C_TIMEOUT_MS) == HAL_OK;
}

/* Send an SH-2 Set Feature command (0xFD) for a report ID and interval in us */
static bool enable_report(uint8_t report_id, uint32_t interval_us)
{
  uint8_t cmd[17];
  memset(cmd, 0, sizeof(cmd));
  cmd[0] = SH2_SET_FEATURE_CMD;
  cmd[1] = report_id;
  cmd[5] = (uint8_t)(interval_us & 0xFFU);
  cmd[6] = (uint8_t)((interval_us >> 8) & 0xFFU);
  cmd[7] = (uint8_t)((interval_us >> 16) & 0xFFU);
  cmd[8] = (uint8_t)((interval_us >> 24) & 0xFFU);
  return shtp_send(SHTP_CH_CONTROL, cmd, sizeof(cmd));
}

/* Parse batched SH-2 sensor reports from an SHTP Channel 3 packet */
static void parse_reports(const uint8_t *buf, uint16_t len)
{
  if (len <= 4U) {
    return;
  }

  uint16_t idx = 4U;
  while (idx < len) {
    uint8_t rep_id = buf[idx];

    if (rep_id == SH2_REPORT_BASE_TS || rep_id == SH2_REPORT_REBASE_TS) {
      if ((uint16_t)(idx + 5U) > len) {
        break;
      }
      idx = (uint16_t)(idx + 5U);
    } else if (rep_id == SH2_REPORT_ROT_VEC) {
      if ((uint16_t)(idx + 14U) > len) {
        break;
      }
      const float q14 = 1.0f / 16384.0f;
      s_raw_qx = (float)read_le16(&buf[idx + 4U]) * q14;
      s_raw_qy = (float)read_le16(&buf[idx + 6U]) * q14;
      s_raw_qz = (float)read_le16(&buf[idx + 8U]) * q14;
      s_raw_qw = (float)read_le16(&buf[idx + 10U]) * q14;
      /* Apply tare quaternion: q_out = q_tare * q_raw */
      s_latest.quat_w = s_tare_qw * s_raw_qw - s_tare_qx * s_raw_qx - s_tare_qy * s_raw_qy - s_tare_qz * s_raw_qz;
      s_latest.quat_x = s_tare_qw * s_raw_qx + s_tare_qx * s_raw_qw + s_tare_qy * s_raw_qz - s_tare_qz * s_raw_qy;
      s_latest.quat_y = s_tare_qw * s_raw_qy - s_tare_qx * s_raw_qz + s_tare_qy * s_raw_qw + s_tare_qz * s_raw_qx;
      s_latest.quat_z = s_tare_qw * s_raw_qz + s_tare_qx * s_raw_qy - s_tare_qy * s_raw_qx + s_tare_qz * s_raw_qw;
      s_latest.valid  = true;
      idx = (uint16_t)(idx + 14U);
    } else if (rep_id == SH2_REPORT_ACCEL) {
      if ((uint16_t)(idx + 10U) > len) {
        break;
      }
      const float q8 = 1.0f / 256.0f;
      s_latest.accel_x_mps2 = (float)read_le16(&buf[idx + 4U]) * q8;
      s_latest.accel_y_mps2 = (float)read_le16(&buf[idx + 6U]) * q8;
      s_latest.accel_z_mps2 = (float)read_le16(&buf[idx + 8U]) * q8;
      s_latest.valid        = true;
      idx = (uint16_t)(idx + 10U);
    } else if (rep_id == SH2_REPORT_GYRO) {
      if ((uint16_t)(idx + 10U) > len) {
        break;
      }
      const float q9 = 1.0f / 512.0f;
      s_latest.gyro_x_radps = (float)read_le16(&buf[idx + 4U]) * q9;
      s_latest.gyro_y_radps = (float)read_le16(&buf[idx + 6U]) * q9;
      s_latest.gyro_z_radps = (float)read_le16(&buf[idx + 8U]) * q9;
      s_latest.valid        = true;
      idx = (uint16_t)(idx + 10U);
    } else {
      break;
    }
  }
}

/* Read one pending SHTP packet (4-byte header then exact packet length) */
static bool shtp_read_one(void)
{
  uint8_t hdr[4];
  HAL_StatusTypeDef st = HAL_I2C_Master_Receive(s_hi2c, s_addr_8bit, hdr, 4,
                                                BNO085_I2C_TIMEOUT_MS);
  if (st != HAL_OK) {
    if (st == HAL_BUSY || st == HAL_TIMEOUT ||
        (s_hi2c->ErrorCode & HAL_I2C_ERROR_BERR) != 0U) {
      recover_i2c1_bus();
    }
    return false;
  }

  uint16_t pkt_len = (uint16_t)(((uint16_t)hdr[1] << 8) | hdr[0]) & 0x7FFFU;
  if (pkt_len < 4U || pkt_len == 0x7FFFU) {
    return false;
  }

  uint16_t read_len = (pkt_len > SHTP_MAX_PKT_LEN) ? SHTP_MAX_PKT_LEN : pkt_len;
  st = HAL_I2C_Master_Receive(s_hi2c, s_addr_8bit, s_rx_buf, read_len,
                              BNO085_I2C_TIMEOUT_MS);
  if (st != HAL_OK) {
    if (st == HAL_BUSY || st == HAL_TIMEOUT ||
        (s_hi2c->ErrorCode & HAL_I2C_ERROR_BERR) != 0U) {
      recover_i2c1_bus();
    }
    return false;
  }

  if (s_rx_buf[2] == SHTP_CH_REPORTS) {
    parse_reports(s_rx_buf, read_len);
  }
  return true;
}

/* Try soft-resetting and configuring a BNO085 at one 8-bit I2C address */
static bool try_init_addr(uint16_t addr_8bit)
{
  if (HAL_I2C_IsDeviceReady(s_hi2c, addr_8bit, 2, 20) != HAL_OK) {
    return false;
  }

  s_addr_8bit = addr_8bit;
  memset(s_shtp_seq, 0, sizeof(s_shtp_seq));

  /* Soft reset on Channel 1 and drain startup advertisement packets */
  uint8_t reset_cmd = 0x01U;
  (void)shtp_send(SHTP_CH_EXEC, &reset_cmd, 1);
  osDelay(350);

  for (int i = 0; i < 20; i++) {
    if (!shtp_read_one()) {
      break;
    }
    osDelay(5);
  }

  /* Send SH-2 Product ID Request (0xF9, 0x00) */
  uint8_t prod_req[2] = {SH2_PRODUCT_ID_REQ, 0x00U};
  (void)shtp_send(SHTP_CH_CONTROL, prod_req, sizeof(prod_req));
  osDelay(20);
  for (int i = 0; i < 10; i++) {
    if (!shtp_read_one()) {
      break;
    }
    osDelay(5);
  }

  /* Enable 20 Hz Rotation Vector, Accelerometer, and Gyroscope reports */
  if (!enable_report(SH2_REPORT_ROT_VEC, BNO085_REPORT_US)) {
    return false;
  }
  osDelay(20);
  if (!enable_report(SH2_REPORT_ACCEL, BNO085_REPORT_US)) {
    return false;
  }
  osDelay(20);
  if (!enable_report(SH2_REPORT_GYRO, BNO085_REPORT_US)) {
    return false;
  }
  osDelay(20);

  return true;
}
