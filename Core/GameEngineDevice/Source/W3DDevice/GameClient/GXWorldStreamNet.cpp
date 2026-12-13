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

// FILE: GXWorldStreamNet.cpp /////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 13/11/2026 See GXWorldStreamNet.h. No engine headers here. Winsock on Windows,
// BSD sockets on Linux, macOS and iOS (25/11/2026); the UTF-8 conversion is the same on all of them.
//
// Two things this file must not include, both because of the target's precompiled header, which is
// in front of every source whether it wants it or not:
//   <winsock2.h>  the PCH has already included <windows.h> with the Winsock 1.1 declarations, and the
//                 two cannot follow each other. Winsock 1.1 is all a loopback TCP stream needs.
//   <zlib.h>      zconf.h typedefs Byte as unsigned char, the engine (Lib/BaseType.h) as char. The one
//                 zlib function used here is declared by hand instead.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXWorldStreamNet.h"

#include <cstring>

extern "C" int uncompress(unsigned char *dest, unsigned long *destLen, const unsigned char *source, unsigned long sourceLen);

#if defined(_WIN32)

#include <windows.h>
#include <winsock.h>

#pragma comment(lib, "ws2_32.lib")

static bool gxWorldWinsock()
{
	static bool s_tried = false, s_ok = false;
	if (!s_tried) {
		s_tried = true;
		WSADATA data;
		s_ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
	}
	return s_ok;
}

GXWorldSocket::GXWorldSocket() : m_handle((size_t)INVALID_SOCKET), m_open(false) {}

GXWorldSocket::~GXWorldSocket() { close(); }

bool GXWorldSocket::open(const char *host, int port)
{
	close();
	if (!gxWorldWinsock()) {
		return false;
	}
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) {
		return false;
	}
	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((u_short)port);
	addr.sin_addr.s_addr = inet_addr(host);
	if (addr.sin_addr.s_addr == INADDR_NONE || connect(s, (const sockaddr *)&addr, sizeof(addr)) != 0) {
		closesocket(s);
		return false;
	}
	BOOL noDelay = TRUE;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&noDelay, sizeof(noDelay));
	m_handle = (size_t)s;
	m_open = true;
	return true;
}

void GXWorldSocket::close()
{
	if (m_open) {
		m_open = false;
		SOCKET s = (SOCKET)m_handle;
		shutdown(s, 2);	// both directions: a receive blocked in the network thread returns
		closesocket(s);
		m_handle = (size_t)INVALID_SOCKET;
	}
}

bool GXWorldSocket::sendAll(const void *data, size_t size)
{
	const char *p = (const char *)data;
	while (size > 0 && m_open) {
		const int n = send((SOCKET)m_handle, p, (int)(size > 0x40000 ? 0x40000 : size), 0);
		if (n <= 0) {
			return false;
		}
		p += n;
		size -= (size_t)n;
	}
	return size == 0;
}

bool GXWorldSocket::recvAll(void *data, size_t size)
{
	char *p = (char *)data;
	while (size > 0 && m_open) {
		const int n = recv((SOCKET)m_handle, p, (int)(size > 0x40000 ? 0x40000 : size), 0);
		if (n <= 0) {
			return false;
		}
		p += n;
		size -= (size_t)n;
	}
	return size == 0;
}

#else	// Linux, macOS, iOS: BSD sockets (ZeroHourEarth 25/11/2026: was a stub - World Exploration reported "offline")

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(MSG_NOSIGNAL)
static const int kSendFlags = MSG_NOSIGNAL;		// Linux: a closed server is an error, not SIGPIPE
#else
static const int kSendFlags = 0;							// Apple: SO_NOSIGPIPE on the socket instead
#endif

static const size_t kNoSocket = (size_t)-1;

GXWorldSocket::GXWorldSocket() : m_handle(kNoSocket), m_open(false) {}

GXWorldSocket::~GXWorldSocket() { close(); }

bool GXWorldSocket::open(const char *host, int port)
{
	close();
	const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s < 0) {
		return false;
	}
	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1 || connect(s, (const sockaddr *)&addr, sizeof(addr)) != 0) {
		::close(s);
		return false;
	}
	int on = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
#if defined(SO_NOSIGPIPE)
	setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
	m_handle = (size_t)s;
	m_open = true;
	return true;
}

void GXWorldSocket::close()
{
	if (m_open) {
		m_open = false;
		const int s = (int)m_handle;
		shutdown(s, SHUT_RDWR);	// both directions: a receive blocked in the network thread returns
		::close(s);
		m_handle = kNoSocket;
	}
}

