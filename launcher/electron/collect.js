// Disc-side Xbox texture collection. Runs in a worker, never starts the game or writes to the disc.
// Archive names are labels only. The only output names come from texture keys.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { crc32, deflateSync } = require('node:zlib');
const { parentPort, workerData } = require('node:worker_threads');

const u32 = (b, p) => b.readUInt32LE(p);
const u16 = (b, p) => b.readUInt16LE(p);
const maxEntry = 256 * 1024 * 1024;
function check(ok, message) {
    if (!ok) throw new Error(message);
}
function slice(b, start, length) {
    check(start >= 0 && length >= 0 && start + length <= b.length, 'Truncated texture data');
    return b.subarray(start, start + length);
}

function read(fd, offset, size) {
    check(size <= maxEntry, 'Oversized disc entry');
    const b = Buffer.allocUnsafe(size);
    for (let n = 0; n < size;) {
        const bytes = fs.readSync(fd, b, n, size - n, offset + n);
        check(bytes, 'Incomplete disc image');
        n += bytes;
    }
    return b;
}

// XDVDFS, including the video partition on full disc images.
function* disc(fd) {
    const base = [0, 0x18300000].find(n => fs.fstatSync(fd).size >= n + 67584 &&
        read(fd, n + 65536, 20).toString() === 'MICROSOFT*XBOX*MEDIA');
    check(base !== undefined, 'No Xbox filesystem found. Check the installed ISO.');
    const volume = read(fd, base + 65536, 28);
    const dirs = [[u32(volume, 20), u32(volume, 24)]], visited = new Set();
    while (dirs.length) {
        const [sector, length] = dirs.pop();
        if (!length || visited.has(sector)) continue;
        visited.add(sector);
        check(length <= 16 * 1024 * 1024, 'Invalid Xbox directory');
        const b = read(fd, base + sector * 2048, length), pending = [0], seen = new Set();
        while (pending.length) {
            const p = pending.pop();
            if (seen.has(p) || p + 14 > length || u16(b, p) === 65535) continue;
            seen.add(p);
            for (const off of [p, p + 2]) if (u16(b, off)) pending.push(4 * u16(b, off));
            const start = u32(b, p + 4), size = u32(b, p + 8);
            if (b[p + 12] & 16) dirs.push([start, size]);
            else yield { name: slice(b, p + 14, b[p + 13]).toString('latin1'), pos: base + start * 2048, size };
        }
    }
}

function* archive(fd, file) {
    if (!/\.(viv|big)$/i.test(file.name)) { yield file; return; }
    if (file.size < 16) return;
    const header = read(fd, file.pos, 16);
    // Rogue Agent uses both BIGF/BIG4 and the compact C0FB index, whose sizes
    // and offsets are 24 bits and whose directory length excludes the first four bytes.
    const compact = header.readUInt16BE(0) === 0xc0fb;
    if (!compact && !/^BIG[4F]$/.test(header.toString('latin1', 0, 4))) return;
    const count = compact ? header.readUInt16BE(4) : header.readUInt32BE(8);
    const length = compact ? header.readUInt16BE(2) + 4 : header.readUInt32BE(12);
    const width = compact ? 3 : 4;
    let p = compact ? 6 : 16;
    check(length <= file.size && length <= 16777216 && count * (2 * width + 1) <= length - p, 'Invalid BIG archive');
    const b = read(fd, file.pos, length);
    for (let i = 0; i < count; i++) {
        const off = b.readUIntBE(p, width), size = b.readUIntBE(p + width, width);
        const start = p + 2 * width, end = b.indexOf(0, start);
        check(end !== -1 && off + size <= file.size, 'Truncated BIG entry');
        yield { name: b.toString('latin1', start, end), pos: file.pos + off, size };
        p = end + 1;
    }
}

function* assets(dir) {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const file = path.join(dir, e.name);
        if (e.isDirectory()) yield* assets(file);
        if (e.isFile() && /\.(iso|viv|big|cpt|csf|xbc|xsh|xbt|gal|cr[qp]|str|xfn)$/i.test(e.name)) yield file;
    }
}

function index(dir, game, iso) {
    const files = iso ? [iso] : [...assets(dir)], isos = files.filter(f => /\.iso$/i.test(f));
    const wanted = game === 'frwl' ? /\.str$/i : game === 'rogueagent' ? /\.(xsh|csf|cpt)$/i : /\.(xbc|xbt|xsh|gal|cr[qp]|xfn|str)$/i;
    const entries = [];
    for (const file of isos.length ? isos : files) {
        const fd = fs.openSync(file, 'r');
        try {
            const roots = isos.length ? disc(fd) : [{ name: file, pos: 0, size: fs.fstatSync(fd).size }];
            for (const root of roots) for (const entry of archive(fd, root)) {
                if (wanted.test(entry.name) && entry.size) entries.push({ ...entry, file });
            }
        } finally { fs.closeSync(fd); }
    }
    return entries.sort((a, b) => a.pos - b.pos);
}

