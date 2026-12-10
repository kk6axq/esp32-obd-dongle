#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Lukas Severinghaus
"""Serve web/index.html with a simulated vehicle behind the firmware's API.

For working on the page without the dongle or a car:

    python3 tools/mock_server.py            # http://localhost:8080/
    python3 tools/mock_server.py --clean    # a vehicle without any codes
    python3 tools/mock_server.py --no-car   # connect attempts fail
    python3 tools/mock_server.py --busy ble # bus claimed by a Bluetooth client

The responses have the same shape as the ones http_server.c produces. Keep
the two in step when the API changes. Standard library only.
"""

import argparse
import json
import math
import random
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

PAGE = Path(__file__).resolve().parent.parent / "web" / "index.html"

# (pid, name, unit, decimals, generator(t) -> value)
PIDS = [
    ("04", "Calculated engine load", "%", 0, lambda t: 28 + 10 * math.sin(t / 3)),
    ("05", "Coolant temperature", "°C", 0, lambda t: min(88, 40 + t / 4)),
    ("06", "Short term fuel trim, bank 1", "%", 1, lambda t: 2 * math.sin(t)),
    ("07", "Long term fuel trim, bank 1", "%", 1, lambda t: 3.1),
    ("0B", "Intake manifold pressure", "kPa", 0, lambda t: 35 + 8 * math.sin(t / 2)),
    ("0C", "Engine speed", "rpm", 0, lambda t: 820 + 60 * math.sin(t) + random.uniform(-8, 8)),
    ("0D", "Vehicle speed", "km/h", 0, lambda t: 0),
    ("0E", "Ignition timing advance", "°", 1, lambda t: 9 + 2 * math.sin(t * 1.3)),
    ("0F", "Intake air temperature", "°C", 0, lambda t: 24),
    ("10", "Mass air flow", "g/s", 2, lambda t: 3.2 + 0.4 * math.sin(t)),
    ("11", "Throttle position", "%", 0, lambda t: 14),
    ("1F", "Time since engine start", "s", 0, lambda t: t),
    ("21", "Distance with MIL on", "km", 0, lambda t: 132),
    ("2F", "Fuel level", "%", 0, lambda t: 61),
    ("31", "Distance since codes cleared", "km", 0, lambda t: 2410),
    ("33", "Barometric pressure", "kPa", 0, lambda t: 101),
    ("42", "Control module voltage", "V", 2, lambda t: 14.1 + 0.1 * math.sin(t * 2)),
    ("46", "Ambient air temperature", "°C", 0, lambda t: 19),
]

VEHICLE = {
    "protocol": "ISO 15765-4 (CAN 11/500)",
    "protocol_id": 6,
    "vin": "1G1JC5444R7252367",
    "ecus": [
        {"id": "7E8", "name": "ECM-EngineControl", "calibration": "JMB*36761500"},
        {"id": "7E9"},
    ],
    "pids": [{"pid": p, "name": n, "unit": u, "decimals": d} for p, n, u, d, _ in PIDS],
}

SPARK_MONITORS = [
    ("Misfire", True), ("Fuel system", True), ("Comprehensive components", True),
    ("Catalyst", True), ("Evaporative system", False), ("Oxygen sensor", False),
    ("Oxygen sensor heater", True), ("EGR / VVT system", True),
]


