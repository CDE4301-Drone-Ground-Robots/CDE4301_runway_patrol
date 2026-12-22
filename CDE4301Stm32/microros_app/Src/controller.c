/* controller.c - USB GameSir XInput gamepad toolbox (ported from Core/Src/controller.c.bak).
 * Does: run USB Host HID, parse XInput (00 14) reports, apply deadzone/expo/R_min, expose USB diagnostics.
 * Does NOT: run tasks, decide ROS vs Gamepad mode, touch CAN, or touch main.c shared data. */

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "controller.h"
#include "ugv_settings.h"
#include "usbh_core.h"
#include "usbh_hid.h"
#include <math.h>
#include <string.h>

/* ============================================================
 * PRIVATE DATA
 * ============================================================ */
#define STICK_DEADZONE        0.08f
#define TRIGGER_DEADZONE_PCT  3U

static USBH_HandleTypeDef s_usbh;
static volatile bool      s_usbh_ready   = false;
static volatile bool      s_connected    = false;
static volatile bool      s_new_report   = false;
static uint8_t            s_raw_buf[64];
static uint16_t           s_raw_len      = 0;
static uint8_t            s_reenum_tries = 0;
static uint32_t           s_connect_tick = 0;
static volatile uint32_t  s_cb_count     = 0;
static volatile uint32_t  s_ok_count     = 0;
static volatile uint16_t  s_last_btns    = 0;

static void  usbh_user_process(USBH_HandleTypeDef *phost, uint8_t id);
static bool  parse_xinput_report(const uint8_t *data, uint16_t len, ControllerState_t *out);
static float shape_stick(float raw, float deadzone, float expo);

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Start USB OTG FS Host stack for the wireless controller dongle */
bool Controller_Init(void)
{
  s_connected  = false;
  s_new_report = false;

  if (USBH_Init(&s_usbh, usbh_user_process, 0) != USBH_OK ||
      USBH_RegisterClass(&s_usbh, USBH_HID_CLASS) != USBH_OK ||
      USBH_Start(&s_usbh) != USBH_OK) {
    return false;
  }

  s_usbh_ready = true;
  return true;
}

/* Service USB Host; runs multiple steps during enumeration (matching controller.c.bak) */
bool Controller_Poll(ControllerState_t *out)
{
  if (!s_usbh_ready || out == NULL) {
    return false;
  }

  /* Match controller.c.bak's fast enumeration so the dongle never times out XInput */
  if (!s_connected && s_usbh.gState != HOST_IDLE) {
    for (uint8_t i = 0; i < 16U && !s_connected; i++) {
      USBH_Process(&s_usbh);
    }
  } else {
    USBH_Process(&s_usbh);
  }
  out->connected = s_connected;

  /* If GameSir dongle boots in Switch mode (057E:2009), auto re-enumerate to get XInput */
  if (s_connected &&
      s_usbh.device.DevDesc.idVendor == 0x057EU &&
      s_usbh.device.DevDesc.idProduct == 0x2009U &&
      s_reenum_tries < 2U &&
      (HAL_GetTick() - s_connect_tick) >= 300U) {
    s_reenum_tries++;
    s_connected = false;
    (void)USBH_ReEnumerate(&s_usbh);
    out->connected = false;
    return false;
  }

  if (!s_new_report) {
    return false;
  }
  s_new_report = false;

  if (parse_xinput_report(s_raw_buf, s_raw_len, out)) {
    s_ok_count++;
    s_last_btns = out->buttons;
    return true;
  }
  return false;
}

/* Copy live USB Host state and last raw HID report for /stm32/debug */
void Controller_GetDiag(ControllerDiag_t *out)
{
  if (out == NULL) {
    return;
  }
  out->vid       = s_usbh.device.DevDesc.idVendor;
  out->pid       = s_usbh.device.DevDesc.idProduct;
  out->itf_class = s_usbh.device.CfgDesc.Itf_Desc[s_usbh.device.current_interface].bInterfaceClass;
  out->hid_state = 0xFFU;
  out->urb_state = 0xFFU;
  if (s_usbh.pActiveClass != NULL && s_usbh.pActiveClass->pData != NULL) {
    HID_HandleTypeDef *hid = (HID_HandleTypeDef *)s_usbh.pActiveClass->pData;
    out->hid_state = (uint8_t)hid->state;
    out->urb_state = (uint8_t)USBH_LL_GetURBState(&s_usbh, hid->InPipe);
  }
  out->cb_count  = s_cb_count;
  out->ok_count  = s_ok_count;
  out->last_btns = s_last_btns;
  memcpy(out->raw, s_raw_buf, sizeof(out->raw));
}

