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

// GeneralsX: (desync-commander-1123) THE OUT-OF-SYNC REPORT, AS TEXT.
//
// wh1ter0se: "for next update we need to know (the server) who desynced and why". At a CRC mismatch the engine writes
// one of these (DesyncReport.cpp); the launcher rebuilds it from this grammar and sends it; the ingest Worker
// (tools/admin/ingest/desync.js) accepts exactly this grammar and nothing else. Plan: docs/superpowers/plans/
// 2026-11-23-desync-autosend.md. Privacy page section 4 says what it may hold - every line below is one of those things:
//
//   GXDESYNC1
//   build: GeneralsXZH <sha> <os> <arch>
//   simid: engine=X source=X data=X ordinal=X parse=X asset=X platform=X built=N      (X = 8 upper-case hex)
//   time: <unix seconds>
//   match: room=<relay room> start=<host's start nonce, 8 hex> roomid=<host's room id, 8 hex>
//   map: <map leaf, no folder, no .map> crc=X
//   setup: hash=X seed=N cash=N superweapons=N                                         (hash = gxStartSetupHash)
//   seat: slot=N kind=h|a|o team=N template=N color=N start=N                          (one per occupied slot, ascending)
//   frame: noticed=N split=N
//   lobby: archives_differ=0|1 math_differs=0|1
//   row: slot=N verdict=agrees|differs|split|none crc=X|-------- you=0|1 name=<token>  (the engine's mismatch dump, ascending)
//   archive: <data file leaf>                                                          (the mounted .big files, sorted)
//   end
//
// Never an address, a folder, chat or an account: names and leaves keep a narrow character set and any a.b.c.d inside one
// is blanked; the account the report belongs to goes in a private sidecar the launcher reads and never sends.
// Engine-free (C library only), so scripts/test/desync-file-test.cpp proves the bytes with no engine.

#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

enum
{
	GX_DESYNC_MAX_BYTES = 16384,
	GX_DESYNC_MAX_ROWS = 34,
	GX_DESYNC_MAX_SEATS = 34,
	GX_DESYNC_MAX_ARCHIVES = 64,
	GX_DESYNC_NAME_MAX = 32,
	GX_DESYNC_LEAF_MAX = 64,
	GX_DESYNC_ROOM_MAX = 31
};

enum GXDesyncWord { GXD_AGREES, GXD_DIFFERS, GXD_SPLIT, GXD_NONE };

/// The ONLY wire spelling of a row's verdict (the [DESYNC] stderr words are another matter and stay as they are).
inline const char *gxDesyncWord( GXDesyncWord w )
{
	switch( w )
	{
		case GXD_AGREES:  return "agrees";
		case GXD_DIFFERS: return "differs";
		case GXD_SPLIT:   return "split";
		default:          return "none";
	}
}

struct GXDesyncRow  { int slot1; GXDesyncWord verdict; bool reported; unsigned crc; bool you; const char *nameUtf8; };
struct GXDesyncSeat { int slot1; char kind; int team; int playerTemplate; int color; int start; };

struct GXDesyncFacts
{
	const char *build;
	unsigned engine, source, data, ordinal, parse, asset, platform, builtAt;
	unsigned long long unixTime;
	const char *room;			///< the relay room; nullptr or empty = not a relay match = no report
	unsigned startNonce, roomId;
	const char *mapPath;
	unsigned mapCrc;
	unsigned setupHash; int seed; unsigned cash; unsigned superweapons;
	const GXDesyncSeat *seats; int seatCount;
	int noticedFrame, splitFrame;
	bool lobbyArchivesDiffer, lobbyMathDiffers;
	const GXDesyncRow *rows; int rowCount;
	const char *const *archives; int archiveCount;
};

/// Blank every a.b.c.d (1-3 digits each, not part of a longer digit run) inside `s`, in place, one '_' per character.
inline void gxDesyncRedactIPv4( char *s )
{
	const size_t n = strlen( s );
	for( size_t i = 0; i < n; ++i )
	{
		if( s[i] < '0' || s[i] > '9' || ( i > 0 && s[i - 1] >= '0' && s[i - 1] <= '9' ) )
			continue;
		size_t j = i;
		int groups = 0;
		for( ; groups < 4; ++groups )
		{
			size_t d = 0;
			while( j < n && s[j] >= '0' && s[j] <= '9' && d < 4 )
				++j, ++d;
			if( d == 0 || d > 3 )
				break;
			if( groups < 3 )
			{
				if( j >= n || s[j] != '.' )
					break;
				++j;
			}
		}
		if( groups == 4 && ( j >= n || s[j] < '0' || s[j] > '9' ) )
		{
			for( size_t k = i; k < j; ++k )
				s[k] = '_';
			i = j - 1;
		}
	}
}

inline bool gxDesyncHex( char c ) { return ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ); }

