import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo, useState } from "react";
import { createRoot } from "react-dom/client";
import { PanelHeader, StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, panelRootStyle } from "../../styles/theme";
import {
  FodDetectionItem,
  Int32MultiArrayMsg,
  NavSatFixMsg,
  OdometryMsg,
  PathMsg,
  StringMsg,
} from "../../types/ros";
import {
  UGV_TRACK_WIDTH_M,
  isFresh,
  parseStm32State,
  quatToEulerDeg,
} from "../../utils/rosParsers";

interface RunwayMapConfig {
  odomTopic: string;
  actualPathTopic: string;
  plannedPathTopic: string;
  gpsTopic: string;
  stateTopic: string;
  fodTopic: string;
  pathResetTopic: string;
}

const DEFAULT_CONFIG: RunwayMapConfig = {
  odomTopic: "/odom",
  actualPathTopic: "/ugv/path",
  plannedPathTopic: "/plan",
  gpsTopic: "/fix",
  stateTopic: "/stm32/state",
  fodTopic: "/fod/detections",
  pathResetTopic: "/ugv/path_reset",
};

function parseFodJson(msg: StringMsg | null | undefined): FodDetectionItem[] {
  if (!msg?.data) return [];
  try {
    const parsed = JSON.parse(msg.data);
    return Array.isArray(parsed) ? (parsed as FodDetectionItem[]) : [];
  } catch {
    return [];
  }
}

