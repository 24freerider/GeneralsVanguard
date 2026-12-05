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

// FILE: GXUnitLevels.cpp /////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 4/12/2026 World Exploration: the levels (GXUnitLevels.h says what). The engine's hooks:
// ExperienceTracker.h g_gxExperienceChanged, Weapon.h g_gxWeaponLevelBonus and Weapon::gxSetClipExtra, Drawable.h
// g_gxLevelBadge. Every platform alike (the engine's own text, no system call); the logic thread only.
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXUnitLevels.h"

#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Drawable.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/GameFont.h"
#include "GameClient/InGameUI.h"
#include "GameLogic/ExperienceTracker.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/Weapon.h"

#include <cstdio>
#include <unordered_map>

namespace
{
const Int kMaxLevel = 10;
const Int kEnemyMaxLevel = 5;				// (the owner, 4/12/2026: "all of them, the enemy to 5")

Bool s_on = FALSE;
std::unordered_map<ObjectID, Int> s_applied;		///< the level whose health and clips an object has now
DisplayString *s_badge[kMaxLevel + 1] = {};

Bool mine(const Object *o)
{
	const Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	return me != nullptr && o->getControllingPlayer() == me;
}

/** The experience each level asks (need[0]: level 1): 2, 4, 6 at the game's Veteran, Elite, Heroic; 3 and 5 halfway
between; past Heroic at 1.5, 2.1, 2.8 and 3.6 times its experience. FALSE for a unit that gains none (its template asks none). */
Bool thresholds(const Object *o, Real need[kMaxLevel])
{
	const ThingTemplate *t = o->getTemplate();
	if (o->getExperienceTracker() == nullptr || t == nullptr) return FALSE;
	const Real v = (Real)t->getExperienceRequired(LEVEL_VETERAN);
	const Real e = (Real)t->getExperienceRequired(LEVEL_ELITE);
	const Real h = (Real)t->getExperienceRequired(LEVEL_HEROIC);
	if (v <= 0.0f || e <= v || h <= e) return FALSE;
	const Real n[kMaxLevel] = { 0.0f, v, (v + e) * 0.5f, e, (e + h) * 0.5f, h, h * 1.5f, h * 2.1f, h * 2.8f, h * 3.6f };
	for (Int i = 0; i < kMaxLevel; ++i) need[i] = n[i];
	return TRUE;
}

Int rawLevel(const Object *o)
{
	Real need[kMaxLevel];
	if (!thresholds(o, need)) return 1;
	const Real have = (Real)o->getExperienceTracker()->getCurrentExperience();
	Int level = 1;
	while (level < kMaxLevel && have >= need[level]) ++level;
	return level;
}

Int levelOf(const Object *o)
{
	const Int level = rawLevel(o);
	return (level > kEnemyMaxLevel && !mine(o)) ? kEnemyMaxLevel : level;
}

/** A clip's extra rounds at n levels up: one every two levels, a quarter of the clip for a big one */
Int clipExtra(Int clip, Int n)
{
	if (clip <= 0 || n <= 0) return 0;
	const Int per = clip / 4 > 1 ? clip / 4 : 1;
	return (n / 2) * per;
}

Int weaponClipExtra(const Object *source, const WeaponTemplate *tmpl)
{
	if (!s_on || source == nullptr || tmpl == nullptr) return 0;
	return clipExtra(tmpl->getClipSize(), levelOf(source) - 1);
}

static Real s_rangeScale = 1.0f;		///< setRangeScale
static const Real kRangeScaleBelow = 600.0f;	///< weapons reaching this far or farther keep their reach

void weaponBonus(const Object *source, const WeaponTemplate *tmpl, WeaponBonus &bonus)
{
	if (!s_on || source == nullptr || tmpl == nullptr) return;
	if (s_rangeScale != 1.0f && tmpl->getUnmodifiedAttackRange() < kRangeScaleBelow)
		bonus.setField(WeaponBonus::RANGE, bonus.getField(WeaponBonus::RANGE) * s_rangeScale);
	const Int n = levelOf(source) - 1;
	if (n <= 0) return;
	bonus.setField(WeaponBonus::DAMAGE, bonus.getField(WeaponBonus::DAMAGE) * (1.0f + 0.02f * (Real)n));
	// the rate of fire divides the reload (WeaponTemplate::getClipReloadTime) and the wait between shots alike
	const Real rof = tmpl->getClipSize() > 0 ? 1.0f / (1.0f - 0.045f * (Real)n) : 1.0f + 0.03f * (Real)n;
	bonus.setField(WeaponBonus::RATE_OF_FIRE, bonus.getField(WeaponBonus::RATE_OF_FIRE) * rof);
}

void experienceChanged(Object *o)
{
	if (!s_on || o == nullptr || o->isEffectivelyDead()) return;
	const Int level = levelOf(o);
	std::unordered_map<ObjectID, Int>::iterator it = s_applied.find(o->getID());
	const Int was = it != s_applied.end() ? it->second : 1;
	if (level == was) return;
	s_applied[o->getID()] = level;
	// the health: +4 % a level, kept in proportion (a hurt unit stays as hurt)
	BodyModuleInterface *body = o->getBodyModule();
	if (body != nullptr && body->getMaxHealth() > 0.0f) {
		const Real scale = (1.0f + 0.04f * (Real)(level - 1)) / (1.0f + 0.04f * (Real)(was - 1));
		body->setMaxHealth(body->getMaxHealth() * scale, PRESERVE_RATIO);
	}
	// the clips - the rounds a level up adds go into the clip at once (the owner, 4/12/2026: not only at the next reload)
	Int firstClip = 0;
	for (Int slot = 0; slot < WEAPONSLOT_COUNT; ++slot) {
		Weapon *w = o->getWeaponInWeaponSlot((WeaponSlotType)slot);
		if (w == nullptr || w->getTemplate() == nullptr) continue;
		const Int base = w->getTemplate()->getClipSize();
		const Int before = w->getClipSize();
		w->gxSetClipExtra(clipExtra(base, level - 1));
		if (level > was) w->gxAddRounds(w->getClipSize() - before);
		if (firstClip == 0) firstClip = w->getClipSize();
	}
	fprintf(stderr, "[GXLEVEL] %s %u (%s): level %d -> %d, experience %d, health %.0f, first clip %d\n", o->getTemplate()->getName().str(),
		(UnsignedInt)o->getID(), mine(o) ? "the player's" : "another's", was, level, o->getExperienceTracker()->getCurrentExperience(),
		body != nullptr ? body->getMaxHealth() : 0.0f, firstClip);
	// the player's own going up: the game's promotion (its sound and badge) between its ranks, and the level's name
	if (level > was && mine(o) && TheInGameUI != nullptr) {
		if (level != 2 && level != 4 && level != 6) o->createVeterancyLevelFX(LEVEL_REGULAR, LEVEL_VETERAN);
		UnicodeString text;
		text.format(L"LEVEL %d", level);
		Coord3D at = *o->getPosition();
		at.z += 20.0f;
		TheInGameUI->addFloatingText(text, &at, GameMakeColor(255, 208, 64, 255));
	}
}

Bool drawBadge(const Object *obj, Int left, Int top, Int height)
{
	if (!s_on || obj == nullptr) return FALSE;
	const Int level = levelOf(obj);
	if (level < 2 || level > kMaxLevel) return FALSE;
	DisplayString *&s = s_badge[level];
	if (s == nullptr) {
		if (TheDisplayStringManager == nullptr || TheFontLibrary == nullptr) return FALSE;
		s = TheDisplayStringManager->newDisplayString();
		if (s == nullptr) return FALSE;
		// readable at 4K as at 1080p: 13 px there, 18 here
		const Int screenH = TheDisplay != nullptr ? (Int)TheDisplay->getHeight() : 1080;
		s->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 9 + screenH / 240, TRUE));
		UnicodeString text;
		text.format(L"Lv%d", level);
		s->setText(text);
	}
	const Int fontH = s->getFont() != nullptr ? s->getFont()->height : 10;
	const Int y = top + (height > fontH ? (height - fontH) / 2 : 0);
	// the player's gold, the others' red
	s->draw(left + 2, y, mine(obj) ? GameMakeColor(255, 208, 64, 255) : GameMakeColor(255, 96, 64, 255), GameMakeColor(0, 0, 0, 255));
	return TRUE;
}
}	// namespace

