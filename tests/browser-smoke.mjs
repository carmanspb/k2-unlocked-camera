#!/usr/bin/env node
// Optional browser QA. Node 22+ and Chrome are required; no npm packages.
import {spawn} from 'node:child_process';
import {mkdtemp, readFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';

const args = process.argv.slice(2);
const option = (name, fallback) => {
    const i = args.indexOf(name);
    return i < 0 ? fallback : args[i + 1];
};
const base = new URL(option('--url', 'http://127.0.0.1:1984/'));
if (base.protocol !== 'http:' || (base.hostname !== '127.0.0.1' && !args.includes('--allow-network'))) {
    throw new Error('Use loopback, or --allow-network for an explicitly authorized camera service');
}
const source = option('--source', 'chamber');
const chrome = option('--chrome', 'google-chrome');
const changing = args.includes('--expect-changing-frames');
const holdSeconds = Number(option('--hold-seconds', '0'));
const httpMode = args.includes('--http');
const relayOnly = args.includes('--relay-only');
const expectICEFailure = args.includes('--expect-ice-failure');
if(expectICEFailure && !relayOnly) throw new Error('Expected ICE failure requires relay fixture mode');
if(relayOnly && base.hostname !== '127.0.0.1') throw new Error('Relay fixture mode requires loopback');
const bridgeMode = args.includes('--bridge');
const clients = Number(option('--clients', '4'));
const iceConfigPath = option('--ice-config', null);
const iceConfig = iceConfigPath ? JSON.parse(await readFile(iceConfigPath, 'utf8')) : args.includes('--ice') ? {iceServers: []} : null;
if (!Number.isInteger(holdSeconds) || holdSeconds < 0 || holdSeconds > 30 ||
    !Number.isInteger(clients) || clients < 1 || clients > 4) {
    throw new Error('Use --hold-seconds 0..30 and --clients 1..4');
}
const profile = await mkdtemp(join(tmpdir(), 'k2-camera-browser-'));
const proc = spawn(chrome, [
    ...(relayOnly ? ['--disable-features=WebRtcHideLocalIpsWithMdns'] : []),
    '--headless=new', '--no-sandbox', '--disable-gpu', '--no-first-run',
    '--no-default-browser-check', '--disable-background-networking',
    '--disable-component-update', '--disable-sync', '--no-proxy-server',
    '--autoplay-policy=no-user-gesture-required', '--remote-debugging-port=0',
    `--user-data-dir=${profile}`, 'about:blank',
], {stdio: ['ignore', 'ignore', 'pipe']});
let chromeDiagnostics = '';
proc.stderr.on('data', data => { chromeDiagnostics = (chromeDiagnostics + data.toString()).slice(-8192); });
let socket;
let startupError;
proc.on('error', error => { startupError = error; });
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
try {
    let port;
    const startupDeadline = Date.now() + 30000;
    while (Date.now() < startupDeadline) {
        if (startupError) throw startupError;
        if (proc.exitCode !== null) throw new Error('Chrome exited during startup: ' + chromeDiagnostics);
        try {
            port = Number((await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0]);
            break;
        } catch { await wait(100); }
    }
    if (!port) throw new Error('Chrome DevTools did not become ready within 30 seconds: ' + chromeDiagnostics);
    const pages = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    socket = new WebSocket(pages.find(page => page.type === 'page').webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
        socket.addEventListener('open', resolve, {once: true});
        socket.addEventListener('error', reject, {once: true});
    });
    let id = 0;
    const pending = new Map();
    socket.addEventListener('message', event => {
        const response = JSON.parse(event.data);
        const waiter = pending.get(response.id);
        if (waiter) {
            pending.delete(response.id);
            clearTimeout(waiter.timer);
            if (response.error) waiter.reject(new Error(response.error.message));
            else waiter.resolve(response.result);
        }
    });
    function command(method, params = {}) {
        return new Promise((resolve, reject) => {
            const key = ++id;
            const timer = setTimeout(() => {
                pending.delete(key);
                reject(new Error(`Chrome command timed out: ${method}`));
            }, 45000);
            pending.set(key, {resolve, reject, timer});
            socket.send(JSON.stringify({id: key, method, params}));
        });
    }
    await command('Page.navigate', {url: new URL('api/status', base).href});
    for (let i = 0; i < 50; i++) {
        const ready = await command('Runtime.evaluate', {expression: 'document.readyState'});
        if (ready.result.value === 'complete') break;
        await wait(100);
    }
    const expression = `(${browserCheck.toString()})(${JSON.stringify(base.href)},${JSON.stringify(source)},${changing},${JSON.stringify({holdSeconds, clients, httpMode, bridgeMode, iceConfig, relayOnly, expectICEFailure})})`;
    const result = await command('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true});
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description || 'Browser test failed');
    console.log(JSON.stringify(result.result.value));
} finally {
    socket?.close();
    if (!startupError && proc.exitCode === null) {
        proc.kill('SIGTERM');
        for (let i = 0; i < 30 && proc.exitCode === null; i++) await wait(100);
        if (!startupError && proc.exitCode === null) {
            proc.kill('SIGKILL');
            await new Promise(resolve => proc.once('exit', resolve));
        }
    }
    await rm(profile, {recursive: true, force: true});
}

