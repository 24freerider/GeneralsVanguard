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

// GeneralsX: (desync-autosend-part2) PUBLISH AN OUT-OF-SYNC REPORT SAFELY.
//
// DesyncReport.cpp composes a GXDESYNC1 report (GXDesyncFile.h); this puts it in <userdata>DesyncReports as
// desync-<unix10>-<pid>.txt beside a private desync-<unix10>-<pid>.acct naming the signed-in account (the launcher reads it
// and never sends it). Plan docs/superpowers/plans/2026-11-23-desync-autosend.md Task 3 Step 2:
//   - the folder 0700 and not a link;
//   - the account first, then the report, each written to a NEW temporary file (O_EXCL|O_NOFOLLOW 0600; Windows
//     CREATE_NEW) and only then given its name WITHOUT replacing anything (link(); Windows MoveFileExA without
//     REPLACE_EXISTING), so the launcher never sees half a report or a report paired with someone else's account;
//   - a taken name (either file of the pair) moves on a second, a few times;
//   - any failure removes what this call made; a temporary file an hour old is a crashed write's and is removed.
// Engine-free, so scripts/test/desync-file-test.cpp proves it with no engine.

#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

enum { GX_DESYNC_NAME_TRIES = 8, GX_DESYNC_TMP_STALE_S = 3600 };

#ifdef _WIN32
#define GXD_SEP "\\"
#else
#define GXD_SEP "/"
#endif

inline bool gxDesyncExists( const char *path )
{
#ifdef _WIN32
	return GetFileAttributesA( path ) != INVALID_FILE_ATTRIBUTES;
#else
	struct stat st;
	return lstat( path, &st ) == 0;
#endif
}

inline void gxDesyncRemove( const char *path )
{
#ifdef _WIN32
	DeleteFileA( path );
#else
	unlink( path );
#endif
}

/// `data` into a NEW file `tmp`, then named `fin` without replacing anything. 1 = published, 0 = a name was taken
/// (try another), -1 = failed (`why` names the step). Never leaves `tmp` behind.
inline int gxDesyncPublishOne( const char *tmp, const char *fin, const char *data, size_t len, const char **why )
{
#ifdef _WIN32
	HANDLE h = CreateFileA( tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
	if( h == INVALID_HANDLE_VALUE )
	{
		const DWORD e = GetLastError();
		if( e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS )
			return 0;
		*why = "create";
		return -1;
	}
	DWORD wrote = 0;
	bool ok = WriteFile( h, data, (DWORD)len, &wrote, NULL ) && wrote == (DWORD)len;
	ok = ( CloseHandle( h ) != 0 ) && ok;
	if( !ok )
	{
		DeleteFileA( tmp );
		*why = "write";
		return -1;
	}
	if( !MoveFileExA( tmp, fin, 0 ) )
	{
		const DWORD e = GetLastError();
		DeleteFileA( tmp );
		if( e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS )
			return 0;
		*why = "publish";
		return -1;
	}
	return 1;
#else
	// O_EXCL also refuses a link planted at `tmp`, dangling or not: nothing is ever written through one.
	const int fd = open( tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 );
	if( fd < 0 )
	{
		if( errno == EEXIST )
			return 0;
		*why = "create";
		return -1;
	}
	bool ok = true;
	for( size_t off = 0; off < len; )
	{
		const ssize_t w = write( fd, data + off, len - off );
		if( w < 0 && errno == EINTR )
			continue;
		if( w <= 0 )
		{
			ok = false;
			break;
		}
		off += (size_t)w;
	}
	ok = ( close( fd ) == 0 ) && ok;
	if( !ok )
	{
		unlink( tmp );
		*why = "write";
		return -1;
	}
	const int linked = link( tmp, fin );
	const int e = errno;
	unlink( tmp );
	if( linked != 0 )
	{
		if( e == EEXIST )
			return 0;
		*why = "publish";
		return -1;
	}
	return 1;
#endif
}

/// Remove `.desync-*.tmp` files in `dir` older than GX_DESYNC_TMP_STALE_S: a write that crashed between its two steps.
inline void gxDesyncSweepTmp( const char *dir )
{
	char path[1024];
#ifdef _WIN32
	snprintf( path, sizeof( path ), "%s\\.desync-*.tmp", dir );
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA( path, &fd );
	if( h == INVALID_HANDLE_VALUE )
		return;
	FILETIME nowFt;
	GetSystemTimeAsFileTime( &nowFt );
	const unsigned long long now = ( (unsigned long long)nowFt.dwHighDateTime << 32 ) | nowFt.dwLowDateTime;
	do
	{
		const unsigned long long at = ( (unsigned long long)fd.ftLastWriteTime.dwHighDateTime << 32 ) | fd.ftLastWriteTime.dwLowDateTime;
		if( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) && now > at && now - at >= (unsigned long long)GX_DESYNC_TMP_STALE_S * 10000000ULL
			&& snprintf( path, sizeof( path ), "%s\\%s", dir, fd.cFileName ) < (int)sizeof( path ) )
			DeleteFileA( path );
	} while( FindNextFileA( h, &fd ) );
	FindClose( h );
#else
	DIR *d = opendir( dir );
	if( d == NULL )
		return;
	const time_t now = time( NULL );
	while( const dirent *e = readdir( d ) )
	{
		const size_t n = strlen( e->d_name );
		if( strncmp( e->d_name, ".desync-", 8 ) != 0 || n < 12 || strcmp( e->d_name + n - 4, ".tmp" ) != 0 )
			continue;
		struct stat st;
		if( snprintf( path, sizeof( path ), "%s/%s", dir, e->d_name ) < (int)sizeof( path ) && lstat( path, &st ) == 0
			&& !S_ISDIR( st.st_mode ) && now - st.st_mtime >= GX_DESYNC_TMP_STALE_S )
			unlink( path );
	}
	closedir( d );
#endif
}

