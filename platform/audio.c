/*
 * Hocus Pocus SDL2/C11 port - Team Plunder audio backend.
 *
 * Replaces the Apogee Sound System entry points with a small self-contained
 * SDL2 audio mixer:
 *   - FX_PlayVOC() decodes Creative Voice File (VOC) chunks from HOCUS.DAT
 *     (8-bit unsigned PCM, plus 16-bit block-9 as a fallback) and mixes up to
 *     16 polyphonic effects.
 *   - MUSIC_PlaySong() parses the Standard MIDI File (SMF type 0/1) chunks
 *     from HOCUS.DAT, renders them to 44.1 kHz mono PCM with a lightweight
 *     General-MIDI-flavoured software synth (waveform/envelope per program
 *     family, channel 10 percussion) and plays/loops the result.
 *
 * The game data stays untouched: both VOC and MIDI are decoded straight from
 * the buffers the original code loads from HOCUS.DAT.  If SDL cannot open an
 * audio device the calls become no-ops so the game still runs.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 */
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL.h>

#include "ASS.H"

#define OUT_RATE 44100
#define MAX_FX 16
#define MAX_SYNTH 64
#define TAU 6.28318530717958647692

/* ------------------------------------------------------------------ */
/* Shared state                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	int16_t *pcm;
	uint32_t frames;
	uint32_t rate;
	double pos;
	double step;
	float gain;
	int active;
	int priority;
	uint32_t serial;
} FxVoice;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static FxVoice g_fx[MAX_FX];
static int g_fx_volume = 255;
static uint32_t g_fx_serial;
static int g_voices_hint = 8;

static int16_t *g_music_pcm;
static size_t g_music_len;
static double g_music_pos;
static int g_music_loop;
static int g_music_active;
static int g_music_volume = 255;

static SDL_AudioDeviceID g_dev;
static int g_audio_failed;
static int g_debug = -1;

static void dbg(const char *fmt, ...)
{
	if (g_debug < 0)
		g_debug = getenv("HOCUS_AUDIO_DEBUG") ? 1 : 0;
	if (!g_debug)
		return;
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "audio: ");
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static double now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int16_t clamp16(float v)
{
	int s = (int)lrintf(v);
	if (s > 32767)
		s = 32767;
	else if (s < -32768)
		s = -32768;
	return (int16_t)s;
}

/* ------------------------------------------------------------------ */
/* Mixer callback                                                      */
/* ------------------------------------------------------------------ */

static void mix_callback(void *userdata, Uint8 *stream, int len)
{
	(void)userdata;
	int n = len / (int)sizeof(int16_t);
	int16_t *out = (int16_t *)stream;
	float mix[4096];

	if (n > 4096)
		n = 4096;
	memset(mix, 0, sizeof(float) * (size_t)n);

	pthread_mutex_lock(&g_lock);

	const float fx_master = g_fx_volume / 255.0f;
	for (int v = 0; v < MAX_FX; v++) {
		FxVoice *fx = &g_fx[v];
		if (!fx->active || !fx->pcm || !fx->frames)
			continue;
		double pos = fx->pos;
		const double step = fx->step;
		const float gain = fx->gain * fx_master;
		const uint32_t frames = fx->frames;
		const int16_t *pcm = fx->pcm;
		for (int i = 0; i < n; i++) {
			if (pos >= (double)frames) {
				fx->active = 0;
				break;
			}
			uint32_t idx = (uint32_t)pos;
			float frac = (float)(pos - (double)idx);
			float s0 = pcm[idx] / 32768.0f;
			float s1 = (idx + 1 < frames) ? pcm[idx + 1] / 32768.0f : s0;
			mix[i] += (s0 + (s1 - s0) * frac) * gain;
			pos += step;
		}
		fx->pos = pos;
	}

	if (g_music_active && g_music_pcm && g_music_len) {
		const float master = g_music_volume / 255.0f;
		const int16_t *pcm = g_music_pcm;
		const size_t frames = g_music_len;
		double pos = g_music_pos;
		for (int i = 0; i < n; i++) {
			if (pos >= (double)frames) {
				if (g_music_loop) {
					pos = fmod(pos, (double)frames);
				} else {
					g_music_active = 0;
					break;
				}
			}
			size_t idx = (size_t)pos;
			float frac = (float)(pos - (double)idx);
			float s0 = pcm[idx] / 32768.0f;
			float s1 = (idx + 1 < frames) ? pcm[idx + 1] / 32768.0f : s0;
			mix[i] += (s0 + (s1 - s0) * frac) * master;
			pos += 1.0;
		}
		g_music_pos = pos;
	}

	pthread_mutex_unlock(&g_lock);

	/* Leave ~2 dB headroom so overlapping voice + music rarely clips. */
	for (int i = 0; i < n; i++)
		out[i] = clamp16(mix[i] * 0.8f * 32767.0f);
	if (len / (int)sizeof(int16_t) > 4096)
		memset(stream + 4096 * 2, 0, (size_t)(len - 4096 * 2));
}

