// gd_audio -- see gd_audio.h for format and design notes.
// Register-level code follows Bomdan's engine (source snapshot r101)
// with game-specific layers removed (tension hats, boss phase
// layering, the RUINS shamisen/pluck treatment, the DS layer).
#include "gd_audio.h"

// GBA sound registers (SOUND1..4CNT + SOUNDCNT_L/H/X).
#define SNDR(a) (*(volatile u16 *)(a))
#define R_S1SWEEP SNDR(0x04000060)
#define R_S1CNT   SNDR(0x04000062)
#define R_S1FREQ  SNDR(0x04000064)
#define R_S2CNT   SNDR(0x04000068)
#define R_S2FREQ  SNDR(0x0400006C)
#define R_S3SEL   SNDR(0x04000070)
#define R_S3VOL   SNDR(0x04000072)
#define R_S3FREQ  SNDR(0x04000074)
#define R_S4CNT   SNDR(0x04000078)
#define R_S4FREQ  SNDR(0x0400007C)
#define R_SCNTL   SNDR(0x04000080)
#define R_SCNTH   SNDR(0x04000082)
#define R_SCNTX   SNDR(0x04000084)

// MIDI note -> GBA square/wave period (2048 - 131072/hz).
// Notes below ~MIDI 36 clamp to 0 (inaudible); keep bass lines >= 36.
static const u16 gdPeriod[128] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 44, 157, 263, 363,
    457, 547, 631, 711, 786, 856, 923, 986,
    1046, 1102, 1155, 1205, 1253, 1297, 1339, 1379,
    1417, 1452, 1486, 1517, 1547, 1575, 1602, 1627,
    1650, 1673, 1694, 1714, 1732, 1750, 1767, 1783,
    1798, 1812, 1825, 1837, 1849, 1860, 1871, 1881,
    1890, 1899, 1907, 1915, 1923, 1930, 1936, 1943,
    1949, 1954, 1959, 1964, 1969, 1974, 1978, 1982,
    1985, 1989, 1992, 1995, 1998, 2001, 2004, 2006,
    2009, 2011, 2013, 2015, 2017, 2018, 2020, 2022,
    2023, 2025, 2026, 2027, 2028, 2029, 2030, 2031,
    2032, 2033, 2034, 2035, 2036, 2036, 2037, 2038,
};

// Square wave pattern for the WAVE channel (16 bytes, two banks of
// 4-bit samples). Bomdan's stock bass timbre.
static const u8 gdWaveSquare[16] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static void waveLoad(const u8 *pat) {
    // write bank 1, then select bank 0 for playback
    R_S3SEL = (1 << 6); // bank 1, playback off while loading
    volatile u16 *wram = (volatile u16 *)0x04000030;
    for (int i = 0; i < 8; i++)
        wram[i] = (u16)pat[i * 2] | ((u16)pat[i * 2 + 1] << 8);
    R_S3SEL = (1 << 7); // bank 0 selected, playback enabled
}

// ---- channel voices ----
static void sq1Note(int midi, int vol, int decayStep) {
    R_S1SWEEP = 0;
    R_S1CNT = (2 << 6) | (decayStep << 8) | (vol << 12); // 50% duty
    R_S1FREQ = gdPeriod[midi & 127] | (1 << 15);
}
static void sq1Pluck(int midi, int vol) {
    R_S1SWEEP = 0;
    R_S1CNT = (0 << 6) | (1 << 8) | (vol << 12); // 12.5% duty, fast decay
    R_S1FREQ = gdPeriod[midi & 127] | (1 << 15);
}
static void sq2Note(int midi, int vol, int decayStep) {
    R_S2CNT = (1 << 6) | (decayStep << 8) | (vol << 12); // 25% duty stab
    R_S2FREQ = gdPeriod[midi & 127] | (1 << 15);
}
static void waveNote(int midi) {
    R_S3VOL = (1 << 13); // 100% volume
    R_S3FREQ = gdPeriod[midi & 127] | (1 << 15);
}
static void noiseHit(int vol, int decayStep, int s, int r) {
    R_S4CNT = (decayStep << 8) | (vol << 12);
    R_S4FREQ = r | (s << 4) | (1 << 15);
}
// ONE hit per call: bits are resolved by priority. See the header
// for the kick+snare rule. The closed hat uses envelope step 1 --
// step 0 FREEZES the envelope on real APU behaviour and the hat
// would hiss at constant volume until the next trigger (a real
// Bomdan bug, fixed in the engine's history; do not "simplify" it).
static void drumsPlay(int bits) {
    if (bits & 1) noiseHit(13, 2, 6, 2);       // kick
    else if (bits & 2) noiseHit(11, 1, 2, 0);  // snare
    else if (bits & 8) noiseHit(9, 1, 1, 0);   // open hat
    else if (bits & 4) noiseHit(7, 1, 0, 0);   // hat
}

