// One library, with an independent build service, settings and game directory for each title.
const { app, BrowserWindow, ipcMain, dialog, shell, screen } = require('electron');
const { spawn, execFile } = require('child_process');
const fs = require('fs');
const { Worker } = require('node:worker_threads');
const path = require('path');
const readline = require('readline');
const TOML = require('smol-toml');
const dgram = require('dgram');
const os = require('os');
const { createMaster } = require('./master');
const vendored = require('./vendored_sources');

const WINDOWS = process.platform === 'win32';
const EXE = WINDOWS ? '.exe' : '';
// the folder the player put the launcher (and their .iso) in: a portable exe runs from a temporary copy, an AppImage
// from its mounted image (APPIMAGE is the file itself)
const BASE_DIR = process.env.PORTABLE_EXECUTABLE_DIR ||
    (process.env.APPIMAGE ? path.dirname(process.env.APPIMAGE) : null) ||
    (app.isPackaged ? path.dirname(app.getPath('exe')) : (process.env.NF_LAUNCHER_DIR || path.resolve(__dirname, '../../out/launcher-dev')));
// A portable build placed at the checkout root shares the development launcher's games and saves.
// Copies elsewhere still keep their games beside the executable.
const inCheckout = app.isPackaged && fs.existsSync(path.join(BASE_DIR, 'games', 'nightfire', 'project', 'CMakeLists.txt'));
const LAUNCHER_DIR = BASE_DIR;
// portable mode is the default for a new install: Electron's own data (cache, local storage) goes beside the
// launcher. An existing install keeps AppData until the Settings page's button moves it.
const PORTABLE_DIR = path.join(LAUNCHER_DIR, '.launcher');
const DEFAULT_DATA_DIR = app.getPath('userData');
// an empty Chromium profile folder is not an old install: only data the launcher itself wrote counts
const HAS_LEGACY_DATA = ['Preferences', 'Local Storage', 'Session Storage']
    .some(name => fs.existsSync(path.join(DEFAULT_DATA_DIR, name)));
let PORTABLE = fs.existsSync(PORTABLE_DIR) || !HAS_LEGACY_DATA;
if (PORTABLE) {
    try {
        fs.mkdirSync(PORTABLE_DIR, { recursive: true });
        app.setPath('userData', PORTABLE_DIR);
    } catch { PORTABLE = false; }
}
// One service for every game; each game has its own metadata, source bundle and build directory.
const SERVICE = app.isPackaged ? path.join(process.resourcesPath, 'LauncherService' + EXE)
                                 : path.resolve(__dirname, '../../out/launcher/service', 'LauncherService' + EXE);
const META_DIR = id => app.isPackaged ? path.join(process.resourcesPath, 'metadata', id)
                                       : path.resolve(__dirname, '../../games', id, 'metadata');
const GAMES = {
    nightfire: { root: 'NightFire', service: SERVICE, exe: 'Nightfire', source: 'source',
                 exes: ['Nightfire', 'NightfireDriving'], collect: true, short: 'NightFire', textures: 'pack' },
    auf: { root: 'AgentUnderFire', service: SERVICE, exe: 'AgentUnderFire', source: 'source-auf',
           exes: ['AgentUnderFire', 'AgentUnderFireBond', 'AgentUnderFireBondFre', 'AgentUnderFireBondGer', 'AgentUnderFireDriving'],
           collect: true, short: 'AgentUnderFire', textures: 'pack', needsDxc: true },
    eon: { root: 'EoN', service: SERVICE, exe: 'EoN', source: 'source-eon',
           exes: ['EoN', 'EoNDriving'], collect: true, short: 'EoN', textures: 'export' },
    // TGP482's port.
    frwl: { root: 'FRWL', service: SERVICE, exe: '007FRWL', source: 'source-frwl',
            exes: ['007FRWL'], collect: true, short: 'FRWL', textures: 'frwl' },
    rogueagent: { root: 'RogueAgent', service: SERVICE,
                  exe: 'RogueAgent', exes: ['RogueAgent'], source: 'source-rogueagent', short: 'RogueAgent',
                  collect: true, collectFromDisc: true, textures: 'pack' },
};
for (const [id, g] of Object.entries(GAMES)) {
    const legacy = path.join(LAUNCHER_DIR, g.root);
    const dir = fs.existsSync(legacy) ? legacy : path.join(LAUNCHER_DIR, 'games', id, ...(inCheckout ? ['build'] : []));
    Object.assign(g, { id, dir, svc: null, state: null });
}
let active = 'nightfire';  // the game tab the window shows: the settings and texture calls are about it
const G = () => GAMES[active];

let win = null;
let pack = null;  // the running hd_pack
let collect = null;  // one native or worker collection job across the library

function send(channel, data) {
    if (win && !win.isDestroyed()) win.webContents.send(channel, data);
}

// Refresh bundled source from the local projects when the launcher is beside them.
const CHECKOUT_BUNDLES = vendored.checkoutBundleDir(BASE_DIR, 'nightfire');
// what it did, for when an update does not show (out/launcher-dev/launcher-main.log)
function mainLog(line) {
    try { fs.appendFileSync(path.join(LAUNCHER_DIR, 'launcher-main.log'), new Date().toISOString() + ' ' + line + '\n'); } catch { /* read-only */ }
}
function checkoutRepoName() {
    try {
        return vendored.repoName(JSON.parse(fs.readFileSync(path.join(BASE_DIR, 'games', 'nightfire', 'metadata', 'game.json'), 'utf8')).repo);
    } catch { return null; }
}
let refreshing = null;
// true when the bundles were made again (HEAD's files changed)
async function refreshCheckoutBundles() {
    if (!inCheckout) return false;
    if (refreshing) return refreshing;
    refreshing = (async () => {
        try {
            if (!(await vendored.ownStale(BASE_DIR, CHECKOUT_BUNDLES))) return false;
            const made = await vendored.makeOwnBundles(BASE_DIR, CHECKOUT_BUNDLES);
            if (!made) return false;
            mainLog('NightFire source bundles updated from the local project');
            return true;
        } catch (e) {
            mainLog('source bundles not made: ' + (e && e.message || e));
            return false;
        } finally {
            refreshing = null;
        }
    })();
    return refreshing;
}
// The other games use their own local projects and bundle directories.
const checkoutGameBundles = id => vendored.checkoutBundleDir(BASE_DIR, id);
async function refreshVendoredBundles() {
    const made = [];
    if (!inCheckout) return made;
    for (const id of Object.keys(vendored.GAMES)) {
        try {
            if (!(await vendored.stale(BASE_DIR, id, checkoutGameBundles(id)))) continue;
            await vendored.makeGameBundles(BASE_DIR, id, checkoutGameBundles(id));
            mainLog(`source bundles made for ${id} (games/${id}/project)`);
            made.push(id);
        } catch (e) {
            mainLog(`source bundles not made for ${id}: ` + (e && e.message || e));
        }
    }
    return made;
}
function bundlesDir(g) {
    if (inCheckout && g.source === 'source' && fs.existsSync(path.join(CHECKOUT_BUNDLES, (checkoutRepoName() || '') + '.bundle')))
        return CHECKOUT_BUNDLES;
    if (inCheckout && vendored.GAMES[g.id] && fs.existsSync(path.join(checkoutGameBundles(g.id), 'source.tree')))
        return checkoutGameBundles(g.id);
    return app.isPackaged ? path.join(process.resourcesPath, g.source)
                          : vendored.checkoutBundleDir(path.resolve(__dirname, '../..'), g.id);
}

