import { PanelExtensionContext } from "@foxglove/extension";
import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { PanelHeader, StatusPill } from "../../components/Common";
import { useFoxgloveTopics } from "../../hooks/useTopicTracker";
import { HealthLevel, THEME, cardStyle, panelRootStyle, sectionLabelStyle } from "../../styles/theme";
import { Int32MultiArrayMsg } from "../../types/ros";
import { isFresh, parseStm32State } from "../../utils/rosParsers";

interface TeleopConfig {
  cmdVelTopic: string;
  modeCmdTopic: string;
  stateTopic: string;
  maxLinearMps: number;
  maxAngularRadps: number;
  publishHz: number;
}

const DEFAULT_CONFIG: TeleopConfig = {
  cmdVelTopic: "/cmd_vel",
  modeCmdTopic: "/stm32/mode_cmd",
  stateTopic: "/stm32/state",
  maxLinearMps: 0.45,
  maxAngularRadps: 0.75,
  publishHz: 10,
};

/**
 * Safety-first Teleoperation & Mode Control Panel:
 * - NEVER publishes /cmd_vel on mount or initialization.
 * - Requires holding the Deadman button while commanding motion.
 * - Immediately publishes zero Twist and disarms deadman on release, blur, or unmount.
 * - Mode switch to AUTONOMOUS requires explicit two-step confirmation.
 * - Hardware E-Stop remains on GameSir [B]; GUI stop is clearly labelled software-only.
 */
