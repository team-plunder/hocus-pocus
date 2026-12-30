/* Logical joystick state shared by the SDL backend and the game shims. */
#ifndef HP_JOYSTICK_H
#define HP_JOYSTICK_H

typedef struct {
	int connected;
	int left, right, up, down;
	int b1, b2, b3, b4;
} PlatJoyState;

void plat_joy_init(void);
void plat_joy_poll(void);
void plat_joy_shutdown(void);
void plat_joy_state(PlatJoyState *out);

/* Scripted-test input: attaches an SDL virtual game controller. */
int plat_joy_script_attach(void);
void plat_joy_script_axis(int axis, int value);	/* 0 = LEFTX, 1 = LEFTY */
void plat_joy_script_button(int button, int down);	/* 0..3 = A/B/X/Y */

#endif
