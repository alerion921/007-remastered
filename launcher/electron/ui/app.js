// The launcher's page: the shown game's service state drawn (main.js forwards each game's <short>LauncherService JSON
// lines, tagged with the game), the settings editor (schema.js, schema_auf.js, schema_eon.js, schema_frwl.js), the texture pack and the log
const $ = id => document.getElementById(id);
const GAME_INFO = {
    nightfire: { title: 'NightFire', schema: () => SCHEMA },
    auf: { title: 'Agent Under Fire', schema: () => SCHEMA_AUF },
    eon: { title: 'Everything or Nothing', schema: () => SCHEMA_EON },
    frwl: { title: 'From Russia with Love', schema: () => SCHEMA_FRWL },
    rogueagent: { title: 'GoldenEye: Rogue Agent', schema: () => SCHEMA_ROGUEAGENT },
};
let game = 'nightfire'; // the game tab shown
const SS = {};          // each game's service's last state
const LOGS = {};        // each game's log
const checkedUpdate = {};
let S = null;           // the shown game's state
const schema = () => GAME_INFO[game].schema();
const nightfire = () => game === 'nightfire';

function toast(text) {
    const t = $('toast');
    t.textContent = text;
    t.classList.add('show');
    clearTimeout(toast.timer);
    toast.timer = setTimeout(() => t.classList.remove('show'), 3200);
}
function mb(bytes) {
    if (!bytes) return '0 MB';
    return bytes >= 1e9 ? (bytes / 1073741824).toFixed(1) + ' GB' : Math.round(bytes / 1048576) + ' MB';
}
function setMsg(el, text, ok) {
    el.textContent = text || '';
    el.className = 'msg' + (text ? (ok ? ' ok' : ' bad') : '');
}

// ---- the window
document.querySelectorAll('[data-win]').forEach(b => b.onclick = () => nf.window(b.dataset.win));
document.querySelectorAll('#nav > button').forEach(b => b.onclick = () => show(b.dataset.page));
function show(page) {
    document.querySelectorAll('#nav > button').forEach(b => b.classList.toggle('active', b.dataset.page === page));
    document.querySelectorAll('.page').forEach(p => p.classList.toggle('active', p.id === 'page-' + page));
    if (page === 'settings') loadSettings();
    if (page === 'textures') loadTextures();
    if (page === 'laptop') loadLaptop();
    if (page === 'servers') { if (SRV_GAMES[game]) srvGame = game; loadServers(); }
}

// All the services work independently. Keep their cards current even when another game is selected.
const cards = document.querySelectorAll('#gametabs button');
for (const card of cards) {
    const id = card.dataset.game;
    card.innerHTML = scene(id) +
        '<span class="chosen" aria-hidden="true">✓</span>' +
        '<span class="caption"><strong></strong><span class="availability"></span></span>';
    card.querySelector('strong').textContent = GAME_INFO[id].title;
    card.onclick = () => switchGame(id);
}
// the disc's own picture (its title image, read from the player's copy by the service) in place of the drawn scene:
// blurred to fill the card behind it, and whole in the middle. Nothing of the game is shipped with the launcher
const coverOf = {};
async function updateCover(card, id) {
    const path = SS[id]?.game?.ok ? SS[id].cover || '' : '';
    if (coverOf[id] === path) return;
    coverOf[id] = path;
    const url = path ? await nf.cover(id) : null;
    card.querySelector('.cover')?.remove();
    card.classList.toggle('has-cover', !!url);
    if (!url) return;
    const box = document.createElement('div');
    box.className = 'cover';
    box.setAttribute('aria-hidden', 'true');
    for (const cls of ['cover-bg', 'cover-front']) {
        const img = document.createElement('img');
        img.className = cls;
        img.src = url;
        img.alt = '';
        box.append(img);
    }
    card.prepend(box);
}
function renderLibrary() {
    let installed = 0;
    for (const card of cards) {
        const id = card.dataset.game, s = SS[id];
        if (s?.built) installed++;
        card.classList.toggle('on', game === id);
        card.classList.toggle('ready', !!s?.built && !!s.game?.ok);
        card.setAttribute('aria-pressed', String(game === id));
        updateCover(card, id);
        card.querySelector('.availability').textContent = !s ? 'Checking…'
            : s.busy && s.job === 'build' ? 'Building…' : !s.game?.ok ? 'Game files needed'
            : s.built ? (s.update ? 'Update available' : 'Installed') : 'Ready to install';
    }
    $('library-status').textContent = installed + ' of ' + cards.length + ' installed';
    $('selected-title').textContent = $('hero-title').textContent = GAME_INFO[game].title;
}
renderLibrary();

// ---- the service
const logEl = $('log');
function log(line, id = game) {
    LOGS[id] = ((LOGS[id] || '') + line + '\n').slice(-400000);
    if (id !== game) return;
    logEl.textContent += line + '\n';
    if (logEl.textContent.length > 400000) logEl.textContent = logEl.textContent.slice(-300000);
    logEl.scrollTop = logEl.scrollHeight;
}
nf.onService(ev => {
    const id = ev.from || 'nightfire';  // ev.game is the service's disc status
    if (ev.ev === 'notice') { toast(ev.message); return; }  // the launcher's own (main.js)
    if (ev.ev === 'state') { SS[id] = ev; renderLibrary(); }
    if (ev.ev === 'state' && !checkedUpdate[id]) { checkedUpdate[id] = true; nf.command({ cmd: 'check_update', game: id }); }
    if (id !== game) {  // the other tab's: kept for when it is shown
        if (ev.ev === 'log') log(ev.line, id);
        else if (ev.ev === 'error') log('error: ' + ev.message, id);
        return;
    }
    if (ev.ev === 'state') {
        S = ev;
        render();
    } else if (ev.ev === 'status') {
        $('progress').hidden = false;
        $('step').textContent = ev.step || 'Working…';
        $('detail').textContent = ev.detail || '';
        const fill = $('bar-fill');
        fill.classList.toggle('indet', !(ev.fraction >= 0));
        if (ev.fraction >= 0) fill.style.width = (ev.fraction * 100).toFixed(1) + '%';
    } else if (ev.ev === 'log') {
        log(ev.line);
    } else if (ev.ev === 'done') {
        if (ev.job === 'play') {
            if (ev.ok) toast('Starting the game…');
            else setMsg($('build-msg'), ev.message, false);
        } else if (ev.job === 'music') {
            setMsg($('music-msg'), ev.message, ev.ok);
        } else if (ev.job === 'build' || ev.job === 'remove_build' || ev.job === 'start_over' || ev.job === 'install_requirements') {
            setMsg($('build-msg'), ev.message, ev.ok);
            if (ev.ok && ev.job === 'build') toast('The game is built. Press Play.');
        }
    } else if (ev.ev === 'error') {
        setMsg($('build-msg'), ev.message, false);
        log('error: ' + ev.message);
    }
});

