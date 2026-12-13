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

// Already mounted? Decided by FILE (realpath/_fullpath), not by the path string the archive was spelled with.
// m_archiveFileMap is keyed by path string, so two spellings mount one archive twice: duplicate tree entries,
// a leaked ArchiveFile and a double-counted assetID. Header-only so a test can build it; shared by Std and Win32.

#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <stdlib.h>
#include <io.h>
#else
#include <limits.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>
#endif

namespace GXArchiveMount
{

/// The canonical absolute path of an EXISTING file or directory; empty when it does not exist
/// or cannot be resolved. Non-existence returning empty is deliberate - a path we cannot
/// resolve must never compare equal to another one we cannot resolve either.
inline std::string canonicalPath(const char* path)
{
	if (path == nullptr || path[0] == '\0') {
		return std::string();
	}

#ifdef _WIN32
	// Trade-off: _fullpath collapses "..", "." and separators but NOT junctions or symlinks -
	// Windows would need GetFinalPathNameByHandle for that. Every duplicate spelling this fixes
	// on Windows is a "..", separator or case difference, which _fullpath does collapse. Upgrade
	// to GetFinalPathNameByHandle if a junctioned install ever turns up.
	char buffer[4096] = { 0 };
	if (_fullpath(buffer, path, sizeof(buffer)) == nullptr) {
		return std::string();
	}
	if (_access(buffer, 0) != 0) {
		return std::string();
	}
	return std::string(buffer);
#else
	char* real = realpath(path, nullptr);
	if (real == nullptr) {
		return std::string();
	}
	std::string resolved(real);
	free(real);
	return resolved;
#endif
}

/// Do two CANONICAL paths name the same file?
///
/// POSIX compares exactly. realpath() already returns the on-disk case where the filesystem folds
/// it (APFS: "rp/sub/file.BIG" resolves to ".../rp/Sub/File.big"), so one file never
/// canonicalises to two spellings there; and on a case-sensitive filesystem - Linux, iOS,
/// case-sensitive APFS - paths differing only by case ARE different files. Folding here could only
/// ever merge two real archives and drop one. FilenameList's case-insensitive set (FileSystem.h:66)
/// collapses "INI.big"/"ini.big" within ONE scan; this compares across scans, where it must not.
///
/// Windows folds: _fullpath does not canonicalise case, and NTFS is case-insensitive by default.
inline bool samePath(const std::string& lhs, const std::string& rhs)
{
	if (lhs.empty() || rhs.empty()) {
		return false;
	}
#ifdef _WIN32
	return _stricmp(lhs.c_str(), rhs.c_str()) == 0;
#else
	return lhs == rhs;
#endif
}

/// Is the archive named `archiveName` one of GV's own overlay archives BY NAME? An unmigrated install keeps them in the
/// game folder rather than an overlay folder (loadPatchOverlay then skips, the overlay being the asset root), so their
/// names are all that says they are GV's there; the BIG file systems ask this of game-folder archives only, at mount. EXACT names, every archive GeneralsXPatch has ever shipped
/// (scripts/build/overlay-archives.txt, overlay-optional.txt and their history): nothing prunes a dropped entry, so the
/// Leikeze hotkey archives, one carrying a non-empty CommandButton.ini, still sit on old installs. A prefix would also
/// claim a mod's own "!GXBalance.big". Compares the file name only, ignoring case.
inline bool isOverlayArchiveName(const char* archiveName)
{
	if (archiveName == nullptr) {
		return false;
	}
	const char* leaf = archiveName;
	for (const char* p = archiveName; *p != '\0'; ++p) {
		if (*p == '/' || *p == '\\') {
			leaf = p + 1;
		}
	}
	static const char* const kNames[] = {
		"!!GXCameoHD.big", "!!GXEmblemHD.big", "!!GXModelsHD.big", "!!GXPropsHD.big", "!GXUI.big", "!GXUIHD.big",
		"!GXUISide.big", "340_ControlBarPro-Fix1440ZH.big", "340_ControlBarPro1440ZH.big", "340_ControlBarProZH.big",
		"500_900_CommunityPatch_CoreINI.big", "!HotkeysLeikezeIndicatorsZH.big", "!HotkeysLeikezeZH.big" };
	for (const char* name : kNames) {
#ifdef _WIN32
		if (_stricmp(leaf, name) == 0) {
#else
		if (strcasecmp(leaf, name) == 0) {
#endif
			return true;
		}
	}
	return false;
}

/// Index of the entry in `mountedKeys` naming the same file as `candidatePath`, or -1.
///
/// `mountedKeys` are the raw m_archiveFileMap keys, exactly as they were inserted - a mix of
/// absolute paths, paths carrying "..", and (from StdLocalFileSystem's recursive walk, which
/// passes the bare subdirectory name as currentDirectory with an empty originalDirectory,
/// StdLocalFileSystem.cpp:364-366) paths relative to the current working directory. All three
/// go through canonicalPath, so the comparison is between files rather than spellings.
///
/// A key that no longer resolves - deleted under us, or relative while the cwd has moved - is
/// skipped rather than treated as a match. Failing to dedupe is the old behaviour; wrongly
/// deduping would DROP an archive, which is strictly worse.
inline int findMounted(const std::vector<std::string>& mountedKeys, const char* candidatePath)
{
	const std::string candidate = canonicalPath(candidatePath);
	if (candidate.empty()) {
		return -1;
	}

	for (size_t i = 0; i < mountedKeys.size(); ++i) {
		if (samePath(canonicalPath(mountedKeys[i].c_str()), candidate)) {
			return (int)i;
		}
	}

	return -1;
}

/// Handles one scanned archive in loadBigFilesFromDirectory. FALSE when `candidatePath` is not mounted yet.
/// TRUE when already mounted under any spelling: not reopened, but `loaded` is set so callers do not fall through
/// to lower-priority installs, and with `overwrite` (a -mod directory) `promoteExisting(key)` gets the mounted key
/// so the mod still wins.
template <typename PromoteFn>
inline bool handleAlreadyMounted(const std::vector<std::string>& mountedKeys, const char* candidatePath,
                                 bool overwrite, bool& loaded, PromoteFn promoteExisting)
{
	const int existing = findMounted(mountedKeys, candidatePath);
	if (existing < 0) {
		return false;
	}
	if (overwrite) {
		promoteExisting(mountedKeys[existing]);
	}
	loaded = true;
	fprintf(stderr, "[ARCHIVES] already mounted as '%s', not reopening '%s'%s\n",
		mountedKeys[existing].c_str(), candidatePath, overwrite ? " (moved to the front for -mod)" : "");
	return true;
}

} // namespace GXArchiveMount
