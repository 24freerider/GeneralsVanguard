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

// GeneralsX: The ReleaseCrash box for an INI data error (issue #3). Every mod crash
// reached the Windows "Technical Difficulties..." box with EA's retail text about viruses and overheated hardware, which
// names neither the file nor the likely cause, so players could report only the title. Engine-free:
// scripts/test/crash-text-test.cpp.

#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

// Fills `out` with the box text and returns true when `reason` is an INI data error - INI.cpp's "Error parsing INI file
// '<file>' (Line: '<entry>')" or "[LINE: n - FILE: '<file>'] Error reading field ..." - and false for any other reason,
// whose box keeps EA's text. `crashFile` is the ReleaseCrashInfo.txt just written, or null when it could not be.
inline bool gxIniCrashText(char *out, size_t outSize, const char *reason, const char *crashFile)
{
	if (out == nullptr || outSize == 0 || reason == nullptr)
	{
		return false;
	}
	const char *file = strstr(reason, "INI file '");
	if (file != nullptr)
	{
		file += strlen("INI file '");
	}
	else if ((file = strstr(reason, "FILE: '")) != nullptr)
	{
		file += strlen("FILE: '");
	}
	const char *fileEnd = file != nullptr ? strchr(file, '\'') : nullptr;
	if (fileEnd == nullptr || fileEnd == file)
	{
		return false;
	}

	// the block that failed, "(Line: 'Object Foo ')" with the parser's trailing blank trimmed
	const char *entry = strstr(fileEnd, "(Line: '");
	const char *entryEnd = nullptr;
	if (entry != nullptr)
	{
		entry += strlen("(Line: '");
		entryEnd = strstr(entry, "')");
		while (entryEnd != nullptr && entryEnd > entry && (entryEnd[-1] == ' ' || entryEnd[-1] == '\t'))
		{
			--entryEnd;
		}
	}
	const bool haveEntry = entryEnd != nullptr && entryEnd > entry;
	const bool haveCrashFile = crashFile != nullptr && crashFile[0] != '\0';

	snprintf(out, outSize,
		"Generals Vanguard could not read one of its data files and has to close.\n"
		"\n"
		"    File:   %.*s\n"
		"%s%.*s%s"
		"\n"
		"This is usually caused by a mod. If you picked one in the launcher, start without it to check that the game "
		"works, then reinstall the mod the way its readme says. If you did not pick one, a mod's installer may have put "
		".big files in your Zero Hour folder: move them out.\n"
		"\n"
		"To get help, open the launcher, go to Options > Diagnostics, press MAKE ZIP and send us the zip.%s%s",
		(int)(fileEnd - file), file,
		haveEntry ? "    Entry:  " : "", haveEntry ? (int)(entryEnd - entry) : 0, haveEntry ? entry : "", haveEntry ? "\n" : "",
		haveCrashFile ? " The full error is saved in:\n    " : "", haveCrashFile ? crashFile : "");
	return true;
}