function render() {
    if (!S) return;
    $('update-ready').hidden = !S.update;
    $('nav-music').hidden = !S.music;
    const g = S.game || {};
    const line = $('game-line');
    line.className = 'status-line ' + (g.ok ? 'ok' : 'bad');
    line.innerHTML = '<span class="dot"></span>';
    line.append(g.ok ? `${g.release} disc image found` : 'No game yet');
    $('game-path').textContent = g.ok ? g.path : (g.error || '');

    const busy = S.busy, building = busy && S.job === 'build';
    $('build-title').textContent = !S.built ? 'Install' : S.update ? 'Update ready' : 'Installed';
    const info = $('build-info');
    if (!S.built) {
        info.innerHTML = '';
        info.append(game === 'rogueagent'
            ? 'Experimental native Xbox build for the European English, Italian, Dutch and Swedish disc. The first build compiles your own copy locally. You can collect textures as soon as the launcher recognizes your disc.'
            : game === 'frwl'
            ? (S.os !== 'windows' ? 'From Russia with Love is a Windows game: there is no build of it for this system.'
               : `Installs TGP482's 007FRWL-XBERecomp release (about 70 MB, from its GitHub page) and links your disc to it.
               The game builds its code for this PC at its first start (once, a few minutes). This drive has ${mb(S.free_bytes)} free.`)
            : S.os !== 'windows'
            ? `The game is built on this PC from your disc with your system's compilers (the launcher says which packages
            to install if any are missing) and takes 10 to 60 minutes. Needs about 3 GB free; this drive has ${mb(S.free_bytes)}.`
            : `The game is built on this PC from your disc. The first time this downloads about 1.4 GB of build tools
            (nothing is installed in Windows) and takes 30 to 90 minutes. Needs about 3 GB free; this drive has ${mb(S.free_bytes)}.`);
        info.className = 'muted';
    } else {
        info.textContent = S.update ? 'A new version of the game is ready to build. Your saves and settings are kept.'
                                    : 'Ready to play.';
        info.className = S.update ? '' : 'msg ok';
    }
    if (S.path_too_long) setMsg($('build-msg'), S.path_message, false);
    $('license-row').hidden = S.built || !S.license_url;  // Linux: nothing of Microsoft's is fetched
    $('license').checked = S.agreed || $('license').checked;
    $('license').disabled = busy;
    const canBuild = g.ok && (S.built || $('license').checked) && !S.path_too_long && !busy;
    const bb = $('btn-build');
    // the big INSTALL button installs; this one only updates (or rebuilds) an installed game
    bb.textContent = S.update ? 'Update' : 'Rebuild';
    bb.disabled = !canBuild;
    bb.hidden = building || !S.built;
    $('btn-stop').hidden = !building;
    $('progress').hidden = !busy || S.job === 'check_update';
    const clean = $('btn-clean');
    clean.hidden = !S.built || !S.build_bytes || busy;
    clean.textContent = `Remove build files (${mb(S.build_bytes)})`;
    $('btn-startover').hidden = busy;
    $('btn-reqs').hidden = busy || !S.install_command;  // Linux: the build packages it found missing
    $('btn-pick').disabled = $('btn-scan').disabled = busy;

    const play = $('btn-play');
    $('play-label').textContent = S.built ? 'Play' : 'Install';
    // an installed game with a newer build waiting is not played until it is updated
    const outdated = S.built && S.update;
    play.disabled = busy || !g.ok || (!S.built && !canBuild) || outdated;
    const assetsDir = game;
    $('play-hint').textContent = !g.ok ? `Put your .iso beside the launcher, or the game's files in assets\\${assetsDir}.`
        : outdated ? 'A new version is ready. Press Update to play.'
        : building ? 'Building…' : !S.built ? ($('license').checked ? 'Builds the game, then it is ready to play.' : 'Accept the license terms to install.')
        : nightfire() ? 'Host or join from the Multiplayer menu in the game.'
        : game === 'rogueagent' ? 'Experimental Xbox port. Press F1 for settings.'
        : game === 'frwl' ? 'The first start builds the game for this PC (once). F10 opens the settings.' : 'Press F1 in the game to open settings.';
    $('btn-folder').disabled = $('btn-logs').disabled = !S.built;

    const rb = $('release-banner');
    rb.hidden = !S.release;
    if (S.release) {
        rb.innerHTML = '';
        rb.append(`Version ${S.release.tag} is out (this launcher is ${S.version}). `);
        const a = document.createElement('a');
        a.href = '#'; a.textContent = 'Download it';
        a.onclick = e => { e.preventDefault(); nf.open(S.release.page); };
        rb.append(a);
    }
    $('music-dir').textContent = S.music_dir ? 'Your music: ' + S.music_dir : '';
    $('btn-music-again').hidden = !S.music_dir;
    $('btn-music').disabled = $('btn-music-again').disabled = busy;
}

