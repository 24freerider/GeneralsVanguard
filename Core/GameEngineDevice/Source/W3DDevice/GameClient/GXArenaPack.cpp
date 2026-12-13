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

// FILE: GXArenaPack.cpp //////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 See GXArenaPack.h; the format: worldserver/arenapack.py.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXArenaPack.h"
#include "W3DDevice/GameClient/GXWorldStreamNet.h"

#include "Common/File.h"
#include "Common/FileSystem.h"
#include "GameClient/MapUtil.h"

#include <cstring>

namespace
{

const unsigned short kVersion = 2;
const size_t kMostRaw = 300u << 20;			// all of it unpacked: the biggest arena's is about 85 MB
const size_t kMostFile = 64u << 20;			// the biggest arena's is about 12 MB
const Int kMostMargin = 8;
const Int kMostStarts = 12;
const char *const kNames[] = { "HEAD", "SIZE", "CHDR", "HGTS", "GRND", "ROAD", "LINE", "OBJS", "WATR", "MAPF", "MINI", "PICT" };

/// Reads little-endian numbers and strings, never past the end
struct Bytes
{
	const unsigned char *p, *end;
	bool ok = true;
	Bytes(const unsigned char *data, size_t size) : p(data), end(data + size) {}
	template <typename T> T get()
	{
		T v = T();
		if ((size_t)(end - p) < sizeof(T)) { ok = false; p = end; return v; }
		memcpy(&v, p, sizeof(T));
		p += sizeof(T);
		return v;
	}
	std::string text(size_t n)
	{
		if ((size_t)(end - p) < n) { ok = false; p = end; return std::string(); }
		std::string s((const char *)p, n);
		p += n;
		return s;
	}
};

/// A number's bits: one a place in an arena may have - no NaN, nothing endless, nothing past 100 000 units
inline bool plain(UnsignedInt bits) { return (bits & 0x7FFFFFFFu) <= 0x47C35000u; }
inline bool plain(float v) { UnsignedInt bits; memcpy(&bits, &v, 4); return plain(bits); }

/// A name that is a folder's and a file's on every system, and goes nowhere but into the player's maps. No dots: the search of the
/// maps passes a folder with one by on Windows (Win32LocalFileSystem looks for "*.")
bool plainName(const std::string &s)
{
	if (s.size() < 7 || s.size() > 64 || s.compare(0, 6, "Earth ") != 0) return false;
	for (size_t i = 0; i < s.size(); ++i) {
		const char c = s[i];
		const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
		if (!letter && c != ' ' && c != '-') return false;
	}
	return s[s.size() - 1] != ' ';
}

bool parseHead(const std::string &raw, GXArenaHead *head)
{
	Bytes r((const unsigned char *)raw.data(), raw.size());
	head->generator = r.get<unsigned int>();
	r.get<unsigned int>();								// the skirmish's version
	head->lat = r.get<double>(); head->lon = r.get<double>();
	const std::wstring place = GXWorldUtf8ToWide(r.text(r.get<unsigned short>()));
	const std::string name = r.text(r.get<unsigned short>());
	head->place = UnicodeString(place.c_str());
	head->name = AsciiString(name.c_str());
	head->window = r.get<unsigned short>();
	head->cx0 = r.get<int>(); head->cy0 = r.get<int>();
	head->margin = r.get<unsigned char>();
	const Int n = r.get<unsigned char>();
	if (!r.ok || !plainName(name) || head->window < 3 || !(head->window & 1) || head->margin > kMostMargin || head->side() > 51 || n < 2 ||
			n > kMostStarts) return false;
	for (Int k = 0; k < 2; ++k) {
		std::vector<GXArenaPoint> &points = k == 0 ? head->starts : head->docks;
		points.clear();
		for (Int i = 0; i < n; ++i) {
			GXArenaPoint p;
			p.x = r.get<float>(); p.y = r.get<float>();
			points.push_back(p);
		}
	}
	head->opened = r.text(r.get<unsigned int>());
	return r.ok && head->opened.size() > 24;
}

Bool writeWhole(const AsciiString &path, const void *data, size_t size)
{
	File *f = TheFileSystem->openFile(path.str(), File::WRITE | File::CREATE | File::TRUNCATE | File::BINARY);
	if (f == nullptr) return FALSE;
	const Bool ok = f->write(data, (Int)size) == (Int)size;
	f->close();
	return ok;
}

/// gxMapTitleOf (MapUtil.h): an arena is listed by its place - "Poltar, 2.7 km (4)" - and its picture is of the arena alone
Bool titleOf(const AsciiString &mapPath, UnicodeString *title, Region3D *extent)
{
	const char *file = mapPath.str();
	for (const char *c = file; *c != '\0'; ++c) if (*c == '\\' || *c == '/') file = c + 1;
	if (!AsciiString(file).startsWithNoCase("Earth ")) return FALSE;		// (nobody else's maps are looked into)
	const AsciiString path = GXArenaPack::besideMap(mapPath);
	GXArenaHead head;
	if (path.isEmpty() || !TheFileSystem->doesFileExist(path.str()) || !GXArenaPack::readHead(path, &head)) return FALSE;
	unsigned short cells = 0;
	if (head.opened.size() >= 22) memcpy(&cells, head.opened.data() + 20, 2);
	extent->lo.x = extent->lo.y = (Real)(head.margin * cells) * 10.0f;
	extent->hi.x = extent->hi.y = (Real)((head.margin + head.window) * cells) * 10.0f;
	std::wstring name(head.place.str());
	const size_t comma = name.find(L',');
	if (comma != std::wstring::npos) name.resize(comma);
	title->format(L"%ls, %.1f km (%d)", name.c_str(), head.window * 0.16f, (Int)head.starts.size());
	return TRUE;
}

/// (before main: the maps are listed while the game starts, earlier than anything of the world's is made)
const bool s_titled = (gxMapTitleOf = &titleOf, true);

} // namespace

