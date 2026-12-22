/* FOD Hunter (ASI-406) — Obsidian, Warm Bronze & Ivory Design System
 * Matched directly to https://cde4301-drone-ground-robots.github.io/CDE4301_runway_patrol/ */

export const THEME = {
  bgMain: "#0b0b10",            /* --vp-c-bg obsidian */
  bgStage: "#050507",           /* --ov-stage deep stage */
  bgPanel: "#101118",           /* elevated dark slate */
  bgSecondary: "#15161f",       /* --vp-c-bg-soft */
  bgGlass: "rgba(255, 255, 255, 0.035)",
  bgHover: "rgba(233, 163, 92, 0.12)",
  border: "rgba(255, 255, 255, 0.09)",
  borderSubtle: "rgba(255, 255, 255, 0.05)",
  borderBronze: "rgba(233, 163, 92, 0.28)",
  textPrimary: "#f3eee7",       /* --ov-ink warm ivory */
  textSecondary: "rgba(243, 238, 231, 0.72)", /* --ov-ink-2 */
  textMuted: "rgba(243, 238, 231, 0.46)",     /* --ov-ink-3 */
  accent: "#e9a35c",            /* --ov-amber / --ov-bronze */
  accentSoft: "#f0b878",        /* --vp-c-brand-1 */
  ice: "#81a0d8",               /* --ov-ice / steel blue */
  iceBright: "#bfe6ff",
  healthy: "#8be0a4",           /* .mst-detail__status sage green */
  warning: "#e9a35c",           /* warm amber */
  critical: "#e56b6f",          /* muted aviation red */
  offline: "#7a7d8a",
  fontSans:
    '"Inter", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif',
  fontMono:
    '"JetBrains Mono", "Fira Code", Consolas, "Courier New", monospace',
} as const;

export type HealthLevel = "HEALTHY" | "WARNING" | "FAULT" | "OFFLINE";

export function healthColor(level: HealthLevel): string {
  switch (level) {
    case "HEALTHY":
      return THEME.healthy;
    case "WARNING":
      return THEME.warning;
    case "FAULT":
      return THEME.critical;
    case "OFFLINE":
    default:
      return THEME.offline;
  }
}

export const panelRootStyle: React.CSSProperties = {
  width: "100%",
  height: "100%",
  boxSizing: "border-box",
  backgroundColor: THEME.bgMain,
  color: THEME.textPrimary,
  fontFamily: THEME.fontSans,
  fontSize: 12,
  display: "flex",
  flexDirection: "column",
  overflow: "hidden",
  userSelect: "none",
};

export const cardStyle: React.CSSProperties = {
  backgroundColor: THEME.bgGlass,
  border: `1px solid ${THEME.border}`,
  borderRadius: 10,
  padding: "11px 14px",
  boxSizing: "border-box",
};

export const sectionLabelStyle: React.CSSProperties = {
  fontSize: 10,
  fontWeight: 600,
  letterSpacing: "0.16em",
  textTransform: "uppercase",
  color: THEME.textMuted,
};
