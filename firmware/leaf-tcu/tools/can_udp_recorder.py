#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Lukas Severinghaus
"""Record / bridge the CAN frame stream from the ESPHome ``esp32_twai`` component.

The ESP32 batches every CAN frame it sees into UDP packets (see the wire format
in ``components/esp32_twai/esp32_twai.h``). This tool:

* sends a hello/keepalive so the ESP knows where to stream (no static IP needed),
* writes a candump-compatible log  ``(1700000000.123456) can0 1DB#0011223344556677``
  that loads directly into SavvyCAN, can-utils (``canplayer``) and python-can,
* optionally mirrors frames onto a Linux SocketCAN ``vcan`` interface so
  ``candump``, ``cansniffer`` or SavvyCAN can watch the bus live,
* optionally forwards frames written to that ``vcan`` by other tools back to the
  ESP for transmission (only honoured when the ESP is not in listen-only mode),
* can inject a single frame from the command line.

Only the Python standard library is used.

Examples::

    # record to a file and print a live summary
    ./can_udp_recorder.py --esp leaf-tcu.local --out drive1.log

    # also mirror to vcan0 (sudo ip link add dev vcan0 type vcan; sudo ip link set up vcan0)
    ./can_udp_recorder.py --esp 192.168.1.50 --out drive1.log --vcan vcan0

    # inject one frame (ESP must be in NORMAL mode)
    ./can_udp_recorder.py --esp 192.168.1.50 --send 56E#0000
"""

import argparse
import os
import select
import signal
import socket
import struct
import sys
import time
from collections import defaultdict

HEADER = struct.Struct("<4sBBH")  # magic, version, count, seq
FRAME = struct.Struct("<QIBB2s8s")  # ts_us, id_flags, dlc, dir, rsvd, data
PROTO_VERSION = 1
MAX_FRAMES_PER_PACKET = 58

FLAG_EXT = 1 << 31
FLAG_RTR = 1 << 30
ID_MASK = 0x1FFFFFFF

# Linux SocketCAN
CAN_EFF_FLAG = 0x80000000
CAN_RTR_FLAG = 0x40000000
CAN_FRAME = struct.Struct("=IB3x8s")


def parse_send_spec(spec):
    """Parse ``ID#DATA`` (candump/cansend syntax). Returns (id, data bytes, extended)."""
    if "#" not in spec:
        raise ValueError("expected ID#HEXDATA, e.g. 56E#0000")
    sid, sdata = spec.split("#", 1)
    can_id = int(sid, 16)
    extended = len(sid) > 3 or can_id > 0x7FF
    sdata = sdata.replace(" ", "").replace(".", "")
    if len(sdata) % 2 != 0:
        raise ValueError("data must be an even number of hex digits")
    data = bytes.fromhex(sdata)
    if len(data) > 8:
        raise ValueError("data longer than 8 bytes")
    return can_id, data, extended


def build_packet(magic, frames):
    body = b"".join(
        FRAME.pack(0, (cid & ID_MASK) | (FLAG_EXT if ext else 0) | (FLAG_RTR if rtr else 0),
                   len(data), 1, b"\0\0", data.ljust(8, b"\0"))
        for cid, data, ext, rtr in frames
    )
    return HEADER.pack(magic, PROTO_VERSION, len(frames), 0) + body


def fmt_id(cid, ext):
    return f"{cid:08X}" if ext else f"{cid:03X}"


