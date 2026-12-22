import { PanelExtensionContext } from "@foxglove/extension";
import React, { useMemo } from "react";
import { createRoot } from "react-dom/client";
import { MetricCard, PanelHeader, StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, cardStyle, panelRootStyle, sectionLabelStyle } from "../../styles/theme";
import { BatteryStateMsg, Int32MultiArrayMsg } from "../../types/ros";
import {
  batteryHealthLabel,
  batteryStatusLabel,
  formatAge,
  getBatterySocPct,
  isFresh,
  parseStm32State,
} from "../../utils/rosParsers";

interface BatteryConfig {
  batteryTopic: string;
  stateTopic: string;
  staleTimeoutMs: number;
}

const DEFAULT_CONFIG: BatteryConfig = {
  batteryTopic: "/battery_state",
  stateTopic: "/stm32/state",
  staleTimeoutMs: 4000,
};

function BatteryMonitorView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: BatteryConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<BatteryConfig>),
  };

  const topics = useMemo(
    () => [cfg.batteryTopic, cfg.stateTopic],
    [cfg.batteryTopic, cfg.stateTopic]
  );
  const { samples, nowMs } = useFoxgloveTopics(context, topics, 500);

  const battSample = samples[cfg.batteryTopic];
  const fresh = isFresh(battSample?.receivedAtMs ?? 0, cfg.staleTimeoutMs, nowMs);
  const batt = fresh ? (battSample?.msg as BatteryStateMsg) : null;
  const stm32 = isFresh(samples[cfg.stateTopic]?.receivedAtMs ?? 0, 1500, nowMs)
    ? parseStm32State(samples[cfg.stateTopic]?.msg as Int32MultiArrayMsg)
    : null;

  const socPct = getBatterySocPct(batt);
  const voltage = typeof batt?.voltage === "number" ? batt.voltage : null;
  const current = typeof batt?.current === "number" ? batt.current : null;
  const powerW = voltage !== null && current !== null ? Math.abs(voltage * current) : null;
  const tempC = typeof batt?.temperature === "number" && !Number.isNaN(batt.temperature) ? batt.temperature : null;

  const cells: number[] = batt?.cell_voltage ? Array.from(batt.cell_voltage) : [];
  const ntcs: number[] = batt?.cell_temperature ? Array.from(batt.cell_temperature) : [];

  const minCell = cells.length > 0 ? Math.min(...cells) : null;
  const maxCell = cells.length > 0 ? Math.max(...cells) : null;
  const deltaMv = minCell !== null && maxCell !== null ? (maxCell - minCell) * 1000 : null;

  const healthCode = batt?.power_supply_health;
  const healthText = batteryHealthLabel(healthCode);
  const statusText = batteryStatusLabel(batt?.power_supply_status);

  let level: HealthLevel = "OFFLINE";
  if (fresh && batt?.present) {
    if ((healthCode !== undefined && healthCode > 1) || (stm32 && !stm32.bmsOk) || (socPct !== null && socPct <= 15)) {
      level = "FAULT";
    } else if ((socPct !== null && socPct <= 30) || (deltaMv !== null && deltaMv > 80)) {
      level = "WARNING";
    } else {
      level = "HEALTHY";
    }
  } else if (battSample) {
    level = "WARNING";
  }

  return (
    <div style={panelRootStyle}>
      <PanelHeader
        title="Battery & JBD BMS"
        subtitle={batt?.serial_number ? `${batt.serial_number} · ${batt.location ?? ""}` : cfg.batteryTopic}
        right={
          <>
            <StatusPill label={fresh ? healthText : battSample ? `STALE (${formatAge(battSample.receivedAtMs, nowMs)})` : "OFFLINE"} level={level} compact />
            {fresh && <StatusPill label={statusText} level="HEALTHY" compact />}
          </>
        }
      />

      <div style={{ flex: 1, padding: 10, display: "flex", flexDirection: "column", gap: 10, overflowY: "auto" }}>
        {/* Primary Electrical KPIs */}
        <div style={{ display: "grid", gridTemplateColumns: "repeat(auto-fit, minmax(115px, 1fr))", gap: 8 }}>
          <MetricCard
            label="State of Charge"
            value={socPct !== null ? socPct.toFixed(0) : "--"}
            unit="%"
            subtext={
              batt?.charge !== undefined && batt?.capacity !== undefined
                ? `${batt.charge.toFixed(2)} / ${batt.capacity.toFixed(1)} Ah`
                : "JBD 16S LiFePO4"
            }
            accentColor={
              socPct === null
                ? THEME.offline
                : socPct <= 20
                ? THEME.critical
                : socPct <= 35
                ? THEME.warning
                : THEME.healthy
            }
          />
          <MetricCard
            label="Pack Voltage"
            value={voltage !== null ? voltage.toFixed(2) : "--"}
            unit="V"
            subtext={cells.length > 0 ? `${cells.length}S series pack` : "No cell data"}
            accentColor={THEME.accent}
          />
          <MetricCard
            label="Current Draw"
            value={current !== null ? current.toFixed(2) : "--"}
            unit="A"
            subtext={current !== null ? (current > 0.05 ? "Charging (+)" : current < -0.05 ? "Discharging (-)" : "Idle") : "No data"}
            accentColor={THEME.warning}
          />
          <MetricCard
            label="Power"
            value={powerW !== null ? powerW.toFixed(0) : "--"}
            unit="W"
            subtext="Instantaneous V × |I|"
            accentColor={THEME.accent}
          />
          <MetricCard
            label="BMS Temp"
            value={tempC !== null ? tempC.toFixed(1) : "--"}
            unit="°C"
            subtext={
              ntcs.length > 1
                ? ntcs.map((t, i) => `T${i + 1}:${t.toFixed(1)}°`).join(" ")
                : "Primary NTC"
            }
            accentColor={tempC !== null && tempC > 50 ? THEME.critical : THEME.healthy}
          />
        </div>

        {/* 16-Cell Voltage Distribution & Imbalance */}
        <div style={{ ...cardStyle, display: "flex", flexDirection: "column", gap: 8 }}>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", flexWrap: "wrap", gap: 8 }}>
            <span style={sectionLabelStyle}>Individual Cell Voltages ({cells.length} cells)</span>
            <div style={{ display: "flex", gap: 12, fontSize: 10, fontFamily: THEME.fontMono }}>
              <span style={{ color: THEME.textSecondary }}>
                MIN: <strong style={{ color: THEME.textPrimary }}>{minCell !== null ? `${minCell.toFixed(3)}V` : "--"}</strong>
              </span>
              <span style={{ color: THEME.textSecondary }}>
                MAX: <strong style={{ color: THEME.textPrimary }}>{maxCell !== null ? `${maxCell.toFixed(3)}V` : "--"}</strong>
              </span>
              <span style={{ color: deltaMv !== null && deltaMv > 80 ? THEME.warning : THEME.healthy }}>
                Δ IMBALANCE: <strong>{deltaMv !== null ? `${deltaMv.toFixed(0)} mV` : "--"}</strong>
              </span>
            </div>
          </div>

          {cells.length > 0 ? (
            <div
              style={{
                display: "grid",
                gridTemplateColumns: `repeat(${Math.min(cells.length, 16)}, minmax(18px, 1fr))`,
                gap: 4,
                alignItems: "end",
                height: 86,
                paddingTop: 6,
              }}
            >
              {cells.map((v, idx) => {
                /* LiFePO4 nominal visualization range: 2.80 V .. 3.65 V */
                const frac = Math.max(0.05, Math.min(1, (v - 2.8) / (3.65 - 2.8)));
                const isMin = minCell !== null && Math.abs(v - minCell) < 1e-4;
                const barCol = v < 3.0 || v > 3.6 ? THEME.critical : isMin ? THEME.warning : THEME.healthy;
                return (
                  <div
                    key={idx}
                    title={`Cell ${idx + 1}: ${v.toFixed(3)} V`}
                    style={{ display: "flex", flexDirection: "column", alignItems: "center", height: "100%", justifyContent: "flex-end", gap: 2 }}
                  >
                    <span style={{ fontSize: 8, fontFamily: THEME.fontMono, color: THEME.textSecondary }}>
                      {v.toFixed(2)}
                    </span>
                    <div
                      style={{
                        width: "100%",
                        height: `${Math.round(frac * 56)}px`,
                        backgroundColor: `${barCol}CC`,
                        borderRadius: "2px 2px 0 0",
                      }}
                    />
                    <span style={{ fontSize: 8, fontFamily: THEME.fontMono, color: THEME.textMuted }}>
                      C{idx + 1}
                    </span>
                  </div>
                );
              })}
            </div>
          ) : (
            <div style={{ fontSize: 11, color: THEME.textSecondary, padding: "12px 0" }}>
              Waiting for /battery_state cell_voltage array...
            </div>
          )}
        </div>
      </div>
    </div>
  );
}

export function initBatteryMonitorPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<BatteryMonitorView context={context} />);
  return () => root.unmount();
}
