const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const sources = require('./vendored_sources');

test('packages local game and runtime source without a checkout and detects changes', async t => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), '007-source-test-'));
    t.after(() => fs.rmSync(root, { recursive: true, force: true }));
    const project = path.join(root, 'games', 'nightfire', 'project');
    const launcher = path.join(root, 'games', 'nightfire', 'metadata');
    const sdk = path.join(root, 'sdk');
    const out = path.join(root, 'out');
    for (const dir of [project, launcher, path.join(sdk, 'cmake')]) fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(launcher, 'game.json'), JSON.stringify({ repo: 'https://example.invalid/game.git' }));
    fs.writeFileSync(path.join(project, 'CMakeLists.txt'), 'original');
    fs.writeFileSync(path.join(project, '.gitignore'), '*.iso\n');
    fs.writeFileSync(path.join(project, 'disc.iso'), 'private disc');
    fs.writeFileSync(path.join(sdk, 'cmake', 'XbeRecomp.cmake'), 'runtime');

    await sources.makeOwnBundles(root, out);
    assert.equal(await sources.ownStale(root, out), false);
    const icon = path.join(root, 'games', 'nightfire', 'nf.ico');
    fs.writeFileSync(icon, 'custom icon');
    assert.equal(await sources.ownStale(root, out), true);
    await sources.makeOwnBundles(root, out);
    assert.equal(await sources.ownStale(root, out), false);
    const clone = path.join(root, 'clone');
    execFileSync('git', ['clone', '-q', path.join(out, 'game.bundle'), clone], { stdio: 'ignore' });
    assert.equal(fs.readFileSync(path.join(clone, 'CMakeLists.txt'), 'utf8'), 'original');
    assert.equal(fs.readFileSync(path.join(clone, 'resources', 'user-game.ico'), 'utf8'), 'custom icon');
    assert.equal(fs.existsSync(path.join(clone, 'disc.iso')), false);
    const expectedSdk = execFileSync('git', ['-C', clone, 'ls-tree', 'HEAD', 'sdk'], { encoding: 'utf8' }).split(/\s+/)[2];
    const bundledSdk = await sources.bundleHead(root, path.join(out, 'XboxXBERecomp.bundle'));
    assert.equal(bundledSdk, expectedSdk);

    fs.writeFileSync(icon, 'updated icon');
    assert.equal(await sources.ownStale(root, out), true);
    await sources.makeOwnBundles(root, out);
    fs.writeFileSync(path.join(project, 'CMakeLists.txt'), 'edited');
    assert.equal(await sources.ownStale(root, out), true);
    await sources.makeOwnBundles(root, out);
    assert.equal(await sources.ownStale(root, out), false);
    fs.writeFileSync(path.join(sdk, 'cmake', 'XbeRecomp.cmake'), 'updated runtime');
    assert.equal(await sources.ownStale(root, out), true);
});

test('reports a missing local runtime instead of downloading source', async t => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), '007-source-test-'));
    t.after(() => fs.rmSync(root, { recursive: true, force: true }));
    const project = path.join(root, 'games', 'nightfire', 'project');
    fs.mkdirSync(project, { recursive: true });
    fs.writeFileSync(path.join(project, 'CMakeLists.txt'), '');
    await assert.rejects(sources.makeOwnBundles(root, path.join(root, 'out')), /Missing source or runtime/);
});
