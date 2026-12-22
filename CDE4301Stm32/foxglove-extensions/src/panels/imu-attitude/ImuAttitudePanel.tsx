import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo } from "react";
import { createRoot } from "react-dom/client";
import { MetricCard, PanelHeader, StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, panelRootStyle } from "../../styles/theme";
import { ImuMsg } from "../../types/ros";
import { formatAge, isFresh, quatToEulerDeg } from "../../utils/rosParsers";

interface ImuConfig {
  imuTopic: string;
  imuCalTopic: string;
  staleTimeoutMs: number;
}

const DEFAULT_CONFIG: ImuConfig = {
  imuTopic: "/imu/data",
  imuCalTopic: "/stm32/imu_cal",
  staleTimeoutMs: 600,
};

function ImuAttitudeView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: ImuConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<ImuConfig>),
  };

  const topics = useMemo(() => [cfg.imuTopic], [cfg.imuTopic]);
  const { samples, nowMs } = useFoxgloveTopics(context, topics, 250);

  const sample = samples[cfg.imuTopic];
  const fresh = isFresh(sample?.receivedAtMs ?? 0, cfg.staleTimeoutMs, nowMs);
  const imu = fresh ? (sample?.msg as ImuMsg) : null;

  const { rollDeg, pitchDeg, yawDeg } = quatToEulerDeg(imu?.orientation);
  const ax = imu?.linear_acceleration?.x ?? null;
  const ay = imu?.linear_acceleration?.y ?? null;
  const az = imu?.linear_acceleration?.z ?? null;
  const gx = imu?.angular_velocity?.x ?? null;
  const gy = imu?.angular_velocity?.y ?? null;
  const gz = imu?.angular_velocity?.z ?? null;

  const statusLevel: HealthLevel = !sample
    ? "OFFLINE"
    : fresh
    ? "HEALTHY"
    : "WARNING";

  const handleTare = () => {
    if (context.advertise && context.publish) {
      context.advertise(cfg.imuCalTopic, "std_msgs/msg/UInt8");
      context.publish(cfg.imuCalTopic, { data: 1 });
    }
  };

  /* Aviation Artificial Horizon SVG geometry */
  const size = 240;
  const cx = size / 2;
  const cy = size / 2;
  const r = 98;
  const pxPerDeg = 2.4;
  const clampedPitch = Math.max(-40, Math.min(40, pitchDeg));
  const pitchOffset = clampedPitch * pxPerDeg;

  return (
    <div style={panelRootStyle}>
      <PanelHeader
        title="IMU Artificial Horizon"
        subtitle={`${cfg.imuTopic} (${imu?.header?.frame_id ?? "imu_link"})`}
        right={
          <>
            <StatusPill
              label={
                fresh
                  ? `${sample.hz.toFixed(0)} Hz`
                  : sample
                  ? `STALE (${formatAge(sample.receivedAtMs, nowMs)})`
                  : "OFFLINE"
              }
              level={statusLevel}
              compact
            />
            <button
              onClick={handleTare}
              style={{
                backgroundColor: `${THEME.healthy}22`,
                color: THEME.healthy,
                border: `1px solid ${THEME.healthy}66`,
                borderRadius: 4,
                padding: "3px 8px",
                fontSize: 10,
                fontWeight: 700,
                cursor: "pointer",
              }}
            >
              TARE LEVEL
            </button>
          </>
        }
      />

      <div
        style={{
          flex: 1,
          display: "grid",
          gridTemplateColumns: "minmax(220px, 260px) 1fr",
          gap: 10,
          padding: 10,
          overflow: "auto",
          alignItems: "center",
        }}
      >
        {/* Left: Aviation Artificial Horizon SVG */}
        <div style={{ display: "flex", flexDirection: "column", alignItems: "center", gap: 6 }}>
          <svg width={size} height={size} viewBox={`0 0 ${size} ${size}`}>
            <defs>
              <clipPath id="horizon-clip">
                <circle cx={cx} cy={cy} r={r} />
              </clipPath>
            </defs>

            {/* Outer bezel */}
            <circle cx={cx} cy={cy} r={r + 4} fill={THEME.bgPanel} stroke={THEME.border} strokeWidth={2} />

            {/* Rotating & translating sky/ground */}
            <g clipPath="url(#horizon-clip)" opacity={fresh ? 1 : 0.35}>
              <g transform={`translate(${cx}, ${cy}) rotate(${-rollDeg}) translate(0, ${pitchOffset})`}>
                <rect x={-200} y={-240} width={400} height={240} fill="#172133" />
                <rect x={-200} y={0} width={400} height={240} fill="#2c1f16" />
                <line x1={-200} y1={0} x2={200} y2={0} stroke="#f3eee7" strokeWidth={2} />

                {/* Pitch ladder */}
                {[-30, -20, -10, 10, 20, 30].map((deg) => {
                  const y = -deg * pxPerDeg;
                  const halfW = deg % 20 === 0 ? 28 : 16;
                  return (
                    <g key={deg}>
                      <line x1={-halfW} y1={y} x2={halfW} y2={y} stroke="#E8EDF2" strokeWidth={1.2} />
                      <text
                        x={halfW + 4}
                        y={y + 3}
                        fill="#CBD5E1"
                        fontSize={9}
                        fontFamily={THEME.fontMono}
                      >
                        {Math.abs(deg)}
                      </text>
                    </g>
                  );
                })}
              </g>
            </g>

            {/* Fixed UGV reference wings */}
            <line x1={cx - 42} y1={cy} x2={cx - 12} y2={cy} stroke={THEME.warning} strokeWidth={3} />
            <line x1={cx + 12} y1={cy} x2={cx + 42} y2={cy} stroke={THEME.warning} strokeWidth={3} />
            <circle cx={cx} cy={cy} r={3} fill={THEME.warning} />

            {/* Roll tick marks around top arc */}
            {[-45, -30, -15, 0, 15, 30, 45].map((deg) => {
              const rad = ((deg - 90) * Math.PI) / 180;
              const x1 = cx + Math.cos(rad) * (r - 6);
              const y1 = cy + Math.sin(rad) * (r - 6);
              const x2 = cx + Math.cos(rad) * r;
              const y2 = cy + Math.sin(rad) * r;
              return (
                <line
                  key={deg}
                  x1={x1}
                  y1={y1}
                  x2={x2}
                  y2={y2}
                  stroke={deg === 0 ? THEME.warning : THEME.textSecondary}
                  strokeWidth={deg === 0 ? 2 : 1.2}
                />
              );
            })}

            <circle cx={cx} cy={cy} r={r} fill="none" stroke={THEME.border} strokeWidth={2} />
          </svg>

          <div
            style={{
              fontSize: 10,
              color: THEME.textSecondary,
              textAlign: "center",
              lineHeight: 1.35,
            }}
          >
            Frame: <code>imu_link</code> (BNO085 REP-103 ZYX) · Unmounted bench sensor
          </div>
        </div>

        {/* Right: Numerical Readouts */}
        <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: 8 }}>
          <MetricCard
            label="Roll"
            value={fresh ? rollDeg.toFixed(1) : "--"}
            unit="deg"
            accentColor={THEME.accent}
          />
          <MetricCard
            label="Pitch"
            value={fresh ? pitchDeg.toFixed(1) : "--"}
            unit="deg"
            accentColor={THEME.accent}
          />
          <MetricCard
            label="Yaw (Rel)"
            value={fresh ? yawDeg.toFixed(1) : "--"}
            unit="deg"
            accentColor={THEME.healthy}
          />
          <MetricCard
            label="Yaw Rate (Gz)"
            value={gz !== null ? gz.toFixed(3) : "--"}
            unit="rad/s"
            accentColor={THEME.healthy}
          />
          <MetricCard
            label="Accel X / Y / Z"
            value={ax !== null ? `${ax.toFixed(2)}` : "--"}
            unit="m/s²"
            subtext={
              ay !== null && az !== null
                ? `Y: ${ay.toFixed(2)} · Z: ${az.toFixed(2)}`
                : "Waiting for /imu/data"
            }
            accentColor={THEME.warning}
          />
          <MetricCard
            label="Gyro X / Y"
            value={gx !== null ? `${gx.toFixed(3)}` : "--"}
            unit="rad/s"
            subtext={gy !== null ? `Y: ${gy.toFixed(3)} rad/s` : "Waiting for /imu/data"}
            accentColor={THEME.warning}
          />
        </div>
      </div>
    </div>
  );
}

export function initImuAttitudePanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<ImuAttitudeView context={context} />);
  return () => root.unmount();
}
