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

// FILE: GXCrashLog.cpp ///////////////////////////////////////////////////////
// See GXCrashLog.h. No engine headers on purpose: the
// writer runs inside a signal handler, and scripts/test/crash-log-test.sh compiles this file alone.
///////////////////////////////////////////////////////////////////////////////

#include "GXCrashLog.h"

#include <atomic>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
static const char kSep = '\\';
#else
#include <dlfcn.h>
#include <errno.h>
#ifndef __ANDROID__
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/loader.h>
#else
#include <link.h>
#endif
static const char kSep = '/';
#ifndef __ANDROID__
static int s_pipe[2] = { -1, -1 };  // backtrace_symbols_fd -> scrub -> file
#endif
#endif

static char s_dir[1024];    // "<userdata>CrashLogs/"
static char s_head[512];    // "build: ...\nimage: ...\ndebugid: ...\n", fixed at install
static bool s_installed = false;

// The context block (GXCrashLog_SetContext): two copies, s_ctxCur the whole one. Trade-off: a second SetContext while a handler
// on another thread is still copying the first could hand it a torn block; the engine sets it at match changes, seconds apart.
static char s_ctx[2][4096];
static size_t s_ctxLen[2] = { 0, 0 };
static std::atomic<int> s_ctxCur(-1);
static std::atomic<int> s_ctxReaders[2];	// handlers writing each copy out: SetContext never refills one in use
static std::atomic<unsigned> s_frame(0), s_hz(0);

// ---------------------------------------------------------------------------
// Scrub. The one privacy property of the file: no directory ever reaches it.
// ---------------------------------------------------------------------------

static bool isDelim(char c)
{
	switch (c) {
		case ' ': case '\t': case '\n': case '\r': case '(': case ')': case '[': case ']':
		case '<': case '>': case '"': case '\'': case ',': case ';': case '=':
			return true;
		default:
			return false;
	}
}

size_t GXCrashLog_Scrub(char *s, size_t n)
{
	size_t out = 0, tok = 0;  // tok: where the current token starts in the output
	for (size_t i = 0; i < n; ++i) {
		const char c = s[i];
		if (c == '/' || c == '\\') { out = tok; continue; }  // drop the token so far, separator included
		s[out++] = c;
		if (isDelim(c)) tok = out;
	}
	return out;
}

// ---------------------------------------------------------------------------
// A fixed buffer and three appenders. No printf: the POSIX caller is a signal handler.
// ---------------------------------------------------------------------------

struct Buf { char b[2048]; size_t n; };

static void put(Buf &b, const char *s)
{
	while (s != nullptr && *s != '\0' && b.n < sizeof(b.b)) b.b[b.n++] = *s++;
}

static void putNum(Buf &b, unsigned long long v, unsigned base, int width)
{
	char t[32];
	int i = 0;
	do { t[i++] = "0123456789abcdef"[v % base]; v /= base; } while (v != 0 && i < 32);
	while (i < width && i < 32) t[i++] = '0';
	while (i > 0) { char c = t[--i]; if (b.n < sizeof(b.b)) b.b[b.n++] = c; }
}

static void putHexUpper(Buf &b, unsigned long long v, int width)
{
	char t[16];
	int i = 0;
	do { t[i++] = "0123456789ABCDEF"[v % 16]; v /= 16; } while (v != 0 && i < 16);
	while (i < width && i < 16) t[i++] = '0';
	while (i > 0) { char c = t[--i]; if (b.n < sizeof(b.b)) b.b[b.n++] = c; }
}

static const char *baseName(const char *p)
{
	const char *r = p;
	for (; p != nullptr && *p != '\0'; ++p) if (*p == '/' || *p == '\\') r = p + 1;
	return r;
}

// ---------------------------------------------------------------------------
// The main image's own id, "debugid: <image> <id>": what the publish step keys the binary's function table by
// (scripts/tooling/crash-symbols.py reads the same id from the file), so the panel names this exact binary's frames.
// Windows: the CodeView RSDS record (GUID as Breakpad prints it, then the age); Apple: LC_UUID; Linux: the GNU build-id.
// ---------------------------------------------------------------------------

