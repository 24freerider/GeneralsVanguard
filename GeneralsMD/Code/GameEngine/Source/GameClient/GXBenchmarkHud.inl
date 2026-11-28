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

// GeneralsX: THE BENCHMARK'S READOUT AND RESULTS CARD.
//
//
// Included at the end of InGameUI.cpp after the spectator HUD, whose kit it draws with (GXSpecHud: the navy glass plates, the
// steel frame, the smooth GXHUD font scaled from 1080p, text re-laid only when it changes), so it is the game's own HUD rather
// than new chrome. Drawn from InGameUI::postWindowDraw BEFORE the hidden-HUD return, because the benchmark hides the HUD.
// It reads GXBenchmark.inl's snapshot (gxBenchmarkHudView) and writes nothing but pixels; client-only, not digested.
//
// Readout, top left, the whole run: FPS and TPS (the net stats panel's green / amber / red bands), the armies' live units, the
// shot on screen and the time left, a bar of the window cut into its four shots, and the Esc hint. Values change once a wall
// second (the view's own whole-second samples); the bar moves every frame with logic time. Columns are sized from templates, so
// 99 -> 100 never moves the plate.
//
// Card, at the end: the result, the scene, average / 1% low fps and average / worst-second TPS, each shot's fps, the way back.
// A stopped run shows what it measured and says it is not saved: the launcher keeps only whole windows (cmd_bench.rs refuses a
// "stopped" file), because a part of the battle is not comparable with the history.
// It fades in (220 ms, strong ease-out) when the run ends by itself and appears at once after Esc: a key press is answered
// immediately. Nothing else animates.
//
// Cost: its own CPU time is measured every frame and logged as "[GXBENCH] hud:" (gxBenchmarkHudCost); GX_BENCH_HUD=0 is the
// off arm.

#include "GameClient/GXBenchmark.h"
#include "GameClient/GXPerfReport.h"

