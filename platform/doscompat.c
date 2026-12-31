/*
 * DOS/Borland runtime compatibility for the Hocus Pocus port.
 * Keyboard queues, BIOS/DOS interrupt shims, string/free helpers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "hp_dos.h"
#include "plat_internal.h"

/* ------------------------------------------------------------------ */
/* Keyboard                                                            */
/* ------------------------------------------------------------------ */

#define HWQ_SIZE 256
#define ASCIIQ_SIZE 1024

static uint8_t hwq[HWQ_SIZE];
static int hwq_head, hwq_tail;
static uint8_t asciiq[ASCIIQ_SIZE];
static int asciiq_head, asciiq_tail;
static int kbd_current = 0;
static hpdos_isr_t kbd_isr;
static int shift_down, ctrl_down, alt_down;

void hpdos_setvect(int no, hpdos_isr_t isr)
{
	if (no == 9)
		kbd_isr = isr;
}

hpdos_isr_t hpdos_getvect(int no)
{
	if (no == 9)
		return kbd_isr;
	return NULL;
}

int plat_kbd_isr_installed(void)
{
	return kbd_isr != NULL;
}

void plat_kbd_invoke_isr(void)
{
	if (kbd_isr)
		kbd_isr();
}

int plat_kbd_current_scan(void)
{
	return kbd_current;
}

void plat_kbd_set_current(int sc)
{
	kbd_current = sc & 0xFF;
}

static void hw_push(uint8_t sc)
{
	int next = (hwq_tail + 1) % HWQ_SIZE;
	if (next == hwq_head)
		return;
	hwq[hwq_tail] = sc;
	hwq_tail = next;
}

int plat_kbd_pop_hw(void)
{
	if (hwq_head == hwq_tail)
		return -1;
	{
		uint8_t v = hwq[hwq_head];
		hwq_head = (hwq_head + 1) % HWQ_SIZE;
		return v;
	}
}

static void ascii_push(uint8_t c)
{
	int next = (asciiq_tail + 1) % ASCIIQ_SIZE;
	if (next == asciiq_head)
		return;
	asciiq[asciiq_tail] = c;
	asciiq_tail = next;
}

int plat_kbd_ascii_pending(void)
{
	return asciiq_head != asciiq_tail;
}

int plat_kbd_pop_ascii(void)
{
	uint8_t v;
	if (asciiq_head == asciiq_tail)
		return -1;
	v = asciiq[asciiq_head];
	asciiq_head = (asciiq_head + 1) % ASCIIQ_SIZE;
	return v;
}

static int is_extended_key(uint8_t sc)
{
	switch (sc) {
	case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44:
	case 0x47: case 0x48: case 0x49: case 0x4B: case 0x4D:
	case 0x4F: case 0x50: case 0x51: case 0x52: case 0x53:
	case 0x57: case 0x58:
		return 1;
	default:
		return 0;
	}
}

static const char sc_plain[0x59] = {
	[0x01]='\x1b',
	[0x02]='1',[0x03]='2',[0x04]='3',[0x05]='4',[0x06]='5',
	[0x07]='6',[0x08]='7',[0x09]='8',[0x0A]='9',[0x0B]='0',
	[0x0C]='-',[0x0D]='=',[0x0E]='\b',[0x0F]='\t',
	[0x10]='q',[0x11]='w',[0x12]='e',[0x13]='r',[0x14]='t',
	[0x15]='y',[0x16]='u',[0x17]='i',[0x18]='o',[0x19]='p',
	[0x1A]='[',[0x1B]=']',[0x1C]='\r',
	[0x1E]='a',[0x1F]='s',[0x20]='d',[0x21]='f',[0x22]='g',
	[0x23]='h',[0x24]='j',[0x25]='k',[0x26]='l',[0x27]=';',
	[0x28]='\'',[0x29]='`',[0x2B]='\\',
	[0x2C]='z',[0x2D]='x',[0x2E]='c',[0x2F]='v',[0x30]='b',
	[0x31]='n',[0x32]='m',[0x33]=',',[0x34]='.',[0x35]='/',
	[0x37]='*',[0x39]=' ',
	[0x4A]='-',[0x4E]='+',
};

static const char sc_shift[0x59] = {
	[0x01]='\x1b',
	[0x02]='!',[0x03]='@',[0x04]='#',[0x05]='$',[0x06]='%',
	[0x07]='^',[0x08]='&',[0x09]='*',[0x0A]='(',[0x0B]=')',
	[0x0C]='_',[0x0D]='+',[0x0E]='\b',[0x0F]='\t',
	[0x10]='Q',[0x11]='W',[0x12]='E',[0x13]='R',[0x14]='T',
	[0x15]='Y',[0x16]='U',[0x17]='I',[0x18]='O',[0x19]='P',
	[0x1A]='{',[0x1B]='}',[0x1C]='\r',
	[0x1E]='A',[0x1F]='S',[0x20]='D',[0x21]='F',[0x22]='G',
	[0x23]='H',[0x24]='J',[0x25]='K',[0x26]='L',[0x27]=':',
	[0x28]='"',[0x29]='~',[0x2B]='|',
	[0x2C]='Z',[0x2D]='X',[0x2E]='C',[0x2F]='V',[0x30]='B',
	[0x31]='N',[0x32]='M',[0x33]='<',[0x34]='>',[0x35]='?',
	[0x37]='*',[0x39]=' ',
	[0x4A]='-',[0x4E]='+',
};

