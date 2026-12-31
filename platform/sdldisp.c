/*
 * Display, input and scripted-test harness for the Hocus Pocus port.
 *
 * Headless by default: no window is created; frames are only rendered when
 * the script asks for a screenshot.  Set HOCUS_WINDOW=1 to open an SDL2
 * window and accept real keyboard input.
 *
 * Script file (env HOCUS_SCRIPT): one event per line, time in milliseconds
 * since startup:
 *     <t> key <name> [hold_ms]     press and release
 *     <t> keydown <name>
 *     <t> keyup <name>
 *     <t> joy x <v>                left stick X, -1..1
 *     <t> joy y <v>                left stick Y, -1 (up) .. 1 (down)
 *     <t> joy b1 <0|1>             gamepad buttons A/B/X/Y
 *     <t> shot <path.ppm>
 *     <t> quit
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

#include "hp_dos.h"
#include "plat_internal.h"
#include "joystick.h"
#include "vga_font8x16.h"

#ifdef HOCUS_HAVE_SDL
#include <SDL.h>
#endif

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */

static uint64_t start_ns;
static int started;
static int fast_mode;

uint64_t plat_now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

double plat_now_ms(void)
{
	return (double)(plat_now_ns() - start_ns) / 1e6;
}

int plat_fast_mode(void)
{
	if (fast_mode)
		return 1;
	return getenv("HOCUS_FAST") != NULL;
}

/* ------------------------------------------------------------------ */
/* Script harness                                                      */
/* ------------------------------------------------------------------ */

enum { EV_KEY, EV_SHOT, EV_QUIT, EV_JOY };

typedef struct {
	double t;
	int type;
	int code;		/* key: set-1 scancode */
	double dur;		/* key: hold duration ms (0 = script-managed) */
	char path[512];
} ScriptEvent;

static ScriptEvent *events;
static int num_events, next_event;

static struct { double t; int code; } pending_up[512];
static int num_pending_up;

static const struct { const char *name; int code; } key_names[] = {
	{"esc", 0x01}, {"escape", 0x01}, {"enter", 0x1C}, {"return", 0x1C},
	{"space", 0x39}, {"tab", 0x0F}, {"backspace", 0x0E}, {"bksp", 0x0E},
	{"lshift", 0x2A}, {"rshift", 0x36}, {"shift", 0x2A},
	{"lctrl", 0x1D}, {"rctrl", 0x1D}, {"ctrl", 0x1D},
	{"lalt", 0x38}, {"ralt", 0x38}, {"alt", 0x38},
	{"capslk", 0x3A}, {"capslock", 0x3A}, {"numlk", 0x45}, {"scrlk", 0x46},
	{"up", 0x48}, {"down", 0x50}, {"left", 0x4B}, {"right", 0x4D},
	{"home", 0x47}, {"end", 0x4F}, {"pgup", 0x49}, {"pgdn", 0x51},
	{"ins", 0x52}, {"del", 0x53}, {"num5", 0x4C},
	{"f1", 0x3B}, {"f2", 0x3C}, {"f3", 0x3D}, {"f4", 0x3E}, {"f5", 0x3F},
	{"f6", 0x40}, {"f7", 0x41}, {"f8", 0x42}, {"f9", 0x43}, {"f10", 0x44},
	{"f11", 0x57}, {"f12", 0x58},
	{"minus", 0x0C}, {"equal", 0x0D}, {"lbracket", 0x1A}, {"rbracket", 0x1B},
	{"backslash", 0x2B}, {"semicolon", 0x27}, {"quote", 0x28}, {"grave", 0x29},
	{"comma", 0x33}, {"period", 0x34}, {"slash", 0x35},
	{NULL, 0}
};