AsciiString GXArenaPack::besideMap(const AsciiString &mapPath)
{
	if (mapPath.getLength() < 5 || !mapPath.endsWithNoCase(".map")) return AsciiString::TheEmptyString;
	AsciiString path = mapPath;
	path.truncateBy(4);
	path.concat(".gxa");
	return path;
}

Bool GXArenaPack::readHead(const AsciiString &path, GXArenaHead *head)
{
	File *f = TheFileSystem->openFile(path.str(), File::READ | File::BINARY | File::STREAMING);
	if (f == nullptr) return FALSE;
	unsigned char start[24];
	std::string raw;
	Bool ok = f->read(start, sizeof(start)) == (Int)sizeof(start);
	if (ok) {
		Bytes r(start, sizeof(start));
		const std::string magic = r.text(4);
		const unsigned short version = r.get<unsigned short>();
		r.get<unsigned short>();
		r.get<unsigned int>();
		const std::string first = r.text(4);
		const unsigned int rawSize = r.get<unsigned int>(), packedSize = r.get<unsigned int>();
		ok = magic == "GXAR" && version == kVersion && first == kNames[HEAD] && rawSize > 0 && rawSize < (1u << 20) && packedSize > 0 &&
			packedSize < (1u << 20);
		if (ok) {
			std::vector<unsigned char> packed(packedSize);
			raw.resize(rawSize);
			ok = f->read(packed.data(), (Int)packedSize) == (Int)packedSize &&
				GXWorldInflate(packed.data(), packedSize, (unsigned char *)&raw[0], rawSize);
		}
	}
	f->close();
	return ok && parseHead(raw, head);
}

Bool GXArenaPack::readFile(const AsciiString &path)
{
	File *f = TheFileSystem->openFile(path.str(), File::READ | File::BINARY | File::STREAMING);
	if (f == nullptr) return fail(L"The arena's file could not be opened.");
	const Int size = f->size();
	std::vector<unsigned char> data;
	Bool ok = size > 12 && (size_t)size <= kMostFile;
	if (ok) {
		data.resize((size_t)size);
		ok = f->read(data.data(), size) == size;
	}
	f->close();
	if (!ok) return fail(L"The arena's file could not be read.");
	return readBytes(data.data(), data.size());
}

