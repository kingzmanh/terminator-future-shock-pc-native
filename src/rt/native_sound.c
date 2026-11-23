/* Native sound for Terminator: Future Shock.
 *
 * The game drives HMI SOS 4 (Watcom register calls).  Its hardware drivers
 * (HMIDRV.386 digital, HMIMDRV.386 MIDI) are code loaded from disk at run
 * time, so they are replaced at the SOS API:
 *
 *  Digital - every sample goes through the game's wrapper 4110a8 ->
 *    sosDIGIStartSample 41407f (eax = hDriver, edx = _SOS_START_SAMPLE).
 *    Sound effects, 3D sounds and the VID movies' audio (4112db) all use it.
 *    The natives below mix those samples on SDL audio; done / stop / volume /
 *    pan / rate work on the same voices.  sosDIGIInitDriver 41787f returns
 *    driver 0 without loading HMIDRV.386, and the 120 Hz SOS mixer service the
 *    game registers afterwards (struct+108h = [546cb8]) is pointed at a no-op.
 *
 *  Music - hmiset.cfg selects SOS's built-in callback MIDI driver (A003h).
 *    The game's own SOS sequencer then plays the HMI songs unchanged and hands
 *    every MIDI message to the far callback at [542148]:[54214c] (41ca9e),
 *    which is set to MAGIC_MIDI here: the bytes go to the Windows MIDI mapper.
 *
 * Start-sample record (filled by 4110a8, copied by SOS into its 0F0h voice):
 *   +00 data  +0C length  +2C volume (left low word, right high word, 0..7FFFh)
 *   +30 loops - 1 (FFFFFFFFh = forever)  +34 rate  +38 bits  +3C channels
 *   +40 8000h = unsigned 8-bit  +44 pan (8000h = centre)
 *
 * Tests: <ENV>WAVOUT=1 writes the mix to sound_out.wav and mutes the output;
 * hidden runs never open the MIDI device (<ENV>MIDILOG=1 logs the messages). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <SDL2/SDL.h>
#include "rt.h"

#define RET() (cpu.r[R_ESP] += 4)
#define NVOICE 32
#define OUT_RATE 44100
#define MAGIC_MIDI (MAGIC_IRET + 0xf1)

typedef struct {
    int used;           /* slot allocated (handle valid) */
    int active;         /* playing */
    u8 *data;           /* copy of the sample */
    u32 len;            /* bytes */
    u32 bits, chans, uns;
    u64 pos;            /* in frames, 32.32 */
    u64 step;
    u32 rate;
    u32 vol;            /* +2C */
    u32 pan;            /* +44 */
    s32 loops;          /* remaining extra passes, -1 forever */
} Voice;

static Voice v[NVOICE];
static SDL_AudioDeviceID dev;
static FILE *wav;
static u32 wav_bytes;
static int out_muted;
static HMIDIOUT mout;
static int midi_tried, midi_log;
static int master_digi = 100, master_midi = 100;   /* percent (options) */

static void lock(void) { if (dev) SDL_LockAudioDevice(dev); }
static void unlock(void) { if (dev) SDL_UnlockAudioDevice(dev); }

static void set_step(Voice *p)
{
    p->step = ((u64)p->rate << 32) / OUT_RATE;
}

static inline int sample_at(const Voice *p, u32 frame, int ch)
{
    u32 bpf = (p->bits / 8) * p->chans;
    u32 off = frame * bpf + (p->chans > 1 ? ch : 0) * (p->bits / 8);
    if (off + p->bits / 8 > p->len) return 0;
    if (p->bits == 16) return (s16)(p->data[off] | (p->data[off + 1] << 8));
    return p->uns ? ((int)p->data[off] - 128) << 8 : (int)(s8)p->data[off] << 8;
}