function startService(g) {
    const emit = ev => send('svc', { ...ev, from: g.id });
    if (!fs.existsSync(g.service)) {
        g.missing = true;
        emit({ ev: 'error', message: 'This launcher was made without this game\'s service.' });
        return;
    }
    fs.mkdirSync(g.dir, { recursive: true });
    const bundles = bundlesDir(g);
    const svc = g.svc = spawn(g.service, ['--game', META_DIR(g.id), '--games', LAUNCHER_DIR, '--root', g.dir],
                { windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'],
                  // the build tools (Clang, CMake, Ninja, Git, MSVC's and the Windows SDK's parts) one folder for every
                  // game: downloaded once, used by each (sdk/launcher core/builder.cpp ToolPath)
                  env: { ...process.env, NF_SOURCE_BUNDLES: bundles, NF_SHARED_TOOLS: path.join(LAUNCHER_DIR, 'tools') } });
    readline.createInterface({ input: svc.stdout }).on('line', line => {
        let ev;
        try { ev = JSON.parse(line); } catch { return; }
        if (ev.ev === 'state') g.state = ev;
        emit(ev);
    });
    readline.createInterface({ input: svc.stderr }).on('line', line => emit({ ev: 'log', line }));
    svc.on('error', err => emit({ ev: 'error', message: `The launcher service did not start: ${err.message}` }));
    svc.on('exit', code => {
        g.svc = null;
        if (!app.isQuitting) emit({ ev: 'error', message: `The launcher service stopped (exit ${code}).` });
    });
}

// cmd.game: the game it is for (else the shown one)
function command(cmd) {
    const g = GAMES[cmd.game] || G();
    if (cmd.cmd === 'play') ensureShaderCompiler(g);  // Agent Under Fire's Vulkan renderer (texture packs)
    const { game, ...rest } = cmd;
    if (g.svc && g.svc.stdin.writable) g.svc.stdin.write(JSON.stringify(rest) + '\n');
}

// a new or removed .iso beside the launcher is looked at again, by each game's service that has none yet
function watchGames() {
    let timer = null;
    try {
        fs.watch(LAUNCHER_DIR, (_, name) => {
            if (!name || !/\.iso$/i.test(name)) return;
            clearTimeout(timer);
            timer = setTimeout(() => {
                for (const g of Object.values(GAMES)) if (!(g.state && g.state.game && g.state.game.ok)) command({ cmd: 'scan', game: g.id });
            }, 1500);
        });
    } catch { /* a folder that cannot be watched: the Scan again button */ }
    // the game's files put in assets/<id> beside the launcher (run from the repository: its assets):
    // that game's service looks again. A packaged launcher makes these folders, to show where they go
    const assets = app.isPackaged ? path.join(BASE_DIR, 'assets') : path.resolve(__dirname, '../../assets');
    let later = null;
    try {
        if (app.isPackaged && !inCheckout) for (const d of Object.keys(GAMES)) fs.mkdirSync(path.join(assets, d), { recursive: true });
        if (!fs.existsSync(assets)) return;
        fs.watch(assets, { recursive: WINDOWS || process.platform === 'darwin' }, () => {
            clearTimeout(later);
            later = setTimeout(() => {
                for (const g of Object.values(GAMES)) if (!(g.state && g.state.game && g.state.game.ok)) command({ cmd: 'scan', game: g.id });
            }, 2500);
        });
    } catch { /* the Scan again button */ }
}

function createWindow() {
    // taller than wide enough: the library's cards and the install panel below them without scrolling (within the screen)
    const area = screen.getPrimaryDisplay().workAreaSize;
    win = new BrowserWindow({
        width: Math.min(1280, area.width), height: Math.min(920, area.height), minWidth: 960, minHeight: 700,
        frame: false, backgroundColor: '#0e1219', show: false,
        title: '007 Remastered',
        icon: app.isPackaged && WINDOWS ? path.join(process.resourcesPath, 'icon.ico')
                                      : path.resolve(__dirname, WINDOWS ? '../icon.ico' : '../icon.png'),
        webPreferences: { preload: path.join(__dirname, 'preload.js'), contextIsolation: true, nodeIntegration: false, sandbox: true },
    });
    win.removeMenu();
    win.loadFile(path.join(__dirname, 'ui', 'index.html'));
    win.once('ready-to-show', () => win.show());
    // a test's pictures (not in a packaged launcher): NF_SHOT=<folder>, each page in turn
    if (process.env.NF_SHOT && !app.isPackaged) {
        win.webContents.on('console-message', e => console.log(`page: ${e.message} (${e.sourceId}:${e.lineNumber})`));
        win.webContents.once('did-finish-load', async () => {
            const wait = ms => new Promise(r => setTimeout(r, ms));
            await wait(2500);
            // a page as [game@]page[:settings tab], e.g. auf@settings:effects
            for (const page of (process.env.NF_SHOT_PAGES || 'home,settings,textures').split(',')) {
                const [g, rest] = page.includes('@') ? page.split('@') : [null, page];
                const [name, tab] = rest.split(':');
                if (g) { await win.webContents.executeJavaScript(`switchGame(${JSON.stringify(g)})`); await wait(600); }
                await win.webContents.executeJavaScript(`show(${JSON.stringify(name)});` + (tab ? `tab=${JSON.stringify(tab)};renderSettings();` : ''));
                await wait(900);
                const img = await win.webContents.capturePage();
                fs.writeFileSync(path.join(process.env.NF_SHOT, `launcher_${page.replace(/[:@]/g, '_')}.png`), img.toPNG());
            }
            app.quit();
        });
    }
    win.on('maximize', () => send('win', { maximized: true }));
    win.on('unmaximize', () => send('win', { maximized: false }));
    win.webContents.setWindowOpenHandler(({ url }) => { shell.openExternal(url); return { action: 'deny' }; });
}

// ---- the game's settings: settings.toml and graphics.toml in play\, beside the exe
// the player's disc image stays where it was chosen: the game is told its path instead of finding a copy in play/assets
function isoEnv(g) {
    const s = g.state && g.state.game;
    return s && s.ok && s.iso && s.path ? { NF_GAME_ISO: s.path } : {};
}
function playDir(g = G()) { return (g.state && g.state.play_dir) || path.join(g.dir, 'play'); }

function readToml(file) {
    try { return TOML.parse(fs.readFileSync(file, 'utf8')); } catch { return null; }
}
function writeToml(file, table, header) {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const tmp = file + '.launcher.tmp';
    fs.writeFileSync(tmp, (header ? header + '\n' : '') + TOML.stringify(table) + '\n');
    fs.renameSync(tmp, file);
}

