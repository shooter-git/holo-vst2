// holo-vst2: VST 2.x plugins for HO[LO] Engine, as a format module built from HO[LO]'s plugin helper
// (holo-desk's apps/companion/plugins, compiled with HOLO_EXTRA_FORMATS and this file).
//
// The VST 2.x interface is declared by Xaymar's clean-room vst2sdk (BSD-3-Clause), fetched by the
// build at a pinned commit. "VST" is a trademark of Steinberg Media Technologies GmbH: it names the
// format here, nothing more.
//
// What it does, as HO[LO]'s own formats do: a scan finds a plugin file's plugins (each of a shell's
// too), a load makes one, and the helper plays it a block at a time; its state is its own chunk (or,
// for a plugin without chunks, every parameter's value), set back whole; its window opens into the
// helper's.

#include <cctype>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "instance.h"
#include "lib.h"
// (one calling convention on 64-bit systems: __cdecl means nothing outside Windows' compilers)
#if !defined(_WIN32) && !defined(__cdecl)
#define __cdecl
#endif
#include "vst.h"

namespace holo {

namespace {

/** The event list a plugin reads: a count, a pointer-sized gap, then the events' pointers in place. */
struct EventBlock {
  int32_t count;
  intptr_t reserved;
  vst_event_t *events[HP_MAX_EVENTS + 2];
};

/** The song's place, as a VST 2 plugin asks for it (its host's getTime). */
struct TimeInfo {
  double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
  int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};
enum : int32_t {
  TI_CHANGED = 1,
  TI_PLAYING = 2,
  TI_CYCLE = 4,
  TI_RECORDING = 8,
  TI_PPQ = 1 << 9,
  TI_TEMPO = 1 << 10,
  TI_BARS = 1 << 11,
  TI_CYCLE_POS = 1 << 12,
  TI_SIG = 1 << 13,
};

constexpr int32_t OP_GET_TIME = 0x07;
constexpr int32_t OP_PROCESS_LEVEL = 0x17;
constexpr int32_t SHELL_CATEGORY = 10;

std::string text(const char *s, size_t n) {
  size_t len = 0;
  while (len < n && s[len]) len++;
  std::string out(s, len);
  while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
  return out;
}

/**
 * The name to list a plugin by. A plugin that comes as several files under one name (an instrument and
 * its multi-out or effect versions) is told apart by its file: "Synth 8out" and "Synth FX" rather than
 * three "Synth"s. That's only when the file's name is the plugin's own with words added, and only words
 * that aren't about the build ("x64", "64bit", "VST"); a plugin's own name stays otherwise.
 */
std::string listedName(const std::string &own, const std::string &path) {
  std::string base = path;
  while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
  base = base.substr(base.find_last_of("/\\") + 1);
  size_t dot = base.find_last_of('.');
  if (dot != std::string::npos && dot > 0) base = base.substr(0, dot);
  if (own.empty()) return base;
  if (base.size() <= own.size()) return own;
  for (size_t i = 0; i < own.size(); i++)
    if (tolower((unsigned char)base[i]) != tolower((unsigned char)own[i])) return own;
  static const char *const build[] = {"x64", "x86", "64", "32", "64bit", "32bit", "bit", "win64", "win32", "amd64",
                                      "arm64", "vst", "vst2", "vsti", "vst64", "universal", "ub"};
  const std::string rest = base.substr(own.size());
  const std::string seps = " _-.()[]";
  std::string added;
  for (size_t at = 0; at < rest.size();) {
    size_t end = rest.find_first_of(seps, at);
    if (end == std::string::npos) end = rest.size();
    std::string word = rest.substr(at, end - at);
    std::string low = word;
    for (char &c : low) c = (char)tolower((unsigned char)c);
    bool noise = word.empty();
    for (const char *b : build) noise = noise || low == b;
    if (!noise) added += (added.empty() ? "" : " ") + word;
    at = end + 1;
  }
  if (added.empty()) return own;
  return own + (seps.find(rest[0]) != std::string::npos ? " " : "") + added;
}

std::string hex8(int32_t id) {
  char b[16];
  snprintf(b, sizeof b, "%08X", (unsigned)id);
  return b;
}

class Vst2Instance;

/** The plugin being made, for the host callback that comes before it's ours (and a shell's choice). */
thread_local Vst2Instance *making = nullptr;
thread_local int32_t makingShellId = 0;

intptr_t VST_FUNCTION_INTERFACE hostCallback(vst_effect_t *effect, int32_t opcode, int32_t index, int64_t value,
                                             const char *ptr, float opt);

class Vst2Instance final : public Instance {
 public:
  Library lib;
  vst_effect_t *fx = nullptr;
  double rate = 48000;
  uint32_t maxFrames = HP_BLOCK;
  bool active = false, offline = false;
  int32_t shellId = 0;
  TimeInfo time{};
  std::vector<float *> inPtrs, outPtrs;
  std::vector<std::vector<float>> scratch;
  std::vector<float> silence;
  std::vector<vst_event_midi_t> midi;
  EventBlock block{};
  std::mutex pendingMu;
  std::vector<std::pair<uint32_t, float>> pending;
  int editorW = 0, editorH = 0;
  bool editorOpenNow = false;

