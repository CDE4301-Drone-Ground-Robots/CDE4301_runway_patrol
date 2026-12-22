import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo, useState } from "react";
import { createRoot } from "react-dom/client";
import { MetricCard, PanelHeader, StatusPill, UnavailableBanner } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { THEME, cardStyle, panelRootStyle, sectionLabelStyle } from "../../styles/theme";
import { FodDetectionItem, PathMsg, StringMsg } from "../../types/ros";
import { isFresh } from "../../utils/rosParsers";

interface FodConfig {
  fodTopic: string;
  pathTopic: string;
  compactSummary?: boolean;
}

const DEFAULT_CONFIG: FodConfig = {
  fodTopic: "/fod/detections",
  pathTopic: "/ugv/path",
  compactSummary: false,
};

function FodInspectionView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: FodConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<FodConfig>),
  };

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const topics = useMemo(() => [cfg.fodTopic, cfg.pathTopic], [cfg.fodTopic, cfg.pathTopic]);
  const { samples, availableTopics, nowMs } = useFoxgloveTopics(context, topics, 1000);

  const fodAdvertised = availableTopics.some((t) => t.name === cfg.fodTopic);
  const fodSample = samples[cfg.fodTopic];
  const fodConnected = fodAdvertised && isFresh(fodSample?.receivedAtMs ?? 0, 15000, nowMs);

  const detections: FodDetectionItem[] = useMemo(() => {
    const raw = fodSample?.msg as StringMsg | undefined;
    if (!raw?.data) return [];
    try {
      const parsed = JSON.parse(raw.data);
      return Array.isArray(parsed) ? (parsed as FodDetectionItem[]) : [];
    } catch {
      return [];
    }
  }, [fodSample]);

  const pathMsg = samples[cfg.pathTopic]?.msg as PathMsg | undefined;
  const travelledM = useMemo(() => {
    const poses = pathMsg?.poses ?? [];
    let d = 0;
    for (let i = 1; i < poses.length; i++) {
      const p0 = poses[i - 1].pose?.position;
      const p1 = poses[i].pose?.position;
      if (p0 && p1) d += Math.hypot(p1.x - p0.x, p1.y - p0.y);
    }
    return d;
  }, [pathMsg]);

  const unreviewed = detections.filter((d) => d.reviewStatus === "UNREVIEWED").length;
  const confirmed = detections.filter((d) => d.reviewStatus === "CONFIRMED").length;
  const rejected = detections.filter((d) => d.reviewStatus === "REJECTED").length;
  const selected = detections.find((d) => d.id === selectedId) ?? detections[0] ?? null;

  return (
    <div style={panelRootStyle}>
      <PanelHeader
        title={cfg.compactSummary ? "FOD Detection Summary" : "FOD Runway Inspection"}
        subtitle={cfg.fodTopic}
        right={
          <StatusPill
            label={fodConnected ? "PIPELINE LIVE" : "NOT CONNECTED"}
            level={fodConnected ? "HEALTHY" : "OFFLINE"}
            compact
          />
        }
      />

      <div style={{ flex: 1, padding: 10, display: "flex", flexDirection: "column", gap: 10, overflowY: "auto" }}>
        {!fodConnected && (
          <UnavailableBanner
            title="FOD Computer Vision Pipeline Not Connected"
            detail="No live FOD detection publisher is currently running on the Jetson. Counters and evidence tables remain empty until a real detection node publishes JSON detection events. No simulated detections are shown."
            topic={`${cfg.fodTopic} (std_msgs/msg/String JSON array)`}
          />
        )}

        {/* Detection Overview Counters */}
        <div style={{ display: "grid", gridTemplateColumns: "repeat(auto-fit, minmax(110px, 1fr))", gap: 8 }}>
          <MetricCard
            label="Total Detections"
            value={fodConnected ? String(detections.length) : "--"}
            accentColor={THEME.accent}
          />
          <MetricCard
            label="Awaiting Review"
            value={fodConnected ? String(unreviewed) : "--"}
            accentColor={THEME.warning}
          />
          <MetricCard
            label="Confirmed FOD"
            value={fodConnected ? String(confirmed) : "--"}
            accentColor={THEME.critical}
          />
          {!cfg.compactSummary && (
            <MetricCard
              label="Rejected"
              value={fodConnected ? String(rejected) : "--"}
              accentColor={THEME.offline}
            />
          )}
          <MetricCard
            label="Distance Logged"
            value={travelledM.toFixed(1)}
            unit="m"
            subtext="From /ugv/path (coverage model pending)"
            accentColor={THEME.healthy}
          />
        </div>

        {/* Full Inspection Evidence Table (Hidden in compact summary) */}
        {!cfg.compactSummary && (
          <div style={{ display: "grid", gridTemplateColumns: "1.6fr 1fr", gap: 10, flex: 1, minHeight: 160 }}>
            <div style={{ ...cardStyle, padding: 0, overflow: "hidden", display: "flex", flexDirection: "column" }}>
              <div style={{ padding: "8px 12px", borderBottom: `1px solid ${THEME.border}`, ...sectionLabelStyle }}>
                Detection Evidence Log
              </div>
              {detections.length === 0 ? (
                <div style={{ padding: 16, color: THEME.textSecondary, fontSize: 11 }}>
                  No detections recorded. When <code>{cfg.fodTopic}</code> publishes real events,
                  each object will appear here with classification, confidence, GPS/odom coordinates,
                  and review status.
                </div>
              ) : (
                <div style={{ overflowY: "auto", flex: 1 }}>
                  <table style={{ width: "100%", borderCollapse: "collapse", fontSize: 11, fontFamily: THEME.fontMono }}>
                    <thead>
                      <tr style={{ backgroundColor: THEME.bgSecondary, color: THEME.textSecondary, textAlign: "left" }}>
                        <th style={{ padding: "6px 8px" }}>ID</th>
                        <th style={{ padding: "6px 8px" }}>Class</th>
                        <th style={{ padding: "6px 8px" }}>Conf</th>
                        <th style={{ padding: "6px 8px" }}>Status</th>
                      </tr>
                    </thead>
                    <tbody>
                      {detections.map((d) => (
                        <tr
                          key={d.id}
                          onClick={() => setSelectedId(d.id)}
                          style={{
                            borderTop: `1px solid ${THEME.borderSubtle}`,
                            backgroundColor: selected?.id === d.id ? THEME.bgHover : "transparent",
                            cursor: "pointer",
                          }}
                        >
                          <td style={{ padding: "6px 8px" }}>{d.id}</td>
                          <td style={{ padding: "6px 8px" }}>{d.classification}</td>
                          <td style={{ padding: "6px 8px" }}>{(d.confidence * 100).toFixed(0)}%</td>
                          <td style={{ padding: "6px 8px" }}>
                            <StatusPill
                              label={d.reviewStatus}
                              level={
                                d.reviewStatus === "CONFIRMED"
                                  ? "FAULT"
                                  : d.reviewStatus === "UNREVIEWED"
                                  ? "WARNING"
                                  : "OFFLINE"
                              }
                              compact
                            />
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              )}
            </div>

            <div style={{ ...cardStyle, display: "flex", flexDirection: "column", gap: 8 }}>
              <div style={sectionLabelStyle}>Selected Evidence Details</div>
              {selected ? (
                <>
                  <div style={{ fontSize: 13, fontWeight: 700 }}>{selected.classification}</div>
                  <div style={{ fontSize: 11, fontFamily: THEME.fontMono, color: THEME.textSecondary }}>
                    ID: {selected.id}
                    <br />
                    Confidence: {(selected.confidence * 100).toFixed(1)}%
                    <br />
                    Location:{" "}
                    {typeof selected.latitude === "number" && typeof selected.longitude === "number"
                      ? `${selected.latitude.toFixed(6)}, ${selected.longitude.toFixed(6)}`
                      : typeof selected.x === "number" && typeof selected.y === "number"
                      ? `X=${selected.x.toFixed(2)}m, Y=${selected.y.toFixed(2)}m`
                      : "N/A"}
                  </div>
                  <div style={{ fontSize: 10, color: THEME.textMuted }}>
                    Evidence ref: {selected.imageRef ?? "No camera snapshot attached"}
                  </div>
                </>
              ) : (
                <div style={{ fontSize: 11, color: THEME.textSecondary }}>
                  Select a detection from the log to inspect coordinates and camera evidence.
                </div>
              )}
            </div>
          </div>
        )}
      </div>
    </div>
  );
}

export function initFodInspectionPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<FodInspectionView context={context} />);
  return () => root.unmount();
}
