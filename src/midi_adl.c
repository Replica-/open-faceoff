/* Built-in OPL3 FM synth (libADLMIDI). Needs no external files, and sounds
 * like the AdLib card the original game supported. */
#include "midi_out.h"

#include <SDL3/SDL.h>
#include <adlmidi.h>

static void adl_short(void *ud, uint8_t st, uint8_t d1, uint8_t d2) {
  struct ADL_MIDIPlayer *p = ud;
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

static void adl_sysex(void *ud, const uint8_t *msg, size_t len) { adl_rt_systemExclusive(ud, msg, len); }

static void adl_gen(void *ud, int16_t *stereo, int frames) { adl_generate(ud, frames * 2, stereo); }

static void adl_close_cb(void *ud) { adl_close(ud); }

bool midiout_open_adlmidi(MidiOut *out, int bank, int sample_rate) {
  struct ADL_MIDIPlayer *p = adl_init(sample_rate);
  if (!p) { SDL_Log("adlmidi: %s", adl_errorString()); return false; }
  if (adl_setBank(p, bank) < 0) SDL_Log("adlmidi: bank %d: %s (using default)", bank, adl_errorInfo(p));
  adl_setNumChips(p, 2);
  *out = (MidiOut){ .ud = p, .sample_rate = sample_rate, .short_msg = adl_short,
                    .sysex = adl_sysex, .generate = adl_gen, .close = adl_close_cb };
  SDL_Log("music: OPL3 synth (libADLMIDI), bank %d", bank);
  return true;
}
