import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo } from "react";
import { createRoot } from "react-dom/client";
import { StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, panelRootStyle } from "../../styles/theme";
import { BatteryStateMsg, Int32MultiArrayMsg, OdometryMsg } from "../../types/ros";
import {
  effectiveWheelRpms,
  getBatterySocPct,
  isFresh,
  mpsToKmh,
  parseStm32State,
  rpmToMps,
} from "../../utils/rosParsers";

interface StatusBarConfig {
  stateTopic: string;
  batteryTopic: string;
  odomTopic: string;
  stateTimeoutMs: number;
  batteryTimeoutMs: number;
}

const DEFAULT_CONFIG: StatusBarConfig = {
  stateTopic: "/stm32/state",
  batteryTopic: "/battery_state",
  odomTopic: "/odom",
  stateTimeoutMs: 1500,
  batteryTimeoutMs: 4000,
};

function StatusBarView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: StatusBarConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<StatusBarConfig>),
  };

  const topics = useMemo(
    () => [cfg.stateTopic, cfg.batteryTopic, cfg.odomTopic],
    [cfg.stateTopic, cfg.batteryTopic, cfg.odomTopic]
  );

  const { samples, availableTopics, nowMs } = useFoxgloveTopics(context, topics, 500);

  const stateSample = samples[cfg.stateTopic];
  const battSample = samples[cfg.batteryTopic];
  const odomSample = samples[cfg.odomTopic];

  const wsConnected = availableTopics.length > 0;
  const stm32Fresh = isFresh(stateSample?.receivedAtMs ?? 0, cfg.stateTimeoutMs, nowMs);
  const battFresh = isFresh(battSample?.receivedAtMs ?? 0, cfg.batteryTimeoutMs, nowMs);

  const stm32 = stm32Fresh
    ? parseStm32State(stateSample?.msg as Int32MultiArrayMsg)
    : null;
  const batt = battFresh ? (battSample?.msg as BatteryStateMsg) : null;
  const odom = isFresh(odomSample?.receivedAtMs ?? 0, 2000, nowMs)
    ? (odomSample?.msg as OdometryMsg)
    : null;

  /* Independent connection vs operational readiness evaluation */
  const linkLevel: HealthLevel = !wsConnected
    ? "OFFLINE"
    : stm32Fresh && stm32?.rosConnected
    ? "HEALTHY"
    : "WARNING";
  const linkLabel = !wsConnected
    ? "WS OFFLINE"
    : stm32Fresh && stm32?.rosConnected
    ? "LINK ONLINE"
    : "STM32 STALE";

  const modeLabel = stm32 ? stm32.controlMode : "NO DATA";
  const modeLevel: HealthLevel = !stm32
    ? "OFFLINE"
    : stm32.controlMode === "AUTONOMOUS"
    ? "HEALTHY"
    : "WARNING";

  const driveLabel = stm32 ? stm32.driveState : "OFFLINE";
  const driveLevel: HealthLevel = !stm32
    ? "OFFLINE"
    : stm32.driveState === "ESTOP" || stm32.driveState === "FAULT"
    ? "FAULT"
    : stm32.driveState === "RUNNING"
    ? "HEALTHY"
    : "WARNING";

  /* Speed (km/h) from /odom linear.x if fresh, else /stm32/state wheel RPMs */
  let speedKmh: number | null = null;
  if (odom?.twist?.twist?.linear && typeof odom.twist.twist.linear.x === "number") {
    speedKmh = mpsToKmh(Math.abs(odom.twist.twist.linear.x));
  } else if (stm32) {
    const { left, right } = effectiveWheelRpms(stm32);
    speedKmh = mpsToKmh(Math.abs(rpmToMps(0.5 * (left + right))));
  }

  const socPct = getBatterySocPct(batt);
  const battLevel: HealthLevel =
    socPct === null
      ? "OFFLINE"
      : socPct <= 20
      ? "FAULT"
      : socPct <= 35
      ? "WARNING"
      : "HEALTHY";

  /* Overall system health: NEVER mark HEALTHY merely because WebSocket connected */
  let overallLevel: HealthLevel = "OFFLINE";
  let overallLabel = "SYSTEM OFFLINE";
  if (wsConnected && stm32) {
    if (
      stm32.driveState === "ESTOP" ||
      stm32.driveState === "FAULT" ||
      stm32.motorFault !== 0 ||
      (batt && batt.power_supply_health && batt.power_supply_health > 1)
    ) {
      overallLevel = "FAULT";
      overallLabel = stm32.driveState === "ESTOP" ? "E-STOP ACTIVE" : "SYSTEM FAULT";
    } else if (!stm32.bmsOk || !battFresh || stm32.canErrorCount > 0 || battLevel === "WARNING") {
      overallLevel = "WARNING";
      overallLabel = "DEGRADED";
    } else {
      overallLevel = "HEALTHY";
      overallLabel = "OPERATIONAL";
    }
  } else if (wsConnected) {
    overallLevel = "WARNING";
    overallLabel = "NO ROBOT TELEMETRY";
  }

  const divider = (
    <div style={{ width: 1, height: 24, backgroundColor: THEME.border, flexShrink: 0 }} />
  );

  return (
    <div
      style={{
        ...panelRootStyle,
        backgroundColor: THEME.bgPanel,
        flexDirection: "row",
        alignItems: "center",
        justifyContent: "space-between",
        padding: "0 14px",
        gap: 12,
        borderBottom: `1px solid ${THEME.border}`,
        overflowX: "auto",
      }}
    >
      {/* Left: Brand & Link */}
      <div style={{ display: "flex", alignItems: "center", gap: 12, flexShrink: 0 }}>
        <div style={{ display: "flex", alignItems: "center", gap: 10 }}>
          <div
            style={{
              width: 3,
              height: 22,
              borderRadius: 999,
              background: `linear-gradient(180deg, ${THEME.accent}, ${THEME.ice})`,
            }}
          />
          <div>
            <div
              style={{
                fontSize: 12,
                fontWeight: 600,
                letterSpacing: "0.18em",
                color: THEME.textPrimary,
                lineHeight: 1.15,
              }}
            >
              FOD HUNTER <span style={{ color: THEME.accent, fontWeight: 500 }}>· ASI-406</span>
            </div>
            <div style={{ fontSize: 9, color: THEME.textMuted, letterSpacing: "0.14em" }}>
              CDE4301 RUNWAY PATROL GCS
            </div>
          </div>
        </div>
        {divider}
        <StatusPill label={linkLabel} level={linkLevel} />
      </div>

      {/* Center: Mode, Drive State, Speed, Battery */}
      <div style={{ display: "flex", alignItems: "center", gap: 14, flexShrink: 0 }}>
        <div style={{ display: "flex", alignItems: "center", gap: 6 }}>
          <span style={{ fontSize: 10, color: THEME.textSecondary }}>MODE</span>
          <StatusPill label={modeLabel} level={modeLevel} />
        </div>
        {divider}
        <div style={{ display: "flex", alignItems: "center", gap: 6 }}>
          <span style={{ fontSize: 10, color: THEME.textSecondary }}>DRIVE</span>
          <StatusPill label={driveLabel} level={driveLevel} />
        </div>
        {divider}
        <div style={{ display: "flex", alignItems: "baseline", gap: 5, fontFamily: THEME.fontMono }}>
          <span style={{ fontSize: 10, color: THEME.textSecondary, fontFamily: THEME.fontSans }}>
            SPEED
          </span>
          <span style={{ fontSize: 15, fontWeight: 700, color: THEME.textPrimary }}>
            {speedKmh !== null ? speedKmh.toFixed(1) : "--"}
          </span>
          <span style={{ fontSize: 10, color: THEME.accent }}>km/h</span>
        </div>
        {divider}
        <div style={{ display: "flex", alignItems: "baseline", gap: 5, fontFamily: THEME.fontMono }}>
          <span style={{ fontSize: 10, color: THEME.textSecondary, fontFamily: THEME.fontSans }}>
            BATT
          </span>
          <span
            style={{
              fontSize: 15,
              fontWeight: 700,
              color:
                battLevel === "FAULT"
                  ? THEME.critical
                  : battLevel === "WARNING"
                  ? THEME.warning
                  : THEME.healthy,
            }}
          >
            {socPct !== null ? `${socPct.toFixed(0)}%` : "--"}
          </span>
          {batt?.voltage !== undefined && (
            <span style={{ fontSize: 10, color: THEME.textSecondary }}>
              ({batt.voltage.toFixed(1)}V)
            </span>
          )}
        </div>
      </div>

      {/* Right: Overall Health */}
      <div style={{ display: "flex", alignItems: "center", gap: 8, flexShrink: 0 }}>
        <StatusPill label={overallLabel} level={overallLevel} />
      </div>
    </div>
  );
}

export function initStatusBarPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<StatusBarView context={context} />);
  return () => root.unmount();
}
