import { ExtensionContext } from "@foxglove/extension";
import { initBatteryMonitorPanel } from "./panels/battery-monitor/BatteryMonitorPanel";
import { initFodInspectionPanel } from "./panels/fod-inspection/FodInspectionPanel";
import { initImuAttitudePanel } from "./panels/imu-attitude/ImuAttitudePanel";
import { initRunwayMapPanel } from "./panels/runway-map/RunwayMapPanel";
import { initStatusBarPanel } from "./panels/status-bar/StatusBarPanel";
import { initSystemHealthPanel } from "./panels/system-health/SystemHealthPanel";
import { initTeleopControlPanel } from "./panels/teleop/TeleopControlPanel";

export function activate(extensionContext: ExtensionContext): void {
  extensionContext.registerPanel({
    name: "FOD Hunter: Status Bar",
    initPanel: initStatusBarPanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: Runway Map",
    initPanel: initRunwayMapPanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: Drive Control",
    initPanel: initTeleopControlPanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: IMU Attitude",
    initPanel: initImuAttitudePanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: Battery & BMS",
    initPanel: initBatteryMonitorPanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: System Health",
    initPanel: initSystemHealthPanel,
  });
  extensionContext.registerPanel({
    name: "FOD Hunter: FOD Inspection",
    initPanel: initFodInspectionPanel,
  });
}