// EA RefPack. Back-references may overlap the bytes being written.
function refpack(b, p = 0) {
    const wide = b[p] === 0x90;
    check((wide || b[p] === 0x10) && b[p + 1] === 0xfb, 'Bad RefPack header');
    const size = b.readUIntBE(p + 2, wide ? 4 : 3);
    check(size <= maxEntry, 'Invalid RefPack size');
    const out = Buffer.allocUnsafe(size);
    let j = 0;
    p += wide ? 6 : 5;
    for (;;) {
        const c = b[p++];
        let lit, count = 0, dist = 0;
        if (c < 128) {
            lit = c & 3;
            count = ((c >> 2) & 7) + 3;
            dist = ((c & 96) << 3) + b[p++] + 1;
        } else if (c < 192) {
            lit = b[p] >> 6;
            count = (c & 63) + 4;
            dist = ((b[p] & 63) << 8) + b[p + 1] + 1;
            p += 2;
        } else if (c < 224) {
            lit = c & 3;
            count = ((c & 12) << 6) + b[p + 2] + 5;
            dist = ((c & 16) << 12) + (b[p] << 8) + b[p + 1] + 1;
            p += 3;
        } else {
            lit = c >= 252 ? c & 3 : ((c & 31) + 1) * 4;
        }
        check(p + lit <= b.length && j + lit + count <= size && dist <= j + lit, 'Corrupt RefPack data');
        for (let i = 0; i < lit; i++) out[j++] = b[p++];
        for (let i = 0; i < count; i++, j++) out[j] = out[j - dist];
        if (c >= 252) break;
    }
    check(j === size, 'Truncated RefPack stream');
    return out;
}

// Both action games store 124-byte DDS headers followed by offsets into a shared pixel buffer.
function dds(b, r, pixels) {
    check(u32(b, r) === 124 && u32(b, r + 72) === 32, 'Invalid DDS texture header');
    const flags = u32(b, r + 76);
    let fmt = flags === 1 ? 0x19 : flags === 0x41 && u32(b, r + 84) === 32 ? 6 : -1;
    if (flags & 4) {
        const code = b.toString('latin1', r + 80, r + 84);
        fmt = ({ DXT1: 12, DXT3: 14, DXT5: 15 })[code] ?? u32(b, r + 80);
    }
    return { fmt, w: u32(b, r + 12), h: u32(b, r + 8), pixels };
}

function* level(b, game) {
    for (const tag of ['restxtrs', 'ligtmaps']) {
        const p = b.indexOf(tag);
        if (p < 0) continue;
        const q = game === 'auf' ? p + 32 : 2048 + u32(b, p + 16);
        const count = u32(b, q + 4), table = q + u32(b, q + 12), start = table + 128 * count;
        const data = slice(b, start, u32(b, q + 16));
        for (let i = 0; i < count; i++) {
            const r = table + i * 128;
            yield dds(b, r, data.subarray(u32(b, r + 124)));
        }
    }
}

// Driving, interface and loading screens. A gallery or car model can hold several SHPX tables.
function* shapes(b) {
    for (let p = b.indexOf('SHPX'); p >= 0; p = b.indexOf('SHPX', p + 4)) {
        const size = u32(b, p + 4), count = u32(b, p + 8);
        if (size < 16 + count * 8 || p + size > b.length) continue;
        for (let i = 0; i < count; i++) {
            const r = p + u32(b, p + 20 + i * 8), type = b[r] & 127;
            const fmt = ({ 0x60: 12, 0x61: 14, 0x62: 15, 0x64: 0, 0x65: 26, 0x7b: 11, 0x7d: 6 })[type];
            const w = u16(b, r + 4), h = u16(b, r + 6);
            const end = r + b.readUIntLE(r + 1, 3);
            let palette;
            if (fmt === 11 && b[end] === 0x2a) {
                palette = Buffer.alloc(1024);
                slice(b, end + 16, Math.min(256, u16(b, end + 4)) * 4).copy(palette);
            }
            const pixels = b[r] & 128 ? refpack(b, r + 16) : b.subarray(r + 16, end > r ? end : p + size);
            yield { fmt, w, h, pixels, palette };
        }
    }
}