/* Return true if triggers and steering stick X are inside their neutral deadzones */
bool Controller_IsNeutral(const ControllerState_t *pad)
{
  if (pad == NULL) {
    return true;
  }
  return (pad->lt_pct <= TRIGGER_DEADZONE_PCT) &&
         (pad->rt_pct <= TRIGGER_DEADZONE_PCT) &&
         (fabsf(pad->stick_x) <= STICK_DEADZONE);
}

/* Map triggers and stick into (vx, wz, Drive_Mode_t) with expo and R_min clamp */
void Controller_ToCmdVel(const ControllerState_t *pad,
                         float *out_vx_mps, float *out_wz_radps,
                         Drive_Mode_t *out_mode)
{
  float vx = 0.0f;
  float wz = 0.0f;
  Drive_Mode_t mode = DRIVE_MODE_STOP;

  if (pad != NULL) {
    /* 1. Extract raw throttle [-1.0 .. +1.0]: RT = forward, LT = reverse (stick is steering-only) */
    float raw_throttle = 0.0f;
    if (pad->rt_pct > TRIGGER_DEADZONE_PCT && pad->lt_pct > TRIGGER_DEADZONE_PCT) {
      raw_throttle = 0.0f;
    } else if (pad->rt_pct > TRIGGER_DEADZONE_PCT) {
      raw_throttle = (float)pad->rt_pct / 100.0f;
    } else if (pad->lt_pct > TRIGGER_DEADZONE_PCT) {
      raw_throttle = -((float)pad->lt_pct / 100.0f);
    }

    float wheel_circ_m = 2.0f * 3.14159265f * g_wheel_radius_m;
    bool  turbo_active = ((pad->buttons & BTN_X) != 0U);
    float speed_scale  = turbo_active ? 1.0f : g_gamepad_normal_scale;
    float max_speed_mps = (((float)g_max_wheel_rpm * wheel_circ_m) / 60.0f) * speed_scale;

    /* 2. Apply throttle deadband */
    float abs_th = fabsf(raw_throttle);
    if (abs_th > STICK_DEADZONE) {
      float scaled = (abs_th - STICK_DEADZONE) / (1.0f - STICK_DEADZONE);
      if (scaled > 1.0f) scaled = 1.0f;
      vx = (raw_throttle > 0.0f) ? (scaled * max_speed_mps) : (-scaled * max_speed_mps);
    }

    /* 3. Three-regime steering: Straight, Arc Turn (with R_min clamp), or Spot Turn */
    bool moving       = (fabsf(vx) > 0.05f);
    bool steer_active = (fabsf(pad->stick_x) > STICK_DEADZONE);

    if (moving) {
      if (!steer_active) {
        mode = DRIVE_MODE_STRAIGHT;
        wz   = 0.0f;
      } else {
        mode = DRIVE_MODE_ARC_TURN;
        float shaped = shape_stick(pad->stick_x, STICK_DEADZONE, g_steering_expo);
        float raw_wz = shaped * g_turn_rate_radps;
        float max_wz = fabsf(vx) / g_min_turn_radius_m; /* Keep inner wheel from scrubbing */
        if (raw_wz >  max_wz) raw_wz =  max_wz;
        if (raw_wz < -max_wz) raw_wz = -max_wz;
        wz = raw_wz;
      }
    } else {
      vx = 0.0f;
      if (steer_active) {
        mode = DRIVE_MODE_SPOT_TURN;
        wz   = shape_stick(pad->stick_x, STICK_DEADZONE, g_steering_expo) * g_turn_rate_radps;
      } else {
        mode = DRIVE_MODE_STOP;
        wz   = 0.0f;
      }
    }
  }

  if (out_vx_mps)   *out_vx_mps   = vx;
  if (out_wz_radps) *out_wz_radps = wz;
  if (out_mode)     *out_mode     = mode;
}

