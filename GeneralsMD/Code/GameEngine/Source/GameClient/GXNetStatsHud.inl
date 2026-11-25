/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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

// GeneralsX @feature The net stats panel: ping, download and upload KB/s, packets per second, resent and dropped counts,
// a ping graph, and today's fps [cap] / tps / clock in a footer. On by default (GXHud.ini NetStats=0 turns it off); during a match it
// replaces the top-left readout row. Set from the launcher's Diagnostics page.
//
// Included at the end of InGameUI.cpp, outside its regions. It reads accessors the network and the display already
// have and writes nothing anywhere: display state only. The model (settings, formats, layout) is GXNetStatsModel.h.
//
// Cost: values are read once a second and a string is re-set only when its text changes; each frame draws one rect,
// the icon and graph lines (batched with the rest of the HUD, before any text) and up to fourteen cached strings.

#include "GameClient/DebugFloatButton.h"
#include "GameClient/GXNetStatsModel.h"

namespace GXNetStatsHud
{

enum
{
	S_PING_LABEL, S_PING_VALUE, S_PING_NAME,
	S_DOWN_0, S_DOWN_1, S_DOWN_2,
	S_UP_0, S_UP_1, S_UP_2,
	S_FPS, S_CAP, S_FPS_UNIT, S_TPS, S_CLOCK,
	S_MEASURE,
	S_COUNT
};

static GXNetStats::Settings s_set;
static Bool s_loaded = FALSE;

static DisplayString *s_str[S_COUNT] = {};
static UnicodeString s_text[S_COUNT];
static GameFont *s_font = nullptr;
static Int s_fontPoints = 0, s_fontDispW = 0, s_fontDispH = 0;
static Int s_templateW = 0;		///< widest column template in the current font
static Int s_colHighW = 0;		///< widest column text seen this match; the column never shrinks back mid-match

static GXNetStats::CountWindow s_resent, s_dropped;
static GXNetStats::PingGraph s_graph;
static UnsignedInt s_lastPublishMs = 0;
static Bool s_published = FALSE;
static UnsignedInt s_markResent = 0, s_markDropped = 0;	///< counter totals at the last graph sample
static Bool s_resentRising = FALSE, s_droppedRising = FALSE;	///< the raw counter moved since the previous publish (lossBand)

static Bool s_tpsPrimed = FALSE;
static UnsignedInt s_tpsStartMs = 0, s_tpsStartFrame = 0, s_tpsLastMs = 0;
static Int s_tps = -1;

static Int s_pingMs = -1;
static Int s_fps = -1;
static Int s_pubResent = -1, s_pubDropped = -1;	///< the counts the loss row's text shows; -1 = "--"
static UnsignedInt s_lastDrawMs = 0;			///< the last frame the panel was drawn, 0 = not this match

static const Color kInk = GameMakeColor( 242, 245, 248, 255 );
static const Color kDim = GameMakeColor( 174, 183, 194, 255 );
// The Tab boards' green / amber / red (GXSpectatorHud.inl green(), amber(), red()), so a figure wears the same colour on both.
static const Color kGood = GameMakeColor( 120, 220, 120, 255 );
static const Color kWarn = GameMakeColor( 240, 192, 82, 255 );
static const Color kBad = GameMakeColor( 255, 112, 112, 255 );
static const Color kDrop = GameMakeColor( 0, 0, 0, 217 );

static Color bandColor( GXNetStats::Band b )
{
	return b == GXNetStats::BAND_BAD ? kBad : (b == GXNetStats::BAND_WARN ? kWarn : kGood);
}

static void load()
{
	s_loaded = TRUE;
	s_set = GXNetStats::Settings();
	if (TheGlobalData == nullptr)
		return;
	AsciiString path = TheGlobalData->getPath_UserData();
	path.concat( "GXHud.ini" );
	std::string text;
	int err = 0;
	if (GXSpectatorHud::readWholeFile( path.str(), text, &err ) == GXSpectatorHud::FILE_LOADED)
		s_set = GXNetStats::parseSettings( text );
}

static void freeStrings()
{
	for (Int i = 0; i < S_COUNT; ++i)
	{
		if (s_str[i] != nullptr && TheDisplayStringManager != nullptr)
			TheDisplayStringManager->freeDisplayString( s_str[i] );
		s_str[i] = nullptr;
		s_text[i].clear();
	}
	s_font = nullptr;
	s_fontPoints = s_fontDispW = s_fontDispH = 0;
	s_templateW = 0;
}

/// Per match: the settings are read again (the launcher writes them between matches) and nothing measured in the last
/// match carries over.
static void reset()
{
	s_loaded = FALSE;
	s_colHighW = 0;
	s_resent.reset();
	s_dropped.reset();
	s_resentRising = s_droppedRising = FALSE;
	s_graph.reset();
	s_published = FALSE;
	s_lastPublishMs = 0;
	s_tpsPrimed = FALSE;
	s_tps = -1;
	s_pingMs = -1;
	s_fps = -1;
	s_pubResent = s_pubDropped = -1;
	s_lastDrawMs = 0;
}

static void setText( Int i, const UnicodeString &t )
{
	if (s_str[i] != nullptr && t.compare( s_text[i] ) != 0)
	{
		s_text[i] = t;
		s_str[i]->setText( t );
	}
}

static void setAscii( Int i, const char *a )
{
	UnicodeString u;
	u.translate( AsciiString( a ) );
	setText( i, u );
}

/// Strings exist and carry the font for the chosen size at this resolution. FALSE = cannot draw this frame.
static Bool ensureStrings()
{
	if (TheDisplayStringManager == nullptr || TheWindowManager == nullptr || TheDisplay == nullptr
		|| TheGlobalLanguageData == nullptr)
		return FALSE;
	for (Int i = 0; i < S_COUNT; ++i)
		if (s_str[i] == nullptr)
		{
			s_str[i] = TheDisplayStringManager->newDisplayString();
			if (s_str[i] == nullptr)
				return FALSE;
			s_text[i].clear();
			s_font = nullptr;
		}
	const Int w = TheDisplay->getWidth(), h = TheDisplay->getHeight();
	if (s_font == nullptr || s_fontPoints != s_set.textSize || s_fontDispW != w || s_fontDispH != h)
	{
		s_font = TheWindowManager->winFindFont( "Tahoma", TheGlobalLanguageData->adjustFontSize( s_set.textSize ), TRUE );
		if (s_font == nullptr)
			return FALSE;
		s_fontPoints = s_set.textSize;
		s_fontDispW = w;
		s_fontDispH = h;
		for (Int i = 0; i < S_COUNT; ++i)
			s_str[i]->setFont( s_font );
		s_templateW = 0;
		s_colHighW = 0;
		for (Int i = 0; i < GXNetStats::COLUMN_TEMPLATES; ++i)
		{
			setAscii( S_MEASURE, GXNetStats::columnTemplate( i ) );
			s_templateW = max( s_templateW, s_str[S_MEASURE]->getWidth() );
		}
		setText( S_FPS_UNIT, UnicodeString( L" FPS" ) );
		s_published = FALSE;	// a new font gets every text again now, not at the next publish
	}
	return TRUE;
}

/// Counters every frame (two integer reads), so the 10 s windows lose nothing between publishes.
static void sampleCounters( UnsignedInt nowMs )
{
	s_resent.sample( TheGxNetRetries, nowMs );
	s_dropped.sample( TheGxNetRecvDrops, nowMs );
}

/// The logic rate over 1 s windows, as the old readout measures it: a pause, a stale gap or a frame counter that went
/// backwards starts a new window.
static void sampleTps( UnsignedInt nowMs )
{
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (!s_tpsPrimed || TheGameLogic->isGamePaused() || (nowMs - s_tpsLastMs) >= 2000u || frame < s_tpsStartFrame)
	{
		s_tpsPrimed = TRUE;
		s_tpsStartMs = nowMs;
		s_tpsStartFrame = frame;
		s_tps = -1;
	}
	s_tpsLastMs = nowMs;
	const UnsignedInt windowMs = nowMs - s_tpsStartMs;
	if (windowMs >= 1000u)
	{
		s_tps = (Int)(((frame - s_tpsStartFrame) * 1000u + windowMs / 2u) / windowMs);
		s_tpsStartMs = nowMs;
		s_tpsStartFrame = frame;
	}
}

/// Once a second: read every value and re-set the strings whose text changed.
static void publish( UnsignedInt nowMs, Bool online )
{
	char buf[64];
	UnicodeString u;

	// Ping. On the host, the worst leg and whose it is (getDisplayLatencyMs).
	if (!online)
	{
		setText( S_PING_LABEL, UnicodeString( L"Offline" ) );
		setText( S_PING_VALUE, UnicodeString::TheEmptyString );
		setText( S_PING_NAME, UnicodeString::TheEmptyString );
		s_pingMs = -1;
	}
	else
	{
		setText( S_PING_LABEL, UnicodeString( L"Ping:" ) );
		Int slot = -1;
		const Real ms = TheNetwork->getDisplayLatencyMs( slot );
		s_pingMs = ms > 0.0f ? (Int)(ms + 0.5f) : -1;
		if (s_pingMs < 0)
			setText( S_PING_VALUE, UnicodeString( L"-- ms" ) );
		else
		{
			u.format( L"%d ms", s_pingMs );
			setText( S_PING_VALUE, u );
		}
		UnicodeString name;
		if (s_pingMs >= 0 && slot >= 0 && TheNetwork->isPacketRouter())
		{
			name = TheNetwork->getPlayerName( slot );
			if (name.getLength() > 9)
				name.truncateTo( 9 );
		}
		setText( S_PING_NAME, name );

		GXNetStats::formatKBps( buf, sizeof( buf ), TheNetwork->getIncomingBytesPerSecond() );
		setAscii( S_DOWN_0, buf );
		GXNetStats::formatKBps( buf, sizeof( buf ), TheNetwork->getOutgoingBytesPerSecond() );
		setAscii( S_UP_0, buf );
		GXNetStats::formatPackets( buf, sizeof( buf ), TheNetwork->getIncomingPacketsPerSecond() );
		setAscii( S_DOWN_1, buf );
		GXNetStats::formatPackets( buf, sizeof( buf ), TheNetwork->getOutgoingPacketsPerSecond() );
		setAscii( S_UP_1, buf );
		s_pubDropped = s_dropped.ready() ? (Int)s_dropped.sum() : -1;
		s_pubResent = s_resent.ready() ? (Int)s_resent.sum() : -1;
		if (s_pubDropped >= 0)
			snprintf( buf, sizeof( buf ), "%d Dropped", s_pubDropped );
		else
			snprintf( buf, sizeof( buf ), "-- Dropped" );
		setAscii( S_DOWN_2, buf );
		if (s_pubResent >= 0)
			snprintf( buf, sizeof( buf ), "%d Resent", s_pubResent );
		else
			snprintf( buf, sizeof( buf ), "-- Resent" );
		setAscii( S_UP_2, buf );

		// One graph sample per publish, marked when anything was resent or dropped since the last one.
		const UnsignedInt r = TheGxNetRetries, d = TheGxNetRecvDrops;
		s_resentRising = s_published && r != s_markResent;
		s_droppedRising = s_published && d != s_markDropped;
		const Bool marked = s_resentRising || s_droppedRising;
		s_markResent = r;
		s_markDropped = d;
		s_graph.push( s_pingMs, marked );
	}

	// Footer: the old readout's fps [cap] and tps, and the clock.
	s_fps = (Int)gxDrawnFps();
	u.format( L"%d", s_fps );
	setText( S_FPS, u );
	UnsignedInt cap = (TheFramePacer != nullptr) ? (UnsignedInt)TheFramePacer->getActualFramesPerSecondLimit() : 0u;
	if (cap >= RenderFpsPreset::UncappedFpsValue)
		cap = 0u;
	if (cap > 0u)
	{
		u.format( L" [%u]", cap );
		setText( S_CAP, u );
	}
	else
		setText( S_CAP, UnicodeString::TheEmptyString );
	if (s_tps < 0)
		setText( S_TPS, UnicodeString( L"-- TPS" ) );
	else
	{
		u.format( L"%d TPS", s_tps );
		setText( S_TPS, u );
	}
	SYSTEMTIME st;
	GetLocalTime( &st );
	u.format( L"%2.2d:%2.2d:%2.2d", st.wHour, st.wMinute, st.wSecond );
	setText( S_CLOCK, u );

	s_published = TRUE;
	s_lastPublishMs = nowMs;
}

static Int width( Int i ) { return s_text[i].isEmpty() ? 0 : s_str[i]->getWidth(); }

static void textAt( Int i, Int x, Int y, Color c )
{
	if (!s_text[i].isEmpty())
		s_str[i]->draw( x, y, c, kDrop );
}

/// A download (down) or upload (up) arrow in a circle, from lines: the reference panel's icon, drawn the way the rest of
/// this HUD draws its shapes. The shadow pass goes first so the icon reads on bright ground.
static void drawIcon( Int x, Int y, Int size, Bool up, Real lw )
{
	const Real r = (size - 1) * 0.5f;
	const Real cx = x + r, cy = y + r;
	const Int SEGMENTS = 16;
	const Real step = 2.0f * PI / (Real)SEGMENTS;
	for (Int pass = 0; pass < 2; ++pass)
	{
		const Real o = pass == 0 ? 1.0f : 0.0f;
		const Color c = pass == 0 ? kDrop : kInk;
		for (Int i = 0; i < SEGMENTS; ++i)
		{
			const Real a0 = (Real)i * step, a1 = (Real)(i + 1) * step;
			TheDisplay->drawLine( REAL_TO_INT( cx + o + r * Cos( a0 ) ), REAL_TO_INT( cy + o + r * Sin( a0 ) ),
				REAL_TO_INT( cx + o + r * Cos( a1 ) ), REAL_TO_INT( cy + o + r * Sin( a1 ) ), lw, c );
		}
		const Real tip = up ? cy - r * 0.55f : cy + r * 0.55f;
		const Real tail = up ? cy + r * 0.55f : cy - r * 0.55f;
		const Real head = up ? tip + r * 0.45f : tip - r * 0.45f;
		TheDisplay->drawLine( REAL_TO_INT( cx + o ), REAL_TO_INT( tail + o ), REAL_TO_INT( cx + o ), REAL_TO_INT( tip + o ), lw, c );
		TheDisplay->drawLine( REAL_TO_INT( cx - r * 0.45f + o ), REAL_TO_INT( head + o ), REAL_TO_INT( cx + o ), REAL_TO_INT( tip + o ), lw, c );
		TheDisplay->drawLine( REAL_TO_INT( cx + r * 0.45f + o ), REAL_TO_INT( head + o ), REAL_TO_INT( cx + o ), REAL_TO_INT( tip + o ), lw, c );
	}
}

} // namespace GXNetStatsHud

