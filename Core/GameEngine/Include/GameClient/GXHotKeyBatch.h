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

// GeneralsX: SHIFT_PRODUCTION_QUEUE (Common/GXProRules.h) - Shift, Ctrl or both on a unit's build-button HOTKEY queue the batch the
// same keys queue on a click. Retail's HotKeyTranslator fires no command-bar hotkey while any modifier is
// held, and that stays so with the rule off, with Alt, and for a chord another binding owns: the CommandMap and the General keys run
// before the hotkeys and eat the press of every chord they fire (Shift+P pause and Shift+O step from TSH; Ctrl+H, Ctrl+B and Ctrl+C
// retail; Ctrl+I, Ctrl+Shift+I and Ctrl+Shift+R ours), so its release still reaches the hotkeys and must not fire a button as well -
// the existing binding wins. Whether one owns it is asked of the bindings themselves at the release
// (GXMetaOwnsChord, MetaEvent.cpp), never remembered from a press another translator may have eaten.
// Engine-free so scripts/test/pro-rules-test.cpp can compile it.

#pragma once

#include "Common/GXProRules.h"

namespace GXHotKeyBatch
{
	/// May a command-bar hotkey fire on this release? No key held: always (retail). Shift and/or Ctrl: only when the match's rule
	/// gives those keys a batch and no binding in front of the hotkeys owns the chord. Alt: never.
	inline bool fires( unsigned mask, bool shift, bool ctrl, bool alt, bool chordOwned )
	{
		if( !shift && !ctrl && !alt )
			return true;
		return !alt && !chordOwned && GXProRules::buildBatch( mask, shift, ctrl ) > 1;
	}
}