// ---- laptop mode: the cheaper values of the settings the game has, the old ones kept to give back, and Windows told to
// run the game on the high-performance graphics card (a laptop's integrated one is the usual cause of a low frame rate)
const LAPTOP_FILE = () => path.join(app.getPath('userData'), 'laptop_mode.json');
const off = v => typeof v === 'number' ? 0 : typeof v === 'boolean' ? false : 'off';
const LAPTOP_SETTINGS = {
    render_percent: v => Math.min(Number(v) || 100, 70),
    fps_cap: v => (!v || v > 60 ? 60 : v),
    msaa: off, anisotropic_filtering: off, fxaa: off, smaa: off, temporal_aa: off, ambient_occlusion: off, bloom: off,
    light_shafts: off, atmospheric_fog: off, depth_of_field: off, motion_blur: off, world_textures: off,
    low_latency: off, hdr: off, film_grain: off, sharpen: off, ray_tracing: off, reflections: off,
};
const LAPTOP_GRAPHICS = {
    quality: () => 'low', quality_ao: off, quality_bloom: off, ray_tracing: off, rt_lighting: off, rt_gi: off,
    rt_volumetric: off, reflections: off, floor_reflections: off, motion_blur: off, depth_of_field: off,
    ambient_occlusion: off, bloom: off, materials: off, displacement: off, wall_displacement: off,
    soft_particles: off, contact_shadows: off, effect_lights: off, relief_high: off, taa: off, shaft_strength: off,
};
function readLaptop() { try { return JSON.parse(fs.readFileSync(LAPTOP_FILE(), 'utf8')); } catch { return {}; } }
function gpuPreference(g, on) {
    if (!WINDOWS) return Promise.resolve();
    const exe = path.join(playDir(g), g.exe + EXE);
    const key = 'HKCU\\Software\\Microsoft\\DirectX\\UserGpuPreferences';
    const args = on ? ['add', key, '/v', exe, '/t', 'REG_SZ', '/d', 'GpuPreference=2;', '/f'] : ['delete', key, '/v', exe, '/f'];
    return new Promise(resolve => execFile('reg', args, { windowsHide: true }, () => resolve()));
}
ipcMain.handle('laptop:get', async () => {
    const g = G();
    return { on: !!readLaptop()[g.id], running: await gameRunning(g) };
});
ipcMain.handle('laptop:set', async (_, on) => {
    const g = G();
    if (await gameRunning(g)) return { ok: false, message: 'The game is running: close it first, or it writes its own settings over these.' };
    const dir = playDir(g), all = readLaptop();
    const fileS = path.join(dir, 'settings.toml'), fileG = path.join(dir, 'graphics.toml');
    try {
        if (on) {
            const s = readToml(fileS);
            if (!s) return { ok: false, message: 'Start the game once first, so it writes its settings.' };
            const gr = readToml(fileG);
            const saved = { settings: {}, graphics: {} };
            for (const [key, fn] of Object.entries(LAPTOP_SETTINGS)) if (key in s) { saved.settings[key] = s[key]; s[key] = fn(s[key]); }
            if (gr) for (const [key, fn] of Object.entries(LAPTOP_GRAPHICS)) if (key in gr) { saved.graphics[key] = gr[key]; gr[key] = fn(gr[key]); }
            if (gr && 'preset' in gr) { saved.graphics.preset = gr.preset; gr.preset = ''; }  // "(Edited)", not a named look
            writeToml(fileS, s);
            if (gr) writeToml(fileG, gr, '# graphics styles (the game\'s Graphics Style settings; written by the launcher)');
            all[g.id] = saved;
        } else {
            const saved = all[g.id];
            if (saved) {
                const s = readToml(fileS), gr = readToml(fileG);
                // only a value still at laptop mode's is given back: what was changed since stays
                if (s) { for (const [k, v] of Object.entries(saved.settings || {})) if (LAPTOP_SETTINGS[k] && s[k] === LAPTOP_SETTINGS[k](v)) s[k] = v; writeToml(fileS, s); }
                if (gr) {
                    for (const [k, v] of Object.entries(saved.graphics || {})) if ((k === 'preset' && gr[k] === '') || (LAPTOP_GRAPHICS[k] && gr[k] === LAPTOP_GRAPHICS[k](v))) gr[k] = v;
                    writeToml(fileG, gr, '# graphics styles (the game\'s Graphics Style settings; written by the launcher)');
                }
            }
            delete all[g.id];
        }
        fs.writeFileSync(LAPTOP_FILE(), JSON.stringify(all, null, 1));
        await gpuPreference(g, on);
        return { ok: true, message: on ? 'Laptop mode is on. Start the game.' : 'Laptop mode is off; your settings are back.' };
    } catch (e) {
        return { ok: false, message: e.message };
    }
});

// the game in this launcher's play folder running (another copy elsewhere writes its own files)
function gameRunning(g = G()) {
    const GAME_EXES = g.exes;
    if (!WINDOWS) {
        // each process's executable, /proc/<pid>/exe (the player's own processes are readable)
        const dir = path.resolve(playDir(g));
        let found = false;
        try {
            for (const pid of fs.readdirSync('/proc')) {
                if (!/^\d+$/.test(pid)) continue;
                let exe;
                try { exe = fs.readlinkSync(`/proc/${pid}/exe`); } catch { continue; }
                if (GAME_EXES.includes(path.basename(exe)) && path.dirname(exe) === dir) { found = true; break; }
            }
        } catch { /* no /proc: not known, taken as not running */ }
        return Promise.resolve(found);
    }
    const script = "Get-CimInstance Win32_Process -Filter \"" + GAME_EXES.map(n => `Name='${n}.exe'`).join(' or ') +
        "\" | ForEach-Object { $_.ExecutablePath }";
    return new Promise(resolve => {
        execFile('powershell', ['-NoProfile', '-NonInteractive', '-Command', script], { windowsHide: true }, (err, out) => {
            if (err) return resolve(false);
            const dir = path.resolve(playDir(g)).toLowerCase();
            resolve(out.split(/\r?\n/).some(p => p.trim() && path.dirname(path.resolve(p.trim())).toLowerCase() === dir));
        });
    });
}

ipcMain.handle('settings:load', async () => {
    const dir = playDir();
    const s = readToml(path.join(dir, 'settings.toml'));
    const g = readToml(path.join(dir, 'graphics.toml'));
    return { settings: s || {}, graphics: g || {}, haveSettings: !!s, haveGraphics: !!g, dir, running: await gameRunning() };
});

// patch: { settings: {key: value}, graphics: {key: value} }, merged into what the files hold (the tables kept)
ipcMain.handle('settings:save', async (_, patch) => {
    if (await gameRunning()) return { ok: false, message: 'The game is running: close it first, or it writes its own settings over these.' };
    const dir = playDir();
    try {
        if (patch.settings && Object.keys(patch.settings).length) {
            const f = path.join(dir, 'settings.toml');
            writeToml(f, Object.assign(readToml(f) || {}, patch.settings));
        }
        if (patch.graphics && Object.keys(patch.graphics).length) {
            const f = path.join(dir, 'graphics.toml');
            writeToml(f, Object.assign(readToml(f) || {}, patch.graphics), '# graphics styles (the game\'s Graphics Style settings; written by the launcher)');
        }
        return { ok: true };
    } catch (e) {
        return { ok: false, message: e.message };
    }
});