#ifdef _WIN32
static void putDebugId(Buf &h)
{
	HMODULE m = GetModuleHandleA(nullptr);
	char name[MAX_PATH];
	const DWORD len = GetModuleFileNameA(m, name, MAX_PATH);
	if (m == nullptr || len == 0 || len >= MAX_PATH) return;
	name[len] = '\0';
	const BYTE *base = (const BYTE *)m;
	const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
	const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE) return;
	const IMAGE_DATA_DIRECTORY &dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
	const IMAGE_DEBUG_DIRECTORY *dbg = (const IMAGE_DEBUG_DIRECTORY *)(base + dd.VirtualAddress);
	for (DWORD i = 0; dd.VirtualAddress != 0 && i < dd.Size / sizeof(*dbg); ++i) {
		if (dbg[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || dbg[i].AddressOfRawData == 0 || dbg[i].SizeOfData < 24) continue;
		const BYTE *cv = base + dbg[i].AddressOfRawData;
		if (memcmp(cv, "RSDS", 4) != 0) continue;
		uint32_t d1, age;
		uint16_t d2, d3;
		memcpy(&d1, cv + 4, 4); memcpy(&d2, cv + 8, 2); memcpy(&d3, cv + 10, 2); memcpy(&age, cv + 20, 4);
		put(h, "debugid: ");
		put(h, baseName(name));
		put(h, " ");
		putHexUpper(h, d1, 8); putHexUpper(h, d2, 4); putHexUpper(h, d3, 4);
		for (int k = 0; k < 8; ++k) putHexUpper(h, cv[12 + k], 2);
		putHexUpper(h, age, 1);
		put(h, "\n");
		return;
	}
}
#elif defined(__APPLE__)
static void putDebugId(Buf &h, const Dl_info &info)
{
	const mach_header_64 *mh = (const mach_header_64 *)info.dli_fbase;
	if (mh == nullptr || mh->magic != MH_MAGIC_64) return;
	const load_command *lc = (const load_command *)(mh + 1);
	for (uint32_t i = 0; i < mh->ncmds; ++i, lc = (const load_command *)((const char *)lc + lc->cmdsize)) {
		if (lc->cmd != LC_UUID) continue;
		const uuid_command *u = (const uuid_command *)lc;
		put(h, "debugid: ");
		put(h, baseName(info.dli_fname));
		put(h, " ");
		for (int k = 0; k < 16; ++k) putHexUpper(h, u->uuid[k], 2);
		put(h, "\n");
		return;
	}
}
#else
struct IdFind { uintptr_t addr; Buf *h; const char *image; };
static int findBuildId(struct dl_phdr_info *pi, size_t, void *p)
{
	IdFind *f = (IdFind *)p;
	bool mine = false;
	for (int i = 0; i < pi->dlpi_phnum; ++i) {
		const ElfW(Phdr) &ph = pi->dlpi_phdr[i];
		if (ph.p_type == PT_LOAD && f->addr >= pi->dlpi_addr + ph.p_vaddr && f->addr < pi->dlpi_addr + ph.p_vaddr + ph.p_memsz) mine = true;
	}
	if (!mine) return 0;
	for (int i = 0; i < pi->dlpi_phnum; ++i) {
		const ElfW(Phdr) &ph = pi->dlpi_phdr[i];
		if (ph.p_type != PT_NOTE) continue;
		const unsigned char *n = (const unsigned char *)(pi->dlpi_addr + ph.p_vaddr), *end = n + ph.p_memsz;
		while (n + 12 <= end) {
			uint32_t namesz, descsz, type;
			memcpy(&namesz, n, 4); memcpy(&descsz, n + 4, 4); memcpy(&type, n + 8, 4);
			const unsigned char *name = n + 12, *desc = name + ((namesz + 3) & ~3u);
			if (desc + descsz > end) break;
			if (type == NT_GNU_BUILD_ID && namesz == 4 && memcmp(name, "GNU", 4) == 0) {
				put(*f->h, "debugid: ");
				put(*f->h, f->image);
				put(*f->h, " ");
				for (uint32_t k = 0; k < descsz; ++k) putNum(*f->h, desc[k], 16, 2);
				put(*f->h, "\n");
				return 1;
			}
			n = desc + ((descsz + 3) & ~3u);
		}
	}
	return 1;
}
static void putDebugId(Buf &h, const Dl_info &info)
{
	IdFind f = { (uintptr_t)&GXCrashLog_Install, &h, baseName(info.dli_fname) };
	dl_iterate_phdr(findBuildId, &f);
}
#endif