static Bool gxNetStatsOn()
{
	if (!GXNetStatsHud::s_loaded)
		GXNetStatsHud::load();
	return GXNetStatsHud::s_set.on;
}

static Int gxNetStatsCorner() { return GXNetStatsHud::s_set.corner; }
static void gxNetStatsReset() { GXNetStatsHud::reset(); }
static void gxNetStatsFreeStrings() { GXNetStatsHud::freeStrings(); }

/// Draw the panel. @p clockBottom is where the game clock ends (0 = not drawn); the top-right panel keeps under it and
/// under the Debug button. Writes the drawn rectangle; FALSE = nothing drawn.
static Bool gxNetStatsDraw( Bool online, Bool perfPref, Bool clockPref, Int anchorX, Int anchorY, Int clockBottom,
	Int *outX, Int *outY, Int *outW, Int *outH )
{
	using namespace GXNetStatsHud;
	*outX = *outY = *outW = *outH = 0;
	if (!ensureStrings())
		return FALSE;

	const UnsignedInt nowMs = timeGetTime();
	// A gap the panel was not drawn in (F11, the Debug screen): the graph starts again, or the seconds on either side of
	// the gap would be joined as if they were neighbours and every resend in it would mark one second.
	if (s_lastDrawMs != 0 && (nowMs - s_lastDrawMs) >= 2000u)
	{
		s_graph.reset();
		s_published = FALSE;
	}
	s_lastDrawMs = nowMs;
	if (online)
		sampleCounters( nowMs );
	sampleTps( nowMs );
	if (!s_published || (nowMs - s_lastPublishMs) >= 1000u)
		publish( nowMs, online );

	const GXNetStats::Parts parts = GXNetStats::partsFor( s_set, online, perfPref, clockPref );
	// While the Perf row SHOWS an fps, your own Tab-board row - and every other board's row for this PC - shows that very
	// number (Display::getBoardFps); a hidden row stands in for nothing, and the boards read the frames drawn now.
	if (parts.perf)
		TheDisplay->noteReadoutFps( s_fps );
	const Int lh = s_font->height > 0 ? s_font->height : 1;
	const Int gap = lh / 4;

	Int colW = s_templateW;
	for (Int i = S_DOWN_0; i <= S_UP_2; ++i)
		colW = max( colW, width( i ) );
	s_colHighW = max( s_colHighW, colW );

	GXNetStats::Metrics m;
	m.lineH = lh;
	m.colTextW = s_colHighW;
	m.pingW = width( S_PING_LABEL ) + (width( S_PING_VALUE ) > 0 ? gap + width( S_PING_VALUE ) : 0)
		+ (width( S_PING_NAME ) > 0 ? gap + width( S_PING_NAME ) : 0);
	m.perfW = width( S_FPS ) + width( S_CAP ) + width( S_FPS_UNIT ) + lh / 2 + width( S_TPS );
	m.clockW = width( S_CLOCK );
	GXNetStats::Layout L = GXNetStats::measure( parts, m );
	if (!L.any)
		return FALSE;

	Int clear = clockBottom;
	if (s_set.corner == GXNetStats::CORNER_TOP_RIGHT)
	{
		Int bx = 0, by = 0, bw = 0, bh = 0;
		const Int panelX = TheDisplay->getWidth() - anchorX - L.w;
		if (DebugFloatButtonRect( &bx, &by, &bw, &bh ) && bx < panelX + L.w && bx + bw > panelX
			&& by < TheDisplay->getHeight() / 4)
			clear = max( clear, by + bh );
	}
	GXNetStats::place( L, s_set.corner, TheDisplay->getWidth(), TheDisplay->getHeight(), anchorX, anchorY, clear, kHudGapPx );
	// The GeneralsX UI's PLAYERS bar, while it is drawn open across the top (last frame's footprint: it draws after this):
	// a top panel that would sit under it goes below it and its tab.
	Int bx0 = 0, bx1 = 0, by0 = 0;
	if ((s_set.corner == GXNetStats::CORNER_TOP_LEFT || s_set.corner == GXNetStats::CORNER_TOP_RIGHT)
		&& gxSpectatorHudInsetSpan( &bx0, &bx1, &by0 ))
		GXNetStats::keepBelow( L, bx0, by0, bx1, gxSpectatorHudTopInset(), 0, TheDisplay->getHeight() );
	// The match clock, drawn this frame before any panel but the top-left one (HudAnchorY can bring it to mid-screen, beside a
	// side panel): a panel that would cover it goes below it.
	if (s_set.corner != GXNetStats::CORNER_TOP_LEFT && s_gxClockBottom > 0)
		GXNetStats::keepBelow( L, s_gxClockX0, s_gxClockTop, s_gxClockX1, s_gxClockBottom, kHudGapPx, TheDisplay->getHeight() );
	// The superweapon countdowns hang down the right edge under the clock (InGameUI::postDraw, drawn before this): a
	// right-hand panel that would cover them goes below them instead.
	if ((s_set.corner == GXNetStats::CORNER_TOP_RIGHT || s_set.corner == GXNetStats::CORNER_RIGHT) && s_gxSwDrawnOn)
		GXNetStats::keepBelow( L, s_gxSwDrawn[0], s_gxSwDrawn[1], s_gxSwDrawn[2], s_gxSwDrawn[3], kHudGapPx, TheDisplay->getHeight() );
	// The general's power shortcut tray down the right edge: a right-hand panel stands to its left -
	// under the countdowns again if that brings it beside their lane - and never on the General's button or the right HUD at
	// the bar's right end (the same windows the countdowns end above, InGameUI.cpp).
	if (s_set.corner == GXNetStats::CORNER_TOP_RIGHT || s_set.corner == GXNetStats::CORNER_RIGHT)
	{
		Int r[ 4 ];
		if (gxSwShortcutTrayRect( r ) && GXNetStats::keepLeftOf( L, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], kHudGapPx ) && s_gxSwDrawnOn)
			GXNetStats::keepBelow( L, s_gxSwDrawn[0], s_gxSwDrawn[1], s_gxSwDrawn[2], s_gxSwDrawn[3], kHudGapPx, TheDisplay->getHeight() );
		static const NameKeyType generalKey = TheNameKeyGenerator->nameToKey( "ControlBar.wnd:ButtonGeneral" );
		static const NameKeyType rightHudKey = TheNameKeyGenerator->nameToKey( "ControlBar.wnd:RightHUD" );
		if (gxSwBarWindowRect( generalKey, r ))
			GXNetStats::keepBelow( L, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], kHudGapPx, TheDisplay->getHeight() );
		if (gxSwBarWindowRect( rightHudKey, r ))
			GXNetStats::keepBelow( L, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ], kHudGapPx, TheDisplay->getHeight() );
		// Each keep above sees one obstacle: with crowded countdowns and big text the last can move the panel back onto an
		// earlier one, and the right column may have no free spot at all. All four hang from the
		// right edge, so whatever the panel still covers, it stands left of all of it.
		Int obs[ 4 ][ 4 ];
		Int n = 0;
		if (s_gxSwDrawnOn)
		{
			for (Int k = 0; k < 4; ++k)
				obs[ n ][ k ] = s_gxSwDrawn[ k ];
			++n;
		}
		if (gxSwShortcutTrayRect( obs[ n ] ))
			++n;
		if (gxSwBarWindowRect( generalKey, obs[ n ] ))
			++n;
		if (gxSwBarWindowRect( rightHudKey, obs[ n ] ))
			++n;
		for (Int pass = 0; pass < 3; ++pass)
		{
			Int minX = TheDisplay->getWidth();
			for (Int i = 0; i < n; ++i)
				if (obs[ i ][ 0 ] < L.x + L.w && obs[ i ][ 2 ] > L.x && obs[ i ][ 1 ] < L.y + L.h && obs[ i ][ 3 ] > L.y)
					minX = min( minX, obs[ i ][ 0 ] );
			if (minX >= TheDisplay->getWidth())
				break;
			L.x = max( 0, minX - kHudGapPx - L.w );
		}
	}
	// The caster minimap at the bottom left: a left panel big enough to reach it goes above it.
	Int mx0 = 0, my0 = 0, mx1 = 0, my1 = 0;
	if (s_set.corner == GXNetStats::CORNER_LEFT && gxSpectatorHudMapZone( &mx0, &my0, &mx1, &my1 ))
		GXNetStats::keepBelow( L, mx0, my0, mx1, my1, kHudGapPx, TheDisplay->getHeight() );
	// LAST: the open Tab board (last frame's rect, it draws after this), centred on the screen. On a narrow display it reaches a
	// left or right panel and its translucent plate drew over the figures (FOLLOWUP_0981e 5). While it would, the panel steps
	// aside: nothing drawn this frame (see GXNetStatsModel.h covers() for why it does not move instead).
	Int tb[ 4 ];
	const Bool hidden = gxSpectatorHudBoardRect( tb ) && GXNetStats::covers( L, tb[ 0 ], tb[ 1 ], tb[ 2 ], tb[ 3 ] );
	const Int ox = L.x, oy = L.y;
	if (hidden)
	{
		// Nothing drawn, but the rect is the panel's own spot, where it is again when the board closes: the message list keeps
		// off it as before (InGameUI.cpp s_gxHudRow*), so the chat does not jump for the frames a Tab board is held.
		*outX = ox;
		*outY = oy;
		*outW = L.w;
		*outH = L.h;
		return TRUE;
	}

	// Shapes first, then text: the shapes share one batch with the rest of the HUD's untextured draws.
	const Int bgAlpha = s_set.opacity * 255 / 100;
	if (bgAlpha > 0)
		TheDisplay->drawFillRect( ox, oy, L.w, L.h, GameMakeColor( 12, 18, 28, bgAlpha ) );

	const Real lw = lh >= 24 ? 2.0f : 1.5f;
	Int firstColRow = -1;
	for (Int i = 0; i < 3 && firstColRow < 0; ++i)
		if (L.rowY[i] >= 0)
			firstColRow = i;
	if (firstColRow >= 0)
	{
		const Int iy = oy + L.rowY[firstColRow] + (lh - L.iconSize) / 2;
		drawIcon( ox + L.colX[0], iy, L.iconSize, FALSE, lw );
		drawIcon( ox + L.colX[1], iy, L.iconSize, TRUE, lw );
	}

	if (L.graphH > 0)
	{
		const Int gx = ox + L.graphX, gy = oy + L.graphY;
		const Int stripAlpha = s_set.opacity * 45 / 100;
		if (stripAlpha > 0)
			TheDisplay->drawFillRect( gx, gy, L.graphW, L.graphH, GameMakeColor( 0, 0, 0, stripAlpha ) );
		const Int n = GXNetStats::PingGraph::SAMPLES;
		const Int top = s_graph.scaleTop();
		const Int first = n - s_graph.count;	// right-aligned: the newest sample is at the right edge
		const Color lineC = s_pingMs >= 0 ? bandColor( GXNetStats::pingBand( (unsigned)s_pingMs ) ) : kInk;	// the current band tints the line
		Int px = -1, py = -1;
		for (Int i = 0; i < s_graph.count; ++i)
		{
			const Int x = gx + ((first + i) * (L.graphW - 1)) / (n - 1);
			const Int v = s_graph.at( i );
			if (s_graph.markAt( i ))
				TheDisplay->drawLine( x, gy + L.graphH - 1, x, gy + L.graphH - 1 - max( 3, L.graphH / 4 ), 2.0f, kBad );
			if (v < 0)
			{
				px = -1;
				continue;
			}
			const Int y = GXNetStats::graphY( gy, L.graphH, v, top );
			if (px >= 0)
			{
				TheDisplay->drawLine( px + 1, py + 1, x + 1, y + 1, lw, kDrop );
				TheDisplay->drawLine( px, py, x, y, lw, lineC );
			}
			else if (i == s_graph.count - 1 || s_graph.at( i + 1 ) < 0)
				TheDisplay->drawLine( x, y, x + 1, y, lw, lineC );	// a lone sample is still a visible dot
			px = x;
			py = y;
		}
	}

	// Text.
	if (L.pingY >= 0)
	{
		Int x = ox + L.padX;
		const Int y = oy + L.pingY;
		textAt( S_PING_LABEL, x, y, kInk );
		x += width( S_PING_LABEL ) + gap;
		textAt( S_PING_VALUE, x, y, s_pingMs >= 0 ? bandColor( GXNetStats::pingBand( (unsigned)s_pingMs ) ) : kInk );
		x += width( S_PING_VALUE ) + gap;
		textAt( S_PING_NAME, x, y, kDim );
	}
	for (Int row = 0; row < 3; ++row)
	{
		if (L.rowY[row] < 0)
			continue;
		const Int y = oy + L.rowY[row];
		Color down = kInk, up = kInk;
		if (row == 2)
		{
			// Coloured from the counts the text shows, not the live counters, which move between publishes.
			if (s_pubDropped > 0)
				down = bandColor( GXNetStats::lossBand( (unsigned)s_pubDropped, s_droppedRising ) );
			if (s_pubResent > 0)
				up = bandColor( GXNetStats::lossBand( (unsigned)s_pubResent, s_resentRising ) );
		}
		textAt( S_DOWN_0 + row, ox + L.textX[0], y, down );
		textAt( S_UP_0 + row, ox + L.textX[1], y, up );
	}
	if (L.footY >= 0)
	{
		const Int y = oy + L.footY;
		if (parts.perf)
		{
			Int x = ox + L.padX;
			textAt( S_FPS, x, y, s_fps >= 0 ? bandColor( GXNetStats::fpsBand( (unsigned)s_fps ) ) : kInk );
			x += width( S_FPS );
			textAt( S_CAP, x, y, kDim );
			x += width( S_CAP );
			textAt( S_FPS_UNIT, x, y, kInk );
			x += width( S_FPS_UNIT ) + lh / 2;
			textAt( S_TPS, x, y, s_tps >= 0 ? bandColor( GXNetStats::tpsBand( (unsigned)s_tps, LOGICFRAMES_PER_SECOND ) ) : kInk );
		}
		if (parts.clock)
			textAt( S_CLOCK, ox + L.w - L.padX - width( S_CLOCK ), y, kDim );
	}

	*outX = ox;
	*outY = oy;
	*outW = L.w;
	*outH = L.h;
	return TRUE;
}
