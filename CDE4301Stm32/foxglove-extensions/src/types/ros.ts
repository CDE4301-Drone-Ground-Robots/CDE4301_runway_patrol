/* Authoritative ROS 2 message TypeScript interfaces matching FOD Hunter firmware & Jetson nodes */

export interface RosStamp {
  sec: number;
  nsec?: number;
  nanosec?: number;
}

export interface RosHeader {
  stamp?: RosStamp;
  frame_id?: string;
}

export interface Int32MultiArrayMsg {
  data?: number[] | Int32Array;
}

export interface BatteryStateMsg {
  header?: RosHeader;
  voltage?: number;
  temperature?: number;
  current?: number;
  charge?: number;
  capacity?: number;
  design_capacity?: number;
  percentage?: number;
  power_supply_status?: number;
  power_supply_health?: number;
  power_supply_technology?: number;
  present?: boolean;
  cell_voltage?: number[] | Float32Array;
  cell_temperature?: number[] | Float32Array;
  location?: string;
  serial_number?: string;
}

export interface Vec3 {
  x: number;
  y: number;
  z: number;
}

export interface Quat {
  x: number;
  y: number;
  z: number;
  w: number;
}

export interface ImuMsg {
  header?: RosHeader;
  orientation?: Quat;
  angular_velocity?: Vec3;
  linear_acceleration?: Vec3;
}

export interface PoseMsg {
  position?: Vec3;
  orientation?: Quat;
}

export interface PoseStampedMsg {
  header?: RosHeader;
  pose?: PoseMsg;
}

export interface OdometryMsg {
  header?: RosHeader;
  child_frame_id?: string;
  pose?: { pose?: PoseMsg };
  twist?: { twist?: { linear?: Vec3; angular?: Vec3 } };
}

export interface PathMsg {
  header?: RosHeader;
  poses?: PoseStampedMsg[];
}

export interface NavSatFixMsg {
  header?: RosHeader;
  status?: { status?: number; service?: number };
  latitude?: number;
  longitude?: number;
  altitude?: number;
}

export interface TwistMsg {
  linear?: Vec3;
  angular?: Vec3;
}

export interface StringMsg {
  data?: string;
}

export interface CompressedImageMsg {
  header?: RosHeader;
  format?: string;
  data?: Uint8Array;
}

/* Future FOD detection JSON/ROS schema (integration-ready, never fabricated) */
export interface FodDetectionItem {
  id: string;
  timestampMs: number;
  classification: string;
  confidence: number;
  x?: number;
  y?: number;
  latitude?: number;
  longitude?: number;
  reviewStatus: "UNREVIEWED" | "CONFIRMED" | "REJECTED";
  imageRef?: string;
}

/* Parsed STM32 state from /stm32/state (microros_app/Inc/ros_link.h) */
export type ControlModeLabel = "AUTONOMOUS" | "MANUAL" | "UNKNOWN";
export type DriveStateLabel = "INIT" | "STOPPED" | "RUNNING" | "ESTOP" | "FAULT" | "UNKNOWN";

export interface ParsedStm32State {
  controlModeRaw: number;
  controlMode: ControlModeLabel;
  driveStateRaw: number;
  driveState: DriveStateLabel;
  rosConnected: boolean;
  padConnected: boolean;
  leftRpmCmd: number;
  rightRpmCmd: number;
  leftRpmActual: number | null; // null when -9999 (RPM_ACTUAL_UNAVAILABLE)
  rightRpmActual: number | null;
  motorFault: number;
  canErrorCount: number;
  bmsOk: boolean;
}

/* Topic freshness tracker */
export interface TopicSample<T> {
  msg: T | null;
  receivedAtMs: number;
  hz: number;
  count: number;
}