static void audio_open(void)
{
	if (g_dev || g_audio_failed)
		return;
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
		g_audio_failed = 1;
		dbg("SDL audio init failed: %s", SDL_GetError());
		return;
	}
	SDL_AudioSpec want, have;
	memset(&want, 0, sizeof(want));
	memset(&have, 0, sizeof(have));
	want.freq = OUT_RATE;
	want.format = AUDIO_S16SYS;
	want.channels = 1;
	want.samples = 1024;
	want.callback = mix_callback;
	g_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
	if (!g_dev) {
		g_audio_failed = 1;
		dbg("SDL_OpenAudioDevice failed: %s", SDL_GetError());
		return;
	}
	SDL_PauseAudioDevice(g_dev, 0);
	dbg("device open freq=%d format=0x%x channels=%d samples=%d",
	    have.freq, have.format, have.channels, have.samples);
}

/* Detach under g_lock, then wait for the callback outside it: the mixer
 * thread takes g_lock, so closing while holding it would deadlock. */
static SDL_AudioDeviceID audio_detach_locked(void)
{
	SDL_AudioDeviceID dev = g_dev;
	g_dev = 0;
	return dev;
}

static void audio_close_device(SDL_AudioDeviceID dev)
{
	if (dev) {
		SDL_CloseAudioDevice(dev);
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}
}

/* ------------------------------------------------------------------ */
/* VOC decoding                                                        */
/* ------------------------------------------------------------------ */

static int pcm_push(int16_t **buf, uint32_t *frames, uint32_t *cap, int16_t s)
{
	if (*frames >= *cap) {
		uint32_t ncap = *cap ? *cap * 2 : 8192;
		if (ncap > 4u * 1024u * 1024u)
			return 0;
		int16_t *nb = realloc(*buf, ncap * sizeof(int16_t));
		if (!nb)
			return 0;
		*buf = nb;
		*cap = ncap;
	}
	(*buf)[(*frames)++] = s;
	return 1;
}

/* Decode a Creative Voice File into mono 16-bit signed PCM. */
static int voc_decode(const uint8_t *d, int16_t **out_pcm, uint32_t *out_frames, uint32_t *out_rate)
{
	if (memcmp(d, "Creative Voice File\x1a", 20) != 0)
		return 0;

	int16_t *pcm = NULL;
	uint32_t frames = 0, cap = 0, rate = 0;
	size_t pos = 26;

	for (int guard = 0; guard < 4096; guard++) {
		uint8_t type = d[pos];
		if (type == 0)
			break;
		if (type != 1 && type != 2 && type != 8 && type != 9)
			break;
		uint32_t len = (uint32_t)d[pos + 1] | ((uint32_t)d[pos + 2] << 8) | ((uint32_t)d[pos + 3] << 16);
		if (len > 16u * 1024u * 1024u)
			break;
		const uint8_t *p = d + pos + 4;

		if (type == 1 && len >= 2) {
			uint8_t tc = p[0];
			uint8_t codec = p[1];
			uint32_t sr = 1000000u / (uint32_t)(256u - (uint32_t)tc);
			if (sr < 1000)
				sr = 1000;
			if (rate == 0)
				rate = sr;
			if (codec == 0) {
				for (uint32_t i = 2; i < len; i++) {
					int16_t s = (int16_t)(((int)p[i] - 128) << 8);
					if (!pcm_push(&pcm, &frames, &cap, s))
						goto done;
				}
			} else {
				dbg("unsupported VOC codec %u", codec);
				break;
			}
		} else if (type == 2) {
			for (uint32_t i = 0; i < len; i++) {
				int16_t s = (int16_t)(((int)p[i] - 128) << 8);
				if (!pcm_push(&pcm, &frames, &cap, s))
					goto done;
			}
		} else if (type == 9 && len >= 12) {
			uint32_t sr = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
			              ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
			uint8_t bits = p[4], ch = p[5];
			uint16_t codec = (uint16_t)(p[6] | (p[7] << 8));
			if (rate == 0)
				rate = sr ? sr : 11025;
			if (ch == 1 && bits == 8 && codec == 0) {
				for (uint32_t i = 12; i < len; i++) {
					int16_t s = (int16_t)(((int)p[i] - 128) << 8);
					if (!pcm_push(&pcm, &frames, &cap, s))
						goto done;
				}
			} else if (ch == 1 && bits == 16 && (codec == 0 || codec == 4)) {
				for (uint32_t i = 12; i + 1 < len; i += 2) {
					int16_t s = (int16_t)((uint16_t)p[i] | ((uint16_t)p[i + 1] << 8));
					if (!pcm_push(&pcm, &frames, &cap, s))
						goto done;
				}
			} else {
				dbg("unsupported VOC block9 bits=%u ch=%u codec=%u", bits, ch, codec);
				break;
			}
		}
		pos += 4 + len;
	}

done:
	if (!pcm || !frames || !rate) {
		free(pcm);
		return 0;
	}
	*out_pcm = pcm;
	*out_frames = frames;
	*out_rate = rate;
	return 1;
}

