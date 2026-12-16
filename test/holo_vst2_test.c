/* holo-vst2's test synth: a VST 2 instrument made for testing the module, never shipped. A sine for
 * each note held (A4 = 440 Hz), as loud as its Gain (0.5 at first), detuned by Detune (0.5: none,
 * 0 and 1: a semitone down and up); its state a chunk ("HTV2", then its three parameters). */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if !defined(_WIN32) && !defined(__cdecl)
#define __cdecl
#endif
#include "vst.h"

#if defined(_WIN32)
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

#define VOICES 16
#define PARAMS 3

typedef struct {
  int key;
  int on;
  double phase;
} voice;

typedef struct {
  struct vst_effect_t fx;
  vst_host_callback_t host;
  double rate;
  float param[PARAMS];
  voice v[VOICES];
  char chunk[4 + PARAMS * sizeof(float)];
  /* events of the block, by offset: [offset, status, d1, d2] */
  int ev[256][4];
  int nev;
} plug;

static const char *names[PARAMS] = {"Gain", "Detune", "Preset"};

static void copy(void *dst, const char *src, size_t n) {
  strncpy((char *)dst, src, n - 1);
  ((char *)dst)[n - 1] = 0;
}

static void apply(plug *p, int status, int d1, int d2) {
  int kind = status & 0xF0;
  if (kind == 0x90 && d2 > 0) {
    for (int i = 0; i < VOICES; i++)
      if (!p->v[i].on) {
        p->v[i].on = 1;
        p->v[i].key = d1;
        p->v[i].phase = 0;
        return;
      }
  } else if (kind == 0x80 || kind == 0x90) {
    for (int i = 0; i < VOICES; i++)
      if (p->v[i].on && p->v[i].key == d1) p->v[i].on = 0;
  } else if (kind == 0xB0 && d1 == 123) {
    for (int i = 0; i < VOICES; i++) p->v[i].on = 0;
  }
}

static intptr_t VST_FUNCTION_INTERFACE control(struct vst_effect_t *self, int32_t op, int32_t index, intptr_t value,
                                               void *ptr, float opt) {
  plug *p = (plug *)self;
  switch (op) {
    case VST_EFFECT_OPCODE_DESTROY:
      free(p);
      return 1;
    case VST_EFFECT_OPCODE_SET_SAMPLE_RATE:
      p->rate = opt;
      return 1;
    case VST_EFFECT_OPCODE_EFFECT_NAME:
      copy(ptr, "HO[LO] Test VST2 Synth", 64);
      return 1;
    case VST_EFFECT_OPCODE_VENDOR_NAME:
      copy(ptr, "HO[LO] Desk", 64);
      return 1;
    case VST_EFFECT_OPCODE_PRODUCT_NAME:
      copy(ptr, "HO[LO] Test VST2 Synth", 64);
      return 1;
    case VST_EFFECT_OPCODE_GETVENDORVERSION:
      return 1000;
    case VST_EFFECT_OPCODE_CATEGORY:
      return 2; /* a synth */
    case VST_EFFECT_OPCODE_PARAM_GET_NAME:
      if (index >= 0 && index < PARAMS) copy(ptr, names[index], 32);
      return 1;
    case VST_EFFECT_OPCODE_PARAM_GET_LABEL:
      copy(ptr, index == 1 ? "ct" : "", 8);
      return 1;
    case VST_EFFECT_OPCODE_PARAM_GET_VALUE: {
      char b[32];
      if (index == 1) snprintf(b, sizeof b, "%+.0f", (p->param[1] - 0.5) * 200);
      else if (index == 2) snprintf(b, sizeof b, "Preset %d", (int)lround(p->param[2] * 3) + 1);
      else snprintf(b, sizeof b, "%.3f", p->param[0]);
      copy(ptr, b, 32);
      return 1;
    }
    case VST_EFFECT_OPCODE_SUPPORTS:
      return ptr && (!strcmp((const char *)ptr, "receiveVstMidiEvent") || !strcmp((const char *)ptr, "receiveVstEvents"));
    case VST_EFFECT_OPCODE_EVENT: {
      struct {
        int32_t count;
        intptr_t reserved;
        struct vst_event_t *events[1];
      } *list = ptr;
      for (int32_t i = 0; i < list->count && p->nev < 256; i++) {
        struct vst_event_t *e = list->events[i];
        if (e->type != VST_EVENT_TYPE_MIDI) continue;
        union vst_event_midi_t *m = (union vst_event_midi_t *)e;
        p->ev[p->nev][0] = e->offset;
        p->ev[p->nev][1] = (unsigned char)m->midi.data[0];
        p->ev[p->nev][2] = (unsigned char)m->midi.data[1];
        p->ev[p->nev][3] = (unsigned char)m->midi.data[2];
        p->nev++;
      }
      return 1;
    }
    case VST_EFFECT_OPCODE_GET_CHUNK_DATA:
      memcpy(p->chunk, "HTV2", 4);
      memcpy(p->chunk + 4, p->param, sizeof p->param);
      *(void **)ptr = p->chunk;
      return sizeof p->chunk;
    case VST_EFFECT_OPCODE_SET_CHUNK_DATA:
      if (value == (intptr_t)sizeof p->chunk && !memcmp(ptr, "HTV2", 4)) memcpy(p->param, (char *)ptr + 4, sizeof p->param);
      return 1;
    default:
      return 0;
  }
}

