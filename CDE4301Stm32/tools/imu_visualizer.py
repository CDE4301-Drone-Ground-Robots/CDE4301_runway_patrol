"""
Real-time 3D Visualizer for STM32 + Adafruit BNO085 IMU
- Uses only Python standard library (tkinter + Windows Win32 serial via ctypes)
- No pip installs required!
- Close PlatformIO Serial Monitor before connecting (only one app can open COM3).
"""

import ctypes
from ctypes import wintypes
import math
import re
import threading
import time
import tkinter as tk
from tkinter import ttk
import winreg


# ==============================================================================
# Native Windows Serial Reader (No pyserial required)
# ==============================================================================
GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
PURGE_RXCLEAR = 0x0008
PURGE_TXCLEAR = 0x0004


class DCB(ctypes.Structure):
    _fields_ = [
        ("DCBlength", wintypes.DWORD),
        ("BaudRate", wintypes.DWORD),
        ("fFlags", wintypes.DWORD),
        ("wReserved", wintypes.WORD),
        ("XonLim", wintypes.WORD),
        ("XoffLim", wintypes.WORD),
        ("ByteSize", wintypes.BYTE),
        ("Parity", wintypes.BYTE),
        ("StopBits", wintypes.BYTE),
        ("XonChar", ctypes.c_char),
        ("XoffChar", ctypes.c_char),
        ("ErrorChar", ctypes.c_char),
        ("EofChar", ctypes.c_char),
        ("EvtChar", ctypes.c_char),
        ("wReserved1", wintypes.WORD),
    ]


class COMMTIMEOUTS(ctypes.Structure):
    _fields_ = [
        ("ReadIntervalTimeout", wintypes.DWORD),
        ("ReadTotalTimeoutMultiplier", wintypes.DWORD),
        ("ReadTotalTimeoutConstant", wintypes.DWORD),
        ("WriteTotalTimeoutMultiplier", wintypes.DWORD),
        ("WriteTotalTimeoutConstant", wintypes.DWORD),
    ]


kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
    ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE
]


def list_com_ports():
    ports = []
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM") as key:
            idx = 0
            while True:
                try:
                    _, val, _ = winreg.EnumValue(key, idx)
                    ports.append(val)
                    idx += 1
                except OSError:
                    break
    except OSError:
        pass
    return sorted(ports)


class WinSerialPort:
    def __init__(self, port: str, baud: int = 115200):
        self.handle = kernel32.CreateFileW(
            f"\\\\.\\{port}",
            GENERIC_READ | GENERIC_WRITE,
            0,
            None,
            OPEN_EXISTING,
            0,
            None,
        )
        if self.handle == INVALID_HANDLE_VALUE:
            err = ctypes.get_last_error()
            raise OSError(f"Cannot open {port} (WinError {err}). Close PlatformIO Serial Monitor first!")

        dcb = DCB()
        dcb.DCBlength = ctypes.sizeof(DCB)
        if not kernel32.GetCommState(self.handle, ctypes.byref(dcb)):
            self.close()
            raise OSError("GetCommState failed")

        if not kernel32.BuildCommDCBW(f"baud={baud} parity=N data=8 stop=1", ctypes.byref(dcb)):
            self.close()
            raise OSError("BuildCommDCBW failed")

        if not kernel32.SetCommState(self.handle, ctypes.byref(dcb)):
            self.close()
            raise OSError("SetCommState failed")

        timeouts = COMMTIMEOUTS(20, 0, 50, 0, 50)
        kernel32.SetCommTimeouts(self.handle, ctypes.byref(timeouts))
        kernel32.PurgeComm(self.handle, PURGE_RXCLEAR | PURGE_TXCLEAR)

    def read(self, n: int = 256) -> bytes:
        buf = ctypes.create_string_buffer(n)
        read_bytes = wintypes.DWORD(0)
        ok = kernel32.ReadFile(self.handle, buf, n, ctypes.byref(read_bytes), None)
        if not ok:
            return b""
        return buf.raw[: read_bytes.value]

    def close(self):
        if self.handle and self.handle != INVALID_HANDLE_VALUE:
            kernel32.CloseHandle(self.handle)
            self.handle = None


