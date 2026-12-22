import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo } from "react";
import { createRoot } from "react-dom/client";
import { PanelHeader, StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, cardStyle, healthColor, panelRootStyle, sectionLabelStyle } from "../../styles/theme";
import { BatteryStateMsg, Int32MultiArrayMsg } from "../../types/ros";
import { batteryHealthLabel, formatAge, isFresh, parseStm32State } from "../../utils/rosParsers";

interface MonitoredTopicSpec {
  topic: string;
  label: string;
  expectedHz: string;
  timeoutMs: number;
}

const MONITORED_TOPICS: MonitoredTopicSpec[] = [
  { topic: "/stm32/state", label: "STM32 State", expectedHz: "5 Hz", timeoutMs: 1500 },
  { topic: "/battery_state", label: "JBD BMS", expectedHz: "1 Hz", timeoutMs: 4000 },
  { topic: "/imu/data", label: "BNO085 IMU", expectedHz: "20 Hz", timeoutMs: 600 },
  { topic: "/odom", label: "Wheel Odometry", expectedHz: "5 Hz", timeoutMs: 2000 },
  { topic: "/ugv/path", label: "UGV Path", expectedHz: "5 Hz", timeoutMs: 3000 },
  { topic: "/camera/image_raw/compressed", label: "Global Shutter Cam", expectedHz: "15 Hz", timeoutMs: 2000 },
  { topic: "/fix", label: "GNSS / GPS", expectedHz: "1-5 Hz", timeoutMs: 4000 },
  { topic: "/lidar_points", label: "Hesai 3D LiDAR", expectedHz: "10 Hz", timeoutMs: 2000 },
  { topic: "/plan", label: "Nav2 Planner", expectedHz: "On demand", timeoutMs: 10000 },
  { topic: "/fod/detections", label: "FOD Vision Pipeline", expectedHz: "Event", timeoutMs: 10000 },
];

interface SubsystemCardData {
  name: string;
  stateText: string;
  level: HealthLevel;
  metric: string;
  ageText: string;
  detail: string;
}

