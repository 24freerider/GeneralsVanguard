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

// GeneralsX: The pure half of the Communicator panel (WOLBuddyOverlay in gx mode), tested by
// scripts/test/friends-panel-model-test.cpp. a friends list that shows offline friends too and "can move
// around". GameClient only, so nothing here is in the SimID digest.
//
//   PLACE   the panel's spot is saved as a share (1/10000) of the FREE screen on each axis, not in pixels: whatever the
//           resolution next time - 4:3, 16:9, ultrawide, the iPad - the panel is on screen, and flush right stays flush
//           right. 1/10000 and not 1/1000 so a drag round-trips to the pixel on any screen up to 10000 px.
//   STATUS  what a friend is doing, from the relay-wide list (GXPLST, by the friend's handle) when there is one, else from
//           GXSEEN's connected-or-not. Missing from a WHOLE list is offline; missing from a cut one proves nothing.
//   PREFS   FriendsPanelX / FriendsPanelY / FriendsPanelOpen in <userdata>/GXHud.ini - NOT Options.ini, whose keys sit
//           in the SimID digest (GXSpectatorHud.h). Read and merged with that header's helpers, so the HUD's keys, the
//           launcher's and comments are kept byte for byte.
#pragma once

#include <string>
#include "GameClient/GXSpectatorHud.h"

