/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

// FILE: GXUnitLevels.h ///////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 4/12/2026 World Exploration: THE LEVELS (the owner: "not only Veteran - levels as in
// BFME; the higher the level the bigger the rocket clip, the quicker the reload"). Every unit levels 1..10 by the game's
// own experience (its kills); the enemy's count to 5 at most. Levels 2 / 4 / 6 are the game's Veteran / Elite / Heroic at
// the game's own thresholds (their chevrons and bonuses unchanged); the levels between and past them are new. A level
// (n = level - 1): +2 % damage and +4 % health each; a weapon with a clip reloads 4.5 % quicker each (-40 % at 10) and
// holds more (+1 every two levels, more for a big clip); one without a clip fires 3 % quicker each. Shown as "Lv N" by the
// chevron under the health bar. Nothing runs per frame: a level is worked out when experience comes, the weapon's bonus
// when it fires or reloads. While a world streams only (GXWorldStream turns it on and off).
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

class Object;

namespace GXUnitLevels
{
	void start();
	/// (6/12/2026, the owner: the FrontLine's units shoot farther - 1.5x) every weapon's reach times this, but the long
	/// ones (artillery, superweapons: 600 units and more) as they are; 1 outside the FrontLine. end() puts it back.
	void setRangeScale(Real scale);		///< a world session began: the hooks on
	void end();			///< it ended: the hooks off, the badges freed

	/// an object's level and the way to the next (GXUnitView's HUD, 4/12/2026: the played unit's bar - and its badge - are hidden)
	struct Progress
	{
		Int level;				///< 1..10 (the enemy's to 5)
		Int top;					///< the highest it can reach (10, the enemy's 5)
		Real xp;					///< its experience now
		Real from, to;		///< the experience of this level and of the next (to == from at the top)
		Int nextRounds;		///< the rounds the next level adds to its first weapon's clip (0: none)
	};
	Bool progress( const Object *obj, Progress &out );	///< FALSE: no levels (off, or a unit that gains no experience)
}