function build() {
    setMsg($('build-msg'), '');
    if (!S.built && !S.agreed) nf.command({ cmd: 'agree' });
    nf.command({ cmd: 'build' });
}
$('license').onchange = render;
$('license-link').onclick = e => { e.preventDefault(); nf.open(S ? S.license_url : 'https://go.microsoft.com/fwlink/?LinkId=2179911'); };
$('btn-build').onclick = build;
$('btn-stop').onclick = () => nf.command({ cmd: 'cancel' });
$('btn-clean').onclick = () => nf.command({ cmd: 'remove_build' });
$('btn-reqs').onclick = () => nf.command({ cmd: 'install_requirements' });
$('btn-startover').onclick = () => {
    if (confirm('Start over? This removes the installed game, the downloaded source and its build (not the build tools, your disc image, your saves, settings or HD textures). Then press Install.'))
        nf.command({ cmd: 'start_over' });
};
$('btn-scan').onclick = () => nf.command({ cmd: 'scan' });
$('btn-pick').onclick = async () => { const p = await nf.pick('iso'); if (p) nf.command({ cmd: 'set_game', path: p }); };
$('btn-play').onclick = () => { if (S.built) { setMsg($('build-msg'), ''); nf.command({ cmd: 'play' }); } else build(); };
$('btn-folder').onclick = () => nf.open(S.play_dir);
// (the service's own separator: Linux and macOS paths have no backslashes)
const sub = (dir, name) => dir + (String(dir).includes('\\') ? '\\' : '/') + name;
$('btn-logs').onclick = () => nf.open(sub(S.play_dir, 'logs'));
$('btn-launcher-log').onclick = () => S && nf.open(sub(S.root, 'launcher.log'));
$('btn-music').onclick = async () => { const p = await nf.pick('music'); if (p) { setMsg($('music-msg'), 'Converting…', true); nf.command({ cmd: 'music', path: p }); } };
$('btn-music-again').onclick = () => { setMsg($('music-msg'), 'Converting…', true); nf.command({ cmd: 'music', path: S.music_dir }); };

// ---- settings
let files = null;       // what settings:load read
let edits = { s: {}, g: {} };
let tab = SCHEMA[0].id;

function value(f, key) {
    if (key in edits[f]) return edits[f][key];
    const table = f === 's' ? files.settings : files.graphics;
    return table[key];
}
function itemValue(it) {
    if (it.key === 'resolution') {
        const w = value('s', 'width') || 0, h = value('s', 'height') || 0;
        return `${w}x${h}`;
    }
    const v = value(it.f, it.key);
    // a choice since removed reads as the one the game takes it for (it.alias: old value -> today's)
    if (it.alias && v in it.alias) return it.alias[v];
    return v === undefined ? it.def : v;
}
function graphicsNow() {
    const out = {};
    for (const p of schema()) for (const gr of p.groups) for (const it of gr.items) if (it.f === 'g') out[it.key] = itemValue(it);
    return out;
}
function find(f, key) {
    for (const p of schema()) for (const gr of p.groups) for (const it of gr.items) if (it.f === f && it.key === key) return it;
    return null;
}
const v = (f, key) => itemValue(find(f, key));

// the quality preset and the five values it sets (ApplyQuality / MatchQuality in style.cpp)
function applyQuality(q) {
    const p = QUALITY[q];
    if (!p) return;
    const smaa = p.aa === 'smaa', fxaa = p.aa === 'fxaa';
    Object.assign(edits.s, { anisotropic_filtering: p.aniso, fxaa, smaa });
    Object.assign(edits.g, { quality_ao: p.ao, quality_bloom: p.bloom });
}
function matchQuality() {
    for (const [q, p] of Object.entries(QUALITY)) {
        const smaa = p.aa === 'smaa', fxaa = p.aa === 'fxaa';
        if (v('s', 'anisotropic_filtering') === p.aniso && !!v('s', 'fxaa') === fxaa && !!v('s', 'smaa') === smaa &&
            v('g', 'quality_ao') === p.ao && !!v('g', 'quality_bloom') === p.bloom) return q;
    }
    return 'custom';
}
const QUALITY_KEYS = ['s:anisotropic_filtering', 's:fxaa', 's:smaa', 'g:quality_ao', 'g:quality_bloom'];
// the shader style's own values (the Shader Style page but its style choice)
const STYLE_KEYS = new Set(SCHEMA.find(p => p.id === 'style').groups.flatMap(gr => gr.items.map(it => it.key)).filter(k => k !== 'mode'));

function set(it, val) {
    if (it.key === 'resolution') {
        const [w, h] = val.split('x').map(Number);
        edits.s.width = w; edits.s.height = h;
    } else {
        edits[it.f][it.key] = val;
    }
    if (nightfire()) {  // NightFire's quality preset and shader styles (graphics.toml)
        if (it.f === 'g' && it.key === 'quality') applyQuality(val);
        else if (QUALITY_KEYS.includes(it.f + ':' + it.key)) edits.g.quality = matchQuality();
        if (it.key === 'mode') edits.g.preset = val;  // a built-in style chosen by its name
        else if (STYLE_KEYS.has(it.key)) edits.g.preset = '';  // a style's value changed: "(Edited)"
    }
    $('savebar').hidden = false;
    renderSettings();
}

async function loadSettings() {
    files = await nf.loadSettings();
    edits = { s: {}, g: {} };
    $('savebar').hidden = true;
    const w = $('settings-warn');
    w.hidden = true;
    if (files.running) { w.hidden = false; w.textContent = 'The game is running: close it before saving, or it writes its own settings over these.'; }
    else if (!files.haveSettings) { w.hidden = false; w.textContent = 'The game has not been started yet: these are its defaults. Saving writes them for its first start.'; }
    renderSettings();
    loadPortable();
}

async function loadPortable() {
    const p = await nf.portable();
    $('portable-card').hidden = !!p.on;
    if (!p.on) $('portable-msg').textContent = '';
}

