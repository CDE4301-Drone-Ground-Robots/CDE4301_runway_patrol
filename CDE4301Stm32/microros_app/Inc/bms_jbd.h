/* bms_jbd.h - JBD Smart BMS UART toolbox (USART1, non-blocking IT + semaphore).
 * Does: send 0x03/0x04 BMS requests, verify checksum, parse pack & cell data.
 * Does NOT: run tasks, decide poll rate/staleness, or touch main.c shared data. */

#ifndef BMS_JBD_H
#define BMS_JBD_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include "main.h"
#include <stdbool.h>
#include <stdint.h>

/* ============================================================
 * PUBLIC CONSTANTS AND TYPES
 * ============================================================ */
#define BMS_MAX_CELLS           32U
#define BMS_MAX_NTCS            8U

/* JBD protection_status bitmask definitions (from 0x03 basic info) */
#define BMS_PROT_CELL_OV        (1U << 0)
#define BMS_PROT_CELL_UV        (1U << 1)
#define BMS_PROT_PACK_OV        (1U << 2)
#define BMS_PROT_PACK_UV        (1U << 3)
#define BMS_PROT_CHG_OT         (1U << 4)
#define BMS_PROT_CHG_UT         (1U << 5)
#define BMS_PROT_DSG_OT         (1U << 6)
#define BMS_PROT_DSG_UT         (1U << 7)
#define BMS_PROT_CHG_OC         (1U << 8)
#define BMS_PROT_DSG_OC         (1U << 9)
#define BMS_PROT_SHORT_CIRCUIT  (1U << 10)
#define BMS_PROT_IC_ERROR       (1U << 11)
#define BMS_PROT_SW_LOCK_MOS    (1U << 12)

typedef struct {
  float    voltage_v;                   /* Total pack voltage (V) */
  float    current_a;                   /* Pack current (A), + = charging */
  float    remain_ah;                   /* Remaining capacity (Ah) */
  float    nominal_ah;                  /* Nominal capacity (Ah) */
  uint8_t  soc_pct;                     /* State of charge (0..100 %) */
  uint16_t protect_mask;                /* JBD protection status bitmask */
  bool     chg_fet_on;                  /* Charge MOSFET enabled */
  bool     dsg_fet_on;                  /* Discharge MOSFET enabled */
  uint8_t  num_cells;                   /* Series cell count */
  float    cell_v[BMS_MAX_CELLS];       /* Individual cell voltages (V) */
  uint8_t  num_ntcs;                    /* Number of NTC temperature sensors */
  float    temps_c[BMS_MAX_NTCS];       /* NTC temperatures (deg C) */
} BmsData_t;

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Save the BMS UART handle and create the RX wake-up semaphore */
bool Bms_Init(UART_HandleTypeDef *huart);

/* Ask BMS for pack voltage, current, SOC, temps, and fault flags (cmd 0x03) */
bool Bms_ReadBasic(BmsData_t *out, uint32_t timeout_ms);

/* Ask BMS for individual cell voltages in volts (cmd 0x04) */
bool Bms_ReadCells(BmsData_t *out, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* BMS_JBD_H */