// From Russia with Love uses sector-aligned RenderWare streams with EARS texture dictionaries.
function* dictionaries(b) {
    for (let p = 0; p + 12 <= b.length && u32(b, p) === 0x716;) {
        const end = p + 12 + u32(b, p + 4);
        const q = p + 16 + u32(b, p + 12);
        check(end <= b.length, 'Incomplete EARS chunk');
        if (q + 44 <= end && u32(b, q) === 6) {
            const count = u32(b, q + 40);
            let next = u32(b, q + 8);
            check(q + next + 212 * count <= end, 'Invalid texture dictionary');
            for (let i = 0; i < count; i++) {
                // Extra palette metadata can separate consecutive texture records.
                const r = q + next;
                check(next && r + 212 <= end, 'Missing dictionary record');
                next = u32(b, r);
                const fmt = u32(b, r + 196), w = u32(b, r + 120), h = u32(b, r + 124);
                const pixels = slice(b, q + u32(b, r + 188), u32(b, r + 200));
                const palette = fmt === 11 ? slice(b, q + u32(b, r + 208), 1024) : undefined;
                yield { fmt, w, h, pixels, palette };
            }
        }
        p = end;
    }
}
function* stream(b) {
    for (let p = 0; p + 12 <= b.length; p += 2048) {
        if ((b[p] === 0x10 || b[p] === 0x90) && b[p + 1] === 0xfb && u32(b, p + (b[p] === 0x10 ? 6 : 7)) === 0x716)
            yield* dictionaries(refpack(b, p));
        else if (u32(b, p) === 0x716 && u32(b, p + 8) === 0x1802ffff) yield* dictionaries(b.subarray(p));
    }
}
// EoN track streams split each SHPX across numbered records. Each full 2112-byte
// record carries 2048 image bytes between an 8-byte header and alignment padding.
function* tracks(b) {
    let data, used;
    for (let p = 0; p < b.length;) {
        const size = u32(b, p + 4);
        check(size > 8 && size <= 2112 && p + size <= b.length, 'Invalid track record');
        if (!data) {
            // Models and other resources are interleaved between complete textures.
            if (b.toString('latin1', p + 8, p + 12) !== 'SHPX') { p += size; continue; }
            const length = u32(b, p + 12);
            check(length >= 16 && length <= b.length - p, 'Invalid track texture size');
            data = Buffer.allocUnsafe(length);
            used = 0;
        }
        const count = Math.min(2048, size - 8, data.length - used);
        b.copy(data, used, p + 8, p + 8 + count);
        used += count;
        if (used === data.length) {
            yield* shapes(data);
            data = null;
        }
        p += size;
    }
    check(!data, 'Incomplete track texture');
}

function* textures(b, name, game) {
    if (game === 'frwl') { yield* stream(b); return; }
    if ((b[0] === 0x10 || b[0] === 0x90) && b[1] === 0xfb) b = refpack(b);
    if (/\.xbc$/i.test(name)) yield* level(b, game);
    else if (/\.xbt$/i.test(name)) yield dds(b, 4, b.subarray(128));
    else if (game === 'eon' && /\.str$/i.test(name)) yield* tracks(b);
    else yield* shapes(b);
}

// Match runtime/gpu/shaders.cpp Hash, including its nonstandard default seed and overlapping tail.
function hash(b, h = 1469598103934665603n) {
    const k0 = 0x9e3779b97f4a7c15n, k1 = 0xe7037ed1a0b428dbn;
    function mix(a, b) {
        const product = a * b;
        return BigInt.asUintN(64, product ^ (product >> 64n));
    }
    let seed = h ^ k0, i = 0;
    for (; i + 16 <= b.length; i += 16) {
        seed = mix(b.readBigUInt64LE(i) ^ k1, b.readBigUInt64LE(i + 8) ^ seed);
    }
    const tail = b.length - i;
    if (tail) {
        let x = 0n, y = 0n;
        if (tail >= 8) {
            x = b.readBigUInt64LE(i);
            y = b.readBigUInt64LE(b.length - 8);
        } else for (let j = b.length - 1; j >= i; j--) x = (x << 8n) | BigInt(b[j]);
        seed = mix(x ^ k1, y ^ seed ^ BigInt(tail));
    }
    return mix(seed ^ k0, BigInt(b.length) ^ k1);
}