bool GXWorldSocket::sendAll(const void *data, size_t size)
{
	const char *p = (const char *)data;
	while (size > 0 && m_open) {
		const ssize_t n = send((int)m_handle, p, size > 0x40000 ? 0x40000 : size, kSendFlags);
		if (n <= 0) {
			return false;
		}
		p += n;
		size -= (size_t)n;
	}
	return size == 0;
}

bool GXWorldSocket::recvAll(void *data, size_t size)
{
	char *p = (char *)data;
	while (size > 0 && m_open) {
		const ssize_t n = recv((int)m_handle, p, size > 0x40000 ? 0x40000 : size, 0);
		if (n <= 0) {
			return false;
		}
		p += n;
		size -= (size_t)n;
	}
	return size == 0;
}

#endif

// UTF-8 <-> wide, the same on every system (wchar_t is 16 bits on Windows - UTF-16, surrogate pairs past the BMP -
// and 32 on the others). A malformed byte becomes U+FFFD.
std::wstring GXWorldUtf8ToWide(const std::string &utf8)
{
	std::wstring out;
	out.reserve(utf8.size());
	const unsigned char *s = (const unsigned char *)utf8.data();
	const size_t n = utf8.size();
	for (size_t i = 0; i < n;) {
		unsigned int c = s[i], cp = 0xFFFD;
		size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
		if (len == 0 || i + len > n) { out.push_back((wchar_t)0xFFFD); ++i; continue; }
		if (len == 1) cp = c;
		else {
			cp = c & (0xFF >> (len + 1));
			bool ok = true;
			for (size_t k = 1; k < len; ++k) {
				if ((s[i + k] & 0xC0) != 0x80) { ok = false; break; }
				cp = (cp << 6) | (s[i + k] & 0x3F);
			}
			if (!ok) { out.push_back((wchar_t)0xFFFD); ++i; continue; }
		}
		if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
			cp -= 0x10000;
			out.push_back((wchar_t)(0xD800 + (cp >> 10)));
			out.push_back((wchar_t)(0xDC00 + (cp & 0x3FF)));
		} else {
			out.push_back((wchar_t)cp);
		}
		i += len;
	}
	return out;
}

std::string GXWorldWideToUtf8(const std::wstring &wide)
{
	std::string out;
	out.reserve(wide.size());
	for (size_t i = 0; i < wide.size(); ++i) {
		unsigned int cp = (unsigned int)wide[i];
		if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp < 0xDC00 && i + 1 < wide.size()) {
			const unsigned int lo = (unsigned int)wide[i + 1];
			if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); ++i; }
		}
		if (cp < 0x80) out.push_back((char)cp);
		else if (cp < 0x800) { out.push_back((char)(0xC0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 0x3F))); }
		else if (cp < 0x10000) {
			out.push_back((char)(0xE0 | (cp >> 12))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
			out.push_back((char)(0x80 | (cp & 0x3F)));
		} else {
			out.push_back((char)(0xF0 | (cp >> 18))); out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
			out.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); out.push_back((char)(0x80 | (cp & 0x3F)));
		}
	}
	return out;
}

bool GXWorldInflate(const unsigned char *packed, size_t packedSize, unsigned char *raw, size_t rawSize)
{
	unsigned long got = (unsigned long)rawSize;
	return uncompress(raw, &got, packed, (unsigned long)packedSize) == 0 /* Z_OK */ && got == (unsigned long)rawSize;
}

unsigned int GXWorldCrc32(const void *data, size_t size, unsigned int crc)
{
	struct Table
	{
		unsigned int t[4][256];
		Table()
		{
			for (unsigned int i = 0; i < 256; ++i) {
				unsigned int c = i;
				for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
				t[0][i] = c;
			}
			for (unsigned int i = 0; i < 256; ++i)
				for (int k = 1; k < 4; ++k) t[k][i] = (t[k - 1][i] >> 8) ^ t[0][t[k - 1][i] & 255];
		}
	};
	static const Table s_table;
	const unsigned char *p = (const unsigned char *)data;
	unsigned int c = ~crc;
	for (; size >= 4; size -= 4, p += 4) {
		c ^= (unsigned int)p[0] | (unsigned int)p[1] << 8 | (unsigned int)p[2] << 16 | (unsigned int)p[3] << 24;
		c = s_table.t[3][c & 255] ^ s_table.t[2][(c >> 8) & 255] ^ s_table.t[1][(c >> 16) & 255] ^ s_table.t[0][c >> 24];
	}
	for (; size > 0; --size, ++p) c = s_table.t[0][(c ^ *p) & 255] ^ (c >> 8);
	return ~c;
}