function control(it) {
    const val = itemValue(it);
    if (it.options) {
        const s = document.createElement('select');
        for (const o of it.options) {
            const op = document.createElement('option');
            op.value = JSON.stringify(o.value); op.textContent = o.label;
            if (o.value === val) op.selected = true;
            s.append(op);
        }
        if (!it.options.some(o => o.value === val)) {
            const op = document.createElement('option');
            op.value = JSON.stringify(val); op.textContent = String(val); op.selected = true;
            s.append(op);
        }
        s.onchange = () => set(it, JSON.parse(s.value));
        return s;
    }
    if (it.type === 'range') {
        const wrap = document.createElement('div');
        wrap.className = 'range';
        const r = document.createElement('input');
        r.type = 'range'; r.min = it.min; r.max = it.max; r.step = it.step;
        r.value = Math.min(it.max, Math.max(it.min, Number(val)));
        const out = document.createElement('output');
        const dec = String(it.step).includes('.') ? String(it.step).split('.')[1].length : 0;
        const paint = () => {
            out.textContent = Number(r.value).toFixed(dec) + (it.unit || '');
            r.style.setProperty('--p', ((r.value - it.min) / (it.max - it.min) * 100) + '%');
        };
        paint();
        r.oninput = paint;
        r.onchange = () => set(it, dec ? Number(Number(r.value).toFixed(dec)) : Math.round(Number(r.value)));
        wrap.append(r, out);
        return wrap;
    }
    if (it.type === 'text') {
        const t = document.createElement('input');
        t.type = 'text'; t.value = val ?? ''; t.spellcheck = false;
        t.onchange = () => set(it, t.value.trim());
        return t;
    }
    if (it.type === 'int') {
        const n = document.createElement('input');
        n.type = 'number'; n.min = it.min; n.max = it.max; n.value = val;
        n.onchange = () => set(it, Math.round(Math.min(it.max, Math.max(it.min, Number(n.value) || 0))));
        return n;
    }
    const c = document.createElement('input');
    c.type = 'checkbox'; c.className = 'switch'; c.checked = !!val;
    c.onchange = () => set(it, c.checked);
    return c;
}

function renderSettings() {
    if (!files) return;
    const tabs = $('settings-tabs');
    tabs.innerHTML = '';
    for (const p of schema()) {
        const b = document.createElement('button');
        b.textContent = p.title;
        b.className = p.id === tab ? 'on' : '';
        b.onclick = () => { tab = p.id; renderSettings(); };
        tabs.append(b);
    }
    const page = schema().find(p => p.id === tab) || schema()[0];
    const body = $('settings-body');
    body.innerHTML = '';
    const g = graphicsNow();
    for (const gr of page.groups) {
        if (gr.when && !gr.when(g)) continue;
        const card = document.createElement('div');
        card.className = 'card';
        const head = document.createElement('div');
        head.className = 'card-head'; head.textContent = gr.title;
        const cb = document.createElement('div');
        cb.className = 'card-body';
        cb.style.gap = '0';
        for (const it of gr.items) {
            const row = document.createElement('div');
            row.className = 'set';
            const lbl = document.createElement('div');
            lbl.className = 'lbl';
            lbl.textContent = it.label;
            const changed = it.key === 'resolution' ? ('width' in edits.s) : (it.key in edits[it.f]);
            if (changed) lbl.insertAdjacentHTML('beforeend', '<span class="tag changed">CHANGED</span>');
            if (it.restart) lbl.insertAdjacentHTML('beforeend', '<span class="tag">NEXT START</span>');
            row.append(lbl, control(it));
            if (it.help) {
                const h = document.createElement('div');
                h.className = 'help'; h.textContent = it.help;
                row.append(h);
            }
            cb.append(row);
        }
        card.append(head, cb);
        body.append(card);
    }
    if (page.note) {
        const n = document.createElement('div');
        n.className = 'note'; n.textContent = page.note;
        body.append(n);
    }
}
$('btn-portable').onclick = async () => {
    if (!confirm('Make this launcher portable? Its data moves beside the launcher, then it restarts.')) return;
    const b = $('btn-portable');
    b.disabled = true;
    $('portable-msg').textContent = 'Moving.';
    const r = await nf.makePortable();
    if (!r.ok) { b.disabled = false; $('portable-msg').textContent = r.message; }
    else $('portable-msg').textContent = 'Restarting.';
};
$('btn-revert').onclick = () => loadSettings();
$('btn-save').onclick = async () => {
    const r = await nf.saveSettings({ settings: edits.s, graphics: edits.g });
    if (r.ok) { toast('Settings saved'); loadSettings(); }
    else toast(r.message);
};

// ---- laptop mode (main.js: the cheaper settings, the old ones kept, and the fast graphics card for the game)
async function loadLaptop() {
    const r = await nf.laptopGet();
    $('laptop-on').checked = !!r.on;
    setMsg($('laptop-msg'), r.running ? 'Close the game before changing laptop mode.' : (r.message || ''), false);
}
$('laptop-on').onchange = async () => {
    const r = await nf.laptopSet($('laptop-on').checked);
    setMsg($('laptop-msg'), r.ok ? (r.message || 'Saved') : r.message, r.ok);
    if (!r.ok) loadLaptop();
};
// ---- the HD texture pack
let packOpts = { scale: 4, model: 'x4plus' };
function seg(id, key) {
    document.querySelectorAll(`#${id} button`).forEach(b => b.onclick = () => {
        document.querySelectorAll(`#${id} button`).forEach(x => x.classList.toggle('on', x === b));
        packOpts[key] = key === 'scale' ? Number(b.dataset.v) : b.dataset.v;
    });
}
seg('seg-scale', 'scale');
seg('seg-model', 'model');