static void mix(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    s16 *out = (s16 *)stream;
    int frames = len / 4;
    static int acc[2 * 4096];
    if (frames > 4096) frames = 4096;
    memset(acc, 0, sizeof(int) * 2 * frames);
    for (int i = 0; i < NVOICE; i++) {
        Voice *p = &v[i];
        if (!p->active) continue;
        u32 bpf = (p->bits / 8) * p->chans;
        u32 nfr = bpf ? p->len / bpf : 0;
        int vl = (int)(p->vol & 0xffff), vr = (int)(p->vol >> 16);
        int pan = (int)(p->pan & 0xffff);
        /* pan 0 = left, 8000h = centre, FFFFh = right */
        int pl = pan <= 0x8000 ? 0x8000 : 0x10000 - pan;
        int pr = pan >= 0x8000 ? 0x8000 : pan;
        s64 gl = (s64)vl * pl / 0x8000 * master_digi / 100;   /* 0..7FFFh */
        s64 gr = (s64)vr * pr / 0x8000 * master_digi / 100;
        for (int f = 0; f < frames; f++) {
            u32 fr = (u32)(p->pos >> 32);
            if (fr >= nfr) {
                if (p->loops != 0 && nfr) {
                    if (p->loops > 0) p->loops--;
                    p->pos -= (u64)nfr << 32;
                    fr = (u32)(p->pos >> 32);
                } else { p->active = 0; break; }
            }
            int l = sample_at(p, fr, 0), r = p->chans > 1 ? sample_at(p, fr, 1) : l;
            acc[2 * f] += (int)(l * gl / 0x7fff);
            acc[2 * f + 1] += (int)(r * gr / 0x7fff);
            p->pos += p->step;
        }
    }
    for (int f = 0; f < 2 * frames; f++) {
        int s = acc[f];
        out[f] = (s16)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
    }
    if (wav) { fwrite(out, 4, frames, wav); wav_bytes += frames * 4; }
    if (out_muted) memset(stream, 0, len);
}

static void wav_header(void)
{
    if (!wav) return;
    u32 hdr[11] = { 0x46464952, 36 + wav_bytes, 0x45564157, 0x20746d66, 16, 0x00020001, OUT_RATE, OUT_RATE * 4, 0x00100004,
                    0x61746164, wav_bytes };
    long at = ftell(wav);
    fseek(wav, 0, SEEK_SET);
    fwrite(hdr, 4, 11, wav);
    fseek(wav, at, SEEK_SET);
    fflush(wav);
}

static void audio_open(void)
{
    if (dev) return;
    if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec want = {0}, have;
    want.freq = OUT_RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    want.callback = mix;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) { rt_log("sound: no audio device (%s)\n", SDL_GetError()); return; }
    if (getenv(ENV("WAVOUT"))) {
        wav = fopen("sound_out.wav", "wb");
        if (wav) { u32 z[11] = {0}; fwrite(z, 4, 11, wav); }
        out_muted = 1;
    }
    /* test runs are always silent (user rule): hidden window = test */
    if (getenv(ENV("HIDDEN"))) out_muted = 1;
    SDL_PauseAudioDevice(dev, 0);
    rt_log("sound: SDL audio %d Hz%s\n", have.freq, out_muted ? " (muted)" : "");
}

int sound_active_voices(void)
{
    int n = 0;
    for (int i = 0; i < NVOICE; i++) n += v[i].active;
    return n;
}

void sound_reset(void)
{
    lock();
    for (int i = 0; i < NVOICE; i++) { free(v[i].data); memset(&v[i], 0, sizeof v[i]); }
    unlock();
}

void sound_poll(void)
{
    static u32 last;
    if (wav && wav_bytes - last > OUT_RATE * 4) { last = wav_bytes; lock(); wav_header(); unlock(); }
}

void sound_set_volumes(int digi, int midi) { master_digi = digi; master_midi = midi; }

/* ---- SOS digital API (Watcom register calls) ---- */

