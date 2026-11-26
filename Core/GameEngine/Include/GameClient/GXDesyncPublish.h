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
//   - the folder 0700 and not a link; on POSIX it is opened once and everything after the check goes through that fd
//     (fchmod, openat, linkat, unlinkat), so a folder swapped for a link after the check is never followed (CodeQL #247);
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

// A test swaps the checked folder for a link here (scripts/test/desync-file-test.cpp); nothing in a build.
#ifndef GX_DESYNC_AFTER_FOLDER_CHECK
#define GX_DESYNC_AFTER_FOLDER_CHECK( dir )
#endif

#ifdef _WIN32
#define GXD_SEP "\\"
#else
#define GXD_SEP "/"
#endif

// `dfd` below is the checked folder, opened once (POSIX; Windows passes -1 and uses the path). Every path here is that
// folder's name, the separator and a leaf, so on POSIX the leaf is used relative to `dfd`.
inline const char *gxDesyncLeaf( const char *path )
{
	const char *s = strrchr( path, GXD_SEP[0] );
	return s != NULL ? s + 1 : path;
}

inline bool gxDesyncExists( int dfd, const char *path )
{
#ifdef _WIN32
	(void)dfd;
	return GetFileAttributesA( path ) != INVALID_FILE_ATTRIBUTES;
#else
	struct stat st;
	return fstatat( dfd, gxDesyncLeaf( path ), &st, AT_SYMLINK_NOFOLLOW ) == 0;
#endif
}

inline void gxDesyncRemove( int dfd, const char *path )
{
#ifdef _WIN32
	(void)dfd;
	DeleteFileA( path );
#else
	unlinkat( dfd, gxDesyncLeaf( path ), 0 );
#endif
}

/// `data` into a NEW file `tmp`, then named `fin` without replacing anything. 1 = published, 0 = a name was taken
/// (try another), -1 = failed (`why` names the step). Never leaves `tmp` behind.
inline int gxDesyncPublishOne( int dfd, const char *tmp, const char *fin, const char *data, size_t len, const char **why )
{
#ifdef _WIN32
	(void)dfd;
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
	const char *tmpLeaf = gxDesyncLeaf( tmp );
	const int fd = openat( dfd, tmpLeaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 );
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
		unlinkat( dfd, tmpLeaf, 0 );
		*why = "write";
		return -1;
	}
	const int linked = linkat( dfd, tmpLeaf, dfd, gxDesyncLeaf( fin ), 0 );
	const int e = errno;
	unlinkat( dfd, tmpLeaf, 0 );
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
inline void gxDesyncSweepTmp( int dfd, const char *dir )
{
#ifdef _WIN32
	(void)dfd;
	char path[1024];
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
	(void)dir;
	const int lfd = openat( dfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC );	// its own fd: closedir() closes it
	DIR *d = lfd >= 0 ? fdopendir( lfd ) : NULL;
	if( d == NULL )
	{
		if( lfd >= 0 )
			close( lfd );
		return;
	}
	const time_t now = time( NULL );
	while( const dirent *e = readdir( d ) )
	{
		const size_t n = strlen( e->d_name );
		if( strncmp( e->d_name, ".desync-", 8 ) != 0 || n < 12 || strcmp( e->d_name + n - 4, ".tmp" ) != 0 )
			continue;
		struct stat st;
		if( fstatat( dfd, e->d_name, &st, AT_SYMLINK_NOFOLLOW ) == 0 && !S_ISDIR( st.st_mode ) && now - st.st_mtime >= GX_DESYNC_TMP_STALE_S )
			unlinkat( dfd, e->d_name, 0 );
	}
	closedir( d );
#endif
}

/// The publish proper, in the folder gxDesyncPublish checked (`dfd` as above).
inline int gxDesyncPublishIn( int dfd, const char *dir, unsigned long long now, unsigned long pid, const char *account,
	const char *text, size_t len, char *leafOut, size_t leafCap, const char **why )
{
	gxDesyncSweepTmp( dfd, dir );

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
		if( gxDesyncExists( dfd, finA ) || gxDesyncExists( dfd, finT ) )
			continue;
		if( signedIn )
		{
			const int r = gxDesyncPublishOne( dfd, tmpA, finA, acct, strlen( acct ), why );
			if( r < 0 )
				return -1;
			if( r == 0 )
				continue;
		}
		const int r = gxDesyncPublishOne( dfd, tmpT, finT, text, len, why );
		if( r == 1 )
		{
			snprintf( leafOut, leafCap, "%s.txt", stem );
			return 0;
		}
		if( signedIn )
			gxDesyncRemove( dfd, finA );
		if( r < 0 )
			return -1;
	}
	*why = "name";
	return -1;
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
	// Checked by name and used by name: Windows sets no permission here (nothing like the POSIX mode change to redirect),
	// and swapping the folder for a junction afterwards takes a process already running as this user, which can write
	// to wherever that junction points anyway.
	const int dfd = -1;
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
	// O_NOFOLLOW: a link to a folder is not the folder. Checked and made 0700 through the fd, which every later step uses.
	const int dfd = open( dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
	struct stat st;
	if( dfd < 0 || fstat( dfd, &st ) != 0 || !S_ISDIR( st.st_mode ) || ( ( st.st_mode & 0777 ) != 0700 && fchmod( dfd, 0700 ) != 0 ) )
	{
		if( dfd >= 0 )
			close( dfd );
		*why = "folder";
		return -1;
	}
#endif
	GX_DESYNC_AFTER_FOLDER_CHECK( dir );
	const int r = gxDesyncPublishIn( dfd, dir, now, pid, account, text, len, leafOut, leafCap, why );
#ifndef _WIN32
	close( dfd );
#endif
	return r;
}

#undef GXD_SEP