void GXCrashLog_SetContext(const char *lines)
{
	const int next = s_ctxCur.load() == 0 ? 1 : 0;
	if (s_ctxReaders[next].load() > 0) return;	// a crash is being written from that copy: keep the current one
	size_t n = lines != nullptr ? strlen(lines) : 0;
	if (n > sizeof(s_ctx[0])) n = sizeof(s_ctx[0]);
	while (n > 0 && lines[n - 1] != '\n') --n;	// whole lines only: one cut by the buffer is dropped
	if (n > 0) memcpy(s_ctx[next], lines, n);
	s_ctxLen[next] = n;
	s_ctxCur.store(next);
}

void GXCrashLog_SetFrame(unsigned frame, unsigned hz)
{
	s_frame.store(frame);
	s_hz.store(hz);
}

// ---------------------------------------------------------------------------

bool GXCrashLog_Install(const char *dir, const char *build)
{
	if (s_installed || dir == nullptr || dir[0] == '\0') return false;
	Buf d = {};
	put(d, dir);
	put(d, "CrashLogs");
	if (d.n + 2 >= sizeof(s_dir)) return false;
	memcpy(s_dir, d.b, d.n);
	s_dir[d.n] = '\0';
#ifdef _WIN32
	if (!CreateDirectoryA(s_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
#else
	// Private: a log is written before the launcher redacts it. The
	// chmod covers a folder an earlier build made 0755.
	if (mkdir(s_dir, 0700) != 0 && errno != EEXIST) return false;
	(void)chmod(s_dir, 0700);
#ifndef __ANDROID__
	if (pipe(s_pipe) != 0) return false;
	fcntl(s_pipe[0], F_SETFL, fcntl(s_pipe[0], F_GETFL) | O_NONBLOCK);
	fcntl(s_pipe[0], F_SETFD, FD_CLOEXEC);
	fcntl(s_pipe[1], F_SETFD, FD_CLOEXEC);
	// Warm the unwinder here, where allocating is allowed (glibc dlopens libgcc on first use).
	void *warm[4];
	(void)backtrace(warm, 4);
#endif
#endif
	s_dir[d.n] = kSep;
	s_dir[d.n + 1] = '\0';

	Buf h = {};
	put(h, "build: ");
	put(h, build);
	put(h, "\n");
#ifdef _WIN32
	putDebugId(h);
#else
	// Where the executable was loaded, so an address in the backtrace can be symbolised without
	// the OS's own report. Basename only, like everything else in the file.
	Dl_info info;
	if (dladdr((void *)&GXCrashLog_Install, &info) != 0 && info.dli_fname != nullptr) {
		put(h, "image: ");
		put(h, baseName(info.dli_fname));
		put(h, " base 0x");
		putNum(h, (unsigned long long)(uintptr_t)info.dli_fbase, 16, 1);
		put(h, "\n");
		putDebugId(h, info);
	}
#endif
	const size_t hn = h.n < sizeof(s_head) - 1 ? h.n : sizeof(s_head) - 1;
	memcpy(s_head, h.b, hn);
	s_head[hn] = '\0';
	s_installed = true;
	return true;
}

// crash-<10-digit unix time>-<pid>.txt: sorts by time, and is the only shape the launcher lists.
static bool crashLogPath(Buf &p, unsigned long long stamp)
{
	p.n = 0;
	put(p, s_dir);
	put(p, "crash-");
	putNum(p, stamp, 10, 10);
	put(p, "-");
#ifdef _WIN32
	putNum(p, GetCurrentProcessId(), 10, 1);
#else
	putNum(p, (unsigned long long)getpid(), 10, 1);
#endif
	put(p, ".txt");
	if (p.n >= sizeof(p.b)) return false;
	p.b[p.n] = '\0';
	return true;
}

// A process can write more than one: a stopped save load writes one
// and plays on (SaveLoadFeedback.cpp), and a real crash in the same second would then find its name
// taken. A taken name moves the stamp on a second, a few times, rather than lose the log; the header's
// time: line stays the true one.
static const int kNameTries = 8;

bool GXCrashLog_Write(const char *reason, void *const *frames, int n)
{
	if (!s_installed) return false;
	const unsigned long long now = (unsigned long long)time(nullptr);
	Buf p = {};

	Buf h = {};
	put(h, "GXCRASH1\n");
	put(h, s_head);
	put(h, "reason: ");
	put(h, reason);
	put(h, "\ntime: ");
	putNum(h, now, 10, 1);
	put(h, "\n");
	// Then the context block as the engine last set it, and the frame (GXCrashLog_SetContext / _SetFrame), then the stack.
	// Count this handler on the current copy, then check it is still current: with one writer (the main thread), a copy counted
	// while current is never refilled until every handler on it is done - two crashing threads each count their own. Three tries;
	// past them the log goes without context rather than with a torn one.
	struct Reader { int c = -1; ~Reader() { if (c >= 0) s_ctxReaders[c].fetch_sub(1); } } reader;	// every return below
	int c = -1;
	for (int k = 0; k < 3 && c < 0; ++k) {
		const int cur = s_ctxCur.load();
		if (cur < 0) break;
		s_ctxReaders[cur].fetch_add(1);
		if (s_ctxCur.load() == cur) { c = cur; reader.c = cur; }
		else s_ctxReaders[cur].fetch_sub(1);
	}
	const char *ctx = c >= 0 ? s_ctx[c] : "";
	const size_t ctxLen = c >= 0 ? s_ctxLen[c] : 0;
	Buf t = {};
	const unsigned frame = s_frame.load(), hz = s_hz.load();
	if (hz != 0) {
		put(t, "frame: ");
		putNum(t, frame, 10, 1);
		put(t, " hz ");
		putNum(t, hz, 10, 1);
		put(t, "\n");
	}
	put(t, "backtrace:\n");

#ifdef _WIN32
	HANDLE f = INVALID_HANDLE_VALUE;
	for (int k = 0; k < kNameTries && f == INVALID_HANDLE_VALUE; ++k) {
		if (!crashLogPath(p, now + (unsigned long long)k)) return false;
		f = CreateFileA(p.b, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (f == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) return false;
	}
	if (f == INVALID_HANDLE_VALUE) return false;
	DWORD w = 0;
	WriteFile(f, h.b, (DWORD)h.n, &w, nullptr);
	if (ctxLen > 0) WriteFile(f, ctx, (DWORD)ctxLen, &w, nullptr);
	WriteFile(f, t.b, (DWORD)t.n, &w, nullptr);
	for (int i = 0; i < n; ++i) {
		// module basename + offset: what a PDB symbolises, and no path.
		Buf l = {};
		HMODULE m = nullptr;
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCSTR)frames[i], &m) && m != nullptr) {
			char name[MAX_PATH];
			const DWORD len = GetModuleFileNameA(m, name, MAX_PATH);
			name[len < MAX_PATH ? len : MAX_PATH - 1] = '\0';
			put(l, baseName(name));
			put(l, "+0x");
			putNum(l, (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)m), 16, 1);
		} else {
			put(l, "0x");
			putNum(l, (unsigned long long)(uintptr_t)frames[i], 16, 1);
		}
		put(l, "\n");
		WriteFile(f, l.b, (DWORD)l.n, &w, nullptr);
	}
	WriteFile(f, "end\n", 4, &w, nullptr);
	CloseHandle(f);
	return true;
#else
	int fd = -1;
	for (int k = 0; k < kNameTries && fd < 0; ++k) {
		if (!crashLogPath(p, now + (unsigned long long)k)) return false;
		fd = open(p.b, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd < 0 && errno != EEXIST) return false;
	}
	if (fd < 0) return false;
	(void)!write(fd, h.b, h.n);
	if (ctxLen > 0) (void)!write(fd, ctx, ctxLen);
	(void)!write(fd, t.b, t.n);
#ifndef __ANDROID__
	for (int i = 0; i < n; ++i) {
		// One frame at a time, so one read always holds the whole line and a path is never split
		// across two scrub calls. Trade-off: a single symbol line over 4 KiB would be split and its
		// head written unscrubbed; mangled template names have not come close.
		backtrace_symbols_fd(&frames[i], 1, s_pipe[1]);
		char line[4096];
		ssize_t r;
		while ((r = read(s_pipe[0], line, sizeof(line))) > 0) {
			(void)!write(fd, line, GXCrashLog_Scrub(line, (size_t)r));
		}
	}
#endif
	(void)!write(fd, "end\n", 4);
	close(fd);
	return true;
#endif
}