  ~Vst2Instance() override {
    if (fx) {
      if (editorOpenNow) control(VST_EFFECT_OPCODE_EDITOR_CLOSE, 0, 0, nullptr, 0);
      if (active) deactivate();
      control(VST_EFFECT_OPCODE_DESTROY, 0, 0, nullptr, 0);
      fx = nullptr;
    }
  }

  intptr_t control(int32_t op, int32_t index, intptr_t value, void *ptr, float opt) {
    return fx ? fx->control(fx, op, index, value, ptr, opt) : 0;
  }

  /** Made from the file's entry point (a shell's plugin chosen by `shell`), and opened. */
  bool make(const std::string &path, int32_t shell, std::string &error) {
    if (!lib.open(path, error)) return false;
    using Entry = vst_effect_t *(VST_FUNCTION_INTERFACE *)(vst_host_callback_t);
    auto entry = (Entry)lib.function("VSTPluginMain");
    if (!entry) entry = (Entry)lib.function("main_macho");
    if (!entry) entry = (Entry)lib.function("main");
    if (!entry) {
      error = "it isn't a VST 2 plugin (no VSTPluginMain)";
      return false;
    }
    making = this;
    makingShellId = shell;
    fx = entry(hostCallback);
    making = nullptr;
    if (!fx || fx->magic_number != VST_MAGICNUMBER) {
      error = "its entry point made no plugin";
      fx = nullptr;
      return false;
    }
    fx->host_internal = this;
    shellId = shell;
    control(VST_EFFECT_OPCODE_INITIALIZE, 0, 0, nullptr, 0);
    describe(path);
    return true;
  }

  std::string str(int32_t op, int32_t index = 0, size_t n = 256) {
    std::vector<char> buf(n + 1, 0);
    control(op, index, 0, buf.data(), 0);
    return text(buf.data(), n);
  }

