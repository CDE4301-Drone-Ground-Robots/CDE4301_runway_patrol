/* ugv_motors.h - CAN1 and ZLAC8015D motor driver toolbox.
 * Does: start CAN1, wake front/rear ZLACs, send RPMs (left negated), poll RX, report CAN/fault status.
 * Does NOT: run tasks, own state machines, or reset software ramps. */

#ifndef UGV_MOTORS_H
#define UGV_MOTORS_H

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 * INCLUDES
 * ============================================================ */
#include <stdbool.h>
#include <stdint.h>

/* ============================================================
 * PUBLIC FUNCTIONS
 * ============================================================ */

/* Start CAN1 at 500 kbps with an accept-all RX filter */
bool Motors_CAN_Init(void);

/* Wake and enable both ZLAC8015D motor drivers in velocity mode */
void Motors_BringUp(uint8_t front_node_id, uint8_t rear_node_id);

/* Send left/right wheel RPMs to both ZLACs (left side negated, forward = +) */
void Motors_SetRPM(int32_t left_rpm, int32_t right_rpm);

/* Send 0 RPM to all four wheels */
void Motors_Stop(void);

/* Send CiA 402 Quick Stop (0x0002) to halt both ZLAC drivers immediately */
void Motors_EmergencyStop(void);

/* Release CiA 402 Quick Stop (0x000F) so both ZLAC drivers can drive again */
void Motors_ReleaseEmergencyStop(void);

/* Read incoming CAN frames and return true if CAN bus-off happened */
bool Motors_PollCAN(void);

/* Return active ZLAC fault code across both drivers (0 if no fault) */
int32_t Motors_GetFaultCode(void);

/* Return cumulative CAN1 error count since startup */
uint32_t Motors_GetErrorCount(void);

#ifdef __cplusplus
}
#endif

#endif /* UGV_MOTORS_H */
