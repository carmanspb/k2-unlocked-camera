#!/usr/bin/env python3
"""Isolated browser checks for optional libnice TCP ICE and TCP/TLS TURN."""
import argparse
import json
import pathlib
import subprocess
import tempfile
import time
import urllib.request

from service_smoke import port, udp_ports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=pathlib.Path, required=True)
    parser.add_argument('--turnserver', default='turnserver')
    args = parser.parse_args()
    browser = pathlib.Path(__file__).with_name('browser-smoke.mjs')
    with tempfile.TemporaryDirectory(prefix='k2-nice-transports-') as directory:
        root = pathlib.Path(directory)
        fixture = root / 'source.h264'
        subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=size=1280x720:rate=15',
            '-t', '3', '-c:v', 'libx264', '-preset', 'ultrafast', '-tune', 'zerolatency',
            '-profile:v', 'baseline', '-x264-params', 'aud=1:repeat-headers=1:slices=4:keyint=15',
            '-f', 'h264', str(fixture)], check=True, timeout=30)
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout',
            str(root / 'key.pem'), '-out', str(root / 'cert.pem'), '-days', '1', '-subj', '/CN=localhost'],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=30)
        http, turn_port, tls_port = port(), port(), port()
        config = root / 'camera.json'
        config.write_text(json.dumps({'listen': f'127.0.0.1:{http}', 'rtsp_listen': '',
            'ice_address': '127.0.0.1', 'ice_port': udp_ports(), 'width': 1280, 'height': 720, 'fps': 15}))
        base = f'http://127.0.0.1:{http}/'
        with (root / 'relay.log').open('w') as relay_log, (root / 'camera.log').open('w') as camera_log:
            relay = subprocess.Popen([args.turnserver, '-n', '--no-cli', '--no-dtls', '--no-tcp-relay',
                '--no-multicast-peers', '--allow-loopback-peers', '--no-udp', '--listening-ip=127.0.0.1',
                '--relay-ip=127.0.0.1', '--realm=fixture', '--user=fixture-user:fixture-password',
                '--lt-cred-mech', f'--listening-port={turn_port}', f'--tls-listening-port={tls_port}',
                '--min-port=49160', '--max-port=49200', '--relay-threads=1',
                '--pidfile=' + str(root / 'turn.pid'), '--log-file=stdout',
                '--cert=' + str(root / 'cert.pem'), '--pkey=' + str(root / 'key.pem')],
                stdout=relay_log, stderr=relay_log)
            camera = subprocess.Popen([str(args.binary.resolve()), '-c', str(config), '--fixture', str(fixture)],
                stdout=subprocess.DEVNULL, stderr=camera_log)
            try:
                for _ in range(100):
                    try:
                        with urllib.request.urlopen(base + 'api/capabilities', timeout=1) as response:
                            assert json.load(response)['ice_backend'] == 'libnice'
                        break
                    except OSError:
                        time.sleep(.1)
                else:
                    raise RuntimeError('Camera did not start')
                time.sleep(.5)
                modes = [('ice-tcp', ['--ice', '--tcp-only'])]
                for scheme, relay_port in [('turn', turn_port), ('turns', tls_port)]:
                    ice = root / f'{scheme}.json'
                    ice.write_text(json.dumps({'iceTransportPolicy': 'relay', 'iceServers': [{
                        'urls': f'{scheme}:127.0.0.1:{relay_port}?transport=tcp',
                        'username': 'fixture-user', 'credential': 'fixture-password'}]}))
                    modes.append((scheme, ['--ice-config', str(ice), '--relay-only']))
                for mode, flags in modes:
                    result = subprocess.run(['node', str(browser), '--url', base, '--bridge',
                        '--hold-seconds', '6', '--clients', '4', *flags], check=True, timeout=65,
                        stdout=subprocess.PIPE, text=True)
                    data = json.loads(result.stdout.strip().splitlines()[-1])
                    assert all(v['dropped'] == 0 and v['lost'] == 0 for v in data['viewers'])
                    print(json.dumps({'transport': mode, 'result': data}), flush=True)
                    if relay.poll() is not None:
                        raise RuntimeError('TURN fixture exited')
            finally:
                camera.terminate()
                camera.wait(timeout=20)
                relay.terminate()
                relay.wait(timeout=15)


if __name__ == '__main__':
    main()
