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

// GeneralsX: PRO RULES on a game-setup screen (LAN / online and skirmish), Common/GXProRules.h. One "Pro Rules" box in the
// Starting Cash row - ticked when any rule is on - opens a panel of the 15 rules for everyone: the host switches each one there,
// every other player and observer reads them at full contrast and cannot touch them. Built from the screen's own retail
// gadgets (no CodeGui look). The box is a child of the screen's gadget parent and dies with it; the open panel is a modal root
// window, as the game's own popups are, so nothing behind it takes a wheel, click, hover or key while it is open (Esc or its X
// close it and hand the keyboard back). destroy() closes it.

#pragma once

#include "Lib/BaseType.h"
#include "Common/UnicodeString.h"

class GameWindow;

namespace GXProRulesPanel
{
	/// The screen's own gadgets the box and the panel copy their art from. `checkbox` is required; the rest fall back to it.
	struct Looks
	{
		GameWindow *checkbox;	///< a retail check box (Limit Superweapons)
		GameWindow *frame;		///< the screen's framed panel (the gadget parent)
		GameWindow *title;		///< a header label (Map Preview)
		GameWindow *caption;	///< a small static text (the map name under the preview)
		GameWindow *floor;		///< the screen's action row (its Start / Accept button): the panel stays above it, so it is in sight; may be null
	};

	/// The host switched rules: the screen sends the new mask round exactly as for Limit Superweapons.
	typedef void (*ChangedFunc)( UnsignedInt newMask );

	/// Build the "Pro Rules" box at (x, y) in the check box's own parent, `width` wide. `idPrefix` is the screen's .wnd name.
	void create( const Looks &looks, Int x, Int y, Int width, const char *idPrefix, ChangedFunc changed );
	/// Screen shutdown: close the panel (a root window, it does not go with the screen) and forget the box.
	void destroy( void );
	/// A GBM_SELECTED on the screen: TRUE when it was the box (the panel opens or closes; the box keeps the game's state).
	/// `mayOpen` FALSE: a closed panel stays closed (a start is under way); `*refused` is set for that click only, never for the
	/// GBM_SELECTED the box's own re-sync sends back.
	Bool handleSelected( GameWindow *control, Bool mayOpen = TRUE, Bool *refused = nullptr );
	/// Bring the box and an open panel up to `mask`; `editable` = this player is the host and no start is under way.
	void sync( UnsignedInt mask, Bool editable );
	Bool isOpen( void );
	void open( void );
	void close( void );

	/// "Pro Rules off." / "Pro Rules: all 15 on." / "Pro Rules: 5 of 15 on."
	UnicodeString summary( UnsignedInt mask );
	/// The line every player's chat shows when the host changed the rules, naming a single switched rule.
	UnicodeString describeChange( UnsignedInt before, UnsignedInt after );
}
