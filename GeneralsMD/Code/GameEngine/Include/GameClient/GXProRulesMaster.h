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

// GeneralsX: what the Pro Rules panel's "All" box owns. Reforged's tournament set is every rule but NO_SUPERWEAPONS (PR15, ours,
// ): the box ticks and unticks those and leaves PR15 as the host set it. Engine-free so scripts/test/pro-rules-test.cpp
// can compile it. (GXProRules::ALL stays "every bit this build knows": parse, the wire and needsNewerSave read it.)

#pragma once

#include "Common/GXProRules.h"

namespace GXProRulesMaster
{
	enum { TOURNAMENT = GXProRules::ALL & ~GXProRules::NO_SUPERWEAPONS };

	/// The box shows ticked when every tournament rule is on, whatever PR15 is.
	inline bool checked( unsigned mask ) { return ( mask & TOURNAMENT ) == (unsigned)TOURNAMENT; }

	/// The mask after the host ticks (`on`) or unticks the box; PR15 is never touched.
	inline unsigned next( unsigned mask, bool on ) { return on ? ( mask | TOURNAMENT ) : ( mask & ~(unsigned)TOURNAMENT ); }
}