static const struct { char ch; int code; } char_codes[] = {
	{'1', 0x02}, {'2', 0x03}, {'3', 0x04}, {'4', 0x05}, {'5', 0x06},
	{'6', 0x07}, {'7', 0x08}, {'8', 0x09}, {'9', 0x0A}, {'0', 0x0B},
	{'q', 0x10}, {'w', 0x11}, {'e', 0x12}, {'r', 0x13}, {'t', 0x14},
	{'y', 0x15}, {'u', 0x16}, {'i', 0x17}, {'o', 0x18}, {'p', 0x19},
	{'a', 0x1E}, {'s', 0x1F}, {'d', 0x20}, {'f', 0x21}, {'g', 0x22},
	{'h', 0x23}, {'j', 0x24}, {'k', 0x25}, {'l', 0x26},
	{'z', 0x2C}, {'x', 0x2D}, {'c', 0x2E}, {'v', 0x2F}, {'b', 0x30},
	{'n', 0x31}, {'m', 0x32},
	{0, 0}
};

static int lookup_key(const char *name)
{
	int i;
	if (!name || !name[0])
		return -1;
	if (name[1] == 0) {
		char c = (char)tolower((unsigned char)name[0]);
		for (i = 0; char_codes[i].code; i++)
			if (char_codes[i].ch == c)
				return char_codes[i].code;
	}
	for (i = 0; key_names[i].name; i++)
		if (!strcasecmp(name, key_names[i].name))
			return key_names[i].code;
	return -1;
}

/* ------------------------------------------------------------------ */
/* Deterministic menu boot keys (env HOCUS_BOOT_KEYS)                  */
/*                                                                     */
/* HOCUS_BOOT_KEYS is a comma-separated list of key names.  Each key   */
/* is pushed through the keyboard queue only after kbhit() has been     */
/* polled empty for BOOT_IDLE_POLLS consecutive frames, so menu input  */
/* lands once the game is actually waiting for it and cannot be eaten  */
/* by intro fades or key-flush loops.                                  */
/* ------------------------------------------------------------------ */
#define BOOT_IDLE_POLLS 24
#define BOOT_MAX_KEYS 32

static int boot_keys[BOOT_MAX_KEYS];
static int boot_key_count, boot_key_next, boot_idle_polls;

static void load_boot_keys(const char *spec)
{
	char buf[512];
	char *save = NULL, *tok;

	if (!spec || !*spec || strlen(spec) >= sizeof(buf))
		return;
	strcpy(buf, spec);
	for (tok = strtok_r(buf, ", \t\r\n", &save); tok;
	     tok = strtok_r(NULL, ", \t\r\n", &save)) {
		int code = lookup_key(tok);
		if (code >= 0 && boot_key_count < BOOT_MAX_KEYS)
			boot_keys[boot_key_count++] = code;
	}
}

int plat_boot_key_poll(void)
{
	if (boot_key_next >= boot_key_count)
		return 0;
	if (++boot_idle_polls < BOOT_IDLE_POLLS)
		return 0;
	boot_idle_polls = 0;
	plat_kbd_push_scan((uint8_t)boot_keys[boot_key_next++]);
	return 1;
}

static void load_script(const char *path)
{
	FILE *fp = fopen(path, "r");
	char line[1024];
	int cap = 64;

	if (!fp)
		return;
	events = malloc(sizeof(*events) * cap);
	while (fgets(line, sizeof(line), fp)) {
		char cmd[64], arg1[512], arg2[64];
		double t;
		int n, code;

		if (line[0] == '#' || line[0] == '\n')
			continue;
		n = sscanf(line, "%lf %63s %511s %63s", &t, cmd, arg1, arg2);
		if (n < 2)
			continue;
		if (num_events == cap) {
			cap *= 2;
			events = realloc(events, sizeof(*events) * cap);
		}
		memset(&events[num_events], 0, sizeof(*events));
		events[num_events].t = t;
		if (!strcmp(cmd, "quit")) {
			events[num_events].type = EV_QUIT;
		} else if (!strcmp(cmd, "shot")) {
			events[num_events].type = EV_SHOT;
			if (n >= 3)
				snprintf(events[num_events].path, sizeof(events[num_events].path), "%s", arg1);
		} else if (!strcmp(cmd, "joy")) {
			if (n < 4)
				continue;
			if (!strcmp(arg1, "x"))
				events[num_events].code = 0;
			else if (!strcmp(arg1, "y"))
				events[num_events].code = 1;
			else if (!strcmp(arg1, "b1"))
				events[num_events].code = 2;
			else if (!strcmp(arg1, "b2"))
				events[num_events].code = 3;
			else if (!strcmp(arg1, "b3"))
				events[num_events].code = 4;
			else if (!strcmp(arg1, "b4"))
				events[num_events].code = 5;
			else
				continue;
			events[num_events].type = EV_JOY;
			events[num_events].dur = atof(arg2);
		} else if (!strcmp(cmd, "key") || !strcmp(cmd, "keydown") || !strcmp(cmd, "keyup")) {
			if (n < 3)
				continue;
			code = lookup_key(arg1);
			if (code < 0) {
				fprintf(stderr, "script: unknown key '%s'\n", arg1);
				continue;
			}
			events[num_events].type = EV_KEY;
			events[num_events].code = code;
			if (!strcmp(cmd, "key"))
				events[num_events].dur = (n >= 4) ? atof(arg2) : 80.0;
			else
				events[num_events].dur = (!strcmp(cmd, "keydown")) ? -1.0 : 0.0;
		} else {
			continue;
		}
		num_events++;
	}
	fclose(fp);
}