class State:
    def __init__(self, args):
        self.args = args
        self.connected = False
        self.bus = "obd"
        self.started = time.time()
        self.cleared = args.clean

    def status(self):
        return {
            "firmware": "mock",
            "ssid": "OBD-Scanner-MOCK",
            "bus": {"selected": self.bus, "in_use_by": self.args.busy},
            "clients": {"ble": self.args.busy == "ble", "tcp": self.args.busy == "tcp", "wifi": 1},
            "elm327": {"ble_name": "OBDII", "tcp_port": 35000},
            "vehicle": VEHICLE if self.connected else None,
        }

    def scan(self):
        if self.cleared:
            # Right after clearing: no codes, all non-continuous monitors reset.
            monitors = [{"name": n, "complete": i < 3} for i, (n, _) in enumerate(SPARK_MONITORS)]
            return {
                "mil": False, "dtc_count": 0,
                "ecus": [
                    {"ecu": "7E8", "mil": False, "dtc_count": 0, "ignition": "spark", "monitors": monitors},
                    {"ecu": "7E9", "mil": False, "dtc_count": 0, "ignition": "spark",
                     "monitors": [{"name": "Comprehensive components", "complete": True}]},
                ],
                "stored": [], "pending": [], "permanent": [{"code": "P0420", "ecu": "7E8"}],
                "freeze_frame": None,
            }
        return {
            "mil": True, "dtc_count": 6,
            "ecus": [
                {"ecu": "7E8", "mil": True, "dtc_count": 5, "ignition": "spark",
                 "monitors": [{"name": n, "complete": c} for n, c in SPARK_MONITORS]},
                {"ecu": "7E9", "mil": False, "dtc_count": 1, "ignition": "spark",
                 "monitors": [{"name": "Comprehensive components", "complete": True}]},
            ],
            "stored": [
                {"code": "P0133", "ecu": "7E8"}, {"code": "P0301", "ecu": "7E8"},
                {"code": "P0420", "ecu": "7E8"}, {"code": "P1456", "ecu": "7E8"},
                {"code": "U0100", "ecu": "7E8"}, {"code": "P0700", "ecu": "7E9"},
            ],
            "pending": [{"code": "P0302", "ecu": "7E8"}],
            "permanent": [{"code": "P0420", "ecu": "7E8"}],
            "freeze_frame": {
                "dtc": "P0301", "ecu": "7E8",
                "values": [
                    {"pid": "04", "name": "Calculated engine load", "unit": "%", "decimals": 0, "value": 50.196},
                    {"pid": "05", "name": "Coolant temperature", "unit": "°C", "decimals": 0, "value": 70},
                    {"pid": "06", "name": "Short term fuel trim, bank 1", "unit": "%", "decimals": 1, "value": 4.688},
                    {"pid": "0C", "name": "Engine speed", "unit": "rpm", "decimals": 0, "value": 750},
                    {"pid": "0D", "name": "Vehicle speed", "unit": "km/h", "decimals": 0, "value": 0},
                ],
            },
        }