function TeleopControlView({ context }: { context: PanelExtensionContext }): JSX.Element {
  const cfg: TeleopConfig = {
    ...DEFAULT_CONFIG,
    ...(context.initialState as Partial<TeleopConfig>),
  };

  const [deadmanHeld, setDeadmanHeld] = useState(false);
  const [speedScale, setSpeedScale] = useState(0.5);
  const [activeCmd, setActiveCmd] = useState<{ vx: number; wz: number }>({ vx: 0, wz: 0 });
  const [confirmAuto, setConfirmAuto] = useState(false);
  const [isPublishing, setIsPublishing] = useState(false);

  const advertisedRef = useRef(false);
  const activeCmdRef = useRef(activeCmd);
  activeCmdRef.current = activeCmd;
  const deadmanRef = useRef(deadmanHeld);
  deadmanRef.current = deadmanHeld;
  const heldKeysRef = useRef<Set<string>>(new Set());

  const topics = useMemo(() => [cfg.stateTopic], [cfg.stateTopic]);
  const { samples, availableTopics, nowMs } = useFoxgloveTopics(context, topics, 500);

  const stm32Fresh = isFresh(samples[cfg.stateTopic]?.receivedAtMs ?? 0, 1500, nowMs);
  const stm32 = stm32Fresh
    ? parseStm32State(samples[cfg.stateTopic]?.msg as Int32MultiArrayMsg)
    : null;
  const canPublish = Boolean(context.advertise && context.publish) && availableTopics.length > 0;

  const ensureAdvertised = useCallback(() => {
    if (!advertisedRef.current && context.advertise) {
      context.advertise(cfg.cmdVelTopic, "geometry_msgs/msg/Twist");
      context.advertise(cfg.modeCmdTopic, "std_msgs/msg/UInt8");
      advertisedRef.current = true;
    }
  }, [context, cfg.cmdVelTopic, cfg.modeCmdTopic]);

  const publishTwist = useCallback(
    (vx: number, wz: number) => {
      if (!canPublish || !context.publish) return;
      ensureAdvertised();
      context.publish(cfg.cmdVelTopic, {
        linear: { x: vx, y: 0, z: 0 },
        angular: { x: 0, y: 0, z: wz },
      });
    },
    [canPublish, context, ensureAdvertised, cfg.cmdVelTopic]
  );

  const sendStopAndDisarm = useCallback(() => {
    heldKeysRef.current.clear();
    setDeadmanHeld(false);
    setActiveCmd({ vx: 0, wz: 0 });
    setIsPublishing(false);
    if (advertisedRef.current) {
      publishTwist(0, 0);
    }
  }, [publishTwist]);

  /* Continuous 10 Hz publish loop while armed & a direction is held (no teardown on key repeat) */
  useEffect(() => {
    if (!deadmanHeld) {
      setIsPublishing(false);
      return;
    }
    const id = window.setInterval(() => {
      const cmd = activeCmdRef.current;
      if (deadmanRef.current && (cmd.vx !== 0 || cmd.wz !== 0)) {
        setIsPublishing(true);
        publishTwist(cmd.vx, cmd.wz);
      } else {
        setIsPublishing(false);
      }
    }, Math.round(1000 / Math.max(cfg.publishHz, 2)));

    return () => {
      window.clearInterval(id);
      setIsPublishing(false);
    };
  }, [deadmanHeld, cfg.publishHz, publishTwist]);

  /* Safety + multi-key arc driving: combine W/S (vx) and A/D (wz) simultaneously */
  useEffect(() => {
    const DRIVE_KEYS = new Set([
      "KeyW", "KeyS", "KeyA", "KeyD",
      "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight",
    ]);

    const applyHeldKeys = () => {
      if (!deadmanRef.current) return;
      const keys = heldKeysRef.current;
      const l = cfg.maxLinearMps * speedScale;
      const a = cfg.maxAngularRadps * speedScale;
      const fwd = keys.has("KeyW") || keys.has("ArrowUp");
      const rev = keys.has("KeyS") || keys.has("ArrowDown");
      const left = keys.has("KeyA") || keys.has("ArrowLeft");
      const right = keys.has("KeyD") || keys.has("ArrowRight");

      const vx = (fwd ? l : 0) + (rev ? -l : 0);
      const wz = (left ? a : 0) + (right ? -a : 0);
      setActiveCmd({ vx, wz });
      publishTwist(vx, wz);
    };

    const onKeyDown = (e: KeyboardEvent) => {
      if (e.repeat) return;
      if (e.code === "Space" || e.key === "Shift") {
        e.preventDefault();
        setDeadmanHeld(true);
        return;
      }
      if (!DRIVE_KEYS.has(e.code)) return;
      if (!deadmanRef.current) return;
      e.preventDefault();
      heldKeysRef.current.add(e.code);
      applyHeldKeys();
    };

    const onKeyUp = (e: KeyboardEvent) => {
      if (e.code === "Space" || e.key === "Shift") {
        e.preventDefault();
        sendStopAndDisarm();
        return;
      }
      if (!DRIVE_KEYS.has(e.code)) return;
      heldKeysRef.current.delete(e.code);
      applyHeldKeys();
    };

    const onBlur = () => sendStopAndDisarm();
    window.addEventListener("keydown", onKeyDown, true);
    window.addEventListener("keyup", onKeyUp, true);
    window.addEventListener("blur", onBlur);
    return () => {
      window.removeEventListener("keydown", onKeyDown, true);
      window.removeEventListener("keyup", onKeyUp, true);
      window.removeEventListener("blur", onBlur);
      sendStopAndDisarm();
    };
  }, [sendStopAndDisarm, publishTwist, cfg.maxLinearMps, cfg.maxAngularRadps, speedScale]);

  const sendMode = (modeVal: number) => {
    if (!canPublish || !context.publish) return;
    ensureAdvertised();
    context.publish(cfg.modeCmdTopic, { data: modeVal });
    setConfirmAuto(false);
  };

  const lin = cfg.maxLinearMps * speedScale;
  const ang = cfg.maxAngularRadps * speedScale;

  const startDir = (vx: number, wz: number) => {
    if (!deadmanHeld) return;
    setActiveCmd({ vx, wz });
    publishTwist(vx, wz);
  };
  const stopDir = () => {
    setActiveCmd({ vx: 0, wz: 0 });
    if (advertisedRef.current) publishTwist(0, 0);
  };

  const dirBtn = (label: string, vx: number, wz: number): JSX.Element => {
    const active = deadmanHeld && activeCmd.vx === vx && activeCmd.wz === wz && (vx !== 0 || wz !== 0);
    return (
      <button
        disabled={!deadmanHeld || !canPublish}
        onPointerDown={(e) => {
          e.currentTarget.setPointerCapture(e.pointerId);
          startDir(vx, wz);
        }}
        onPointerUp={(e) => {
          if (e.currentTarget.hasPointerCapture(e.pointerId)) {
            e.currentTarget.releasePointerCapture(e.pointerId);
          }
          stopDir();
        }}
        onPointerCancel={stopDir}
        style={{
          backgroundColor: active ? THEME.accent : THEME.bgSecondary,
          color: !deadmanHeld || !canPublish ? THEME.textMuted : THEME.textPrimary,
          border: `1px solid ${active ? THEME.accent : THEME.border}`,
          borderRadius: 5,
          padding: "10px 8px",
          fontWeight: 700,
          fontSize: 12,
          cursor: deadmanHeld && canPublish ? "pointer" : "not-allowed",
        }}
      >
        {label}
      </button>
    );
  };

  const pubLevel: HealthLevel = !canPublish
    ? "OFFLINE"
    : isPublishing
    ? "HEALTHY"
    : deadmanHeld
    ? "WARNING"
    : "OFFLINE";

  return (
    <div style={panelRootStyle} tabIndex={0}>
      <PanelHeader
        title="Drive & Mode Control"
        subtitle={cfg.cmdVelTopic}
        right={
          <StatusPill
            label={
              !canPublish
                ? "DISCONNECTED"
                : isPublishing
                ? "PUBLISHING"
                : deadmanHeld
                ? "ARMED"
                : "DISARMED"
            }
            level={pubLevel}
            compact
          />
        }
      />

      <div style={{ padding: 10, display: "flex", flexDirection: "column", gap: 10, overflowY: "auto", flex: 1 }}>
        {/* Operating Mode Switch */}
        <div style={{ ...cardStyle, display: "flex", flexDirection: "column", gap: 8 }}>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
            <span style={sectionLabelStyle}>Operating Mode</span>
            <StatusPill
              label={stm32 ? stm32.controlMode : "NO TELEMETRY"}
              level={
                !stm32 ? "OFFLINE" : stm32.controlMode === "AUTONOMOUS" ? "HEALTHY" : "WARNING"
              }
              compact
            />
          </div>

          {!confirmAuto ? (
            <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: 6 }}>
              <button
                disabled={!canPublish}
                onClick={() => sendMode(1)}
                style={{
                  padding: "7px 8px",
                  borderRadius: 4,
                  border: `1px solid ${THEME.border}`,
                  backgroundColor:
                    stm32?.controlMode === "MANUAL" ? THEME.accent : THEME.bgSecondary,
                  color: THEME.textPrimary,
                  fontWeight: 600,
                  fontSize: 11,
                  cursor: canPublish ? "pointer" : "not-allowed",
                }}
              >
                MANUAL (GAMEPAD)
              </button>
              <button
                disabled={!canPublish}
                onClick={() => setConfirmAuto(true)}
                style={{
                  padding: "7px 8px",
                  borderRadius: 4,
                  border: `1px solid ${THEME.healthy}66`,
                  backgroundColor:
                    stm32?.controlMode === "AUTONOMOUS" ? `${THEME.healthy}33` : THEME.bgSecondary,
                  color: THEME.healthy,
                  fontWeight: 600,
                  fontSize: 11,
                  cursor: canPublish ? "pointer" : "not-allowed",
                }}
              >
                AUTONOMOUS (ROS)
              </button>
            </div>
          ) : (
            <div
              style={{
                backgroundColor: `${THEME.warning}1A`,
                border: `1px solid ${THEME.warning}`,
                borderRadius: 4,
                padding: 8,
                display: "flex",
                flexDirection: "column",
                gap: 6,
              }}
            >
              <div style={{ fontSize: 11, color: THEME.warning, fontWeight: 600 }}>
                Confirm switch to AUTONOMOUS (/cmd_vel)?
              </div>
              <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: 6 }}>
                <button
                  onClick={() => sendMode(0)}
                  style={{
                    padding: "6px",
                    borderRadius: 4,
                    border: "none",
                    backgroundColor: THEME.healthy,
                    color: "#0B1117",
                    fontWeight: 700,
                    fontSize: 11,
                    cursor: "pointer",
                  }}
                >
                  CONFIRM AUTO
                </button>
                <button
                  onClick={() => setConfirmAuto(false)}
                  style={{
                    padding: "6px",
                    borderRadius: 4,
                    border: `1px solid ${THEME.border}`,
                    backgroundColor: THEME.bgSecondary,
                    color: THEME.textPrimary,
                    fontSize: 11,
                    cursor: "pointer",
                  }}
                >
                  CANCEL
                </button>
              </div>
            </div>
          )}
        </div>

        {/* Speed Cap + Deadman */}
        <div style={{ ...cardStyle, display: "flex", flexDirection: "column", gap: 8 }}>
          <div style={{ display: "flex", justifyContent: "space-between", fontSize: 11 }}>
            <span style={sectionLabelStyle}>GUI Teleop Speed Limit</span>
            <span style={{ fontFamily: THEME.fontMono, color: THEME.accent }}>
              {lin.toFixed(2)} m/s · {ang.toFixed(2)} rad/s
            </span>
          </div>
          <input
            type="range"
            min={0.2}
            max={1.0}
            step={0.1}
            value={speedScale}
            onChange={(e) => setSpeedScale(parseFloat(e.target.value))}
            style={{ width: "100%", accentColor: THEME.accent }}
          />

          {stm32?.controlMode === "MANUAL" && (
            <div
              style={{
                fontSize: 10,
                color: THEME.warning,
                backgroundColor: `${THEME.warning}15`,
                border: `1px solid ${THEME.warning}55`,
                borderRadius: 4,
                padding: "5px 8px",
              }}
            >
              STM32 is in <strong>MANUAL (GAMEPAD)</strong> mode — switch to{" "}
              <strong>AUTONOMOUS (ROS)</strong> above for Foxglove /cmd_vel control.
            </div>
          )}

          <button
            disabled={!canPublish}
            onClick={() => {
              if (deadmanHeld) {
                sendStopAndDisarm();
              } else {
                setDeadmanHeld(true);
              }
            }}
            style={{
              padding: "9px 10px",
              borderRadius: 5,
              border: `1px solid ${deadmanHeld ? THEME.healthy : THEME.warning}`,
              backgroundColor: deadmanHeld ? `${THEME.healthy}33` : `${THEME.warning}1A`,
              color: deadmanHeld ? THEME.healthy : THEME.warning,
              fontWeight: 700,
              fontSize: 11,
              letterSpacing: "0.06em",
              cursor: canPublish ? "pointer" : "not-allowed",
            }}
          >
            {deadmanHeld
              ? "ARMED — HOLD FWD/REV/LEFT/RIGHT OR W/A/S/D (CLICK TO DISARM)"
              : "CLICK TO ARM GUI DRIVE (OR HOLD SHIFT)"}
          </button>

          {/* D-Pad Controls */}
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr 1fr", gap: 6 }}>
            <div />
            {dirBtn("▲ FWD", lin, 0)}
            <div />
            {dirBtn("◀ LEFT", 0, ang)}
            <button
              onClick={sendStopAndDisarm}
              style={{
                backgroundColor: `${THEME.critical}26`,
                color: THEME.critical,
                border: `1px solid ${THEME.critical}`,
                borderRadius: 5,
                padding: "10px 8px",
                fontWeight: 700,
                fontSize: 11,
                cursor: "pointer",
              }}
            >
              STOP
            </button>
            {dirBtn("RIGHT ▶", 0, -ang)}
            <div />
            {dirBtn("▼ REV", -lin, 0)}
            <div />
          </div>
        </div>

        {/* Hardware E-Stop Notice */}
        <div
          style={{
            fontSize: 10,
            color: THEME.textSecondary,
            backgroundColor: THEME.bgSecondary,
            border: `1px solid ${THEME.border}`,
            borderRadius: 4,
            padding: "6px 8px",
            lineHeight: 1.4,
          }}
        >
          <strong style={{ color: THEME.critical }}>SAFETY:</strong> GUI STOP sends 0 m/s over ROS
          (300 ms STM32 watchdog). It is <strong>not</strong> a hardware E-Stop. Use{" "}
          <strong>GameSir [B]</strong> or physical E-Stop for emergency halt.
        </div>
      </div>
    </div>
  );
}

export function initTeleopControlPanel(context: PanelExtensionContext): () => void {
  const root = createRoot(context.panelElement);
  root.render(<TeleopControlView context={context} />);
  return () => root.unmount();
}