/* ------------------------------------------------------------------ */
/* SDL window (optional)                                               */
/* ------------------------------------------------------------------ */

#ifdef HOCUS_HAVE_SDL
static SDL_Window *sdl_window;
static SDL_Renderer *sdl_renderer;
static SDL_Texture *sdl_texture;
static int sdl_video_ok;
#endif

static int window_wanted;

/* ------------------------------------------------------------------ */
/* Interactive bot harness (env HOCUS_BOT=1)                           */
/*                                                                     */
/* Reads key commands from stdin as they arrive so an external driver  */
/* can play the game in a closed loop:                                 */
/*     keydown <name> | keyup <name> | key <name> | shot <path> | quit */
/*                                                                     */
/* With HOCUS_STEP=1 the game runs in lock-step instead: before every  */
/* tick it waits for one line holding a button mask                         */
/*     0xNN <mask bits: 1 left, 2 right, 4 jump, 8 fire, 16 up, 32 down> */
/* and pushes the matching keyboard scancodes (the same input path as  */
/* a real keyboard).  "shot <path>" and "quit" are accepted too.       */
/* ------------------------------------------------------------------ */
static int bot_enabled;
static int bot_step;
static unsigned bot_mask;
static int bot_fd = -1;
static char bot_buf[8192];
static int bot_len;

static const struct { unsigned bit; int code; } bot_buttons[] = {
	{1, 0x4B}, {2, 0x4D}, {4, 0x1D}, {8, 0x38}, {16, 0x48}, {32, 0x50},
};

static void bot_deliver_scancodes(void)
{
	int sc;
	while ((sc = plat_kbd_pop_hw()) >= 0) {
		if (plat_kbd_isr_installed()) {
			plat_kbd_set_current(sc);
			plat_kbd_invoke_isr();
			if (getenv("HOCUS_DEBUG"))
				fprintf(stderr, "isr key %02x t=%.0f\n", sc, plat_now_ms());
		}
	}
}

int plat_bot_stepping(void)
{
	return bot_step;
}

