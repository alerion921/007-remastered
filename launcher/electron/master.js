'use strict';
// A master server run by the launcher on this PC, over plain HTTP on a TCP port
// (27787 by default: the router rule for NightFire's UDP
// 27787 is usually TCP/UDP already, and TCP and UDP ports do not clash). Friends put http://<this PC's public
// address>:<port> in their launcher's Master server field and see the games listed here.
//
// What is listed:
// - games hosting on this PC, found by the launcher's own LAN search and listed under this PC's public address (no
//   announce needed, and no check over the internet: a PC cannot reach its own public address through most routers);
// - games that announce themselves (a=announce, as the game does every 30 s with "List my host" ticked): asked
//   with the game's own UDP query at the caller's address, as api.php does, and listed only if they answer. A caller
//   on this PC or network is asked at its own address and listed under the public one.
// Only GET; no file is served but the website's index.html; at most a few requests a second from one address.
const http = require('http');
const dgram = require('dgram');
const fs = require('fs');

const KEEP = 90;          // seconds a server stays listed after it was last heard
const MAX_PER_IP = 3;     // servers one address may list
const MAX_TOTAL = 200;
const MIN_GAP = 10;       // seconds between announces (and checks) for one address
const QUERY_WAIT = 1500;  // ms to wait for a host's answer

const GAMES = {
    nightfire: { name: '007: NightFire', color: '#3aa0ff', ask: askNightfire },
    auf: { name: '007: Agent Under Fire', color: '#e05a3a', ask: askAuf },
};

const clean = (v, n) => String(v ?? '').replace(/[\x00-\x1f\x7f<>]/g, '').trim().slice(0, n);
const isPrivate = ip => /^(127\.|10\.|192\.168\.|169\.254\.|172\.(1[6-9]|2\d|3[01])\.|100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\.)/.test(ip);
const ipv4 = ip => String(ip || '').replace(/^::ffff:/, '');

// packets to ip:port from one socket; the first answer $parse accepts, or null after QUERY_WAIT
function askUdp(ip, port, packets, parse) {
    return new Promise(resolve => {
        let s, timer, done = false;
        const finish = v => { if (done) return; done = true; clearTimeout(timer); try { s.close(); } catch { /* closed */ } resolve(v); };
        try { s = dgram.createSocket('udp4'); } catch { return resolve(null); }
        s.on('error', () => finish(null));
        s.on('message', (buf, from) => {
            if (from.address !== ip || from.port !== port) return;
            const info = parse(buf);
            if (info) finish(info);
        });
        s.bind(0, () => {
            for (const p of packets) s.send(p, port, ip, () => {});
            timer = setTimeout(() => finish(null), QUERY_WAIT);
        });
    });
}
// NightFire (src/game/lan_play.cpp): "NFL2" (1.5.13 and before "NFL1") type 9; the answer type 10 with host[24],
// map[24], players, pad, port: 64 bytes
function askNightfire(ip, port) {
    const q = magic => {
        const b = Buffer.alloc(12);
        b.write(magic, 0, 'latin1');
        b[4] = 9;
        b.writeUInt32LE((Date.now() / 1000) >>> 0, 8);
        return b;
    };
    return askUdp(ip, port, [q('NFL2'), q('NFL1')], buf => {
        const magic = buf.toString('latin1', 0, 4);
        if (buf.length < 64 || (magic !== 'NFL2' && magic !== 'NFL1') || buf[4] !== 10) return null;
        const text = at => { const b = buf.subarray(at, at + 24), z = b.indexOf(0); return clean(b.toString('latin1', 0, z < 0 ? 24 : z), 24); };
        return { name: text(12), map: text(36), players: Math.min(64, buf[60]) };
    });
}
// Agent Under Fire (its SDK's core/netplay.cpp): an 8-byte header, magic 0x504E464E hashed with the title (FNV-1a
// style), type 7 asks; type 8 answers with session (u32), port (u16), joined (u8), name[33]
function aufMagic() {
    let h = 0x504E464E;
    for (const c of '007: Agent Under Fire') h = Math.imul(h ^ c.charCodeAt(0), 16777619) >>> 0;
    return h;
}
function askAuf(ip, port) {
    const magic = aufMagic(), q = Buffer.alloc(8);
    q.writeUInt32LE(magic, 0);
    q[4] = 7; q[5] = 0; q[6] = 1; q[7] = 0;
    return askUdp(ip, port, [q], buf => {
        if (buf.length < 48 || buf.readUInt32LE(0) !== magic || buf[4] !== 8 || buf.readUInt16LE(12) !== port) return null;
        const b = buf.subarray(15, 48), z = b.indexOf(0);
        return { name: clean(b.toString('latin1', 0, z < 0 ? 33 : z), 33), map: 'Lobby', players: Math.min(4, buf[14]) };
    });
}

