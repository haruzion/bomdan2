// gd_audio -- PSG music sequencer + SFX for the GBA's Game Boy sound
// channels (SQ1 / SQ2 / WAVE / NOISE), extracted from Bomdan.
//
// Why hand-rolled PSG instead of a sample mixer (Maxmod etc.)?
// Bomdan measured it: a Direct Sound layer cost +18% frame time on
// ordinary floors and up to +56% at higher sample rates on mGBA, and
// the shipped game holds 60 fps as a hard gate. PSG costs almost
// nothing, the step data is tiny (a whole track is a few hundred
// bytes), and -- decisive for an AI-assisted workflow -- note data
// written as code can be machine-checked (see the drum rule below).
// The trade-off is a ceiling on sonic thickness; Bomdan's answers
// were arpeggio figures on SQ2 and arrangement, not more channels.
// A one-shot DS sample player is still fine for isolated moments
// (Bomdan plays its title voice call that way) -- just don't mix
// continuously. See KNOWHOW_REPORT.md, music section.
//
// Track format (all arrays are `steps` long, one entry per 16th note):
//   lead[]    MIDI note on SQ1 (0 = rest)
//   bass[]    MIDI note on the WAVE channel (0 = rest)
//   basslen[] bass gate length in steps (0 = default 1)
//   chord[]   MIDI note on SQ2 (0 = rest)
//   drums[]   bitmask: 1 kick, 2 snare, 4 hat, 8 open hat
//
// HARD RULE (machine-check this in your converter): the noise
// channel can only play ONE drum hit per step. drumsPlay() resolves
// simultaneous bits by priority (kick > snare > open hat > hat) and
// the rest are silently dropped. Bomdan's review found shipped
// tracks where snares vanished under kicks; the rule since then is
// "kick+snare on the same step = 0, verified mechanically".
// tools/convert_music.py enforces it.
//
// Tempo: the sequencer is frame-driven (60 fps). Per frame an
// accumulator grows by 256 and a 16th step fires every
// 900*256/bpm accumulated units. Consequence: if the frame rate
// drops, the music slows with it. Acceptable for Bomdan; know it
// before you copy the design.
#ifndef GD_AUDIO_H
#define GD_AUDIO_H

#include <gba_types.h>

typedef struct {
    u16 bpm;              // beats per minute (a step is a 16th note)
    u16 steps;            // loop length in steps
    const u8 *lead;       // SQ1 melody, MIDI notes, 0 = rest
    const u8 *bass;       // WAVE bass, MIDI notes, 0 = rest
    const u8 *basslen;    // bass gate per step, 0 = 1 step (may be NULL)
    const u8 *chord;      // SQ2 chord stab, MIDI notes, 0 = rest
    const u8 *drums;      // bitmask 1/2/4/8 = kick/snare/hat/open hat
} GdTrack;

// Register the track tables. Jingles are one-shot tracks played over
// (and handing back to) the BGM; pass NULL/0 if you don't use them.
void gd_mus_set_tracks(const GdTrack *tracks, int count);
void gd_mus_set_jingles(const GdTrack *jingles, int count);

// Sound hardware init (master on, PSG routing, square wave loaded).
void gd_mus_init(void);

// Start a BGM track (no-op if it is already playing). Switching
// kills leftover WAVE/NOISE state so the old track can't drone on.
void gd_mus_play(int track);
void gd_mus_stop(void);
int gd_mus_current(void);
int gd_mus_step(void);     // audit: current step (jingle if active)
int gd_mus_jingle(void);   // audit: active jingle id, -1 = none // -1 = stopped

// Play jingle `jingle`, then hand over to BGM `track` from its top.
// A negative `track` makes the jingle end into silence (one-shot,
// e.g. a game-over theme).
void gd_mus_play_jingle(int jingle, int track);

// Silence every channel NOW and drop SFX state, without touching
// the sequencer position. Needed when the game pauses: SQ envelopes
// decay on their own, but WAVE has no envelope and a frozen noise
// hit never decays -- without this, pausing drones.
void gd_mus_mute_all(void);

// Call once per frame (not while paused).
void gd_mus_update(void);

// ---- SFX (SQ1 tone + NOISE one-shots, interleaved with the music;
// a tone SFX temporarily takes SQ1 from the lead, exactly like
// Bomdan: keep lead rests where important SFX land, or accept the
// brief steal) ----

// Frequency sweep (e.g. explosion fall, warp rise). hz range 20+.
void gd_sfx_sweep(int from_hz, int to_hz, int frames, int vol);
// Short note sequence: pairs of (MIDI note, frames), up to 10 notes.
void gd_sfx_seq(const s16 notes[][2], int count, int vol);
// Noise burst: vol 0..15, s = clock divider step, r = 7/15-bit LFSR.
void gd_sfx_noise(int vol, int s, int r, int frames);
// One drum hit with the music drum voices (bits as in GdTrack).
void gd_sfx_drums(int bits);

#endif // GD_AUDIO_H