Bool GXArenaPack::readBytes(const unsigned char *data, size_t size)
{
	Bytes r(data, size);
	const std::string magic = r.text(4);
	const unsigned short version = r.get<unsigned short>(), count = r.get<unsigned short>();
	const unsigned int crc = r.get<unsigned int>();
	if (!r.ok || magic != "GXAR" || size > kMostFile) return fail(L"This is not an arena's file.");
	if (version != kVersion) return fail(L"The arena was saved by another version of the mod. Save it again.");
	if (GXWorldCrc32(r.p, (size_t)(r.end - r.p)) != crc) return fail(L"The arena's file is damaged. Save the arena again.");
	for (Int i = 0; i < SECTIONS; ++i) m_s[i].clear();
	size_t total = 0;
	for (unsigned short i = 0; i < count; ++i) {
		const std::string name = r.text(4);
		const unsigned int rawSize = r.get<unsigned int>(), packedSize = r.get<unsigned int>();
		total += rawSize;
		if (!r.ok || total > kMostRaw || (size_t)(r.end - r.p) < packedSize) return fail(L"The arena's file is damaged.");
		for (Int k = 0; k < SECTIONS; ++k) {
			if (name != kNames[k] || rawSize == 0) continue;
			m_s[k].resize(rawSize);
			if (!GXWorldInflate(r.p, packedSize, (unsigned char *)&m_s[k][0], rawSize)) return fail(L"The arena's file is damaged.");
		}
		r.p += packedSize;
	}
	if (!parseHead(m_s[HEAD], &m_head)) return fail(L"The arena's file is damaged.");

	// every size held against the others, once: chunk() only copies after this
	unsigned short cells = 0;
	memcpy(&cells, m_head.opened.data() + 20, 2);
	m_n = cells;
	const size_t chunks = (size_t)chunkCount(), n2 = (size_t)m_n * m_n;
	if (m_n < 8 || m_n > 256 || m_s[SIZE].size() != chunks * 20 || m_s[HGTS].size() != chunks * n2 * 4 || m_s[GRND].size() != chunks * n2 ||
			m_s[ROAD].size() % 12 != 0 || m_s[LINE].size() % 12 != 0 || m_s[OBJS].size() % 32 != 0)
		return fail(L"The arena's file is damaged.");
	m_parts.assign(chunks, Part());
	Bytes sizes((const unsigned char *)m_s[SIZE].data(), m_s[SIZE].size());
	Part at = Part();
	for (size_t i = 0; i < chunks; ++i) {
		Part &p = m_parts[i];
		p = at;
		p.headBytes = sizes.get<unsigned int>();
		p.roads = sizes.get<unsigned int>(); p.points = sizes.get<unsigned int>();
		p.objects = sizes.get<unsigned int>(); p.waterBytes = sizes.get<unsigned int>();
		at.head += p.headBytes; at.road += p.roads; at.point += p.points; at.object += p.objects; at.water += p.waterBytes;
		// (its own counts of its roads' points: what parseChunk goes by)
		if (p.headBytes < 24 || at.head > m_s[CHDR].size() || at.road * 12 > m_s[ROAD].size()) return fail(L"The arena's file is damaged.");
		size_t points = 0;
		for (size_t k = 0; k < p.roads; ++k) {
			unsigned int more = 0, width = 0;
			memcpy(&width, m_s[ROAD].data() + (p.road + k) * 12 + 4, 4);
			memcpy(&more, m_s[ROAD].data() + (p.road + k) * 12 + 8, 4);
			if (!plain(width)) return fail(L"The arena's file is damaged.");
			points += more;
		}
		if (points != p.points) return fail(L"The arena's file is damaged.");
	}
	if (at.head != m_s[CHDR].size() || at.road * 12 != m_s[ROAD].size() || at.point * 12 != m_s[LINE].size() ||
			at.object * 32 != m_s[OBJS].size() || at.water != m_s[WATR].size())
		return fail(L"The arena's file is damaged.");

	// the roads' points: each number's bits are the step from the point before, their bytes sorted by place
	const size_t points = at.point;
	const unsigned char *b = (const unsigned char *)m_s[LINE].data();
	m_line.resize(points * 3);
	UnsignedInt last[3] = { 0, 0, 0 };
	for (size_t i = 0; i < points; ++i)
		for (size_t k = 0; k < 3; ++k) {
			UnsignedInt v = 0;
			for (size_t q = 0; q < 4; ++q) v |= (UnsignedInt)b[(k * 4 + q) * points + i] << (8 * q);
			last[k] += v;
			m_line[i * 3 + k] = last[k];
		}
	std::string().swap(m_s[LINE]);
	if (!plainNumbers()) return fail(L"The arena's file is damaged.");
	return TRUE;
}