namespace GXBenchHud
{
using namespace GXSpecHud;

static Color withAlpha( Color c, Real k )
{
	UnsignedByte r = 0, g = 0, b = 0, a = 255;
	GameGetColorComponents( c, &r, &g, &b, &a );
	return GameMakeColor( r, g, b, (Int)( a * k + 0.5f ) );
}

static Color fpsColor( double fps )
{
	if( fps <= 0.0 )
		return white();
	const GXNetStats::Band b = GXNetStats::fpsBand( (unsigned)( fps + 0.5 ) );
	return b == GXNetStats::BAND_BAD ? red() : ( b == GXNetStats::BAND_WARN ? amber() : green() );
}

static Color tpsColor( double tps, int hz )
{
	if( tps <= 0.0 )
		return white();
	const GXNetStats::Band b = GXNetStats::tpsBand( (unsigned)( tps + 0.5 ), (unsigned)hz );
	return b == GXNetStats::BAND_BAD ? red() : ( b == GXNetStats::BAND_WARN ? amber() : green() );
}

/// A whole number, "--" for a value not measured yet (negative).
static DisplayString *wholeText( const char *id, Int px, Int v, Bool grouped )
{
	return txt( id, 0, px, TRUE, v, [v, grouped]() {
		if( v < 0 )
			return UnicodeString( L"--" );
		if( grouped )
			return formatGroupedValue( (UnsignedInt)v );
		UnicodeString u;
		u.format( L"%d", v );
		return u;
	} );
}

static DisplayString *clockText( const char *id, Int px, Int seconds )
{
	return txt( id, 0, px, TRUE, seconds, [seconds]() {
		UnicodeString u;
		u.format( L"%d:%02d", seconds / 60, seconds % 60 );
		return u;
	} );
}

/// A key cap: the key's name on a deep plate with the steel frame. Returns its width.
static Int keyCap( const char *id, const wchar_t *key, Int x, Int y, Int h, Real k )
{
	DisplayString *t = fixed( id, 9, TRUE, key );
	const Int w = tw( t ) + S( 12 );
	const Rect r = { x, y, w, h };
	fill( r, withAlpha( navyDeep( 230 ), k ) );
	box( r, withAlpha( steel(), k ) );
	putC( t, x + w / 2, y + ( h - th( 9 ) ) / 2, withAlpha( white(), k ) );
	return w;
}

/// The window as a bar cut into its shots: the part behind filled in the accent, the rest a faint track.
static void shotBar( Int x, Int y, Int w, Int h, Real progress )
{
	const Int gap = max( 2, S( 3 ) );
	const Int usable = w - gap * ( GX_BENCH_SHOTS - 1 );
	Int sx = x;
	for( Int i = 0; i < GX_BENCH_SHOTS; ++i )
	{
		const Real a = gxBenchShotStart( i ), b = gxBenchShotStart( i + 1 );
		const Int sw = ( i == GX_BENCH_SHOTS - 1 ) ? ( x + w - sx ) : (Int)( usable * ( b - a ) + 0.5f );
		fill( sx, y, sw, h, GameMakeColor( 118, 158, 214, 70 ) );
		Real f = ( progress - a ) / ( b - a );
		f = f < 0.0f ? 0.0f : ( f > 1.0f ? 1.0f : f );
		const Int fw = (Int)( sw * f + 0.5f );
		if( fw > 0 )
			fill( sx, y, fw, h, accent() );
		sx += sw + gap;
	}
}

/// Top left, the whole run.
static void drawReadout( const GXBenchHudView &v )
{
	const Int M = S( 16 ), PX = S( 14 ), PY = S( 10 );
	const Int NUM = 22, UNIT = 11, ROW = 11, TIME = 15;

	// Columns from templates and the widest value of this run, so a value changing width never moves anything: a column only
	// grows (fps past 999), and the figures' left edge lines up with the rows under them.
	DisplayString *fps = wholeText( "bx.fps", NUM, v.fps, FALSE );
	DisplayString *tps = wholeText( "bx.tps", NUM, v.tps, FALSE );
	DisplayString *units = wholeText( "bx.units", NUM, v.units, TRUE );
	static Int s_gen = -1, s_numW = 0, s_unitsW = 0;
	if( s_gen != s_fontGen )
	{
		s_gen = s_fontGen;
		s_numW = tw( fixed( "bx.t.num", NUM, TRUE, L"000" ) );
		s_unitsW = tw( fixed( "bx.t.units", NUM, TRUE, L"0,000" ) );
	}
	s_numW = max( s_numW, max( tw( fps ), tw( tps ) ) );
	s_unitsW = max( s_unitsW, tw( units ) );
	const Int numW = s_numW, unitsW = s_unitsW;
	DisplayString *uFps = fixed( "bx.u.fps", UNIT, TRUE, L"FPS" );
	DisplayString *uTps = fixed( "bx.u.tps", UNIT, TRUE, L"TPS" );
	DisplayString *uUnits = fixed( "bx.u.units", UNIT, TRUE, L"UNITS" );
	const Int ug = S( 6 ), groupGap = S( 20 );
	const Int rowA = numW + ug + tw( uFps ) + groupGap + numW + ug + tw( uTps ) + groupGap + unitsW + ug + tw( uUnits );
	const Int nameW = tw( fixed( "bx.t.name", ROW, TRUE, L"FLY-THROUGH" ) );
	const Int timeW = tw( fixed( "bx.t.time", TIME, TRUE, L"00:00" ) );
	const Int innerW = max( rowA, nameW + S( 24 ) + timeW );

	const Int hA = th( NUM ), hB = max( th( ROW ), th( TIME ) ), hBar = max( 2, S( 3 ) ), hKey = th( 9 ) + S( 6 );
	const Int gAB = S( 8 ), gBC = S( 8 ), gCD = S( 10 );
	const Rect r = { M, M, innerW + 2 * PX, PY + hA + gAB + hB + gBC + hBar + gCD + hKey + PY };
	plate( r, FALSE, TRUE );

	// FPS, TPS, units: big figures with their unit beside them, bottom-aligned.
	Int x = r.x + PX;
	const Int y = r.y + PY;
	const Int uy = y + hA - th( UNIT ) - S( 2 );
	putR( fps, x + numW, y, fpsColor( v.fps ) );
	put( uFps, x + numW + ug, uy, label() );
	x += numW + ug + tw( uFps ) + groupGap;
	putR( tps, x + numW, y, tpsColor( v.tps, v.logicHz ) );
	put( uTps, x + numW + ug, uy, label() );
	x += numW + ug + tw( uTps ) + groupGap;
	putR( units, x + unitsW, y, white() );
	put( uUnits, x + unitsW + ug, uy, label() );

	// The shot on screen (or the warm-up) and the time left.
	const Int yB = y + hA + gAB;
	const wchar_t *name = L"WARMING UP";
	static const wchar_t *const kNames[ GX_BENCH_SHOTS ] = { L"OVERVIEW", L"FRONT LINE", L"FLY-THROUGH", L"ORBIT" };
	if( v.phase == GXBenchHudView::MEASURING && v.shot >= 0 && v.shot < GX_BENCH_SHOTS )
		name = kNames[ v.shot ];
	DisplayString *n = txt( "bx.name", 0, ROW, TRUE, (long long)( v.phase == GXBenchHudView::MEASURING ? v.shot : -1 ),
		[name]() { return UnicodeString( name ); } );
	put( n, r.x + PX, yB + ( hB - th( ROW ) ) / 2, label() );
	putR( clockText( "bx.time", TIME, v.secondsLeft ), r.x + r.w - PX, yB + ( hB - th( TIME ) ) / 2, white() );

	// The window, cut into its shots.
	const Int yC = yB + hB + gBC;
	shotBar( r.x + PX, yC, innerW, hBar, v.phase == GXBenchHudView::MEASURING ? v.progress : 0.0f );

	// The way out.
	const Int yD = yC + hBar + gCD;
	const Int kw = keyCap( "bx.esc", L"ESC", r.x + PX, yD, hKey, 1.0f );
	put( fixed( "bx.stop", 10, TRUE, L"STOP" ), r.x + PX + kw + S( 8 ), yD + ( hKey - th( 10 ) ) / 2, dim() );
}

/// Ease-out quint: the strong ease-out the HUD's entrances use.
static Real easeOut( Real t )
{
	t = t < 0.0f ? 0.0f : ( t > 1.0f ? 1.0f : t );
	const Real u = 1.0f - t;
	return 1.0f - u * u * u * u * u;
}

/// The results card, centred, over the dimmed battle.
static void drawCard( const GXBenchHudView &v )
{
	const Bool stopped = strcmp( v.status, "stopped" ) == 0;
	const Bool timeout = strcmp( v.status, "timeout" ) == 0;
	const Bool invalid = strcmp( v.status, "invalid" ) == 0;	// scene 3's battle did not set up whole (GXBenchmark.inl)
	const Real k = stopped ? 1.0f : easeOut( v.cardAge / 0.22f );
	const Int SW = TheDisplay->getWidth(), SH = TheDisplay->getHeight();
	fill( 0, 0, SW, SH, GameMakeColor( 4, 13, 30, (Int)( 140 * k ) ) );

	const Int P = S( 28 );
	const Int TITLE = 24, SUB = 11, HERO = 48, BIG = 28, LBL = 10, SHOT = 11, FOOT = 10;
	const Bool measured = v.sum.frames > 0;

	// Heights first, so the card is centred on what it holds.
	const Int gTitle = S( 8 ), gNote = S( 6 ), gBlock = S( 24 ), rowH = max( th( SHOT ), th( 12 ) ), rowGap = S( 8 );
	const Bool note = stopped || timeout || invalid;
	Int h = P + th( TITLE ) + gTitle + th( SUB );
	if( note )
		h += gNote + th( SUB );
	h += gBlock;
	if( measured )
		h += th( HERO ) + S( 4 ) + th( LBL ) + gBlock + GX_BENCH_SHOTS * rowH + ( GX_BENCH_SHOTS - 1 ) * rowGap;
	else
		h += th( 13 );
	const Int hKey = th( 9 ) + S( 6 );
	h += gBlock + hKey + P;
	const Int w = S( 640 );
	const Int rise = (Int)( ( 1.0f - k ) * S( 8 ) );
	const Rect r = { ( SW - w ) / 2, ( SH - h ) / 2 + rise, w, h };
	fill( r, withAlpha( navyDeep( max( s_alpha, 214 ) ), k ) );
	const Rect o = { r.x - 1, r.y - 1, r.w + 2, r.h + 2 };
	box( o, withAlpha( edge(), k ) );
	box( r, withAlpha( steel(), k ) );

	const Int x0 = r.x + P, x1 = r.x + r.w - P;
	Int y = r.y + P;
	const wchar_t *title = stopped ? L"BENCHMARK STOPPED"
		: ( timeout ? L"BENCHMARK TIMED OUT" : ( invalid ? L"BENCHMARK COULD NOT START" : L"BENCHMARK COMPLETE" ) );
	put( txt( "bc.title", 0, TITLE, TRUE, stopped ? 1 : ( timeout ? 2 : ( invalid ? 3 : 0 ) ), [title]() { return UnicodeString( title ); } ), x0, y,
		withAlpha( white(), k ) );
	y += th( TITLE ) + gTitle;

	const Int dw = TheDisplay->getWidth(), dh = TheDisplay->getHeight();
	put( txt( "bc.scene", 0, SUB, TRUE, ( (long long)v.seats << 48 ) ^ ( (long long)v.armyUnits << 24 ) ^ ( (long long)dw << 12 ) ^ dh,
		[&v, dw, dh]() {
			UnicodeString u;
			u.format( L"%d AI ARMIES      %ls UNITS      %d X %d", v.seats, formatGroupedValue( (UnsignedInt)max( 0, v.armyUnits ) ).str(),
				dw, dh );
			return u;
		} ), x0, y, withAlpha( label(), k ) );
	y += th( SUB );
	if( note )
	{
		y += gNote;
		const Int sim = v.simulatedSeconds, win = v.windowSeconds;
		put( txt( "bc.note", 0, SUB, TRUE, ( (long long)invalid << 41 ) ^ ( (long long)timeout << 40 ) ^ ( (long long)sim << 20 ) ^ win,
			[timeout, invalid, sim, win]() {
			UnicodeString u;
			if( invalid )
				u = L"THE BATTLE DID NOT SET UP ON THIS GAME BUILD. THIS RUN IS NOT SAVED.";
			else if( timeout )
				u.format( L"OUT OF TIME %d:%02d INTO THE %d:%02d BATTLE", sim / 60, sim % 60, win / 60, win % 60 );
			else
				u.format( L"STOPPED %d:%02d INTO THE %d:%02d BATTLE. A STOPPED RUN IS NOT SAVED.", sim / 60, sim % 60, win / 60, win % 60 );
			return u;
		} ), x0, y, withAlpha( amber(), k ) );
		y += th( SUB );
	}
	y += gBlock;

	if( !measured )
	{
		if( invalid )
			put( fixed( "bc.none.invalid", 13, TRUE, L"The armies did not all arrive, so nothing was measured." ), x0, y, withAlpha( label(), k ) );
		else
			put( fixed( "bc.none", 13, TRUE, L"Stopped before the measured battle began, so nothing was measured." ), x0, y, withAlpha( label(), k ) );
		y += th( 13 );
	}
	else
	{
		// Average fps leads; the 1% low and the game speed follow, bottom-aligned on it.
		struct Fig { const char *id; Int px; double value; Bool decimal; const wchar_t *label; Color c; };
		const Fig figs[ 4 ] = {
			{ "bc.fps", HERO, v.sum.fpsAvg, FALSE, L"AVERAGE FPS", fpsColor( v.sum.fpsAvg ) },
			{ "bc.low", BIG, v.sum.fps1Low, FALSE, L"1% LOW FPS", fpsColor( v.sum.fps1Low ) },
			{ "bc.tps", BIG, v.sum.tpsAvg, TRUE, L"AVERAGE TPS", tpsColor( v.sum.tpsAvg, v.logicHz ) },
			{ "bc.tpsmin", BIG, v.sum.tpsMin, FALSE, L"WORST SECOND TPS", tpsColor( v.sum.tpsMin, v.logicHz ) },
		};
		DisplayString *num[ 4 ] = {}, *lab[ 4 ] = {};
		for( Int i = 0; i < 4; ++i )
		{
			const double val = figs[ i ].value;
			const Bool dec = figs[ i ].decimal;
			num[ i ] = txt( figs[ i ].id, 0, figs[ i ].px, TRUE, (long long)( val * 10.0 + 0.5 ), [val, dec]() {
				UnicodeString u;
				if( dec )
					u.format( L"%.1f", val );
				else
					u.format( L"%d", (Int)( val + 0.5 ) );
				return u;
			} );
			const wchar_t *lt = figs[ i ].label;
			lab[ i ] = txt( figs[ i ].id, 1, LBL, TRUE, 0, [lt]() { return UnicodeString( lt ); } );
		}
		// The average leads at the left edge; the other three share the rest of the row in equal columns.
		const Int base = y + th( HERO );
		const Int restX = x0 + max( tw( num[ 0 ] ), tw( lab[ 0 ] ) ) + S( 48 ), colW = ( x1 - restX ) / 3;
		for( Int i = 0; i < 4; ++i )
		{
			const Int fx = i == 0 ? x0 : restX + ( i - 1 ) * colW;
			put( num[ i ], fx, base - th( figs[ i ].px ), withAlpha( figs[ i ].c, k ) );
			put( lab[ i ], fx, base + S( 4 ), withAlpha( label(), k ) );
		}
		y = base + S( 4 ) + th( LBL ) + gBlock;

		// Each shot's fps: a bar against the best shot, no track (the value is the number beside it).
		static const wchar_t *const kNames[ GX_BENCH_SHOTS ] = { L"OVERVIEW", L"FRONT LINE", L"FLY-THROUGH", L"ORBIT" };
		double best = 0.0;
		for( Int i = 0; i < GX_BENCH_SHOTS; ++i )
			best = v.shotFps[ i ] > best ? v.shotFps[ i ] : best;
		const Int nameW = tw( fixed( "bc.t.name", SHOT, TRUE, L"FLY-THROUGH" ) ) + S( 20 );
		const Int valW = tw( fixed( "bc.t.val", 12, TRUE, L"0000 FPS" ) );
		const Int barX = x0 + nameW, barMax = x1 - valW - S( 20 ) - barX;
		for( Int i = 0; i < GX_BENCH_SHOTS; ++i )
		{
			const wchar_t *nm = kNames[ i ];
			put( txt( "bc.sn", i, SHOT, TRUE, 0, [nm]() { return UnicodeString( nm ); } ), x0, y + ( rowH - th( SHOT ) ) / 2,
				withAlpha( label(), k ) );
			const double sf = v.shotFps[ i ];
			if( sf > 0.0 )
			{
				const Int bw = best > 0.0 ? max( S( 4 ), (Int)( barMax * ( sf / best ) + 0.5 ) ) : 0;
				const Int bh = max( 2, S( 4 ) );
				fill( barX, y + ( rowH - bh ) / 2, bw, bh, withAlpha( steel(), k ) );
				putR( txt( "bc.sv", i, 12, TRUE, (long long)( sf + 0.5 ), [sf]() {
					UnicodeString u;
					u.format( L"%d FPS", (Int)( sf + 0.5 ) );
					return u;
				} ), x1, y + ( rowH - th( 12 ) ) / 2, withAlpha( fpsColor( sf ), k ) );
			}
			else
				putR( fixed( "bc.nr", 10, TRUE, L"NOT REACHED" ), x1, y + ( rowH - th( 10 ) ) / 2, withAlpha( dim(), k ) );
			y += rowH + rowGap;
		}
		y -= rowGap;
	}
	y += gBlock;

	// The way back.
	const Int left = v.secondsLeft < 1 ? 1 : v.secondsLeft;
	put( txt( "bc.back", 0, FOOT, TRUE, left, [left]() {
		UnicodeString u;
		u.format( L"RETURNING TO THE LAUNCHER IN %d", left );
		return u;
	} ), x0, y + ( hKey - th( FOOT ) ) / 2, withAlpha( dim(), k ) );
	DisplayString *now = fixed( "bc.now", FOOT, TRUE, L"RETURN NOW" );
	const Int nowX = x1 - tw( now );
	put( now, nowX, y + ( hKey - th( FOOT ) ) / 2, withAlpha( dim(), k ) );
	DisplayString *esc = fixed( "bx.esc", 9, TRUE, L"ESC" );
	keyCap( "bx.esc", L"ESC", nowX - S( 8 ) - ( tw( esc ) + S( 12 ) ), y, hKey, k );
}

} // namespace GXBenchHud

/// InGameUI::postWindowDraw, before the hidden-HUD return. Nothing unless the launcher's benchmark is on screen.
static void gxBenchmarkHudDraw()
{
	const GXBenchHudView *v = gxBenchmarkHudView();
	if( v == nullptr || !v->on || TheDisplay == nullptr )
		return;
	const long long t0 = gxPerfMonoNs();
	GXSpecHud::updateScale();
	if( v->phase == GXBenchHudView::CARD )
		GXBenchHud::drawCard( *v );
	else
		GXBenchHud::drawReadout( *v );
	gxBenchmarkHudCost( gxPerfMonoNs() - t0 );
}
