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

// A label drawn in a player colour that stays readable. The lobby's team picker writes Team N in colour N-1
// (GUIUtil.cpp PopulateTeamComboBox), and ColorBlack (R:40 G:40 B:40, Multiplayer.ini) made Team 12 about 1.3:1 on the
// list's black: an empty row. Below the floor the colour is mixed toward white just far enough to reach it, so the hue
// stays and only the tint lightens. Text only: the player's own colour is never touched.
// The rule alone is checked by scripts/test/readable-label-test.cpp, which prints all seventeen team colours.
#pragma once

#include <cmath>

namespace GXReadableLabel
{

// WCAG 2 AA for body text. The picker's labels are about 20 px regular, under WCAG's "large text" size.
constexpr double FLOOR = 4.5;

inline double linear( int c )
{
	const double s = c / 255.0;
	return s <= 0.04045 ? s / 12.92 : std::pow( ( s + 0.055 ) / 1.055, 2.4 );
}

inline double luminance( int r, int g, int b )
{
	return 0.2126 * linear( r ) + 0.7152 * linear( g ) + 0.0722 * linear( b );
}

inline double contrast( int r, int g, int b, int br, int bg, int bb )
{
	const double a = luminance( r, g, b ) + 0.05, z = luminance( br, bg, bb ) + 0.05;
	return a > z ? a / z : z / a;
}

// Lift (r,g,b) toward white in 1/64 steps until it reaches `floor` against the background (br,bg,bb); unchanged when it
// already does. Meant for a dark background (the picker's list is black): against a light one nothing lighter helps,
// and the colour comes back as white.
inline void lift( int &r, int &g, int &b, int br, int bg, int bb, double floor = FLOOR )
{
	const int r0 = r, g0 = g, b0 = b;
	for (int k = 1; k <= 64 && contrast( r, g, b, br, bg, bb ) < floor; ++k)
	{
		r = r0 + ( ( 255 - r0 ) * k + 32 ) / 64;
		g = g0 + ( ( 255 - g0 ) * k + 32 ) / 64;
		b = b0 + ( ( 255 - b0 ) * k + 32 ) / 64;
	}
}

} // namespace GXReadableLabel