/// On the RAW text, before any character becomes '_': an IPv6-looking run (hex groups joined by at least
/// two ':') and any run of 12 or more digits (an account id, a phone number) become '_', so no address or identifier
/// survives tokenising as hex groups or digits. `s` is modified in place.
inline void gxDesyncRedactRaw( char *s )
{
	const size_t n = strlen( s );
	for( size_t i = 0; i < n; )
	{
		size_t j = i, colons = 0;
		while( j < n && ( gxDesyncHex( s[j] ) || s[j] == ':' ) )
			colons += ( s[j++] == ':' ) ? 1 : 0;
		size_t digits = 0, k = i;
		while( k < n && s[k] >= '0' && s[k] <= '9' )
			++k, ++digits;
		if( colons >= 2 && j > i )
		{
			for( size_t m = i; m < j; ++m ) s[m] = '_';
			i = j;
		}
		else if( digits >= 12 )
		{
			for( size_t m = i; m < k; ++m ) s[m] = '_';
			i = k;
		}
		else
			++i;	// every position is a start: a digit run may follow a hex letter
	}
}

inline bool gxDesyncNameChar( char c )
{
	return ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ) || strchr( "._+()!-[]{}#$*=~", c ) != NULL;
}

inline bool gxDesyncLeafChar( char c )
{
	return ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ) || strchr( "._+()!-", c ) != NULL;
}

/// An in-game name as a token: allowed characters kept, anything else (UTF-8 bytes included) one '_', at most 32, addresses
/// blanked. An empty name is "-".
inline void gxDesyncNameToken( const char *utf8, char *out, size_t cap )
{
	char raw[128];
	snprintf( raw, sizeof( raw ), "%s", utf8 != NULL ? utf8 : "" );
	gxDesyncRedactRaw( raw );
	size_t o = 0;
	for( size_t i = 0; raw[i] != '\0' && o < GX_DESYNC_NAME_MAX && o + 1 < cap; ++i )
		out[o++] = gxDesyncNameChar( raw[i] ) ? raw[i] : '_';
	if( o == 0 && cap > 1 )
		out[o++] = '-';
	out[o] = '\0';
	gxDesyncRedactIPv4( out );
}

/// The leaf of a path (after the last '/', '\\' or ':'), `dropExt` removed when it ends the leaf (any case), allowed
/// characters kept, others '_', at most 64, addresses blanked. False when nothing is left.
inline bool gxDesyncLeafToken( const char *path, const char *dropExt, char *out, size_t cap )
{
	const char *leaf = path;
	for( const char *p = path; p != NULL && *p != '\0'; ++p )
		if( *p == '/' || *p == '\\' || *p == ':' )
			leaf = p + 1;
	size_t n = ( leaf != NULL ) ? strlen( leaf ) : 0;
	const size_t e = ( dropExt != NULL ) ? strlen( dropExt ) : 0;
	if( e > 0 && n > e )
	{
		bool same = true;
		for( size_t i = 0; i < e; ++i )
		{
			char a = leaf[n - e + i], b = dropExt[i];
			if( a >= 'A' && a <= 'Z' ) a = (char)( a - 'A' + 'a' );
			if( b >= 'A' && b <= 'Z' ) b = (char)( b - 'A' + 'a' );
			same = same && a == b;
		}
		if( same )
			n -= e;
	}
	char raw[GX_DESYNC_LEAF_MAX * 2 + 1];
	const size_t take = ( n < sizeof( raw ) - 1 ) ? n : sizeof( raw ) - 1;
	memcpy( raw, leaf, take );
	raw[take] = '\0';
	gxDesyncRedactRaw( raw );
	size_t o = 0;
	for( size_t i = 0; i < take && o < GX_DESYNC_LEAF_MAX && o + 1 < cap; ++i )
		out[o++] = gxDesyncLeafChar( raw[i] ) ? raw[i] : '_';
	out[o] = '\0';
	gxDesyncRedactIPv4( out );
	return o > 0;
}

/// A relay room name: [A-Za-z0-9._-]{1,31} (the relay's own room grammar), or not a room.
inline bool gxDesyncRoomOk( const char *room )
{
	if( room == NULL || room[0] == '\0' || strlen( room ) > GX_DESYNC_ROOM_MAX )
		return false;
	for( const char *p = room; *p != '\0'; ++p )
		if( !( ( *p >= 'a' && *p <= 'z' ) || ( *p >= 'A' && *p <= 'Z' ) || ( *p >= '0' && *p <= '9' ) || *p == '.' || *p == '_' || *p == '-' ) )
			return false;
	// A configured room name is the operator's text: one that holds an address or a long number is
	// not written at all rather than sent.
	char probe[GX_DESYNC_ROOM_MAX + 1];
	snprintf( probe, sizeof( probe ), "%s", room );
	gxDesyncRedactRaw( probe );
	gxDesyncRedactIPv4( probe );
	return strcmp( probe, room ) == 0;
}

