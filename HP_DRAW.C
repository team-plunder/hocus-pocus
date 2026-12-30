/* Reconstructed Hocus Pocus Source Code
 * Copyright (C) 2026 K1n9_Duk3
 *
 * Original Code by Mike Voss, Copyright (c) 1994 Moonlite Software
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * SDL/C11 port note: the original backdrop and level blitters were inline
 * x86 assembly using rep-style movsb copies through the VGA latches.  They
 * are reimplemented here in portable C.  All pixel traffic goes through
 * VG_PEEK()/VG_POKE() with the same write mode 1 / plane mask 0xF state the
 * callers established, so the four-plane latch behaviour is preserved.
 */

#include "HP_DEFS.H"
#include "HP_MAIN.H"
#include "HP_GRAPH.H"
#include "HP_GAME.H"

extern Sint16 camX;
extern Sint16 camY;
extern Sint16 oddCamX;
extern Sint16 camX_t8;

/* Copy nbytes (2 or 4) across all four planes for 16 rows, stride 80. */
static void copy_tile_bytes(Uint8 *drawdest, Sint16 destoff,
                            Uint8 *drawsrc, Sint16 srcoff, int nbytes)
{
	int x, y;
	for (y = 0; y < 16; y++) {
		for (x = 0; x < nbytes; x++) {
			VG_POKE(drawdest + destoff + y * 80 + x,
			        VG_PEEK(drawsrc + srcoff + y * 80 + x));
		}
	}
}

/* Copy a wrapped backdrop column: one byte per row, 16 rows, stride 80. */
static void copy_wrap_column(Uint8 *drawdest, Sint16 *destoff,
                             Uint8 *drawsrc, Sint16 *srcoff, Sint16 *x1)
{
	int y1;
	for (y1 = 0; y1 < 16; y1++) {
		VG_POKE(drawdest + *destoff, VG_PEEK(drawsrc + *srcoff));
		*destoff += 80;
		*srcoff += 80;
	}
	*destoff -= 1279;
	*srcoff -= 1279;
	(*x1)++;
	if (*x1 == 80) {
		*x1 = 0;
		*srcoff -= 80;
	}
}

void DrawBackdrop_Even(Uint8 *drawsrc, Uint8 *drawdest)
{
	Sint16 tx, ty, tileindex, destoff, srcoff, x1;

	SetWriteMode(1);
	SetPlaneMask(0xF);
	tileindex = camY*240 + camX;
	x1 = camX_t8 % 80;
	destoff = 0;
	srcoff = x1;
	for (ty = 0; ty < 10; ty++) {
		for (tx = 0; tx < 20; tx++) {
			if (mapBackLayer[tileindex] == 255 && mapMainLayer[tileindex] == 255) {
				if (x1 <= 76) {
					copy_tile_bytes(drawdest, destoff, drawsrc, srcoff, 4);
					destoff += 4;
					srcoff += 4;
					x1 += 4;
					if (x1 >= 80) {
						x1 = 0;
						srcoff -= 80;
					}
				} else {
					int col;
					for (col = 0; col < 4; col++)
						copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
				}
			} else {
				destoff += 4;
				srcoff += 4;
				x1 += 4;
				if (x1 >= 80) {
					x1 -= 80;
					srcoff -= 80;
				}
			}
			tileindex++;
		}
		destoff += 1200;
		srcoff += 1280;
		tileindex += 220;
	}
}

