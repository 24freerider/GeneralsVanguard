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

// FILE: GXArenaPack.h ////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 AN ARENA IN ONE FILE (HANDOFF/MULTIPLAYER.md): a skirmish's arena on a real
// place, kept beside the map it is the world of: <name>/<name>.map and <name>.gxa in the player's own maps. The world
// server writes it (worldserver/arenapack.py: the format); from then on the arena plays without one, on any system.
// All reading and writing goes through TheFileSystem. A file may have come from another player: nothing in it is believed.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"
#include "GameClient/GXWorldStream.h"	// GXArenaPoint

#include <string>
#include <vector>

struct GXArenaHead
{
	UnsignedInt generator = 0;						///< the version of the world it was made by (chunkgen.py, GEN_VERSION)
	double lat = 0.0, lon = 0.0;
	UnicodeString place;									///< "Poltar, District of Poltar, ..., Slovakia"
	AsciiString name;											///< the map's: its folder and its file
	Int window = 0, cx0 = 0, cy0 = 0;			///< the arena's: chunks a side; its first chunk
	Int margin = 0;												///< chunks of the real world round it on each side: all in the file, out of play
	Int side() const { return window + 2 * margin; }	///< the map's: chunks a side
	std::vector<GXArenaPoint> starts, docks;	///< map units from the arena's corner
	std::string opened;										///< OPENED's body, as the world server sends it (GXWorldStream::takeSession)
};

class GXArenaPack
{
public:
	/// The arena's file of a map: "x/x.map" -> "x/x.gxa"
	static AsciiString besideMap(const AsciiString &mapPath);
	/// Only what it is - a few KB read, nothing checked against the rest. FALSE: no arena's file
	static Bool readHead(const AsciiString &path, GXArenaHead *head);

	Bool readFile(const AsciiString &path);										///< all of it, its checksum and every size checked; FALSE: why()
	Bool readBytes(const unsigned char *data, size_t size);
	const UnicodeString &why() const { return m_why; }
	const GXArenaHead &head() const { return m_head; }
	Int chunkCount() const { return m_head.side() * m_head.side(); }	///< rows from the south
	/// A chunk as the world server would send it (chunkgen.py's payload; a road's ribbon is its middle line twice). Any thread
	std::string chunk(Int index) const;

	/// A whole file's bytes into the player's maps: <name>/<name>.gxa, map.ini, <name>.tga and, last, <name>.map
	Bool store(const unsigned char *data, size_t size, AsciiString *mapPath);

private:
	enum Section { HEAD, SIZE, CHDR, HGTS, GRND, ROAD, LINE, OBJS, WATR, MAPF, MINI, PICT, SECTIONS };
	struct Part { size_t head, headBytes, road, roads, point, points, object, objects, water, waterBytes; };
	Bool fail(const WideChar *why) { m_why = UnicodeString(why); return FALSE; }
	void heights(Int index, UnsignedInt *bits, size_t stride) const;
	Bool plainNumbers() const;

	std::string m_s[SECTIONS];
	std::vector<Part> m_parts;
	std::vector<UnsignedInt> m_line;			///< the roads' points, x y z each, as the bits of the numbers
	GXArenaHead m_head;
	Int m_n = 0;													///< cells a side of a chunk
	UnicodeString m_why;
};