void plat_bot_step(void)
{
	char line[256];
	unsigned new_mask, change;
	unsigned i;

	if (!bot_step)
		return;
	for (;;) {
		if (!fgets(line, sizeof(line), stdin)) {
			plat_shutdown();
			exit(0);
		}
		if (line[0] == '\n' || line[0] == '\r' || line[0] == '#')
			continue;
		if (!strncmp(line, "quit", 4)) {
			plat_shutdown();
			exit(0);
		}
		if (!strncmp(line, "shot ", 5)) {
			char *p = line + 5;
			char *e = p + strlen(p);
			while (e > p && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '))
				*--e = 0;
			vg_save_ppm(p);
			continue;
		}
		break;
	}
	new_mask = (unsigned)strtoul(line, NULL, 0);
	change = new_mask ^ bot_mask;
	for (i = 0; i < sizeof(bot_buttons) / sizeof(bot_buttons[0]); i++) {
		if (change & bot_buttons[i].bit)
			plat_kbd_push_scan((uint8_t)(bot_buttons[i].code |
				((new_mask & bot_buttons[i].bit) ? 0 : 0x80)));
	}
	bot_mask = new_mask;
	bot_deliver_scancodes();
}

static void bot_exec_line(char *line)
{
	char cmd[32], arg[512];
	int code;

	if (sscanf(line, "%31s %511s", cmd, arg) < 2)
		return;
	if (!strcmp(cmd, "keydown") || !strcmp(cmd, "keyup")) {
		code = lookup_key(arg);
		if (code >= 0)
			plat_kbd_push_scan((uint8_t)(code | (!strcmp(cmd, "keyup") ? 0x80 : 0)));
	} else if (!strcmp(cmd, "key")) {
		code = lookup_key(arg);
		if (code >= 0) {
			plat_kbd_push_scan((uint8_t)code);
			if (num_pending_up < (int)(sizeof(pending_up) / sizeof(pending_up[0]))) {
				pending_up[num_pending_up].t = plat_now_ms() + 60.0;
				pending_up[num_pending_up].code = code;
				num_pending_up++;
			}
		}
	} else if (!strcmp(cmd, "shot")) {
		vg_save_ppm(arg);
	} else if (!strcmp(cmd, "quit")) {
		plat_shutdown();
		exit(0);
	}
}

static void bot_poll(void)
{
	char *nl;
	ssize_t n;

	if (bot_fd < 0)
		return;
	for (;;) {
		if (bot_len >= (int)sizeof(bot_buf) - 1)
			bot_len = 0;
		n = read(bot_fd, bot_buf + bot_len, sizeof(bot_buf) - 1 - bot_len);
		if (n <= 0)
			break;
		bot_len += (int)n;
		bot_buf[bot_len] = 0;
		while ((nl = strchr(bot_buf, '\n')) != NULL) {
			*nl = 0;
			if (bot_buf[0] && bot_buf[0] != '#')
				bot_exec_line(bot_buf);
			memmove(bot_buf, nl + 1, strlen(nl + 1) + 1);
			bot_len -= (int)(nl + 1 - bot_buf);
		}
	}
}

static int map_sdl_scancode(int sc)
{
#ifdef HOCUS_HAVE_SDL
	switch (sc) {
	case SDL_SCANCODE_ESCAPE: return 0x01;
	case SDL_SCANCODE_1: return 0x02; case SDL_SCANCODE_2: return 0x03;
	case SDL_SCANCODE_3: return 0x04; case SDL_SCANCODE_4: return 0x05;
	case SDL_SCANCODE_5: return 0x06; case SDL_SCANCODE_6: return 0x07;
	case SDL_SCANCODE_7: return 0x08; case SDL_SCANCODE_8: return 0x09;
	case SDL_SCANCODE_9: return 0x0A; case SDL_SCANCODE_0: return 0x0B;
	case SDL_SCANCODE_MINUS: return 0x0C; case SDL_SCANCODE_EQUALS: return 0x0D;
	case SDL_SCANCODE_BACKSPACE: return 0x0E; case SDL_SCANCODE_TAB: return 0x0F;
	case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11;
	case SDL_SCANCODE_E: return 0x12; case SDL_SCANCODE_R: return 0x13;
	case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
	case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17;
	case SDL_SCANCODE_O: return 0x18; case SDL_SCANCODE_P: return 0x19;
	case SDL_SCANCODE_LEFTBRACKET: return 0x1A; case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
	case SDL_SCANCODE_RETURN: return 0x1C; case SDL_SCANCODE_LCTRL: return 0x1D;
	case SDL_SCANCODE_A: return 0x1E; case SDL_SCANCODE_S: return 0x1F;
	case SDL_SCANCODE_D: return 0x20; case SDL_SCANCODE_F: return 0x21;
	case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23;
	case SDL_SCANCODE_J: return 0x24; case SDL_SCANCODE_K: return 0x25;
	case SDL_SCANCODE_L: return 0x26; case SDL_SCANCODE_SEMICOLON: return 0x27;
	case SDL_SCANCODE_APOSTROPHE: return 0x28; case SDL_SCANCODE_GRAVE: return 0x29;
	case SDL_SCANCODE_LSHIFT: return 0x2A; case SDL_SCANCODE_BACKSLASH: return 0x2B;
	case SDL_SCANCODE_Z: return 0x2C; case SDL_SCANCODE_X: return 0x2D;
	case SDL_SCANCODE_C: return 0x2E; case SDL_SCANCODE_V: return 0x2F;
	case SDL_SCANCODE_B: return 0x30; case SDL_SCANCODE_N: return 0x31;
	case SDL_SCANCODE_M: return 0x32; case SDL_SCANCODE_COMMA: return 0x33;
	case SDL_SCANCODE_PERIOD: return 0x34; case SDL_SCANCODE_SLASH: return 0x35;
	case SDL_SCANCODE_RSHIFT: return 0x36; case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
	case SDL_SCANCODE_LALT: return 0x38; case SDL_SCANCODE_SPACE: return 0x39;
	case SDL_SCANCODE_CAPSLOCK: return 0x3A;
	case SDL_SCANCODE_F1: return 0x3B; case SDL_SCANCODE_F2: return 0x3C;
	case SDL_SCANCODE_F3: return 0x3D; case SDL_SCANCODE_F4: return 0x3E;
	case SDL_SCANCODE_F5: return 0x3F; case SDL_SCANCODE_F6: return 0x40;
	case SDL_SCANCODE_F7: return 0x41; case SDL_SCANCODE_F8: return 0x42;
	case SDL_SCANCODE_F9: return 0x43; case SDL_SCANCODE_F10: return 0x44;
	case SDL_SCANCODE_NUMLOCKCLEAR: return 0x45; case SDL_SCANCODE_SCROLLLOCK: return 0x46;
	case SDL_SCANCODE_HOME: return 0x47; case SDL_SCANCODE_UP: return 0x48;
	case SDL_SCANCODE_PAGEUP: return 0x49; case SDL_SCANCODE_KP_MINUS: return 0x4A;
	case SDL_SCANCODE_LEFT: return 0x4B; case SDL_SCANCODE_KP_5: return 0x4C;
	case SDL_SCANCODE_RIGHT: return 0x4D; case SDL_SCANCODE_KP_PLUS: return 0x4E;
	case SDL_SCANCODE_END: return 0x4F; case SDL_SCANCODE_DOWN: return 0x50;
	case SDL_SCANCODE_PAGEDOWN: return 0x51; case SDL_SCANCODE_INSERT: return 0x52;
	case SDL_SCANCODE_DELETE: return 0x53;
	case SDL_SCANCODE_KP_7: return 0x47; case SDL_SCANCODE_KP_8: return 0x48;
	case SDL_SCANCODE_KP_9: return 0x49; case SDL_SCANCODE_KP_4: return 0x4B;
	case SDL_SCANCODE_KP_6: return 0x4D; case SDL_SCANCODE_KP_1: return 0x4F;
	case SDL_SCANCODE_KP_2: return 0x50; case SDL_SCANCODE_KP_3: return 0x51;
	case SDL_SCANCODE_KP_0: return 0x52; case SDL_SCANCODE_KP_PERIOD: return 0x53;
	case SDL_SCANCODE_KP_ENTER: return 0x1C;
	case SDL_SCANCODE_F11: return 0x57; case SDL_SCANCODE_F12: return 0x58;
	case SDL_SCANCODE_RCTRL: return 0x1D; case SDL_SCANCODE_RALT: return 0x38;
	default: return -1;
	}
#else
	(void)sc;
	return -1;
#endif
}

/* ------------------------------------------------------------------ */
/* Text mode renderer (80x25, 8x16 font downscaled 2:1)                */
/* ------------------------------------------------------------------ */

static const uint8_t ega_palette[16][3] = {
	{0, 0, 0}, {0, 0, 170}, {0, 170, 0}, {0, 170, 170},
	{170, 0, 0}, {170, 0, 170}, {170, 85, 0}, {170, 170, 170},
	{85, 85, 85}, {85, 85, 255}, {85, 255, 85}, {85, 255, 255},
	{255, 85, 85}, {255, 85, 255}, {255, 255, 85}, {255, 255, 255},
};

void plat_text_render(uint8_t *rgb)
{
	int y, x;
	for (y = 0; y < 200; y++) {
		int row = y / 8;
		int gy = (y % 8) * 2;
		uint8_t *line = rgb + (size_t)y * 320 * 3;
		for (x = 0; x < 320; x++) {
			int col = x / 4;
			int gx = (x % 4) * 2;
			int off = (row * 80 + col) * 2;
			unsigned ch = vg_text[off];
			unsigned attr = vg_text[off + 1];
			unsigned fg = attr & 0x0F, bg = (attr >> 4) & 0x0F;
			/* 16-row font squeezed into 8 scanlines: OR each row pair so
			 * thin strokes and box-drawing seams on odd rows survive. */
			unsigned bits = vga_font8x16[ch][gy] | vga_font8x16[ch][gy + 1];
			int on = (bits >> (7 - gx)) & 1;
			const uint8_t *c = ega_palette[on ? fg : bg];
			line[x * 3 + 0] = c[0];
			line[x * 3 + 1] = c[1];
			line[x * 3 + 2] = c[2];
		}
	}
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void sdl_present(const uint8_t *rgb)
{
#ifdef HOCUS_HAVE_SDL
	if (!sdl_video_ok || !sdl_texture)
		return;
	SDL_UpdateTexture(sdl_texture, NULL, rgb, 320 * 3);
	SDL_RenderClear(sdl_renderer);
	SDL_RenderCopy(sdl_renderer, sdl_texture, NULL, NULL);
	SDL_RenderPresent(sdl_renderer);
#else
	(void)rgb;
#endif
}

void plat_shutdown(void)
{
	plat_joy_shutdown();
#ifdef HOCUS_HAVE_SDL
	if (sdl_video_ok) {
		if (sdl_texture) SDL_DestroyTexture(sdl_texture);
		if (sdl_renderer) SDL_DestroyRenderer(sdl_renderer);
		if (sdl_window) SDL_DestroyWindow(sdl_window);
		SDL_Quit();
		sdl_video_ok = 0;
		sdl_texture = NULL;
		sdl_renderer = NULL;
		sdl_window = NULL;
	}
#endif
}

void plat_init(void)
{
	const char *script;

	if (started)
		return;
	started = 1;
	start_ns = plat_now_ns();
	fast_mode = getenv("HOCUS_FAST") != NULL;
	script = getenv("HOCUS_SCRIPT");
	if (script && *script)
		load_script(script);
	load_boot_keys(getenv("HOCUS_BOOT_KEYS"));

	window_wanted = getenv("HOCUS_WINDOW") != NULL && !strcmp(getenv("HOCUS_WINDOW"), "1");
	if (getenv("HOCUS_BOT") != NULL && !strcmp(getenv("HOCUS_BOT"), "1")) {
		if (getenv("HOCUS_STEP") != NULL && !strcmp(getenv("HOCUS_STEP"), "1")) {
			bot_step = 1;	/* blocking, one input line per game tick */
		} else {
			int flags = fcntl(0, F_GETFL, 0);
			if (flags >= 0)
				fcntl(0, F_SETFL, flags | O_NONBLOCK);
		}
		bot_fd = 0;
		bot_enabled = 1;
	}
	plat_joy_init();
#ifdef HOCUS_HAVE_SDL
	if (window_wanted) {
		if (SDL_Init(SDL_INIT_VIDEO) == 0) {
			sdl_window = SDL_CreateWindow("Hocus Pocus", SDL_WINDOWPOS_CENTERED,
				SDL_WINDOWPOS_CENTERED, 960, 600, 0);
			if (sdl_window) {
				sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_SOFTWARE);
				if (sdl_renderer) {
					sdl_texture = SDL_CreateTexture(sdl_renderer,
						SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, 320, 200);
					if (sdl_texture) {
						sdl_video_ok = 1;
						atexit(plat_shutdown);
					}
				}
			}
		}
	}
#endif
}

#ifdef HOCUS_HAVE_SDL
static void sdl_poll(void)
{
	SDL_Event ev;
	while (SDL_PollEvent(&ev)) {
		if (ev.type == SDL_QUIT) {
			plat_shutdown();
			exit(0);
		} else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
			int code;
			if (ev.type == SDL_KEYDOWN && ev.key.repeat)
				continue;
			code = map_sdl_scancode(ev.key.keysym.scancode);
			if (code >= 0)
				plat_kbd_push_scan((uint8_t)(code | (ev.type == SDL_KEYUP ? 0x80 : 0)));
		}
	}
}
#endif