// ---- the HD texture pack
function countPng(dir, filter, deep) {
    let n = 0;
    try {
        for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
            if (e.isDirectory() && deep) n += countPng(path.join(dir, e.name), filter, deep);
            else if (e.isFile() && /\.png$/i.test(e.name) && (!filter || filter(e.name))) n++;
        }
    } catch { /* none yet */ }
    return n;
}
// where a game keeps its saved textures and loads its HD pack from: the runtime's own (NightFire, Agent Under Fire:
// mods/textures/dump and mods/textures), or From Russia with Love's (textures/dumps and textures/replacement, any
// names, in subfolders). Everything or Nothing exports using the same layout as Agent Under Fire.
function textureDirs(g = G()) {
    const dir = playDir(g);
    if (g.textures === 'frwl') return { dump: path.join(dir, 'textures', 'dumps'), out: path.join(dir, 'textures', 'replacement'), deep: true };
    if (g.textures === 'pack' || g.textures === 'export') return { dump: path.join(dir, 'mods', 'textures', 'dump'), out: path.join(dir, 'mods', 'textures'), deep: false };
    return null;
}
// Agent Under Fire's package has no dxcompiler.dll, so its Vulkan renderer (the one that loads texture packs) cannot
// start and it falls back to Direct3D 12: NightFire's (its build makes it) is copied beside it. false when none is there
function ensureShaderCompiler(g) {
    if (!g || !g.needsDxc) return true;
    const dest = path.join(playDir(g), 'dxcompiler.dll');
    if (!WINDOWS || fs.existsSync(dest)) return true;
    const nf = GAMES.nightfire;
    for (const from of [playDir(nf), path.join(nf.dir, 'source', 'out', 'build', 'release')]) {
        const src = path.join(from, 'dxcompiler.dll');
        if (!fs.existsSync(src)) continue;
        try {
            fs.mkdirSync(path.dirname(dest), { recursive: true });
            fs.copyFileSync(src, dest);
            const dxil = path.join(from, 'dxil.dll');
            if (fs.existsSync(dxil) && !fs.existsSync(path.join(playDir(g), 'dxil.dll'))) fs.copyFileSync(dxil, path.join(playDir(g), 'dxil.dll'));
            return true;
        } catch { return false; }
    }
    return false;
}
// the pack maker: the game's own, else NightFire's (Agent Under Fire's builds none; hd_pack only reads mods/textures/dump
// and writes the pack beside it, the same in both games)
function hdPack(dir) {
    for (const d of [dir, playDir(GAMES.nightfire)]) {
        const exe = path.join(d, 'tools', 'hd_pack' + EXE);
        if (fs.existsSync(exe)) return exe;
    }
    return null;
}
ipcMain.handle('textures:info', async () => {
    const g = G(), dir = playDir(), t = textureDirs(g);
    if (!t) return { supported: false, game: fs.existsSync(path.join(dir, g.exe + EXE)) };
    const vulkan = ensureShaderCompiler(g);
    return {
        supported: true,
        kind: g.textures,
        dumped: countPng(t.dump, null, t.deep),
        pack: countPng(t.out, n => !/_(n|r)\.png$/i.test(n), t.deep),
        maps: t.deep ? 0 : countPng(t.out, n => /_n\.png$/i.test(n)),
        tool: !!hdPack(dir),
        canCollect: g.collect,
        discReady: !!(g.collectFromDisc && g.state?.game?.ok),
        folder: t.out,
        dumpFolder: t.dump,
        busyGame: pack?.game || collect?.game,
        running: pack?.game === g.id,
        collecting: collect?.game === g.id,
        stats: collect?.game === g.id ? collect.stats : null,
        game: fs.existsSync(path.join(dir, g.exe + EXE)),
        vulkan,  // Agent Under Fire: the shader compiler its Vulkan renderer needs is there
    };
});
ipcMain.handle('textures:run', async (_, o) => {
    if (pack || collect) return { ok: false, message: 'Another texture job is running.' };
    const dir = playDir(), exe = hdPack(dir), t = textureDirs();
    if (!t) return { ok: false, message: 'This game has no texture packs yet.' };
    if (!exe) return { ok: false, message: "The pack maker is not there yet: it comes with NightFire, so install NightFire first." };
    const args = ['--dir', dir, '--scale', String(o.scale === 2 ? 2 : 4), '--model', o.model === 'anime' ? 'anime' : 'x4plus'];
    if (G().textures === 'frwl') args.push('--in', t.dump, '--out', t.out);  // its own folders (a pack maker from 8dac96c on)
    if (o.pbr && G().id === 'nightfire') args.push('--pbr');  // the PBR maps are NightFire's materials'
    if (o.force) args.push('--force');
    const game = active;
    const child = spawn(exe, args, { cwd: dir, windowsHide: true });
    pack = child;
    pack.game = game;
    const out = line => send('pack', { line, game });
    readline.createInterface({ input: pack.stdout }).on('line', out);
    readline.createInterface({ input: pack.stderr }).on('line', out);
    child.once('close', code => {
        if (pack !== child) return;
        pack = null;
        // an older pack maker answers --in with its usage (exit 2)
        if (code === 2 && args.includes('--in')) out('This needs the newer pack maker: Update or Rebuild NightFire in the Library, then try again.');
        send('pack', { done: true, code, game });
    });
    child.once('error', e => { pack = null; send('pack', { done: true, code: -1, line: e.message, game }); });
    return { ok: true };
});
ipcMain.handle('textures:cancel', () => {
    if (pack?.game === active) pack.kill();
    if (collect?.game === active) collect.stop();
});

// NightFire has an in-game collector. The other titles read the disc in a dedicated worker.
ipcMain.handle('textures:collect', async () => {
    const g = G(), game = g.id, dir = playDir(g), t = textureDirs(g);
    if (!g.collect || !t) return { ok: false, message: 'Collection is unavailable for this game.' };
    if (await gameRunning(g)) return { ok: false, message: 'Close the game first.' };
    if (active !== game || collect || pack) return { ok: false, message: 'Another game or texture job is active.' };
    const exe = path.join(dir, g.exe + EXE);
    if (g.collectFromDisc ? !g.state?.game?.ok : !fs.existsSync(exe))
        return { ok: false, message: g.collectFromDisc ? 'Choose a supported Xbox disc first.' : 'Install the game first.' };
    const job = { game };
    function done(code, line) {
        if (collect !== job) return;
        collect = null;
        send('collect', { done: true, game, code, line, result: job.result, cancelled: job.cancelled });
    }
    try {
        if (game === 'nightfire') {
            const child = spawn(exe, [], { cwd: dir, env: { ...process.env, ...isoEnv(g), NF_COLLECT_TEXTURES: '1' }, windowsHide: false });
            job.stop = () => { job.cancelled = true; child.kill(); };
            child.once('error', e => done(-1, e.message));
            child.once('exit', code => done(code));
        } else {
            const stop = new Int32Array(new SharedArrayBuffer(4));
            const folder = app.isPackaged ? path.join(process.resourcesPath, 'app.asar.unpacked') : __dirname;
            const worker = new Worker(path.join(folder, 'collect.js'), { workerData: { game, dir, dump: t.dump, stop, iso: isoEnv(g).NF_GAME_ISO } });
            job.stop = () => { job.cancelled = true; Atomics.store(stop, 0, 1); };
            worker.on('message', ({ stats, result }) => {
                if (result) job.result = result;
                if (stats) { job.stats = stats; send('collect', { game, stats }); }
            });
            worker.once('error', e => done(-1, e.message));
            worker.once('exit', code => done(job.result ? code : -1));
        }
        collect = job;
        return { ok: true };
    } catch (e) { return { ok: false, message: e.message }; }
});