/// Every place, height and size in it is a number the game can do sums with: the files go from player to player
Bool GXArenaPack::plainNumbers() const
{
	Bytes r((const unsigned char *)m_head.opened.data(), m_head.opened.size());		// OPENED: GXWorldStream::takeSession
	const double lat = r.get<double>(), lon = r.get<double>();
	const float mpc = r.get<float>();
	r.get<unsigned int>(); r.get<int>(); r.get<int>();
	const double x = r.get<double>(), y = r.get<double>();
	Bool ok = plain((float)lat) && plain((float)lon) && plain(mpc) && mpc > 0.1f && plain((float)(x * 0.001)) && plain((float)(y * 0.001));
	for (Int i = 0; i < 3; ++i) ok = plain(r.get<float>()) && ok;
	ok = ok && r.ok && plain((float)m_head.lat) && plain((float)m_head.lon);
	const Real side = (Real)(m_head.window * m_n) * 10.0f;
	for (size_t i = 0; i < m_head.starts.size(); ++i) {
		const GXArenaPoint &s = m_head.starts[i], &d = m_head.docks[i];
		ok = ok && plain(s.x) && plain(s.y) && plain(d.x) && plain(d.y) && s.x >= 0.0f && s.y >= 0.0f && s.x <= side && s.y <= side;
	}
	for (size_t i = 0; i < m_line.size() && ok; ++i) ok = plain(m_line[i]);
	std::vector<UnsignedInt> bits((size_t)m_n * m_n);
	for (Int i = 0; i < chunkCount() && ok; ++i) {
		heights(i, bits.data(), (size_t)m_n);
		for (size_t k = 0; k < bits.size(); ++k) ok = plain(bits[k]) && ok;
	}
	// things: x y z angle scale are the bytes 4..23 of their 32
	const size_t things = m_s[OBJS].size() / 32;
	const unsigned char *b = (const unsigned char *)m_s[OBJS].data();
	for (size_t i = 0; i < things && ok; ++i)
		for (size_t k = 4; k < 24; k += 4)
			ok = plain((UnsignedInt)b[k * things + i] | (UnsignedInt)b[(k + 1) * things + i] << 8 | (UnsignedInt)b[(k + 2) * things + i] << 16 |
				(UnsignedInt)b[(k + 3) * things + i] << 24) && ok;
	for (size_t i = 0; i < m_parts.size() && ok; ++i) {
		Bytes w((const unsigned char *)m_s[WATR].data() + m_parts[i].water, m_parts[i].waterBytes);
		const UnsignedInt areas = w.get<unsigned int>();
		for (UnsignedInt k = 0; k < areas && ok; ++k) {
			ok = plain(w.get<float>());
			w.get<unsigned int>();
			const UnsignedInt points = w.get<unsigned int>();
			for (UnsignedInt q = 0; q < points && ok; ++q) {
				ok = plain(w.get<float>());
				ok = plain(w.get<float>()) && ok && w.ok;
			}
			ok = ok && w.ok;
		}
		ok = ok && w.ok;
	}
	return ok;
}

/// A chunk's heights as the bits of the numbers: the steps between neighbours added up again
void GXArenaPack::heights(Int index, UnsignedInt *bits, size_t stride) const
{
	const size_t cells = (size_t)m_n * m_n, total = m_s[HGTS].size() / 4;
	const unsigned char *b = (const unsigned char *)m_s[HGTS].data() + (size_t)index * cells;
	UnsignedInt first = 0;
	for (Int j = 0; j < m_n; ++j) {
		UnsignedInt v = 0;
		for (Int i = 0; i < m_n; ++i, ++b) {
			const UnsignedInt step = (UnsignedInt)b[0] | (UnsignedInt)b[total] << 8 | (UnsignedInt)b[2 * total] << 16 | (UnsignedInt)b[3 * total] << 24;
			if (i == 0) { first += step; v = first; }
			else v += step;
			bits[(size_t)j * stride + i] = v;
		}
	}
}

std::string GXArenaPack::chunk(Int index) const
{
	const Part &p = m_parts[(size_t)index];
	const size_t cells = (size_t)m_n * m_n, objects = m_s[OBJS].size() / 32;
	std::string out;
	out.reserve(p.headBytes + cells * 5 + p.roads * 12 + p.points * 28 + p.objects * 32 + p.waterBytes + 8);
	out.append(m_s[CHDR], p.head, p.headBytes);
	std::vector<UnsignedInt> bits(cells);
	heights(index, bits.data(), (size_t)m_n);
	out.append((const char *)bits.data(), cells * 4);
	out.append(m_s[GRND], (size_t)index * cells, cells);
	auto count = [&out](size_t n) { const UnsignedInt v = (UnsignedInt)n; out.append((const char *)&v, 4); };
	count(p.roads);
	size_t point = p.point;
	for (size_t k = 0; k < p.roads; ++k) {
		unsigned int points = 0;
		memcpy(&points, m_s[ROAD].data() + (p.road + k) * 12 + 8, 4);
		out.append(m_s[ROAD], (p.road + k) * 12, 12);
		for (unsigned int i = 0; i < points; ++i, ++point) {
			UnsignedInt rec[7];			// lx ly lz rx ry rz s: both edges are the middle
			memcpy(rec, &m_line[point * 3], 12);
			memcpy(rec + 3, &m_line[point * 3], 12);
			rec[6] = 0;
			out.append((const char *)rec, sizeof(rec));
		}
	}
	count(p.objects);
	for (size_t i = p.object; i < p.object + p.objects; ++i)
		for (size_t k = 0; k < 32; ++k) out.push_back(m_s[OBJS][k * objects + i]);
	out.append(m_s[WATR], p.water, p.waterBytes);
	return out;
}

