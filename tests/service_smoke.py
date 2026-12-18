#!/usr/bin/env python3
"""Isolated native service checks using generated H264; no physical camera."""
import argparse
import contextlib
import json
import os
import pathlib
import random
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request

WEBSOCKET_UPGRADE = (
    b"GET /api/ws?src=chamber HTTP/1.1\r\n"
    b"Host: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    b"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
    b"Sec-WebSocket-Version: 13\r\n\r\n"
)


def port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def udp_ports():
    for _ in range(100):
        first = random.randrange(30000, 60000)
        with contextlib.ExitStack() as stack:
            try:
                for current in range(first, first + 6):
                    sock = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                    sock.bind(("127.0.0.1", current))
                return first
            except OSError:
                pass
    raise RuntimeError("No free test UDP ports")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=pathlib.Path, required=True)
    parser.add_argument("--browser", action="store_true")
    args = parser.parse_args()
    binary = args.binary.resolve()
    with tempfile.TemporaryDirectory(prefix="k2-native-smoke-") as folder:
        root = pathlib.Path(folder)
        fixture = root / "source.h264"
        subprocess.run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
            "testsrc2=size=1280x720:rate=15", "-t", "3", "-c:v", "libx264",
            "-preset", "ultrafast", "-tune", "zerolatency", "-profile:v", "baseline",
            "-pix_fmt", "yuv420p", "-x264-params",
            "aud=1:repeat-headers=1:slices=4:keyint=15", "-f", "h264", str(fixture)
        ], check=True, timeout=30)
        http, rtsp = port(), port()
        config = root / "camera.json"
        config.write_text(json.dumps({
            "listen": f"0.0.0.0:{http}", "rtsp_listen": f"127.0.0.1:{rtsp}",
            "ice_port": udp_ports(),
            "width": 1280, "height": 720, "fps": 15
        }))
        base = f"http://127.0.0.1:{http}/"

        def request(path, data=None, method=None):
            return urllib.request.urlopen(urllib.request.Request(base + path, data=data, method=method), timeout=20)

        def status():
            with request("api/status") as response:
                return json.load(response)

        def wait(predicate, label):
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError("Native service exited: " + log.read_text())
                try:
                    if predicate():
                        return
                except (OSError, urllib.error.URLError):
                    pass
                time.sleep(.1)
            raise RuntimeError("Timed out: " + label + "\n" + log.read_text())

        log = root / "service.log"
        with log.open("w") as output:
            proc = subprocess.Popen([str(binary), "-c", str(config), "--fixture", str(fixture)],
                                    env=dict(os.environ, K2_CAMERA_KEYFRAME_SOCKET=str(root / "idr.sock")),
                                    stdout=subprocess.DEVNULL, stderr=output)
            try:
                wait(lambda: status()["implementation"] == "native", "startup")
                # The same wildcard listener remains reachable on another local address.
                direct = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                with direct.open(f"http://127.0.0.2:{http}/api/status", timeout=3) as response:
                    assert json.load(response)["implementation"] == "native"
                assert not status()["capture_active"]
                with socket.socket(socket.AF_UNIX) as recorder:
                    recorder.settimeout(7)
                    recorder.connect(str(root / "idr.sock"))
                    with recorder.makefile("rb") as stream:
                        size = int.from_bytes(stream.read(4), "big")
                        frame = stream.read(size)
                        assert 0 < size == len(frame) and not stream.read(1)
                    result = subprocess.check_output(["ffprobe", "-v", "error", "-f", "h264",
                        "-show_entries", "frame=key_frame", "-of", "json", "-"], input=frame)
                    assert [f["key_frame"] for f in json.loads(result)["frames"]] == [1]
                wait(lambda: not status()["capture_active"], "keyframe capture release")
                assert status()["max_viewers"] == 3
                with request("api/capabilities") as response:
                    capabilities = json.load(response)
                    assert capabilities["version"] == 1 and capabilities["answerer"]
                    assert not capabilities["offerer"] and capabilities["local_turn"] and capabilities["ice_config_version"] == 1
                with contextlib.ExitStack() as slots:
                    for _ in range(3):
                        viewer = slots.enter_context(
                            socket.create_connection(("127.0.0.1", http), timeout=5)
                        )
                        viewer.sendall(WEBSOCKET_UPGRADE)
                        assert b" 101 " in viewer.recv(4096)
                    wait(lambda: status()["viewers"] == 3, "three reserved viewers")
                    with socket.create_connection(("127.0.0.1", http), timeout=5) as rejected:
                        rejected.sendall(WEBSOCKET_UPGRADE)
                        reply = rejected.recv(4096)
                        while b"3 of 3 slots in use" not in reply:
                            more = rejected.recv(4096)
                            assert more, reply
                            reply += more
                        assert b" 101 " in reply and b'"type":"error"' in reply
                    assert status()["viewers"] == 3
                wait(lambda: status()["viewers"] == 0, "viewer slot release")
                # An idle signaling connection must expire without retaining a worker.
                with socket.create_connection(("127.0.0.1", http), timeout=25) as idle:
                    idle.sendall(WEBSOCKET_UPGRADE)
                    assert b" 101 " in idle.recv(4096)
                    while idle.recv(4096):
                        pass
                assert not status()["viewers"] and not status()["capture_active"]
                before = status()["frames"]
                with request("api/frame.jpeg?src=chamber") as response:
                    image = response.read()
                    assert response.headers["Content-Type"] == "image/jpeg"
                    assert image[:2] == b"\xff\xd8"
                assert status()["frames"] > before
                with request("api/ai/frame.jpeg?src=chamber") as response:
                    image = response.read()
                    assert response.headers["Content-Type"] == "image/jpeg"
                    dimensions = subprocess.run([
                        "ffprobe", "-v", "error", "-f", "mjpeg", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", "pipe:0"
                    ], input=image, capture_output=True, timeout=10, check=True).stdout.strip()
                    assert dimensions == b"640,360"
                if os.getenv("K2_CAMERA_SNAPSHOT_HW_HELPER"):
                    with request("api/ai/frame.nv12?src=chamber") as response:
                        frame = response.read()
                        assert response.headers["Content-Type"] == "application/octet-stream"
                        assert len(frame) == 640 * 360 * 3 // 2
                wait(lambda: not status()["capture_active"], "snapshot capture release")
                try:
                    request("api/webrtc?src=chamber", b"invalid SDP", "POST")
                    raise AssertionError("Invalid SDP accepted")
                except urllib.error.HTTPError as error:
                    assert error.code == 400
                # Ambiguous request framing must fail before an application callback.
                with socket.create_connection(("127.0.0.1", http), timeout=3) as sock:
                    sock.sendall(b"POST /api/webrtc HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n")
                    assert b" 400 " in sock.recv(1024)
                subprocess.run([
                    "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
                    "-rtsp_transport", "tcp", "-i", f"rtsp://127.0.0.1:{rtsp}/chamber",
                    "-frames:v", "8", "-an", "-f", "null", "-"
                ], check=True, timeout=20)
                wait(lambda: not status()["viewers"] and not status()["capture_active"], "RTSP capture release")
                if args.browser:
                    browser = pathlib.Path(__file__).with_name("browser-smoke.mjs")
                    for mode in ([], ["--http"], ["--bridge"], ["--bridge", "--ice"]):
                        subprocess.run(["node", str(browser), "--url", base,
                                        "--expect-changing-frames", *mode], check=True, timeout=60)
                        wait(lambda: not status()["viewers"] and not status()["capture_active"], "browser capture release")
                    # Prove camera-side TURN media, not just successful allocation.
                    relay = subprocess.Popen([str(binary.with_name("turn-fixture"))],
                                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
                    try:
                        relay_port = int(relay.stdout.readline())
                        ice_config = root / "ice.json"
                        ice_config.write_text(json.dumps({
                            "iceTransportPolicy": "relay",
                            "iceServers": [{"urls": [f"stun:127.0.0.1:{relay_port}",
                                                      f"turn:127.0.0.1:{relay_port}?transport=udp"],
                                            "username": "fixture-user", "credential": "fixture-password"}]
                        }))
                        subprocess.run(["node", str(browser), "--url", base, "--bridge", "--ice-config", str(ice_config),
                                        "--relay-only", "--hold-seconds", "6", "--clients", "3"], check=True, timeout=60)
                        wait(lambda: not status()["viewers"] and not status()["capture_active"], "relay capture release")
                        invalid = json.loads(ice_config.read_text())
                        invalid["iceServers"][0]["credential"] = "incorrect-fixture-password"
                        ice_config.write_text(json.dumps(invalid))
                        subprocess.run(["node", str(browser), "--url", base, "--bridge", "--ice-config", str(ice_config),
                                        "--relay-only", "--expect-ice-failure"], check=True, timeout=60)
                        wait(lambda: not status()["viewers"] and not status()["capture_active"], "invalid TURN capture release")
                    finally:
                        relay.communicate("\n", timeout=15)
                        if relay.returncode:
                            raise RuntimeError("TURN fixture failed")
                    subprocess.run(["node", str(browser), "--url", base, "--hold-seconds", "3", "--clients", "3"], check=True, timeout=60)
                    wait(lambda: not status()["viewers"] and not status()["capture_active"], "rate-check capture release")
                print(json.dumps({"native": True, "idle_capture_released": True,
                                  "fresh_snapshot": True, "rtsp_decode": True,
                                  "invalid_sdp_rejected": True, "request_framing_checked": True}))
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=12)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                    raise RuntimeError("Native service did not shut down cleanly")


if __name__ == "__main__":
    main()
