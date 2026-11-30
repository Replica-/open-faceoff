/* Built-in OPL3 FM synth (libADLMIDI). Needs no external files, and sounds
 * like the AdLib card the original game supported. With game voices on, the
 * songs' own AdLib patches (from their SysEx) replace the bank's instruments. */
#include "midi_out.h"

#include <SDL3/SDL.h>
#include <adlmidi.h>
#include <string.h>

/* Runtime bank holding the game's voices: program N = the voice for MIDI channel N. */
#define GAME_BANK_MSB 1
#define GAME_BANK_LSB 99

typedef struct {
  struct ADL_MIDIPlayer *p;
  ADL_Bank               game_bank;
} AdlOut;

static void adl_short(void *ud, uint8_t st, uint8_t d1, uint8_t d2) {
  struct ADL_MIDIPlayer *p = ((AdlOut *)ud)->p;
  uint8_t ch = st & 15;
  switch (st & 0xF0) {
  case 0x80: adl_rt_noteOff(p, ch, d1); break;
  case 0x90: if (d2) adl_rt_noteOn(p, ch, d1, d2); else adl_rt_noteOff(p, ch, d1); break;
  case 0xA0: adl_rt_noteAfterTouch(p, ch, d1, d2); break;
  case 0xB0: adl_rt_controllerChange(p, ch, d1, d2); break;
  case 0xC0: adl_rt_patchChange(p, ch, d1); break;
  case 0xD0: adl_rt_channelAfterTouch(p, ch, d1); break;
  case 0xE0: adl_rt_pitchBendML(p, ch, d2, d1); break;
  }
}

static void adl_sysex(void *ud, const uint8_t *msg, size_t len) { adl_rt_systemExclusive(((AdlOut *)ud)->p, msg, len); }

static void adl_gen(void *ud, int16_t *stereo, int frames) { adl_generate(((AdlOut *)ud)->p, frames * 2, stereo); }

static void adl_set_voice(void *ud, uint8_t ch, const OplVoice *v) {
  AdlOut *a = ud;
  ADL_Instrument ins;
  memset(&ins, 0, sizeof ins);
  ins.version = ADLMIDI_InstrumentVersion;
  ins.fb_conn1_C0 = v->c0;
  /* libADLMIDI order: operators[0] = carrier, [1] = modulator. */
  ins.operators[0] = (ADL_Operator){ v->c20, v->c40, v->c60, v->c80, v->cE0 };
  ins.operators[1] = (ADL_Operator){ v->m20, v->m40, v->m60, v->m80, v->mE0 };
  if (adl_setInstrument(a->p, &a->game_bank, ch & 15, &ins) < 0) {
    SDL_Log("adlmidi: set instrument: %s", adl_errorInfo(a->p));
    return;
  }
  adl_rt_bankChangeMSB(a->p, ch, GAME_BANK_MSB);
  adl_rt_bankChangeLSB(a->p, ch, GAME_BANK_LSB);
  adl_rt_patchChange(a->p, ch, ch & 15);
}

static void adl_close_cb(void *ud) {
  AdlOut *a = ud;
  adl_close(a->p);
  SDL_free(a);
}

bool midiout_open_adlmidi(MidiOut *out, int bank, int sample_rate, bool game_voices) {
  AdlOut *a = SDL_calloc(1, sizeof *a);
  if (!a) return false;
  a->p = adl_init(sample_rate);
  if (!a->p) { SDL_Log("adlmidi: %s", adl_errorString()); SDL_free(a); return false; }
  if (adl_setBank(a->p, bank) < 0) SDL_Log("adlmidi: bank %d: %s (using default)", bank, adl_errorInfo(a->p));
  adl_setNumChips(a->p, 2);

  if (game_voices) {
    /* Create the bank now, so the audio thread never allocates. */
    ADL_BankId id = { 0, GAME_BANK_MSB, GAME_BANK_LSB };
    if (adl_getBank(a->p, &id, ADLMIDI_Bank_Create, &a->game_bank) < 0) {
      SDL_Log("adlmidi: can't create the game voice bank: %s", adl_errorInfo(a->p));
      game_voices = false;
    }
  }

  *out = (MidiOut){ .ud = a, .sample_rate = sample_rate, .short_msg = adl_short, .sysex = adl_sysex,
                    .generate = adl_gen, .set_voice = game_voices ? adl_set_voice : NULL, .close = adl_close_cb };
  if (game_voices) SDL_Log("music: OPL3 synth with the game's AdLib instruments");
  else SDL_Log("music: OPL3 synth (libADLMIDI), bank %d", bank);
  return true;
}
