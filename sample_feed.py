"""Serve the Sticky's battery-test readings over the local network."""

from argparse import ArgumentParser
from contextlib import ExitStack, redirect_stderr
import csv
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from ipaddress import ip_address, ip_network
from pathlib import Path
import socketserver
from threading import Lock, Thread
from time import time

# Solar, main load, backup load, battery watts, battery SOC, EV request amps.
READINGS = (
    (6180, 900, 360, 820, 64, 16),
    (5900, 900, 360, 820, 64, 16),
    (5900, 1320, 420, 820, 64, 16),
    (5900, 1320, 420, -480, 63, 16),
    (5900, 1320, 420, -480, 63, 11),
    (5900, 1320, 420, -480, 63, 11),
    (4060, 1620, 620, 180, 62, 8),
    (4680, 1620, 620, 180, 63, 8),
    (6510, 850, 330, 850, 64, 13),
)


class BatteryLog:
    def __init__(self, path):
        self.path = path
        self.lock = Lock()

    def record(self, address, power, wake, battery):
        if power not in ("battery", "usb") or wake not in ("awake", "timer"):
            return
        try:
            battery = int(battery)
        except (TypeError, ValueError):
            battery = -1
        with self.lock, self.path.open("a", encoding="utf-8", newline="") as stream:
            writer = csv.writer(stream)
            if stream.tell() == 0:
                writer.writerow(("timestamp", "device_ipv4", "power", "wake", "battery_percent"))
            writer.writerow((datetime.now().astimezone().isoformat(timespec="seconds"), address, power, wake,
                             battery if 0 <= battery <= 100 else ""))


class SampleHandler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/sample":
            self.send_error(404)
            return

        reading = READINGS[int(time() // 60) % len(READINGS)]
        payload = ("ESPSTICKY1," + ",".join(map(str, reading)) + "\n").encode("ascii")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; charset=ascii")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(payload)
        if self.server.battery_log:
            try:
                self.server.battery_log.record(
                    self.client_address[0], self.headers.get("X-Sticky-Power"), self.headers.get("X-Sticky-Wake"),
                    self.headers.get("X-Sticky-Battery-Percent"),
                )
            except OSError as error:
                self.log_error("Battery log write failed: %s", error)


class DiscoveryHandler(socketserver.BaseRequestHandler):
    def handle(self):
        payload, listener = self.request
        if payload != b"ESPSTICKY1 DISCOVER" or ip_address(self.client_address[0]) not in self.server.lan:
            return
        reply = f"ESPSTICKY1 FEED {self.server.http_port}".encode("ascii")
        listener.sendto(reply, self.client_address)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--bind", required=True, help="IPv4 address of the local LAN interface")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--prefix", type=int, default=24, help="LAN prefix length for discovery replies")
    parser.add_argument("--battery-log", type=Path, help="Append Sticky battery readings to this CSV")
    parser.add_argument("--access-log", type=Path, help="Append regular HTTP access messages to this file")
    args = parser.parse_args()
    with ExitStack() as stack:
        if args.access_log:
            stream = stack.enter_context(args.access_log.open("a", encoding="utf-8", buffering=1))
            stack.enter_context(redirect_stderr(stream))
        server = stack.enter_context(ThreadingHTTPServer((args.bind, args.port), SampleHandler))
        server.battery_log = BatteryLog(args.battery_log) if args.battery_log else None
        discovery = stack.enter_context(socketserver.UDPServer(("", 8766), DiscoveryHandler))
        discovery.lan = ip_network(f"{args.bind}/{args.prefix}", strict=False)
        discovery.http_port = args.port
        Thread(target=discovery.serve_forever, daemon=True).start()
        print(f"Sticky sample feed at http://{args.bind}:{args.port}/sample", flush=True)
        try:
            server.serve_forever()
        finally:
            discovery.shutdown()
