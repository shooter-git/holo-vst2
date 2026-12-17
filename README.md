# holo-vst2

VST 2.x plugins in [HO[LO] Desk](https://github.com/shooter-git/holo-desk): an add-on for HO[LO] Engine,
the app that plays HO[LO]'s sound and its installed plugins on the computer you play on. HO[LO] Engine
hosts VST3, CLAP, Audio Units and LV2 itself; plugins that only come as VST 2 (many older instruments
do) play through this add-on, with everything the others have: their own windows, every parameter,
their sound kept with the song, freezes, and the agent.

It's kept apart from HO[LO] Desk on purpose. VST 2's interface is no longer licensed by Steinberg; this
add-on is built on a clean-room description of it ([NOTICE.md](NOTICE.md)), and HO[LO] Desk itself
carries no VST 2 code.

## Installing it

It needs HO[LO] Engine 0.23.0 or later (HO[LO] Desk v0.23.0, the first with installed plugins); 0.24.0 or later keeps it up to date. One line
puts it in HO[LO] Engine's add-ons folder, checked against the release's sha256:

- **Windows** (PowerShell): `irm https://github.com/shooter-git/holo-vst2/releases/latest/download/install.ps1 | iex`
- **macOS and Linux** (a terminal): `curl -fsSL https://github.com/shooter-git/holo-vst2/releases/latest/download/install.sh | sh`

Then start HO[LO] Engine again. Its log says `Plugin format module: VST2`, and your VST 2 plugins are in
the studio's lists, marked VST2, after its next look (Settings › Plugins: **Look for new ones**).

By hand instead:

1. Download `holo-vst2-<your system>.zip` from the
   [releases](https://github.com/shooter-git/holo-vst2/releases/latest).
2. Unzip it into a folder of its own inside HO[LO] Engine's add-ons folder:
   - Windows: `%APPDATA%\HOLO Engine\addons\vst2\`
   - macOS: `~/Library/Application Support/HOLO Engine/addons/vst2/`
   - Linux: `~/.config/holo-engine/addons/vst2/`

   (or anywhere, with `HOLO_ENGINE_ADDONS` naming the folder that holds it).
3. Start HO[LO] Engine again.

It keeps itself up to date with HO[LO] Engine 0.24.0 or later: the Engine checks this repository's latest
release (its `holo-addon.json`), downloads the zip for its computer, checks it against the release's
sha256, and moves to it when nothing plays through it, looking at your VST 2 plugins again after. With an
older Engine, run the line above again (or unzip the new download over the add-on's folder) and start the
Engine again.

It looks in each system's usual VST 2 folders (`module.json` lists them); Settings › Plugins adds more.
A plugin with both a VST3 and a VST 2 version is listed in both; HO[LO] chooses VST3 first.

## How it works

It's HO[LO] Engine's own plugin helper, compiled with one more format (`src/fmt_vst2.cpp`), speaking
the same [helper protocol](https://github.com/shooter-git/holo-desk/blob/main/docs/plugins.md#for-format-module-authors-the-helper-protocol):

- A scan reads each plugin's name, maker, version, kind, inputs and outputs, editor, and the plugins
  inside a shell.
- A plugin that comes as several files under one name (an instrument and its multi-out or effect
  versions) is listed by its file: `Synth 8out` and `Synth FX`, not three `Synth`s. Only words the file
  adds count, and not ones about the build (`x64`, `64bit`, `VST`); every other plugin keeps its own name.
- Each block's notes and controllers go to the plugin as MIDI; the song's place (tempo, position, meter,
  cycle) is there when it asks.
- Its sound is its own chunk (`effGetChunk`), set back whole in a fresh instance; for a plugin without
  chunks, every parameter's value. HO[LO] sets again any parameter a chunk leaves out.
- Its window opens into HO[LO]'s, and follows the plugin when it resizes itself.

## Building it

```bash
HOLO_DESK=../holo-desk node build.mjs --test          # this computer
ZIG=/path/to/zig node build.mjs win32-x64 linux-x64    # Windows and Linux, from Linux
HOLO_DESK=../holo-desk node test/play.ts              # the test synth, played through HO[LO]'s own code
```

Without `HOLO_DESK`, the build fetches HO[LO] Desk at the commit it pins.

## License

MIT, like HO[LO] Desk. See [NOTICE.md](NOTICE.md) for what it's built on.