class Recorder:
    def __init__(self, args):
        self.args = args
        self.esp_addr = (socket.gethostbyname(args.esp), args.esp_port)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", args.listen_port))
        self.sock.setblocking(False)
        self.out = open(args.out, "a", buffering=1) if args.out else None
        self.vcan = None
        if args.vcan:
            self.vcan = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
            self.vcan.bind((args.vcan,))
            self.vcan.setblocking(False)
        self.ts_offset = None  # wall clock - esp monotonic, seconds
        self.last_seq = None
        self.total = 0
        self.lost_packets = 0
        self.tx_seen = 0
        self.id_counts = defaultdict(int)
        self.window_counts = defaultdict(int)
        self.window_start = time.time()
        self.running = True

    # ---- outbound ----
    def hello(self):
        self.sock.sendto(build_packet(b"CANH", []), self.esp_addr)

    def send_frames(self, frames):
        for i in range(0, len(frames), MAX_FRAMES_PER_PACKET):
            self.sock.sendto(build_packet(b"CANT", frames[i:i + MAX_FRAMES_PER_PACKET]), self.esp_addr)

    # ---- inbound ----
    def handle_packet(self, pkt):
        if len(pkt) < HEADER.size:
            return
        magic, version, count, seq = HEADER.unpack_from(pkt, 0)
        if magic != b"CANB" or version != PROTO_VERSION:
            return
        if self.last_seq is not None:
            gap = (seq - self.last_seq - 1) & 0xFFFF
            if gap:
                self.lost_packets += gap
        self.last_seq = seq
        now = time.time()
        off = HEADER.size
        for _ in range(count):
            if off + FRAME.size > len(pkt):
                break
            ts_us, id_flags, dlc, direction, _rsvd, data = FRAME.unpack_from(pkt, off)
            off += FRAME.size
            self.handle_frame(ts_us, id_flags, dlc, direction, data[:min(dlc, 8)], now)

    def handle_frame(self, ts_us, id_flags, dlc, direction, data, now):
        ext = bool(id_flags & FLAG_EXT)
        rtr = bool(id_flags & FLAG_RTR)
        cid = id_flags & ID_MASK
        esp_ts = ts_us / 1e6
        if self.ts_offset is None:
            self.ts_offset = now - esp_ts
        ts = esp_ts + self.ts_offset
        self.total += 1
        self.id_counts[cid] += 1
        self.window_counts[cid] += 1
        if direction:
            self.tx_seen += 1

        if self.out is not None:
            payload = "R" if rtr else data.hex().upper()
            iface = "can0" if direction == 0 else "can0tx"
            self.out.write(f"({ts:.6f}) {iface} {fmt_id(cid, ext)}#{payload}\n")
        if self.args.print:
            arrow = "TX" if direction else "RX"
            print(f"{ts:.6f} {arrow} {fmt_id(cid, ext)} [{dlc}] {data.hex(' ').upper()}")
        if self.vcan is not None and direction == 0:
            raw_id = cid | (CAN_EFF_FLAG if ext else 0) | (CAN_RTR_FLAG if rtr else 0)
            try:
                self.vcan.send(CAN_FRAME.pack(raw_id, dlc, data.ljust(8, b"\0")))
            except OSError:
                pass

    def handle_vcan_frame(self, raw):
        raw_id, dlc, data = CAN_FRAME.unpack(raw[:CAN_FRAME.size])
        ext = bool(raw_id & CAN_EFF_FLAG)
        rtr = bool(raw_id & CAN_RTR_FLAG)
        cid = raw_id & ID_MASK
        self.send_frames([(cid, data[:dlc], ext, rtr)])

    def print_summary(self):
        elapsed = time.time() - self.window_start
        if elapsed <= 0:
            return
        rate = sum(self.window_counts.values()) / elapsed
        top = sorted(self.window_counts.items(), key=lambda kv: -kv[1])[:6]
        top_s = " ".join(f"{fmt_id(i, i > 0x7FF)}:{c / elapsed:.0f}" for i, c in top)
        sys.stderr.write(
            f"\r{self.total:9d} frames  {rate:7.0f}/s  {len(self.id_counts):3d} ids  "
            f"lost pkts {self.lost_packets}  top: {top_s}      "
        )
        sys.stderr.flush()
        self.window_counts.clear()
        self.window_start = time.time()

    def run(self):
        last_hello = 0
        last_summary = time.time()
        readers = [self.sock] + ([self.vcan] if self.vcan else [])
        while self.running:
            now = time.time()
            if now - last_hello >= 2.0:
                self.hello()
                last_hello = now
            ready, _, _ = select.select(readers, [], [], 0.2)
            for r in ready:
                if r is self.sock:
                    try:
                        while True:
                            pkt, _addr = self.sock.recvfrom(2048)
                            self.handle_packet(pkt)
                    except BlockingIOError:
                        pass
                elif r is self.vcan:
                    try:
                        while True:
                            self.handle_vcan_frame(self.vcan.recv(16))
                    except BlockingIOError:
                        pass
            if not self.args.print and now - last_summary >= 1.0:
                self.print_summary()
                last_summary = now
        if self.out:
            self.out.close()
        sys.stderr.write(f"\nDone. {self.total} frames, {len(self.id_counts)} unique ids, "
                         f"{self.lost_packets} lost packets, {self.tx_seen} TX echoes.\n")
        if self.id_counts and not self.args.print:
            sys.stderr.write("ID totals:\n")
            for cid in sorted(self.id_counts):
                sys.stderr.write(f"  {fmt_id(cid, cid > 0x7FF)}  {self.id_counts[cid]}\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--esp", required=True, help="ESP hostname or IP (e.g. leaf-tcu.local)")
    ap.add_argument("--esp-port", type=int, default=20000, help="UDP port the ESP listens on (default 20000)")
    ap.add_argument("--listen-port", type=int, default=20001,
                    help="local UDP port to receive the stream on (default 20001)")
    ap.add_argument("--out", help="append frames to this candump-format log file")
    ap.add_argument("--vcan", help="mirror RX frames onto this SocketCAN interface and forward its TX to the ESP")
    ap.add_argument("--print", action="store_true", help="print every frame instead of the 1 s summary")
    ap.add_argument("--send", metavar="ID#DATA", help="inject one frame (cansend syntax) and exit")
    args = ap.parse_args()

    if args.vcan and not hasattr(socket, "AF_CAN"):
        ap.error("SocketCAN is not available on this platform")

    rec = Recorder(args)
    if args.send:
        cid, data, ext = parse_send_spec(args.send)
        rec.hello()
        time.sleep(0.05)
        rec.send_frames([(cid, data, ext, False)])
        print(f"sent {fmt_id(cid, ext)}#{data.hex().upper()} to {args.esp}")
        return

    def stop(_sig, _frm):
        rec.running = False

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    sys.stderr.write(f"Streaming from {args.esp}:{args.esp_port} -> local port {args.listen_port}"
                     + (f", logging to {args.out}" if args.out else "")
                     + (f", mirroring to {args.vcan}" if args.vcan else "") + "\n")
    rec.run()


if __name__ == "__main__":
    main()