  void describe(const std::string &path) {
    desc.format = "vst2";
    desc.uid = shellId ? hex8(fx->unique_id) + ":" + hex8(shellId) : hex8(fx->unique_id);
    desc.name = str(VST_EFFECT_OPCODE_EFFECT_NAME);
    // (a shell's plugins are named by the shell, in Vst2Format::scan)
    if (!shellId || desc.name.empty()) desc.name = listedName(desc.name, path);
    desc.vendor = str(VST_EFFECT_OPCODE_VENDOR_NAME);
    int32_t v = (int32_t)control(VST_EFFECT_OPCODE_GETVENDORVERSION, 0, 0, nullptr, 0);
    desc.version = v > 0 ? std::to_string(v) : std::to_string(fx->version);
    bool synth = (fx->flags & VST_EFFECT_FLAG_INSTRUMENT) != 0;
    desc.kind = synth ? "instrument" : "effect";
    desc.category = synth ? "Instrument" : "Effect";
    desc.ins.clear();
    desc.outs.clear();
    for (int32_t c = 0; c < fx->num_inputs; c += 2)
      desc.ins.push_back({c == 0 ? "Input" : "Input " + std::to_string(c / 2 + 1), std::min(2, fx->num_inputs - c), c == 0});
    for (int32_t c = 0; c < fx->num_outputs; c += 2)
      desc.outs.push_back({c == 0 ? "Output" : "Output " + std::to_string(c / 2 + 1), std::min(2, fx->num_outputs - c), c == 0});
    desc.midiIn = synth || control(VST_EFFECT_OPCODE_SUPPORTS, 0, 0, (void *)"receiveVstMidiEvent", 0) == 1;
    desc.midiOut = control(VST_EFFECT_OPCODE_SUPPORTS, 0, 0, (void *)"sendVstMidiEvent", 0) == 1;
    desc.editor = (fx->flags & VST_EFFECT_FLAG_EDITOR) != 0;
    desc.offline = true;
    desc.extra.set("chunks", (fx->flags & VST_EFFECT_FLAG_CHUNKS) != 0);
    desc.extra.set("id", hex8(fx->unique_id));
  }

  // ---- main thread ----

  bool activate(double r, uint32_t mf, bool off, std::string &error) override {
    (void)error;
    if (active) deactivate();
    rate = r;
    maxFrames = std::max<uint32_t>(mf, HP_BLOCK);
    offline = off;
    control(VST_EFFECT_OPCODE_SET_SAMPLE_RATE, 0, 0, nullptr, (float)rate);
    control(VST_EFFECT_OPCODE_SET_BLOCK_SIZE, 0, (intptr_t)maxFrames, nullptr, 0);
    inPtrs.assign(std::max(0, fx->num_inputs), nullptr);
    outPtrs.assign(std::max(0, fx->num_outputs), nullptr);
    scratch.assign(std::max(2, fx->num_outputs), std::vector<float>(maxFrames, 0.f));
    silence.assign(maxFrames, 0.f);
    midi.assign(HP_MAX_EVENTS, vst_event_midi_t{});
    control(VST_EFFECT_OPCODE_SUSPEND_RESUME, 0, 1, nullptr, 0);
    control(VST_EFFECT_OPCODE_PROCESS_BEGIN, 0, 0, nullptr, 0);
    active = true;
    return true;
  }

  void deactivate() override {
    if (!active) return;
    control(VST_EFFECT_OPCODE_PROCESS_END, 0, 0, nullptr, 0);
    control(VST_EFFECT_OPCODE_SUSPEND_RESUME, 0, 0, nullptr, 0);
    active = false;
  }

  std::vector<ParamInfo> params() override {
    std::vector<ParamInfo> out;
    for (int32_t i = 0; i < fx->num_params; i++) {
      ParamInfo p;
      p.id = (uint32_t)i;
      p.key = std::to_string(i);
      p.name = str(VST_EFFECT_OPCODE_PARAM_GET_NAME, i, 64);
      if (p.name.empty()) p.name = "Parameter " + std::to_string(i + 1);
      p.unit = str(VST_EFFECT_OPCODE_PARAM_GET_LABEL, i, 64);
      p.min = 0;
      p.max = 1;
      p.def = fx->get_parameter(fx, (uint32_t)i);
      // (many plugins answer canBeAutomated for none: every parameter is taken to be)
      p.automatable = true;
      out.push_back(p);
    }
    return out;
  }

  double paramGet(uint32_t index) override {
    return index < (uint32_t)fx->num_params ? fx->get_parameter(fx, index) : 0;
  }

