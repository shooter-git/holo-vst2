/**
 * holo-vst2's build: HO[LO]'s plugin helper (from a HO[LO] Desk checkout, at the commit pinned below)
 * compiled with this repository's VST 2 format, as a format module HO[LO] Engine finds by its
 * module.json; and, with --test, the test synth.
 *
 *   node build.mjs [--test] [target…]      targets: linux-x64, win32-x64 (from Linux or Windows, with
 *                                          Zig), darwin (on a Mac: both architectures in one)
 *   HOLO_DESK=…  a checkout of HO[LO] Desk to build from (else it's fetched at HOLO_DESK_COMMIT)
 *   ZIG=…        Zig 0.16, for Windows (and Linux) builds
 *
 * Out: dist/<target>/holo-vst2[.exe] and module.json (and test/ with --test); dist/holo-vst2-<target>.zip.
 */
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { delimiter, join, resolve } from 'node:path';

const here = import.meta.dirname;
const cache = join(here, '.cache');
const dist = join(here, 'dist');

/** This add-on's version: the release is tagged v<it> (its release job checks), and module.json says it. */
const VERSION = '0.1.4';
/**
 * Where its releases describe themselves (holo-addon.json, attached to each release by its workflow):
 * HO[LO] Engine 0.24.0 and later check it and keep the add-on up to date. GITHUB_REPOSITORY (CI) names a fork's.
 */
const UPDATES = `https://github.com/${process.env.GITHUB_REPOSITORY || 'shooter-git/holo-vst2'}/releases/latest/download/holo-addon.json`;
/** HO[LO] Desk's commit this module is built from (the helper's sources and its protocol). */
const HOLO_DESK_COMMIT = '7ae792dffb2e780d7c70ff0b012e32aad95694c9';
/** Xaymar's clean-room VST 2 header (BSD-3-Clause), at a pinned commit, checked against its sha256. */
const VST2SDK = {
  commit: '339d4f31590bf77c0d0d248e09a380ac6285e069',
  files: {
    'include/vst.h': '233904ea23b8cc0b16028d37eff1f5a983f840355b7c5389ce1c62bbfbc33e31',
  },
};

const args = process.argv.slice(2);
const test = args.includes('--test');
const host = `${process.platform === 'darwin' ? 'darwin' : process.platform}-${process.arch}`;
const targets = args.filter((a) => !a.startsWith('--'));
if (!targets.length) targets.push(process.platform === 'darwin' ? 'darwin' : host);

/** A file the build needs. GitHub now and then can't answer for a minute: it's asked again a few times. */
async function download(url, tries = 7) {
  for (let n = 1; ; n++) {
    let why;
    try {
      const res = await fetch(url);
      if (res.ok) return Buffer.from(await res.arrayBuffer());
      why = `${res.status}`;
      if (res.status < 500 && res.status !== 429) n = tries;
    } catch (err) {
      why = err.message;
    }
    if (n >= tries) throw new Error(`${url}: ${why}`);
    console.log(`${url}: ${why}; trying again`);
    await new Promise((done) => setTimeout(done, Math.min(30_000, 2000 * 2 ** (n - 1))));
  }
}

async function header() {
  const dir = join(cache, `vst2sdk-${VST2SDK.commit.slice(0, 12)}`);
  for (const [file, sha] of Object.entries(VST2SDK.files)) {
    const to = join(dir, file.split('/').pop());
    if (existsSync(to) && createHash('sha256').update(readFileSync(to)).digest('hex') === sha) continue;
    const url = `https://raw.githubusercontent.com/Xaymar/vst2sdk/${VST2SDK.commit}/${file}`;
    const bytes = await download(url);
    const got = createHash('sha256').update(bytes).digest('hex');
    if (got !== sha) throw new Error(`${file}: checksum ${got}, not the pinned ${sha}`);
    mkdirSync(dir, { recursive: true });
    writeFileSync(to, bytes);
  }
  return dir;
}

/** HO[LO] Desk's checkout: HOLO_DESK, else fetched at the pinned commit (its helper's sources only matter). */
function desk() {
  if (process.env.HOLO_DESK) return resolve(process.env.HOLO_DESK);
  const dir = join(cache, `holo-desk-${HOLO_DESK_COMMIT.slice(0, 12)}`);
  if (!existsSync(join(dir, 'apps/companion/build.mjs'))) {
    rmSync(dir, { recursive: true, force: true });
    mkdirSync(dir, { recursive: true });
    const git = (...a) => execFileSync('git', a, { cwd: dir, stdio: 'inherit' });
    git('init', '-q');
    git('remote', 'add', 'origin', 'https://github.com/shooter-git/holo-desk.git');
    git('fetch', '-q', '--depth', '1', 'origin', HOLO_DESK_COMMIT);
    git('checkout', '-q', 'FETCH_HEAD');
  }
  return dir;
}