/* ============================================================
 * USB HOST HID CALLBACK
 * ============================================================ */

/* Copy each incoming USB HID report into s_raw_buf for Controller_Poll */
void USBH_HID_EventCallback(USBH_HandleTypeDef *phost)
{
  HID_HandleTypeDef *hid = (HID_HandleTypeDef *)phost->pActiveClass->pData;
  if (hid != NULL && hid->pData != NULL) {
    uint16_t len = hid->length;
    if (len > sizeof(s_raw_buf)) {
      len = sizeof(s_raw_buf);
    }
    memcpy(s_raw_buf, hid->pData, len);
    s_raw_len    = len;
    s_cb_count++;
    s_new_report = true;
  }
}

/* ============================================================
 * PRIVATE HELPERS
 * ============================================================ */

/* Track USB controller attach and detach events */
static void usbh_user_process(USBH_HandleTypeDef *phost, uint8_t id)
{
  if (id == HOST_USER_CLASS_ACTIVE) {
    s_connected    = true;
    s_connect_tick = HAL_GetTick();
    if (phost->device.DevDesc.idVendor == 0x045EU &&
        phost->device.DevDesc.idProduct == 0x028EU) {
      s_reenum_tries = 0U; /* Clean XInput lock */
    }
  } else if (id == HOST_USER_DISCONNECTION) {
    s_connected  = false;
    s_new_report = false;
  }
}

/* Apply deadzone and cubic expo curve to an analog stick axis (-1.0 .. +1.0) */
static float shape_stick(float raw, float deadzone, float expo)
{
  float abs_val = fabsf(raw);
  if (abs_val <= deadzone) {
    return 0.0f;
  }

  float scaled = (abs_val - deadzone) / (1.0f - deadzone);
  if (scaled > 1.0f) scaled = 1.0f;

  float shaped = (1.0f - expo) * scaled + expo * (scaled * scaled * scaled);
  return (raw > 0.0f) ? shaped : -shaped;
}

/* Clamp a float to [-1.0, +1.0] */
static float clamp_unit(float v)
{
  if (v >  1.0f) return  1.0f;
  if (v < -1.0f) return -1.0f;
  return v;
}

/* Parse 20-byte XInput report (00 14 ...) from the GameSir wireless dongle */
static bool parse_xinput_report(const uint8_t *data, uint16_t len, ControllerState_t *out)
{
  out->lt_pct  = 0;
  out->rt_pct  = 0;
  out->stick_x = 0.0f;
  out->stick_y = 0.0f;
  out->buttons = 0;

  if (len < 14 || data[0] != 0x00U || data[1] != 0x14U) {
    return false;
  }

  uint8_t dpad   = data[2];
  uint8_t btns   = data[3];
  int16_t raw_lx = (int16_t)((uint16_t)data[6] | ((uint16_t)data[7] << 8));
  int16_t raw_ly = (int16_t)((uint16_t)data[8] | ((uint16_t)data[9] << 8));

  out->lt_pct  = (uint8_t)((uint32_t)data[4] * 100U / 255U);
  out->rt_pct  = (uint8_t)((uint32_t)data[5] * 100U / 255U);
  out->stick_x = clamp_unit((float)raw_lx / 32768.0f);
  out->stick_y = clamp_unit((float)raw_ly / 32768.0f);

  uint16_t b = 0;
  if (btns & 0x10) b |= BTN_A;
  if (btns & 0x20) b |= BTN_B;
  if (btns & 0x40) b |= BTN_X;
  if (btns & 0x80) b |= BTN_Y;
  if (btns & 0x01) b |= BTN_LB;
  if (btns & 0x02) b |= BTN_RB;
  if (dpad & 0x10) b |= BTN_START;
  if (dpad & 0x20) b |= BTN_BACK;
  if (dpad & 0x01) b |= BTN_DPAD_UP;
  if (dpad & 0x02) b |= BTN_DPAD_DOWN;
  if (dpad & 0x04) b |= BTN_DPAD_LEFT;
  if (dpad & 0x08) b |= BTN_DPAD_RIGHT;
  out->buttons = b;
  return true;
}