static void run_due_events(double now)
{
	while (next_event < num_events && events[next_event].t <= now) {
		ScriptEvent *e = &events[next_event++];
		if (getenv("HOCUS_DEBUG"))
			fprintf(stderr, "event t=%.0f type=%d code=0x%02x dur=%.0f now=%.0f\n", e->t, e->type, e->code, e->dur, now);
		if (e->type == EV_KEY) {
			if (e->dur < 0) {
				plat_kbd_push_scan((uint8_t)e->code);
			} else if (e->dur == 0) {
				plat_kbd_push_scan((uint8_t)(e->code | 0x80));
			} else {
				plat_kbd_push_scan((uint8_t)e->code);
				if (num_pending_up < (int)(sizeof(pending_up) / sizeof(pending_up[0]))) {
					pending_up[num_pending_up].t = e->t + e->dur;
					pending_up[num_pending_up].code = e->code;
					num_pending_up++;
				}
			}
		} else if (e->type == EV_JOY) {
			if (plat_joy_script_attach() == 0) {
				if (e->code <= 1) {
					double v = e->dur;
					if (v < -1.0) v = -1.0;
					if (v > 1.0) v = 1.0;
					plat_joy_script_axis(e->code, (int)(v * 32767.0));
				} else {
					plat_joy_script_button(e->code - 2, e->dur != 0.0);
				}
			}
		} else if (e->type == EV_SHOT) {
			if (!vg_save_ppm(e->path))
				fprintf(stderr, "script: cannot write %s\n", e->path);
			if (getenv("HOCUS_DEBUG")) {
				int p, nz = 0;
				for (p = 0; p < 4; p++) {
					int i;
					for (i = 0; i < 65536; i++) if (vg_vram[p][i]) { nz = 1; break; }
				}
				fprintf(stderr, "shot t=%.0f start=0x%04x dac1=%d,%d,%d dac255=%d,%d,%d vram_nz=%d text=%d gc8=0x%02x seq2=0x%02x\n",
					now, vg_display_start(), vg_dac[1][0], vg_dac[1][1], vg_dac[1][2],
					vg_dac[255][0], vg_dac[255][1], vg_dac[255][2], nz, vg_text_mode, vg_gc[8], vg_seq[2]);
			}
		} else if (e->type == EV_QUIT) {
			plat_shutdown();
			exit(0);
		}
	}
	/* release keys whose hold time expired */
	{
		int i, j = 0;
		for (i = 0; i < num_pending_up; i++) {
			if (pending_up[i].t <= now)
				plat_kbd_push_scan((uint8_t)(pending_up[i].code | 0x80));
			else
				pending_up[j++] = pending_up[i];
		}
		num_pending_up = j;
	}
}