/// The build words: [A-Za-z0-9 ._~-] only (the Worker checks the exact shape).
inline bool gxDesyncBuildOk( const char *b )
{
	if( b == NULL || b[0] == '\0' || strlen( b ) > 96 )
		return false;
	for( const char *p = b; *p != '\0'; ++p )
		if( !( ( *p >= 'A' && *p <= 'Z' ) || ( *p >= 'a' && *p <= 'z' ) || ( *p >= '0' && *p <= '9' ) || strchr( " ._~-", *p ) != NULL ) )
			return false;
	return true;
}

/// The report, or -1 with out[0] = '\0' - never a partial report. Rows and seats are written in ascending slot order
/// whatever order they come in (the window sorts dissenters first).
inline int gxDesyncCompose( const GXDesyncFacts &f, char *out, size_t cap )
{
	if( out == NULL || cap == 0 )
		return -1;
	out[0] = '\0';
	if( !gxDesyncRoomOk( f.room ) || !gxDesyncBuildOk( f.build ) || f.rowCount < 0 || f.rowCount > GX_DESYNC_MAX_ROWS
		|| f.seatCount < 0 || f.seatCount > GX_DESYNC_MAX_SEATS || f.archiveCount < 0 || f.archiveCount > GX_DESYNC_MAX_ARCHIVES
		|| ( f.rowCount > 0 && f.rows == NULL ) || ( f.seatCount > 0 && f.seats == NULL ) || ( f.archiveCount > 0 && f.archives == NULL ) )
		return -1;

	size_t at = 0;
	bool ok = true;
	char tok[96];
#define GXD_PUT( ... ) do { if( ok ) { const int w_ = snprintf( out + at, cap - at, __VA_ARGS__ ); \
	if( w_ < 0 || (size_t)w_ >= cap - at ) ok = false; else at += (size_t)w_; } } while( 0 )

	GXD_PUT( "GXDESYNC1\nbuild: %s\n", f.build );
	GXD_PUT( "simid: engine=%08X source=%08X data=%08X ordinal=%08X parse=%08X asset=%08X platform=%08X built=%u\n",
		f.engine, f.source, f.data, f.ordinal, f.parse, f.asset, f.platform, f.builtAt );
	GXD_PUT( "time: %llu\n", f.unixTime );
	GXD_PUT( "match: room=%s start=%08X roomid=%08X\n", f.room, f.startNonce, f.roomId );
	if( !gxDesyncLeafToken( f.mapPath, ".map", tok, sizeof( tok ) ) )
		strcpy( tok, "-" );
	GXD_PUT( "map: %s crc=%08X\n", tok, f.mapCrc );
	GXD_PUT( "setup: hash=%08X seed=%d cash=%u superweapons=%u\n", f.setupHash, f.seed, f.cash, f.superweapons );

	// Ascending slot order: a selection over the input, so it is never reordered in place.
	for( int last = -1, k = 0; k < f.seatCount; ++k )
	{
		int pick = -1;
		for( int i = 0; i < f.seatCount; ++i )
			if( f.seats[i].slot1 > last && ( pick < 0 || f.seats[i].slot1 < f.seats[pick].slot1 ) )
				pick = i;
		if( pick < 0 )
			break;
		const GXDesyncSeat &s = f.seats[pick];
		const char kind = ( s.kind == 'h' || s.kind == 'a' || s.kind == 'o' ) ? s.kind : '?';
		if( kind == '?' )
			ok = false;
		GXD_PUT( "seat: slot=%d kind=%c team=%d template=%d color=%d start=%d\n", s.slot1, kind, s.team, s.playerTemplate, s.color, s.start );
		last = s.slot1;
	}
	GXD_PUT( "frame: noticed=%d split=%d\n", f.noticedFrame, f.splitFrame );
	GXD_PUT( "lobby: archives_differ=%d math_differs=%d\n", f.lobbyArchivesDiffer ? 1 : 0, f.lobbyMathDiffers ? 1 : 0 );
	for( int last = -1, k = 0; k < f.rowCount; ++k )
	{
		int pick = -1;
		for( int i = 0; i < f.rowCount; ++i )
			if( f.rows[i].slot1 > last && ( pick < 0 || f.rows[i].slot1 < f.rows[pick].slot1 ) )
				pick = i;
		if( pick < 0 )
			break;
		const GXDesyncRow &r = f.rows[pick];
		gxDesyncNameToken( r.nameUtf8, tok, sizeof( tok ) );
		char crc[9];
		if( r.reported )
			snprintf( crc, sizeof( crc ), "%08X", r.crc );
		else
			strcpy( crc, "--------" );
		GXD_PUT( "row: slot=%d verdict=%s crc=%s you=%d name=%s\n", r.slot1, gxDesyncWord( r.verdict ), crc, r.you ? 1 : 0, tok );
		last = r.slot1;
	}
	for( int i = 0; i < f.archiveCount; ++i )
		if( gxDesyncLeafToken( f.archives[i], NULL, tok, sizeof( tok ) ) )
			GXD_PUT( "archive: %s\n", tok );
	GXD_PUT( "end\n" );
#undef GXD_PUT
	if( !ok )
	{
		out[0] = '\0';
		return -1;
	}
	return (int)at;
}