Bool GXUnitLevels::progress(const Object *obj, Progress &out)
{
	Real need[kMaxLevel];
	if (!s_on || obj == nullptr || !thresholds(obj, need)) return FALSE;
	out.level = levelOf(obj);
	out.top = mine(obj) ? kMaxLevel : kEnemyMaxLevel;
	out.xp = (Real)obj->getExperienceTracker()->getCurrentExperience();
	out.from = need[out.level - 1];
	out.to = out.level < out.top ? need[out.level] : out.from;
	out.nextRounds = 0;
	const Weapon *w = obj->getWeaponInWeaponSlot(PRIMARY_WEAPON);
	if (w != nullptr && w->getTemplate() != nullptr && out.level < out.top) {
		const Int base = w->getTemplate()->getClipSize();
		out.nextRounds = clipExtra(base, out.level) - clipExtra(base, out.level - 1);
	}
	return TRUE;
}

void GXUnitLevels::start()
{
	s_applied.clear();
	s_on = TRUE;
	g_gxExperienceChanged = &experienceChanged;
	g_gxWeaponLevelBonus = &weaponBonus;
	g_gxWeaponClipExtra = &weaponClipExtra;
	g_gxLevelBadge = &drawBadge;
}

void GXUnitLevels::setRangeScale(Real scale)
{
	s_rangeScale = scale > 0.0f ? scale : 1.0f;
}

void GXUnitLevels::end()
{
	s_on = FALSE;
	s_rangeScale = 1.0f;
	g_gxExperienceChanged = nullptr;
	g_gxWeaponLevelBonus = nullptr;
	g_gxWeaponClipExtra = nullptr;
	g_gxLevelBadge = nullptr;
	s_applied.clear();
	for (Int i = 0; i <= kMaxLevel; ++i) {
		if (s_badge[i] != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(s_badge[i]);
		s_badge[i] = nullptr;
	}
}

#endif
