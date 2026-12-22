#!/usr/bin/env python3
"""
stm32_link_test.py - stand-in for the teammate's ROS stack.

Drives /cmd_vel like a planner would, then measures the STM32 link for the report:
  T4  command round-trip latency   (/cmd_vel -> STM32 -> /stm32/cmd_echo)
  T5  message loss                 (commands with no echo, heartbeat counter gaps)
  T6  watchdog stop time           (last /cmd_vel sent -> /stm32/watchdog == true)

Usage (on the Jetson, agent already running):
  python3 stm32_link_test.py            # 60 s at 20 Hz
  python3 stm32_link_test.py 120 50     # 120 s at 50 Hz

Writes link_test_<date>_<time>.csv (one row per command) next to this script.
The robot is told 0.0 m/s throughout, so it is safe even with motors connected.
"""
import csv
import os
import statistics
import sys
import time
from datetime import datetime

import rclpy
from rclpy.node import Node
from geometry_msgs.msg import Twist
from std_msgs.msg import Bool, UInt32


def pct(sorted_vals, p):
    """Nearest-rank percentile of an already sorted list."""
    if not sorted_vals:
        return float('nan')
    k = max(0, min(len(sorted_vals) - 1, int(round(p / 100.0 * len(sorted_vals))) - 1))
    return sorted_vals[k]


class LinkTest(Node):
    def __init__(self, duration_s, rate_hz):
        super().__init__('stm32_link_test')
        self.duration_s = duration_s
        self.rate_hz = rate_hz

        self.pub = self.create_publisher(Twist, 'cmd_vel', 10)
        self.create_subscription(Twist, 'stm32/cmd_echo', self.on_echo, 10)
        self.create_subscription(Bool, 'stm32/watchdog', self.on_watchdog, 10)
        self.create_subscription(UInt32, 'stm32/heartbeat', self.on_heartbeat, 10)

        self.phase = 'waiting'          # waiting -> running -> stopping -> done
        self.seq = 0
        self.sent = {}                  # seq -> send time (s)
        self.rtt_ms = {}                # seq -> round trip (ms)
        self.t_run_start = None
        self.t_last_send = None
        self.t_stop_wait_start = None
        self.watchdog_delay_ms = None

        self.hb_last = None
        self.hb_received = 0
        self.hb_missing = 0

        self.timer = self.create_timer(1.0 / rate_hz, self.tick)
        self.get_logger().info('Waiting for the STM32 to subscribe to /cmd_vel ...')

    @staticmethod
    def now():
        return time.monotonic()

    # ------------------------------------------------------------- sending
    def tick(self):
        t = self.now()

        if self.phase == 'waiting':
            if self.pub.get_subscription_count() > 0:
                self.get_logger().info(
                    f'STM32 found. Sending /cmd_vel at {self.rate_hz:.0f} Hz for {self.duration_s:.0f} s')
                self.phase = 'running'
                self.t_run_start = t
            return

        if self.phase == 'running':
            if t - self.t_run_start >= self.duration_s:
                self.get_logger().info('Stopped sending. Timing the 300 ms watchdog ...')
                self.phase = 'stopping'
                self.t_stop_wait_start = t
                return
            msg = Twist()
            msg.linear.x = 0.0                 # robot stays still
            msg.angular.z = 0.0
            msg.linear.y = float(self.seq)     # sequence number, ignored by the drive
            self.sent[self.seq] = t
            self.t_last_send = t
            self.pub.publish(msg)
            self.seq += 1
            return

        if self.phase == 'stopping' and t - self.t_stop_wait_start > 3.0:
            self.get_logger().warn('No watchdog message within 3 s.')
            self.phase = 'done'

    # ----------------------------------------------------------- receiving
    def on_echo(self, msg):
        t = self.now()
        seq = int(round(msg.linear.y))
        if seq in self.sent and seq not in self.rtt_ms:
            self.rtt_ms[seq] = (t - self.sent[seq]) * 1000.0

    def on_watchdog(self, msg):
        if msg.data and self.phase == 'stopping' and self.watchdog_delay_ms is None:
            self.watchdog_delay_ms = (self.now() - self.t_last_send) * 1000.0
            self.phase = 'done'

    def on_heartbeat(self, msg):
        if self.phase not in ('running', 'stopping'):
            self.hb_last = msg.data
            return
        if self.hb_last is not None and msg.data > self.hb_last + 1:
            self.hb_missing += msg.data - self.hb_last - 1
        self.hb_last = msg.data
        self.hb_received += 1

    # -------------------------------------------------------------- report
    def report(self):
        n_sent = len(self.sent)
        rtts = sorted(self.rtt_ms.values())
        n_echo = len(rtts)
        lost = n_sent - n_echo

        print('\n================ STM32 LINK TEST ================')
        print(f'Commands sent        : {n_sent}  ({self.rate_hz:.0f} Hz, {self.duration_s:.0f} s)')
        if n_sent:
            print(f'Echoes received      : {n_echo}')
            print(f'T5 command loss      : {lost} ({100.0 * lost / n_sent:.3f} %)')
        if rtts:
            print(f'T4 round trip (ms)   : median {statistics.median(rtts):.2f} | '
                  f'p95 {pct(rtts, 95):.2f} | p99 {pct(rtts, 99):.2f} | '
                  f'min {rtts[0]:.2f} | max {rtts[-1]:.2f}')
        print(f'Heartbeats received  : {self.hb_received}, missing {self.hb_missing}')
        if self.watchdog_delay_ms is not None:
            print(f'T6 watchdog stop (ms): {self.watchdog_delay_ms:.1f}  '
                  f'(includes about half a round trip; target 300 +/- 20)')
        else:
            print('T6 watchdog stop     : not observed')

        if n_sent:
            stamp = datetime.now().strftime('%Y%m%d_%H%M%S')
            path = os.path.join(os.path.dirname(os.path.abspath(__file__)), f'link_test_{stamp}.csv')
            with open(path, 'w', newline='') as f:
                w = csv.writer(f)
                w.writerow(['seq', 't_send_s', 'rtt_ms'])
                for seq in sorted(self.sent):
                    w.writerow([seq, f'{self.sent[seq] - self.t_run_start:.4f}',
                                f'{self.rtt_ms[seq]:.3f}' if seq in self.rtt_ms else ''])
            print(f'Raw data             : {path}')
        print('=================================================\n')


def main():
    duration = float(sys.argv[1]) if len(sys.argv) > 1 else 60.0
    rate = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
    rclpy.init()
    node = LinkTest(duration, rate)
    try:
        while rclpy.ok() and node.phase != 'done':
            rclpy.spin_once(node, timeout_sec=0.01)
        t_end = time.monotonic() + 0.5           # catch late echoes
        while rclpy.ok() and time.monotonic() < t_end:
            rclpy.spin_once(node, timeout_sec=0.01)
    except KeyboardInterrupt:
        pass
    finally:
        node.report()
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    main()