/** One compiler call for the test synth: Zig where it can, else this computer's. */
function cc(target, argv) {
  const zig = process.env.ZIG;
  const triple = { 'win32-x64': 'x86_64-windows-gnu', 'linux-x64': 'x86_64-linux-gnu.2.28' }[target];
  if (target === 'darwin') return execFileSync('cc', ['-arch', 'arm64', '-arch', 'x86_64', '-mmacosx-version-min=11.0', ...argv], { stdio: 'inherit' });
  if (zig && triple) return execFileSync(zig, ['cc', '-target', triple, ...argv], { stdio: 'inherit' });
  if (target === host) return execFileSync(process.env.CC || 'cc', argv, { stdio: 'inherit' });
  throw new Error(`Building for ${target} needs Zig: set ZIG`);
}

function testSynth(target, include) {
  const dir = join(dist, target, 'test');
  mkdirSync(dir, { recursive: true });
  const src = join(here, 'test', 'holo_vst2_test.c');
  const common = ['-O2', '-I', include, src];
  if (target === 'win32-x64') cc(target, ['-shared', '-o', join(dir, 'holo-test-vst2.dll'), ...common]);
  else if (target === 'darwin') {
    const bundle = join(dir, 'holo-test-vst2.vst');
    mkdirSync(join(bundle, 'Contents', 'MacOS'), { recursive: true });
    cc(target, ['-bundle', '-o', join(bundle, 'Contents', 'MacOS', 'holo-test-vst2'), ...common]);
    writeFileSync(
      join(bundle, 'Contents', 'Info.plist'),
      `<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0"><dict><key>CFBundleExecutable</key><string>holo-test-vst2</string><key>CFBundleIdentifier</key><string>org.holo-desk.test.vst2</string><key>CFBundlePackageType</key><string>BNDL</string></dict></plist>\n`,
    );
  } else cc(target, ['-shared', '-fPIC', '-fvisibility=hidden', '-o', join(dir, 'holo-test-vst2.so'), ...common, '-lm']);
}

const MODULE = {
  'win32-x64': { os: 'win32', arch: 'x64', exe: 'holo-vst2.exe', ext: ['.dll'], folders: ['%PROGRAMFILES%\\VSTPlugins', '%PROGRAMFILES%\\Steinberg\\VSTPlugins', '%PROGRAMFILES%\\Common Files\\VST2', '%PROGRAMFILES%\\Common Files\\Steinberg\\VST2'] },
  'linux-x64': { os: 'linux', arch: 'x64', exe: 'holo-vst2', ext: ['.so'], folders: ['~/.vst', '/usr/lib/vst', '/usr/local/lib/vst', '$VST_PATH'] },
  darwin: { os: 'darwin', exe: 'holo-vst2', ext: ['.vst'], folders: ['/Library/Audio/Plug-Ins/VST', '~/Library/Audio/Plug-Ins/VST'] },
};

const include = await header();
const deskDir = desk();
for (const target of targets) {
  const out = join(dist, target);
  rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });
  // the helper, with this repository's format in it (HO[LO] Desk's build: its flags, its dependencies)
  const deskTarget = target === 'darwin' ? `darwin-${process.arch}` : target;
  execFileSync(process.execPath, [join(deskDir, 'apps/companion/build.mjs'), '--helper-only', deskTarget], {
    stdio: 'inherit',
    env: {
      ...process.env,
      HOLO_HELPER_EXTRA: join(here, 'src', 'fmt_vst2.cpp'),
      HOLO_HELPER_INCLUDE: [include].join(delimiter),
      HOLO_HELPER_NAME: 'holo-vst2',
      HOLO_HELPER_OUT: out,
    },
  });
  const m = MODULE[target];
  const built = join(out, `holo-vst2-${deskTarget}${m.os === 'win32' ? '.exe' : ''}`);
  cpSync(built, join(out, m.exe));
  rmSync(built);
  writeFileSync(
    join(out, 'module.json'),
    `${JSON.stringify({ format: 'vst2', name: 'VST2', protocol: 1, version: VERSION, updates: UPDATES, os: m.os, ...(m.arch ? { arch: m.arch } : {}), exe: m.exe, ext: m.ext, folders: m.folders }, null, 2)}\n`,
  );
  for (const f of ['README.md', 'LICENSE', 'NOTICE.md']) cpSync(join(here, f), join(out, f));
  if (test) testSynth(target, include);
  // the download: the module's folder, to put in HO[LO] Engine's add-ons folder
  const zip = join(dist, `holo-vst2-${target}.zip`);
  rmSync(zip, { force: true });
  const files = [m.exe, 'module.json', 'README.md', 'LICENSE', 'NOTICE.md'];
  if (process.platform === 'win32')
    execFileSync('powershell', ['-NoProfile', '-Command', `Compress-Archive -Path ${files.map((f) => `'${join(out, f)}'`).join(',')} -DestinationPath '${zip}'`], { stdio: 'inherit' });
  else {
    // (zip where there is one; else Python's, which every Mac and most Linuxes have)
    try {
      execFileSync('zip', ['-q', '-j', zip, ...files.map((f) => join(out, f))], { stdio: 'inherit' });
    } catch {
      execFileSync('python3', ['-m', 'zipfile', '-c', zip, ...files], { cwd: out, stdio: 'inherit' });
    }
  }
  console.log(`built ${out}`);
}
