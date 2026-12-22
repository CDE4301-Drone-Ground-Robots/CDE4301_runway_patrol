---
trigger: always_on
---

# STM32 firmware style (Gabriel)

## 1. Where things go
- **main.c is the brain.** ALL decisions live in main.c: every state machine, every switch/case, every "if this, then that", the shared data and its mutex, and every FreeRTOS task loop.
- **Other .c files are toolboxes.** They only DO something when main.c calls them (e.g. `Motors_SetRPM`, `Robot_Set_CmdVel`). No decisions about WHEN, no task loops, no state machines, no access to main.c's shared data.
- **Tunable settings are global variables at the top of main.c** (wheel radius, track width, max RPM, ramps, turn radius, timeouts). Modules read them through `extern` declarations in `ugv_settings.h`. That header holds declarations only, never values.
- Values the compiler needs fixed (stack sizes, task priorities, buffer sizes, CAN node IDs, ROS domain) are `#define`s, also at the top of main.c.

## 2. main.c layout: always this order, each part under a banner
```c
/* ============================================================
 * 1. INCLUDES
 * ============================================================ */
```
1. INCLUDES
2. USER SETTINGS: globals you tune to change robot behaviour, grouped (geometry, speed limits, safety, gamepad)
3. FIXED CONSTANTS: #defines (timings, stack sizes, priorities, IDs)
4. STATE MACHINES: one enum per state machine
5. SHARED DATA: mailbox + mutex (only main.c touches these)
6. FUNCTION PROTOTYPES
7. main()
8. TASKS: one sub-banner per task, each containing its switch/case
9. CALLBACKS: ROS subscriptions and timers
10. SMALL HELPERS: used only inside main.c
11. HARDWARE INIT AND ERROR HANDLER: CubeMX-generated code

## 3. Module (.c/.h) layout
- Top comment: what this file does, and what it does NOT do.
- Sections with banners: INCLUDES, PRIVATE DATA, PUBLIC FUNCTIONS (in the order main.c uses them), PRIVATE HELPERS.
- Function names are `Module_Verb` (e.g. `Motors_SetRPM`, `RosLink_Create`).

## 4. Comments: brief and clean
Every function gets a short, plain-English one-line comment (no Doxygen `@brief`/`@param`/`@retval` blocks):
```c
/* Send left/right wheel RPMs to both ZLACs (left negated, forward = +) */
```
```c
/* Poll BMS at 1 Hz and share BMS info */
```
Every switch gets a block above it listing what each case is for, and every case starts with a one-line comment saying what it does and when it is left:
```c
/* ------------------------------------------------------------
 * DRIVE STATE MACHINE: what the motors are doing right now
 *   DRIVE_INIT    : start CAN and wake both ZLACs (runs once)
 *   DRIVE_STOPPED : no fresh command, so hold 0 RPM
 *   DRIVE_RUNNING : fresh /cmd_vel, so kinematics, ramp, CAN
 *   DRIVE_FAULT   : CAN failed to start, so do nothing
 * ------------------------------------------------------------ */
switch (drive_state)
{
    /* STOPPED: hold the wheels at 0 RPM.
     * Leaves when a /cmd_vel newer than the timeout arrives -> RUNNING */
    case DRIVE_STOPPED:
        ...
        break;
}
```
- Comments say WHAT and WHY in one line; don't restate the code.
- Put units in names and comments: `_m`, `_mps`, `_radps`, `_rpm`, `_ms`.
- Only create a setting or `#define` for real config values (rates, timeouts, IDs, pins, limits) — inline obvious small numbers like `osDelay(1)` or `RosLink_PingAgent(50, 2)` directly instead of inventing extra names.

## 5. Naming
- Globals: `g_` prefix. File-private statics: `s_` prefix. Constants: `UPPER_CASE`. State values: `STATE_NAME` (e.g. `DRIVE_RUNNING`).

## 6. Never break
- No printf or other output on USART2 in the micro-ROS build (it is the micro-ROS link).
- No blocking calls (HAL_Delay, polling receives with timeouts, busy waits) in any task; use osDelay.
- Keep the 300 ms /cmd_vel stop, 921600 baud, domain 42, left-side negation.
- Never change behaviour while restructuring or restyling; ask first.