/*
 * Planar VGA emulation for the Hocus Pocus SDL2/C11 port.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "hp_dos.h"
#include "plat_internal.h"

uint8_t vg_arena[VG_ARENA_SIZE];
uint8_t vg_text[4000];
uint8_t vg_bda[0x500];

uint8_t vg_vram[4][65536];
uint8_t vg_latch[4];
uint8_t vg_seq[8];
uint8_t vg_gc[16];
uint8_t vg_crtc[32];
uint8_t vg_dac[256][3];
int vg_text_mode;

static int seq_idx, gc_idx, crtc_idx;
static int dac_write_idx, dac_write_comp;
static int dac_read_idx, dac_read_comp;

int vg_in_arena(const void *p)
{
	const uint8_t *b = (const uint8_t *)p;
	return b >= vg_arena && b < vg_arena + VG_ARENA_SIZE;
}

void vg_reset(void)
{
	memset(vg_vram, 0, sizeof(vg_vram));
	memset(vg_latch, 0, sizeof(vg_latch));
	memset(vg_seq, 0, sizeof(vg_seq));
	memset(vg_gc, 0, sizeof(vg_gc));
	memset(vg_crtc, 0, sizeof(vg_crtc));
	memset(vg_dac, 0, sizeof(vg_dac));
	memset(vg_arena, 0, sizeof(vg_arena));
	memset(vg_text, 0, sizeof(vg_text));
	seq_idx = gc_idx = crtc_idx = 0;
	dac_write_idx = dac_write_comp = 0;
	dac_read_idx = dac_read_comp = 0;
	vg_gc[8] = 0xFF;	/* bit mask: all bits pass data */
	vg_seq[2] = 0x0F;	/* map mask: all planes enabled */
	vg_crtc[9] = 1;		/* max scan line */
	vg_crtc[0x17] = 0xE3;
	vg_text_mode = 0;
}

/* StartPlanarVGA() from VGAMODEX.ASM */
void StartPlanarVGA(void)
{
	vg_reset();
	vg_text_mode = 0;
}

void vg_enter_text_mode(void)
{
	vg_text_mode = 1;
	memset(vg_text, 0, sizeof(vg_text));
	/* mode 3 text: reset CRTC start, default 3D4/3D5 and 3B8 decode */
	vg_crtc[0x0C] = 0;
	vg_crtc[0x0D] = 0;
}

void vg_outp(int port, uint8_t val)
{
	switch (port & 0xFFFF) {
	case 0x3C4: seq_idx = val & 7; break;
	case 0x3C5: if (seq_idx < 8) vg_seq[seq_idx] = val; break;
	case 0x3CE: gc_idx = val & 0x0F; break;
	case 0x3CF: if (gc_idx < 16) vg_gc[gc_idx] = val; break;
	case 0x3D4: crtc_idx = val & 0x1F; break;
	case 0x3D5: if (crtc_idx < 32) vg_crtc[crtc_idx] = val; break;
	case 0x3C8:
		dac_write_idx = val;
		dac_write_comp = 0;
		break;
	case 0x3C9: {
		int idx = dac_write_idx & 0xFF;
		int comp = dac_write_comp;
		vg_dac[idx][comp] = val & 0x3F;
		comp++;
		if (comp >= 3) {
			comp = 0;
			dac_write_idx = (dac_write_idx + 1) & 0xFF;
		}
		dac_write_comp = comp;
		break;
	}
	case 0x3C7:
		dac_read_idx = val;
		dac_read_comp = 0;
		break;
	case 0x3C0:	/* attribute controller: ignored */
	case 0x3C2:
	case 0x3DA:
	case 0x3D8:
		break;
	case 0x60:
	case 0x61:
	case 0x20:
	case 0x201:
		break;
	default:
		break;
	}
}

uint8_t vg_inp(int port)
{
	switch (port & 0xFFFF) {
	case 0x3DA: {
		uint64_t now = plat_now_ns();
		uint64_t phase = now % 14285714ull;
		plat_pump();
		/* In fast test mode make each vertical-retrace wait return at once
		 * (alternating bit) so intro fades do not consume real time and
		 * scripted key events land on a deterministic game state. */
		if (plat_fast_mode()) {
			static int fast_retrace;
			fast_retrace ^= 1;
			return fast_retrace ? 0x08 : 0x00;
		}
		/* retrace window: last 1.2 ms of each 70 Hz frame */
		return (phase >= 14285714ull - 1200000ull) ? 0x08 : 0x00;
	}
	case 0x3C5: return seq_idx < 8 ? vg_seq[seq_idx] : 0;
	case 0x3CF: return gc_idx < 16 ? vg_gc[gc_idx] : 0;
	case 0x3D5: return crtc_idx < 32 ? vg_crtc[crtc_idx] : 0;
	case 0x3C9: {
		int idx = dac_read_idx & 0xFF;
		int comp = dac_read_comp;
		uint8_t v = vg_dac[idx][comp];
		comp++;
		if (comp >= 3) {
			comp = 0;
			dac_read_idx = (dac_read_idx + 1) & 0xFF;
		}
		dac_read_comp = comp;
		return v;
	}
	case 0x3C7: return (uint8_t)dac_read_idx;
	case 0x60:
		return (uint8_t)plat_kbd_current_scan();
	case 0x61:
		return 0;
	case 0x201:
		return 0xF0;	/* no joystick buttons pressed */
	default:
		return 0;
	}
}