// From Russia with Love's own switches (its settings.toml, F10 in the game): custom_textures, dump_textures
const frwl = () => game === 'frwl';
let textureLoad = 0;
const collectionMessages = {};
function showCollection(stats) {
    const text = stats ? 'Scanning files ' + stats.files + ' / ' + stats.total +
        ' · ' + stats.written + ' saved · ' + stats.kept + ' already collected' :
        (nightfire() ? 'Leave the game open until it finishes.' : 'Reading the disc…');
    const progress = $('collect-progress');
    progress.hidden = false;
    progress.firstElementChild.classList.toggle('indet', !stats);
    progress.querySelector('.bar > div').style.width = stats ? (100 * stats.files / stats.total) + '%' : '';
    setMsg($('collect-msg'), text, true);
}
async function loadTextures() {
    const request = ++textureLoad, selected = game;
    const [info, f] = await Promise.all([nf.textureInfo(), nf.loadSettings()]);
    if (request !== textureLoad || game !== selected) return;
    files = files || f;
    const note = $('tex-note'), offline = info.kind === 'export';
    $('tex-grid').hidden = !info.supported;
    note.hidden = false;
    if (!info.supported) {
        note.textContent = 'Texture collection is unavailable for this game.';
        return;
    }
    if (offline)
        note.textContent = 'Export only. You can collect and upscale Everything or Nothing textures here. The current Direct3D renderer cannot load the HD pack in-game.';
    else if (info.kind === 'pack' && !nightfire() && !info.vulkan)
        note.textContent = 'Agent Under Fire needs Vulkan to load HD packs. Install NightFire to supply the missing shader compiler.';
    else note.hidden = true;
    $('n-dumped').textContent = info.dumped;
    $('n-pack').textContent = info.pack;
    $('pack-label').textContent = offline ? 'upscaled' : 'in the HD pack';
    $('n-maps').textContent = info.maps;
    $('n-maps').parentElement.hidden = !nightfire();
    $('n-maps').parentElement.parentElement.style.gridTemplateColumns = nightfire() ? '' : 'repeat(2, 1fr)';
    const gr = nightfire() ? f.graphics : f.settings;
    $('collect-row').hidden = $('collect-text').hidden = !info.canCollect;
    $('collect-text').textContent = nightfire()
        ? 'NightFire starts, reads the mission and multiplayer maps, then closes automatically. You can also save individual textures while playing.'
        : 'Read the installed disc without launching the game. Existing PNGs are kept.' +
          (offline ? '' : ' You can also save extra textures while playing.');
    $('dump').parentElement.hidden = $('use-pack').parentElement.hidden = offline;
    $('pbr-row').hidden = $('relief-row').hidden = !nightfire();
    $('dump').checked = !!gr.dump_textures;
    $('use-pack').checked = frwl() ? !!gr.custom_textures : gr.texture_pack !== false;
    $('use-relief').checked = !!gr.materials && (gr.surface_depth || 0) > 0;
    $('btn-collect').disabled = (!info.game && !info.discReady) || !!info.busyGame;
    $('btn-collect').textContent = info.collecting ? 'Collecting…' : 'Collect all textures now';
    $('btn-collect-stop').hidden = !info.collecting;
    $('btn-collect-stop').disabled = false;
    $('btn-dump-folder').hidden = !info.dumped;
    $('btn-dump-folder').onclick = () => nf.open(info.dumpFolder);
    $('collect-progress').hidden = !info.collecting;
    if (info.collecting) showCollection(info.stats);
    else if (info.busyGame && info.busyGame !== game)
        setMsg($('collect-msg'), GAME_INFO[info.busyGame].title + ' is processing textures.', true);
    else {
        const msg = collectionMessages[game];
        setMsg($('collect-msg'), msg?.text, msg?.ok);
    }
    $('btn-pack').disabled = !info.tool || !!info.busyGame || !info.dumped;
    $('btn-pack').hidden = info.running;
    $('btn-pack-stop').hidden = !info.running;
    $('pack-progress').hidden = !info.running;
    $('btn-pack-folder').disabled = !info.pack && (frwl() || !info.dumped);
    $('btn-pack-folder').onclick = () => nf.open(info.folder);
    if (!info.tool) setMsg($('pack-msg'), game === 'rogueagent' ? 'Install Rogue Agent to get the pack maker.' : 'Install NightFire to get the pack maker.', false);
    else if (!info.dumped && !info.busyGame) setMsg($('pack-msg'), 'Collect textures first to make a pack.', true);
    else if ($('pack-msg').textContent === 'Collect textures first to make a pack.') setMsg($('pack-msg'), '');
}
async function saveGraphics(patch, text) {
    const r = await nf.saveSettings(nightfire() ? { graphics: patch } : { settings: patch });
    toast(r.ok ? text : r.message);
    if (!r.ok) loadTextures();
    else files = null;
}
$('dump').onchange = () => saveGraphics(frwl() ? { dump_textures: $('dump').checked, texture_dump_format: 0 } : { dump_textures: $('dump').checked },
                                        $('dump').checked ? 'The game saves its textures while you play.' : 'Texture saving off.');
$('use-pack').onchange = () => saveGraphics(frwl() ? { custom_textures: $('use-pack').checked } : { texture_pack: $('use-pack').checked }, 'Saved');
$('use-relief').onchange = () => {
    const on = $('use-relief').checked;
    saveGraphics(on ? { materials: true, surface_depth: 0.6, ground_detail: true } : { surface_depth: 0 },
                 on ? 'PBR + Relief on (Vulkan, at the next start).' : 'Relief off.');
};
$('btn-pack').onclick = async () => {
    $('pack-log').textContent = '';
    setMsg($('pack-msg'), '');
    const r = await nf.makeTextures({ scale: packOpts.scale, model: packOpts.model, pbr: $('pbr').checked, force: $('force').checked });
    if (!r.ok) setMsg($('pack-msg'), r.message, false);
    loadTextures();
};
$('btn-pack-stop').onclick = () => nf.stopTextures();
$('btn-collect-stop').onclick = () => {
    $('btn-collect-stop').disabled = true;
    nf.stopTextures();
};
$('btn-collect').onclick = async () => {
    const selected = game;
    $('btn-collect').disabled = true;
    delete collectionMessages[selected];
    setMsg($('collect-msg'), 'Checking game files…', true);
    const r = await nf.collectTextures();
    if (!r.ok) collectionMessages[selected] = { text: r.message, ok: false };
    if (selected === game) loadTextures();
};
nf.onCollect(ev => {
    if (ev.stats) {
        if (ev.game === game) showCollection(ev.stats);
        return;
    }
    if (!ev.done) return;
    const r = ev.result;
    let text;
    if (ev.cancelled) text = 'Stopped. Files already collected are safe. Press Collect to resume.';
    else if (ev.code !== 0) text = ev.line || 'Collection stopped before finishing (exit ' + ev.code + ').';
    else if (!r) text = 'Collection complete. You can make the pack now.';
    else {
        text = r.written + ' saved · ' + r.kept + ' already collected.';
        if (r.skipped) text += ' Skipped ' + r.skipped + '. ' + r.warning;
    }
    collectionMessages[ev.game] = { text, ok: ev.cancelled || (ev.code === 0 && !r?.skipped) };
    if ($('page-textures').classList.contains('active')) loadTextures();
});
nf.onPack(ev => {
    if (ev.game && ev.game !== game) {
        if (ev.done && $('page-textures').classList.contains('active')) loadTextures();
        return;
    }
    const el = $('pack-log');
    if (ev.line) {
        const line = game === 'eon' ? ev.line.replace(' (the game loads them at its next start)', '') : ev.line;
        el.textContent += line + '\n';
        el.scrollTop = el.scrollHeight;
    }
    if (ev.done) {
        let message = 'Pack ready for the next launch.';
        if (ev.code !== 0) message = ev.line || 'The pack maker stopped (exit ' + ev.code + ').';
        else if (game === 'eon') message = 'Upscaling complete. Open the folder to view the exported PNGs.';
        else if (!frwl() && !$('use-pack').checked) message = 'Pack complete. Switch it on to use it at the next launch.';
        setMsg($('pack-msg'), message, ev.code === 0);
        // From Russia with Love's replacement is off by default: on once there is a pack
        if (ev.code === 0 && frwl() && !$('use-pack').checked) saveGraphics({ custom_textures: true }, 'The pack is made and switched on.');
        loadTextures();
    }
});

