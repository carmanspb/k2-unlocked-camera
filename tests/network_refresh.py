#!/usr/bin/env python3
"""Prove a running service answers with changed interface addresses, without a camera."""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import urllib.request
from service_smoke import port, udp_ports

binary, fixture = map(pathlib.Path, sys.argv[1:])
with tempfile.TemporaryDirectory(prefix='k2-network-refresh-') as directory:
    root = pathlib.Path(directory)
    address = root / 'address.txt'
    address.write_text('192.0.2.10\n')
    config = root / 'camera.json'
    http = port()
    config.write_text(json.dumps({'listen': f'0.0.0.0:{http}', 'rtsp_listen': '', 'ice_port': udp_ports()}))
    preload = [str(fixture.resolve())]
    # AddressSanitizer must precede an injected fixture when using the asan preset.
    dependencies = subprocess.check_output(['ldd', str(binary.resolve())], text=True)
    for line in dependencies.splitlines():
        fields = line.split()
        if fields and fields[0].startswith('libasan.') and len(fields) > 2:
            preload.insert(0, fields[2])
    env = dict(os.environ, LD_PRELOAD=':'.join(preload), K2_TEST_ADDRESS_FILE=str(address))
    base = f'http://127.0.0.1:{http}'
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with (root / 'service.log').open('w') as log:
        proc = subprocess.Popen([str(binary.resolve()), '-c', str(config)], env=env,
                                stdout=subprocess.DEVNULL, stderr=log)
        try:
            for _ in range(100):
                try:
                    with opener.open(base + '/api/status', timeout=1) as response:
                        assert not json.load(response)['capture_active']
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise RuntimeError('Service failed to start')
            fingerprint = ':'.join(['AA'] * 32)
            offer = ('v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:video\r\n'
                     'a=ice-ufrag:fixture\r\na=ice-pwd:fixturePassword123456789012\r\n'
                     f'a=fingerprint:sha-256 {fingerprint}\r\na=setup:actpass\r\n'
                     'a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n').encode()
            for expected, stale in [('192.0.2.10', '192.0.2.99'), ('192.0.2.99', '192.0.2.10')]:
                address.write_text(expected + '\n')
                with opener.open(urllib.request.Request(base + '/api/webrtc?src=chamber',
                                  data=offer, headers={'Content-Type': 'application/sdp'}), timeout=3) as response:
                    assert response.status == 201
                    answer = response.read().decode()
                    location = response.headers['Location']
                    assert f' {expected} ' in answer and f' {stale} ' not in answer
                    assert ' 0.0.0.0 ' not in answer
                with opener.open(urllib.request.Request(base + location, method='DELETE'), timeout=3):
                    pass
            with opener.open(base + '/api/status', timeout=3) as response:
                state = json.load(response)
                assert not state['viewers'] and not state['capture_active']
            assert proc.poll() is None
        finally:
            proc.terminate()
            proc.wait(timeout=10)
print('New sessions advertised the changed address without service restart or camera capture')