function SystemHealthView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const topicList = useMemo(() => MONITORED_TOPICS.map((t) => t.topic), []);
  const { samples, availableTopics, nowMs } = useFoxgloveTopics(context, topicList, 500);

  const topicSchemaMap = useMemo(() => {
    const m: Record<string, string> = {};
    for (const t of availableTopics) {
      m[t.name] = t.schemaName;
    }
    return m;
  }, [availableTopics]);

  const stm32Sample = samples["/stm32/state"];
  const stm32Fresh = isFresh(stm32Sample?.receivedAtMs ?? 0, 1500, nowMs);
  const stm32 = stm32Fresh ? parseStm32State(stm32Sample?.msg as Int32MultiArrayMsg) : null;

  const battSample = samples["/battery_state"];
  const battFresh = isFresh(battSample?.receivedAtMs ?? 0, 4000, nowMs);
  const batt = battFresh ? (battSample?.msg as BatteryStateMsg) : null;

  const imuSample = samples["/imu/data"];
  const imuFresh = isFresh(imuSample?.receivedAtMs ?? 0, 600, nowMs);

  const camSample = samples["/camera/image_raw/compressed"];
  const camFresh = isFresh(camSample?.receivedAtMs ?? 0, 2000, nowMs);

  const gpsSample = samples["/fix"];
  const gpsFresh = isFresh(gpsSample?.receivedAtMs ?? 0, 4000, nowMs);

  const lidarSample = samples["/lidar_points"];
  const lidarFresh = isFresh(lidarSample?.receivedAtMs ?? 0, 2000, nowMs);

  const odomSample = samples["/odom"];
  const odomFresh = isFresh(odomSample?.receivedAtMs ?? 0, 2000, nowMs);
  const navAvailable = Boolean(topicSchemaMap["/plan"] || topicSchemaMap["/cmd_vel"]);

  const wsUp = availableTopics.length > 0;

  /* 10 Subsystem Health Cards */
  const cards: SubsystemCardData[] = [
    {
      name: "1. Main Controller (STM32F446RE)",
      stateText: stm32 ? stm32.driveState : "OFFLINE",
      level: !stm32 ? "OFFLINE" : stm32.driveState === "FAULT" || stm32.driveState === "ESTOP" ? "FAULT" : "HEALTHY",
      metric: stm32Fresh ? `${stm32Sample.hz.toFixed(1)} Hz` : "--",
      ageText: formatAge(stm32Sample?.receivedAtMs ?? 0, nowMs),
      detail: stm32 ? `Mode: ${stm32.controlMode} · Pad: ${stm32.padConnected ? "OK" : "OFF"}` : "No /stm32/state",
    },
    {
      name: "2. micro-ROS Agent",
      stateText: stm32?.rosConnected ? "CONNECTED" : wsUp ? "WAITING STM32" : "OFFLINE",
      level: stm32?.rosConnected ? "HEALTHY" : wsUp ? "WARNING" : "OFFLINE",
      metric: "921600 baud",
      ageText: formatAge(stm32Sample?.receivedAtMs ?? 0, nowMs),
      detail: "USART2 serial · Domain 42",
    },
    {
      name: "3. ROS 2 / Foxglove Bridge",
      stateText: wsUp ? "ONLINE" : "OFFLINE",
      level: wsUp ? "HEALTHY" : "OFFLINE",
      metric: `${availableTopics.length} topics`,
      ageText: wsUp ? "LIVE" : "DISCONNECTED",
      detail: "ws://192.168.1.20:8765 · Jazzy",
    },
    {
      name: "4. JBD 16S BMS",
      stateText: !battFresh ? "OFFLINE" : batt?.power_supply_health && batt.power_supply_health > 1 ? "FAULT" : stm32 && !stm32.bmsOk ? "WARNING" : "HEALTHY",
      level: !battFresh ? "OFFLINE" : batt?.power_supply_health && batt.power_supply_health > 1 ? "FAULT" : stm32 && !stm32.bmsOk ? "WARNING" : "HEALTHY",
      metric: batt?.voltage ? `${batt.voltage.toFixed(1)}V · ${batt.temperature?.toFixed(1) ?? "--"}°C` : "--",
      ageText: formatAge(battSample?.receivedAtMs ?? 0, nowMs),
      detail: batt ? `Health: ${batteryHealthLabel(batt.power_supply_health)}` : "No /battery_state",
    },
    {
      name: "5. Motor Drivers (Dual ZLAC8015D)",
      stateText: !stm32 ? "OFFLINE" : stm32.motorFault !== 0 ? `FAULT 0x${stm32.motorFault.toString(16)}` : stm32.canErrorCount > 0 ? "CAN WARN" : stm32.leftRpmActual === null ? "OPEN-LOOP" : "HEALTHY",
      level: !stm32 ? "OFFLINE" : stm32.motorFault !== 0 ? "FAULT" : stm32.canErrorCount > 0 || stm32.leftRpmActual === null ? "WARNING" : "HEALTHY",
      metric: stm32 ? `L:${stm32.leftRpmCmd} R:${stm32.rightRpmCmd} RPM` : "--",
      ageText: formatAge(stm32Sample?.receivedAtMs ?? 0, nowMs),
      detail: stm32 ? `CAN errs: ${stm32.canErrorCount} · Encoders: ${stm32.leftRpmActual !== null ? "LIVE" : "UNAVAILABLE (-9999)"}` : "CAN1",
    },
    {
      name: "6. IMU (Adafruit BNO085)",
      stateText: imuFresh ? "HEALTHY" : imuSample ? "STALE" : "OFFLINE",
      level: imuFresh ? "HEALTHY" : imuSample ? "WARNING" : "OFFLINE",
      metric: imuFresh ? `${imuSample.hz.toFixed(0)} Hz` : "--",
      ageText: formatAge(imuSample?.receivedAtMs ?? 0, nowMs),
      detail: "I2C1 0x4A · frame: imu_link",
    },
    {
      name: "7. GNSS / GPS (UM980)",
      stateText: gpsFresh ? "FIX LIVE" : "OFFLINE",
      level: gpsFresh ? "HEALTHY" : "OFFLINE",
      metric: gpsFresh ? `${gpsSample.hz.toFixed(1)} Hz` : "--",
      ageText: formatAge(gpsSample?.receivedAtMs ?? 0, nowMs),
      detail: gpsFresh ? "/fix active" : "Not running (/fix absent)",
    },
    {
      name: "8. 3D LiDAR (Hesai)",
      stateText: lidarFresh ? "STREAMING" : "OFFLINE",
      level: lidarFresh ? "HEALTHY" : "OFFLINE",
      metric: lidarFresh ? `${lidarSample.hz.toFixed(1)} Hz` : "--",
      ageText: formatAge(lidarSample?.receivedAtMs ?? 0, nowMs),
      detail: lidarFresh ? "/lidar_points active" : "Not running (/lidar_points absent)",
    },
    {
      name: "9. Global Shutter Camera",
      stateText: camFresh ? "STREAMING" : camSample ? "STALE" : "OFFLINE",
      level: camFresh ? "HEALTHY" : camSample ? "WARNING" : "OFFLINE",
      metric: camFresh ? `${camSample.hz.toFixed(1)} Hz` : "--",
      ageText: formatAge(camSample?.receivedAtMs ?? 0, nowMs),
      detail: "640×480 JPEG · /camera/image_raw/compressed",
    },
    {
      name: "10. Navigation Stack (Nav2 / Odom)",
      stateText: topicSchemaMap["/plan"] ? "NAV2 READY" : odomFresh ? "ODOM ONLY" : "OFFLINE",
      level: topicSchemaMap["/plan"] ? "HEALTHY" : odomFresh ? "WARNING" : "OFFLINE",
      metric: odomFresh ? `${odomSample.hz.toFixed(1)} Hz` : "--",
      ageText: formatAge(odomSample?.receivedAtMs ?? 0, nowMs),
      detail: navAvailable && !topicSchemaMap["/plan"] ? "Wheel odom active; Nav2 not launched" : "ugv_ws / runway_navigation",
    },
  ];

  const driveBannerLevel: HealthLevel = !stm32
    ? "OFFLINE"
    : stm32.driveState === "ESTOP" || stm32.driveState === "FAULT"
    ? "FAULT"
    : stm32.driveState === "RUNNING"
    ? "HEALTHY"
    : "WARNING";

  return (
    <div style={panelRootStyle}>
      <PanelHeader
        title="System Health & Diagnostics"
        subtitle="Freshness-checked subsystem matrix"
        right={
          <StatusPill
            label={`DRIVE: ${stm32 ? stm32.driveState : "OFFLINE"}`}
            level={driveBannerLevel}
          />
        }
      />

      <div style={{ flex: 1, padding: 10, display: "flex", flexDirection: "column", gap: 12, overflowY: "auto" }}>
        {/* Prominent Drive State Banner */}
        <div
          style={{
            ...cardStyle,
            borderLeft: `4px solid ${healthColor(driveBannerLevel)}`,
            display: "flex",
            justifyContent: "space-between",
            alignItems: "center",
            flexWrap: "wrap",
            gap: 10,
          }}
        >
          <div>
            <div style={sectionLabelStyle}>Active Drive State (from /stm32/state[1])</div>
            <div
              style={{
                fontSize: 18,
                fontWeight: 800,
                fontFamily: THEME.fontMono,
                color: healthColor(driveBannerLevel),
                marginTop: 2,
              }}
            >
              {stm32 ? `${stm32.driveState} · ${stm32.controlMode}` : "OFFLINE — NO STM32 TELEMETRY"}
            </div>
          </div>
          <div style={{ fontSize: 11, color: THEME.textSecondary, fontFamily: THEME.fontMono }}>
            Motor Fault: {stm32 ? stm32.motorFault : "--"} · CAN Errors: {stm32 ? stm32.canErrorCount : "--"}
          </div>
        </div>

        {/* 10 Subsystem Cards Grid */}
        <div style={{ display: "grid", gridTemplateColumns: "repeat(auto-fill, minmax(220px, 1fr))", gap: 8 }}>
          {cards.map((c) => (
            <div
              key={c.name}
              style={{
                ...cardStyle,
                borderLeft: `3px solid ${healthColor(c.level)}`,
                display: "flex",
                flexDirection: "column",
                gap: 5,
              }}
            >
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", gap: 6 }}>
                <span style={{ fontWeight: 700, fontSize: 11, color: THEME.textPrimary }}>{c.name}</span>
                <StatusPill label={c.stateText} level={c.level} compact />
              </div>
              <div style={{ display: "flex", justifyContent: "space-between", fontSize: 10, fontFamily: THEME.fontMono, color: THEME.accent }}>
                <span>{c.metric}</span>
                <span style={{ color: THEME.textSecondary }}>Age: {c.ageText}</span>
              </div>
              <div style={{ fontSize: 10, color: THEME.textSecondary }}>{c.detail}</div>
            </div>
          ))}
        </div>

        {/* Communication Diagnostics Table */}
        <div style={{ ...cardStyle, padding: 0, overflow: "hidden" }}>
          <div style={{ padding: "8px 12px", borderBottom: `1px solid ${THEME.border}`, ...sectionLabelStyle }}>
            ROS 2 Communication Freshness Diagnostics
          </div>
          <div style={{ overflowX: "auto" }}>
            <table style={{ width: "100%", borderCollapse: "collapse", fontSize: 11, fontFamily: THEME.fontMono }}>
              <thead>
                <tr style={{ backgroundColor: THEME.bgSecondary, color: THEME.textSecondary, textAlign: "left" }}>
                  <th style={{ padding: "6px 10px" }}>Topic</th>
                  <th style={{ padding: "6px 10px" }}>Schema</th>
                  <th style={{ padding: "6px 10px" }}>Rate</th>
                  <th style={{ padding: "6px 10px" }}>Age</th>
                  <th style={{ padding: "6px 10px" }}>Timeout</th>
                  <th style={{ padding: "6px 10px" }}>Status</th>
                </tr>
              </thead>
              <tbody>
                {MONITORED_TOPICS.map((spec) => {
                  const s = samples[spec.topic];
                  const fresh = isFresh(s?.receivedAtMs ?? 0, spec.timeoutMs, nowMs);
                  const present = Boolean(topicSchemaMap[spec.topic]);
                  const lvl: HealthLevel = fresh ? "HEALTHY" : s ? "WARNING" : "OFFLINE";
                  return (
                    <tr key={spec.topic} style={{ borderTop: `1px solid ${THEME.borderSubtle}` }}>
                      <td style={{ padding: "6px 10px", color: THEME.textPrimary }}>{spec.topic}</td>
                      <td style={{ padding: "6px 10px", color: THEME.textSecondary }}>
                        {topicSchemaMap[spec.topic] ?? (present ? "unknown" : "not advertised")}
                      </td>
                      <td style={{ padding: "6px 10px" }}>
                        {fresh ? `${s.hz.toFixed(1)} Hz` : "--"}
                      </td>
                      <td style={{ padding: "6px 10px", color: fresh ? THEME.textPrimary : THEME.textSecondary }}>
                        {formatAge(s?.receivedAtMs ?? 0, nowMs)}
                      </td>
                      <td style={{ padding: "6px 10px", color: THEME.textMuted }}>{spec.timeoutMs} ms</td>
                      <td style={{ padding: "6px 10px" }}>
                        <StatusPill label={fresh ? "FRESH" : s ? "STALE" : "OFFLINE"} level={lvl} compact />
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        </div>
      </div>
    </div>
  );
}

export function initSystemHealthPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<SystemHealthView context={context} />);
  return () => root.unmount();
}
