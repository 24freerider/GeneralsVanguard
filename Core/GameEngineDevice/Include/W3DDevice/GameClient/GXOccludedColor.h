/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// The colour slot of a player whose units are drawn behind buildings (RTS3DScene::flushOccludedObjectsIntoStencil).
// The stencil holds a colour index in bits 3-6 and "occluded" in bit 7, so there are 15 slots (1..15; 0 = no colour).
// Retail gave every visible player its own slot, which fits 8 players. With up to 32, the 16th player's slot wrapped to
// 0, whose colour pass (stencil 0x80) matches every building pixel with nothing behind it, and the 17th and later shared
// slots 1+: zoomed out over 16 or more players, every building turned one player's colour. Players with the same colour
// now share a slot (their colour pass is the same), and past 15 colours a player gets 0: drawn normally, no silhouette.
// Render-only: nothing here is read by the simulation.

#pragma once

enum { GX_OCCLUDED_COLOR_SLOTS = 15 };	// (1 << 4) - 1: four stencil bits, 0 reserved for "no colour"

// colors[0..count) are this flush's slot colours, slot n = colors[n - 1]. Returns the slot for color (appending it while
// there is room), or 0 when all 15 are taken by other colours.
inline int gxOccludedColorSlot( int color, int *colors, int &count )
{
	for( int i = 0; i < count; ++i )
		if( colors[ i ] == color )
			return i + 1;
	if( count >= GX_OCCLUDED_COLOR_SLOTS )
		return 0;
	colors[ count++ ] = color;
	return count;
}