for (const id of Object.keys(GAME_INFO)) {
    nf.state(id).then(s => {
        if (!s || SS[id]) return;
        SS[id] = s;
        renderLibrary();
        if (id === game) { S = s; render(); }
    });
}

async function switchGame(id) {
    if (id === game || !GAME_INFO[id]) return;
    game = id;
    S = null;
    $('btn-play').disabled = true;
    $('license').checked = false;
    renderLibrary();
    const r = await nf.setGame(id);
    if (game !== id) return;
    const state = SS[id] || await nf.state(id);
    if (game !== id) return;
    S = SS[id] || state || null;
    if (S) SS[id] = S;
    logEl.textContent = LOGS[id] || '';
    logEl.scrollTop = logEl.scrollHeight;
    setMsg($('build-msg'), r && r.missing ? 'This launcher was made without this game: get the full 007 Remastered launcher.' : '', false);
    $('progress').hidden = true;
    $('pack-log').textContent = '';
    setMsg($('pack-msg'), ''); setMsg($('collect-msg'), ''); setMsg($('music-msg'), '');
    files = null; edits = { s: {}, g: {} }; tab = schema()[0].id;
    $('savebar').hidden = true;
    const page = document.querySelector('#nav > button.active');
    show(page && !page.hidden ? page.dataset.page : 'home');
    render();
}

// a newer launcher: a banner at the top, asked at start, every 6 hours and by Check for updates. Update now downloads
// it and puts it in this one's place (the portable exe, the AppImage); elsewhere Download opens the release page.
async function checkLauncherUpdate(asked) {
    let u = null;
    try { u = await nf.launcherUpdate(); } catch (e) { if (asked) toast('Could not check for updates.'); return; }
    if (!u) { if (asked) toast('This launcher is the newest.'); return; }
    if (!asked && localStorage.getItem('update-later') === u.version) return;
    $('update-text').textContent = `007 Remastered ${u.version} is out (you have ${u.current}).`;
    $('update-get').textContent = u.installable ? 'Update now' : 'Download';
    $('update-get').disabled = false;
    $('update-get').onclick = async () => {
        if (!u.installable) return nf.open(u.url);
        $('update-get').disabled = true;
        $('update-text').textContent = 'Downloading the new launcher…';
        const r = await nf.installUpdate();
        if (r.ok) $('update-text').textContent = 'Restarting with the new launcher…';
        else { $('update-text').textContent = r.message; $('update-get').disabled = false; $('update-get').textContent = 'Download'; u.installable = false; }
    };
    $('update-later').onclick = () => { localStorage.setItem('update-later', u.version); $('update-banner').hidden = true; };
    $('update-banner').hidden = false;
    toast(`Version ${u.version} is available`);
}
// no update checks: this launcher is built from this folder's own source (an update from papand7's releases would
// replace it, and what was carried over into it, with theirs)
nf.onUpdate(ev => {
    $('update-text').textContent = 'Downloading the new launcher… ' +
        (ev.fraction >= 0 ? Math.round(ev.fraction * 100) + '%' : mb(ev.done));
});