Bool GXArenaPack::store(const unsigned char *data, size_t size, AsciiString *mapPath)
{
	if (!readBytes(data, size)) return FALSE;
	if (TheMapCache == nullptr || m_s[MAPF].size() < 16 || m_s[PICT].size() < 2) return fail(L"The arena's file is damaged.");
	// the map: what was left out of it are its heights, the chunks' own
	UnsignedInt at = 0, floats = 0;
	memcpy(&at, m_s[MAPF].data(), 4);
	memcpy(&floats, m_s[MAPF].data() + 4, 4);
	std::string map(m_s[MAPF], 8);
	if (floats != 0) {
		const size_t side = (size_t)m_head.side() * m_n;
		if (floats != side * side || at > map.size()) return fail(L"The arena's file is damaged.");
		std::vector<UnsignedInt> bits(side * side);
		for (Int i = 0; i < chunkCount(); ++i)
			heights(i, &bits[(size_t)(i / m_head.side()) * m_n * side + (size_t)(i % m_head.side()) * m_n], side);
		map.insert(at, (const char *)bits.data(), bits.size() * 4);
	}
	// the picture the menus show: half as wide, a plain TGA (rows from the south, blue first)
	unsigned short px = 0;
	memcpy(&px, m_s[PICT].data(), 2);
	if (px < 16 || px > 2048 || (px & 1) || m_s[PICT].size() != 2 + (size_t)px * px * 3) return fail(L"The arena's file is damaged.");
	std::vector<unsigned char> rgb(m_s[PICT].begin() + 2, m_s[PICT].end());
	for (size_t y = 0; y < px; ++y)
		for (size_t x = 1; x < px; ++x)
			for (size_t c = 0; c < 3; ++c) rgb[(y * px + x) * 3 + c] = (unsigned char)(rgb[(y * px + x) * 3 + c] + rgb[(y * px + x - 1) * 3 + c]);
	const size_t half = px / 2;
	std::vector<unsigned char> tga(18 + half * half * 3, 0);
	tga[2] = 2;
	tga[12] = tga[14] = (unsigned char)(half & 255); tga[13] = tga[15] = (unsigned char)(half >> 8);
	tga[16] = 24;
	for (size_t y = 0; y < half; ++y)
		for (size_t x = 0; x < half; ++x)
			for (size_t c = 0; c < 3; ++c) {
				const unsigned char *q = &rgb[(2 * y * px + 2 * x) * 3 + c];
				tga[18 + ((half - 1 - y) * half + x) * 3 + 2 - c] = (unsigned char)((q[0] + q[3] + q[px * 3] + q[px * 3 + 3] + 2) / 4);
			}

	AsciiString folder = TheMapCache->getUserMapDir();
	TheFileSystem->createDirectory(folder);
	folder.concat("\\");
	folder.concat(m_head.name);
	TheFileSystem->createDirectory(folder);
	AsciiString base, ini;
	base.format("%s\\%s", folder.str(), m_head.name.str());
	ini.format("%s\\map.ini", folder.str());
	AsciiString gxa = base, picture = base, whole = base;
	gxa.concat(".gxa"); picture.concat(".tga"); whole.concat(".map");
	// the map last: without it the folder is nothing to the game
	if (!writeWhole(gxa, data, size) || !writeWhole(ini, m_s[MINI].data(), m_s[MINI].size()) || !writeWhole(picture, tga.data(), tga.size()) ||
			!writeWhole(whole, map.data(), map.size()))
		return fail(L"The arena could not be written into your maps. Is the disk full?");
	*mapPath = whole;
	return TRUE;
}
