/*
 * SDL2 joystick/gamepad backend for the Hocus Pocus port.
 *
 * Translates the original game's DOS joystick globals (read in HP_SYS.C
 * ReadJoy) into a small logical state.  SDL GameController devices use the
 * standard mapping (left stick / D-pad, A/B/X/Y, shoulders); raw joysticks
 * fall back to axes 0/1, buttons 0-3 and hat 0.
 *
 * Scripted tests can attach an SDL virtual game controller and feed it
 * axis/button values through plat_joy_script_*().
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "joystick.h"

#ifdef HOCUS_HAVE_SDL
#include <SDL.h>

#define DEADZONE 12000
#define MAX_DEV 4

typedef struct {
	int used;
	int virt;
	int gc_mode;
	SDL_GameController *gc;
	SDL_Joystick *joy;
	SDL_JoystickID id;
} JoyDev;

static JoyDev g_dev[MAX_DEV];
static int g_ready;
static int g_init_failed;
static int g_virt_attached;
static uint64_t g_last_scan_ns;

static uint64_t mono_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void close_dev(JoyDev *d)
{
	if (d->gc)
		SDL_GameControllerClose(d->gc);
	else if (d->joy)
		SDL_JoystickClose(d->joy);
	memset(d, 0, sizeof(*d));
}

static JoyDev *open_index(int device_index, int virt)
{
	JoyDev *slot = NULL;
	for (int i = 0; i < MAX_DEV; i++) {
		if (!g_dev[i].used) {
			slot = &g_dev[i];
			break;
		}
	}
	if (!slot)
		return NULL;

	SDL_GameController *gc = NULL;
	SDL_Joystick *joy = NULL;
	int gc_mode = 0;
	if (SDL_IsGameController(device_index)) {
		gc = SDL_GameControllerOpen(device_index);
		if (gc) {
			joy = SDL_GameControllerGetJoystick(gc);
			gc_mode = 1;
		}
	}
	if (!joy) {
		joy = SDL_JoystickOpen(device_index);
		gc = NULL;
		gc_mode = 0;
	}
	if (!joy)
		return NULL;

	slot->used = 1;
	slot->virt = virt;
	slot->gc_mode = gc_mode;
	slot->gc = gc;
	slot->joy = joy;
	slot->id = SDL_JoystickInstanceID(joy);
	return slot;
}

static void rescan(void)
{
	SDL_PumpEvents();
	SDL_JoystickUpdate();

	int n = SDL_NumJoysticks();
	/* Close handles whose device disappeared. */
	for (int i = 0; i < MAX_DEV; i++) {
		if (!g_dev[i].used)
			continue;
		int found = 0;
		for (int j = 0; j < n; j++) {
			SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(j);
			if (id == g_dev[i].id) {
				found = 1;
				break;
			}
		}
		if (!found)
			close_dev(&g_dev[i]);
	}
	/* Open newly connected devices (one virtual device is opened by the
	 * script API directly, so skip it here if already handled). */
	for (int j = 0; j < n; j++) {
		SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(j);
		int open = 0;
		for (int i = 0; i < MAX_DEV; i++) {
			if (g_dev[i].used && g_dev[i].id == id) {
				open = 1;
				break;
			}
		}
		if (!open)
			open_index(j, 0);
	}
}

static void dev_state(const JoyDev *d, PlatJoyState *st)
{
	if (d->gc_mode && d->gc) {
		int lx = SDL_GameControllerGetAxis(d->gc, SDL_CONTROLLER_AXIS_LEFTX);
		int ly = SDL_GameControllerGetAxis(d->gc, SDL_CONTROLLER_AXIS_LEFTY);
		if (lx < -DEADZONE) st->left = 1;
		if (lx > DEADZONE) st->right = 1;
		if (ly < -DEADZONE) st->up = 1;
		if (ly > DEADZONE) st->down = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) st->left = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) st->right = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_DPAD_UP)) st->up = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) st->down = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_A)) st->b1 = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_B)) st->b2 = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_X) ||
		    SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))
			st->b3 = 1;
		if (SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_Y) ||
		    SDL_GameControllerGetButton(d->gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER))
			st->b4 = 1;
	} else if (d->joy) {
		if (SDL_JoystickNumAxes(d->joy) >= 2) {
			int lx = SDL_JoystickGetAxis(d->joy, 0);
			int ly = SDL_JoystickGetAxis(d->joy, 1);
			if (lx < -DEADZONE) st->left = 1;
			if (lx > DEADZONE) st->right = 1;
			if (ly < -DEADZONE) st->up = 1;
			if (ly > DEADZONE) st->down = 1;
		}
		if (SDL_JoystickNumHats(d->joy) >= 1) {
			Uint8 hat = SDL_JoystickGetHat(d->joy, 0);
			if (hat & SDL_HAT_LEFT) st->left = 1;
			if (hat & SDL_HAT_RIGHT) st->right = 1;
			if (hat & SDL_HAT_UP) st->up = 1;
			if (hat & SDL_HAT_DOWN) st->down = 1;
		}
		if (SDL_JoystickNumButtons(d->joy) >= 4) {
			if (SDL_JoystickGetButton(d->joy, 0)) st->b1 = 1;
			if (SDL_JoystickGetButton(d->joy, 1)) st->b2 = 1;
			if (SDL_JoystickGetButton(d->joy, 2)) st->b3 = 1;
			if (SDL_JoystickGetButton(d->joy, 3)) st->b4 = 1;
		}
	}
}

