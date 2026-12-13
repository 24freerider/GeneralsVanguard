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

// FILE: GXWorldStreamNet.h ///////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 13/11/2026 The socket under GXWorldStream.cpp.
//
// Kept in its own translation unit with no engine header in sight: <winsock2.h> must come before
// <windows.h>, which half the engine's headers have already included by the time a game file is
// compiled. Nothing here knows what a chunk is - it moves bytes to and from the world server on
// 127.0.0.1 and converts its UTF-8 strings.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <string>

class GXWorldSocket
{
public:
	GXWorldSocket();
	~GXWorldSocket();

	bool open(const char *host, int port);							///< blocking connect (a few seconds at most)
	void close();																				///< safe from another thread: unblocks a pending receive
	bool isOpen() const { return m_open; }
	bool sendAll(const void *data, size_t size);
	bool recvAll(void *data, size_t size);							///< blocks until all of it arrived; false = connection lost

private:
	GXWorldSocket(const GXWorldSocket &);
	GXWorldSocket &operator=(const GXWorldSocket &);
	size_t m_handle;
	volatile bool m_open;
};

/// UTF-8 <-> the engine's wide strings (place names come from all over the world).
std::wstring GXWorldUtf8ToWide(const std::string &utf8);
std::string GXWorldWideToUtf8(const std::wstring &wide);

/// World Exploration's own keys (Ctrl+F9 free camera, Ctrl+F10 overlay, Page Up / Down pitch): true while held, and
/// only while the game has the focus. Defined in GXWorldStream.cpp from the engine's raw key messages (the same on
/// every system; 25/11/2026 - it read Win32's GetAsyncKeyState).
enum GXWorldKey { GXKEY_CTRL, GXKEY_F9, GXKEY_F10, GXKEY_PAGE_UP, GXKEY_PAGE_DOWN,
	GXKEY_UP, GXKEY_DOWN, GXKEY_LEFT, GXKEY_RIGHT,	// the arrows: driving the followed Humvee
	GXKEY_SHIFT };																	// its nitro
bool GXWorldKeyDown(GXWorldKey key);

/// zlib inflate of exactly rawSize bytes; false when the data is damaged.
bool GXWorldInflate(const unsigned char *packed, size_t packedSize, unsigned char *raw, size_t rawSize);

/// CRC-32, the same number zlib and Python's zlib.crc32 give; `crc`: what came before, to go on from.
unsigned int GXWorldCrc32(const void *data, size_t size, unsigned int crc = 0);