static void VST_FUNCTION_INTERFACE set_parameter(struct vst_effect_t *self, uint32_t index, float value) {
  plug *p = (plug *)self;
  if (index < PARAMS) p->param[index] = value;
}

static float VST_FUNCTION_INTERFACE get_parameter(struct vst_effect_t *self, uint32_t index) {
  plug *p = (plug *)self;
  return index < PARAMS ? p->param[index] : 0;
}

static void VST_FUNCTION_INTERFACE process(struct vst_effect_t *self, const float *const *in, float **out, int32_t n) {
  (void)in;
  plug *p = (plug *)self;
  int e = 0;
  double detune = pow(2.0, ((p->param[1] - 0.5) * 200) / 1200.0);
  for (int32_t i = 0; i < n; i++) {
    while (e < p->nev && p->ev[e][0] <= i) {
      apply(p, p->ev[e][1], p->ev[e][2], p->ev[e][3]);
      e++;
    }
    double s = 0;
    for (int k = 0; k < VOICES; k++) {
      if (!p->v[k].on) continue;
      double f = 440.0 * pow(2.0, (p->v[k].key - 69) / 12.0) * detune;
      s += sin(p->v[k].phase) * p->param[0];
      p->v[k].phase += 2 * M_PI * f / p->rate;
      if (p->v[k].phase > 2 * M_PI) p->v[k].phase -= 2 * M_PI;
    }
    out[0][i] = (float)s;
    out[1][i] = (float)s;
  }
  while (e < p->nev) {
    apply(p, p->ev[e][1], p->ev[e][2], p->ev[e][3]);
    e++;
  }
  p->nev = 0;
}

EXPORT struct vst_effect_t *VSTPluginMain(vst_host_callback_t host) {
  plug *p = (plug *)calloc(1, sizeof(plug));
  p->host = host;
  p->rate = 48000;
  p->param[0] = 0.5f;
  p->param[1] = 0.5f;
  p->param[2] = 0;
  p->fx.magic_number = VST_MAGICNUMBER;
  p->fx.control = control;
  p->fx.process = process;
  p->fx.process_float = process;
  p->fx.set_parameter = set_parameter;
  p->fx.get_parameter = get_parameter;
  p->fx.num_programs = 1;
  p->fx.num_params = PARAMS;
  p->fx.num_inputs = 0;
  p->fx.num_outputs = 2;
  p->fx.flags = VST_EFFECT_FLAG_INSTRUMENT | VST_EFFECT_FLAG_SUPPORTS_FLOAT | VST_EFFECT_FLAG_CHUNKS;
  p->fx.unique_id = VST_FOURCC('H', 'T', 'V', '2');
  p->fx.version = 1000;
  return &p->fx;
}
