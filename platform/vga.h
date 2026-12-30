/*
 * Planar VGA (mode X style) emulation for the Hocus Pocus port.
 *
 * Video memory is stored as four 64K planes.  Game pointers (drawPtr,
 * screenpagePtr[]) point into a flat arena; any dereference goes through
 * vg_read_off/vg_write_off so that the graphics controller registers
 * (plane mask, bit mask, read map, latches) behave like real hardware.
 */
#ifndef HP_PLAT_VGA_H
#define HP_PLAT_VGA_H

#include <stdint.h>
#include <stddef.h>

#define VG_ARENA_SIZE 0x20000
#define VG_ARENA_BIAS 0x8000

extern uint8_t vg_arena[VG_ARENA_SIZE];
extern uint8_t vg_text[4000];
extern uint8_t vg_bda[0x500];

extern uint8_t vg_vram[4][65536];
extern uint8_t vg_latch[4];
extern uint8_t vg_seq[8];	/* sequencer registers */
extern uint8_t vg_gc[16];	/* graphics controller registers */
extern uint8_t vg_crtc[32];	/* CRTC registers */
extern uint8_t vg_dac[256][3];	/* 6-bit palette components */
extern int vg_text_mode;

static inline uint32_t vg_ptr_off(const void *p)
{
	const uint8_t *b = vg_arena + VG_ARENA_BIAS;
	return (uint32_t)((uintptr_t)((const uint8_t *)p - b)) & 0xFFFFu;
}

uint8_t vg_read_off(uint32_t off);
void vg_write_off(uint32_t off, uint8_t val);

#define VG_PEEK(p) vg_read_off(vg_ptr_off(p))
#define VG_POKE(p, v) vg_write_off(vg_ptr_off(p), (uint8_t)(v))

void vg_reset(void);
void vg_enter_text_mode(void);
void vg_outp(int port, uint8_t val);
uint8_t vg_inp(int port);

void vg_render_rgb(uint8_t *rgb);	/* 320*200*3 bytes */
int vg_save_ppm(const char *path);
void vg_copy_bytes(void *dest, const void *source, size_t count);
void vg_set_mem(void *dest, size_t count, int value);

int vg_in_arena(const void *p);
uint32_t vg_display_start(void);

#endif