// ---- SFX state ----
static int tnSweep, tnT, tnDur, tnFromHz, tnToHz, tnVol;
static s16 seqNotes[10][2];
static int seqLen, seqIdx, seqT;
static int nzT, nzDur, nzS, nzR, nzVol;

// ---- sequencer state ----
static const GdTrack *musTracks;
static int musTrackCount;
static const GdTrack *jglTracks;
static int jglTrackCount;
static int musTrack = -1, musStep, musAcc;
static int jglId = -1, jglStep, jglAcc, jglPending = -1;
static int waveGate;

void gd_mus_set_tracks(const GdTrack *tracks, int count) {
    musTracks = tracks; musTrackCount = count;
}
void gd_mus_set_jingles(const GdTrack *jingles, int count) {
    jglTracks = jingles; jglTrackCount = count;
}

void gd_mus_init(void) {
    R_SCNTX = 0x80;       // master sound on
    R_SCNTL = 0x77FF;     // all PSG L+R, master volume 7/7
    R_SCNTH = 2;          // PSG output ratio 100%
    waveLoad(gdWaveSquare);
    R_S3VOL = 0;
}

static void killLeftovers(void) {
    // the wave channel would otherwise keep droning its last note
    // into the new track, and a frozen-envelope noise hit could
    // still be sounding
    R_S3VOL = 0; R_S4CNT = 0;
    waveGate = 0;
}

void gd_mus_play(int track) {
    if (!musTracks || track < 0 || track >= musTrackCount) return;
    if (track == musTrack) return;
    musTrack = track;
    musStep = 0; musAcc = 0;
    jglId = -1; jglPending = -1;
    killLeftovers();
}

void gd_mus_stop(void) {
    musTrack = -1;
    jglId = -1; jglPending = -1;
    R_S1CNT = 0; R_S2CNT = 0; R_S3VOL = 0; R_S4CNT = 0;
    waveGate = 0;
}

int gd_mus_current(void) { return musTrack; }

// Phase D audit accessors: the current step of whichever sequence
// is playing (jingle first), and the active jingle id (-1 = none).
// Read-only; used by the AUTOTEST_MUSIC build to prove sequences
// actually advance, and harmless in production builds.
int gd_mus_step(void) { return jglId >= 0 ? jglStep : musStep; }
int gd_mus_jingle(void) { return jglId; }

void gd_mus_play_jingle(int jingle, int track) {
    if (jingle < 0) { gd_mus_play(track); return; }
    if (!jglTracks || jingle >= jglTrackCount) { gd_mus_play(track); return; }
    jglId = jingle; jglStep = 0; jglAcc = 0; jglPending = track;
    musTrack = -1;
    killLeftovers();
}

void gd_mus_mute_all(void) {
    R_S1CNT = 0; R_S2CNT = 0; R_S3VOL = 0; R_S4CNT = 0;
    waveGate = 0;
    tnSweep = 0;
    seqIdx = seqLen;
    nzT = 0; nzDur = 0;
}