  void paramSet(uint32_t index, double value) override {
    if (index >= (uint32_t)fx->num_params) return;
    if (!active) {
      fx->set_parameter(fx, index, (float)value);
      return;
    }
    // (heard from the next block, set where its audio thread plays it)
    std::lock_guard<std::mutex> l(pendingMu);
    pending.emplace_back(index, (float)value);
  }

  std::string paramText(uint32_t index, double value) override {
    if (index >= (uint32_t)fx->num_params) return "";
    // (VST 2 says a parameter's text as it stands: for another value, a number)
    float now = fx->get_parameter(fx, index);
    if (std::fabs(now - value) > 1e-6) {
      char b[32];
      snprintf(b, sizeof b, "%.3f", value);
      return b;
    }
    std::string v = str(VST_EFFECT_OPCODE_PARAM_GET_VALUE, (int32_t)index, 64);
    std::string unit = str(VST_EFFECT_OPCODE_PARAM_GET_LABEL, (int32_t)index, 64);
    return unit.empty() ? v : v + " " + unit;
  }

  /** "HV2C" and its bank chunk; or "HV2P" and every parameter's value (a plugin without chunks). */
  bool stateGet(std::string &bytes) override {
    if (fx->flags & VST_EFFECT_FLAG_CHUNKS) {
      void *data = nullptr;
      intptr_t n = control(VST_EFFECT_OPCODE_GET_CHUNK_DATA, 0, 0, &data, 0);
      if (n > 0 && data) {
        bytes.assign("HV2C");
        bytes.append((const char *)data, (size_t)n);
        return true;
      }
    }
    bytes.assign("HV2P");
    for (int32_t i = 0; i < fx->num_params; i++) {
      float v = fx->get_parameter(fx, (uint32_t)i);
      bytes.append((const char *)&v, sizeof v);
    }
    return true;
  }

  bool stateSet(const std::string &bytes, std::string &error) override {
    if (bytes.size() < 4) {
      error = "not a VST 2 plugin's state";
      return false;
    }
    std::string tag = bytes.substr(0, 4);
    if (tag == "HV2C") {
      std::string chunk = bytes.substr(4);
      control(VST_EFFECT_OPCODE_SET_CHUNK_DATA, 0, (intptr_t)chunk.size(), (void *)chunk.data(), 0);
      return true;
    }
    if (tag == "HV2P") {
      size_t n = (bytes.size() - 4) / sizeof(float);
      for (size_t i = 0; i < n && i < (size_t)fx->num_params; i++) {
        float v;
        memcpy(&v, bytes.data() + 4 + i * sizeof(float), sizeof v);
        fx->set_parameter(fx, (uint32_t)i, v);
      }
      return true;
    }
    error = "not a VST 2 plugin's state";
    return false;
  }

  uint32_t latency() override { return fx->delay > 0 ? (uint32_t)fx->delay : 0; }

  uint32_t tail() override {
    intptr_t t = control(VST_EFFECT_OPCODE_GETTAILSAMPLES, 0, 0, nullptr, 0);
    return t > 1 ? (uint32_t)t : 0;
  }

  void idle() override {
    if (editorOpenNow) control(VST_EFFECT_OPCODE_EDITOR_KEEP_ALIVE, 0, 0, nullptr, 0);
  }

  bool hasEditor() override { return (fx->flags & VST_EFFECT_FLAG_EDITOR) != 0; }

  bool editorOpen(void *parent, int &width, int &height) override {
    if (!hasEditor()) return false;
    vst_rect_t *rect = nullptr;
    // (some say their size only once open, some only before)
    control(VST_EFFECT_OPCODE_EDITOR_GET_RECT, 0, 0, &rect, 0);
    control(VST_EFFECT_OPCODE_EDITOR_OPEN, 0, 0, parent, 0);
    rect = nullptr;
    control(VST_EFFECT_OPCODE_EDITOR_GET_RECT, 0, 0, &rect, 0);
    if (rect) {
      width = rect->right - rect->left;
      height = rect->bottom - rect->top;
    }
    if (width <= 0 || height <= 0) {
      width = 640;
      height = 480;
    }
    editorW = width;
    editorH = height;
    editorOpenNow = true;
    return true;
  }