// ---- the rest
ipcMain.on('svc', (_, cmd) => command(cmd));
ipcMain.handle('svc:state', (_, id) => (GAMES[id] || G()).state);
// the game's picture from the player's own disc (the service writes the xbe's title image as <work folder>/cover.png),
// as a data URL for the library's card; null without one (the card keeps its drawn scene)
// ---- the server browser: the master server's list for the games it lists, and a game started
// to join one. Asked from here, not the page (its content policy keeps it to the launcher's own files)
const MASTER_GAMES = { nightfire: 'nightfire', auf: 'auf' };  // launcher id -> the master's
const DEFAULT_MASTER = 'https://masterserver.dankelsoft.dk/api.php';
// what the player typed: a full address, or just host[:port] (http:// and /api.php added): a friend's master is
// usually typed as 80.213.169.109:27787
function masterUrl(url) {
    let t = String(url || '').trim();
    if (!t) return DEFAULT_MASTER;
    if (!/^[a-z]+:\/\//i.test(t)) t = 'http://' + t;
    try {
        const u = new URL(t);
        if (!/^https?:$/.test(u.protocol)) return DEFAULT_MASTER;
        if (u.pathname === '/' || u.pathname === '') u.pathname = '/api.php';
        return u.toString();
    } catch { return DEFAULT_MASTER; }
}
async function askMaster(url, query) {
    const u = new URL(masterUrl(url));
    for (const [k, v] of Object.entries(query)) u.searchParams.set(k, String(v));
    try {
        const r = await fetch(u, { cache: 'no-store', signal: AbortSignal.timeout(9000) });
        const text = await r.text();
        try { return JSON.parse(text); } catch { return { ok: false, error: `the master answered ${r.status} without a list` }; }
    } catch (e) {
        return { ok: false, error: `the master server could not be reached (${e.name === 'TimeoutError' ? 'no answer' : e.message})` };
    }
}
ipcMain.handle('master:list', (_, url, id) => MASTER_GAMES[id] ? askMaster(url, { a: 'list', game: MASTER_GAMES[id] })
                                                               : { ok: false, unsupported: true });
// is this PC's server reachable from the internet: the master sends the game's own query to this address and port
ipcMain.handle('master:check', async (_, url, id, port) => {
    if (!MASTER_GAMES[id]) return { ok: false, unsupported: true };
    const r = await askMaster(url, { a: 'check', game: MASTER_GAMES[id], port });
    if (!r || r.error !== 'unknown action') return r;
    // an older master (no check): its announce probes the same way. A reachable server is then listed for its 90 s,
    // as the game's own announce would list it
    const a = await askMaster(url, { a: 'announce', game: MASTER_GAMES[id], port });
    const m = /no answer from ([\d.]+):/.exec(a && a.error || '');
    if (a && a.listed) return { ok: true, reachable: true, name: a.name, port, via: 'announce' };
    if (m) return { ok: true, reachable: false, ip: m[1], port, via: 'announce' };
    return a;
});
// NightFire games on this PC and the local network, found the way the game's own F1 search finds them (lan_play.cpp):
// its 12-byte "who hosts?" query ("NFL2", type 9) to UDP 27787 (and 47610, the port before) on loopback and every
// network's broadcast address; a hosting game answers "NFL2" type 10 with host[24] map[24] players pad port (64 bytes).
// Needs nothing from the internet or the master server, so a game hosted here always shows up here
function lanSearch(wait = 900) {
    return new Promise(resolve => {
        const found = new Map(), own = new Set(['127.0.0.1']), targets = new Set(['127.0.0.1', '255.255.255.255']);
        for (const list of Object.values(os.networkInterfaces()))
            for (const a of list || []) {
                if (a.family !== 'IPv4' && a.family !== 4) continue;
                own.add(a.address);
                if (a.internal || !a.netmask) continue;
                const ip = a.address.split('.').map(Number), mask = a.netmask.split('.').map(Number);
                targets.add(ip.map((b, i) => (b & mask[i]) | (~mask[i] & 255)).join('.'));
            }
        let s, closed = false;
        const finish = error => {
            if (closed) return;
            closed = true;
            try { s.close(); } catch { /* already closed */ }
            resolve({ ok: !error || found.size > 0, error, servers: [...found.values()] });
        };
        try { s = dgram.createSocket('udp4'); } catch (e) { return resolve({ ok: false, error: e.message, servers: [] }); }
        s.on('error', e => finish(e.message));
        s.on('message', (buf, from) => {
            if (buf.length < 64 || buf.toString('latin1', 0, 4) !== 'NFL2' || buf[4] !== 10) return;
            const text = at => { const b = buf.subarray(at, at + 24), z = b.indexOf(0); return b.toString('latin1', 0, z < 0 ? 24 : z); };
            const port = buf.readUInt16LE(62) || from.port, here = own.has(from.address);
            const key = (here ? 'this-pc' : from.address) + ':' + port;
            const old = found.get(key);
            // a game on this PC answers on loopback and on its network address: shown once, by the network address
            if (old && !(old.address === '127.0.0.1' && from.address !== '127.0.0.1')) return;
            found.set(key, { name: text(12), map: text(36), players: buf[60], address: from.address, port,
                             lan: true, here });
        });
        s.bind(0, () => {
            try { s.setBroadcast(true); } catch { /* loopback still asked */ }
            const q = Buffer.alloc(12);
            q.write('NFL2', 0, 'latin1');
            q[4] = 9;
            q.writeUInt32LE((Date.now() >>> 0), 8);
            for (const ip of targets) for (const port of [27787, 47610]) s.send(q, port, ip, () => {});
            setTimeout(() => finish(), wait);
        });
    });
}
ipcMain.handle('lan:search', (_, id) => id === 'nightfire' ? lanSearch() : { ok: true, servers: [], unsupported: true });
// ---- a master server on this PC (master.js): friends put this PC's address in their Master server field. Its
// settings and the launcher's own master address are kept in master.json in the launcher's data folder
const MASTER_FILE = () => path.join(app.getPath('userData'), 'master.json');
// the saved masters (the Servers page's list): the original first on a new install; a typed address is added to it
const ORIGINAL_MASTER = { name: 'Dankelsoft (original)', url: DEFAULT_MASTER };
const MAX_SAVED = 30;
function masterLabel(url) {
    try { const u = new URL(url); return u.port ? `${u.hostname}:${u.port}` : u.hostname; } catch { return String(url); }
}
function cleanSaved(list) {
    const out = [], seen = new Set();
    for (const e of Array.isArray(list) ? list : []) {
        if (!e || typeof e.url !== 'string' || !e.url.trim()) continue;
        const url = masterUrl(e.url);
        if (seen.has(url) || (url === DEFAULT_MASTER && !/dankelsoft/i.test(e.url))) continue;  // not a typo turned default
        seen.add(url);
        const name = String(e.name || '').replace(/[\x00-\x1f]/g, '').trim().slice(0, 40) || masterLabel(url);
        out.push({ name, url });
        if (out.length >= MAX_SAVED) break;
    }
    return out;
}
function masterPrefs() {
    let p = {};
    try { p = JSON.parse(fs.readFileSync(MASTER_FILE(), 'utf8')) || {}; } catch { /* first run */ }
    const port = parseInt(p.port, 10);
    return { host: !!p.host, port: port >= 1024 && port <= 65535 ? port : 27787, master: typeof p.master === 'string' ? p.master : '',
             saved: Array.isArray(p.saved) ? cleanSaved(p.saved) : [{ ...ORIGINAL_MASTER }],
             written: p.written && Array.isArray(p.written.list) ? p.written : null };  // what the game was last given
}
function saveMasterPrefs(p) {
    try { fs.mkdirSync(path.dirname(MASTER_FILE()), { recursive: true }); fs.writeFileSync(MASTER_FILE(), JSON.stringify(p, null, 1)); } catch { /* kept for this run */ }
}
let publicAddress = '', publicChecked = 0, hostedError = '', hostedTimer = null;
async function refreshPublicAddress(force) {
    if (!force && Date.now() - publicChecked < 10 * 60 * 1000) return publicAddress;
    publicChecked = Date.now();
    for (const url of ['https://api.ipify.org?format=json', 'https://api4.my-ip.io/v2/ip.json']) {
        try {
            const r = await fetch(url, { cache: 'no-store', signal: AbortSignal.timeout(6000) });
            const ip = (await r.json()).ip;
            if (/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) { publicAddress = ip; break; }
        } catch { /* the next one */ }
    }
    return publicAddress;
}
function lanAddress() {
    for (const list of Object.values(os.networkInterfaces()))
        for (const a of list || [])
            if ((a.family === 'IPv4' || a.family === 4) && !a.internal && !/^169\.254\./.test(a.address)) return a.address;
    return '';
}
const hostedMaster = createMaster({
    publicIp: () => publicAddress,
});
// NightFire's own master address (settings.toml master_url): this PC's master while it runs one (the game's
// "List my host" then lists it here), else the launcher's master field, so the game's online list shows the same.
// Not while the game runs (it writes its settings over these): the next change or start of the launcher does it
// The saved masters go to the game too (settings.toml master_servers, "name|address": its server browser chooses,
// adds, edits and removes them); what the game changed there is taken back first (its list or choice no longer the
// one the launcher last wrote)
const gameMasters = p => p.saved.map(e => e.name + '|' + e.url);
function importGameMasters() {
    const g = GAMES.nightfire;
    if (!g) return;
    const t = readToml(path.join(playDir(g), 'settings.toml'));
    const p = masterPrefs();
    if (!t || !p.written) return;
    const list = Array.isArray(t.master_servers) ? t.master_servers.filter(e => typeof e === 'string' && e.includes('|')) : null;
    const now = JSON.stringify({ list: list || p.written.list, master: t.master_url });
    if (now === JSON.stringify({ list: p.written.list, master: p.written.master })) return;  // as the launcher left it
    if (list) p.saved = cleanSaved(list.map(e => ({ name: e.slice(0, e.indexOf('|')), url: e.slice(e.indexOf('|') + 1) })));
    if (typeof t.master_url === 'string' && t.master_url !== p.written.master && !/127\.0\.0\.1/.test(t.master_url)) {
        const chosen = masterUrl(t.master_url);
        p.master = chosen === DEFAULT_MASTER ? '' : chosen;
    }
    p.written = { list: list || p.written.list, master: t.master_url };
    saveMasterPrefs(p);
}
async function syncGameMaster() {
    importGameMasters();
    const g = GAMES.nightfire, p = masterPrefs();
    if (!g) return '';
    const want = p.host && hostedMaster.running() ? `http://127.0.0.1:${p.port}/api.php` : masterUrl(p.master);
    const list = gameMasters(p);
    const f = path.join(playDir(g), 'settings.toml'), t = readToml(f);
    if (!t) return '';
    const same = t.master_url === want && JSON.stringify(t.master_servers || []) === JSON.stringify(list);
    if (!same) {
        if (await gameRunning(g)) return 'NightFire is running: its master address is set the next time it is closed and this is changed.';
        try { writeToml(f, Object.assign(t, { master_url: want, master_servers: list })); } catch (e) { return e.message; }
    }
    p.written = { list, master: want };
    saveMasterPrefs(p);
    return '';
}
async function hostedTick() {
    if (!hostedMaster.running()) return;
    await refreshPublicAddress();
    try {
        const r = await lanSearch(700);
        hostedMaster.listLocal('nightfire', (r.servers || []).filter(s => s.here));
    } catch { /* the next tick */ }
}
async function setHosting(on) {
    const p = masterPrefs();
    hostedError = '';
    if (on && !hostedMaster.running()) {
        const r = await hostedMaster.start(p.port);
        if (!r.ok) { hostedError = r.error; on = false; }
    }
    if (!on) hostedMaster.stop();
    clearInterval(hostedTimer);
    hostedTimer = on ? setInterval(hostedTick, 15000) : null;
    if (on) { await refreshPublicAddress(true); hostedTick(); }
    return on;
}
async function hostingState(note) {
    const p = masterPrefs(), running = hostedMaster.running();
    return { host: p.host, running, port: p.port, error: hostedError, note: note || '',
             publicIp: publicAddress, lanIp: lanAddress(), master: p.master || DEFAULT_MASTER,
             share: running && publicAddress ? `${publicAddress}:${p.port}` : '',
             listed: running ? hostedMaster.list().map(s => ({ game: s.game, name: s.name, address: s.ip, port: s.port, players: s.players })) : [] };
}
ipcMain.handle('hostmaster:state', () => hostingState());
ipcMain.handle('hostmaster:set', async (_, host, port) => {
    const p = masterPrefs();
    const n = parseInt(port, 10);
    if (n >= 1024 && n <= 65535 && n !== p.port) { if (hostedMaster.running()) hostedMaster.stop(); p.port = n; }
    p.host = !!host;
    saveMasterPrefs(p);
    p.host = await setHosting(p.host);
    if (!p.host) { const q = masterPrefs(); q.host = false; saveMasterPrefs(q); }
    return hostingState(await syncGameMaster());
});
// the launcher's master address (the Servers page's choice, remembered as the last used), also given to the game. A
// new address is added to the saved list (name: its host and port, renamed in Manage)
ipcMain.handle('master:setting', async (_, url) => {
    importGameMasters();
    const p = masterPrefs();
    let note = '';
    if (typeof url === 'string') {
        const chosen = url.trim() ? masterUrl(url) : DEFAULT_MASTER;
        p.master = chosen === DEFAULT_MASTER ? '' : chosen;
        if (url.trim() && !p.saved.some(e => e.url === chosen)) {
            if (p.saved.length >= MAX_SAVED) p.saved.pop();
            p.saved.push({ name: chosen === DEFAULT_MASTER ? ORIGINAL_MASTER.name : masterLabel(chosen), url: chosen });
        }
        saveMasterPrefs(p);
        note = await syncGameMaster();
    }
    return { master: p.master || DEFAULT_MASTER, saved: p.saved, original: ORIGINAL_MASTER, note };
});
// the saved list as edited in Manage (names, addresses, order, removals); the current choice is kept
ipcMain.handle('master:saved', async (_, list) => {
    importGameMasters();
    const p = masterPrefs();
    p.saved = cleanSaved(list);
    saveMasterPrefs(p);
    const note = await syncGameMaster();
    return { master: p.master || DEFAULT_MASTER, saved: p.saved, original: ORIGINAL_MASTER, note };
});
// is a master answering (Manage's status for each): its games and server counts
ipcMain.handle('master:ping', async (_, url) => {
    const t = Date.now();
    const r = await askMaster(url, { a: 'games' });
    if (!r || !r.ok || !Array.isArray(r.games)) return { ok: false, error: (r && r.error) || 'no answer' };
    return { ok: true, ms: Date.now() - t, servers: r.games.reduce((n, g) => n + (g.servers || 0), 0),
             nightfire: (r.games.find(g => g.id === 'nightfire') || {}).servers || 0 };
});
ipcMain.handle('master:open', (_, url) => shell.openExternal(masterUrl(url).replace(/api\.php.*$/, '')));
// the game started to join address:port: NightFire takes NF_JOIN (joined from its menus as F1's Join by IP does),
// Agent Under Fire XBE_NETPLAY (its network play joins at the start); a NightFire story co-op lobby is joined as the lobby
// it is (NF_JOIN_COOP)
ipcMain.handle('game:join', (_, id, address, port, coop) => {
    const g = GAMES[id];
    if (!g || !MASTER_GAMES[id]) return { ok: false, message: 'This game has no online play here.' };
    if (!/^(\d{1,3}\.){3}\d{1,3}$/.test(address) || !(port > 0 && port < 65536)) return { ok: false, message: 'Not an IPv4 address and port.' };
    const dir = playDir(g), exe = path.join(dir, g.exe + EXE);
    if (!g.state || !g.state.built || !fs.existsSync(exe)) return { ok: false, message: 'Install the game first (Library).' };
    if (g.state.update) return { ok: false, message: 'A new version is ready. Update the game first (Library).' };
    ensureShaderCompiler(g);
    const env = { ...process.env, ...isoEnv(g) };
    if (id === 'nightfire') {
        env.NF_JOIN = `${address}:${port}`;
        if (coop) env.NF_JOIN_COOP = '1';
    } else env.XBE_NETPLAY = `${address}:${port}`;
    try {
        spawn(exe, [], { cwd: dir, env, detached: true, stdio: 'ignore', windowsHide: false }).unref();
    } catch (e) { return { ok: false, message: e.message }; }
    return { ok: true };
});

ipcMain.handle('game:cover', (_, id) => {
    const g = GAMES[id], file = g && g.state && g.state.cover;
    try { return file ? 'data:image/png;base64,' + fs.readFileSync(file).toString('base64') : null; } catch { return null; }
});
ipcMain.handle('game:set', (_, id) => { if (GAMES[id]) active = id; return { missing: !!G().missing }; });
ipcMain.handle('paths', () => ({ launcher: LAUNCHER_DIR, root: G().dir, platform: process.platform }));
ipcMain.handle('portable:state', () => ({ on: PORTABLE, dir: PORTABLE_DIR, legacy: DEFAULT_DATA_DIR }));
ipcMain.handle('portable:make', () => {
    if (PORTABLE) return { ok: true };
    const staging = PORTABLE_DIR + '.new';
    try {
        fs.rmSync(staging, { recursive: true, force: true });
        fs.mkdirSync(staging, { recursive: true });
        // the window's own state and update choice; the games' settings are already beside the launcher
        for (const name of ['Preferences', 'Local Storage', 'Session Storage']) {
            const from = path.join(DEFAULT_DATA_DIR, name);
            if (fs.existsSync(from)) fs.cpSync(from, path.join(staging, name), { recursive: true });
        }
        fs.renameSync(staging, PORTABLE_DIR);
        setTimeout(() => { app.relaunch(); app.quit(); }, 100);
        return { ok: true };
    } catch (e) {
        try { fs.rmSync(staging, { recursive: true, force: true }); } catch {}
        return { ok: false, message: String(e.message || e) };
    }
});

// a newer launcher: the latest release on GitHub, else the mirror's latest.json; null when this one is the newest or
// neither answers
const RELEASES = 'https://github.com/alerion921/007-remastered-launcher/releases/latest';
function newer(a, b) {  // a > b, versions like 1.5.1 (a leading v and a -suffix ignored)
    const p = v => String(v).replace(/^v/, '').split('-')[0].split('.').map(n => parseInt(n, 10) || 0);
    const x = p(a), y = p(b);
    for (let i = 0; i < Math.max(x.length, y.length); i++) if ((x[i] || 0) !== (y[i] || 0)) return (x[i] || 0) > (y[i] || 0);
    return false;
}
async function latestRelease() {
    const tries = [
        ['https://api.github.com/repos/alerion921/007-remastered-launcher/releases/latest',
         j => ({ version: j.tag_name, url: j.html_url, assets: (j.assets || []).map(a => ({ name: a.name, url: a.browser_download_url, size: a.size })) })],
        ['https://mirror.dankelsoft.dk/latest.json', j => ({ version: j.version, url: j.url || RELEASES })],
    ];
    for (const [url, pick] of tries) {
        try {
            const r = await fetch(url, { headers: { 'User-Agent': 'NightFireLauncher' }, signal: AbortSignal.timeout(8000) });
            if (r.ok) return pick(await r.json());
        } catch (e) { /* the next source */ }
    }
    return null;
}
let latestFound = null;  // the newer release launcher:update found, for launcher:install
// the file this launcher runs from, which an update replaces: the portable exe (not its unpacked copy) or the AppImage
const SELF = process.env.PORTABLE_EXECUTABLE_FILE || process.env.APPIMAGE || null;
// the release's launcher for this system: the portable exe, the AppImage (named 007Remastered.* from 1.5.15, before
// that NightFireLauncher.*)
function launcherAsset(assets) {
    const want = WINDOWS ? /\.exe$/i : process.platform === 'linux' ? /x86_64\.AppImage$/i : null;
    if (!want) return null;
    const all = (assets || []).filter(a => want.test(a.name));
    // 007Remastered.* first: a release may also carry the ImGui launcher (CI's NightFireLauncher.exe), not this one
    return all.find(a => /^007Remastered/i.test(a.name)) || all.find(a => /^NightFireLauncher/i.test(a.name)) || null;
}
ipcMain.handle('launcher:update', async () => {
    const latest = await latestRelease();
    if (!latest || !latest.version || !newer(latest.version, app.getVersion())) return null;
    latestFound = latest;
    return { version: String(latest.version).replace(/^v/, ''), url: latest.url || RELEASES, current: app.getVersion(),
             installable: !!(app.isPackaged && SELF && launcherAsset(latest.assets)) };
});
// the newer launcher downloaded beside this one (GitHub, else the mirror's copy of the same file) and put in its place:
// Windows cannot replace a running exe, so a small script waits for this one to close, moves the new one in and starts
// it; Linux replaces the AppImage at once and starts the new one
ipcMain.handle('launcher:install', async () => {
    const asset = latestFound && launcherAsset(latestFound.assets);
    if (!app.isPackaged || !SELF || !asset) return { ok: false, message: 'Download the new launcher from the release page.' };
    const dir = path.dirname(SELF), tmp = path.join(dir, asset.name + '.download');
    const target = path.join(dir, asset.name);
    let done = 0;
    const get = async url => {
        const r = await fetch(url, { headers: { 'User-Agent': '007Remastered' }, signal: AbortSignal.timeout(15 * 60000) });
        if (!r.ok || !r.body) throw new Error(`HTTP ${r.status}`);
        const total = Number(r.headers.get('content-length')) || asset.size || 0;
        const out = fs.createWriteStream(tmp);
        done = 0;
        for await (const chunk of r.body) {
            done += chunk.length;
            if (!out.write(chunk)) await new Promise(res => out.once('drain', res));
            send('update', { fraction: total ? done / total : -1, done, total });
        }
        await new Promise((res, rej) => out.end(err => err ? rej(err) : res()));
        if (asset.size && fs.statSync(tmp).size !== asset.size) throw new Error('the download is incomplete');
    };
    try {
        try { await get(asset.url); }
        catch (e) { await get(asset.url.replace('https://github.com/', 'https://mirror.dankelsoft.dk/github.com/')); }
    } catch (e) {
        try { fs.unlinkSync(tmp); } catch {}
        return { ok: false, message: `The download failed (${e.message}).` };
    }
    if (WINDOWS) {
        const script = path.join(app.getPath('temp'), '007remastered-update.cmd');
        const q = s => `"${s}"`;
        fs.writeFileSync(script, [
            '@echo off',
            `:wait`,
            `tasklist /fi "PID eq ${process.pid}" | find "${process.pid}" >nul && (timeout /t 1 /nobreak >nul & goto wait)`,
            // the old exe goes when the new one has another name (NightFireLauncher.exe -> 007Remastered.exe)
            path.resolve(SELF).toLowerCase() !== path.resolve(target).toLowerCase() ? `del /f /q ${q(SELF)}` : 'rem same name',
            `move /y ${q(tmp)} ${q(target)} >nul`,
            `start "" ${q(target)}`,
            '(goto) 2>nul & del "%~f0"',
        ].join('\r\n'));
        spawn('cmd.exe', ['/c', script], { detached: true, stdio: 'ignore', windowsHide: true }).unref();
    } else {
        fs.chmodSync(tmp, 0o755);
        fs.renameSync(tmp, target);
        if (path.resolve(SELF) !== path.resolve(target)) { try { fs.unlinkSync(SELF); } catch {} }
        spawn(target, [], { detached: true, stdio: 'ignore' }).unref();
    }
    setTimeout(() => app.quit(), 300);
    return { ok: true };
});
ipcMain.on('win', (_, what) => {
    if (!win) return;
    if (what === 'min') win.minimize();
    else if (what === 'max') win.isMaximized() ? win.unmaximize() : win.maximize();
    else if (what === 'close') win.close();
});
ipcMain.handle('pick', async (_, kind) => {
    const r = await dialog.showOpenDialog(win, kind === 'iso'
        ? { title: "Choose the game's disc image", properties: ['openFile'], filters: [{ name: 'Xbox disc image', extensions: ['iso'] }, { name: 'default.xbe', extensions: ['xbe'] }] }
        : { title: kind === 'music' ? 'Choose a folder of your music' : "Choose the folder with the game's files", properties: ['openDirectory'] });
    return r.canceled ? null : r.filePaths[0];
});
ipcMain.on('open', (_, target) => {
    if (/^https?:\/\//.test(target)) shell.openExternal(target);
    else shell.openPath(target);
});

app.whenReady().then(() => {
    createWindow();
    if (masterPrefs().host) setHosting(true).then(on => { if (!on) { const p = masterPrefs(); p.host = false; saveMasterPrefs(p); } });
    else syncGameMaster().catch(() => {});
    for (const g of Object.values(GAMES)) startService(g);
    watchGames();
    if (inCheckout) mainLog(`started from the checkout ${BASE_DIR}: NightFire's source from ${bundlesDir(GAMES.nightfire)}`);
    if (inCheckout) {
        // the folder's newest commits as the games' update: the services asked again whenever the bundles were made
        // again (not while one is busy: on the next turn)
        let pending = false;
        const others = new Set();  // the other games whose copies changed (refreshVendoredBundles), not yet asked
        let turning = false;
        const turn = async () => {
            if (turning) return;
            turning = true;
            try { await turnOnce(); } finally { turning = false; }
        };
        const turnOnce = async () => {
            pending = (await refreshCheckoutBundles()) || pending;
            for (const id of await refreshVendoredBundles()) others.add(id);
            for (const id of [...others]) {
                const g = GAMES[id];
                if (!g || !g.svc || !g.svc.stdin.writable) { others.delete(id); continue; }
                if (g.state && g.state.busy) continue;
                g.svc.stdin.write(JSON.stringify({ cmd: 'check_update' }) + '\n');
                mainLog('asked to check for its update: ' + id);
                others.delete(id);
            }
            if (!pending) return;
            const games = Object.values(GAMES).filter(g => g.source === 'source' && g.svc && g.svc.stdin.writable);
            if (games.some(g => g.state && g.state.busy)) return;
            for (const g of games) g.svc.stdin.write(JSON.stringify({ cmd: 'check_update' }) + '\n');
            mainLog('the games asked to check for their update: ' + games.map(g => g.id).join(', '));
            pending = false;
        };
        setTimeout(turn, 3000);
        setInterval(turn, 30000);
        app.on('browser-window-focus', () => turn());  // changes made while the launcher was in the background
    }
});
app.on('before-quit', () => {
    app.isQuitting = true;
    collect?.stop();
    hostedMaster.stop();
    for (const g of Object.values(GAMES)) if (g.svc) { command({ cmd: 'quit', game: g.id }); g.svc.stdin.end(); }
});
app.on('window-all-closed', () => app.quit());