/// Publish one report in `dir` (made 0700 if missing; refused if it is a link or not a folder). `account` NULL or empty
/// = signed out = no sidecar. 0 and the report's leaf in `leafOut`, or -1, `leafOut` empty and `why` naming the step.
inline int gxDesyncPublish( const char *dir, unsigned long long now, unsigned long pid, const char *account,
	const char *text, size_t len, char *leafOut, size_t leafCap, const char **why )
{
	if( leafOut != NULL && leafCap > 0 )
		leafOut[0] = '\0';
	*why = "";
	if( dir == NULL || dir[0] == '\0' || text == NULL || leafOut == NULL || leafCap == 0 )
	{
		*why = "arguments";
		return -1;
	}
#ifdef _WIN32
	if( !CreateDirectoryA( dir, NULL ) && GetLastError() != ERROR_ALREADY_EXISTS )
	{
		*why = "folder";
		return -1;
	}
	const DWORD attr = GetFileAttributesA( dir );
	if( attr == INVALID_FILE_ATTRIBUTES || !( attr & FILE_ATTRIBUTE_DIRECTORY ) || ( attr & FILE_ATTRIBUTE_REPARSE_POINT ) )
	{
		*why = "folder";
		return -1;
	}
#else
	if( mkdir( dir, 0700 ) != 0 && errno != EEXIST )
	{
		*why = "folder";
		return -1;
	}
	struct stat st;
	if( lstat( dir, &st ) != 0 || !S_ISDIR( st.st_mode ) )	// lstat: a link to a folder is not the folder
	{
		*why = "folder";
		return -1;
	}
	if( ( st.st_mode & 0777 ) != 0700 && chmod( dir, 0700 ) != 0 )
	{
		*why = "folder";
		return -1;
	}
#endif
	gxDesyncSweepTmp( dir );

	const bool signedIn = account != NULL && account[0] != '\0';
	char acct[160];
	if( signedIn && snprintf( acct, sizeof( acct ), "%s\n", account ) >= (int)sizeof( acct ) )
	{
		*why = "account";
		return -1;
	}
	char stem[64], tmpA[1100], finA[1100], tmpT[1100], finT[1100];
	for( int k = 0; k < GX_DESYNC_NAME_TRIES; ++k )
	{
		snprintf( stem, sizeof( stem ), "desync-%010llu-%lu", now + (unsigned long long)k, pid );
		if( snprintf( tmpA, sizeof( tmpA ), "%s" GXD_SEP ".%s.acct.tmp", dir, stem ) >= (int)sizeof( tmpA )
			|| snprintf( finA, sizeof( finA ), "%s" GXD_SEP "%s.acct", dir, stem ) >= (int)sizeof( finA )
			|| snprintf( tmpT, sizeof( tmpT ), "%s" GXD_SEP ".%s.txt.tmp", dir, stem ) >= (int)sizeof( tmpT )
			|| snprintf( finT, sizeof( finT ), "%s" GXD_SEP "%s.txt", dir, stem ) >= (int)sizeof( finT ) )
		{
			*why = "path";
			return -1;
		}
		// Either name taken = the stem is taken: a leftover sidecar would pair this report with its account, and a sidecar
		// written beside an older report would hand that report to this account.
		if( gxDesyncExists( finA ) || gxDesyncExists( finT ) )
			continue;
		if( signedIn )
		{
			const int r = gxDesyncPublishOne( tmpA, finA, acct, strlen( acct ), why );
			if( r < 0 )
				return -1;
			if( r == 0 )
				continue;
		}
		const int r = gxDesyncPublishOne( tmpT, finT, text, len, why );
		if( r == 1 )
		{
			snprintf( leafOut, leafCap, "%s.txt", stem );
			return 0;
		}
		if( signedIn )
			gxDesyncRemove( finA );
		if( r < 0 )
			return -1;
	}
	*why = "name";
	return -1;
}

#undef GXD_SEP