void DrawBackdrop_Odd(Uint8 *drawsrc, Uint8 *drawdest)
{
	Sint16 tx, ty, tileindex, destoff, srcoff, x1;

	SetWriteMode(1);
	SetPlaneMask(0xF);
	tileindex = camY*240 + camX;
	x1 = camX_t8 % 80;
	destoff = 0;
	srcoff = x1;

	for (ty = 0; ty < 10; ty++) {
		/* leftmost half-tile (2 bytes) */
		if (mapBackLayer[tileindex] == 255 && mapMainLayer[tileindex] == 255) {
			if (x1 <= 78) {
				copy_tile_bytes(drawdest, destoff, drawsrc, srcoff, 2);
				destoff += 2;
				srcoff += 2;
				x1 += 2;
				if (x1 >= 80) {
					x1 = 0;
					srcoff -= 80;
				}
			} else {
				copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
				copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
			}
		} else {
			destoff += 2;
			srcoff += 2;
			x1++;
			if (x1 == 80) {
				x1 = 0;
				srcoff -= 80;
			}
			x1++;
			if (x1 == 80) {
				x1 = 0;
				srcoff -= 80;
			}
		}
		tileindex++;

		/* center area: 19 full tiles */
		for (tx = 0; tx < 19; tx++) {
			if (mapBackLayer[tileindex] == 255 && mapMainLayer[tileindex] == 255) {
				if (x1 <= 76) {
					copy_tile_bytes(drawdest, destoff, drawsrc, srcoff, 4);
					destoff += 4;
					srcoff += 4;
					x1 += 4;
					if (x1 >= 80) {
						x1 = 0;
						srcoff -= 80;
					}
				} else {
					int col;
					for (col = 0; col < 4; col++)
						copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
				}
			} else {
				destoff += 4;
				srcoff += 4;
				x1 += 4;
				if (x1 >= 80) {
					x1 -= 80;
					srcoff -= 80;
				}
			}
			tileindex++;
		}

		/* rightmost half-tile (2 bytes) */
		if (mapBackLayer[tileindex] == 255 && mapMainLayer[tileindex] == 255) {
			if (x1 <= 78) {
				copy_tile_bytes(drawdest, destoff, drawsrc, srcoff, 2);
				destoff += 2;
				srcoff += 2;
				x1 += 2;
				if (x1 >= 80) {
					x1 = 0;
					srcoff -= 80;
				}
			} else {
				copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
				copy_wrap_column(drawdest, &destoff, drawsrc, &srcoff, &x1);
			}
		} else {
			destoff += 2;
			srcoff += 2;
			x1 += 2;
			/* odd camera position: x1 is always odd here, so > 80 test matches original */
			if (x1 > 80) {
				x1 -= 80;
				srcoff -= 80;
			}
		}
		destoff += 1200;
		srcoff += 1280;
		tileindex += 220;
	}
}

void DrawLevel_Even(Uint8 *drawdest, Uint8 *drawsrc, Uint8 *mainlayer, Uint8 *backlayer, Uint16 tileindex)
{
	Sint16 ty, tx, destoff = 0;

	for (ty = 0; ty < 10; ty++) {
		for (tx = 0; tx < 20; tx++) {
			Uint8 tile = mainlayer[tileindex];
			if (tile == 255)
				tile = backlayer[tileindex];
			if (tile != 255)
				copy_tile_bytes(drawdest, destoff, drawsrc, tile * 64, 4);
			destoff += 4;
			tileindex++;
		}
		destoff += 1200;
		tileindex += 220;
	}
}

void DrawLevel_Odd(Uint8 *drawdest, Uint8 *drawsrc, Uint8 *mainlayer, Uint8 *backlayer, Uint16 tileindex)
{
	Sint16 ty, tx, destoff = 0;

	for (ty = 0; ty < 10; ty++) {
		Uint8 tile;

		/* left partial tile: source bytes 2..3 */
		tile = mainlayer[tileindex];
		if (tile == 255)
			tile = backlayer[tileindex];
		if (tile != 255)
			copy_tile_bytes(drawdest, destoff, drawsrc, tile * 64 + 2, 2);
		destoff += 2;
		tileindex++;

		/* 19 full tiles */
		for (tx = 0; tx < 19; tx++) {
			tile = mainlayer[tileindex];
			if (tile == 255)
				tile = backlayer[tileindex];
			if (tile != 255)
				copy_tile_bytes(drawdest, destoff, drawsrc, tile * 64, 4);
			destoff += 4;
			tileindex++;
		}

		/* right partial tile: source bytes 0..1 */
		tile = mainlayer[tileindex];
		if (tile == 255)
			tile = backlayer[tileindex];
		if (tile != 255)
			copy_tile_bytes(drawdest, destoff, drawsrc, tile * 64, 2);
		destoff += 2;
		tileindex++;

		destoff += 1200;
		tileindex += 220;
	}
}
