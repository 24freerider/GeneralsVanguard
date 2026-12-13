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
// GeneralsX: The main menu's product line: "<title> 0.9.92 · 28 Nov 2026".
//
// WHAT IT SAYS AND WHY:
//   * The version is the RELEASE TAG on the commit the binary was built from (gitinfo's GitTag), so it is
//     the same string on Windows, macOS, Linux and iPadOS, and it cannot go stale the way a hand-typed
//     constant does: release staging tags the release commit (0.9.92 or v0.9.92) before the four-platform
//     build, and git_watcher.cmake refuses a build whose tag disagrees with the launcher's GX_APP_VERSION
//     (scripts/build/launcher/toolchain.env).
//   * A commit without a release tag is a dev build and says so: "dev bb61fab". A tree with local changes
//     is "dev ~bb61fab" (the tilde gitinfo and Version already use) EVEN AT A TAGGED COMMIT: what runs is
//     not the release then. Never a number that is not true.
//   * The date, in UTC and identical on every platform: on a release, the release tag's own time when the
//     tag is annotated (`git tag -a 0.9.93 -m ...` at staging, hours before publish), else the built
//     commit's time - the launcher-bump commit can be a day older than the tag (0.9.92: committed 27/11,
//     live 28/11). A dev build dates itself by its commit. The binary cannot know the
//     publish time, which comes after the four-platform build; a release tagged late in the UTC day
//     and published after midnight shows the day it was cut. A build date (__DATE__) would differ per host.
//   * GitHaveInfo is NOT consulted: git_watcher.cmake's RunGitCommand marks the whole state unretrieved
//     when any git command fails, and `describe --exact-match` fails on every untagged commit, so the
//     flag is false on ordinary dev builds while the sha and the timestamp were read fine.
//     Without git at all the sha is the watcher's DEADBEEF and the timestamp 0; the date is then left out.
//
// A header of inline functions, not a Version method: Common/version.cpp is inside the SimID source
// digest and a menu label must not move SimID. GameClient/ is outside it.
#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"
#include "gitinfo.h"
#include <stdio.h>
#include <time.h>

/// A release version from a tag name: "0.9.92" or "v0.9.92" -> "0.9.92"; anything else (weekly-2026-10-23,
/// 0.9.92-rc1, "") is not a release and returns FALSE.
inline Bool GXReleaseVersionFromTag( const char *tag, AsciiString *version )
{
	if( tag == nullptr )
		return FALSE;
	if( *tag == 'v' )
		++tag;
	unsigned a, b, c;
	char extra;
	if( sscanf( tag, "%u.%u.%u%c", &a, &b, &c, &extra ) != 3 )
		return FALSE;
	for( const char *p = tag; *p; ++p )
		if( ( *p < '0' || *p > '9' ) && *p != '.' )
			return FALSE;   // sscanf's %u takes a sign and spaces; a version has neither
	*version = tag;
	return TRUE;
}

/// "28 Nov 2026" for a UTC timestamp. A fixed month table: strftime's %b follows the user's locale, and
/// the label must read the same on every machine.
inline AsciiString GXCommitDateLabel( time_t stamp )
{
	static const char *const MONTHS[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	AsciiString out;
	struct tm *t = gmtime( &stamp );   // single-threaded shell init; the result is copied out at once
	if( t == nullptr )
		return out;
	out.format( "%d %s %d", t->tm_mday, MONTHS[t->tm_mon], t->tm_year + 1900 );
	return out;
}

/// The whole line: "<title> 0.9.92 · 28 Nov 2026" at a clean release-tagged commit, else
/// "<title> dev bb61fab · 27 Nov 2026" ("dev ~bb61fab" with local changes).
inline UnicodeString GXProductLabel( const UnicodeString &title )
{
	UnicodeString label = title;
	AsciiString rest, version;
	const Bool dirty = GitUncommittedChanges;
	time_t when = GitCommitTimeStamp;
	if( !dirty && GXReleaseVersionFromTag( GitTag, &version ) )
	{
		rest.format( " %s", version.str() );
		if( GitTagTimeStamp != 0 )
			when = GitTagTimeStamp;   // the release is dated by its tag, not by the (older) bump commit
	}
	else
		rest.format( " dev %s%s", dirty ? "~" : "", GitShortSHA1 );
	if( when != 0 )
	{
		rest.concat( " \xC2\xB7 " );   // U+00B7 middle dot, in UTF-8 for translate()
		rest.concat( GXCommitDateLabel( when ) );
	}
	UnicodeString tail;
	tail.translate( rest );
	label.concat( tail );
	return label;
}