class Handler(BaseHTTPRequestHandler):
    state = None  # set in main()

    def log_message(self, fmt, *args):
        print("%s %s" % (self.command, self.path))

    def send(self, code, body, content_type="application/json"):
        data = body if isinstance(body, bytes) else (
            body.encode() if isinstance(body, str) else json.dumps(body).encode())
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def error(self, code, error, message):
        body = {"error": error, "message": message}
        if error == "busy":
            body["owner"] = self.state.args.busy
        self.send(code, body)

    def bus_unavailable(self):
        """Common checks for requests that use the vehicle bus."""
        st = self.state
        if st.args.busy:
            self.error(409, "busy", "The CAN bus is in use by another client.")
            return True
        return False

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/":
            self.send(200, PAGE.read_bytes(), "text/html; charset=utf-8")
        elif path == "/api/status":
            self.send(200, self.state.status())
        else:
            # The firmware redirects everything else to the page (captive portal).
            self.send_response(302)
            self.send_header("Location", "/")
            self.send_header("Content-Length", "0")
            self.end_headers()

    def do_POST(self):
        st = self.state
        url = urlparse(self.path)
        query = parse_qs(url.query)
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length).decode(errors="replace") if length else ""
        time.sleep(st.args.delay)

        if url.path == "/api/connect":
            if self.bus_unavailable():
                return
            st.connected = not st.args.no_car and st.bus == "obd"
            if not st.connected:
                return self.error(503, "no_response", "No OBD-II answer on this bus. Is the ignition on?")
            time.sleep(0.5)
            return self.send(200, st.status())

        if url.path == "/api/settings":
            bus = query.get("bus", [""])[0]
            if bus not in ("obd", "alt"):
                return self.error(400, "bad_request", "Expected ?bus=obd or ?bus=alt.")
            if self.bus_unavailable():
                return
            st.bus = bus
            st.connected = False
            return self.send(200, st.status())

        if url.path == "/api/console":
            if not body or len(body) > 300:
                return self.error(400, "bad_request", "Expected one command line of at most 300 characters.")
            return self.send(200, self.console(body.strip().upper().replace(" ", "")), "text/plain")

        if url.path not in ("/api/scan", "/api/live", "/api/clear"):
            return self.error(404, "not_found", "No such endpoint.")
        if self.bus_unavailable():
            return
        if not st.connected:
            return self.error(503, "not_connected", "Not connected to a vehicle. Connect first.")

        if url.path == "/api/scan":
            time.sleep(1.0)
            return self.send(200, st.scan())

        if url.path == "/api/live":
            wanted = [p for p in query.get("pids", [""])[0].upper().split(",") if p]
            table = {p: (d, gen) for p, _, _, d, gen in PIDS}
            if not wanted or len(wanted) > 8 or any(p not in table for p in wanted):
                return self.error(400, "bad_request", "Unknown PID, or more than 8 PIDs.")
            t = time.time() - st.started
            time.sleep(0.02 * len(wanted))
            return self.send(200, {"values": [
                {"pid": p, "value": round(table[p][1](t), 3), "ecu": "7E8"} for p in wanted]})

        if url.path == "/api/clear":
            if query.get("confirm", [""])[0] != "yes":
                return self.error(400, "bad_request", "Clearing codes requires ?confirm=yes.")
            if st.args.refuse_clear:
                return self.send(200, {"ok": False, "results": [
                    {"ecu": "7E8", "ok": True},
                    {"ecu": "7E9", "ok": False, "nrc": "22", "reason": "conditions not correct"}]})
            st.cleared = True
            return self.send(200, {"ok": True, "results": [
                {"ecu": "7E8", "ok": True}, {"ecu": "7E9", "ok": True}]})

    def console(self, line):
        """A few canned ELM327 replies; the real interpreter runs on the dongle."""
        replies = {
            "ATI": "ELM327 v1.5", "ATZ": "\r\rELM327 v1.5", "ATRV": "12.0V",
            "ATDP": "AUTO, ISO 15765-4 (CAN 11/500)", "ATDPN": "A6",
            "0100": "41 00 BE 3F A8 13 \r41 00 80 00 00 00 ",
            "010C": "41 0C 0C D0 ", "03": "43 01 01 33 ",
            "0902": "014\r0: 49 02 01 31 47 31 \r1: 4A 43 35 34 34 34 52 \r2: 37 32 35 32 33 36 37 ",
        }
        if line in replies:
            reply = replies[line]
        elif line.startswith("AT"):
            reply = "OK"
        elif all(c in "0123456789ABCDEF" for c in line):
            reply = "NO DATA"
        else:
            reply = "?"
        return reply + "\r\r>"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--clean", action="store_true", help="vehicle without trouble codes")
    ap.add_argument("--no-car", action="store_true", help="no vehicle answers")
    ap.add_argument("--busy", choices=["ble", "tcp"], help="bus is held by an ELM327 client")
    ap.add_argument("--refuse-clear", action="store_true", help="one ECU refuses service 04")
    ap.add_argument("--delay", type=float, default=0.1, help="seconds added to every POST")
    args = ap.parse_args()

    Handler.state = State(args)
    server = ThreadingHTTPServer((args.bind, args.port), Handler)
    print("Serving %s at http://%s:%d/" % (PAGE, args.bind, args.port))
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