void plat_joy_init(void)
{
	if (g_ready || g_init_failed)
		return;
	if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
		g_init_failed = 1;
		return;
	}
	g_ready = 1;
	g_last_scan_ns = 0;
	rescan();
}

void plat_joy_poll(void)
{
	if (!g_ready)
		return;
	uint64_t now = mono_ns();
	if (g_last_scan_ns && now - g_last_scan_ns < 250000000ull) {
		SDL_JoystickUpdate();
		return;
	}
	g_last_scan_ns = now;
	rescan();
}

void plat_joy_state(PlatJoyState *out)
{
	memset(out, 0, sizeof(*out));
	if (!g_ready)
		return;
	for (int i = 0; i < MAX_DEV; i++) {
		if (!g_dev[i].used)
			continue;
		out->connected = 1;
		dev_state(&g_dev[i], out);
	}
}

void plat_joy_shutdown(void)
{
	for (int i = 0; i < MAX_DEV; i++) {
		if (g_dev[i].used)
			close_dev(&g_dev[i]);
	}
	g_virt_attached = 0;
	if (g_ready) {
		SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
		g_ready = 0;
	}
	g_init_failed = 0;
}

int plat_joy_script_attach(void)
{
#if SDL_VERSION_ATLEAST(2, 0, 14)
	if (!g_ready)
		plat_joy_init();
	if (!g_ready)
		return -1;
	if (g_virt_attached) {
		for (int i = 0; i < MAX_DEV; i++)
			if (g_dev[i].used && g_dev[i].virt)
				return 0;
		g_virt_attached = 0;
	}
	int idx = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 1);
	if (idx < 0)
		return -1;
	SDL_PumpEvents();
	if (!open_index(idx, 1))
		return -1;
	g_virt_attached = 1;
	return 0;
#else
	return -1;
#endif
}

static SDL_Joystick *virt_joystick(void)
{
	for (int i = 0; i < MAX_DEV; i++) {
		if (g_dev[i].used && g_dev[i].virt && g_dev[i].joy)
			return g_dev[i].joy;
	}
	return NULL;
}

void plat_joy_script_axis(int axis, int value)
{
#if SDL_VERSION_ATLEAST(2, 0, 14)
	SDL_Joystick *j = virt_joystick();
	if (!j)
		return;
	if (value < -32768) value = -32768;
	if (value > 32767) value = 32767;
	SDL_JoystickSetVirtualAxis(j, axis, (Sint16)value);
	SDL_JoystickUpdate();
#else
	(void)axis; (void)value;
#endif
}

void plat_joy_script_button(int button, int down)
{
#if SDL_VERSION_ATLEAST(2, 0, 14)
	SDL_Joystick *j = virt_joystick();
	if (!j)
		return;
	SDL_JoystickSetVirtualButton(j, button, down ? 1 : 0);
	SDL_JoystickUpdate();
#else
	(void)button; (void)down;
#endif
}

#else /* !HOCUS_HAVE_SDL */

void plat_joy_init(void) {}
void plat_joy_poll(void) {}
void plat_joy_shutdown(void) {}
void plat_joy_state(PlatJoyState *out) { memset(out, 0, sizeof(*out)); }
int plat_joy_script_attach(void) { return -1; }
void plat_joy_script_axis(int axis, int value) { (void)axis; (void)value; }
void plat_joy_script_button(int button, int down) { (void)button; (void)down; }

#endif
