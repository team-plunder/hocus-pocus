# Hocus Pocus SDL2/C11 port - Team Plunder
#
# Builds the game binary.  The game loads HOCUS.DAT / HOCUS.SAV from the
# current working directory, so run it from a copy of the shareware data
# directory (see README.md).

CC ?= cc
VERSION := 0.7.0
DIST_NAME := hocus-pocus-$(VERSION)-linux-x86_64
DIST_DIR := dist/$(DIST_NAME)
DIST_TAR := dist/$(DIST_NAME).tar.gz

# Prefer the system SDL2 development package; fall back to the bundled
# SDL2 2.30.10 headers and the plain runtime library.
SDL2_CFLAGS ?= $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL2_LIBS ?= $(shell pkg-config --libs sdl2 2>/dev/null)
ifeq ($(strip $(SDL2_CFLAGS)),)
SDL2_CFLAGS := -Ivendor/SDL2/include
endif
ifeq ($(strip $(SDL2_LIBS)),)
SDL2_LIBS := $(shell if printf 'int main(void){return 0;}' | $(CC) -x c - -lSDL2 -o /dev/null 2>/dev/null; then echo -lSDL2; else echo '-L/usr/lib/x86_64-linux-gnu -l:libSDL2-2.0.so.0'; fi)
endif

CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wno-unused -Wno-unknown-pragmas -Wno-parentheses \
          -Wno-pointer-sign -Wno-stringop-truncation -Wno-format-overflow \
          -I. -Iplatform -Iplatform/include $(SDL2_CFLAGS) -DHOCUS_HAVE_SDL
LDLIBS += $(SDL2_LIBS) -lpthread -lm

CORE_SRC := HP_FILES.C HP_GRAPH.C HP_GAME.C HP_INTRO.C HP_LEVEL.C \
            HP_MAIN.C HP_MENU.C HP_SOUND.C HP_SYS.C HP_DRAW.C
PLAT_SRC := platform/vga.c platform/doscompat.c platform/sdldisp.c platform/ass.c platform/audio.c platform/joystick.c
OBJ := $(CORE_SRC:.C=.o) $(PLAT_SRC:.c=.o)

SETUP_PLAT := platform/setup_main.o platform/vga.o platform/doscompat.o \
              platform/sdldisp.o platform/joystick.o

all: hocus-pocus hocus-setup

hocus-pocus: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

hocus-setup: SETUP.o $(SETUP_PLAT)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ SETUP.o $(SETUP_PLAT) $(LDLIBS)

%.o: %.C
	$(CC) $(CFLAGS) -x c -c -o $@ $<

# The setup tool's original main() is renamed so setup_main.c owns the entry point.
SETUP.o: SETUP.C
	$(CC) $(CFLAGS) -Dmain=setup_main -x c -c -o $@ $<

platform/%.o: platform/%.c
	$(CC) $(CFLAGS) -x c -c -o $@ $<

clean:
	rm -f $(OBJ) SETUP.o $(SETUP_PLAT) hocus-pocus hocus-setup
	rm -rf dist

# Reproducible binary release: sorted members, epoch mtimes, numeric root
# ownership and gzip -n, so two runs on the same tree yield the same sha256.
dist: all
	rm -rf dist
	mkdir -p $(DIST_DIR)/shareware $(DIST_DIR)/tools
	install -m 0644 COPYING NOTICE README.md $(DIST_DIR)/
	install -m 0755 hocus-pocus hocus-setup $(DIST_DIR)/
	cp -R shareware/. $(DIST_DIR)/shareware/
	install -m 0755 tools/test_levels.py tools/test_setup.py tools/test_paths.py tools/test_finale.py tools/test_playthrough.py $(DIST_DIR)/tools/
	install -m 0644 tools/level1_input.txt $(DIST_DIR)/tools/
	chmod -R u=rwX,go=rX $(DIST_DIR)
	chmod 0755 $(DIST_DIR)/hocus-pocus $(DIST_DIR)/hocus-setup $(DIST_DIR)/tools/test_*.py
	LC_ALL=C tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --format=gnu -cf - -C dist $(DIST_NAME) | gzip -n -9 > $(DIST_TAR)
	cd dist && sha256sum $(DIST_NAME).tar.gz > SHA256SUMS

dist-check: all
	python3 tools/test_dist.py

print-version:
	@echo $(VERSION)

# Headless checks: all nine Episode 1 levels (~3 min), hocus-setup save
# round-trip, long-path regression, full Episode 1 progression through the
# finale (~2 min), an input-driven level 1 playthrough, and the release
# archive.
test: all
	python3 tools/test_levels.py
	python3 tools/test_setup.py
	python3 tools/test_paths.py
	python3 tools/test_finale.py
	python3 tools/test_playthrough.py
	python3 tools/test_dist.py

.PHONY: all clean test dist dist-check print-version
