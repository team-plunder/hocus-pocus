/*
 * hocus-pocus SDL2/C11 port - DOS compatibility layer.
 * Declarations shared by the original DOS source and the platform layer.
 */
#ifndef HP_DOS_H
#define HP_DOS_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>

#include "vga.h"

#define interrupt
#define far
#define near
#define huge

/* ------------------------------------------------------------------ */
/* VGA arena / segmented memory emulation                              */
/* ------------------------------------------------------------------ */

union REGS {
	struct { uint8_t al, ah, bl, bh, cl, ch, dl, dh; } h;
	struct { uint16_t ax, bx, cx, dx, si, di, cflag; } x;
};

#define MK_FP(seg, off) \
	((void *)(uintptr_t)( \
		((unsigned)(seg) == 0xA000u) ? (uintptr_t)(vg_arena + VG_ARENA_BIAS + (size_t)(unsigned)(off)) : \
		((unsigned)(seg) == 0xB800u) ? (uintptr_t)(vg_text + (size_t)(unsigned)(off)) : \
		(uintptr_t)(vg_bda + (size_t)(unsigned)((off) & 0x4FFu)) ))

int hpdos_int86(int intno, union REGS *in, union REGS *out);
#define int86 hpdos_int86

void hpdos_outp(int port, int val);
int hpdos_inp(int port);
#define outp(p, v) hpdos_outp((int)(p), (int)(v))
#define inp(p) hpdos_inp((int)(p))

void hpdos_sound(int freq);
void hpdos_nosound(void);
#define sound(f) hpdos_sound((int)(f))
#define nosound() hpdos_nosound()

void hpdos_delay(int ms);
#define delay(ms) hpdos_delay((int)(ms))

typedef void (*hpdos_isr_t)(void);
hpdos_isr_t hpdos_getvect(int no);
void hpdos_setvect(int no, hpdos_isr_t isr);
#define getvect(n) hpdos_getvect((int)(n))
#define setvect(n, v) hpdos_setvect((int)(n), (hpdos_isr_t)(v))

/* ------------------------------------------------------------------ */
/* Borland runtime helpers                                            */
/* ------------------------------------------------------------------ */

void *farmalloc(size_t size);
void farfree(void *p);

void setmem(void *dest, size_t count, int value);

char *itoa(int value, char *buffer, int radix);
char *ltoa(long value, char *buffer, int radix);
char *strupr(char *s);
char *strlwr(char *s);
int stricmp(const char *a, const char *b);
int strcmpi(const char *a, const char *b);
int strnicmp(const char *a, const char *b, size_t n);
int strncmpi(const char *a, const char *b, size_t n);

#ifndef random
#define random(n) ((int)(rand() % (int)(n)))
#endif

int kbhit(void);
int getch(void);
void clrscr(void);
void gotoxy(int x, int y);

/* platform control (used by the patched game sources) */
void plat_pump(void);
int plat_bot_stepping(void);
void plat_bot_step(void);
int plat_fast_mode(void);
void plat_wait_vbl(void);
int plat_in_retrace(void);
void plat_ensure_init(void);

#endif
