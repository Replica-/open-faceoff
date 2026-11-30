/* Windows MIDI output (winmm): Microsoft GS synth, VirtualMIDISynth,
 * Munt's MT-32 emulator, or a real device on a MIDI interface. */
#ifdef _WIN32
#include "midi_out.h"

#include <SDL3/SDL.h>
#include <windows.h>
#include <mmsystem.h>

static void win_short(void *ud, uint8_t st, uint8_t d1, uint8_t d2) {
  midiOutShortMsg((HMIDIOUT)ud, (DWORD)st | (DWORD)d1 << 8 | (DWORD)d2 << 16);
}

static void win_sysex(void *ud, const uint8_t *msg, size_t len) {
  HMIDIOUT h = (HMIDIOUT)ud;
  MIDIHDR hdr = { .lpData = (LPSTR)msg, .dwBufferLength = (DWORD)len, .dwBytesRecorded = (DWORD)len };
  if (midiOutPrepareHeader(h, &hdr, sizeof hdr) != MMSYSERR_NOERROR) return;
  if (midiOutLongMsg(h, &hdr, sizeof hdr) == MMSYSERR_NOERROR)
    for (int i = 0; i < 500 && !(hdr.dwFlags & MHDR_DONE); i++) Sleep(1);
  midiOutUnprepareHeader(h, &hdr, sizeof hdr);
}

static void win_close(void *ud) {
  midiOutReset((HMIDIOUT)ud);
  midiOutClose((HMIDIOUT)ud);
}

bool midiout_open_winmm(MidiOut *out, int device, bool mt32) {
  HMIDIOUT h;
  UINT id = device < 0 ? MIDI_MAPPER : (UINT)device;
  MMRESULT r = midiOutOpen(&h, id, 0, 0, CALLBACK_NULL);
  if (r != MMSYSERR_NOERROR) {
    SDL_Log("winmm: can't open MIDI device %d (error %u); try --list-midi", device, r);
    return false;
  }
  MIDIOUTCAPSA caps;
  if (midiOutGetDevCapsA((UINT_PTR)id, &caps, sizeof caps) == MMSYSERR_NOERROR)
    SDL_Log("music: MIDI device \"%s\" (%s mode)", caps.szPname, mt32 ? "MT-32" : "General MIDI");
  *out = (MidiOut){ .ud = h, .takes_mt32_sysex = mt32, .short_msg = win_short,
                    .sysex = win_sysex, .close = win_close };
  return true;
}

void midiout_list_winmm(void) {
  UINT n = midiOutGetNumDevs();
  SDL_Log("MIDI output devices (use --midi-device N):");
  for (UINT i = 0; i < n; i++) {
    MIDIOUTCAPSA caps;
    if (midiOutGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR) SDL_Log("  %u: %s", i, caps.szPname);
  }
  if (!n) SDL_Log("  (none)");
}
#endif
