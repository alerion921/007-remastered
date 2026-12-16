'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const dgram = require('node:dgram');
const { askNightfire, askAuf } = require('./master');

async function socket(t) {
    const s = dgram.createSocket('udp4');
    await new Promise((resolve, reject) => {
        s.once('error', reject);
        s.bind(0, '127.0.0.1', resolve);
    });
    t.after(() => s.close());
    return s;
}

test('NightFire query accepts only a response from the requested port', async t => {
    const host = await socket(t), other = await socket(t);
    const port = host.address().port;
    host.once('message', (query, peer) => {
        const answer = name => {
            const b = Buffer.alloc(64);
            query.copy(b, 0, 0, 4);
            b[4] = 10;
            b.write(name, 12);
            b.write('Exchange', 36);
            b[60] = 2;
            return b;
        };
        other.send(answer('Wrong port'), peer.port, peer.address);
        setTimeout(() => host.send(answer('Host'), peer.port, peer.address), 50);
    });
    assert.deepEqual(await askNightfire('127.0.0.1', port), { name: 'Host', map: 'Exchange', players: 2 });
});

test('Agent Under Fire query parses a matching lobby response', async t => {
    const host = await socket(t), port = host.address().port;
    host.once('message', (query, peer) => {
        const b = Buffer.alloc(48);
        query.copy(b, 0, 0, 4);
        b[4] = 8;
        b.writeUInt16LE(port, 12);
        b[14] = 3;
        b.write('Host', 15);
        host.send(b, peer.port, peer.address);
    });
    assert.deepEqual(await askAuf('127.0.0.1', port), { name: 'Host', map: 'Lobby', players: 3 });
});

test('a malformed NightFire reply does not appear as a server', async t => {
    const host = await socket(t);
    host.on('message', (query, peer) => host.send(Buffer.from('NFL2'), peer.port, peer.address));
    assert.equal(await askNightfire('127.0.0.1', host.address().port), null);
});
