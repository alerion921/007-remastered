// Bundle each local game project and its runtime for the launcher's build services.
const fs = require('fs');
const path = require('path');
const vendored = require('./vendored_sources');

const root = path.resolve(__dirname, '../..');
const report = made => {
    for (const { file } of made)
        console.log(path.relative(root, file), Math.round(fs.statSync(file).size / 1048576 * 10) / 10, 'MB');
};
(async () => {
    const own = vendored.checkoutBundleDir(root, 'nightfire');
    const made = await vendored.makeOwnBundles(root, own);
    report(made);
    for (const id of Object.keys(vendored.GAMES)) {
        const out = vendored.checkoutBundleDir(root, id);
        const game = await vendored.makeGameBundles(root, id, out);
        report(game);
    }
})().catch(e => {
    console.error(e.message || e);
    process.exit(1);
});