  void editorClose() override {
    if (!editorOpenNow) return;
    control(VST_EFFECT_OPCODE_EDITOR_CLOSE, 0, 0, nullptr, 0);
    editorOpenNow = false;
  }

  // ---- audio thread ----

  void process(hp_slot *s, float *const *in, uint32_t nIn, float *const *out, uint32_t nOut) override {
    auto &c = s->ctl;
    uint32_t frames = std::min<uint32_t>(c.frames, HP_BLOCK);
    if (!active) {
      for (uint32_t k = 0; k < nOut; k++) memset(out[k], 0, frames * sizeof(float));
      c.status = HP_ST_SILENT;
      return;
    }
    // the song's place, for getTime
    auto &tr = c.transport;
    time.samplePos = tr.frame;
    time.sampleRate = rate;
    time.ppqPos = tr.ppq;
    time.tempo = tr.tempo > 0 ? tr.tempo : 120;
    time.barStartPos = tr.bar_ppq;
    time.cycleStartPos = tr.cycle_start;
    time.cycleEndPos = tr.cycle_end;
    time.timeSigNumerator = tr.num > 0 ? tr.num : 4;
    time.timeSigDenominator = tr.den > 0 ? tr.den : 4;
    int32_t f = TI_PPQ | TI_TEMPO | TI_BARS | TI_SIG | TI_CYCLE_POS;
    if (tr.flags & HP_TR_PLAYING) f |= TI_PLAYING;
    if (tr.flags & HP_TR_RECORDING) f |= TI_RECORDING;
    if (tr.flags & HP_TR_CYCLE) f |= TI_CYCLE;
    time.flags = f;
    // parameters: what its window or HO[LO] set, then the block's own (VST 2 takes them before the block)
    {
      std::lock_guard<std::mutex> l(pendingMu);
      for (auto &p : pending) fx->set_parameter(fx, p.first, p.second);
      pending.clear();
    }
    uint32_t np = std::min<uint32_t>(c.n_params, HP_MAX_PARAMS);
    for (uint32_t i = 0; i < np; i++) {
      auto &p = s->params[i];
      if (p.index < (uint32_t)fx->num_params) fx->set_parameter(fx, p.index, (float)p.value);
    }
    // events: the block's notes and controllers as MIDI
    uint32_t ne = std::min<uint32_t>(c.n_events, HP_MAX_EVENTS);
    int32_t count = 0;
    if (c.flags & HP_RUN_RESET) {
      for (int ch = 0; ch < 16 && count < (int32_t)HP_MAX_EVENTS; ch++) addMidi(count, 0, 0xB0 | ch, 123, 0);
    }
    for (uint32_t i = 0; i < ne && count < (int32_t)HP_MAX_EVENTS; i++) {
      const hp_event &e = s->events[i];
      uint32_t off = std::min<uint32_t>(e.offset, frames ? frames - 1 : 0);
      uint8_t ch = e.channel & 15;
      switch (e.type) {
        case HP_EV_NOTE_ON:
          addMidi(count, off, 0x90 | ch, e.key & 127, (int)std::lround(std::max(1.f, std::min(127.f, e.value * 127.f))));
          break;
        case HP_EV_NOTE_OFF:
          addMidi(count, off, 0x80 | ch, e.key & 127, 0);
          break;
        case HP_EV_CC:
          addMidi(count, off, 0xB0 | ch, e.key & 127, (int)std::lround(std::max(0.f, std::min(1.f, e.value)) * 127.f));
          break;
        case HP_EV_BEND: {
          int v = (int)std::lround((std::max(-1.f, std::min(1.f, e.value)) + 1.f) * 8191.5f);
          v = std::max(0, std::min(16383, v));
          addMidi(count, off, 0xE0 | ch, v & 127, (v >> 7) & 127);
          break;
        }
        case HP_EV_PRESSURE:
          addMidi(count, off, 0xD0 | ch, (int)std::lround(std::max(0.f, std::min(1.f, e.value)) * 127.f), 0);
          break;
        case HP_EV_POLY:
          addMidi(count, off, 0xA0 | ch, e.key & 127, (int)std::lround(std::max(0.f, std::min(1.f, e.value)) * 127.f));
          break;
        case HP_EV_PROGRAM:
          addMidi(count, off, 0xC0 | ch, e.key & 127, 0);
          break;
        case HP_EV_MIDI:
          addMidi(count, off, e.data & 0xff, (e.data >> 8) & 0x7f, (e.data >> 16) & 0x7f);
          break;
        case HP_EV_ALL_OFF:
          addMidi(count, off, 0xB0 | ch, 123, 0);
          break;
        default:
          break;
      }
    }
    block.count = count;
    block.reserved = 0;
    if (count) control(VST_EFFECT_OPCODE_EVENT, 0, 0, &block, 0);
    // audio: HO[LO]'s channels in order across the plugin's
    for (size_t k = 0; k < inPtrs.size(); k++) inPtrs[k] = k < nIn ? in[k] : silence.data();
    for (size_t k = 0; k < outPtrs.size(); k++) {
      outPtrs[k] = k < nOut ? out[k] : scratch[k % scratch.size()].data();
      memset(outPtrs[k], 0, frames * sizeof(float));
    }
    if (fx->flags & VST_EFFECT_FLAG_SUPPORTS_FLOAT && fx->process_float)
      fx->process_float(fx, (const float *const *)inPtrs.data(), outPtrs.data(), (int32_t)frames);
    else if (fx->process)
      fx->process(fx, (const float *const *)inPtrs.data(), outPtrs.data(), (int32_t)frames);
    for (size_t k = outPtrs.size(); k < nOut; k++) memset(out[k], 0, frames * sizeof(float));
    c.status = HP_ST_OK;
  }