/* 41787f sosDIGIInitDriver(eax = driver record 546bb0, edx = &hDriver) */
void N_sos_init_driver(void)
{
    WR32(cpu.r[R_EDX], 0);
    WR32(cpu.r[R_EAX] + 0x108, 0x41caf6);   /* SOS timer service -> "xor eax,eax; ret" */
    audio_open();
    cpu.r[R_EAX] = 0;
    RET();
}

/* 4176c8 sosDIGIUnInitDriver */
void N_sos_uninit_driver(void) { sound_reset(); cpu.r[R_EAX] = 0; RET(); }

/* 41407f sosDIGIStartSample(eax = hDriver, edx = start record) -> handle */
void N_sos_start_sample(void)
{
    u32 ss = cpu.r[R_EDX];
    int i;
    lock();
    for (i = 0; i < NVOICE && v[i].active; i++) {}
    if (i == NVOICE) { unlock(); cpu.r[R_EAX] = (u32)-1; RET(); return; }
    Voice *p = &v[i];
    free(p->data);
    memset(p, 0, sizeof *p);
    u32 data = RD32(ss + 0x00), len = RD32(ss + 0x0c);
    if (len > 0x1000000) len = 0x1000000;
    p->data = malloc(len ? len : 1);
    if (p->data && len) memcpy(p->data, MEM + data, len);
    p->len = len;
    p->bits = RD32(ss + 0x38) == 16 ? 16 : 8;
    p->chans = RD32(ss + 0x3c) == 2 ? 2 : 1;
    p->uns = p->bits == 8;                    /* +40 = 8000h: unsigned 8-bit (all of this game's data) */
    p->rate = RD32(ss + 0x34) ? RD32(ss + 0x34) : 11025;
    p->vol = RD32(ss + 0x2c);
    p->pan = RD32(ss + 0x44);
    p->loops = (s32)RD32(ss + 0x30);
    set_step(p);
    p->used = 1;
    p->active = 1;
    unlock();
    cpu.r[R_EAX] = (u32)i;
    RET();
}

static Voice *voice_of(u32 h) { return h < NVOICE ? &v[h] : NULL; }

/* 413fdb sosDIGISampleDone(eax, edx = handle) -> 1 when not playing */
void N_sos_sample_done(void)
{
    Voice *p = voice_of(cpu.r[R_EDX]);
    cpu.r[R_EAX] = p ? !p->active : 10;
    RET();
}

/* 4141ff sosDIGIStopSample(eax, edx) */
void N_sos_stop_sample(void)
{
    Voice *p = voice_of(cpu.r[R_EDX]);
    lock();
    if (p) p->active = 0;
    unlock();
    cpu.r[R_EAX] = p ? 0 : 10;
    RET();
}

/* 413a53 volume / 413c3d pan / 413d39 rate (eax, edx = handle, ebx = new) -> old */
void N_sos_set_volume(void)
{
    Voice *p = voice_of(cpu.r[R_EDX]);
    if (!p || !p->active) { cpu.r[R_EAX] = 10; RET(); return; }
    lock(); cpu.r[R_EAX] = p->vol; p->vol = cpu.r[R_EBX]; unlock();
    RET();
}

void N_sos_set_pan(void)
{
    Voice *p = voice_of(cpu.r[R_EDX]);
    if (!p || !p->active) { cpu.r[R_EAX] = 10; RET(); return; }
    lock(); cpu.r[R_EAX] = p->pan; p->pan = cpu.r[R_EBX]; unlock();
    RET();
}

void N_sos_set_rate(void)
{
    Voice *p = voice_of(cpu.r[R_EDX]);
    if (!p || !p->active) { cpu.r[R_EAX] = 10; RET(); return; }
    lock(); cpu.r[R_EAX] = p->rate; p->rate = cpu.r[R_EBX] ? cpu.r[R_EBX] : p->rate; set_step(p); unlock();
    RET();
}

/* ---- MIDI: SOS callback driver A003h -> Windows MIDI ---- */

