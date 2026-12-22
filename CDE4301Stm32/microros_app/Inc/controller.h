/* controller.h - USB GameSir XInput gamepad toolbox (USB Host HID + 3-regime steering).
 * Does: run USB Host, parse XInput reports, map sticks/triggers to (vx, wz), expose USB diagnostics.
 * Does NOT: run tasks, own mode/E-stop state machines, touch CAN, or touch main.c data. */

#ifndef CONTROLLER_H
#define CONTROLLER_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "ugv_kinematics.h"
#include <stdbool.h>
#include <stdint.h>

/* ============================================================
 * PUBLIC CONSTANTS AND TYPES
 * ============================================================ */
#define BTN_A           (1U << 0)
#define BTN_B           (1U << 1)
#define BTN_X           (1U << 2)
#define BTN_Y           (1U << 3)
#define BTN_LB          (1U << 4)
#define BTN_RB          (1U << 5)
#define BTN_START       (1U << 6)
#define BTN_BACK        (1U << 7)
#define BTN_DPAD_UP     (1U << 8)
#define BTN_DPAD_DOWN   (1U << 9)
#define BTN_DPAD_LEFT   (1U << 10)
#define BTN_DPAD_RIGHT  (1U << 11)

typedef struct {
  bool     connected;   /* true while USB controller dongle is active */
  uint8_t  lt_pct;      /* Left trigger 0..100 % (reverse) */
  uint8_t  rt_pct;      /* Right trigger 0..100 % (forward) */
  float    stick_x;     /* Left stick X: -1.0 .. +1.0 (steering only) */
  float    stick_y;     /* Left stick Y: -1.0 .. +1.0 (unused) */
  uint16_t buttons;     /* Bitmask of BTN_* flags */
} ControllerState_t;

/* Live USB Host & HID report diagnostics (published on /stm32/debug) */
typedef struct {
  uint8_t  itf_class;
  uint8_t  hid_state;
  uint8_t  urb_state;
  uint16_t vid;
  uint16_t pid;
  uint32_t cb_count;
  uint32_t ok_count;
  uint16_t last_btns;
  uint8_t  raw[4];
} ControllerDiag_t;

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Start USB OTG FS Host stack for the wireless controller dongle */
bool Controller_Init(void);

/* Service USB Host once; returns true if a fresh controller report was parsed */
bool Controller_Poll(ControllerState_t *out);

/* Return true if triggers and left stick are all inside their neutral deadzones */
bool Controller_IsNeutral(const ControllerState_t *pad);

/* Map triggers and stick into (vx, wz, Drive_Mode_t) with expo and R_min clamp */
void Controller_ToCmdVel(const ControllerState_t *pad,
                         float *out_vx_mps, float *out_wz_radps,
                         Drive_Mode_t *out_mode);

/* Copy live USB Host state and last raw HID report for /stm32/debug */
void Controller_GetDiag(ControllerDiag_t *out);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_H */