// Play one 16th step of a track. The tone SFX owns SQ1 while it is
// running: the lead yields (Bomdan's sqFree test).
static void stepTrack(const GdTrack *t, int s) {
    int sqFree = !tnSweep && seqIdx >= seqLen;
    if (t->lead && t->lead[s]) {
        if (sqFree) sq1Note(t->lead[s], 11, 3);
    }
    if (t->chord && t->chord[s]) sq2Note(t->chord[s], 8, 1);
    if (t->bass && t->bass[s]) {
        waveNote(t->bass[s]);
        int gl = t->basslen ? t->basslen[s] : 0;
        waveGate = gl ? gl : 1;
    } else if (waveGate > 0 && --waveGate == 0) {
        R_S3VOL = 0; // bass note over
    }
    if (t->drums && t->drums[s] && nzT >= nzDur) drumsPlay(t->drums[s]);
}

static void musTriggerStep(void) {
    const GdTrack *t = &musTracks[musTrack];
    stepTrack(t, musStep);
    musStep = (musStep + 1) % t->steps;
}

static void jglTriggerStep(void) {
    const GdTrack *t = &jglTracks[jglId];
    stepTrack(t, jglStep);
    if (++jglStep >= t->steps) {
        int next = jglPending;
        jglId = -1; jglPending = -1;
        if (next >= 0) gd_mus_play(next); // hand over, from the top
    }
}

static void sfxUpdate(void) {
    // tone sweep on SQ1
    if (tnSweep && tnT < tnDur) {
        tnT++;
        if (tnT == 1) {
            R_S1SWEEP = 0;
            R_S1CNT = (2 << 6) | (7 << 8) | (tnVol << 12);
        }
        int hz = tnFromHz + (tnToHz - tnFromHz) * tnT / tnDur;
        if (hz < 20) hz = 20;
        R_S1FREQ = (2048 - 131072 / hz) | (1 << 15);
        if (tnT >= tnDur) { tnSweep = 0; R_S1CNT = 0; }
    } else if (seqIdx < seqLen) {
        // note sequence on SQ1
        if (seqT == 0) sq1Pluck(seqNotes[seqIdx][0], tnVol);
        if (++seqT >= seqNotes[seqIdx][1]) { seqT = 0; seqIdx++; }
    }
    // noise SFX: fire once, then count down
    if (nzT < nzDur) {
        if (nzT == 0) noiseHit(nzVol, 1, nzS, nzR);
        nzT++;
        if (nzT >= nzDur) R_S4CNT = 0;
    }
}

void gd_mus_update(void) {
    if (jglId >= 0) {
        const GdTrack *t = &jglTracks[jglId];
        jglAcc += 256;
        int thr = 900 * 256 / t->bpm;
        while (jglAcc >= thr) {
            jglAcc -= thr;
            jglTriggerStep();
            if (jglId < 0) break; // handed over to the BGM
        }
    } else if (musTrack >= 0) {
        const GdTrack *t = &musTracks[musTrack];
        musAcc += 256;
        int thr = 900 * 256 / t->bpm;
        while (musAcc >= thr) { musAcc -= thr; musTriggerStep(); }
    }
    sfxUpdate();
}

void gd_sfx_sweep(int from_hz, int to_hz, int frames, int vol) {
    tnSweep = 1; tnT = 0; tnDur = frames > 0 ? frames : 1;
    tnFromHz = from_hz; tnToHz = to_hz; tnVol = vol;
    seqIdx = seqLen; // sweep takes SQ1 from any running sequence
}

void gd_sfx_seq(const s16 notes[][2], int count, int vol) {
    if (count > 10) count = 10;
    for (int i = 0; i < count; i++) {
        seqNotes[i][0] = notes[i][0];
        seqNotes[i][1] = notes[i][1];
    }
    seqLen = count; seqIdx = 0; seqT = 0; tnVol = vol;
    tnSweep = 0;
}

void gd_sfx_noise(int vol, int s, int r, int frames) {
    nzVol = vol; nzS = s; nzR = r; nzT = 0; nzDur = frames > 0 ? frames : 1;
}

void gd_sfx_drums(int bits) {
    if (nzT >= nzDur) drumsPlay(bits);
}
