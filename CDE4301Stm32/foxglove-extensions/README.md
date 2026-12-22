# FOD Hunter — Foxglove Ground Control Station (GCS)

Industrial Ground Control Station custom Foxglove extension (`fod-hunter.fod-hunter-gcs`) and four mission layouts for the **FOD Hunter** autonomous runway inspection UGV (ROS 2 Jazzy + STM32F446RE micro-ROS).

## Included Custom Panels (7)
1. **FOD Hunter: Status Bar** — Independent WebSocket/STM32 link health, operating mode (`AUTONOMOUS`/`MANUAL`), drive state, live speed (`km/h`), battery SoC/voltage, and operational readiness.
2. **FOD Hunter: Runway Map** — Top-down metric runway map with UGV physical footprint (`0.78 m × 0.575 m`), heading arrow, actual travelled path (`/ugv/path`, solid) vs planned path (`/plan`, dashed), GPS readout (`/fix`), FOD markers, scale grid, and Reset Path button.
3. **FOD Hunter: Drive Control** — Safety-first mode switching (with two-step confirmation before switching to `AUTONOMOUS`) and deadman-gated `/cmd_vel` teleoperation (zero publish on load, auto-stop on release/blur/unmount, hardware E-stop notice for GameSir `[B]`).
4. **FOD Hunter: IMU Attitude** — Aviation-style Artificial Horizon (`imu_link` BNO085 REP-103 ZYX), numerical roll/pitch/yaw/accel/gyro, stale-data detection, and one-click **Tare Level** (`/stm32/imu_cal`).
5. **FOD Hunter: Battery & BMS** — JBD 16S LiFePO4 20Ah monitor with SoC, voltage, current, power (W), 3 NTC temps, 16-cell voltage bar chart, Min/Max/ΔmV imbalance, and BMS health flags.
6. **FOD Hunter: System Health** — Prominent Drive State banner, 10 freshness-checked subsystem cards, and live ROS 2 communication diagnostics table (schema, Hz, age, timeout, status).
7. **FOD Hunter: FOD Inspection** — Detection overview counters, evidence log table, selected evidence inspector, and logged distance. Displays an explicit `NOT CONNECTED` banner when `/fod/detections` is absent (never fabricates detections).

## Installation & Registration in Foxglove
1. **Already installed locally** via `npm run local-install` into `%USERPROFILE%\.foxglove-studio\extensions\`.
2. **Or drag-and-drop** `fod-hunter.fod-hunter-gcs-1.0.0.foxe` directly into the **Foxglove Desktop** window (or Settings → Extensions → Install local extension).
3. Restart / reload Foxglove Desktop.
4. Connect to **`ws://192.168.1.20:8765`**.
5. Import **`layouts/fod_hunter_all_in_one_gcs.json`** (all 4 tabs in one workspace) or any individual layout:
   - `layouts/01_mission_control.json`
   - `layouts/02_telemetry_imu.json`
   - `layouts/03_system_health.json`
   - `layouts/04_fod_inspection.json`

## ROS 2 Topic-to-Panel Mapping
| Topic | Schema | Rate | Panels | Status |
|---|---|---|---|---|
| `/stm32/state` | `std_msgs/msg/Int32MultiArray` | 5 Hz | Status Bar, Runway Map, Drive Control, Battery, System Health, Plots | **LIVE** (encoders `[6],[7]` = `-9999` pending ZLAC CAN readback) |
| `/battery_state` | `sensor_msgs/msg/BatteryState` | 1 Hz | Status Bar, Battery & BMS, System Health, Plots | **LIVE** (16 cells + 3 NTCs) |
| `/imu/data` | `sensor_msgs/msg/Imu` | 20 Hz | IMU Attitude, System Health, Plots | **LIVE** (`imu_link`, unmounted bench sensor) |
| `/odom`, `/ugv/path`, `/ugv/path_reset` | `Odometry`, `Path`, `Empty` | 5 Hz | Status Bar, Runway Map, FOD Inspection, Plots | **LIVE** (open-loop cmd RPM odom) |
| `/camera/image_raw/compressed` | `sensor_msgs/msg/CompressedImage` | 15 Hz | Mission Control, FOD Inspection, System Health | **LIVE** (640×480 JPEG q=55) |
| `/cmd_vel`, `/stm32/mode_cmd`, `/stm32/imu_cal` | `Twist`, `UInt8`, `UInt8` | On demand | Drive Control, IMU Attitude | **LIVE** |
| `/fix` | `sensor_msgs/msg/NavSatFix` | — | Runway Map, System Health | **PENDING** (UM980 GPS node not running) |
| `/lidar_points` | `sensor_msgs/msg/PointCloud2` | — | System Health | **PENDING** (Hesai LiDAR node not running) |
| `/plan` | `nav_msgs/msg/Path` | — | Runway Map, System Health | **PENDING** (Nav2 not launched) |
| `/fod/detections` | `std_msgs/msg/String` (JSON array) | — | Runway Map, FOD Inspection, System Health | **PENDING** (CV pipeline not yet implemented) |

## Rebuilding from Source
```powershell
cd foxglove-extensions
npm run typecheck
npm run build
npm run package
npm run local-install
```
