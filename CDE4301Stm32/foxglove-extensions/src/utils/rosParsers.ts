import {
  BatteryStateMsg,
  ControlModeLabel,
  DriveStateLabel,
  Int32MultiArrayMsg,
  ParsedStm32State,
  Quat,
} from "../types/ros";

/* Authoritative physical constants from microros_app/Src/main.c */
export const UGV_WHEEL_RADIUS_M = 0.1315;
export const UGV_TRACK_WIDTH_M = 0.575;
export const RPM_ACTUAL_UNAVAILABLE = -9999;

/* Parse 11-element /stm32/state Int32MultiArray per microros_app/Inc/ros_link.h */
export function parseStm32State(msg: Int32MultiArrayMsg | null | undefined): ParsedStm32State | null {
  if (!msg?.data || msg.data.length < 11) {
    return null;
  }
  const d = msg.data;
  const controlModeRaw = Number(d[0]);
  const driveStateRaw = Number(d[1]);

  let controlMode: ControlModeLabel = "UNKNOWN";
  if (controlModeRaw === 0) controlMode = "AUTONOMOUS";
  else if (controlModeRaw === 1) controlMode = "MANUAL";

  const driveMap: Record<number, DriveStateLabel> = {
    0: "INIT",
    1: "STOPPED",
    2: "RUNNING",
    3: "ESTOP",
    4: "FAULT",
  };

  const leftAct = Number(d[6]);
  const rightAct = Number(d[7]);

  return {
    controlModeRaw,
    controlMode,
    driveStateRaw,
    driveState: driveMap[driveStateRaw] ?? "UNKNOWN",
    rosConnected: Number(d[2]) !== 0,
    padConnected: Number(d[3]) !== 0,
    leftRpmCmd: Number(d[4]),
    rightRpmCmd: Number(d[5]),
    leftRpmActual: leftAct === RPM_ACTUAL_UNAVAILABLE ? null : leftAct,
    rightRpmActual: rightAct === RPM_ACTUAL_UNAVAILABLE ? null : rightAct,
    motorFault: Number(d[8]),
    canErrorCount: Number(d[9]),
    bmsOk: Number(d[10]) !== 0,
  };
}

export function rpmToMps(rpm: number, wheelRadiusM = UGV_WHEEL_RADIUS_M): number {
  return (rpm * 2 * Math.PI * wheelRadiusM) / 60;
}

export function mpsToKmh(mps: number): number {
  return mps * 3.6;
}

export function effectiveWheelRpms(s: ParsedStm32State): {
  left: number;
  right: number;
  isActual: boolean;
} {
  if (s.leftRpmActual !== null && s.rightRpmActual !== null) {
    return { left: s.leftRpmActual, right: s.rightRpmActual, isActual: true };
  }
  return { left: s.leftRpmCmd, right: s.rightRpmCmd, isActual: false };
}

/* Quaternion -> Roll, Pitch, Yaw in degrees (ZYX / REP-103 aerospace convention) */
export function quatToEulerDeg(q: Quat | undefined): {
  rollDeg: number;
  pitchDeg: number;
  yawDeg: number;
} {
  if (!q) {
    return { rollDeg: 0, pitchDeg: 0, yawDeg: 0 };
  }
  const { x, y, z, w } = q;
  const sinrCosp = 2 * (w * x + y * z);
  const cosrCosp = 1 - 2 * (x * x + y * y);
  const roll = Math.atan2(sinrCosp, cosrCosp);

  const sinp = Math.max(-1, Math.min(1, 2 * (w * y - z * x)));
  const pitch = Math.asin(sinp);

  const sinyCosp = 2 * (w * z + x * y);
  const cosyCosp = 1 - 2 * (y * y + z * z);
  const yaw = Math.atan2(sinyCosp, cosyCosp);

  const r2d = 180 / Math.PI;
  return { rollDeg: roll * r2d, pitchDeg: pitch * r2d, yawDeg: yaw * r2d };
}

/* ROS 2 sensor_msgs/BatteryState power_supply_health enum labels */
export function batteryHealthLabel(code: number | undefined): string {
  switch (code) {
    case 1:
      return "GOOD";
    case 2:
      return "OVERHEAT";
    case 3:
      return "DEAD";
    case 4:
      return "OVERVOLTAGE";
    case 5:
      return "UNSPEC FAILURE";
    case 6:
      return "COLD";
    case 7:
      return "WATCHDOG EXPIRE";
    case 8:
      return "SAFETY TIMER";
    default:
      return "UNKNOWN";
  }
}

export function batteryStatusLabel(code: number | undefined): string {
  switch (code) {
    case 1:
      return "CHARGING";
    case 2:
      return "DISCHARGING";
    case 3:
      return "NOT CHARGING";
    case 4:
      return "FULL";
    default:
      return "UNKNOWN";
  }
}

export function getBatterySocPct(b: BatteryStateMsg | null | undefined): number | null {
  if (!b || typeof b.percentage !== "number" || Number.isNaN(b.percentage)) {
    return null;
  }
  const pct = b.percentage <= 1.01 ? b.percentage * 100 : b.percentage;
  return Math.max(0, Math.min(100, pct));
}

export function isFresh(receivedAtMs: number, timeoutMs: number, nowMs = Date.now()): boolean {
  return receivedAtMs > 0 && nowMs - receivedAtMs <= timeoutMs;
}

export function formatAge(receivedAtMs: number, nowMs = Date.now()): string {
  if (receivedAtMs <= 0) return "NEVER";
  const ageMs = Math.max(0, nowMs - receivedAtMs);
  if (ageMs < 1000) return `${Math.round(ageMs)} ms`;
  if (ageMs < 60000) return `${(ageMs / 1000).toFixed(1)} s`;
  return `${Math.floor(ageMs / 60000)}m ${Math.floor((ageMs % 60000) / 1000)}s`;
}
