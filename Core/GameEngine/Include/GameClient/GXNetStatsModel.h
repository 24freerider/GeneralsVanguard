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

// GeneralsX @feature The net stats panel's model: settings, formatting, colour bands, the 10 s count window, the ping
// graph and the panel layout. Pure arithmetic and std::string, so scripts/test/net-stats-hud-test.cpp runs it with no
// engine. The drawing half is GeneralsMD/Code/GameEngine/Source/GameClient/GXNetStatsHud.inl.
//
// What the panel shows and where each value comes from:
//   Ping       NetworkInterface::getDisplayLatencyMs - this peer's round trip to the host; on the host, its worst leg.
//   KB/s       get{Incoming,Outgoing}BytesPerSecond - the transport's own average over its last 29 whole seconds.
//   Packets/s  get{Incoming,Outgoing}PacketsPerSecond - same window.
//   Resent     TheGxNetRetries over the last 10 s: orders sent again because no ack came back in time.
//   Dropped    TheGxNetRecvDrops over the last 10 s: datagrams this PC read with no free buffer slot.
// There is no packet-loss percentage: nothing on the wire carries a sequence number to measure one with.

#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

#include "GameClient/GXSpectatorHud.h"	// splitLine, parseIntOr, equalsNoCase, readWholeFile

namespace GXNetStats
{

enum Corner { CORNER_TOP_LEFT = 0, CORNER_TOP_RIGHT, CORNER_LEFT, CORNER_RIGHT, CORNER_COUNT };

enum
{
	TEXT_SIZE_MIN = 6,
	TEXT_SIZE_MAX = 16,
	TEXT_SIZE_DEFAULT = 8,
	OPACITY_MIN = 0,
	OPACITY_MAX = 100,
	OPACITY_DEFAULT = 50,
	FOLLOW = -1,		///< key absent: the row follows the readout preference it replaces
};

/// Rows in draw order. PERF (fps [cap] and tps) and CLOCK replace today's readouts, so they follow those preferences
/// until the player sets them.
enum Row { ROW_PING, ROW_TRAFFIC, ROW_PACKETS, ROW_LOSS, ROW_GRAPH, ROW_PERF, ROW_CLOCK, ROW_COUNT };

inline const char *rowKey( int row )
{
	static const char *const keys[ROW_COUNT] = {
		"NetStatsShowPing", "NetStatsShowTraffic", "NetStatsShowPackets", "NetStatsShowLoss",
		"NetStatsShowGraph", "NetStatsShowPerf", "NetStatsShowClock" };
	return (row >= 0 && row < ROW_COUNT) ? keys[row] : "";
}

inline int rowDefault( int row ) { return (row == ROW_PERF || row == ROW_CLOCK) ? FOLLOW : 1; }

inline int clampInt( int v, int lo, int hi ) { return v < lo ? lo : (v > hi ? hi : v); }

struct Settings
{
	bool on;
	int corner;
	int textSize;
	int opacity;
	int show[ROW_COUNT];	///< 0, 1 or FOLLOW

