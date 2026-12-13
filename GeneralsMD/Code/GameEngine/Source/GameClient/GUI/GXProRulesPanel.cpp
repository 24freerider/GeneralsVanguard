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

// GeneralsX: PRO RULES on a game-setup screen. See GameClient/GXProRulesPanel.h.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/GXProRulesPanel.h"
#include "GameClient/GXProRulesMaster.h"

#include "Common/GXProRules.h"
#include "Common/NameKeyGenerator.h"
#include "GameClient/CodeGui.h"
#include "GameClient/GadgetCheckBox.h"
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GameText.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/KeyDefs.h"

namespace
{
	// The rows in reading order, by kind: superweapons (all of them, then each on its own), the bomber, upgrades, the power,
	// units, placement, then the two Shift keys: the build buttons (PR14) and placing in a row (PR16).
	const Int s_rowOrder[ GXProRules::COUNT ] = { 14, 0, 1, 2, 3, 4, 8, 9, 10, 11, 5, 6, 7, 12, 13, 15 };

	GXProRulesPanel::Looks s_looks = { nullptr, nullptr, nullptr, nullptr };
	GXProRulesPanel::ChangedFunc s_changed = nullptr;
	AsciiString s_prefix;
	GameWindow *s_box = nullptr;		///< the "Pro Rules" box on the screen
	GameWindow *s_panel = nullptr;		///< the open panel, or nullptr
	GameWindow *s_close = nullptr;
	GameWindow *s_all = nullptr;
	GameWindow *s_count = nullptr;
	GameWindow *s_footer = nullptr;
	GameWindow *s_rows[ GXProRules::COUNT ] = {};
	UnsignedInt s_mask = 0;
	Bool s_editable = FALSE;
	Bool s_syncing = FALSE;			///< GadgetCheckBoxSetChecked answers with a GBM_SELECTED of its own: not a click
	GameWindow *s_focusBefore = nullptr;	///< what held the keyboard when the panel took it (the chat box, as a rule)...
	Int s_focusBeforeId = 0;				///< ...and its id, to find it still there before handing the keyboard back

	UnicodeString wide( const char *text )
	{
		UnicodeString u;
		u.translate( AsciiString( text ) );
		return u;
	}

	UnicodeString ruleLabel( Int bitIndex )
	{
		return TheGameText->FETCH_OR_SUBSTITUTE( GXProRules::labelId( bitIndex ), wide( GXProRules::englishLabel( bitIndex ) ).str() );
	}

	UnicodeString ruleTip( Int bitIndex )
	{
		return TheGameText->FETCH_OR_SUBSTITUTE( GXProRules::tooltipId( bitIndex ), wide( GXProRules::englishTip( bitIndex ) ).str() );
	}

	const char *id( const char *suffix )
	{
		static AsciiString name;
		name.format( "%s:%s", s_prefix.str(), suffix );
		return name.str();
	}

	/// Host: every row takes clicks. Everyone else: the same rows at full contrast that take none (no hover either), so the
	/// list reads as a statement of the match's rules rather than greyed-out controls.
	void setTakesInput( GameWindow *win, Bool takes )
	{
		if( win == nullptr )
			return;
		if( takes )
		{
			win->winClearStatus( WIN_STATUS_NO_INPUT );
			BitClear( win->winGetInstanceData()->m_status, WIN_STATUS_NO_INPUT );
		}
		else
		{
			win->winSetStatus( WIN_STATUS_NO_INPUT );
			BitSet( win->winGetInstanceData()->m_status, WIN_STATUS_NO_INPUT );
		}
	}

	void setChecked( GameWindow *box, Bool on )
	{
		if( box != nullptr && GadgetCheckBoxIsChecked( box ) != on )
			GadgetCheckBoxSetChecked( box, on );
	}

