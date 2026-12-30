/*
 * Entry point for the standalone hocus-setup configuration tool.
 *
 * SETUP.C is the original DOS text-mode setup program, compiled with
 * -Dmain=setup_main so this wrapper can initialise the SDL2/C11 platform
 * layer (text-mode VGA buffer, keyboard queue, script harness) first.
 */
#include "plat_internal.h"

int setup_main(void);

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	plat_init();
	setup_main();
	plat_shutdown();
	return 0;
}
