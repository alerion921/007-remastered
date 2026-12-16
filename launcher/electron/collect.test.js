// Run with node --test launcher/electron/collect.test.js. All archives here are synthetic.
'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');
const { inflateSync } = require('node:zlib');
const { hash, filename, topLevel, decode, png, refpack, textures, collect } = require('./collect');

const sequence = Buffer.from(Array.from({ length: 64 }, (_, i) => i));

test('runtime Hash and both replacement naming conventions', () => {
    // Golden values from the native Hash in sdk/runtime/gpu/shaders.cpp.
    assert.equal(hash(sequence.subarray(0, 3)), 0x60bd3e0ea5b37000n);
    assert.equal(hash(sequence.subarray(0, 23)), 0x025fa36fe2a72647n);
    assert.equal(hash(sequence.subarray(0, 32)), 0x9e1d40bf315befe7n);
    const t = topLevel({ fmt: 12, w: 4, h: 4, pixels: sequence });
    assert.equal(t.pixels.length, 8);
    assert.equal(filename(t, 'auf'), '83c10d397d08f924.png');
    assert.equal(filename(t, 'frwl'), '4x4_4a6d911526e30aeb_DXT1.png');
});

test('RefPack overlapping copies and malformed input', () => {
    const input = Buffer.from([0x10, 0xfb, 0, 0, 9, 0x0f, 2, 97, 98, 99, 0xfc]);
    assert.equal(refpack(input).toString(), 'abcabcabc');
    assert.throws(() => refpack(input.subarray(0, 8)), /Corrupt/);
    assert.throws(() => refpack(Buffer.from([16, 251, 0, 0, 3, 0, 0, 252])), /Corrupt/);
});

test('DXT1 transparency, DXT3 explicit alpha, DXT5 indexed alpha, rectangular Morton layout', () => {
    const t = { w: 4, h: 4, fmt: 12, pixels: Buffer.from('0000ffff03000000', 'hex') };
    assert.deepEqual([...decode(t).subarray(0, 8)], [0, 0, 0, 0, 0, 0, 0, 255]);
    t.fmt = 14;
    t.pixels = Buffer.from('8f0000000000000000f8000000000000', 'hex');
    assert.deepEqual([...decode(t).subarray(0, 8)], [255, 0, 0, 255, 255, 0, 0, 136]);
    t.fmt = 15;
    t.pixels = Buffer.from('00ff3e0000000000e007000000000000', 'hex');
    assert.deepEqual([...decode(t).subarray(0, 8)], [0, 255, 0, 0, 0, 255, 0, 255]);
    const rgba = decode({ fmt: 25, pixels: sequence, w: 4, h: 2 });
    assert.deepEqual([...rgba.filter((_, i) => i % 4 === 3)], [0, 1, 4, 5, 2, 3, 6, 7]);
    const file = png(t);
    assert.equal(file.readUInt32BE(16), 4);
    assert.deepEqual([...inflateSync(file.subarray(41, 41 + file.readUInt32BE(33))).subarray(1, 5)], [0, 255, 0, 0]);
});

test('EoN track headers and alignment padding are removed before hashing', () => {
    const shape = Buffer.alloc(4096 + 48, 0x55);
    shape.write('SHPX');
    shape.writeUInt32LE(shape.length, 4);
    shape.writeUInt32LE(1, 8);
    shape.writeUInt32LE(32, 20);
    shape.writeUInt32LE((4112 << 8) | 0x61, 32);
    shape.writeUInt16LE(64, 36);
    shape.writeUInt16LE(64, 38);
    const parts = [];
    for (let i = 0; i < shape.length; i += 2048) {
        const record = Buffer.alloc(2112, 0xff);
        record.write('0000');
        record.writeUInt32LE(record.length, 4);
        shape.copy(record, 8, i, i + 2048);
        parts.push(record);
    }
    const [t] = textures(Buffer.concat(parts), 'road.str', 'eon');
    assert.deepEqual(topLevel(t).pixels, shape.subarray(48));
});

test('FRWL linked texture records can include palette metadata between entries', () => {
    const b = Buffer.alloc(2048), q = 128;
    b.writeUInt32LE(0x716);
    b.writeUInt32LE(b.length - 12, 4);
    b.writeUInt32LE(0x1802ffff, 8);
    b.writeUInt32LE(q - 16, 12);
    b.writeUInt32LE(6, q);
    b.writeUInt32LE(64, q + 8);
    b.writeUInt32LE(2, q + 40);
    b.writeUInt32LE(300, q + 64);
    for (const r of [q + 64, q + 300]) {
        b.writeUInt32LE(4, r + 120);
        b.writeUInt32LE(4, r + 124);
        b.writeUInt32LE(600, r + 188);
        b.writeUInt32LE(r === q + 64 ? 11 : 12, r + 196);
        b.writeUInt32LE(16, r + 200);
        b.writeUInt32LE(640, r + 208);
    }
    const [a, c] = textures(b, 'map.str', 'frwl');
    assert.equal(a.palette.length, 1024);
    assert.equal(c.fmt, 12);
});

