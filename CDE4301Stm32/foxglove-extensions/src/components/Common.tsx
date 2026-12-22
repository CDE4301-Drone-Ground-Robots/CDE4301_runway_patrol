import React from "react";
import { HealthLevel, THEME, cardStyle, healthColor, sectionLabelStyle } from "../styles/theme";

export function StatusPill({
  label,
  level,
  compact = false,
}: {
  label: string;
  level: HealthLevel;
  compact?: boolean;
}): JSX.Element {
  const color = healthColor(level);
  return (
    <span
      style={{
        display: "inline-flex",
        alignItems: "center",
        gap: 6,
        padding: compact ? "2px 9px" : "4px 11px",
        borderRadius: 999,
        backgroundColor: `${color}18`,
        border: `1px solid ${color}4D`,
        color,
        fontSize: compact ? 10 : 11,
        fontWeight: 500,
        letterSpacing: "0.08em",
        fontFamily: THEME.fontSans,
        whiteSpace: "nowrap",
      }}
    >
      <span
        style={{
          width: 6,
          height: 6,
          borderRadius: "50%",
          backgroundColor: color,
          boxShadow: level === "OFFLINE" ? "none" : `0 0 6px ${color}88`,
          flexShrink: 0,
        }}
      />
      {label}
    </span>
  );
}

export function MetricCard({
  label,
  value,
  unit,
  subtext,
  accentColor = THEME.accent,
}: {
  label: string;
  value: string;
  unit?: string;
  subtext?: string;
  accentColor?: string;
}): JSX.Element {
  return (
    <div
      style={{
        ...cardStyle,
        borderLeft: `2px solid ${accentColor}`,
        display: "flex",
        flexDirection: "column",
        justifyContent: "space-between",
        minWidth: 0,
      }}
    >
      <div style={sectionLabelStyle}>{label}</div>
      <div
        style={{
          display: "flex",
          alignItems: "baseline",
          gap: 5,
          marginTop: 5,
          fontFamily: THEME.fontMono,
        }}
      >
        <span style={{ fontSize: 21, fontWeight: 500, color: THEME.textPrimary }}>{value}</span>
        {unit && <span style={{ fontSize: 11, color: accentColor, fontWeight: 500 }}>{unit}</span>}
      </div>
      {subtext && (
        <div
          style={{
            fontSize: 10.5,
            color: THEME.textSecondary,
            marginTop: 4,
            whiteSpace: "nowrap",
            overflow: "hidden",
            textOverflow: "ellipsis",
          }}
        >
          {subtext}
        </div>
      )}
    </div>
  );
}

export function PanelHeader({
  title,
  subtitle,
  right,
}: {
  title: string;
  subtitle?: string;
  right?: React.ReactNode;
}): JSX.Element {
  return (
    <div
      style={{
        display: "flex",
        alignItems: "center",
        justifyContent: "space-between",
        padding: "9px 14px",
        backgroundColor: THEME.bgPanel,
        borderBottom: `1px solid ${THEME.border}`,
        flexShrink: 0,
        gap: 8,
      }}
    >
      <div style={{ display: "flex", alignItems: "baseline", gap: 10, minWidth: 0 }}>
        <span
          style={{
            fontSize: 11,
            fontWeight: 600,
            letterSpacing: "0.16em",
            textTransform: "uppercase",
            color: THEME.accent,
            whiteSpace: "nowrap",
          }}
        >
          {title}
        </span>
        {subtitle && (
          <span
            style={{
              fontSize: 10.5,
              color: THEME.textMuted,
              fontFamily: THEME.fontMono,
              overflow: "hidden",
              textOverflow: "ellipsis",
              whiteSpace: "nowrap",
            }}
          >
            {subtitle}
          </span>
        )}
      </div>
      {right && <div style={{ display: "flex", alignItems: "center", gap: 6 }}>{right}</div>}
    </div>
  );
}

export function UnavailableBanner({
  title,
  detail,
  topic,
}: {
  title: string;
  detail: string;
  topic?: string;
}): JSX.Element {
  return (
    <div
      style={{
        ...cardStyle,
        backgroundColor: "rgba(255, 255, 255, 0.025)",
        border: `1px dashed ${THEME.borderBronze}`,
        display: "flex",
        flexDirection: "column",
        gap: 5,
        padding: "12px 14px",
      }}
    >
      <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
        <StatusPill label="NOT CONNECTED" level="OFFLINE" compact />
        <span style={{ fontWeight: 500, color: THEME.textPrimary, fontSize: 12 }}>{title}</span>
      </div>
      <div style={{ fontSize: 11, color: THEME.textSecondary, lineHeight: 1.5 }}>{detail}</div>
      {topic && (
        <div style={{ fontSize: 10, fontFamily: THEME.fontMono, color: THEME.textMuted }}>
          Topic: {topic}
        </div>
      )}
    </div>
  );
}