static void midi_open(void)
{
    if (midi_tried) return;
    midi_tried = 1;
    midi_log = getenv(ENV("MIDILOG")) != NULL;
    if (getenv(ENV("HIDDEN")) || getenv(ENV("WAVOUT"))) { rt_log("midi: test run - device not opened\n"); return; }
    if (midiOutOpen(&mout, MIDI_MAPPER, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { mout = 0; rt_log("midi: no MIDI output\n"); }
}

/* 4172b0 sosMIDIInitDriver (wrapped): after the original, point the callback
   driver at us */
void N_sos_midi_init_driver(void)
{
    rt_wrap_orig("N_sos_midi_init_driver", NULL)();
    if (RD32(0x546b84) == 0xa003) {
        WR32(0x542148, MAGIC_MIDI);
        WR16(0x54214c, SEL_CODE);
        /* the songs' tracks name the devices they are for (41dfd3): present the
           callback driver as General MIDI (A001h) so the GM tracks are chosen */
        u32 slot = RD32(0x546b7c);
        if (slot < 8) WR32(0x54175c + slot * 0x13e, 0xa001);
        midi_open();
    }
}

static void midi_short(u8 st, u8 d1, u8 d2)
{
    if ((st & 0xf0) == 0xb0 && d1 == 7) d2 = (u8)(d2 * master_midi / 100);   /* channel volume */
    if (midi_log) rt_log("midi %02x %02x %02x\n", st, d1, d2);
    if (mout) midiOutShortMsg(mout, st | (d1 << 8) | (d2 << 16));
}

/* far cdecl callback(data offset, data selector, length, ...) from 41ca9e */
void sound_midi_callback(void)
{
    u32 sp = cpu.r[R_ESP];
    u32 data = RD32(sp + 8), len = RD32(sp + 16) & 0xffff;
    static u8 run;
    static int ncb;
    if (midi_log && ncb++ < 10) rt_log("midi cb: data %08x sel %04x len %u a3 %08x bytes %02x %02x %02x\n", data, RD32(sp + 12) & 0xffff, len, RD32(sp + 20), RD8(data), RD8(data + 1), RD8(data + 2));
    u32 i = 0;
    while (i < len) {
        u8 b = RD8(data + i);
        if (b == 0xf0) {                       /* sysex: pass through */
            u32 j = i;
            while (j < len && RD8(data + j) != 0xf7) j++;
            if (mout && j < len) {
                static u8 buf[512];
                u32 n = j - i + 1;
                if (n <= sizeof buf) {
                    memcpy(buf, MEM + data + i, n);
                    MIDIHDR h = {0};
                    h.lpData = (LPSTR)buf; h.dwBufferLength = n;
                    if (midiOutPrepareHeader(mout, &h, sizeof h) == MMSYSERR_NOERROR) {
                        midiOutLongMsg(mout, &h, sizeof h);
                        while (midiOutUnprepareHeader(mout, &h, sizeof h) == MIDIERR_STILLPLAYING) Sleep(1);
                    }
                }
            }
            i = j + 1;
            continue;
        }
        u8 st = b & 0x80 ? b : run;
        if (b & 0x80) i++;
        if (!(st & 0x80)) { i++; continue; }
        run = st;
        int n = ((st & 0xe0) == 0xc0) ? 1 : 2;     /* program change / channel pressure: 1 data byte */
        if (st >= 0xf0) n = 0;
        u8 d1 = n > 0 && i < len ? RD8(data + i) : 0;
        u8 d2 = n > 1 && i + 1 < len ? RD8(data + i + 1) : 0;
        i += n;
        midi_short(st, d1, d2);
    }
    cpu.r[R_EAX] = 0;
    cpu.r[R_ESP] += 8;                         /* retf */
}

/* the far service hook of the runtime (unused here) */
void sound_service(void) {}

/* 41caf6 ("xor eax,eax; ret"): the SOS timer service of the native digital driver */
void N_sos_service_nop(void) { cpu.r[R_EAX] = 0; cpu.r[R_ESP] += 4; }