function RunwayMapView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: RunwayMapConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<RunwayMapConfig>),
  };

  const [zoomM, setZoomM] = useState<number>(8.0); // half-width in meters
  const [followRobot, setFollowRobot] = useState<boolean>(true);
  const [selectedFod, setSelectedFod] = useState<FodDetectionItem | null>(null);

  const topics = useMemo(
    () => [
      cfg.odomTopic,
      cfg.actualPathTopic,
      cfg.plannedPathTopic,
      cfg.gpsTopic,
      cfg.stateTopic,
      cfg.fodTopic,
    ],
    [cfg]
  );

  const { samples, nowMs } = useFoxgloveTopics(context, topics, 500);

  const odomFresh = isFresh(samples[cfg.odomTopic]?.receivedAtMs ?? 0, 2000, nowMs);
  const odom = odomFresh ? (samples[cfg.odomTopic]?.msg as OdometryMsg) : null;
  const actualPath = samples[cfg.actualPathTopic]?.msg as PathMsg | undefined;
  const plannedPath = samples[cfg.plannedPathTopic]?.msg as PathMsg | undefined;
  const gpsFresh = isFresh(samples[cfg.gpsTopic]?.receivedAtMs ?? 0, 3000, nowMs);
  const gps = gpsFresh ? (samples[cfg.gpsTopic]?.msg as NavSatFixMsg) : null;
  const stm32 = isFresh(samples[cfg.stateTopic]?.receivedAtMs ?? 0, 1500, nowMs)
    ? parseStm32State(samples[cfg.stateTopic]?.msg as Int32MultiArrayMsg)
    : null;
  const fodItems = parseFodJson(samples[cfg.fodTopic]?.msg as StringMsg | undefined);

  const robotX = odom?.pose?.pose?.position?.x ?? 0;
  const robotY = odom?.pose?.pose?.position?.y ?? 0;
  const { yawDeg } = quatToEulerDeg(odom?.pose?.pose?.orientation);

  const actualPts = useMemo(() => {
    const poses = actualPath?.poses ?? [];
    return poses.map((p) => ({
      x: p.pose?.position?.x ?? 0,
      y: p.pose?.position?.y ?? 0,
    }));
  }, [actualPath]);

  const plannedPts = useMemo(() => {
    const poses = plannedPath?.poses ?? [];
    return poses.map((p) => ({
      x: p.pose?.position?.x ?? 0,
      y: p.pose?.position?.y ?? 0,
    }));
  }, [plannedPath]);

  const totalDistM = useMemo(() => {
    let d = 0;
    for (let i = 1; i < actualPts.length; i++) {
      d += Math.hypot(actualPts[i].x - actualPts[i - 1].x, actualPts[i].y - actualPts[i - 1].y);
    }
    return d;
  }, [actualPts]);

  /* SVG viewBox: 800 x 520, world +X right, +Y up (standard top-down ENU/odom) */
  const W = 800;
  const H = 520;
  const centerX = followRobot ? robotX : 0;
  const centerY = followRobot ? robotY : 0;
  const pxPerM = W / (2 * zoomM);

  const toSvg = (wx: number, wy: number): [number, number] => [
    W / 2 + (wx - centerX) * pxPerM,
    H / 2 - (wy - centerY) * pxPerM,
  ];

  const gridStepM = zoomM <= 4 ? 0.5 : zoomM <= 12 ? 1.0 : zoomM <= 30 ? 2.0 : 5.0;
  const minX = Math.floor((centerX - zoomM) / gridStepM) * gridStepM;
  const maxX = Math.ceil((centerX + zoomM) / gridStepM) * gridStepM;
  const halfH = H / (2 * pxPerM);
  const minY = Math.floor((centerY - halfH) / gridStepM) * gridStepM;
  const maxY = Math.ceil((centerY + halfH) / gridStepM) * gridStepM;

  const gridLines: JSX.Element[] = [];
  for (let gx = minX; gx <= maxX; gx += gridStepM) {
    const [sx] = toSvg(gx, 0);
    const isAxis = Math.abs(gx) < 1e-6;
    gridLines.push(
      <line
        key={`vx-${gx.toFixed(2)}`}
        x1={sx}
        y1={0}
        x2={sx}
        y2={H}
        stroke={isAxis ? "rgba(233,163,92,0.32)" : "rgba(255,255,255,0.05)"}
        strokeWidth={isAxis ? 1.4 : 1}
      />
    );
  }
  for (let gy = minY; gy <= maxY; gy += gridStepM) {
    const [, sy] = toSvg(0, gy);
    const isAxis = Math.abs(gy) < 1e-6;
    gridLines.push(
      <line
        key={`hy-${gy.toFixed(2)}`}
        x1={0}
        y1={sy}
        x2={W}
        y2={sy}
        stroke={isAxis ? "rgba(233,163,92,0.32)" : "rgba(255,255,255,0.05)"}
        strokeWidth={isAxis ? 1.4 : 1}
      />
    );
  }

  const actualPolyline = actualPts.map((p) => toSvg(p.x, p.y).join(",")).join(" ");
  const plannedPolyline = plannedPts.map((p) => toSvg(p.x, p.y).join(",")).join(" ");

  const [rx, ry] = toSvg(robotX, robotY);
  const bodyLenPx = Math.max(18, 0.78 * pxPerM);
  const bodyWidPx = Math.max(14, UGV_TRACK_WIDTH_M * pxPerM);

  const handleResetPath = () => {
    if (context.advertise && context.publish) {
      context.advertise(cfg.pathResetTopic, "std_msgs/msg/Empty");
      context.publish(cfg.pathResetTopic, {});
    }
  };

  const encoderSource =
    stm32 === null
      ? "OFFLINE"
      : stm32.leftRpmActual !== null
      ? "ENCODER ODOM"
      : "OPEN-LOOP CMD ODOM";
  const odomLevel: HealthLevel = !odomFresh
    ? "OFFLINE"
    : stm32?.leftRpmActual !== null
    ? "HEALTHY"
    : "WARNING";

  const btnStyle: React.CSSProperties = {
    backgroundColor: THEME.bgSecondary,
    color: THEME.textPrimary,
    border: `1px solid ${THEME.border}`,
    borderRadius: 4,
    padding: "3px 8px",
    fontSize: 10,
    fontWeight: 600,
    cursor: "pointer",
  };

  return (
    <div style={panelRootStyle}>
      <PanelHeader
        title="Runway Map & Trajectory"
        subtitle={`frame: ${odom?.header?.frame_id ?? "odom"}`}
        right={
          <>
            <StatusPill label={encoderSource} level={odomLevel} compact />
            <button style={btnStyle} onClick={() => setFollowRobot((f) => !f)}>
              {followRobot ? "FOLLOW: ON" : "FOLLOW: OFF"}
            </button>
            <button style={btnStyle} onClick={() => setZoomM((z) => Math.max(2, z * 0.75))}>
              +
            </button>
            <button style={btnStyle} onClick={() => setZoomM((z) => Math.min(80, z * 1.33))}>
              −
            </button>
            <button
              style={{ ...btnStyle, borderColor: `${THEME.warning}88`, color: THEME.warning }}
              onClick={handleResetPath}
              title="Publish std_msgs/Empty to /ugv/path_reset"
            >
              RESET PATH
            </button>
          </>
        }
      />

      <div style={{ position: "relative", flex: 1, minHeight: 0, backgroundColor: THEME.bgMain }}>
        <svg
          viewBox={`0 0 ${W} ${H}`}
          preserveAspectRatio="xMidYMid slice"
          style={{ width: "100%", height: "100%", display: "block" }}
        >
          {gridLines}

          {/* Origin marker */}
          {(() => {
            const [ox, oy] = toSvg(0, 0);
            return (
              <g>
                <circle cx={ox} cy={oy} r={4} fill="none" stroke={THEME.textSecondary} strokeWidth={1.2} />
                <text x={ox + 7} y={oy - 5} fill={THEME.textSecondary} fontSize={10} fontFamily={THEME.fontMono}>
                  ORIGIN (0,0)
                </text>
              </g>
            );
          })()}

          {/* Planned trajectory (dashed green) */}
          {plannedPts.length > 1 && (
            <polyline
              points={plannedPolyline}
              fill="none"
              stroke={THEME.healthy}
              strokeWidth={2.2}
              strokeDasharray="7 5"
              opacity={0.85}
            />
          )}

          {/* Actual travelled trajectory (solid blue) */}
          {actualPts.length > 1 && (
            <polyline
              points={actualPolyline}
              fill="none"
              stroke={THEME.accent}
              strokeWidth={3}
              strokeLinecap="round"
              strokeLinejoin="round"
            />
          )}

          {/* FOD Detection Markers (only if real detections exist) */}
          {fodItems.map((item) => {
            if (typeof item.x !== "number" || typeof item.y !== "number") return null;
            const [fx, fy] = toSvg(item.x, item.y);
            const col =
              item.reviewStatus === "CONFIRMED"
                ? THEME.critical
                : item.reviewStatus === "REJECTED"
                ? THEME.offline
                : THEME.warning;
            return (
              <g
                key={item.id}
                style={{ cursor: "pointer" }}
                onClick={() => setSelectedFod(item)}
              >
                <circle cx={fx} cy={fy} r={7} fill={`${col}33`} stroke={col} strokeWidth={2} />
                <text x={fx + 9} y={fy + 3} fill={col} fontSize={10} fontFamily={THEME.fontMono}>
                  {item.id}
                </text>
              </g>
            );
          })}

          {/* UGV Physical Footprint + Heading Indicator */}
          {odomFresh && (
            <g transform={`translate(${rx}, ${ry}) rotate(${-yawDeg})`}>
              <rect
                x={-bodyLenPx / 2}
                y={-bodyWidPx / 2}
                width={bodyLenPx}
                height={bodyWidPx}
                rx={3}
                fill="rgba(233, 163, 92, 0.22)"
                stroke={THEME.accent}
                strokeWidth={2}
              />
              {/* Heading arrow (+X forward) */}
              <line
                x1={0}
                y1={0}
                x2={bodyLenPx * 0.85}
                y2={0}
                stroke={THEME.healthy}
                strokeWidth={2.5}
              />
              <polygon
                points={`${bodyLenPx * 0.95},0 ${bodyLenPx * 0.65},-5 ${bodyLenPx * 0.65},5`}
                fill={THEME.healthy}
              />
            </g>
          )}
        </svg>

        {/* Bottom-left Legend & Scale */}
        <div
          style={{
            position: "absolute",
            left: 10,
            bottom: 10,
            backgroundColor: "rgba(5, 5, 7, 0.86)",
            border: `1px solid ${THEME.border}`,
            borderRadius: 5,
            padding: "6px 10px",
            display: "flex",
            alignItems: "center",
            gap: 14,
            fontSize: 10,
            fontFamily: THEME.fontMono,
          }}
        >
          <span style={{ display: "inline-flex", alignItems: "center", gap: 5 }}>
            <span style={{ width: 14, height: 3, backgroundColor: THEME.accent }} />
            ACTUAL ({actualPts.length} pts / {totalDistM.toFixed(1)} m)
          </span>
          <span style={{ display: "inline-flex", alignItems: "center", gap: 5 }}>
            <span
              style={{
                width: 14,
                height: 0,
                borderTop: `2px dashed ${THEME.healthy}`,
              }}
            />
            PLANNED ({plannedPts.length > 0 ? `${plannedPts.length} pts` : "NONE"})
          </span>
          <span style={{ color: THEME.textSecondary }}>GRID: {gridStepM} m</span>
        </div>

        {/* Top-right Pose & GPS Readout */}
        <div
          style={{
            position: "absolute",
            right: 10,
            top: 10,
            backgroundColor: "rgba(5, 5, 7, 0.86)",
            border: `1px solid ${THEME.border}`,
            borderRadius: 5,
            padding: "6px 10px",
            fontSize: 10,
            fontFamily: THEME.fontMono,
            display: "flex",
            flexDirection: "column",
            gap: 3,
          }}
        >
          <div>
            POSE: X={robotX.toFixed(2)}m Y={robotY.toFixed(2)}m HDG={yawDeg.toFixed(1)}°
          </div>
          <div style={{ color: gps ? THEME.healthy : THEME.textSecondary }}>
            {gps && typeof gps.latitude === "number" && typeof gps.longitude === "number"
              ? `GPS: ${gps.latitude.toFixed(6)}, ${gps.longitude.toFixed(6)}`
              : "GPS (/fix): NOT AVAILABLE"}
          </div>
        </div>

        {/* Selected FOD tooltip */}
        {selectedFod && (
          <div
            style={{
              position: "absolute",
              left: 10,
              top: 10,
              backgroundColor: THEME.bgPanel,
              border: `1px solid ${THEME.warning}`,
              borderRadius: 5,
              padding: "8px 10px",
              fontSize: 11,
              maxWidth: 240,
            }}
          >
            <div style={{ display: "flex", justifyContent: "space-between", gap: 10 }}>
              <strong>{selectedFod.classification}</strong>
              <button style={btnStyle} onClick={() => setSelectedFod(null)}>
                ×
              </button>
            </div>
            <div style={{ color: THEME.textSecondary, fontSize: 10, marginTop: 4 }}>
              ID: {selectedFod.id} · Conf: {(selectedFod.confidence * 100).toFixed(0)}% ·{" "}
              {selectedFod.reviewStatus}
            </div>
          </div>
        )}
      </div>
    </div>
  );
}

export function initRunwayMapPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<RunwayMapView context={context} />);
  return () => root.unmount();
}