function createMaster({ indexHtml, publicIp }) {
    let servers = [];          // { game, ip, port, name, map, players, max, mode, version, seen, local }
    const recent = new Map();  // ip -> [request times], for the rate limit
    const lastAsk = new Map(); // ip -> time of its last announce or check that asked UDP
    let server = null;
    const now = () => Date.now() / 1000;
    const prune = () => { const t = now(); servers = servers.filter(s => t - s.seen <= KEEP); };
    const put = entry => {
        prune();
        const i = servers.findIndex(s => s.game === entry.game && s.ip === entry.ip && s.port === entry.port);
        if (i >= 0) servers[i] = entry;
        else if (servers.length < MAX_TOTAL) servers.push(entry);
    };

    async function api(q, caller) {
        const action = q.get('a') || 'list';
        const game = clean(q.get('game') || 'nightfire', 16).toLowerCase();
        prune();
        if (action === 'games')
            return [200, { ok: true, games: Object.entries(GAMES).map(([id, g]) => {
                const mine = servers.filter(s => s.game === id);
                return { id, name: g.name, color: g.color, servers: mine.length, players: mine.reduce((n, s) => n + (s.players || 0), 0) };
            }) }];
        if (action === 'selftest') return [200, { ok: true, can_write_list: true, can_send_udp: true, host: 'launcher', note: 'the master server in the 007 Remastered launcher' }];
        if (!GAMES[game]) return [400, { ok: false, error: 'unknown game' }];
        if (action === 'list') {
            const list = servers.filter(s => s.game === game).map(s => ({
                address: s.ip, port: s.port, name: s.name, map: s.map, players: s.players, max: s.max, mode: s.mode, version: s.version }));
            // format=lines, as api.php has it, for the game itself (src/game/online.cpp): one server a line,
            // tab-separated, no JSON (the game took JSON for an unexpected answer and listed nothing)
            if (q.get('format') === 'lines')
                return [200, list.map(s => [s.address, s.port, s.name, s.map, s.players, s.max, s.mode, s.version]
                    .map(v => String(v ?? '').replace(/[\t\r\n]/g, ' ')).join('\t') + '\n').join(''), 'text/plain; charset=utf-8'];
            return [200, { ok: true, game, servers: list }];
        }
        if (!/^\d{1,3}(\.\d{1,3}){3}$/.test(caller)) return [400, { ok: false, error: 'IPv4 only for now' }];
        const port = parseInt(q.get('port') || '0', 10);
        if (!(port >= 1000 && port <= 65535)) return [400, { ok: false, error: 'bad port' }];
        // a caller on this PC or network is listed under this PC's public address (what friends can reach)
        const shown = isPrivate(caller) ? (publicIp() || caller) : caller;
        const mine = s => s.game === game && s.ip === shown && s.port === port;
        if (action === 'remove') { servers = servers.filter(s => !mine(s)); return [200, { ok: true }]; }
        if (action !== 'announce' && action !== 'check') return [400, { ok: false, error: 'unknown action' }];
        const t = now(), known = servers.find(mine);
        if (action === 'announce' && known && t - known.seen < MIN_GAP) return [200, { ok: true, listed: true, note: 'announced a moment ago' }];
        const askKey = caller + ' ' + action;
        if (t - (lastAsk.get(askKey) || 0) < (action === 'check' ? MIN_GAP : 2))
            return [429, { ok: false, ip: shown, error: 'asked a moment ago: try again in a few seconds' }];
        if (action === 'announce' && !known) {
            if (servers.filter(s => s.ip === shown).length >= MAX_PER_IP) return [429, { ok: false, error: 'too many servers listed from this address' }];
            if (servers.length >= MAX_TOTAL) return [429, { ok: false, error: 'the list is full' }];
        }
        lastAsk.set(askKey, t);
        if (lastAsk.size > 5000) lastAsk.clear();
        const info = await GAMES[game].ask(caller, port);
        if (action === 'check') return [200, Object.assign({ ok: true, ip: shown, port, reachable: !!info }, info || {})];
        if (!info) return [200, { ok: false, listed: false, error: `no answer from ${shown}:${port}: start the lobby, and open UDP port ${port} in the firewall and router` }];
        put(Object.assign({ game, ip: shown, port, seen: now(), local: isPrivate(caller),
                            version: clean(q.get('v'), 16).replace(/[^0-9A-Za-z.\-]/g, ''), mode: clean(q.get('mode'), 24),
                            max: Math.max(0, Math.min(64, parseInt(q.get('max') || '0', 10) || 0)) }, info));
        return [200, { ok: true, listed: true, name: info.name, map: info.map, players: info.players }];
    }

    function handle(req, res) {
        const caller = ipv4(req.socket.remoteAddress);
        const t = Date.now(), times = (recent.get(caller) || []).filter(x => t - x < 10000);
        times.push(t);
        recent.set(caller, times);
        if (recent.size > 5000) recent.clear();
        const send = (code, body, type = 'application/json') => {
            res.writeHead(code, { 'Content-Type': type, 'Cache-Control': 'no-store', 'Access-Control-Allow-Origin': '*',
                                  'X-Content-Type-Options': 'nosniff' });
            res.end(req.method === 'HEAD' ? undefined : body);
        };
        if (req.method !== 'GET' && req.method !== 'HEAD') return send(405, JSON.stringify({ ok: false, error: 'GET only' }));
        if (times.length > 40) return send(429, JSON.stringify({ ok: false, error: 'too many requests' }));
        let u;
        try { u = new URL(req.url, 'http://master.local'); } catch { return send(400, '{"ok":false}'); }
        if (u.pathname === '/' || u.pathname === '/index.html') {
            let html = null;
            try { html = indexHtml && fs.readFileSync(indexHtml); } catch { /* no website: the API alone */ }
            if (html) return send(200, html, 'text/html; charset=utf-8');
            return send(200, JSON.stringify({ ok: true, note: 'master server: use /api.php?a=games' }));
        }
        if (u.pathname !== '/api.php' && u.pathname !== '/api') return send(404, JSON.stringify({ ok: false, error: 'not found' }));
        api(u.searchParams, caller).then(([code, body, type]) => type ? send(code, body, type) : send(code, JSON.stringify(body)),
                                         e => send(500, JSON.stringify({ ok: false, error: String(e && e.message || e) })));
    }

    return {
        start(port) {
            return new Promise(resolve => {
                if (server) return resolve({ ok: true });
                const s = http.createServer(handle);
                s.requestTimeout = 10000;
                s.headersTimeout = 8000;
                s.maxHeadersCount = 40;
                s.once('error', e => resolve({ ok: false, error: e.code === 'EADDRINUSE' ? `TCP port ${port} is in use by another program` : e.message }));
                s.listen(port, '0.0.0.0', () => { server = s; resolve({ ok: true }); });
            });
        },
        stop() { if (server) { server.close(); server = null; } servers = []; },
        running: () => !!server,
        // games found hosting on this PC (the launcher's LAN search), listed under the public address
        listLocal(game, found) {
            const ip = publicIp();
            if (!ip) return;
            for (const f of found)
                put({ game, ip, port: f.port, name: clean(f.name, 24), map: clean(f.map, 24), players: f.players || 0,
                      max: 0, mode: '', version: '', seen: now(), local: true });
        },
        list: () => { prune(); return servers.map(s => ({ ...s })); },
    };
}

module.exports = { createMaster, askNightfire, askAuf, isPrivate };
