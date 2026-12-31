/* Internal platform interface shared by vga.c, doscompat.c, sdldisp.c. */
#ifndef HP_PLAT_INTERNAL_H
#define HP_PLAT_INTERNAL_H

#include <stdint.h>
#include <stddef.h>

/* doscompat.c */
void plat_kbd_push_scan(uint8_t scancode);	/* raw set-1 make/break byte */
int plat_kbd_pop_hw(void);			/* -1 if empty */
void plat_kbd_set_current(int sc);
int plat_kbd_current_scan(void);
int plat_kbd_isr_installed(void);
void plat_kbd_invoke_isr(void);
int plat_kbd_pop_ascii(void);			/* -1 if empty */
int plat_kbd_ascii_pending(void);

/* sdldisp.c */
void plat_init(void);
void plat_pump(void);
double plat_now_ms(void);
uint64_t plat_now_ns(void);
int plat_fast_mode(void);
int plat_boot_key_poll(void);			/* inject HOCUS_BOOT_KEYS once idle */
void plat_text_render(uint8_t *rgb);		/* 320x200x3 */
void plat_shutdown(void);

/* vga.c helpers used by the script harness / text renderer */
void vg_render_rgb(uint8_t *rgb);
int vg_save_ppm(const char *path);

#endif