void plat_pump(void)
{
	static uint64_t next_frame_ns;
	static uint8_t rgb[320 * 200 * 3];
	double now;
	uint64_t ns;

	if (!started)
		plat_init();

#ifdef HOCUS_HAVE_SDL
	if (sdl_video_ok)
		sdl_poll();
#endif

	ns = plat_now_ns();
	now = (double)(ns - start_ns) / 1e6;
	if (bot_enabled && !bot_step)
		bot_poll();
	run_due_events(now);
	plat_joy_poll();

	/* Deliver queued hardware scancodes to the installed int 9 handler.
	 * When no handler is installed (menus/intro), drop them so they do not
	 * replay later; the ASCII queue still serves kbhit()/getch(). */
	bot_deliver_scancodes();

#ifdef HOCUS_HAVE_SDL
	if (sdl_video_ok && ns >= next_frame_ns) {
		vg_render_rgb(rgb);
		sdl_present(rgb);
		next_frame_ns = ns + 14285714ull;
		if (next_frame_ns < ns)
			next_frame_ns = ns + 14285714ull;
	}
#endif

	/* Yield while a busy-wait polls the retrace bit so we do not burn a core. */
	if (!window_wanted) {
		static uint64_t last_sleep_ns;
		if (ns - last_sleep_ns > 200000ull) {
			struct timespec ts = {0, 100000};
			nanosleep(&ts, NULL);
			last_sleep_ns = plat_now_ns();
		}
	}
}