static inline uint8_t ror8(uint8_t v, int n)
{
	n &= 7;
	return n ? (uint8_t)((v >> n) | (v << (8 - n))) : v;
}

uint8_t vg_read_off(uint32_t off)
{
	off &= 0xFFFFu;
	vg_latch[0] = vg_vram[0][off];
	vg_latch[1] = vg_vram[1][off];
	vg_latch[2] = vg_vram[2][off];
	vg_latch[3] = vg_vram[3][off];
	return vg_vram[vg_gc[4] & 3][off];
}

void vg_write_off(uint32_t off, uint8_t val)
{
	uint8_t pmask, bmask;
	int p;

	off &= 0xFFFFu;
	pmask = vg_seq[2] & 0x0F;
	if (!pmask)
		return;

	bmask = vg_gc[8];
	if (vg_gc[3] & 0x07)
		val = ror8(val, vg_gc[3] & 0x07);

	for (p = 0; p < 4; p++) {
		if (!(pmask & (1u << p)))
			continue;
		vg_vram[p][off] = (uint8_t)((vg_latch[p] & ~bmask) | (val & bmask));
	}
}

/* CopyBytes() from BYTECOPY.ASM, with VGA-aware semantics */
void vg_copy_bytes(void *dest, const void *source, size_t count)
{
	int dv = vg_in_arena(dest);
	int sv = vg_in_arena(source);

	if (!dv && !sv) {
		memmove(dest, source, count);
		return;
	}
	if (sv && dv) {
		uint32_t so = vg_ptr_off(source);
		uint32_t d_o = vg_ptr_off(dest);
		size_t i;
		for (i = 0; i < count; i++) {
			uint8_t v = vg_read_off((so + (uint32_t)i) & 0xFFFFu);
			vg_write_off((d_o + (uint32_t)i) & 0xFFFFu, v);
		}
	} else if (sv) {
		uint32_t so = vg_ptr_off(source);
		uint8_t *d = (uint8_t *)dest;
		size_t i;
		for (i = 0; i < count; i++)
			d[i] = vg_read_off((so + (uint32_t)i) & 0xFFFFu);
	} else {
		uint32_t d_o = vg_ptr_off(dest);
		const uint8_t *s = (const uint8_t *)source;
		size_t i;
		for (i = 0; i < count; i++)
			vg_write_off((d_o + (uint32_t)i) & 0xFFFFu, s[i]);
	}
}

void vg_set_mem(void *dest, size_t count, int value)
{
	if (vg_in_arena(dest)) {
		uint32_t o = vg_ptr_off(dest);
		size_t i;
		for (i = 0; i < count; i++)
			vg_write_off((o + (uint32_t)i) & 0xFFFFu, (uint8_t)value);
	} else {
		memset(dest, value, count);
	}
}

uint32_t vg_display_start(void)
{
	if (vg_text_mode)
		return 0;
	return ((uint32_t)vg_crtc[0x0C] << 8) | (uint32_t)vg_crtc[0x0D];
}

static inline uint8_t dac_to8(uint8_t v)
{
	v &= 0x3F;
	return (uint8_t)((v << 2) | (v >> 4));
}

void vg_render_rgb(uint8_t *rgb)
{
	uint8_t pal[256][3];
	uint32_t start;
	int x, y, p;

	if (vg_text_mode) {
		plat_text_render(rgb);
		return;
	}
	for (p = 0; p < 256; p++) {
		pal[p][0] = dac_to8(vg_dac[p][0]);
		pal[p][1] = dac_to8(vg_dac[p][1]);
		pal[p][2] = dac_to8(vg_dac[p][2]);
	}
	start = vg_display_start();
	for (y = 0; y < 200; y++) {
		uint32_t row = (start + (uint32_t)y * 80u) & 0xFFFFu;
		uint8_t *line = rgb + (size_t)y * 320 * 3;
		for (x = 0; x < 320; x++) {
			uint32_t off = (row + (uint32_t)(x >> 2)) & 0xFFFFu;
			uint8_t c = vg_vram[x & 3][off];
			line[x * 3 + 0] = pal[c][0];
			line[x * 3 + 1] = pal[c][1];
			line[x * 3 + 2] = pal[c][2];
		}
	}
}

int vg_save_ppm(const char *path)
{
	static uint8_t rgb[320 * 200 * 3];
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return 0;
	vg_render_rgb(rgb);
	fprintf(fp, "P6\n320 200\n255\n");
	fwrite(rgb, 1, sizeof(rgb), fp);
	fclose(fp);
	return 1;
}
