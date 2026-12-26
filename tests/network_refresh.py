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
from service_smoke import non_loopback_address, port, udp_ports


def host_candidates(answer):
    return [line.split()[4] for line in answer.splitlines()
            if line.startswith('a=candidate:') and ' typ host' in line]


binary, fixture = map(pathlib.Path, sys.argv[1:])
with tempfile.TemporaryDirectory(prefix='k2-network-refresh-') as directory:
    root = pathlib.Path(directory)
    address = root / 'address.txt'
    address.write_text('192.0.2.10\n')
    config = root / 'camera.cfg'
    http = port()
    config.write_text(f"[camera]\nlisten = 0.0.0.0:{http}\nrtsp_listen =\nice_port = {udp_ports()}\n")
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
            def negotiate(origin, headers=None):
                request = urllib.request.Request(origin + '/api/webrtc?src=chamber', data=offer,
                    headers={'Content-Type': 'application/sdp', **(headers or {})})
                with opener.open(request, timeout=3) as response:
                    assert response.status == 201
                    answer = response.read().decode()
                    location = response.headers['Location']
                with opener.open(urllib.request.Request(origin + location, method='DELETE'),
                                 timeout=3):
                    pass
                return host_candidates(answer)

            for expected, stale in [('192.0.2.10', '192.0.2.99'), ('192.0.2.99', '192.0.2.10')]:
                address.write_text(expected + '\n')
                candidates = negotiate(base)
                assert expected in candidates and stale not in candidates
                assert '0.0.0.0' not in candidates and '127.0.0.1' in candidates

            # Unknown proxy/destination keeps usable LAN addresses but does not
            # disclose the IPv4 loopback of a known remote nginx client.
            address.write_text('192.0.2.10\n198.51.100.20\n')
            assert negotiate(base, {'Host': 'printer.local',
                                    'X-Real-IP': '10.8.0.2'}) == ['192.0.2.10', '198.51.100.20']
            assert negotiate(base, {'Host': 'printer.local',
                                    'X-Real-IP': 'invalid'}) == ['192.0.2.10', '198.51.100.20',
                                                                 '127.0.0.1']

            # Actual TCP destination and UDP route source agree for this host's
            # non-loopback address. Synthetic second interface must not leak
            # in either direct or nginx-style signaling. No external packets.
            local = non_loopback_address()
            if local:
                address.write_text(f'192.0.2.10\n{local}\n')
                assert negotiate(f'http://{local}:{http}', {'Host': '192.0.2.10',
                              'X-Real-IP': '192.0.2.100'}) == [local]
                assert negotiate(base, {'Host': f'{local}:{http}', 'X-Real-IP': local}) == [local]
            else:
                print('No non-loopback interface; direct/proxy route agreement covered by unit test')
            with opener.open(base + '/api/status', timeout=3) as response:
                state = json.load(response)
                assert not state['viewers'] and not state['capture_active']
            assert proc.poll() is None
        finally:
            proc.terminate()
            proc.wait(timeout=10)
print('New sessions advertised the changed address without service restart or camera capture')