# ==============================================================================
# Quaternion & 3D Math Helpers (x=qi, y=qj, z=qk, w=qr)
# ==============================================================================
def q_norm(q):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w)
    if n < 1e-6:
        return (0.0, 0.0, 0.0, 1.0)
    return (x / n, y / n, z / n, w / n)


def q_conj(q):
    x, y, z, w = q
    return (-x, -y, -z, w)


def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    )


def q_from_euler_deg(yaw_d, pitch_d, roll_d):
    cy = math.cos(math.radians(yaw_d) * 0.5)
    sy = math.sin(math.radians(yaw_d) * 0.5)
    cp = math.cos(math.radians(pitch_d) * 0.5)
    sp = math.sin(math.radians(pitch_d) * 0.5)
    cr = math.cos(math.radians(roll_d) * 0.5)
    sr = math.sin(math.radians(roll_d) * 0.5)
    return q_norm((
        sr * cp * cy - cr * sp * sy,
        cr * sp * cy + sr * cp * sy,
        cr * cp * sy - sr * sp * cy,
        cr * cp * cy + sr * sp * sy,
    ))


def q_to_euler_deg(q):
    x, y, z, w = q_norm(q)
    roll = math.degrees(math.atan2(2.0 * (w * x + y * z), 1.0 - 2.0 * (x * x + y * y)))
    sp = max(-1.0, min(1.0, 2.0 * (w * y - z * x)))
    pitch = math.degrees(math.asin(sp))
    yaw = math.degrees(math.atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z)))
    return yaw, pitch, roll


def q_rot_vec(q, v):
    x, y, z, w = q
    vx, vy, vz = v
    # v' = v + 2 * cross(q_xyz, cross(q_xyz, v) + w * v)
    tx = 2.0 * (y * vz - z * vy)
    ty = 2.0 * (z * vx - x * vz)
    tz = 2.0 * (x * vy - y * vx)
    return (
        vx + w * tx + (y * tz - z * ty),
        vy + w * ty + (z * tx - x * tz),
        vz + w * tz + (x * ty - y * tx),
    )


def make_box(cx, cy, cz, sx, sy, sz, colors):
    """Returns list of (vertices_4, color) faces for a 3D box."""
    hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
    v = [
        (cx - hx, cy - hy, cz - hz),  # 0
        (cx + hx, cy - hy, cz - hz),  # 1
        (cx + hx, cy + hy, cz - hz),  # 2
        (cx - hx, cy + hy, cz - hz),  # 3
        (cx - hx, cy - hy, cz + hz),  # 4
        (cx + hx, cy - hy, cz + hz),  # 5
        (cx + hx, cy + hy, cz + hz),  # 6
        (cx - hx, cy + hy, cz + hz),  # 7
    ]
    faces = [
        ([v[4], v[5], v[6], v[7]], colors["top"]),
        ([v[0], v[3], v[2], v[1]], colors["bottom"]),
        ([v[1], v[2], v[6], v[5]], colors["front"]),   # +X
        ([v[0], v[4], v[7], v[3]], colors["back"]),    # -X
        ([v[2], v[3], v[7], v[6]], colors["left"]),    # +Y
        ([v[0], v[1], v[5], v[4]], colors["right"]),   # -Y
    ]
    return faces


# ==============================================================================
# 3D IMU Visualizer App
# ==============================================================================
LINE_RE = re.compile(
    r"Yaw:\s*([-\d.]+)\s*\|\s*Pitch:\s*([-\d.]+)\s*\|\s*Roll:\s*([-\d.]+)"
    r"\s*\|\s*Accel:\s*([-\d.]+),\s*([-\d.]+),\s*([-\d.]+)"
    r"\s*\|\s*Gyro:\s*([-\d.]+),\s*([-\d.]+),\s*([-\d.]+)"
    r"(?:\s*\|\s*Q:\s*([-\d.]+),\s*([-\d.]+),\s*([-\d.]+),\s*([-\d.]+))?"
)


