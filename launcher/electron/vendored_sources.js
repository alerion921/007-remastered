// Package each local game project and its runtime as the Git bundles expected by the build service.
const { spawn } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const GAMES = {
    auf: 'Agent Under Fire',
    eon: 'Everything or Nothing',
    frwl: 'From Russia with Love',
    rogueagent: 'GoldenEye: Rogue Agent',
};
const TITLES = { nightfire: 'NightFire', ...GAMES };
const ICONS = { nightfire: 'nf.ico', auf: 'auf.ico', eon: 'eon.ico', frwl: 'frwl.ico', rogueagent: 'ge.ico' };
const checkoutBundleDir = (root, id) => path.join(root, 'out', id, 'source-bundles');
const SIGNED = {
    GIT_AUTHOR_NAME: '007 Remastered', GIT_AUTHOR_EMAIL: 'launcher@007-remastered.invalid', GIT_AUTHOR_DATE: '2000-01-01T00:00:00Z',
    GIT_COMMITTER_NAME: '007 Remastered', GIT_COMMITTER_EMAIL: 'launcher@007-remastered.invalid', GIT_COMMITTER_DATE: '2000-01-01T00:00:00Z',
};

function git(args, cwd, input) {
    return new Promise((resolve, reject) => {
        const p = spawn('git', args, { cwd, windowsHide: true, env: { ...process.env, ...SIGNED },
            stdio: [input === undefined ? 'ignore' : 'pipe', 'pipe', 'pipe'] });
        let out = '', err = '';
        p.stdout.on('data', d => { out += d; });
        p.stderr.on('data', d => { err += d; });
        p.on('error', reject);
        p.on('close', code => code === 0 ? resolve(out.replace(/\s+$/, '')) : reject(new Error(`git ${args.join(' ')}: ${err.trim() || code}`)));
        if (input !== undefined) p.stdin.on('error', () => {}).end(input);
    });
}

const repoName = url => url.replace(/\.git$/, '').split('/').pop();
const project = (root, id) => path.join(root, 'games', id, 'project');
const runtime = (root, id) => id === 'nightfire' || id === 'rogueagent'
    ? path.join(root, 'sdk') : path.join(project(root, id), 'sdk');
const gameName = (root, id) => {
    const config = JSON.parse(fs.readFileSync(path.join(root, 'games', id, 'metadata', 'game.json'), 'utf8'));
    return repoName(config.repo);
};

async function trees(root, id, work) {
    const src = project(root, id), sdk = runtime(root, id);
    if (!fs.existsSync(path.join(src, 'CMakeLists.txt')) || !fs.existsSync(path.join(sdk, 'cmake', 'XbeRecomp.cmake')))
        throw new Error(`Missing source or runtime for ${id}`);
    await git(['init', '-q', '--bare', work], root);
    const index = async (dir, excludeSdk) => {
        await git(['--git-dir', work, 'read-tree', '--empty'], dir);
        const args = ['--git-dir', work, '--work-tree', dir, '-c', 'core.autocrlf=false', 'add', '-A', '--', '.'];
        if (excludeSdk) args.push(':(exclude)sdk');
        for (const ext of ['iso', 'xbe', 'xbx', 'bik', 'xwb', 'dds', 'tga'])
            args.push(`:(exclude,glob,icase)**/*.${ext}`);
        await git(args, dir);
        if (excludeSdk) {
            const icon = path.join(root, 'games', id, ICONS[id]);
            if (fs.existsSync(icon)) {
                if (!fs.statSync(icon).isFile()) throw new Error(`Game icon is not a file: ${icon}`);
                if (fs.existsSync(path.join(dir, 'resources', 'user-game.ico')))
                    throw new Error(`The reserved icon path is already present in ${dir}`);
                const blob = await git(['--git-dir', work, 'hash-object', '-w', '--', icon], dir);
                await git(['--git-dir', work, 'update-index', '--add', '--cacheinfo',
                    `100644,${blob},resources/user-game.ico`], dir);
            }
        }
        return git(['--git-dir', work, 'write-tree'], dir);
    };
    const game = await index(src, true);
    const sdkTree = await index(sdk, false);
    return { game, sdk: sdkTree };
}

async function makeGameBundles(root, id, out) {
    if (!TITLES[id]) throw new Error(`Unknown game: ${id}`);
    fs.mkdirSync(out, { recursive: true });
    const work = fs.mkdtempSync(path.join(os.tmpdir(), '007-source-'));
    try {
        const tree = await trees(root, id, work);
        const workGit = (args, input) => git(['--git-dir', work, ...args], root, input);
        const sdk = await workGit(['commit-tree', tree.sdk, '-m', `${TITLES[id]}: runtime`]);
        const entries = (await workGit(['ls-tree', '-z', tree.game])).split('\0').filter(l => l && !/\tsdk$/.test(l));
        entries.push(`160000 commit ${sdk}\tsdk`);
        if (!entries.some(l => /\t\.gitmodules$/.test(l))) {
            const blob = await workGit(['hash-object', '-w', '--stdin'],
                '[submodule "sdk"]\n\tpath = sdk\n\turl = https://github.com/papand7/XboxXBERecomp.git\n');
            entries.push(`100644 blob ${blob}\t.gitmodules`);
        }
        const gameTree = await workGit(['mktree', '-z'], entries.join('\0') + '\0');
        const head = await workGit(['commit-tree', gameTree, '-m', `${TITLES[id]}: local source`]);
        const made = [];
        for (const [ref, commit, file] of [['sdk', sdk, 'XboxXBERecomp'], ['game', head, gameName(root, id)]]) {
            await workGit(['update-ref', `refs/heads/${ref}`, commit]);
            await workGit(['symbolic-ref', 'HEAD', `refs/heads/${ref}`]);
            const to = path.join(out, file + '.bundle'), tmp = to + '.new';
            fs.rmSync(tmp, { force: true });
            await workGit(['bundle', 'create', tmp, 'HEAD']);
            fs.rmSync(to, { force: true });
            fs.renameSync(tmp, to);
            made.push({ file: to, commit });
        }
        fs.writeFileSync(path.join(out, 'source.tree'), `${tree.game}\n${tree.sdk}\n`);
        fs.writeFileSync(path.join(out, 'source.commit'), head + '\n');
        return made;
    } finally {
        fs.rmSync(work, { recursive: true, force: true });
    }
}

async function stale(root, id, out) {
    let previous;
    try { previous = fs.readFileSync(path.join(out, 'source.tree'), 'utf8').trim(); } catch { return true; }
    const work = fs.mkdtempSync(path.join(os.tmpdir(), '007-source-'));
    try {
        const tree = await trees(root, id, work);
        return previous !== `${tree.game}\n${tree.sdk}`;
    } finally {
        fs.rmSync(work, { recursive: true, force: true });
    }
}

const makeOwnBundles = (root, out) => makeGameBundles(root, 'nightfire', out);
const ownStale = (root, out) => stale(root, 'nightfire', out);
async function bundleHead(root, file) {
    try { return (await git(['bundle', 'list-heads', file, 'HEAD'], root)).split(' ')[0]; } catch { return null; }
}

module.exports = { GAMES, checkoutBundleDir, makeGameBundles, makeOwnBundles, stale, ownStale, bundleHead, repoName };