  void addMidi(int32_t &count, uint32_t offset, int status, int d1, int d2) {
    vst_event_midi_t &m = midi[(size_t)count];
    memset(&m, 0, sizeof m);
    m.event.type = VST_EVENT_TYPE_MIDI;
    m.event.size = (int32_t)sizeof m;
    m.event.offset = (int32_t)offset;
    m.midi.data[0] = (char)status;
    m.midi.data[1] = (char)d1;
    m.midi.data[2] = (char)d2;
    block.events[count] = &m.event;
    count++;
  }

  // ---- what the plugin asks of its host ----

  intptr_t asked(int32_t op, int32_t index, int64_t value, const char *ptr, float opt) {
    (void)opt;
    switch (op) {
      case VST_HOST_OPCODE_AUTOMATE:
        // a parameter moved in its window (or by itself): heard, and its state kept soon
        if (events.paramEdited) events.paramEdited((uint32_t)index, opt);
        if (events.dirty) events.dirty();
        return 0;
      case VST_HOST_OPCODE_IO_MODIFIED:
        if (events.latencyChanged) events.latencyChanged();
        return 1;
      case VST_HOST_OPCODE_EDITOR_RESIZE:
        if (events.resizeRequest) events.resizeRequest(index, (int)value);
        return 1;
      case VST_HOST_OPCODE_EDITOR_UPDATE:
        if (events.dirty) events.dirty();
        return 1;
      case OP_GET_TIME:
        return (intptr_t)&time;
      case VST_HOST_OPCODE_GET_SAMPLE_RATE:
        return (intptr_t)rate;
      case VST_HOST_OPCODE_GET_BLOCK_SIZE:
        return (intptr_t)maxFrames;
      case OP_PROCESS_LEVEL:
        return audio::onAudioThread() ? (offline ? 4 : 2) : 1;
      default:
        (void)ptr;
        return 0;
    }
  }
};

intptr_t VST_FUNCTION_INTERFACE hostCallback(vst_effect_t *effect, int32_t opcode, int32_t index, int64_t value,
                                             const char *ptr, float opt) {
  // what any host says (asked before the plugin is ours too)
  switch (opcode) {
    case VST_HOST_OPCODE_VST_VERSION:
      return 2400;
    case VST_HOST_OPCODE_CURRENT_EFFECT_ID:
      // (a shell asks which of its plugins to make)
      return making ? makingShellId : 0;
    case VST_HOST_OPCODE_KEEPALIVE_OR_IDLE:
      return 0;
    case VST_HOST_OPCODE_VENDOR_NAME:
      if (ptr) strncpy((char *)ptr, "HO[LO]", 64);
      return 1;
    case VST_HOST_OPCODE_PRODUCT_NAME:
      if (ptr) strncpy((char *)ptr, "HO[LO] Engine", 64);
      return 1;
    case VST_HOST_OPCODE_VENDOR_VERSION:
      return 1;
    case VST_HOST_OPCODE_LANGUAGE:
      return 1;
    case VST_HOST_OPCODE_SUPPORTS: {
      if (!ptr) return 0;
      static const char *yes[] = {"sendVstEvents",   "sendVstMidiEvent", "sendVstTimeInfo",   "receiveVstEvents",
                                  "receiveVstMidiEvent", "sizeWindow",   "startStopProcess", "supplyIdle",
                                  "shellCategory"};
      for (const char *y : yes)
        if (!strcmp(ptr, y)) return 1;
      return 0;
    }
    default:
      break;
  }
  Vst2Instance *inst = effect && effect->host_internal ? (Vst2Instance *)effect->host_internal : making;
  return inst ? inst->asked(opcode, index, value, ptr, opt) : 0;
}

class Vst2Format final : public Format {
 public:
  const char *id() const override { return "vst2"; }

