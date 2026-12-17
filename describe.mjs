/**
 * What a release offers HO[LO] Engine, which keeps the add-on up to date with it (HO[LO] Engine 0.24.0 and
 * later): holo-addon.json, each computer's zip with its sha256, and SHA256SUMS for anyone checking by hand
 * (the one-line installers, installer/, included when they're in the folder).
 * The release workflow runs it once every zip is attached:
 *
 *   node describe.mjs v0.1.2 <folder with the release's zips> [<owner/repo>]
 *
 * The tag must be v<build.mjs's VERSION>. Its files are named by the tag's own download address, so an Engine
 * that read the description from latest/ gets that release's zips even if a newer one is out by then.
 */
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [tag, dir, repo = process.env.GITHUB_REPOSITORY || 'shooter-git/holo-vst2'] = process.argv.slice(2);
if (!tag || !dir) {
  console.error('Usage: node describe.mjs <tag> <folder with the zips> [<owner/repo>]');
  process.exit(2);
}
const version = readFileSync(new URL('./build.mjs', import.meta.url), 'utf8').match(/const VERSION = '([^']+)'/)?.[1];
if (tag !== `v${version}`) {
  console.error(`The tag ${tag} isn't v${version}, the version build.mjs builds`);
  process.exit(1);
}
/** Each computer's zip, by the name HO[LO] Engine looks for it under (`darwin`: both kinds of Mac). */
const ZIPS = { 'win32-x64': 'holo-vst2-win32-x64.zip', 'linux-x64': 'holo-vst2-linux-x64.zip', darwin: 'holo-vst2-darwin.zip' };
const sha256 = (file) => createHash('sha256').update(readFileSync(file)).digest('hex');
const files = {};
for (const [key, name] of Object.entries(ZIPS)) {
  const file = join(dir, name);
  files[key] = { url: `https://github.com/${repo}/releases/download/${tag}/${name}`, sha256: sha256(file), size: readFileSync(file).length };
}
writeFileSync(join(dir, 'holo-addon.json'), `${JSON.stringify({ format: 'holo-addon', id: 'vst2', version, protocol: 1, files }, null, 2)}\n`);
// (the one-line installers too, when they're beside them)
const installers = ['install.ps1', 'install.sh'].filter((f) => existsSync(join(dir, f)));
writeFileSync(
  join(dir, 'SHA256SUMS'),
  [...Object.values(ZIPS), 'holo-addon.json', ...installers].map((f) => `${sha256(join(dir, f))}  ${f}\n`).join(''),
);
console.log(`holo-addon.json: holo-vst2 ${version}, ${Object.keys(files).length} zips`);