namespace GXFriendsPanel
{
enum { SHARE_MAX = 10000 };

inline int clampShare( int share )
{
	return share < 0 ? 0 : (share > SHARE_MAX ? SHARE_MAX : share);
}

/// The pixel the panel's edge goes to on an axis `screen` long, for a panel `size` long. Never off screen; a panel
/// bigger than the screen sits at 0, which keeps its title bar - the drag handle - reachable.
inline int placeFromShare( int share, int screen, int size )
{
	const long long freeSpace = (long long)screen - size;
	if (freeSpace <= 0)
		return 0;
	return (int)((freeSpace * clampShare( share ) + SHARE_MAX / 2) / SHARE_MAX);
}

/// The share a panel edge at `px` saves as. The inverse of placeFromShare, to the pixel.
inline int shareFromPlace( int px, int screen, int size )
{
	const long long freeSpace = (long long)screen - size;
	if (freeSpace <= 0 || px <= 0)
		return 0;
	if (px >= freeSpace)
		return SHARE_MAX;
	return clampShare( (int)(((long long)px * SHARE_MAX + freeSpace / 2) / freeSpace) );
}

/// In the order the panel lists them (rankOf): lobby, room, match, online (GXSEEN only), away, checking, offline.
enum Status { ST_LOBBY, ST_ROOM, ST_MATCH, ST_ONLINE, ST_AWAY, ST_UNKNOWN, ST_OFFLINE };

/// `haveList`: a current relay-wide list (GXLobbyPresence::hasPresenceList). `listWhole`: it named everybody the relay found
/// (total == count; the relay sends at most 128). `handleKnown`: a handle is kept with this friend, so they CAN be looked up in
/// it - one added by code alone has none, and is found nowhere (friends-panel). `state`: the friend's state letter
/// in it, '\0' when their handle is not in it. `seen`: GXSEEN's answer, 1 connected / 0 not / -1 not known (relayPresenceFor).
inline Status statusOf( bool haveList, bool listWhole, bool handleKnown, char state, int seen )
{
	haveList = haveList && handleKnown;		// a list we cannot look the friend up in says nothing about them
	if (haveList && state != '\0')
	{
		switch (state)
		{
			case 'l': return ST_LOBBY;
			case 'g': return ST_ROOM;
			case 'p': return ST_MATCH;
			case 'a': return ST_AWAY;
			default:  return ST_ONLINE;		// a state a newer relay added is still somebody connected
		}
	}
	if (seen == 1)
		return ST_ONLINE;
	if (seen == 0)
		return ST_OFFLINE;
	// Not known to GXSEEN - it asks about 16 friends at most, so friend 17 on is never known there. A whole list that does
	// not have them is the answer: every signed-in player online has a handle in it (0.9.93 requires sign-in and a client
	// that knows GXSOD), so missing means offline.
	return (haveList && listWhole) ? ST_OFFLINE : ST_UNKNOWN;
}

inline bool isOnline( Status s )
{
	return s != ST_OFFLINE && s != ST_UNKNOWN;
}

inline int rankOf( Status s )
{
	return (int)s;
}

struct Prefs
{
	bool placed;	///< both shares were read; otherwise the panel opens where its layout puts it
	int x;			///< 0..SHARE_MAX
	int y;
	bool open;		///< open when the player last left an Online screen with it open
	Prefs() : placed( false ), x( 0 ), y( 0 ), open( false ) {}
};

inline Prefs parsePrefs( const std::string &iniText )
{
	using namespace GXSpectatorHud;
	Prefs p;
	bool haveX = false, haveY = false;
	size_t pos = 0;
	while (pos < iniText.size())
	{
		size_t nl = iniText.find( '\n', pos );
		if (nl == std::string::npos)
			nl = iniText.size();
		std::string key, value;
		if (splitLine( iniText.substr( pos, nl - pos ), key, value ))
		{
			const int unset = -2147483647 - 1;
			if (equalsNoCase( key, "FriendsPanelX" ))
			{
				const int v = parseIntOr( value, unset );
				haveX = v != unset;
				if (haveX)
					p.x = clampShare( v );
			}
			else if (equalsNoCase( key, "FriendsPanelY" ))
			{
				const int v = parseIntOr( value, unset );
				haveY = v != unset;
				if (haveY)
					p.y = clampShare( v );
			}
			else if (equalsNoCase( key, "FriendsPanelOpen" ))
				p.open = parseIntOr( value, 0 ) != 0;
		}
		pos = nl + 1;
	}
	p.placed = haveX && haveY;
	return p;
}

/// `p.placed` false writes the open state only, so closing the panel never forgets where it was.
inline std::string writePrefs( const std::string &iniText, const Prefs &p )
{
	using namespace GXSpectatorHud;
	std::string out = mergeSetting( iniText, "FriendsPanelOpen", p.open ? "1" : "0" );
	if (p.placed)
	{
		out = mergeSetting( out, "FriendsPanelX", std::to_string( clampShare( p.x ) ) );
		out = mergeSetting( out, "FriendsPanelY", std::to_string( clampShare( p.y ) ) );
	}
	return out;
}

/// The file's three keys. `*unreadable`: it exists and could not be read - the caller must then save nothing at all this
/// session, because what it would write is the defaults, over a file that may hold the player's settings.
inline Prefs loadPrefs( const char *path, bool *unreadable, std::string *why )
{
	using namespace GXSpectatorHud;
	std::string text;
	int err = 0;
	*unreadable = readWholeFile( path, text, &err ) == FILE_UNREADABLE;
	if (*unreadable)
	{
		*why = unreadableNote( path, err, "the Communicator opens where its layout puts it, and its place is not saved." );
		return Prefs();
	}
	return parsePrefs( text );
}

/// Merge the three keys into the file as it is NOW and swap it in (GXReplaceFile.h), as SettingsFile::save does for the
/// HUD's keys - so neither writer drops the other's lines. FALSE, with the reason, when nothing was written.
inline bool savePrefs( const char *path, const Prefs &p, std::string *why )
{
	using namespace GXSpectatorHud;
	std::string text;
	int err = 0;
	if (readWholeFile( path, text, &err ) == FILE_UNREADABLE)
	{
		*why = unreadableNote( path, err, "the Communicator's place is not saved." );
		return false;
	}
	const std::string out = writePrefs( text, p );
	std::string tmp;
	FILE *f = gxCreateTempFor( path, tmp );
	if (f == nullptr)
	{
		*why = std::string( "cannot make a temp file beside " ) + path + " (" + strerror( errno ) + "): the Communicator's place is not saved.";
		return false;
	}
	if (fwrite( out.data(), 1, out.size(), f ) != out.size())
	{
		fclose( f );
		remove( tmp.c_str() );
		*why = "cannot write " + tmp + ": the Communicator's place is not saved.";
		return false;
	}
	if (!gxCommitAndReplace( f, tmp.c_str(), path ))
	{
		*why = std::string( "cannot replace " ) + path + ": the Communicator's place is not saved.";
		return false;
	}
	return true;
}
}