  bool scan(const std::string &path, std::vector<PluginDesc> &found, std::string &error) override {
    auto first = std::make_unique<Vst2Instance>();
    if (!first->make(path, 0, error)) return false;
    intptr_t cat = first->control(VST_EFFECT_OPCODE_CATEGORY, 0, 0, nullptr, 0);
    if (cat != SHELL_CATEGORY) {
      first->desc.path = path;
      first->desc.archs.push_back(machineArchs(path));
      found.push_back(first->desc);
      return true;
    }
    // a shell: each plugin in it, by the id it gives
    std::vector<std::pair<int32_t, std::string>> inside;
    for (int i = 0; i < 4096; i++) {
      char name[256] = {0};
      intptr_t sub = first->control(VST_EFFECT_OPCODE_CONTAINER_NEXT_EFFECT_ID, 0, 0, name, 0);
      if (!sub) break;
      inside.emplace_back((int32_t)sub, text(name, sizeof name));
    }
    first.reset();
    for (auto &[sub, name] : inside) {
      auto one = std::make_unique<Vst2Instance>();
      std::string err;
      if (!one->make(path, sub, err)) continue;
      if (!name.empty()) one->desc.name = name;
      one->desc.path = path;
      one->desc.archs.push_back(machineArchs(path));
      found.push_back(one->desc);
    }
    return true;
  }

  std::unique_ptr<Instance> load(const std::string &path, const std::string &uid, std::string &error) override {
    int32_t shell = 0;
    size_t colon = uid.find(':');
    if (colon != std::string::npos) shell = (int32_t)strtoul(uid.substr(colon + 1).c_str(), nullptr, 16);
    auto inst = std::make_unique<Vst2Instance>();
    if (!inst->make(path, shell, error)) return nullptr;
    inst->desc.path = path;
    return inst;
  }
};

}  // namespace

std::vector<Format *> extraFormats() {
  static Vst2Format f;
  return {&f};
}

}  // namespace holo