class IMUVisualizer(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("STM32 BNO085 3D IMU Visualizer")
        self.geometry("1060x680")
        self.configure(bg="#111827")

        # Serial state
        self.ser = None
        self.running = False
        self.lock = threading.Lock()

        # Latest sensor state
        self.raw_q = (0.0, 0.0, 0.0, 1.0)
        self.tare_q = (0.0, 0.0, 0.0, 1.0)
        self.tare_mode = "none"  # "none", "yaw", "full"
        self.accel = (0.0, 0.0, 9.81)
        self.gyro = (0.0, 0.0, 0.0)
        self.pkt_times = []
        self.last_line = ""

        # Camera orbit (drag on canvas to rotate view)
        self.cam_yaw = math.radians(35.0)
        self.cam_pitch = math.radians(25.0)
        self.drag_start = None

        # 3D model of the Adafruit BNO085 breakout board (long along X, short along Y)
        self.model_faces = []
        # Main matte-black PCB
        self.model_faces += make_box(0, 0, 0, 2.2, 1.4, 0.14, {
            "top": "#1E293B", "bottom": "#0F172A",
            "front": "#334155", "back": "#334155",
            "left": "#334155", "right": "#334155",
        })
        # Central BNO085 QFN chip
        self.model_faces += make_box(0, 0, 0.11, 0.55, 0.55, 0.08, {
            "top": "#090D16", "bottom": "#090D16",
            "front": "#1F2937", "back": "#1F2937",
            "left": "#1F2937", "right": "#1F2937",
        })
        # Gold header strip along -Y edge (VIN, GND, SCL, SDA...)
        self.model_faces += make_box(0, -0.58, 0.10, 1.5, 0.16, 0.06, {
            "top": "#F59E0B", "bottom": "#B45309",
            "front": "#D97706", "back": "#D97706",
            "left": "#D97706", "right": "#D97706",
        })
        # Stemma QT connectors on both short ends (+X and -X)
        for sx in (-0.98, 0.98):
            self.model_faces += make_box(sx, 0, 0.12, 0.22, 0.45, 0.12, {
                "top": "#E5E7EB", "bottom": "#9CA3AF",
                "front": "#D1D5DB", "back": "#D1D5DB",
                "left": "#D1D5DB", "right": "#D1D5DB",
            })

        self._build_ui()
        self._refresh_ports()
        self.protocol("WM_DELETE_WINDOW", self._on_close)
        self._render_loop()

    def _build_ui(self):
        # Top toolbar
        bar = tk.Frame(self, bg="#1F2937", padx=12, pady=8)
        bar.pack(fill=tk.X)

        tk.Label(bar, text="COM Port:", bg="#1F2937", fg="#E5E7EB", font=("Segoe UI", 10, "bold")).pack(side=tk.LEFT)
        self.port_var = tk.StringVar()
        self.port_cb = ttk.Combobox(bar, textvariable=self.port_var, width=10, state="readonly")
        self.port_cb.pack(side=tk.LEFT, padx=(6, 6))

        tk.Button(bar, text="Refresh", command=self._refresh_ports, bg="#374151", fg="white", relief=tk.FLAT, padx=8).pack(side=tk.LEFT, padx=3)
        self.btn_conn = tk.Button(bar, text="Connect", command=self._toggle_connect, bg="#10B981", fg="white", font=("Segoe UI", 10, "bold"), relief=tk.FLAT, padx=14)
        self.btn_conn.pack(side=tk.LEFT, padx=6)

        tk.Button(bar, text="Zero Yaw", command=self._tare_yaw, bg="#2563EB", fg="white", relief=tk.FLAT, padx=10).pack(side=tk.LEFT, padx=(18, 4))
        tk.Button(bar, text="Zero 3D", command=self._tare_full, bg="#4F46E5", fg="white", relief=tk.FLAT, padx=10).pack(side=tk.LEFT, padx=4)
        tk.Button(bar, text="Reset Tare", command=self._tare_reset, bg="#4B5563", fg="white", relief=tk.FLAT, padx=10).pack(side=tk.LEFT, padx=4)

        self.status_lbl = tk.Label(bar, text="Disconnected (close PlatformIO Serial Monitor before connecting)", bg="#1F2937", fg="#FBBF24", font=("Segoe UI", 9))
        self.status_lbl.pack(side=tk.RIGHT)

        # Main split
        body = tk.Frame(self, bg="#111827")
        body.pack(fill=tk.BOTH, expand=True, padx=10, pady=10)

        # Left: 3D Canvas
        self.canvas = tk.Canvas(body, bg="#0B1120", highlightthickness=1, highlightbackground="#374151")
        self.canvas.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.canvas.bind("<ButtonPress-1>", self._on_drag_start)
        self.canvas.bind("<B1-Motion>", self._on_drag_move)

        # Right: Telemetry Readouts
        side = tk.Frame(body, bg="#1F2937", width=300, padx=14, pady=14)
        side.pack(side=tk.RIGHT, fill=tk.Y, padx=(10, 0))
        side.pack_propagate(False)

        def section(title):
            tk.Label(side, text=title, bg="#1F2937", fg="#60A5FA", font=("Segoe UI", 11, "bold")).pack(anchor="w", pady=(10, 4))

        section("Orientation (deg)")
        self.lbl_yaw = self._metric_row(side, "Yaw (Z):", "#3B82F6")
        self.lbl_pitch = self._metric_row(side, "Pitch (Y):", "#10B981")
        self.lbl_roll = self._metric_row(side, "Roll (X):", "#EF4444")

        section("Accelerometer (m/s²)")
        self.lbl_ax = self._metric_row(side, "Accel X:", "#F87171")
        self.lbl_ay = self._metric_row(side, "Accel Y:", "#34D399")
        self.lbl_az = self._metric_row(side, "Accel Z:", "#60A5FA")
        self.lbl_amag = self._metric_row(side, "|Accel|:", "#FBBF24")

        section("Gyroscope (rad/s)")
        self.lbl_gx = self._metric_row(side, "Gyro X:", "#E5E7EB")
        self.lbl_gy = self._metric_row(side, "Gyro Y:", "#E5E7EB")
        self.lbl_gz = self._metric_row(side, "Gyro Z:", "#E5E7EB")

        section("Quaternion (i, j, k, r)")
        self.lbl_quat = tk.Label(side, text="0.00, 0.00, 0.00, 1.00", bg="#111827", fg="#D1D5DB", font=("Consolas", 10), padx=8, pady=6)
        self.lbl_quat.pack(fill=tk.X, pady=2)

        section("Stream")
        self.lbl_rate = self._metric_row(side, "Update Rate:", "#A7F3D0")

        tk.Label(
            side,
            text="Tip: Drag on the 3D view\nto orbit the camera.\n\nAxes:\n  Red = +X   Green = +Y   Blue = +Z",
            bg="#1F2937", fg="#9CA3AF", justify=tk.LEFT, font=("Segoe UI", 9)
        ).pack(side=tk.BOTTOM, anchor="w", pady=(12, 0))

    def _metric_row(self, parent, label, color):
        row = tk.Frame(parent, bg="#1F2937")
        row.pack(fill=tk.X, pady=2)
        tk.Label(row, text=label, bg="#1F2937", fg="#D1D5DB", font=("Segoe UI", 10)).pack(side=tk.LEFT)
        val = tk.Label(row, text="0.00", bg="#1F2937", fg=color, font=("Consolas", 11, "bold"))
        val.pack(side=tk.RIGHT)
        return val

    def _refresh_ports(self):
        ports = list_com_ports()
        self.port_cb["values"] = ports
        if ports:
            if "COM3" in ports:
                self.port_var.set("COM3")
            else:
                self.port_var.set(ports[0])

    def _toggle_connect(self):
        if self.running:
            self._disconnect()
        else:
            self._connect()

    def _connect(self):
        port = self.port_var.get()
        if not port:
            self.status_lbl.config(text="No COM port selected!", fg="#F87171")
            return
        try:
            self.ser = WinSerialPort(port, 115200)
        except Exception as e:
            self.status_lbl.config(text=str(e), fg="#F87171")
            return

        self.running = True
        self.btn_conn.config(text="Disconnect", bg="#EF4444")
        self.status_lbl.config(text=f"Connected to {port} @ 115200", fg="#34D399")
        threading.Thread(target=self._serial_loop, daemon=True).start()

    def _disconnect(self):
        self.running = False
        if self.ser:
            self.ser.close()
            self.ser = None
        self.btn_conn.config(text="Connect", bg="#10B981")
        self.status_lbl.config(text="Disconnected", fg="#FBBF24")

    def _serial_loop(self):
        buf = ""
        while self.running and self.ser:
            try:
                chunk = self.ser.read(256)
                if not chunk:
                    continue
                buf += chunk.decode("ascii", errors="ignore")
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    self._parse_line(line.strip())
            except Exception:
                break

    def _parse_line(self, line: str):
        m = LINE_RE.search(line)
        if not m:
            return
        yaw, pitch, roll = float(m.group(1)), float(m.group(2)), float(m.group(3))
        ax, ay, az = float(m.group(4)), float(m.group(5)), float(m.group(6))
        gx, gy, gz = float(m.group(7)), float(m.group(8)), float(m.group(9))
        if m.group(10) is not None:
            q = q_norm((float(m.group(10)), float(m.group(11)), float(m.group(12)), float(m.group(13))))
        else:
            q = q_from_euler_deg(yaw, pitch, roll)

        now = time.time()
        with self.lock:
            self.raw_q = q
            self.accel = (ax, ay, az)
            self.gyro = (gx, gy, gz)
            self.pkt_times.append(now)
            self.pkt_times = [t for t in self.pkt_times if now - t <= 1.0]

    def _tare_yaw(self):
        with self.lock:
            yaw, _, _ = q_to_euler_deg(self.raw_q)
            self.tare_q = q_from_euler_deg(-yaw, 0.0, 0.0)
            self.tare_mode = "yaw"

    def _tare_full(self):
        with self.lock:
            self.tare_q = q_conj(self.raw_q)
            self.tare_mode = "full"

    def _tare_reset(self):
        with self.lock:
            self.tare_q = (0.0, 0.0, 0.0, 1.0)
            self.tare_mode = "none"

    def _on_drag_start(self, ev):
        self.drag_start = (ev.x, ev.y)

    def _on_drag_move(self, ev):
        if self.drag_start:
            dx = ev.x - self.drag_start[0]
            dy = ev.y - self.drag_start[1]
            self.cam_yaw += dx * 0.008
            self.cam_pitch = max(-1.3, min(1.3, self.cam_pitch + dy * 0.008))
            self.drag_start = (ev.x, ev.y)

    def _project(self, p, cx, cy, scale):
        # Rotate world point (x, y, z) [Z-up] into camera coordinates
        x, y, z = p
        cyw, syw = math.cos(self.cam_yaw), math.sin(self.cam_yaw)
        cpt, spt = math.cos(self.cam_pitch), math.sin(self.cam_pitch)

        # Orbit around Z
        x1 = x * cyw - y * syw
        y1 = x * syw + y * cyw
        z1 = z

        # Tilt camera pitch (right-handed: +X right, +Y into screen, +Z up)
        y2 = y1 * cpt - z1 * spt
        z2 = y1 * spt + z1 * cpt

        cam_dist = 6.5
        depth = cam_dist + y2
        if depth < 0.5:
            depth = 0.5
        f = scale / depth
        return (cx + x1 * f, cy - z2 * f, depth)

    def _render_loop(self):
        with self.lock:
            raw_q = self.raw_q
            tare_q = self.tare_q
            tare_mode = self.tare_mode
            ax, ay, az = self.accel
            gx, gy, gz = self.gyro
            now = time.time()
            hz = len([t for t in self.pkt_times if now - t <= 1.0])

        if tare_mode in ("yaw", "full"):
            q = q_norm(q_mul(tare_q, raw_q))
        else:
            q = raw_q

        yaw, pitch, roll = q_to_euler_deg(q)

        # Update readout labels
        self.lbl_yaw.config(text=f"{yaw:+7.2f}°")
        self.lbl_pitch.config(text=f"{pitch:+7.2f}°")
        self.lbl_roll.config(text=f"{roll:+7.2f}°")
        self.lbl_ax.config(text=f"{ax:+6.2f}")
        self.lbl_ay.config(text=f"{ay:+6.2f}")
        self.lbl_az.config(text=f"{az:+6.2f}")
        self.lbl_amag.config(text=f"{math.sqrt(ax*ax + ay*ay + az*az):6.2f}")
        self.lbl_gx.config(text=f"{gx:+6.2f}")
        self.lbl_gy.config(text=f"{gy:+6.2f}")
        self.lbl_gz.config(text=f"{gz:+6.2f}")
        self.lbl_quat.config(text=f"{q[0]:+.2f}, {q[1]:+.2f}, {q[2]:+.2f}, {q[3]:+.2f}")
        self.lbl_rate.config(text=f"{hz} Hz")

        # Draw 3D scene
        c = self.canvas
        c.delete("all")
        w = max(c.winfo_width(), 400)
        h = max(c.winfo_height(), 400)
        cx, cy = w * 0.5, h * 0.52
        scale = min(w, h) * 1.15

        # Reference desk grid (z = -1.2)
        for g in range(-2, 3):
            p1 = self._project((g, -2, -1.2), cx, cy, scale)
            p2 = self._project((g, 2, -1.2), cx, cy, scale)
            c.create_line(p1[0], p1[1], p2[0], p2[1], fill="#1E293B", width=1)
            p3 = self._project((-2, g, -1.2), cx, cy, scale)
            p4 = self._project((2, g, -1.2), cx, cy, scale)
            c.create_line(p3[0], p3[1], p4[0], p4[1], fill="#1E293B", width=1)

        # Rotate & sort all 3D faces back-to-front (painter's algorithm)
        draw_list = []
        for verts, color in self.model_faces:
            rot_v = [q_rot_vec(q, v) for v in verts]
            proj = [self._project(v, cx, cy, scale) for v in rot_v]
            avg_depth = sum(p[2] for p in proj) / len(proj)
            pts = [coord for p in proj for coord in (p[0], p[1])]
            draw_list.append((avg_depth, pts, color))

        draw_list.sort(key=lambda item: item[0], reverse=True)
        for _, pts, color in draw_list:
            c.create_polygon(pts, fill=color, outline="#0F172A", width=1)

        # Draw body X (Red), Y (Green), Z (Blue) axis arrows
        origin = self._project((0, 0, 0), cx, cy, scale)
        axes = [
            ((1.8, 0, 0), "#EF4444", "+X"),
            ((0, 1.5, 0), "#10B981", "+Y"),
            ((0, 0, 1.4), "#3B82F6", "+Z"),
        ]
        for vec, col, lbl in axes:
            tip_w = q_rot_vec(q, vec)
            tip = self._project(tip_w, cx, cy, scale)
            c.create_line(origin[0], origin[1], tip[0], tip[1], fill=col, width=3, arrow=tk.LAST)
            c.create_text(tip[0] + 10, tip[1] - 6, text=lbl, fill=col, font=("Segoe UI", 10, "bold"))

        self.after(33, self._render_loop)  # ~30 FPS

    def _on_close(self):
        self._disconnect()
        self.destroy()


if __name__ == "__main__":
    app = IMUVisualizer()
    app.mainloop()