const formats = { 0: 'L8', 6: 'A8R8G8B8', 11: 'P8', 12: 'DXT1', 14: 'DXT3', 15: 'DXT5', 25: 'A8', 26: 'A8L8' };
function topLevel({ fmt, w, h, pixels, palette }) {
    check(w > 0 && h > 0 && w <= 4096 && h <= 4096, 'Invalid texture dimensions');
    check(formats[fmt] && (fmt !== 11 || palette), 'Unsupported texture format or missing palette');
    const blocks = Math.ceil(w / 4) * Math.ceil(h / 4);
    const size = fmt === 12 ? blocks * 8 : fmt === 14 || fmt === 15 ? blocks * 16 :
        w * h * (fmt === 6 ? 4 : fmt === 26 ? 2 : 1);
    return { fmt, w, h, pixels: slice(pixels, 0, size), palette };
}

function filename({ fmt, w, h, pixels, palette }, game) {
    // The two ports seed the raw GPU data differently. Hash before decoding or unswizzling.
    if (game === 'frwl') {
        const shape = Buffer.alloc(12);
        [fmt, w, h].forEach((value, i) => shape.writeUInt32LE(value, 4 * i));
        let key = hash(pixels, hash(shape));
        if (palette) key = hash(palette, key);
        return w + 'x' + h + '_' + (key || 1n).toString(16).padStart(16, '0') + '_' + formats[fmt] + '.png';
    }
    const seed = (BigInt(fmt) << 48n) ^ (BigInt(w) << 24n) ^ BigInt(h) ^ (palette ? hash(palette) : 0n);
    return hash(pixels, seed).toString(16).padStart(16, '0') + '.png';
}

function expand565(c, colors, p) {
    const r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    colors[p] = (r << 3) | (r >> 2);
    colors[p + 1] = (g << 2) | (g >> 4);
    colors[p + 2] = (b << 3) | (b >> 2);
}

function decodeBlocks({ fmt, w, h, pixels: b }, rgba) {
    const colors = new Uint8Array(12), alpha = new Uint8Array(8);
    const step = fmt === 12 ? 8 : 16;
    let p = 0;
    for (let y = 0; y < h; y += 4) for (let x = 0; x < w; x += 4, p += step) {
        const rgb = p + step - 8, a = u16(b, rgb), c = u16(b, rgb + 2);
        const transparent = fmt === 12 && a <= c;
        expand565(a, colors, 0);
        expand565(c, colors, 3);
        for (let j = 0; j < 3; j++) {
            const f = colors[j], g = colors[j + 3];
            colors[6 + j] = transparent ? (f + g) / 2 : (2 * f + g) / 3;
            colors[9 + j] = transparent ? 0 : (f + 2 * g) / 3;
        }
        if (fmt === 15) {
            alpha[0] = b[p];
            alpha[1] = b[p + 1];
            const n = alpha[0] > alpha[1] ? 7 : 5;
            alpha[6] = 0;
            alpha[7] = 255;
            for (let j = 1; j < n; j++) alpha[j + 1] = ((n - j) * alpha[0] + j * alpha[1]) / n;
        }
        const indices = u32(b, rgb + 4);
        for (let j = 0; j < 16; j++) {
            const i = x + (j & 3), k = y + (j >> 2);
            if (i >= w || k >= h) continue;
            const dest = 4 * (k * w + i), off = ((indices >>> (2 * j)) & 3) * 3;
            rgba[dest] = colors[off];
            rgba[dest + 1] = colors[off + 1];
            rgba[dest + 2] = colors[off + 2];
            let opacity = transparent && off === 9 ? 0 : 255;
            if (fmt === 14) opacity = ((b[p + (j >> 1)] >> (4 * (j & 1))) & 15) * 17;
            if (fmt === 15) opacity = alpha[(u16(b, p + 2 + ((3 * j) >> 3)) >> ((3 * j) & 7)) & 7];
            rgba[dest + 3] = opacity;
        }
    }
}

// Morton addressing with the longer axis continuing alone for rectangular textures.
// Non-power-of-two loading screens are linear.
function decode(t) {
    const { fmt, w, h, pixels, palette } = t;
    const out = Buffer.alloc(w * h * 4);
    if (fmt === 12 || fmt === 14 || fmt === 15) {
        decodeBlocks(t, out);
        return out;
    }
    let xMask = 0, yMask = 0, bit = 1;
    for (let d = 1; d < w || d < h; d *= 2) {
        if (d < w) { xMask |= bit; bit *= 2; }
        if (d < h) { yMask |= bit; bit *= 2; }
    }
    const linear = (w & (w - 1)) || (h & (h - 1));
    for (let y = 0, sy = 0; y < h; y++, sy = (sy - yMask) & yMask) {
        for (let x = 0, sx = 0; x < w; x++, sx = (sx - xMask) & xMask) {
            const i = y * w + x, src = linear ? i : (sx | sy), dst = i * 4;
            if (fmt === 0) {
                out[dst] = out[dst + 1] = out[dst + 2] = pixels[src];
                out[dst + 3] = 255;
            } else if (fmt === 25 || fmt === 26) {
                out[dst] = out[dst + 1] = out[dst + 2] = fmt === 25 ? 255 : pixels[2 * src];
                out[dst + 3] = fmt === 25 ? pixels[src] : pixels[2 * src + 1];
            } else {
                const b = palette || pixels, p = (palette ? pixels[src] : src) * 4;
                out[dst] = b[p + 2];
                out[dst + 1] = b[p + 1];
                out[dst + 2] = b[p];
                out[dst + 3] = b[p + 3];
            }
        }
    }
    return out;
}