test('XDVDFS and BIG collection, cancellation and preservation of existing files', t => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'texture-test-'));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    const dump = path.join(dir, 'dump'), assets = path.join(dir, 'assets');
    fs.mkdirSync(assets);
    const disc = Buffer.alloc(40 * 2048), root = 33 * 2048, viv = 34 * 2048, xbc = viv + 64;
    disc.write('MICROSOFT*XBOX*MEDIA', 65536);
    disc.writeUInt32LE(33, 65556);
    disc.writeUInt32LE(2048, 65560);
    disc.writeUInt32LE(34, root + 4);
    disc.writeUInt32LE(512, root + 8);
    disc[root + 13] = 8;
    disc.write('maps.viv', root + 14);
    disc.write('BIGF', viv);
    disc.writeUInt32BE(1, viv + 8);
    disc.writeUInt32BE(64, viv + 12);
    disc.writeUInt32BE(64, viv + 16);
    disc.writeUInt32BE(448, viv + 20);
    disc.write('demo.xbc', viv + 24);
    disc.write('restxtrs', xbc);
    const q = xbc + 32, r = q + 24;
    disc.writeUInt32LE(1, q + 4);
    disc.writeUInt32LE(24, q + 12);
    disc.writeUInt32LE(8, q + 16);
    for (const [pos, value] of [[0, 124], [8, 4], [12, 4], [72, 32], [76, 4], [80, 12]]) disc.writeUInt32LE(value, r + pos);
    sequence.copy(disc, r + 128, 0, 8);
    fs.writeFileSync(path.join(assets, 'disc.iso'), disc);
    const args = { game: 'auf', dir, dump, stop: new Int32Array(new SharedArrayBuffer(4)) };
    Atomics.store(args.stop, 0, 1);
    assert.equal(collect(args).cancelled, true);
    Atomics.store(args.stop, 0, 0);
    assert.equal(collect(args).written, 1);
    const file = path.join(dump, '83c10d397d08f924.png');
    fs.writeFileSync(file, 'user edit');
    assert.equal(collect(args).kept, 1);
    assert.equal(fs.readFileSync(file, 'utf8'), 'user edit');
});

test('Rogue Agent indexes compact level archives, BIG4 menus and loose loading screens', t => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'rogue-disc-'));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    const dump = path.join(dir, 'dump'), assets = path.join(dir, 'assets');
    fs.mkdirSync(assets);

    function shape(type, fill) {
        const b = Buffer.alloc(64);
        b.write('SHPX');
        b.writeUInt32LE(64, 4);
        b.writeUInt32LE(1, 8);
        b.write('G357', 12);
        b.writeUInt32LE(32, 20);
        b.writeUInt32LE(32 * 256 + type, 32);
        b.writeUInt16LE(4, 36);
        b.writeUInt16LE(4, 38);
        b.fill(fill, 48);
        return b;
    }

    const level = Buffer.alloc(256);
    level.writeUInt16BE(0xc0fb);
    level.writeUInt16BE(32, 2);
    level.writeUInt16BE(2, 4);
    for (const [i, name, pos] of [[6, 'face.csf', 64], [21, 'area.cpt', 128]]) {
        level.writeUIntBE(pos, i, 3);
        level.writeUIntBE(64, i + 3, 3);
        level.write(name, i + 6);
    }
    shape(0x62, 128).copy(level, 64);
    shape(0x64, 45).copy(level, 128);
    fs.writeFileSync(path.join(assets, 'level.viv'), level);
    const menu = Buffer.alloc(128);
    menu.write('BIG4');
    menu.writeUInt32BE(1, 8);
    menu.writeUInt32BE(64, 12);
    menu.writeUInt32BE(64, 16);
    menu.writeUInt32BE(64, 20);
    menu.write('menu.xsh', 24);
    shape(0x61, 29).copy(menu, 64);
    fs.writeFileSync(path.join(assets, 'menu.big'), menu);
    fs.writeFileSync(path.join(assets, 'load.xsh'), shape(0x60, 23));

    const opts = { game: 'rogueagent', dir, dump };
    const result = collect(opts);
    assert.equal(result.skipped, 0);
    assert.equal(result.written, 4);
    assert.equal(collect(opts).kept, 4);
    const [luma] = textures(shape(0x64, 45), 'light.cpt', opts.game);
    assert.deepEqual([...decode(luma).subarray(0, 4)], [45, 45, 45, 255]);
    const [dxt5] = textures(shape(0x62, 128), 'face.csf', opts.game);
    assert.equal(dxt5.fmt, 15);
    level.writeUIntBE(0xffffff, 6, 3);
    fs.writeFileSync(path.join(assets, 'level.viv'), level);
    assert.throws(() => collect(opts), /Truncated BIG entry/);
});