/* ------------------------------------------------------------------ */
/* MIDI parser                                                         */
/* ------------------------------------------------------------------ */

enum {
	EV_TEMPO = 0,
	EV_PROG,
	EV_CTRL,
	EV_PITCH,
	EV_NOTE_OFF,
	EV_NOTE_ON
};

typedef struct {
	uint64_t tick;
	double sample;
	uint32_t val;
	uint8_t type, ch, a, b;
} MEvent;

typedef struct {
	MEvent *ev;
	int count, cap;
} MEventList;

static int ev_push(MEventList *l, MEvent e)
{
	if (l->count >= l->cap) {
		int ncap = l->cap ? l->cap * 2 : 2048;
		MEvent *ne = realloc(l->ev, (size_t)ncap * sizeof(MEvent));
		if (!ne)
			return 0;
		l->ev = ne;
		l->cap = ncap;
	}
	l->ev[l->count++] = e;
	return 1;
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static int read_varint(const uint8_t **q, const uint8_t *end, uint32_t *out)
{
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		if (*q >= end)
			return 0;
		uint8_t c = *(*q)++;
		v = (v << 7) | (c & 0x7f);
		if (!(c & 0x80)) {
			*out = v;
			return 1;
		}
	}
	return 0;
}

static int ev_cmp(const void *pa, const void *pb)
{
	const MEvent *a = pa, *b = pb;
	if (a->tick != b->tick)
		return a->tick < b->tick ? -1 : 1;
	if (a->type != b->type)
		return a->type < b->type ? -1 : 1;
	return 0;
}

