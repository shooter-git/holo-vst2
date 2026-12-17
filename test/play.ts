/**
 * holo-vst2, hosted as HO[LO] Engine hosts it: a HO[LO] Desk checkout's own plugin code (HOLO_DESK:
 * its folder) finds this module by its module.json, scans the test synth through it, loads it in a
 * helper of its own, plays a note (its sine, exactly), and keeps and gives back its sound.
 *
 *   HOLO_DESK=../holo-desk node test/play.ts
 *
 * The checkout's native piece is built first (`node apps/companion/build.mjs`), and this module and the
 * test synth (`node build.mjs --test`).
 */
import assert from 'node:assert/strict';
import { cpSync, mkdirSync, mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const desk = resolve(process.env.HOLO_DESK ?? '../holo-desk');
const here = resolve(import.meta.dirname, '..');
const target = process.platform === 'darwin' ? 'darwin' : `${process.platform}-${process.arch}`;
const exe = join(here, 'dist', target, `holo-vst2${process.platform === 'win32' ? '.exe' : ''}`);
const plugins = join(here, 'dist', target, 'test');
const ext = process.platform === 'win32' ? '.dll' : process.platform === 'darwin' ? '.vst' : '.so';

const from = (p: string) => import(pathToFileURL(join(desk, p)).href);
const { loadNative, nativeName } = await from('apps/companion/src/native.ts');
const { PluginBridge } = await from('apps/companion/src/plugins/bridge.ts');
const { PluginCatalog } = await from('apps/companion/src/plugins/catalog.ts');
const { PluginHub } = await from('apps/companion/src/plugins/hub.ts');
const { findModules } = await from('apps/companion/src/plugins/modules.ts');
const { EventList } = await from('packages/engine/src/midifx.ts');
const { EV_ON } = await from('packages/engine/src/protocol.ts');

const RATE = 48000;
const BLOCK = 128;
const sine = (key: number, frames: number, gain: number) => {
  const out = new Float32Array(frames);
  const f = 440 * 2 ** ((key - 69) / 12);
  let phase = 0;
  for (let i = 0; i < frames; i++) {
    out[i] = Math.sin(phase) * gain;
    phase += (2 * Math.PI * f) / RATE;
    if (phase > 2 * Math.PI) phase -= 2 * Math.PI;
  }
  return out;
};
const maxDiff = (a: Float32Array, b: Float32Array) => {
  let d = 0;
  for (let i = 0; i < Math.min(a.length, b.length); i++) d = Math.max(d, Math.abs((a[i] as number) - (b[i] as number)));
  return d;
};
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

// the module, as a user puts it in HO[LO] Engine's add-ons folder
const addons = mkdtempSync(join(tmpdir(), 'holo-vst2-'));
mkdirSync(join(addons, 'vst2'));
writeFileSync(
  join(addons, 'vst2', 'module.json'),
  JSON.stringify({ format: 'vst2', name: 'VST2', protocol: 1, exe, ext: [ext], folders: [plugins] }),
);
const said: string[] = [];
const modules = findModules([addons], ['vst3', 'clap', 'au', 'lv2'], (l: string) => said.push(l));
assert.equal(modules.length, 1, said.join('\n'));

const catalog = new PluginCatalog({ exe: '/nonexistent', file: null, formats: () => modules });
await catalog.scan();
const synth = catalog.plugins().find((p: { name: string }) => p.name === 'HO[LO] Test VST2 Synth');
assert.ok(synth, `the test synth wasn't found: ${JSON.stringify(catalog.blocked())}`);
assert.equal(synth.format, 'vst2');
console.log(`found: ${synth.name} (${synth.format}:${synth.uid})`);

// a plugin that comes as several files under one name is listed by its files' added words, not the build's
const named = mkdtempSync(join(tmpdir(), 'holo-vst2-names-'));
const files = { [`${synth.name} 8out_x64${ext}`]: `${synth.name} 8out`, [`${synth.name}_x64${ext}`]: synth.name };
for (const file of Object.keys(files)) cpSync(synth.path, join(named, file), { recursive: true });
const addons2 = mkdtempSync(join(tmpdir(), 'holo-vst2-'));
mkdirSync(join(addons2, 'vst2'));
writeFileSync(join(addons2, 'vst2', 'module.json'), JSON.stringify({ format: 'vst2', name: 'VST2', protocol: 1, exe, ext: [ext], folders: [named] }));
const byFile = new PluginCatalog({ exe: '/nonexistent', file: null, formats: () => findModules([addons2], ['vst3', 'clap', 'au', 'lv2'], () => {}) });
await byFile.scan();
for (const [file, name] of Object.entries(files))
  assert.equal(byFile.plugins().find((p: { path: string }) => p.path === join(named, file))?.name, name, file);
console.log(`named by their files: ${Object.values(files).join(', ')}`);

const native = loadNative(join(desk, 'apps/companion/native/build', nativeName()));
const posted: { type: string; key?: string; status?: string; params?: { index: number; name: string }[]; state?: Uint8Array }[] = [];
let bridge: InstanceType<typeof PluginBridge> | null = null;
const hub = new PluginHub({
  exe: '/nonexistent',
  catalog,
  host: { id: 'hst_test', name: 'Test', platform: process.platform },
  post: (m: (typeof posted)[number]) => posted.push(m),
  toBridge: (m: { type: string; key: string }) => {
    if (m.type === 'hostedAttach') bridge?.attach(m);
  },
  log: () => {},
  saveAfterMs: 100,
});
bridge = new PluginBridge(native, () => {});
bridge.budgetUs = 1e6;
const spec = { key: 't:a', format: 'vst2', uid: synth.uid, name: synth.name, vendor: synth.vendor, kind: 'instrument' };
const ready = async () => {
  for (let i = 0; i < 300; i++) {
    if (posted.some((m) => m.type === 'hostedStatus' && m.status === 'ready')) return;
    await sleep(20);
  }
  throw new Error(`it didn't load: ${JSON.stringify(posted.filter((m) => m.type === 'hostedStatus'))}`);
};
const play = (blocks: number) => {
  const left = new Float32Array(blocks * BLOCK);
  const l = new Float32Array(BLOCK);
  const r = new Float32Array(BLOCK);
  const ev = new EventList();
  for (let b = 0; b < blocks; b++) {
    ev.clear();
    if (b === 0) ev.push(0, EV_ON, 69, 100);
    l.fill(0);
    r.fill(0);
    assert.ok(bridge?.start('t:a', BLOCK, ev, 0, null, null, b === 0));
    assert.ok(bridge?.finish('t:a', [l, r], BLOCK, true));
    left.set(l, b * BLOCK);
  }
  return left;
};
try {
  hub.sync([spec]);
  await ready();
  const left = play(8);
  assert.ok(maxDiff(left, sine(69, left.length, 0.5)) < 1e-5, 'a note plays its sine');
  console.log('a note plays its sine, exactly');

  // its sound kept: Gain moved, its state read, and set in a fresh instance
  const params = posted.findLast((m) => m.type === 'hostedStatus' && m.params)?.params ?? [];
  const gain = params.find((p) => p.name === 'Gain');
  assert.ok(gain, 'it lists its parameters');
  await hub.command(1, 't:a', 'set', { index: gain.index, value: 0.25 });
  // (a VST 2 plugin takes it at its next block, as HO[LO] Engine plays them all along)
  play(2);
  posted.length = 0;
  await hub.command(2, 't:a', 'state', {});
  for (let i = 0; i < 100 && !posted.some((m) => m.type === 'hostedState'); i++) await sleep(20);
  const kept = posted.find((m) => m.type === 'hostedState');
  assert.ok(kept?.state?.length, 'its state is kept');
  hub.sync([]);
  await sleep(300);
  posted.length = 0;
  hub.sync([{ ...spec, key: 't:a', state: kept.state, sha256: 'x' }]);
  await ready();
  const again = play(4);
  assert.ok(maxDiff(again, sine(69, again.length, 0.25)) < 1e-5, 'a fresh one plays with its kept sound');
  console.log('its sound, kept and given back to a fresh one');
  console.log('ok');
} finally {
  await hub.close();
}