async function browserCheck(base, source, changing, options = {}) {
    const peers = [];
    const capacitySockets = [];
    const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
    async function until(predicate, label, timeout = 10000) {
        const end = performance.now() + timeout;
        while (performance.now() < end) {
            const result = await predicate();
            if (result) return result;
            await pause(100);
        }
        throw new Error(`Timed out: ${label}`);
    }
    async function connect() {
        const pc = new RTCPeerConnection({iceServers: []});
        const video = document.createElement('video');
        video.muted = true;
        video.autoplay = true;
        video.playsInline = true;
        video.width = 160;
        video.height = 120;
        document.body.append(video);
        const endpoint = new URL('api/ws', base);
        endpoint.protocol = 'ws:';
        endpoint.searchParams.set('src', source);
        const ws = options.httpMode ? null : new WebSocket(endpoint);
        const peer = {pc, ws, video, error: null, bridge: options.bridgeMode && peers.length % 2 === 0};
        peer.candidateTypes = []; peer.viewerCandidates=[];
        peers.push(peer);
        const transceiver = pc.addTransceiver('video', {direction: 'recvonly'});
        if (peers.length % 2 === 0) pc.addTransceiver('audio', {direction: 'recvonly'});
        const codecs = RTCRtpReceiver.getCapabilities('video').codecs.filter(c => c.mimeType.toLowerCase() === 'video/h264');
        if (!codecs.length) throw new Error('Chrome has no H.264 decoder');
        transceiver.setCodecPreferences(codecs);
        pc.ontrack = event => {
            video.srcObject = new MediaStream([event.track]);
            video.play().catch(error => { peer.error = error.message; });
        };
        const candidates = [];
        if (ws) ws.onmessage = async event => {
            try {
                const message = JSON.parse(event.data);
                if (message.type === 'error') throw new Error(message.value);
                if (message.type === 'webrtc/config') {
                    peer.configured = message.value.version === 1;
                } else if (message.type === 'webrtc/session') {
                    peer.session = message.value;
                } else if (message.type === 'webrtc/answer') {
                    const sdp = options.relayOnly ? message.value.split('\r\n').filter(line=>!line.startsWith('a=candidate:')).join('\r\n') : message.value;
                    await pc.setRemoteDescription({type: 'answer', sdp});
                    for (const candidate of candidates.splice(0)) await pc.addIceCandidate(candidate);
                } else if (message.type === 'webrtc/candidate') {
                    peer.candidateTypes.push(message.value.match(/ typ (host|srflx|prflx|relay)/)?.[1] || 'end');
                    const candidate = message.value ? {candidate: message.value, sdpMid:message.sdpMid ?? null, sdpMLineIndex:message.sdpMLineIndex ?? 0} : null;
                    if (options.relayOnly && candidate && !candidate.candidate.includes(' typ relay')) return;
                    if (pc.remoteDescription) await pc.addIceCandidate(candidate);
                    else candidates.push(candidate);
                }
            } catch (error) { peer.error = error.message; }
        };
        if (ws) await until(() => ws.readyState === WebSocket.OPEN, 'signaling socket');
        if (peer.bridge) {
            ws.send(JSON.stringify({type: 'webrtc/session', value: ''}));
            await until(() => peer.session?.version === 1 && peer.session.id > 0, 'session identity');
        }
        if (options.iceConfig) {
            ws.send(JSON.stringify({type: 'webrtc/config', value: options.iceConfig}));
            await until(() => peer.configured, 'session ICE configuration');
        }
        pc.onicecandidate = e => {
            if(e.candidate) peer.viewerCandidates.push({type:e.candidate.type,mdns:e.candidate.address?.endsWith(".local")});
            if (!e.candidate && options.iceConfig && ws?.readyState === WebSocket.OPEN) ws.send(JSON.stringify({type:'webrtc/candidate',value:''}));
            if (e.candidate && ws?.readyState === WebSocket.OPEN) {
                let value=e.candidate.candidate;
                // The loopback TURN fixture sees Chrome's UDP source as loopback,
                // although Chrome advertises the machine's LAN interface address.
                if(options.relayOnly) {const fields=value.split(' ');fields[4]='127.0.0.1';value=fields.join(' ');}
                ws.send(JSON.stringify({type: 'webrtc/candidate', value}));
            }
        };
        await pc.setLocalDescription(await pc.createOffer());
        if (options.httpMode) {
            await until(() => pc.iceGatheringState === 'complete', 'ICE gathering');
            const response = await fetch(new URL('api/webrtc?src=' + source, base), {
                method: 'POST', headers: {'Content-Type': 'application/sdp'}, body: pc.localDescription.sdp
            });
            if (!response.ok) throw new Error('HTTP SDP status ' + response.status);
            peer.resource = new URL(response.headers.get('Location'), base).href;
            await pc.setRemoteDescription({type:'answer', sdp:await response.text()});
        } else {
            // Fluidd sends the offer immediately and trickles candidates afterward.
            ws.send(JSON.stringify({type: 'webrtc/offer', value: options.relayOnly ? pc.localDescription.sdp.split('\r\n').filter(line=>!line.startsWith('a=candidate:')).join('\r\n') : pc.localDescription.sdp}));
        }
        try { await decoded(peer, 8); } catch (error) {
            if (ws?.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({type:'webrtc/session',value:''})); await pause(200);
            }
            const reports = [...(await pc.getStats()).values()];
            if (options.expectICEFailure && !peer.candidateTypes.includes('relay') && !reports.some(r=>r.type==='inbound-rtp' && r.framesDecoded>0)) {
                await until(async()=>ws.readyState===WebSocket.CLOSED && (await (await fetch(new URL('api/status',base))).json()).viewers===0,'failed relay released session',20000);
                peer.expectedFailure=true;return peer;
            }
            throw new Error(error.message + ' ' + JSON.stringify({service:peer.session,candidates:peer.candidateTypes,viewer_candidates:peer.viewerCandidates,connection:pc.connectionState, ice:pc.iceConnectionState,  transport:reports.filter(r=>r.type==='transport').map(r=>({dtls:r.dtlsState,bytes:r.bytesReceived})), inbound:reports.filter(r=>r.type==='inbound-rtp').map(r=>({frames:r.framesDecoded,packets:r.packetsReceived}))}));
        }
        if (peer.bridge) {
            peer.session = null;
            ws.send(JSON.stringify({type: 'webrtc/session', value: ''}));
            await until(() => peer.session?.state?.toLowerCase().includes('connected'), 'session connected state');
            if (options.relayOnly && peer.session.ice?.local_candidate_type !== 'relay') throw new Error('Camera did not select local TURN relay');
        }
        return peer;
    }
    async function frames(peer) {
        if (peer.error) throw new Error(peer.error);
        const stats = await peer.pc.getStats();
        for (const report of stats.values()) {
            if (report.type === 'inbound-rtp' && report.kind === 'video') {
                const codec = stats.get(report.codecId);
                if (codec && codec.mimeType.toLowerCase() !== 'video/h264') throw new Error('Unexpected video codec');
                return report.framesDecoded || 0;
            }
        }
        return 0;
    }
    async function decoded(peer, minimum) {
        return until(async () => {
            const count = await frames(peer);
            return count >= minimum && peer.video.videoWidth > 0 && !peer.video.paused ? count : 0;
        }, 'H.264 browser decoding');
    }
    async function close(peer) {
        if (peer.bridge && peer.ws?.readyState === WebSocket.OPEN) {
            peer.ws.send(JSON.stringify({type:'webrtc/close', value:''}));
            await until(() => peer.ws.readyState === WebSocket.CLOSED, 'explicit session close');
        }
        peer.ws?.close();
        if (peer.resource) {
            await fetch(peer.resource, {method:'DELETE'});
            peer.resource = null;
        }
        peer.pc.close();
        peer.video.srcObject = null;
        peer.video.remove();
    }
    async function snapshot() {
        const endpoint = new URL('api/frame.jpeg', base);
        endpoint.searchParams.set('src', source);
        const started = performance.now();
        const response = await fetch(endpoint, {cache: 'no-store'});
        if (!response.ok) throw new Error(`Snapshot status ${response.status}`);
        const blob = await response.blob();
        const bitmap = await createImageBitmap(blob);
        if (!bitmap.width || !bitmap.height) throw new Error('Snapshot did not decode');
        bitmap.close();
        return {data: new Uint8Array(await blob.arrayBuffer()), milliseconds: Math.round(performance.now() - started)};
    }
    async function metrics(peer) {
        const reports = [...(await peer.pc.getStats()).values()];
        const inbound = reports.find(r => r.type === 'inbound-rtp' && r.kind === 'video');
        const transport = reports.find(r=>r.type==='transport');
        const pair=reports.find(r=>r.id===transport?.selectedCandidatePairId);
        const remote=reports.find(r=>r.id===pair?.remoteCandidateId);
        if(options.relayOnly && remote?.candidateType!=='relay') throw new Error('Browser did not select camera relay candidate');
        return {frames: inbound?.framesDecoded || 0, width:peer.video.videoWidth, height:peer.video.videoHeight, received: inbound?.framesReceived, fps:inbound?.framesPerSecond, keys:inbound?.keyFramesDecoded, dropped:inbound?.framesDropped, packets: inbound?.packetsReceived || 0,
            lost: inbound?.packetsLost || 0, bytes: inbound?.bytesReceived || 0,
            cipher: reports.find(r => r.type === 'transport')?.srtpCipher || ''};
    }
    try {
        if (options.bridgeMode) {
            for (const message of [
                '{"type":"webrtc/session","value":""} trailing',
                '{"type":"webrtc/session","type":"webrtc/session","value":""}',
                '{"type":"webrtc/session","value":{}}',
                JSON.stringify({type:'webrtc/candidate', value:'candidate:1 1 udp 123 127.0.0.1 65536 typ host'}),
            ]) {
                const endpoint = new URL('api/ws?src=' + source, base);
                endpoint.protocol = 'ws:';
                const ws = new WebSocket(endpoint);
                await until(() => ws.readyState === WebSocket.OPEN, 'invalid-input test socket');
                ws.send(message);
                await until(() => ws.readyState === WebSocket.CLOSED, 'invalid signaling rejected');
                await until(async () => (await (await fetch(new URL('api/status', base))).json()).viewers === 0,
                            'invalid signaling released session');
            }
        }
        if(options.expectICEFailure) {const peer=await connect();if(!peer.expectedFailure) throw new Error('Invalid TURN credential unexpectedly connected');return {invalid_turn_credentials_rejected:true,session_released:true};}
        if (options.holdSeconds) {
            await Promise.all(Array.from({length: options.clients}, () => connect()));
            const initial = await Promise.all(peers.map(metrics));
            for (let i = 0; i < options.holdSeconds; i++) {
                await pause(1000);
                await Promise.all(peers.map(frames));
            }
            const final = await Promise.all(peers.map(metrics));
            const progress = final.map((m, i) => ({
                decoded_frames: m.frames - initial[i].frames, width:m.width, height:m.height, received:m.received-initial[i].received, fps:m.fps, keys:m.keys-initial[i].keys, dropped:m.dropped-initial[i].dropped,
                packets: m.packets - initial[i].packets,
                lost: m.lost - initial[i].lost,
                bytes: m.bytes - initial[i].bytes,
                cipher: m.cipher,
            }));
            if (progress.some(m => m.decoded_frames < options.holdSeconds * 10)) throw new Error('Playback frame rate below test minimum');
            return {clients: options.clients, seconds: options.holdSeconds, viewers: progress, ice_paths: peers.filter(p=>p.bridge).map(p=>p.session?.ice)};
        }
        await Promise.all([connect(), connect(), connect()]);
        // Add the fourth viewer after capture is already running.
        await pause(1000);
        await connect();
        const state = await (await fetch(new URL('api/streams', base))).json();
        const current = state[source];
        const active = current.producers;
        if (active.length !== 1 || current.consumers.length !== 4) throw new Error('Four viewers did not share one producer');
        const capacity = (await (await fetch(new URL('api/status', base))).json()).max_viewers;
        for (let i = 4; i < capacity; i++) {
            const endpoint = new URL('api/ws?src=' + source, base);
            endpoint.protocol = 'ws:';
            const ws = new WebSocket(endpoint);
            capacitySockets.push(ws);
            await until(() => ws.readyState === WebSocket.OPEN, 'capacity test socket');
        }
        await until(async () => (await (await fetch(new URL('api/status', base))).json()).viewers === capacity,
                    'all viewer slots reserved');
        const rejected = await fetch(new URL('api/webrtc?src=' + source, base), {
            method:'POST', body:peers[0].pc.localDescription.sdp
        });
        if (rejected.status !== 503) throw new Error('Viewer beyond configured limit was not rejected');
        for (const ws of capacitySockets.splice(0)) ws.close();
        await until(async () => (await (await fetch(new URL('api/status', base))).json()).viewers === 4,
                    'capacity test sockets released');
        const first = await snapshot();
        await pause(1100);
        const second = await snapshot();
        if (changing && first.data.length === second.data.length && first.data.every((v, i) => v === second.data[i])) {
            throw new Error('Generated scene snapshots did not change');
        }
        const decodedFrames = await Promise.all(peers.map(frames));
        if (options.bridgeMode) {
            // Simulate bridge process loss without closing its remote viewer first.
            peers[0].ws.close();
            await until(async () => (await (await fetch(new URL('api/status', base))).json()).viewers === 3,
                        'bridge disconnect released its media session');
        }
        await close(peers[0]);
        const remaining = peers.slice(1);
        for (let i = 0; i < remaining.length; i++) await decoded(remaining[i], decodedFrames[i + 1] + 5);
        const replacement = await connect();
        const result = {browser: 'Chrome', simultaneous_viewers: 4, shared_producers: 1, viewer_limit: true, signaling: options.bridgeMode ? 'bridge-and-direct-websocket' : options.httpMode ? 'http' : 'websocket',
            decoded_frames: decodedFrames, late_join: true, reconnect: true,
            snapshot_ms: [first.milliseconds, second.milliseconds],
            replacement_frames: await frames(replacement)};
        return result;
    } finally {
        for (const ws of capacitySockets) ws.close();
        await Promise.all(peers.map(close));
    }
}