	Settings() : on( true ), corner( CORNER_TOP_LEFT ), textSize( TEXT_SIZE_DEFAULT ), opacity( OPACITY_DEFAULT )
	{
		for (int i = 0; i < ROW_COUNT; ++i)
			show[i] = rowDefault( i );
	}
};

/// GXHud.ini text -> settings, by the same rules as every other key in that file: case-blind key, '=' required,
/// strtol value ("no digits" keeps the default), last line wins, ';' and '#' comment lines.
inline Settings parseSettings( const std::string &iniText )
{
	using GXSpectatorHud::equalsNoCase;
	using GXSpectatorHud::parseIntOr;
	Settings s;
	// A UTF-8 byte order mark before the first key is not part of it (gxio strips it too).
	size_t pos = iniText.compare( 0, 3, "\xEF\xBB\xBF" ) == 0 ? 3 : 0;
	while (pos < iniText.size())
	{
		size_t nl = iniText.find( '\n', pos );
		if (nl == std::string::npos)
			nl = iniText.size();
		std::string key, value;
		if (GXSpectatorHud::splitLine( iniText.substr( pos, nl - pos ), key, value ))
		{
			if (equalsNoCase( key, "NetStats" ))
				s.on = parseIntOr( value, s.on ? 1 : 0 ) != 0;
			else if (equalsNoCase( key, "NetStatsCorner" ))
			{
				const int c = parseIntOr( value, s.corner );
				if (c >= 0 && c < CORNER_COUNT)
					s.corner = c;
			}
			else if (equalsNoCase( key, "NetStatsTextSize" ))
				s.textSize = clampInt( parseIntOr( value, s.textSize ), TEXT_SIZE_MIN, TEXT_SIZE_MAX );
			else if (equalsNoCase( key, "NetStatsOpacity" ))
				s.opacity = clampInt( parseIntOr( value, s.opacity ), OPACITY_MIN, OPACITY_MAX );
			else
				for (int i = 0; i < ROW_COUNT; ++i)
					if (equalsNoCase( key, rowKey( i ) ))
					{
						char *end = nullptr;
						const long v = std::strtol( value.c_str(), &end, 10 );
						if (end != value.c_str())
							s.show[i] = v != 0 ? 1 : 0;
					}
		}
		pos = nl + 1;
	}
	return s;
}

/// Is @p row drawn? @p followPref is the old readout's preference for PERF (fps size > 0) or CLOCK (clock size > 0).
inline bool rowShown( const Settings &s, int row, bool followPref )
{
	if (row < 0 || row >= ROW_COUNT)
		return false;
	return s.show[row] == FOLLOW ? followPref : s.show[row] != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Colour bands - the Tab boards' (GXSpectatorHud.h pingClass / fpsClass), so one figure wears one colour on every surface:
// NORMAL green, WARN amber, BAD red.
// A figure with no band
// (the data rates, the clock, a missing value) stays in the ink.
// ---------------------------------------------------------------------------------------------------------------------
enum Band { BAND_NORMAL, BAND_WARN, BAND_BAD };

/// Ping: under 100 ms good, to 150 warning, past 150 bad.
inline Band pingBand( unsigned ms ) { return ms < 100u ? BAND_NORMAL : (ms <= 150u ? BAND_WARN : BAND_BAD); }
/// Render rate: above 54 good, 25 and up warning, below 25 bad.
inline Band fpsBand( unsigned fps ) { return fps > 54u ? BAND_NORMAL : (fps >= 25u ? BAND_WARN : BAND_BAD); }
/// Dropped / resent over the 10 s window: none = neutral; some = warning; some AND the last second added to them (@p rising,
/// the raw counter moved since the previous publish) = bad. So a burst a few seconds ago reads amber while it drains out of
/// the window, and a loss that is still going on reads red.
inline Band lossBand( unsigned n, bool rising ) { return n == 0u ? BAND_NORMAL : (rising ? BAND_BAD : BAND_WARN); }
/// Logic rate against the tick rate: 90% and up good, 75% and up warning, under that bad (the whole-run TPS rule's cuts:
/// 54 / 45 at 60 Hz).
inline Band tpsBand( unsigned tps, unsigned nominal )
{
	const unsigned pct = nominal > 0u ? (tps * 100u) / nominal : 0u;
	return pct >= 90u ? BAND_NORMAL : (pct >= 75u ? BAND_WARN : BAND_BAD);
}

// ---------------------------------------------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------------------------------------------

/// "3.86 KB/s" (1 KB = 1024 bytes): two decimals under 10, one under 100, none above. Negative = no figure.
inline void formatKBps( char *buf, size_t n, double bytesPerSecond )
{
	if (bytesPerSecond < 0.0)
	{
		snprintf( buf, n, "-- KB/s" );
		return;
	}
	const double kb = bytesPerSecond / 1024.0;
	if (kb < 9.995)
		snprintf( buf, n, "%.2f KB/s", kb );
	else if (kb < 99.95)
		snprintf( buf, n, "%.1f KB/s", kb );
	else
		snprintf( buf, n, "%.0f KB/s", kb );
}

inline void formatPackets( char *buf, size_t n, double packetsPerSecond )
{
	if (packetsPerSecond < 0.0)
		snprintf( buf, n, "-- Packets/s" );
	else
		snprintf( buf, n, "%u Packets/s", (unsigned)(packetsPerSecond + 0.5) );
}

/// The widest strings a column normally needs; the column is sized to these once per font so the panel keeps its width
/// while the numbers move.
inline const char *columnTemplate( int i )
{
	static const char *const t[] = { "00.00 KB/s", "000 Packets/s", "00 Resent", "00 Dropped" };
	return (i >= 0 && i < 4) ? t[i] : "";
}
enum { COLUMN_TEMPLATES = 4 };

// ---------------------------------------------------------------------------------------------------------------------
// A count over the last 10 whole seconds, from a free-running process counter - the window today's resend readout
// uses. Nothing is reported until the first second closes, and a gap of 2 s or more (the panel was not drawn) starts
// again, so a count left over from the lobby or a previous match never appears as this match's.
// ---------------------------------------------------------------------------------------------------------------------
struct CountWindow
{
	enum { BUCKETS = 10, BUCKET_MS = 1000, STALE_MS = 2000 };
	unsigned buckets[BUCKETS];
	int index;
	int filled;
	unsigned bucketStartMs;
	unsigned lastTotal;
	unsigned lastSampleMs;
	bool primed;

	CountWindow() { reset(); }
	void reset()
	{
		for (int i = 0; i < BUCKETS; ++i)
			buckets[i] = 0u;
		index = 0;
		filled = 0;
		bucketStartMs = 0u;
		lastTotal = 0u;
		lastSampleMs = 0u;
		primed = false;
	}
	void sample( unsigned total, unsigned nowMs )
	{
		if (!primed || (nowMs - lastSampleMs) >= (unsigned)STALE_MS)
		{
			reset();
			primed = true;
			bucketStartMs = nowMs;
			lastTotal = total;
		}
		lastSampleMs = nowMs;
		buckets[index] += total - lastTotal;
		lastTotal = total;
		while ((nowMs - bucketStartMs) >= (unsigned)BUCKET_MS)
		{
			bucketStartMs += BUCKET_MS;
			index = (index + 1) % BUCKETS;
			buckets[index] = 0u;
			if (filled < BUCKETS)
				++filled;
		}
	}
	bool ready() const { return filled > 0; }
	unsigned sum() const
	{
		unsigned s = 0u;
		for (int i = 0; i < BUCKETS; ++i)
			s += buckets[i];
		return s;
	}
};

// ---------------------------------------------------------------------------------------------------------------------
// The graph: one ping sample per second, the last 60. A second in which a resend or a drop happened is marked under it.
// ---------------------------------------------------------------------------------------------------------------------
struct PingGraph
{
	enum { SAMPLES = 60, NO_SAMPLE = -1 };
	int ms[SAMPLES];
	bool mark[SAMPLES];
	int head;	///< next slot to write
	int count;

	PingGraph() { reset(); }
	void reset()
	{
		for (int i = 0; i < SAMPLES; ++i)
		{
			ms[i] = NO_SAMPLE;
			mark[i] = false;
		}
		head = 0;
		count = 0;
	}
	void push( int pingMs, bool marked )
	{
		ms[head] = pingMs < 0 ? NO_SAMPLE : pingMs;
		mark[head] = marked;
		head = (head + 1) % SAMPLES;
		if (count < SAMPLES)
			++count;
	}
	/// i = 0 is the oldest sample held.
	int at( int i ) const { return ms[(head - count + i + SAMPLES * 2) % SAMPLES]; }
	bool markAt( int i ) const { return mark[(head - count + i + SAMPLES * 2) % SAMPLES]; }
	/// The value at the top edge: 100 ms, or the peak plus a quarter rounded up to 50 ms, so the line never touches the
	/// top and a steady 40 ms reads as low rather than as a full-height bar.
	int scaleTop() const
	{
		int peak = 0;
		for (int i = 0; i < count; ++i)
			if (at( i ) > peak)
				peak = at( i );
		int top = peak + peak / 4;
		top = ((top + 49) / 50) * 50;
		return top < 100 ? 100 : top;
	}
};

/// Pixel row of @p ms in a graph @p h pixels high whose top row is @p y0; one pixel kept clear at each edge.
inline int graphY( int y0, int h, int ms, int top )
{
	if (h < 3 || top <= 0)
		return y0 + h - 1;
	const int v = ms < 0 ? 0 : (ms > top ? top : ms);
	return y0 + (h - 2) - (v * (h - 3)) / top;
}

// ---------------------------------------------------------------------------------------------------------------------
// Layout, derived from the font's line height so every text size keeps the same proportions.
// ---------------------------------------------------------------------------------------------------------------------
struct Metrics
{
	int lineH;		///< font height
	int colTextW;	///< widest column string (templates and current values)
	int pingW;		///< the ping row's text width
	int perfW;		///< the footer's left text (fps [cap] tps)
	int clockW;		///< the footer's clock
};

/// Which parts are drawn. Offline (no network game) leaves only the footer.
struct Parts
{
	bool ping, traffic, packets, loss, graph, perf, clock;
};

inline Parts partsFor( const Settings &s, bool online, bool perfPref, bool clockPref )
{
	Parts p;
	// ZeroHourEarth 27/11/2026: no "Offline" row outside a network game (World Exploration, a skirmish): players read it as
	// a broken login. The footer (fps / tps, the clock) stays.
	p.ping = online && rowShown( s, ROW_PING, true );
	p.traffic = online && rowShown( s, ROW_TRAFFIC, true );
	p.packets = online && rowShown( s, ROW_PACKETS, true );
	p.loss = online && rowShown( s, ROW_LOSS, true );
	p.graph = online && rowShown( s, ROW_GRAPH, true );
	p.perf = rowShown( s, ROW_PERF, perfPref );
	p.clock = rowShown( s, ROW_CLOCK, clockPref );
	return p;
}

struct Layout
{
	int x, y, w, h;
	int padX, padY;
	int iconSize;
	int colGap;
	int colX[2];		///< left edge of each column's icon (0 = download, 1 = upload)
	int textX[2];		///< left edge of each column's text
	int pingY;			///< -1 = no ping row
	int rowY[3];		///< traffic, packets, loss; -1 = row off
	int graphX, graphY, graphW, graphH;	///< graphH 0 = no graph
	int footY;			///< -1 = no footer
	bool any;			///< false = nothing to draw
};

/// The panel's size and inner offsets, relative to its own top-left; place() then moves it on screen.
inline Layout measure( const Parts &p, const Metrics &m )
{
	Layout L;
	const int lh = m.lineH > 0 ? m.lineH : 1;
	L.padX = lh * 6 / 10 < 4 ? 4 : lh * 6 / 10;
	L.padY = lh * 35 / 100 < 3 ? 3 : lh * 35 / 100;
	L.iconSize = lh - 2 < 7 ? 7 : lh - 2;
	L.colGap = lh;
	L.x = L.y = 0;
	L.pingY = -1;
	L.rowY[0] = L.rowY[1] = L.rowY[2] = -1;
	L.graphX = L.graphY = L.graphW = L.graphH = 0;
	L.footY = -1;

	const bool cols = p.traffic || p.packets || p.loss;
	const int iconGap = lh / 3;
	const int colW = L.iconSize + iconGap + m.colTextW;
	int contentW = 0;
	if (cols)
		contentW = colW * 2 + L.colGap;
	if (p.ping && m.pingW > contentW)
		contentW = m.pingW;
	const int footW = (p.perf ? m.perfW : 0) + (p.perf && p.clock ? lh : 0) + (p.clock ? m.clockW : 0);
	if ((p.perf || p.clock) && footW > contentW)
		contentW = footW;
	if (p.graph && contentW < lh * 8)
		contentW = lh * 8;

	int y = L.padY;
	if (p.ping)
	{
		L.pingY = y;
		y += lh;
	}
	L.colX[0] = L.padX;
	L.colX[1] = L.padX + colW + L.colGap;
	L.textX[0] = L.colX[0] + L.iconSize + iconGap;
	L.textX[1] = L.colX[1] + L.iconSize + iconGap;
	if (cols)
	{
		if (p.ping)
			y += lh / 8;
		const bool on[3] = { p.traffic, p.packets, p.loss };
		for (int i = 0; i < 3; ++i)
			if (on[i])
			{
				L.rowY[i] = y;
				y += lh;
			}
	}
	if (p.graph)
	{
		y += lh / 4;
		L.graphX = L.padX;
		L.graphY = y;
		L.graphW = contentW;
		L.graphH = lh + lh / 3;
		y += L.graphH;
	}
	if (p.perf || p.clock)
	{
		if (y > L.padY)
			y += lh / 5;
		L.footY = y;
		y += lh;
	}
	L.any = y > L.padY;
	L.w = contentW + L.padX * 2;
	L.h = y + L.padY;
	return L;
}

/// Move a measured panel to its corner. Top corners sit at the HUD anchor's inset; the top-right one also clears
/// @p topRightClear (the bottom of the game clock and of the Debug button, 0 = nothing there). The side positions are
/// centred vertically. The panel is always kept on the display.
inline void place( Layout &L, int corner, int dispW, int dispH, int anchorX, int anchorY, int topRightClear, int gap )
{
	int x = anchorX, y = anchorY;
	switch (corner)
	{
		case CORNER_TOP_RIGHT:
			x = dispW - anchorX - L.w;
			if (topRightClear > 0 && topRightClear + gap > y)
				y = topRightClear + gap;
			break;
		case CORNER_LEFT:
			y = (dispH - L.h) / 2;
			break;
		case CORNER_RIGHT:
			x = dispW - anchorX - L.w;
			y = (dispH - L.h) / 2;
			break;
		default:
			break;
	}
	if (x > dispW - L.w)
		x = dispW - L.w;
	if (y > dispH - L.h)
		y = dispH - L.h;
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	L.x = x;
	L.y = y;
}

/// Move a placed panel below the rectangle [x0,y0)-(x1,y1) when it would cover it (the superweapon countdowns on the right
/// edge), kept on the display. TRUE = it moved.
inline bool keepBelow( Layout &L, int x0, int y0, int x1, int y1, int gap, int dispH )
{
	if (!(x0 < L.x + L.w && x1 > L.x && y0 < L.y + L.h && y1 > L.y))
		return false;
	// Below it; with no room below, above it (clamping back up would put the panel on the very thing it keeps off);
	// with room for neither, kept on screen as low as it fits.
	if (y1 + gap + L.h <= dispH)
		L.y = y1 + gap;
	else if (y0 - gap - L.h >= 0)
		L.y = y0 - gap - L.h;
	else
		L.y = dispH - L.h > 0 ? dispH - L.h : 0;
	return true;
}

/// Does the placed panel overlap [x0,y0)-(x1,y1)? The open Tab board (its plate and the tab strip above it) must cover nothing of
/// the panel: while it would, the panel steps aside - drawn nowhere that frame, its rect still reported so the message list
/// does not jump (GXNetStatsHud.inl). It used to MOVE off the board instead; five review rounds (hud-ui-r1..r5) each found another
/// HUD element drawn after the panel that the moved panel could land on (PLAYERS bar, Debug button, caster minimap, FOCUS panel,
/// the board's tab strip, the player's radar and command bar, a dragged PLAYERS bar): the HUD layer publishes no footprints, so a
/// move cannot be made safe here. The moving version is in history at d77178dd7b.
inline bool covers( const Layout &L, int x0, int y0, int x1, int y1 ) { return x0 < L.x + L.w && x1 > L.x && y0 < L.y + L.h && y1 > L.y; }

/// A panel that would cover [x0,x1) x [y0,y1) stands to its left instead (never past the screen's left edge).
inline bool keepLeftOf( Layout &L, int x0, int y0, int x1, int y1, int gap )
{
	if (!(x0 < L.x + L.w && x1 > L.x && y0 < L.y + L.h && y1 > L.y))
		return false;
	L.x = x0 - gap - L.w > 0 ? x0 - gap - L.w : 0;
	return true;
}

} // namespace GXNetStats