// ---- the server browser: the master server's list for NightFire and Agent Under Fire (main.js asks it)
const SRV_GAMES = { nightfire: 'NightFire', auf: 'Agent Under Fire' };
const DEFAULT_MASTER = 'https://masterserver.dankelsoft.dk/api.php';
let srvGame = 'nightfire', srvList = [], srvTimer = null;
let masterAddr = DEFAULT_MASTER, masterSaved = [], masterOriginal = { name: 'Dankelsoft (original)', url: DEFAULT_MASTER };
const masterStatus = new Map();  // url -> the last ping's answer (Manage)
function masterSetting() { return masterAddr; }
function takeMasters(r) {
    if (!r) return;
    masterAddr = r.master || DEFAULT_MASTER;
    if (Array.isArray(r.saved)) masterSaved = r.saved;
    if (r.original) masterOriginal = r.original;
    renderMasterPick();
    if (!$('srv-masters').hidden) renderMasterRows();
}
function masterName(url) {
    const e = masterSaved.find(m => m.url === url);
    return e ? e.name : url === DEFAULT_MASTER ? masterOriginal.name : url.replace(/^https?:\/\//, '').replace(/\/api\.php$/, '');
}
// the dropdown: the saved masters, and the one in use if it is no longer saved
function renderMasterPick() {
    const sel = $('srv-master');
    sel.innerHTML = '';
    const list = masterSaved.slice();
    if (!list.some(m => m.url === masterAddr)) list.unshift({ name: masterName(masterAddr) + ' (not saved)', url: masterAddr });
    for (const m of list) {
        const o = document.createElement('option');
        o.value = m.url;
        o.textContent = `${m.name} — ${m.url.replace(/^https?:\/\//, '').replace(/\/api\.php$/, '')}`;
        sel.append(o);
    }
    sel.value = masterAddr;
}
async function useMaster(url) {
    const r = await nf.masterSetting(url);
    takeMasters(r);
    $('srv-master-msg').textContent = r.note || `Using ${masterName(masterAddr)}${masterAddr === DEFAULT_MASTER ? '' : ' (NightFire uses it too)'}.`;
    loadServers();
}
// the master address is kept by main.js (master.json) and given to the game too; one kept by an older launcher in
// this page's storage is moved there once
(async () => {
    let r = await nf.masterSetting();
    let old = '';
    try { old = localStorage.getItem('master') || ''; } catch { /* none */ }
    if (r.master === DEFAULT_MASTER && old && old !== DEFAULT_MASTER) r = await nf.masterSetting(old);
    try { localStorage.removeItem('master'); } catch { /* none */ }
    takeMasters(r);
})();
$('srv-master').onchange = () => useMaster($('srv-master').value);
$('srv-master-manage').onclick = () => {
    const box = $('srv-masters'), open = box.hidden;
    box.hidden = !open;
    $('srv-master-manage').setAttribute('aria-expanded', String(open));
    $('srv-master-manage').textContent = open ? 'Done' : 'Manage';
    if (open) { renderMasterRows(); pingMasters(); }
};
async function saveMasters(list, msg) {
    takeMasters(await nf.masterSaved(list));
    if (msg) setMsg($('mst-msg'), msg, true);
}
function renderMasterRows() {
    const body = $('mst-rows');
    body.innerHTML = '';
    $('mst-original').hidden = masterSaved.some(m => m.url === masterOriginal.url);
    if (!masterSaved.length) {
        const tr = document.createElement('tr'), td = document.createElement('td');
        td.colSpan = 4; td.className = 'muted'; td.textContent = 'No saved master servers. Add one below.';
        tr.append(td); body.append(tr);
        return;
    }
    masterSaved.forEach((m, i) => {
        const tr = document.createElement('tr');
        if (m.url === masterAddr) tr.className = 'inuse';
        const name = document.createElement('input');
        name.type = 'text'; name.maxLength = 40; name.value = m.name; name.setAttribute('aria-label', 'Name');
        name.onchange = () => {
            const list = masterSaved.map(e => ({ ...e }));
            list[i].name = name.value.trim() || list[i].name;
            saveMasters(list, 'Renamed.');
        };
        const addr = document.createElement('input');
        addr.type = 'text'; addr.spellcheck = false; addr.value = m.url.replace(/\/api\.php$/, ''); addr.setAttribute('aria-label', 'Address');
        addr.onchange = async () => {
            const was = m.url, list = masterSaved.map(e => ({ ...e }));
            if (!addr.value.trim()) { addr.value = was.replace(/\/api\.php$/, ''); return; }
            list[i].url = addr.value.trim();
            await saveMasters(list, 'Address changed.');
            const now = masterSaved[i] && masterSaved[i].url;
            if (was === masterAddr && now && now !== was) await useMaster(now);  // the one in use follows its edit
            pingMasters();
        };
        const status = document.createElement('td');
        const st = masterStatus.get(m.url);
        if (!st) status.textContent = '…';
        else if (st.ok) { status.className = 'mst-on'; status.textContent = `Online · ${st.nightfire} NightFire server${st.nightfire === 1 ? '' : 's'}`; }
        else { status.className = 'mst-off'; status.textContent = 'No answer'; status.title = st.error || ''; }
        const actions = document.createElement('td');
        const btn = (text, fn, label) => { const b = document.createElement('button'); b.className = 'btn small ghost'; b.textContent = text; if (label) b.setAttribute('aria-label', label); b.onclick = fn; actions.append(b); return b; };
        if (m.url === masterAddr) { const s = document.createElement('span'); s.className = 'muted fine'; s.textContent = 'In use '; actions.append(s); }
        else btn('Use', () => useMaster(m.url));
        if (i > 0) btn('↑', () => { const list = masterSaved.map(e => ({ ...e })); [list[i - 1], list[i]] = [list[i], list[i - 1]]; saveMasters(list); }, `Move ${m.name} up`);
        btn('Remove', () => saveMasters(masterSaved.filter((_, j) => j !== i), `Removed ${m.name}.` + (m.url === masterAddr ? ' It stays in use until you pick another.' : '')), `Remove ${m.name}`);
        const c1 = document.createElement('td'), c2 = document.createElement('td');
        c1.append(name); c2.append(addr);
        tr.append(c1, c2, status, actions);
        body.append(tr);
    });
}
async function pingMasters() {
    await Promise.all(masterSaved.map(async m => { masterStatus.set(m.url, await nf.masterPing(m.url)); }));
    if (!$('srv-masters').hidden) renderMasterRows();
}
$('mst-add').onclick = async () => {
    const url = $('mst-url').value.trim(), name = $('mst-name').value.trim();
    if (!url) { setMsg($('mst-msg'), 'Type the address first, e.g. 80.213.169.109:27787.', false); return; }
    const r = await nf.masterSetting(url);  // used, and saved under its address
    if (name) {
        const list = r.saved.map(e => e.url === r.master ? { ...e, name } : e);
        takeMasters(await nf.masterSaved(list));
    } else takeMasters(r);
    $('mst-url').value = $('mst-name').value = '';
    setMsg($('mst-msg'), `Added and in use: ${masterName(masterAddr)}.`, true);
    loadServers();
    pingMasters();
};
$('mst-url').onkeydown = e => { if (e.key === 'Enter') $('mst-add').click(); };
$('mst-original').onclick = async () => {
    await saveMasters([...masterSaved, { ...masterOriginal }], 'The original master is back in the list.');
    pingMasters();
};
// ---- a master server on this PC (main.js, master.js)
let hostState = null;
function renderHost(st) {
    hostState = st;
    $('host-on').checked = st.running;
    $('host-port').value = st.port;
    $('host-badge').textContent = st.running ? '· running' : '';
    const msg = $('host-status');
    if (st.error) setMsg(msg, st.error, false);
    else if (st.running && !st.publicIp) setMsg(msg, `Running on TCP ${st.port}, but this PC's public address could not be found (no internet?).`, false);
    else if (st.running) setMsg(msg, `Running on TCP ${st.port}. Games hosted on this PC are listed under ${st.publicIp}.` + (st.note ? ' ' + st.note : ''), true);
    else setMsg(msg, st.note || '', true);
    $('host-share-row').hidden = !st.share;
    $('host-share').textContent = st.share;
    const ul = $('host-listed');
    ul.innerHTML = '';
    for (const s of st.listed || []) {
        const li = document.createElement('li');
        li.textContent = `Listed: ${s.name || 'Unnamed'} (${SRV_GAMES[s.game] || s.game}) at ${s.address}:${s.port}, ${s.players} player${s.players === 1 ? '' : 's'}`;
        ul.append(li);
    }
    if (st.running && !(st.listed || []).length) {
        const li = document.createElement('li');
        li.className = 'muted';
        li.textContent = 'Nothing listed yet: host a game (NightFire: Multiplayer menu, Host). It is listed within 15 seconds.';
        ul.append(li);
    }
}
async function refreshHost() { renderHost(await nf.hostState()); }
$('host-on').onchange = async () => {
    $('host-on').disabled = true;
    setMsg($('host-status'), $('host-on').checked ? 'Starting…' : 'Stopping…', true);
    renderHost(await nf.hostSet($('host-on').checked, Number($('host-port').value)));
    $('host-on').disabled = false;
    loadServers();
};
$('host-port').onchange = async () => { if (hostState) renderHost(await nf.hostSet(hostState.running, Number($('host-port').value))); };
$('host-copy').onclick = async () => {
    const text = $('host-share').textContent;
    try { await navigator.clipboard.writeText(text); toast('Copied: ' + text); }
    catch { getSelection().selectAllChildren($('host-share')); toast('Selected: press Ctrl+C'); }
};
refreshHost();
function renderServerGames() {
    const box = $('srv-games');
    box.innerHTML = '';
    for (const [id, name] of Object.entries(SRV_GAMES)) {
        const b = document.createElement('button');
        b.textContent = name;
        b.className = id === srvGame ? 'on' : '';
        b.onclick = () => { srvGame = id; loadServers(); };
        box.append(b);
    }
}
function renderServers() {
    const q = $('srv-search').value.trim().toLowerCase();
    const rows = srvList.filter(s => !q || [s.name, s.map, s.mode, s.address].join(' ').toLowerCase().includes(q))
                        .sort((a, b) => (b.players || 0) - (a.players || 0));
    const body = $('srv-rows');
    body.innerHTML = '';
    for (const s of rows) {
        const tr = document.createElement('tr');
        const coop = srvGame === 'nightfire' && (/^co-?op$/i.test(s.mode || '') || / \(Co-op\)/.test(s.name || ''));  // a story co-op lobby, not a match
        const cell = (text, cls) => { const td = document.createElement('td'); td.textContent = text; if (cls) td.className = cls; tr.append(td); return td; };
        const name = cell((s.name || 'Unnamed server').replace(' (Co-op)', ''));
        if (s.mode || s.version || s.lan || coop) { const sub = document.createElement('div'); sub.className = 'muted fine'; sub.textContent = [s.lan && (s.here ? 'This PC' : 'Local network'), coop ? 'Story co-op' : s.mode, s.version && 'v' + s.version].filter(Boolean).join(' · '); name.append(sub); }
        cell(coop ? 'Co-op lobby' : s.map || '—');
        cell(coop ? `${s.players} / 2` : s.max ? `${s.players} / ${s.max}` : String(s.players ?? 0));
        cell(`${s.address}:${s.port}`, 'addr');
        const td = document.createElement('td');
        const b = document.createElement('button');
        b.className = 'btn small';
        b.textContent = 'Join';
        b.onclick = async () => {
            b.disabled = true;
            const r = await nf.join(srvGame, s.address, s.port, coop);
            toast(r.ok ? `Starting ${SRV_GAMES[srvGame]} and joining ${s.name || s.address}…` : r.message);
            b.disabled = false;
        };
        td.append(b);
        tr.append(td);
        body.append(tr);
    }
    $('srv-empty').textContent = rows.length ? '' : srvList.length ? 'No server matches the search.'
        : `No ${SRV_GAMES[srvGame]} servers are listed right now${srvGame === 'nightfire' ? ', and none answered on this PC or network' : ''}.`;
}
async function loadServers() {
    renderServerGames();
    $('srv-status').textContent = 'Asking the master server and your network…';
    const [r, lan] = await Promise.all([nf.masterList(masterSetting(), srvGame), nf.lanSearch(srvGame)]);
    const online = r && r.ok ? r.servers || [] : [], near = lan && lan.ok ? lan.servers || [] : [];
    srvList = [...near, ...online];  // this PC's and the network's first (joined directly, no internet needed)
    const parts = [];
    parts.push(r && r.ok ? `${online.length} on the master server` : `master server: ${(r && r.error) || 'no answer'}`);
    if (!(lan && lan.unsupported)) parts.push(`${near.length} on this PC or network`);
    $('srv-status').textContent = `${parts.join(' · ')} · updated ${new Date().toLocaleTimeString()}`;
    renderServers();
    refreshHost();
    clearInterval(srvTimer);
    // kept fresh while the page is shown (servers drop off 90 s after their last announce)
    srvTimer = setInterval(() => { if ($('page-servers').classList.contains('active')) loadServers(); else clearInterval(srvTimer); }, 15000);
}
$('srv-search').oninput = renderServers;
$('srv-refresh').onclick = loadServers;
$('srv-web').onclick = () => nf.masterOpen(masterSetting());
$('srv-check').onclick = async () => {
    const port = Number($('srv-port').value);
    $('srv-check').disabled = true;
    setMsg($('srv-check-msg'), 'The master server is asking your game…', true);
    const r = await nf.masterCheck(masterSetting(), srvGame, port);
    $('srv-check').disabled = false;
    if (r && r.ok && r.reachable) setMsg($('srv-check-msg'), `Reachable: ${r.name || 'your server'}${r.ip ? ' at ' + r.ip + ':' + port : ''} answered the master server. It stays listed while the game announces it (List my host on the master server).`, true);
    else if (r && r.ok && !r.reachable)
        setMsg($('srv-check-msg'), `No answer from ${r.ip}:${port}. Is the game hosting right now (Multiplayer menu, Host)? If it is, something stops UDP ${port} on the way in: ` +
            `Windows Firewall (allow Nightfire.exe on private and public networks, or an inbound rule for UDP ${port}), ` +
            `the router (forward UDP ${port} to this PC's own address, the 192.168… one), or your provider (if the router's internet address is not ${r.ip}, it is behind carrier NAT and cannot host; a VPN such as Tailscale can).`, false);
    else setMsg($('srv-check-msg'), (r && r.error) || 'No answer from the master server.', false);
};