void plat_kbd_push_scan(uint8_t sc)
{
	uint8_t base = sc & 0x7F;

	if (base == 0x2A || base == 0x36)
		shift_down = !(sc & 0x80);
	else if (base == 0x1D)
		ctrl_down = !(sc & 0x80);
	else if (base == 0x38)
		alt_down = !(sc & 0x80);

	hw_push(sc);

	if (sc & 0x80)
		return;

	if (is_extended_key(sc)) {
		ascii_push(0);
		ascii_push(sc);
		return;
	}
	if (sc < 0x59) {
		char c = shift_down ? sc_shift[sc] : sc_plain[sc];
		if (c)
			ascii_push((uint8_t)c);
	}
}

/* DOS style kbhit/getch */
int kbhit(void)
{
	plat_pump();
	if (plat_kbd_ascii_pending())
		return 1;
	return plat_boot_key_poll();
}

int getch(void)
{
	for (;;) {
		int c;
		plat_pump();
		c = plat_kbd_pop_ascii();
		if (c >= 0)
			return c;
		usleep(500);
	}
}

void clrscr(void)
{
	memset(vg_text, 0, sizeof(vg_text));
}

void gotoxy(int x, int y)
{
	(void)x;
	(void)y;
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                           */
/* ------------------------------------------------------------------ */

void hpdos_outp(int port, int val)
{
	vg_outp(port, (uint8_t)val);
}

int hpdos_inp(int port)
{
	return vg_inp(port);
}

void hpdos_sound(int freq)
{
	(void)freq;
}

void hpdos_nosound(void)
{
}

void hpdos_delay(int ms)
{
	while (ms-- > 0) {
		plat_pump();
		usleep(1000);
	}
}

int hpdos_int86(int intno, union REGS *in, union REGS *out)
{
	if (out && in != out)
		*out = *in;
	if (intno == 0x10 && in && in->h.ah == 0x00) {
		if (in->h.al == 0x03 || in->h.al == 0x02)
			vg_enter_text_mode();
	}
	if (intno == 0x21 && in && in->h.ah == 0x0C) {
		/* clear keyboard buffer */
		asciiq_head = asciiq_tail = 0;
		hwq_head = hwq_tail = 0;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Memory / strings                                                    */
/* ------------------------------------------------------------------ */

void *farmalloc(size_t size)
{
	return malloc(size);
}

void farfree(void *p)
{
	free(p);
}

void setmem(void *dest, size_t count, int value)
{
	vg_set_mem(dest, count, value);
}

static char *num_to_str(long value, char *buf, int radix)
{
	char tmp[40];
	int neg = 0, n = 0;
	unsigned long v;

	if (radix < 2 || radix > 36) {
		buf[0] = 0;
		return buf;
	}
	if (radix == 10 && value < 0) {
		neg = 1;
		v = (unsigned long)(-(value + 1)) + 1u;
	} else {
		v = (unsigned long)value;
	}
	do {
		int d = (int)(v % (unsigned long)radix);
		tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
		v /= (unsigned long)radix;
	} while (v && n < (int)sizeof(tmp));
	{
		int i = 0;
		if (neg)
			buf[i++] = '-';
		while (n > 0)
			buf[i++] = tmp[--n];
		buf[i] = 0;
	}
	return buf;
}

char *itoa(int value, char *buffer, int radix)
{
	return num_to_str((long)value, buffer, radix);
}

char *ltoa(long value, char *buffer, int radix)
{
	return num_to_str(value, buffer, radix);
}

char *strupr(char *s)
{
	char *p = s;
	while (*p) {
		*p = (char)toupper((unsigned char)*p);
		p++;
	}
	return s;
}

char *strlwr(char *s)
{
	char *p = s;
	while (*p) {
		*p = (char)tolower((unsigned char)*p);
		p++;
	}
	return s;
}

int stricmp(const char *a, const char *b)
{
	return strcasecmp(a, b);
}

int strcmpi(const char *a, const char *b)
{
	return strcasecmp(a, b);
}

int strnicmp(const char *a, const char *b, size_t n)
{
	return strncasecmp(a, b, n);
}

int strncmpi(const char *a, const char *b, size_t n)
{
	return strncasecmp(a, b, n);
}

void CopyBytes(void *dest, void *source, unsigned short count)
{
	vg_copy_bytes(dest, source, count);
}