static int midi_parse(const uint8_t *d, MEventList *out, int *out_ppq)
{
	if (memcmp(d, "MThd", 4) != 0)
		return 0;
	uint32_t hlen = be32(d + 4);
	if (hlen < 6)
		return 0;
	uint16_t fmt = be16(d + 8);
	uint16_t ntracks = be16(d + 10);
	uint16_t div = be16(d + 12);
	if ((fmt != 0 && fmt != 1) || (div & 0x8000) || div == 0 || ntracks > 128)
		return 0;
	*out_ppq = div;

	size_t pos = 8 + hlen;
	for (int t = 0; t < ntracks; t++) {
		if (memcmp(d + pos, "MTrk", 4) != 0)
			break;
		uint32_t tlen = be32(d + pos + 4);
		const uint8_t *q = d + pos + 8;
		const uint8_t *end = q + tlen;
		pos += 8 + tlen;
		uint64_t tick = 0;
		uint8_t status = 0;

		while (q < end) {
			uint32_t delta;
			if (!read_varint(&q, end, &delta))
				break;
			tick += delta;
			if (q >= end)
				break;
			uint8_t c = *q;
			if (c & 0x80) {
				status = c;
				q++;
			} else if (status == 0) {
				break;
			}
			if (status == 0xff) {
				if (q >= end)
					break;
				uint8_t mt = *q++;
				uint32_t mlen;
				if (!read_varint(&q, end, &mlen))
					break;
				if (q + mlen > end)
					mlen = (uint32_t)(end - q);
				if (mt == 0x51 && mlen == 3) {
					MEvent e = {tick, 0.0, ((uint32_t)q[0] << 16) | ((uint32_t)q[1] << 8) | q[2],
					            EV_TEMPO, 0, 0, 0};
					if (!ev_push(out, e))
						return 0;
				}
				q += mlen;
				status = 0;
				if (mt == 0x2f)
					break;
				continue;
			}
			if (status == 0xf0 || status == 0xf7) {
				uint32_t slen;
				if (!read_varint(&q, end, &slen))
					break;
				q += slen;
				status = 0;
				continue;
			}
			uint8_t hi = status & 0xf0, ch = status & 0x0f;
			if (hi == 0xc0) {
				if (q >= end)
					break;
				MEvent e = {tick, 0.0, 0, EV_PROG, ch, *q++, 0};
				if (!ev_push(out, e))
					return 0;
			} else if (hi == 0xd0 || hi == 0xa0) {
				q += 1;
			} else if (hi == 0x80 || hi == 0x90 || hi == 0xb0 || hi == 0xe0) {
				if (q + 1 >= end)
					break;
				uint8_t d1 = q[0], d2 = q[1];
				q += 2;
				MEvent e = {tick, 0.0, 0, 0, ch, d1, d2};
				if (hi == 0x80) {
					e.type = EV_NOTE_OFF;
				} else if (hi == 0x90) {
					e.type = d2 ? EV_NOTE_ON : EV_NOTE_OFF;
				} else if (hi == 0xb0) {
					e.type = EV_CTRL;
				} else {
					e.type = EV_PITCH;
					e.val = (uint32_t)((int)(((uint32_t)d2 << 7) | d1) - 8192);
					e.a = d1;
					e.b = d2;
				}
				if (!ev_push(out, e))
					return 0;
			} else {
				break;
			}
		}
	}
	if (out->count == 0)
		return 0;
	qsort(out->ev, (size_t)out->count, sizeof(MEvent), ev_cmp);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Software synth                                                      */
/* ------------------------------------------------------------------ */

enum {
	WF_SINE, WF_SAW, WF_SQUARE, WF_TRI, WF_PIANO, WF_BELL, WF_ORGAN,
	WF_STRINGS, WF_BRASS, WF_PIPE, WF_PAD, WF_PLUCK
};

typedef struct {
	int active;
	int ch, note, wf, drum, stage;
	double phase, base_freq;
	float amp, env, inc, sustain, decay_rate, release_rate;
	uint32_t rng, age;
} SVoice;

static uint32_t g_note_age;

static const float note_hz[128] = {
	8.1758f,8.6620f,9.1770f,9.7227f,10.3009f,10.9134f,11.5623f,12.2491f,12.9783f,13.7500f,14.5676f,15.4339f,
	16.3516f,17.3241f,18.3540f,19.4454f,20.6017f,21.8268f,23.1247f,24.4982f,25.9565f,27.5000f,29.1352f,30.8677f,
	32.7032f,34.6482f,36.7081f,38.8909f,41.2034f,43.6535f,46.2493f,48.9994f,51.9131f,55.0000f,58.2705f,61.7354f,
	65.4064f,69.2957f,73.4162f,77.7817f,82.4069f,87.3071f,92.4986f,97.9989f,103.8262f,110.0000f,116.5409f,123.4708f,
	130.8128f,138.5913f,146.8324f,155.5635f,164.8138f,174.6141f,184.9972f,195.9977f,207.6523f,220.0000f,233.0820f,246.9417f,
	261.6256f,277.1826f,293.6648f,311.1270f,329.6276f,349.2282f,369.9944f,391.9954f,415.3047f,440.0000f,466.1640f,493.8833f,
	523.2511f,554.3653f,587.3295f,622.2540f,659.2551f,698.4565f,739.9888f,783.9909f,830.6094f,880.0000f,932.3275f,987.7666f,
	1046.502f,1108.731f,1174.659f,1244.508f,1318.510f,1396.913f,1479.978f,1567.982f,1661.219f,1760.000f,1864.655f,1975.533f,
	2093.005f,2217.461f,2349.318f,2489.016f,2637.020f,2793.826f,2959.955f,3135.963f,3322.438f,3520.000f,3729.310f,3951.066f,
	4186.009f,4434.922f,4698.636f,4978.032f,5274.040f,5587.653f,5919.911f,6271.927f,6644.875f,7040.000f,7458.620f,7902.133f,
	8372.018f,8869.844f,9397.273f,9956.064f,10548.08f,11175.30f,11839.82f,12543.85f
};

typedef struct {
	int wf;
	float attack, decay, sustain, release;
} Patch;

static Patch patch_for_program(int prog)
{
	static const Patch patches[16] = {
		{WF_PIANO,   0.004f, 0.90f, 0.28f, 0.12f}, /* piano */
		{WF_BELL,    0.002f, 0.50f, 0.25f, 0.25f}, /* chromatic percussion */
		{WF_ORGAN,   0.012f, 0.06f, 0.88f, 0.10f}, /* organ */
		{WF_PLUCK,   0.003f, 0.50f, 0.20f, 0.12f}, /* guitar */
		{WF_TRI,     0.004f, 0.25f, 0.55f, 0.08f}, /* bass */
		{WF_STRINGS, 0.090f, 0.30f, 0.80f, 0.25f}, /* strings */
		{WF_STRINGS, 0.070f, 0.25f, 0.75f, 0.25f}, /* ensemble */
		{WF_BRASS,   0.020f, 0.15f, 0.72f, 0.12f}, /* brass */
		{WF_SQUARE,  0.020f, 0.15f, 0.75f, 0.10f}, /* reed */
		{WF_PIPE,    0.030f, 0.08f, 0.80f, 0.15f}, /* pipe */
		{WF_SAW,     0.005f, 0.12f, 0.70f, 0.10f}, /* synth lead */
		{WF_PAD,     0.160f, 0.30f, 0.72f, 0.35f}, /* synth pad */
		{WF_PIANO,   0.005f, 0.40f, 0.30f, 0.15f}, /* synth effects */
		{WF_PLUCK,   0.004f, 0.40f, 0.15f, 0.10f}, /* ethnic */
		{WF_SAW,     0.008f, 0.20f, 0.50f, 0.10f}, /* percussive */
		{WF_SINE,    0.020f, 0.20f, 0.60f, 0.20f}  /* sound effects */
	};
	int fam = prog >> 3;
	if (fam < 0 || fam > 15)
		fam = 0;
	return patches[fam];
}

/* Cyclic sine table: keeps offline MIDI rendering fast enough that track
 * changes stay imperceptible for the player. */
static float g_sine[4096];
static int g_sine_ready;

static void sine_init(void)
{
	if (g_sine_ready)
		return;
	for (int i = 0; i < 4096; i++)
		g_sine[i] = (float)sin(TAU * (double)i / 4096.0);
	g_sine_ready = 1;
}

static inline float ftab(double cycles)
{
	double f = cycles - floor(cycles);
	int i = (int)(f * 4096.0) & 4095;
	return g_sine[i];
}

static float osc(int wf, double ph)
{
	switch (wf) {
	case WF_SAW:
		return (float)(2.0 * ph - 1.0);
	case WF_SQUARE:
		return ph < 0.5 ? 1.0f : -1.0f;
	case WF_TRI:
		return (float)(1.0 - 4.0 * fabs(ph - 0.5));
	case WF_PIANO:
		return 0.62f * ftab(ph) + 0.30f * ftab(2.0 * ph) + 0.14f * ftab(3.0 * ph);
	case WF_BELL:
		return 0.70f * ftab(ph) + 0.26f * ftab(2.76 * ph) + 0.12f * ftab(5.40 * ph);
	case WF_ORGAN:
		return 0.55f * ftab(ph) + 0.32f * ftab(2.0 * ph) + 0.16f * ftab(4.0 * ph);
	case WF_STRINGS:
		return 0.55f * ftab(ph) + 0.28f * ftab(2.01 * ph) + 0.18f * ftab(0.5 * ph);
	case WF_BRASS:
		return 0.55f * ftab(ph) + 0.30f * ftab(2.0 * ph) + 0.15f * (float)(2.0 * ph - 1.0);
	case WF_PIPE:
		return 0.70f * ftab(ph) + 0.25f * (float)(1.0 - 4.0 * fabs(ph - 0.5));
	case WF_PAD:
		return 0.60f * ftab(ph) + 0.25f * ftab(2.0 * ph) + 0.12f * (float)(2.0 * ph - 1.0);
	case WF_PLUCK:
		return 0.55f * (float)(2.0 * ph - 1.0) + 0.35f * ftab(ph) * (float)(1.0 - ph);
	case WF_SINE:
	default:
		return ftab(ph);
	}
}

static float noise_next(uint32_t *state)
{
	uint32_t x = *state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x ? x : 0x1234567u;
	return ((float)(*state & 0xffff) / 32768.0f) - 1.0f;
}

static float voice_render(SVoice *v, float bend_ratio)
{
	float sample;

	if (v->stage == 0) {
		v->env += v->inc;
		if (v->env >= 1.0f) {
			v->env = 1.0f;
			v->stage = 1;
		}
	} else if (v->stage == 1) {
		if (v->env > v->sustain) {
			v->env -= v->decay_rate;
			if (v->env < v->sustain)
				v->env = v->sustain;
			if (v->drum && v->env <= 0.0f) {
				v->env = 0.0f;
				v->active = 0;
				return 0.0f;
			}
		}
	} else {
		v->env -= v->release_rate;
		if (v->env <= 0.0f) {
			v->env = 0.0f;
			v->active = 0;
			return 0.0f;
		}
	}

	double ph = v->phase;
	if (v->drum) {
		int n = v->note;
		if (n == 35 || n == 36) {
			sample = ftab(ph) * 0.95f;
		} else if (n == 38 || n == 40 || n == 39 || n == 37) {
			sample = noise_next(&v->rng) * 0.75f + ftab(ph * 1.5) * 0.20f;
		} else if (n == 42 || n == 44 || n == 46) {
			sample = noise_next(&v->rng) * 0.55f;
		} else if (n >= 41 && n <= 50) {
			sample = ftab(ph) * 0.9f;
		} else {
			sample = noise_next(&v->rng) * 0.7f;
		}
	} else {
		sample = osc(v->wf, ph);
	}

	double freq = v->base_freq * (double)bend_ratio;
	v->phase += freq / OUT_RATE;
	if (v->phase >= 1.0)
		v->phase -= floor(v->phase);

	return sample * v->env * v->amp;
}

static void render_span(int16_t *out, size_t start, size_t end, SVoice *voices, int nv, const float *bend)
{
	float mix[4096];
	for (size_t pos = start; pos < end; pos += 4096) {
		size_t chunk = end - pos;
		if (chunk > 4096)
			chunk = 4096;
		memset(mix, 0, sizeof(float) * chunk);
		for (int v = 0; v < nv; v++) {
			SVoice *sv = &voices[v];
			if (!sv->active)
				continue;
			float br = bend[sv->ch];
			for (size_t i = 0; i < chunk; i++)
				mix[i] += voice_render(sv, br);
		}
		for (size_t i = 0; i < chunk; i++)
			out[pos + i] = clamp16(mix[i] * 32767.0f);
	}
}

static SVoice *voice_pick(SVoice *voices, int ch, int note)
{
	SVoice *best = NULL;
	for (int i = 0; i < MAX_SYNTH; i++) {
		if (voices[i].active && voices[i].ch == ch && voices[i].note == note && !voices[i].drum) {
			voices[i].active = 0;
			return &voices[i];
		}
		if (!voices[i].active && !best)
			best = &voices[i];
	}
	if (best)
		return best;
	/* steal the quietest voice */
	float lo = 2.0f;
	for (int i = 0; i < MAX_SYNTH; i++) {
		float level = voices[i].env * voices[i].amp;
		if (level < lo) {
			lo = level;
			best = &voices[i];
		}
	}
	return best ? best : &voices[0];
}

static void start_note(SVoice *voices, int ch, int note, int vel, int prog, float chvol)
{
	SVoice *v = voice_pick(voices, ch, note);
	if (!v)
		return;
	memset(v, 0, sizeof(*v));
	v->ch = ch;
	v->note = note;
	v->active = 1;
	v->age = ++g_note_age;
	v->rng = 0x9e3779b9u ^ (g_note_age * 2654435761u) ^ ((uint32_t)note << 16);

	if (ch == 9) {
		v->drum = 1;
		int n = note;
		float freq = 180.0f, dur = 0.18f;
		if (n == 35 || n == 36) {
			freq = (n == 35) ? 50.0f : 56.0f;
			dur = 0.28f;
			v->wf = WF_SINE;
		} else if (n == 38 || n == 40 || n == 39 || n == 37) {
			freq = 185.0f;
			dur = 0.20f;
		} else if (n == 42 || n == 44) {
			dur = 0.055f;
		} else if (n == 46) {
			dur = 0.12f;
		} else if (n >= 41 && n <= 50) {
			freq = 70.0f + (float)(n - 41) * 28.0f;
			dur = 0.25f;
		} else if (n == 49 || n == 57 || n == 55) {
			freq = 320.0f;
			dur = 0.45f;
		} else if (n == 51 || n == 59 || n == 53) {
			freq = 420.0f;
			dur = 0.22f;
		} else {
			freq = 220.0f;
			dur = 0.16f;
		}
		v->base_freq = freq;
		v->amp = (vel / 127.0f) * (0.35f + 0.65f * chvol) * 0.55f;
		v->env = 1.0f;
		v->stage = 1;
		v->sustain = 0.0f;
		v->decay_rate = 1.0f / (dur * OUT_RATE);
		v->release_rate = v->decay_rate;
		return;
	}

	Patch p = patch_for_program(prog);
	v->wf = p.wf;
	v->base_freq = note_hz[note & 127];
	v->amp = (vel / 127.0f) * chvol * 0.24f;
	v->phase = 0.0;
	v->env = 0.0f;
	v->stage = 0;
	v->inc = 1.0f / (p.attack * OUT_RATE + 1.0f);
	v->sustain = p.sustain;
	v->decay_rate = (1.0f - p.sustain) / (p.decay * OUT_RATE + 1.0f);
	v->release_rate = p.release;
}

static void release_note(SVoice *voices, int ch, int note)
{
	for (int i = 0; i < MAX_SYNTH; i++) {
		SVoice *v = &voices[i];
		if (v->active && !v->drum && v->ch == ch && v->note == note && v->stage != 2) {
			v->stage = 2;
			v->release_rate = v->env / (v->release_rate * OUT_RATE + 1.0f);
		}
	}
}

static void release_channel(SVoice *voices, int ch)
{
	for (int i = 0; i < MAX_SYNTH; i++) {
		SVoice *v = &voices[i];
		if (v->active && !v->drum && v->ch == ch && v->stage != 2) {
			v->stage = 2;
			v->release_rate = v->env / (v->release_rate * OUT_RATE + 1.0f);
		}
	}
}

static int16_t *midi_render(const uint8_t *data, int loopflag, size_t *out_len, int *out_events, double *out_dur)
{
	MEventList list = {0};
	int ppq = 0;
	if (!midi_parse(data, &list, &ppq))
		return NULL;

	/* Ticks -> sample positions using the tempo map. */
	uint32_t tempo = 500000;
	double sp = 0.0;
	uint64_t last_tick = 0;
	double spt = (double)tempo / 1e6 * OUT_RATE / (double)ppq;
	for (int i = 0; i < list.count; i++) {
		MEvent *e = &list.ev[i];
		sp += (double)(e->tick - last_tick) * spt;
		last_tick = e->tick;
		e->sample = sp;
		if (e->type == EV_TEMPO) {
			tempo = e->val ? e->val : 500000;
			spt = (double)tempo / 1e6 * OUT_RATE / (double)ppq;
		}
	}
	double last_sample = sp;
	size_t tail = (size_t)(2.0 * OUT_RATE);
	size_t cap = (size_t)last_sample + tail;
	const size_t max_cap = (size_t)480 * OUT_RATE;
	if (cap > max_cap)
		cap = max_cap;

	int16_t *out = malloc(cap * sizeof(int16_t));
	if (!out) {
		free(list.ev);
		return NULL;
	}

	sine_init();
	SVoice voices[MAX_SYNTH];
	memset(voices, 0, sizeof(voices));
	int prog[16], vol[16];
	float bend[16];
	for (int i = 0; i < 16; i++) {
		prog[i] = 0;
		vol[i] = 100;
		bend[i] = 1.0f;
	}

	size_t cur = 0;
	double t0 = now_ms();
	for (int i = 0; i < list.count && cur < cap; i++) {
		MEvent *e = &list.ev[i];
		size_t target = (size_t)e->sample;
		if (target > cap)
			target = cap;
		if (target > cur) {
			render_span(out, cur, target, voices, MAX_SYNTH, bend);
			cur = target;
		}
		int ch = e->ch & 15;
		switch (e->type) {
		case EV_PROG:
			prog[ch] = e->a;
			break;
		case EV_CTRL:
			if (e->a == 7) {
				vol[ch] = e->b;
			} else if (e->a == 123 || e->a == 120) {
				release_channel(voices, ch);
			} else if (e->a == 121) {
				vol[ch] = 100;
				bend[ch] = 1.0f;
			}
			break;
		case EV_PITCH: {
			double semis = (double)(int32_t)e->val / 8192.0 * 2.0;
			bend[ch] = (float)pow(2.0, semis / 12.0);
			break;
		}
		case EV_NOTE_OFF:
			release_note(voices, ch, e->a & 127);
			break;
		case EV_NOTE_ON: {
			float cv = vol[ch] / 127.0f;
			cv = cv * cv;
			start_note(voices, ch, e->a & 127, e->b & 127, prog[ch], cv);
			break;
		}
		default:
			break;
		}
	}
	if (cur < cap) {
		size_t end = cur + tail;
		if (end > cap)
			end = cap;
		render_span(out, cur, end, voices, MAX_SYNTH, bend);
		cur = end;
	}

	double ms = now_ms() - t0;
	int peak = 0;
	for (size_t i = 0; i < cur; i++) {
		int a = out[i] < 0 ? -out[i] : out[i];
		if (a > peak)
			peak = a;
	}
	dbg("music events=%d dur=%.1fs render=%.0fms peak=%d loop=%d",
	    list.count, (double)cur / OUT_RATE, ms, peak, loopflag);
	free(list.ev);
	*out_len = cur;
	*out_events = list.count;
	*out_dur = (double)cur / OUT_RATE;
	return out;
}

/* ------------------------------------------------------------------ */
/* Apogee Sound System API                                             */
/* ------------------------------------------------------------------ */

int FX_PlayVOC(void *data, int b, int c, int priority)
{
	(void)c;
	if (!data)
		return 0;
	int16_t *pcm = NULL;
	uint32_t frames = 0, rate = 0;
	if (!voc_decode((const uint8_t *)data, &pcm, &frames, &rate)) {
		free(pcm);
		dbg("FX: VOC decode failed");
		return 0;
	}
	int gain = b;
	if (gain <= 0)
		gain = 255;
	if (gain > 255)
		gain = 255;

	audio_open();
	pthread_mutex_lock(&g_lock);
	FxVoice *slot = NULL;
	int oldest_prio = 999;
	uint32_t oldest_serial = 0xffffffffu;
	for (int i = 0; i < MAX_FX; i++) {
		if (!g_fx[i].active) {
			slot = &g_fx[i];
			break;
		}
	}
	if (!slot) {
		for (int i = 0; i < MAX_FX; i++) {
			if (g_fx[i].priority < oldest_prio ||
			    (g_fx[i].priority == oldest_prio && g_fx[i].serial < oldest_serial)) {
				oldest_prio = g_fx[i].priority;
				oldest_serial = g_fx[i].serial;
				slot = &g_fx[i];
			}
		}
		if (slot && priority < slot->priority) {
			pthread_mutex_unlock(&g_lock);
			free(pcm);
			return 0;
		}
	}
	if (slot) {
		free(slot->pcm);
		slot->pcm = pcm;
		slot->frames = frames;
		slot->rate = rate;
		slot->pos = 0.0;
		slot->step = (double)rate / OUT_RATE;
		slot->gain = gain / 255.0f;
		slot->priority = priority;
		slot->active = 1;
		slot->serial = ++g_fx_serial;
		dbg("FX voc frames=%u rate=%u dur=%.2fs prio=%d", frames, rate,
		    (double)frames / rate, priority);
	} else {
		free(pcm);
	}
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int FX_SetupCard(int card, fx_device *device)
{
	(void)card;
	if (device)
		memset(device, 0, sizeof(*device));
	return 0;
}

char *FX_ErrorString(int err)
{
	(void)err;
	return "";
}

int FX_Init(int SoundCard, int numvoices, int samplebits)
{
	(void)SoundCard;
	(void)samplebits;
	g_voices_hint = numvoices > 0 ? numvoices : 8;
	audio_open();
	return 0;
}

int FX_SetVolume(int vol)
{
	if (vol < 0)
		vol = 0;
	if (vol > 255)
		vol = 255;
	pthread_mutex_lock(&g_lock);
	g_fx_volume = vol;
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int FX_Shutdown(void)
{
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < MAX_FX; i++) {
		free(g_fx[i].pcm);
		memset(&g_fx[i], 0, sizeof(g_fx[i]));
	}
	g_music_active = 0;
	SDL_AudioDeviceID dev = audio_detach_locked();
	pthread_mutex_unlock(&g_lock);
	audio_close_device(dev);
	return 0;
}

int FX_ConvertVOC(void *snd)
{
	(void)snd;
	return 0;
}

int MUSIC_Init(int card, int port)
{
	(void)card;
	(void)port;
	audio_open();
	return 0;
}

char *MUSIC_ErrorString(int err)
{
	(void)err;
	return "";
}

int MUSIC_SetVolume(int vol)
{
	if (vol < 0)
		vol = 0;
	if (vol > 255)
		vol = 255;
	pthread_mutex_lock(&g_lock);
	g_music_volume = vol;
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int MUSIC_PlaySong(void *buffer, int loopflag)
{
	if (!buffer)
		return 0;
	size_t len = 0;
	int events = 0;
	double dur = 0.0;
	int16_t *pcm = midi_render((const uint8_t *)buffer, loopflag, &len, &events, &dur);
	if (!pcm) {
		dbg("music: MIDI parse/render failed");
		return 0;
	}
	audio_open();
	pthread_mutex_lock(&g_lock);
	int16_t *old = g_music_pcm;
	g_music_pcm = pcm;
	g_music_len = len;
	g_music_pos = 0.0;
	g_music_loop = loopflag ? 1 : 0;
	g_music_active = 1;
	pthread_mutex_unlock(&g_lock);
	free(old);
	(void)events;
	(void)dur;
	return 0;
}

int MUSIC_StopSong(void)
{
	pthread_mutex_lock(&g_lock);
	g_music_active = 0;
	g_music_pos = 0.0;
	pthread_mutex_unlock(&g_lock);
	return 0;
}

int MUSIC_Shutdown(void)
{
	pthread_mutex_lock(&g_lock);
	g_music_active = 0;
	free(g_music_pcm);
	g_music_pcm = NULL;
	g_music_len = 0;
	for (int i = 0; i < MAX_FX; i++) {
		free(g_fx[i].pcm);
		memset(&g_fx[i], 0, sizeof(g_fx[i]));
	}
	SDL_AudioDeviceID dev = audio_detach_locked();
	pthread_mutex_unlock(&g_lock);
	audio_close_device(dev);
	return 0;
}