function png(t) {
    function chunk(tag, data) {
        const bytes = Buffer.alloc(12 + data.length);
        bytes.writeUInt32BE(data.length);
        bytes.write(tag, 4, 'ascii');
        data.copy(bytes, 8);
        bytes.writeUInt32BE(crc32(bytes.subarray(4, -4)), 8 + data.length);
        return bytes;
    }
    const { w, h } = t, header = Buffer.alloc(13);
    header.writeUInt32BE(w);
    header.writeUInt32BE(h, 4);
    header[8] = 8;
    header[9] = 6;
    const data = decode(t), stride = w * 4;
    const rows = Buffer.alloc((stride + 1) * h);
    for (let y = 0; y < h; y++) data.copy(rows, y * (stride + 1) + 1, y * stride, (y + 1) * stride);
    return Buffer.concat([Buffer.from('89504e470d0a1a0a', 'hex'), chunk('IHDR', header),
        chunk('IDAT', deflateSync(rows, { level: 2 })), chunk('IEND', Buffer.alloc(0))]);
}

function collect({ game, dir, dump, stop, iso }, progress = () => {}) {
    check(['auf', 'eon', 'frwl', 'rogueagent'].includes(game), 'Invalid game');
    const entries = index(path.join(dir, 'assets'), game, iso);
    check(entries.length, 'No texture archives found. Check the ISO in this game’s assets folder.');
    fs.mkdirSync(dump, { recursive: true });
    const seen = new Set(), existing = new Set(fs.readdirSync(dump).map(s => s.toLowerCase()));
    const stats = { files: 0, total: entries.length, records: 0, written: 0, kept: 0, skipped: 0 };
    let last = 0;
    function report() {
        if (Date.now() - last > 250) { last = Date.now(); progress({ ...stats }); }
    }
    function skip(e, name) {
        if (e.code && e.code !== 'ERR_OUT_OF_RANGE' && e.code !== 'ERR_BUFFER_OUT_OF_BOUNDS') throw e;
        stats.skipped++;
        stats.warning ||= name.split(/[\\/]/).pop() + ' — ' + e.message;
    }
    for (const { name, file, pos, size } of entries) {
        if (stop && Atomics.load(stop, 0)) return { ...stats, cancelled: true };
        const fd = fs.openSync(file, 'r');
        try {
            for (const raw of textures(read(fd, pos, size), name, game)) {
                if (stop && Atomics.load(stop, 0)) return { ...stats, cancelled: true };
                stats.records++;
                report();
                let t;
                try { t = topLevel(raw); } catch (e) { skip(e, name); continue; }
                const key = filename(t, game);
                if (seen.has(key)) continue;
                seen.add(key);
                if (existing.has(key)) { stats.kept++; continue; }
                const target = path.join(dump, key), bytes = png(t);
                // Exclusive creation protects manual edits and captures made while the worker was running.
                let output;
                try {
                    output = fs.openSync(target, 'wx');
                    fs.writeFileSync(output, bytes);
                    stats.written++;
                } catch (e) {
                    if (e.code === 'EEXIST') { stats.kept++; continue; }
                    if (output !== undefined) {
                        fs.closeSync(output);
                        output = undefined;
                        fs.unlinkSync(target);
                    }
                    throw e;
                } finally {
                    if (output !== undefined) fs.closeSync(output);
                }
            }
        } catch (e) { skip(e, name); }
        finally { fs.closeSync(fd); }
        stats.files++;
        report();
    }
    check(stats.written + stats.kept, stats.warning || 'No supported textures found. Check that the disc matches this game.');
    return stats;
}

if (parentPort && workerData?.game) {
    const result = collect(workerData, stats => parentPort.postMessage({ stats }));
    parentPort.postMessage({ result });
}
module.exports = { collect, refpack, hash, topLevel, filename, decode, png, textures, index, read };