	void refreshPanel( void )
	{
		if( s_panel == nullptr )
			return;
		setChecked( s_all, GXProRulesMaster::checked( s_mask ) );
		setTakesInput( s_all, s_editable );
		for( Int row = 0; row < GXProRules::COUNT; ++row )
		{
			setChecked( s_rows[ row ], ( s_mask & ( 1u << s_rowOrder[ row ] ) ) != 0 );
			setTakesInput( s_rows[ row ], s_editable );
		}
		if( s_count != nullptr )
		{
			UnicodeString count;
			count.format( TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesCount", L"%d of %d on" ).str(),
				GXProRules::countOn( s_mask ), (Int)GXProRules::COUNT );
			GadgetStaticTextSetText( s_count, count );
		}
		if( s_footer != nullptr )
			GadgetStaticTextSetText( s_footer, s_editable
				? TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesHostNote", L"Changing a rule asks every player to accept again." )
				: TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesGuestNote", L"Set by the host." ) );
	}

	void forgetPanel( void )
	{
		s_panel = s_close = s_all = s_count = s_footer = nullptr;
		for( Int i = 0; i < GXProRules::COUNT; ++i )
			s_rows[ i ] = nullptr;
	}

	/// Esc closes the panel, on the key's UP: the edge the screen's own Esc (BACK, leave the game) acts on, so that one never
	/// arrives. The mouse needs nothing here: a modal root gets every mouse event and has no parent to pass one up to.
	WindowMsgHandledType panelInput( GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2 )
	{
		if( msg != GWM_CHAR || mData1 != KEY_ESC )
			return MSG_IGNORED;	// other keys go on as they do from the game's own popups (PopupJoinGameInput)
		if( BitIsSet( mData2, KEY_STATE_UP ) )
			GXProRulesPanel::close();
		return MSG_HANDLED;
	}

	/// A click inside the panel. The new mask goes to the screen; the rows follow the game's mask when it comes back (sync).
	WindowMsgHandledType panelSystem( GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2 )
	{
		if( msg == GWM_INPUT_FOCUS )
		{
			*(Bool *)mData2 = mData1 != 0;	// it holds the keyboard while open
			return MSG_HANDLED;
		}
		if( msg == GWM_DESTROY )
		{
			// A match transition takes every window at once (GameWindowManager::reset -> winDestroyAll) without close(). The
			// identity test: close() already forgot the panel it destroyed, and by now another may be open.
			if( window == s_panel )
			{
				forgetPanel();
				s_focusBefore = nullptr;
				s_focusBeforeId = 0;
			}
			return MSG_HANDLED;
		}
		if( msg != GBM_SELECTED )
			return MSG_IGNORED;
		GameWindow *control = (GameWindow *)mData1;
		if( control == s_close )
		{
			GXProRulesPanel::close();
			return MSG_HANDLED;
		}
		if( s_syncing || control == nullptr )
			return MSG_HANDLED;

		UnsignedInt next = s_mask;
		if( control == s_all )
		{
			// A tick on the master box switches Reforged's tournament set on (every rule but PR15, "No superweapons"), an untick
			// switches it off; PR15 stays as the host set it. The box shows ticked when the whole set is on, so the GBM_SELECTED
			// a sync sends finds nothing to change.
			const Bool on = GadgetCheckBoxIsChecked( s_all );
			if( on != GXProRulesMaster::checked( s_mask ) )
				next = GXProRulesMaster::next( s_mask, on );
		}
		else
		{
			for( Int row = 0; row < GXProRules::COUNT; ++row )
				if( control == s_rows[ row ] )
				{
					const UnsignedInt bit = 1u << s_rowOrder[ row ];
					next = GadgetCheckBoxIsChecked( control ) ? ( s_mask | bit ) : ( s_mask & ~bit );
				}
		}

		if( next != s_mask && s_editable && s_changed != nullptr )
			s_changed( next );
		else
			GXProRulesPanel::sync( s_mask, s_editable );	// not the host, or nothing to change: back to what the game says
		return MSG_HANDLED;
	}

	void openPanel( void )
	{
		GameWindow *parent = s_box != nullptr ? s_box->winGetParent() : nullptr;
		if( parent == nullptr || s_panel != nullptr )
			return;

		Int pw = 0, ph = 0, bw = 0, bh = 0, px = 0, py = 0;
		parent->winGetSize( &pw, &ph );
		parent->winGetScreenPosition( &px, &py );
		s_box->winGetSize( &bw, &bh );
		// Above the screen's action row: a joiner's Accept must stay clickable while the rules are open (UI r2).
		if( s_looks.floor != nullptr )
		{
			Int fx = 0, fy = 0;
			s_looks.floor->winGetScreenPosition( &fx, &fy );
			if( fy - py > 0 && fy - py < ph )
				ph = fy - py;
		}
		const Bool touch = CodeGuiRowsVisibleCap() < 14;	// iOS, or a desktop build showing the iOS layout (GX_LOBBY_ROWS)
		const Int pad = CodeGuiAtLeast( CodeGuiScaleX( 10 ), 6 );
		const Int titleH = CodeGuiAtLeast( CodeGuiScaleY( 28 ), bh );
		const Int gap = CodeGuiAtLeast( CodeGuiScaleY( 4 ), 2 );
		Int rowH = CodeGuiAtLeast( touch ? CodeGuiScaleY( 30 ) : CodeGuiScaleY( 21 ), bh );
		// title, the master row, 15 rules, the note: shrink the rows to the screen before anything leaves it
		const Int fixed = pad * 2 + titleH + gap * 2;
		if( fixed + rowH * ( GXProRules::COUNT + 2 ) > ph - pad * 2 )
			rowH = CodeGuiAtLeast( ( ph - pad * 2 - fixed ) / ( GXProRules::COUNT + 2 ), bh );
		const Int w = CodeGuiAtLeast( CodeGuiScaleX( 420 ), 300 ) < pw - pad * 2 ? CodeGuiAtLeast( CodeGuiScaleX( 420 ), 300 ) : pw - pad * 2;
		const Int h = fixed + rowH * ( GXProRules::COUNT + 2 );
		const Int x = ( pw - w ) / 2;
		const Int y = ( ph - h ) / 2 > 0 ? ( ph - h ) / 2 : 0;

		GameWindow *frame = s_looks.frame != nullptr ? s_looks.frame : s_looks.checkbox;
		// A plain colour panel, not the frame's adopted look: a frame drawn from an image could leave it see-through (UI r1).
		// A modal ROOT window, as the game's own popups are (PopupJoinGame, gogoMessageBox): winSetModal takes roots only, and
		// while one is modal the window manager hands it every mouse event and walks no further up than it. As a child of the
		// screen's frame the panel passed the wheel up to the seat rows' owner, which scrolled the Players list behind it, and
		// left every row beside it live. It holds the keyboard too: the chat box gets it back on close.
		s_panel = CodeGuiPanel( nullptr, px + x, py + y, w, h, nullptr, id( "PanelGXProRules" ) );
		if( s_panel == nullptr )
			return;
		s_panel->winSetSystemFunc( panelSystem );
		s_panel->winSetInputFunc( panelInput );
		s_focusBefore = TheWindowManager->winGetFocus();
		s_focusBeforeId = s_focusBefore != nullptr ? s_focusBefore->winGetWindowId() : 0;
		TheWindowManager->winSetFocus( s_panel );
		TheWindowManager->winSetModal( s_panel );
		// winCreate put it at the head of the window list: drawn last, over the whole screen.
		// The screen's frame is authored see-through (LanGameOptionsMenu.wnd GadgetParent: 2,2,2 at 193 of 255) because nothing
		// sits under it; this panel sits over the seat rows, which read through it (Mini frame 24/11). So the frame's own colour
		// at full strength (2,2,2 when the frame has none), edged in the lobby's chat-box blue (ListboxChatWindowLanGame's 49,55,168).
		UnsignedByte r = 2, g = 2, b = 2, a = 255;
		if( frame->winGetEnabledColor( 0 ) != WIN_COLOR_UNDEFINED )
			GameGetColorComponents( frame->winGetEnabledColor( 0 ), &r, &g, &b, &a );
		const Color fill = GameMakeColor( r, g, b, 255 ), edge = GameMakeColor( 49, 55, 168, 255 );
		s_panel->winSetEnabledColor( 0, fill );
		s_panel->winSetEnabledBorderColor( 0, edge );
		s_panel->winSetHiliteColor( 0, fill );
		s_panel->winSetHiliteBorderColor( 0, edge );
		s_panel->winSetDisabledColor( 0, fill );
		s_panel->winSetDisabledBorderColor( 0, edge );

		const Int innerW = w - pad * 2;
		const Int closeW = titleH;
		GameWindow *titleLook = s_looks.title != nullptr ? s_looks.title : s_looks.caption;
		CodeGuiLabelLike( titleLook, s_panel, id( "StaticTextGXProRulesTitle" ), pad, pad, innerW - closeW, titleH,
			TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRules", L"Pro Rules" ).str() );
		s_close = CodeGuiRetailCloseButton( s_panel, w - pad - closeW, pad, closeW, closeW, id( "ButtonGXProRulesClose" ),
			TheGameText->FETCH_OR_SUBSTITUTE( "TOOLTIP:GXProRulesClose", L"Close" ).str() );

		Int ry = pad + titleH + gap;
		const Int countW = innerW / 3;
		s_all = CodeGuiCheckboxLikeUnder( s_looks.checkbox, s_panel, id( "CheckboxGXProRulesAll" ), pad, ry, innerW - countW, rowH,
			TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesAll", L"All Pro Rules" ).str(),
			TheGameText->FETCH_OR_SUBSTITUTE( "TOOLTIP:GXProRulesAll", L"Every tournament rule on or off at once. No superweapons is not part of it: tick it on its own. Each one below can also be switched on its own." ).str() );
		if( s_looks.caption != nullptr )
			s_count = CodeGuiLabelLike( s_looks.caption, s_panel, id( "StaticTextGXProRulesCount" ), pad + innerW - countW, ry, countW, rowH, L"" );
		ry += rowH + gap;

		for( Int row = 0; row < GXProRules::COUNT; ++row )
		{
			AsciiString name;
			name.format( "CheckboxGXProRule%d", s_rowOrder[ row ] + 1 );
			const Int bit = s_rowOrder[ row ];
			s_rows[ row ] = CodeGuiCheckboxLikeUnder( s_looks.checkbox, s_panel, id( name.str() ), pad, ry, innerW, rowH,
				ruleLabel( bit ).str(), ruleTip( bit ).str() );
			ry += rowH;
		}
		if( s_looks.caption != nullptr )
			s_footer = CodeGuiLabelLike( s_looks.caption, s_panel, id( "StaticTextGXProRulesNote" ), pad, ry, innerW, rowH, L"" );

		GXProRulesPanel::sync( s_mask, s_editable );
	}
}

namespace GXProRulesPanel
{
	void create( const Looks &looks, Int x, Int y, Int width, const char *idPrefix, ChangedFunc changed )
	{
		destroy();
		if( looks.checkbox == nullptr || idPrefix == nullptr )
			return;
		s_looks = looks;
		s_changed = changed;
		s_prefix = idPrefix;
		AsciiString tmplName;
		tmplName.format( "%s:%s", idPrefix, "CheckboxLimitSuperweapons" );
		s_box = CodeGuiCheckboxLike( looks.checkbox, tmplName.str(), id( "CheckboxGXProRules" ), x, y, width,
			TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRules", L"Pro Rules" ).str(),
			TheGameText->FETCH_OR_SUBSTITUTE( "TOOLTIP:GXProRules",
				L"Tournament rules. Click to see which are on; the host switches each one." ).str() );
	}

	void destroy( void )
	{
		close();	// the panel is a root window (openPanel): it does not go with the screen
		// The box is a child of the screen and goes with it; only the pointer is ours.
		s_box = nullptr;
		s_looks.checkbox = s_looks.frame = s_looks.title = s_looks.caption = s_looks.floor = nullptr;
		s_changed = nullptr;
		s_mask = 0;
		s_editable = FALSE;
		s_syncing = FALSE;
	}

	Bool handleSelected( GameWindow *control, Bool mayOpen, Bool *refused )
	{
		if( control == nullptr || control != s_box )
			return FALSE;
		if( !s_syncing )
		{
			if( s_panel != nullptr )
				close();
			else if( mayOpen )
				openPanel();
			else if( refused != nullptr )
				*refused = TRUE;
		}
		sync( s_mask, s_editable );	// the click toggled the box; it shows the game's state, not the click
		return TRUE;
	}

	void sync( UnsignedInt mask, Bool editable )
	{
		if( s_syncing )
			return;
		s_syncing = TRUE;
		s_mask = mask;
		s_editable = editable;
		setChecked( s_box, mask != 0 );
		refreshPanel();
		s_syncing = FALSE;
	}

	Bool isOpen( void )
	{
		return s_panel != nullptr;
	}

	void open( void )
	{
		openPanel();
	}

	void close( void )
	{
		if( s_panel == nullptr )
			return;
		TheWindowManager->winDestroy( s_panel );	// deferred: safe from inside the panel's own click; off the modal stack now
		forgetPanel();
		// The keyboard back to where it was, if that window is still there (a lookup, so a gone one is never touched), nothing
		// else took it meanwhile (a message box raised over the panel keeps it) and no other popup on top shuts that window out.
		GameWindow *focus = s_focusBeforeId != 0 ? TheWindowManager->winGetWindowFromId( nullptr, s_focusBeforeId ) : nullptr;
		GameWindow *modal = TheWindowManager->winGetModal();
		if( focus != nullptr && focus == s_focusBefore && TheWindowManager->winGetFocus() == nullptr
			&& ( modal == nullptr || modal == focus || modal->winIsChild( focus ) ) )
			TheWindowManager->winSetFocus( focus );
		s_focusBefore = nullptr;
		s_focusBeforeId = 0;
	}

	UnicodeString summary( UnsignedInt mask )
	{
		const Int on = GXProRules::countOn( mask );
		if( on == 0 )
			return TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesOff", L"Pro Rules off." );
		UnicodeString text;
		if( on == GXProRules::COUNT )
			text.format( TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesAllOn", L"Pro Rules: all %d on." ).str(), on );
		else
			text.format( TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesSomeOn", L"Pro Rules: %d of %d on." ).str(), on, (Int)GXProRules::COUNT );
		return text;
	}

	UnicodeString describeChange( UnsignedInt before, UnsignedInt after )
	{
		UnicodeString text = summary( after );
		const UnsignedInt changed = ( before ^ after ) & GXProRules::ALL;
		if( changed != 0 && ( changed & ( changed - 1 ) ) == 0 && after != 0 && after != GXProRules::ALL )
		{
			Int bit = 0;
			while( ( changed & ( 1u << bit ) ) == 0 )
				++bit;
			UnicodeString one;
			one.format( ( after & changed ) != 0
				? TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesNowOn", L" Now on: %ls." ).str()
				: TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXProRulesNowOff", L" Now off: %ls." ).str(), ruleLabel( bit ).str() );
			text.concat( one );
		}
		return text;
	}
}
