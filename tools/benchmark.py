#!/usr/bin/env python3
"""Compare isolated camera binaries with one identical generated H.264 source."""
import argparse
import json
import os
import pathlib
import socket
import subprocess
import tempfile
import time
import urllib.request


def port(kind=socket.SOCK_STREAM):
    with socket.socket(socket.AF_INET, kind) as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=pathlib.Path, required=True)
    parser.add_argument('--candidate', type=pathlib.Path, required=True)
    parser.add_argument('--repeats', type=int, default=3)
    parser.add_argument('--candidate-tcp', action='store_true')
    parser.add_argument('--output', type=pathlib.Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.repeats <= 10:
        parser.error('--repeats must be 1..10')
    browser = pathlib.Path(__file__).resolve().parents[1] / 'tests/browser-smoke.mjs'
    hz = os.sysconf('SC_CLK_TCK')
    rows = []
    with tempfile.TemporaryDirectory(prefix='k2-camera-benchmark-') as folder:
        root = pathlib.Path(folder)
        fixture = root / 'source.h264'
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 'lavfi', '-i',
                        'testsrc2=size=1920x1080:rate=30', '-t', '4', '-c:v', 'libx264',
                        '-preset', 'ultrafast', '-tune', 'zerolatency', '-profile:v', 'baseline',
                        '-pix_fmt', 'yuv420p', '-b:v', '2M', '-maxrate', '2M', '-bufsize', '2M',
                        '-x264-params', 'aud=1:repeat-headers=1:slices=4:keyint=30',
                        '-f', 'h264', str(fixture)], check=True)
        for repeat in range(args.repeats):
            builds = [('baseline', args.baseline), ('candidate', args.candidate)]
            if args.candidate_tcp:
                builds.append(('candidate-tcp', args.candidate))
            if repeat % 2:
                builds.reverse()
            for label, binary in builds:
                http = port()
                ice = port(socket.SOCK_DGRAM)
                config = root / 'camera.json'
                config.write_text(json.dumps({'listen': f'127.0.0.1:{http}', 'rtsp_listen': '',
                    'ice_address': '127.0.0.1', 'ice_port': min(ice, 65531),
                    'width': 1920, 'height': 1080, 'fps': 30}))
                base = f'http://127.0.0.1:{http}/'
                with (root / 'service.log').open('w') as log:
                    proc = subprocess.Popen([str(binary.resolve()), '-c', str(config), '--fixture', str(fixture)],
                                            stdout=subprocess.DEVNULL, stderr=log)
                    def status():
                        with urllib.request.urlopen(base + 'api/status', timeout=3) as response:
                            return json.load(response)
                    def ticks():
                        fields = pathlib.Path(f'/proc/{proc.pid}/stat').read_text().rsplit(') ', 1)[1].split()
                        return int(fields[11]) + int(fields[12])
                    try:
                        for _ in range(100):
                            try:
                                status()
                                break
                            except OSError:
                                time.sleep(.1)
                        else:
                            raise RuntimeError('Isolated service failed to start')
                        for viewers in (0, 1, 4):
                            viewer = None
                            try:
                                if viewers:
                                    viewer = subprocess.Popen(['node', str(browser), '--url', base, '--bridge',
                                        '--ice', '--hold-seconds', '30', '--clients', str(viewers),
                                        *(['--tcp-only'] if label == 'candidate-tcp' else [])],
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                                    for _ in range(200):
                                        if viewer.poll() is not None:
                                            raise RuntimeError(viewer.communicate()[1])
                                        if status()['viewers'] == viewers and status()['capture_active']:
                                            break
                                        time.sleep(.1)
                                    else:
                                        raise RuntimeError('Viewers failed to connect')
                                    time.sleep(3)
                                before, start = ticks(), time.monotonic()
                                time.sleep(20 if viewers else 5)
                                cpu = (ticks() - before) / hz / (time.monotonic() - start) * 100
                                rss = next(int(line.split()[1]) for line in pathlib.Path(f'/proc/{proc.pid}/status').read_text().splitlines() if line.startswith('VmRSS:'))
                                row = {'implementation': label, 'repeat': repeat + 1, 'viewers': viewers,
                                       'cpu_one_core_percent': round(cpu, 3), 'rss_mib': round(rss / 1024, 2)}
                                if viewer:
                                    out, err = viewer.communicate(timeout=45)
                                    if viewer.returncode:
                                        raise RuntimeError(err)
                                    row['playback'] = json.loads(out.strip().splitlines()[-1])
                                    if any(v['width'] != 1920 or v['height'] != 1080 or v['decoded_frames'] < 810 for v in row['playback']['viewers']):
                                        raise RuntimeError('Playback did not sustain the matched profile')
                                rows.append(row)
                                print(json.dumps(row), flush=True)
                            finally:
                                if viewer and viewer.poll() is None:
                                    viewer.terminate()
                                    viewer.communicate(timeout=10)
                            for _ in range(100):
                                if not status()['viewers'] and not status()['capture_active']:
                                    break
                                time.sleep(.1)
                            else:
                                raise RuntimeError('Capture was not released')
                    finally:
                        proc.terminate()
                        proc.wait(timeout=10)
    args.output.write_text(json.dumps({'profile': {'width': 1920, 'height': 1080, 'fps': 30,
        'encoder_target_bps': 2000000, 'source': 'generated H264 passthrough'}, 'samples': rows}, indent=2) + '\n')


if __name__ == '__main__':
    main()
