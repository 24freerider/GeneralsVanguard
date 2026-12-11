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

/*
** SDL3Main.cpp
**
** Entry point for Linux builds using SDL3 windowing and DXVK graphics.
**
** TheSuperHackers @feature CnC_Generals_Linux 07/02/2026
** Entry point replaces WinMain() for Linux builds.
** Instantiates SDL3GameEngine and calls GameMain().
*/

#ifndef _WIN32

// SYSTEM INCLUDES
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#ifdef GX_RENDER_NATIVE
#include "VkWsi.h"	// sdl3PreferVulkanLoader
#include "W3DDevice/GameClient/GxNativeInstall.h"	// FlushFinalStats
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#include <SDL3/SDL_main.h>
#endif
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
#include <cerrno>
#include <sys/stat.h>
#include <fcntl.h>
#include <filesystem>
#include <string>
#endif
#include <cstdlib>
#include <cctype>
#include <filesystem>        // the DXVK folder, on every POSIX target
#include <initializer_list>
#include <string>
#include <system_error>
#include <cstring>
#include <cstdio>
#include <unistd.h>   // _exit()
#include <dlfcn.h>
#include <dirent.h>
#include <strings.h>  // strcasecmp
#include <glob.h>     // glob() for Vulkan ICD discovery

// USER INCLUDES (match WinMain.cpp pattern)
#include "Lib/BaseType.h"
#include "Common/CommandLine.h"
#include "Common/CriticalSection.h"
#include "Common/GlobalData.h"
#include "Common/GameEngine.h"
#include "Common/GameMemory.h"
#include "Common/Debug.h"
#include "Common/version.h"  // GeneralsX: Version class + TheVersion extern
#include "GXStderrLog.h"     // desync evidence on disk
#include "GXCrashLog.h"      // one crash log per crash, in our folder
#ifdef __ANDROID__
#include "GXAndroidGraphics.h"
#endif
#include "SDL3Device/GameClient/GXTouchPan.h"  // Android one-finger map scroll
#include "GameClient/SaveLoadFeedback.h"  // TheGXCrashLogWriter
#include "gitinfo.h"
#include "GameClient/GXEnvAllowList.h"  // GeneralsX: shipped builds ignore every GX_* not on the list
#include "GameClient/GXUserDataDir.h"  // GX_USERDATA_DIR (iOS Options.ini seed)
#include "WWLib/gxproductdir.h"  // GeneralsX: GeneralsVanguard or GeneralsX
#include "GameLogic/GXHookTimer.h"  // GX_HOOK_FLUSH_ALL before _exit (test-instruments builds)
#include "SDL3GameEngine.h"

// DXVK WSI
#define DXVK_WSI_SDL3 1
#include <wsi/native_wsi.h>

// CRITICAL SECTIONS (Linux needs these too)

// Crash backtrace handlers for Linux and macOS as well as iOS, installed once the user-data folder is known.
// A bare Linux kernel fault record is error-prone to symbolise by hand: the binary is PIE, so add the segment vaddr.
#if !defined(_WIN32) && !defined(__ANDROID__)
#define GX_HAVE_CRASH_BACKTRACE 1
#endif

#if defined(GX_HAVE_CRASH_BACKTRACE)
#include <csignal>
#include <execinfo.h>
#include <exception>

// Fatal-signal handlers write a backtrace into the session log (Documents on iOS, stderr on Linux).
// Must be async-signal-safe: raw write(), no printf or malloc. glibc's first backtrace() dlopens libgcc and
// allocates, so installCrashHandlers() forces that at startup. Linux frames print as GeneralsXZH(+0xOFFSET),
// an offset already relative to the image base, so addr2line takes it directly with no PIE arithmetic.
static int s_crashLogFd = -1;

static void crashWrite(const char *s)
{
	if (s_crashLogFd >= 0) { (void)!write(s_crashLogFd, s, strlen(s)); }
	(void)!write(STDERR_FILENO, s, strlen(s));
}

static void crashSignalHandler(int sig)
{
	const char *name = "UNKNOWN";
	switch (sig) {
		case SIGSEGV: name = "SIGSEGV (invalid memory access)";      break;
		case SIGBUS:  name = "SIGBUS (bad memory alignment/access)"; break;
		case SIGABRT: name = "SIGABRT (abort / failed assertion)";   break;
		case SIGILL:  name = "SIGILL (illegal instruction)";         break;
		case SIGFPE:  name = "SIGFPE (arithmetic error)";            break;
		case SIGTRAP: name = "SIGTRAP (trap)";                       break;
		default: break;
	}
	// Lines still queued for the stderr pump go out before ours.
	GXStderrLog_Settle();
	void *frames[64];
	const int n = backtrace(frames, 64);
	// The crash's own file first: the stderr mirror below is
	// rotated by the next launch, this one is kept until the launcher has asked about it.
	GXCrashLog_Write(name, frames, n);

	crashWrite("\nFATAL: caught ");
	crashWrite(name);
	crashWrite("\nFATAL: backtrace follows\n");
	if (s_crashLogFd >= 0) backtrace_symbols_fd(frames, n, s_crashLogFd);
	backtrace_symbols_fd(frames, n, STDERR_FILENO);
	crashWrite("FATAL: end of backtrace\n");

	// Restore the default action and re-raise so the OS still records its own
	// crash report (Settings > Privacy & Security > Analytics Data).
	signal(sig, SIG_DFL);
	raise(sig);
}

static void crashTerminateHandler()
{
	GXStderrLog_Settle();  // queued lines first, as above
	void *frames[64];
	const int n = backtrace(frames, 64);
	GXCrashLog_Write("std::terminate (unhandled C++ exception)", frames, n);
	crashWrite("\nFATAL: std::terminate (unhandled C++ exception)\n");
	if (s_crashLogFd >= 0) backtrace_symbols_fd(frames, n, s_crashLogFd);
	backtrace_symbols_fd(frames, n, STDERR_FILENO);
	crashWrite("FATAL: end of backtrace\n");
	// abort(), not _exit(1), now that macOS and Linux install
	// this too: an unhandled exception has always ended there in SIGABRT, which harnesses and the
	// OS crash report both key on. SIG_DFL first so the SIGABRT handler does not log it twice.
	signal(SIGABRT, SIG_DFL);
	abort();
}

static void installCrashHandlers()
{
	// Force the unwinder to load NOW, while we are still allowed to allocate. On glibc the
	// first backtrace() dlopens libgcc; doing that for the first time inside a SIGSEGV
	// handler is how a crash reporter turns a crash into a hang or a second crash.
	{
		void *warm[4];
		(void)backtrace(warm, 4);
	}

	const int sigs[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP };
	for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); ++i) {
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = crashSignalHandler;
		sa.sa_flags = SA_RESETHAND | SA_NODEFER;
		sigemptyset(&sa.sa_mask);
		sigaction(sigs[i], &sa, nullptr);
	}
	std::set_terminate(crashTerminateHandler);
}

#endif // GX_HAVE_CRASH_BACKTRACE

// "GeneralsXZH <commit> <platform> <arch>": the header line of every crash log (GXCrashLog.h).
static const char *crashBuildLine()
{
	static char line[160];
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
	const char *platform = "ios";
#elif defined(__ANDROID__)
	const char *platform = "android";
#elif defined(__APPLE__)
	const char *platform = "macos";
#else
	const char *platform = "linux";
#endif
#if defined(__aarch64__) || defined(__arm64__)
	const char *arch = "arm64";
#elif defined(__x86_64__)
	const char *arch = "x86_64";
#else
	const char *arch = "other";
#endif
	snprintf(line, sizeof(line), "GeneralsXZH %s%s %s %s", GitShortSHA1, GitUncommittedChanges ? "~" : "", platform, arch);
	return line;
}

static CriticalSection critSec1;
static CriticalSection critSec2;
static CriticalSection critSec3;
static CriticalSection critSec4;
static CriticalSection critSec5;

// GLOBAL COMMAND LINE ARGUMENTS
// TheSuperHackers @build felipebraz 13/02/2026
// Store argc/argv from main() for use by CommandLine.cpp parseCommandLine() on Linux
// Windows provides these automatically; Linux needs explicit globals
int __argc = 0;          ///< global argument count
char** __argv = nullptr; ///< global argument vector

// GLOBAL WINDOW HANDLE
// TheSuperHackers @build felipebraz 13/02/2026
// ApplicationHWnd is declared extern in GeneralsMD/Code/Main/WinMain.h
// On Linux, we cast SDL_Window* to HWND type for compatibility
HWND ApplicationHWnd = nullptr;  ///< our application window handle

// GLOBAL SDL3 WINDOW
// GeneralsX @feature felipebraz 16/02/2026
// SDL3 window created in main() before GameMain(), stored globally for engine access
SDL_Window* TheSDL3Window = nullptr;

// GAME TEXT FILE PATHS
// TheSuperHackers @build felipebraz 13/02/2026
// GameText.cpp uses these paths to load CSF and STR files (game localization)
// Format %s is replaced with language code in GameTextManager::init()
// GeneralsX: Fix case-sensitivity on Linux (generals.csf vs Generals.csf)
const Char *g_csfFile = "data/%s/generals.csf";  ///< CSF file path (lowercase for Linux compatibility)
const Char *g_strFile = "data/Generals.str";     ///< STR file path

// Extern declarations (from GameMain.cpp)
extern Int GameMain();

#ifndef __ANDROID__
/**
 * FilterSoftwareVulkanICDs
 *
 * Sets VK_DRIVER_FILES to only hardware Vulkan ICDs, excluding LLVMpipe/lavapipe.
 *
 * Workaround for Mesa/LLVM 20.x bug: libvulkan_lvp.so (LLVMpipe Vulkan ICD) crashes
 * during dlopen() static initialization with a null-ptr deref in llvm::Regex::Regex().
 * The Vulkan loader loads ALL ICDs found in the ICD directories when
 * vkEnumerateInstanceExtensionProperties() is called, which triggers the crash.
 * Filtering hardware-only ICDs via VK_DRIVER_FILES prevents loading libvulkan_lvp.so.
 *
 * Only applied when neither VK_DRIVER_FILES nor VK_ICD_FILENAMES is already set,
 * so the user can always override by setting those variables externally.
 *
 * GeneralsX:
 */
static void FilterSoftwareVulkanICDs()
{
	if (getenv("VK_DRIVER_FILES") || getenv("VK_ICD_FILENAMES")) {
		return;
	}

	auto icd_is_software = [](const char *name) -> bool {
		char low[256] = "";
		for (int i = 0; name[i] && i < 255; ++i) {
			low[i] = (char)tolower((unsigned char)name[i]);
		}
		return strstr(low, "lvp") || strstr(low, "lavapipe") || strstr(low, "softpipe") || strstr(low, "llvmpipe");
	};

	static char hw_icds[4096] = "";
	const char *patterns[] = {
		"/usr/share/vulkan/icd.d/*.json",
		"/etc/vulkan/icd.d/*.json",
		nullptr
	};

	glob_t gl = {};
	int gflags = 0;
	for (int i = 0; patterns[i]; ++i) {
		if (glob(patterns[i], gflags, nullptr, &gl) == 0) {
			gflags = GLOB_APPEND;
		}
	}

	bool found_hw = false;
	for (size_t i = 0; i < gl.gl_pathc; ++i) {
		const char *path = gl.gl_pathv[i];
		const char *base = strrchr(path, '/');
		base = base ? base + 1 : path;
		if (icd_is_software(base)) {
			fprintf(stderr, "INFO: Vulkan ICD filter: skipping software ICD '%s'\n", base);
			continue;
		}
		if (found_hw) {
			strncat(hw_icds, ":", sizeof(hw_icds) - strlen(hw_icds) - 1);
		}
		strncat(hw_icds, path, sizeof(hw_icds) - strlen(hw_icds) - 1);
		found_hw = true;
	}
	globfree(&gl);

	if (found_hw) {
		setenv("VK_DRIVER_FILES", hw_icds, 1);
		fprintf(stderr, "INFO: Vulkan ICD filter: VK_DRIVER_FILES=%s\n", hw_icds);
	} else {
		fprintf(stderr, "WARNING: Vulkan ICD filter: no hardware ICDs found, LLVMpipe exclusion skipped\n");
		fprintf(stderr, "WARNING: If startup crashes in libvulkan_lvp.so, set VK_DRIVER_FILES manually\n");
	}
}

/**
 * Sets ALSOFT_DRIVERS to skip PipeWire, so openal-soft falls back to pulse/alsa.
 * Workaround for an openal-soft PipeWire backend segfault in alcOpenDevice().
 * openal-soft reads ALSOFT_DRIVERS in a static constructor before main(), so this only helps lazy-init builds;
 * the launch scripts set it authoritatively. Does nothing when ALSOFT_DRIVERS is already set.
 */
static void FilterPipeWireOpenAL()
{
	// PipeWire/OpenAL workaround is Linux-only; keep macOS CoreAudio backend selection untouched.
	#if defined(__linux__)
	// Crash: alcOpenDevice() hits 'movaps %xmm1,0x26260(%rbx)' — SSE movaps requires
	// 16-byte alignment; a misaligned ALCdevice struct faults regardless of backend.
	// Disabling CPU extensions forces openal-soft to use scalar code that has no
	// alignment requirements. Also exclude pipewire which has its own crash at
	// device-open time on PipeWire 1.4.x.
	// NOTE: these env vars are authoritative only when set before the binary loads
	// (openal-soft reads them from a static constructor). The launch scripts set them
	// first; this is a best-effort fallback for lazy-init builds.
	if (!getenv("ALSOFT_DISABLE_CPU_EXTS")) {
		setenv("ALSOFT_DISABLE_CPU_EXTS", "all", 1);
		fprintf(stderr, "INFO: OpenAL: ALSOFT_DISABLE_CPU_EXTS=all (movaps alignment crash workaround)\n");
	}
	if (!getenv("ALSOFT_DRIVERS")) {
		setenv("ALSOFT_DRIVERS", "pulse,alsa,oss,jack,null,wave", 1);
		fprintf(stderr, "INFO: OpenAL: ALSOFT_DRIVERS=pulse,alsa,oss,jack,null,wave (pipewire excluded)\n");
	}
	#else
	fprintf(stderr, "INFO: OpenAL: keeping default driver selection on non-Linux platform\n");
	#endif
}

#endif // Desktop driver workarounds

/**
 * CreateGameEngine
 *
 * Factory function for SDL3GameEngine on Linux.
 * Called by GameMain() to instantiate platform-specific engine.
 *
 * @return SDL3GameEngine instance
 */
GameEngine *CreateGameEngine(void)
{
	fprintf(stderr, "INFO: CreateGameEngine() - Creating SDL3GameEngine for Linux\n");
	SDL3GameEngine *engine = NEW SDL3GameEngine();
	return engine;
}

// A2: a fresh install starts from the shipped pipeline record (resources/dxvk/seed: the
// DXVK state cache plus the fixed-function shader keys the patched Apple DXVK warms from, see
// LoadScreen::waitForPipelineWarmup), so even its first match compiles its pipelines during the load screen. Each file
// is copied only when absent: a player's own record grows from there and is never replaced. Before the d3d8 dylib
// creates its device, which is when DXVK reads both.
static void gxSeedDxvkCache(const char *seedDir)
{
	const char *cacheDir = getenv("DXVK_STATE_CACHE_PATH");
	if (seedDir == nullptr || *seedDir == '\0' || cacheDir == nullptr || *cacheDir == '\0')
		return;
	std::error_code dirError;
	std::filesystem::create_directories(cacheDir, dirError);	// a caller's DXVK_STATE_CACHE_PATH need not exist yet
	for (const char *name : { "GeneralsXZH.dxvk-cache", "GeneralsXZH.dxvk-ffkeys" })
	{
		const std::filesystem::path src = std::filesystem::path(seedDir) / name;
		const std::filesystem::path dst = std::filesystem::path(cacheDir) / name;
		std::error_code ec;
		if (std::filesystem::exists(dst, ec) || !std::filesystem::exists(src, ec))
			continue;
		std::filesystem::copy_file(src, dst, ec);
		fprintf(stderr, "[GXWARM] seeded %s from %s%s\n", dst.c_str(), seedDir, ec ? " FAILED" : "");
	}
}

/**
 * main
 *
 * Linux entry point (replaces WinMain on Windows).
 * Initializes subsystems and calls GameMain().
 *
 * @param argc Command line argument count
 * @param argv Command line arguments
 * @return Exit code (0 = success)
 */
int main(int argc, char* argv[])
{
	int exitcode = 1;
	// GeneralsX: a shipped build reads only the GX_* variables on its allow-list: first, before anything reads one
	gxScrubEnvironment();

#ifdef __ANDROID__
	const char *storage = SDL_GetAndroidInternalStoragePath();
	if (storage == nullptr || chdir((std::string(storage) + "/GameData").c_str()) != 0) {
		SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Could not open the imported game data");
		return 1;
	}
	const std::string profile = std::string(storage) + "/Profile";
	setenv(GX_USERDATA_DIR_ENV, profile.c_str(), 1);
	// Resolve the patch next to the retail data when the player supplies it.
	const std::string overlay = std::string(storage) + "/GameData/GeneralsXPatch";
	setenv("GENERALSX_PATCH_PATH", overlay.c_str(), 1);
	// Android allows one Vulkan surface per native window. Defer creation until after device probes.
	setenv("DXVK_CONFIG", "d3d9.deferSurfaceCreation = True", 0);
#endif

	// TheSuperHackers @build felipebraz 13/02/2026
	// Store command line arguments in globals for CommandLine.cpp parser
	__argc = argc;
	__argv = argv;

#if !defined(_WIN32) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
	// DXVK writes <exe>_d3d9.log and <exe>.dxvk-cache into the cwd, often a Zero Hour folder GeneralsX does not own.
	// DXVK_LOG_PATH / DXVK_STATE_CACHE_PATH are read lazily, so setting them here is in time; a caller's value wins.
	// The folder re-derives GlobalData's user-data root; foreign-folder-engine-test.sh check 5 pins the two together.
	{
		std::string dxvkDir;
		if (!gxUserDataDirOverride(dxvkDir))
		{
			const char *home = getenv("HOME");
#if defined(__APPLE__)
			if (home != nullptr && *home != '\0')
			{
				const std::string support = std::string(home) + "/Library/Application Support";
				dxvkDir = support + "/" + gxProductDirName(support) + "/GeneralsZH/";
			}
#else
			const char *xdg = getenv("XDG_DATA_HOME");
			if (xdg != nullptr && *xdg != '\0')
				dxvkDir = std::string(xdg) + "/" + gxProductDirName(xdg) + "/GeneralsZH/";
			else if (home != nullptr && *home != '\0')
			{
				const std::string share = std::string(home) + "/.local/share";
				dxvkDir = share + "/" + gxProductDirName(share) + "/GeneralsZH/";
			}
#endif
		}
		if (!dxvkDir.empty())
		{
			if (dxvkDir.back() != '/')
				dxvkDir += '/';
			dxvkDir += "dxvk/";
			std::error_code ec;
			std::filesystem::create_directories(dxvkDir, ec);
			// A caller's value is kept - but an EMPTY one is not a value: DXVK reads "" exactly as unset and
			// falls back to the cwd.
			for (const char *name : { "DXVK_LOG_PATH", "DXVK_STATE_CACHE_PATH" })
			{
				const char *had = getenv(name);
				if (had == nullptr || *had == '\0')
					setenv(name, dxvkDir.c_str(), 1);
			}
		}
		const char *logPath = getenv("DXVK_LOG_PATH");
		const char *cachePath = getenv("DXVK_STATE_CACHE_PATH");
		fprintf(stderr, "[GXDXVK] log=%s cache=%s\n", logPath ? logPath : "(unset)", cachePath ? cachePath : "(unset)");
		// The .app's run.sh names Resources/dxvk-seed; deploy-macos-zh.sh puts it in the game folder, the cwd here,
		// next to the dxvk.conf it deploys there.
		const char *seedDir = getenv("GX_DXVK_SEED_DIR");
		gxSeedDxvkCache(seedDir != nullptr ? seedDir : "dxvk-seed");
	}
#endif

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
	// Diagnostic capture: an icon-launched app's stderr goes nowhere we can read,
	// so mirror it to a file in Library/Caches (purgeable, not user-visible). This
	// lets us pull a full engine log after an on-device session — essential for
	// debugging mode-specific issues (e.g. Generals Challenge radar/scripts) that
	// only the user can reproduce. Pull with: devicectl ... copy from
	// Remove once the relevant bugs are fixed.
	{
		// Quiet DXVK at the source: the d3d8 layer's per-call warns (e.g. an
		// unimplemented render state set every frame) wrote hundreds of MB per
		// long session. The shipped dxvk.conf also sets logLevel=none; the env
		// covers modules that read it before the config.
		setenv("DXVK_LOG_LEVEL", "none", 0);

		// Use one MoltenVK: DXVK creates its VkInstance with Frameworks/MoltenVK.framework, so SDL must create the surface
		// through that copy, not the static libMoltenVK.a. Set only when the framework is present.
		// Nothing is printed here (the stderr mirror does not exist yet); the [GXMVK] line says which copy SDL got.
		{
			const char *base = SDL_GetBasePath();
			std::string mvk = std::string(base ? base : "") + "Frameworks/MoltenVK.framework/MoltenVK";
			if (base != nullptr && access(mvk.c_str(), R_OK) == 0)
				SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, mvk.c_str());
		}

		// Enable the network trace by default on iOS: an icon-launched app cannot be given GX_NET, so [GXSTALL], [GXNET]
		// and the LAN traces would never print. They tell a local hitch (iter_max_ms) from a late packet.
		// overwrite=0, so an explicit value wins. Cheap: [GXSTALL] fires per stall and the sink is capped at 8 MB.
		setenv("GX_NET", "1", 0);

		const char *diagHome = getenv("HOME");
		if (diagHome != nullptr) {
			// Documents, not Library/Caches (purgeable); Documents is reachable from the Files app (UIFileSharingEnabled).
			// Installed here rather than at the common call site because the iOS user-data path is not visible to the Files app.
			// The sink's policy (rotation, filter, 8 MB cap) is in GXStderrLog.cpp. Under GX_USERDATA_DIR it goes in that folder.
			if (GXStderrLog_Install(gxIosStderrLogDir(diagHome).c_str())) {
				// Hand the raw fd to the fatal-signal handlers: inside a signal handler
				// only write() is safe, so they cannot go through the FILE* sink.
				s_crashLogFd = GXStderrLog_GetFd();
			}
			// Beside it, in Documents/CrashLogs/, where the Files app reaches it.
			GXCrashLog_Install(gxIosStderrLogDir(diagHome).c_str(), crashBuildLine());
		}
		installCrashHandlers();
	}

	// The engine resolves all game data relative to the working directory.
	// Preferred layout: assets ship read-only INSIDE the signed app bundle
	// (<bundle>/GameData), the iOS-sanctioned home for app resources — the
	// install is then fully self-contained. Dev builds packaged without
	// assets fall back to the Documents folder (Files-app accessible).
	// User data (saves, Options.ini) always lives in Library/Application
	// Support via the engine's user-data path; never in the bundle.
	{
		const char *home = getenv("HOME");

		// <bundle>/GameData, derived from where this code actually lives.
		//
		// argv[0] is the process's main executable, which is NOT this app when it is
		// hosted inside another process — LiveContainer and similar containers
		// dlopen the target binary, so argv[0] names the host. GameData was then
		// never found and the game silently fell back to the host's Documents.
		// dladdr() reports the binary containing this function, which is right in
		// both the normal and the hosted case; argv[0] remains the fallback.
		char bundleData[1024] = {0};
		const char *imagePath = nullptr;
		{
			Dl_info dlInfo;
			if (dladdr((const void *)&main, &dlInfo) != 0 && dlInfo.dli_fname != nullptr) {
				imagePath = dlInfo.dli_fname;
			}
		}
		if (imagePath == nullptr && argc > 0) {
			imagePath = argv[0];
		}
		if (imagePath != nullptr) {
			const char *slash = strrchr(imagePath, '/');
			if (slash != nullptr) {
				const size_t dirLen = (size_t)(slash - imagePath);
				if (dirLen < sizeof(bundleData) - 16) {
					memcpy(bundleData, imagePath, dirLen);
					snprintf(bundleData + dirLen, sizeof(bundleData) - dirLen, "/GameData");
				}
			}
		}

		bool usingBundleData = false;
		if (bundleData[0] != '\0' && access(bundleData, R_OK) == 0) {
			if (chdir(bundleData) == 0) {
				usingBundleData = true;
				fprintf(stderr, "INFO: iOS working directory (bundle): %s\n", bundleData);
			}
		}
		if (!usingBundleData && home != nullptr) {
			char docs[1024];
			snprintf(docs, sizeof(docs), "%s/Documents", home);
			if (chdir(docs) != 0) {
				fprintf(stderr, "WARNING: chdir(%s) failed: %s\n", docs, strerror(errno));
			} else {
				fprintf(stderr, "INFO: iOS working directory (Documents): %s\n", docs);
			}
		}

		if (home != nullptr) {
			// Keep DXVK's shader cache in Library/Caches: purgeable under
			// storage pressure, excluded from iCloud backup, invisible in the
			// Files app. Must be set before the d3d8 dylib loads.
			char cacheDir[1024];
			snprintf(cacheDir, sizeof(cacheDir), "%s/Library/Caches", home);
			mkdir(cacheDir, 0755);
			setenv("DXVK_STATE_CACHE_PATH", cacheDir, 0);
			{
				const std::string seed = std::string(bundleData) + "/dxvk-seed";	// package-ios-zh.sh ships it
				const char *seedOverride = getenv("GX_DXVK_SEED_DIR");
				gxSeedDxvkCache(seedOverride != nullptr ? seedOverride : (bundleData[0] != '\0' ? seed.c_str() : nullptr));
			}

			{
				// Seed default settings on first run: full detail, instead of the 2003 GPU auto-detect that drops unknown GPUs to Low.
				// Not gated on running from the bundle: a code-only build runs from Documents.
				// Written into GX_USERDATA_DIR's folder when it applies (GameClient/GXUserDataDir.h), the one GlobalData uses.
				std::string userDataDir;
				if (!gxUserDataDirOverride(userDataDir))
				{
					const std::string support = std::string(home) + "/Library/Application Support";
					userDataDir = support + "/" + gxProductDirName(support) + "/GeneralsZH/";
				}
				const std::string optionsPath = userDataDir + "Options.ini";
				if (access(optionsPath.c_str(), F_OK) != 0 && access("DefaultOptions.ini", R_OK) == 0) {
					std::error_code fsError;
					std::filesystem::create_directories(userDataDir, fsError);
					std::filesystem::copy_file("DefaultOptions.ini", optionsPath, fsError);
					if (!fsError) {
						fprintf(stderr, "INFO: Seeded default Options.ini\n");
					}
				}

				// Seed Documents with the bundled assets once, and drop a marker.
				// A full build carries ~2.7 GB of data in the signed bundle; a code-only build (~100 MB) needs it in Documents.
				// Opt out by creating a file named "no-asset-seed" in Documents.
				{
					char docsSeed[1024];
					snprintf(docsSeed, sizeof(docsSeed), "%s/Documents", home);
					char seedMarker[1024];
					snprintf(seedMarker, sizeof(seedMarker), "%s/.assets-seeded", docsSeed);
					char optOut[1024];
					snprintf(optOut, sizeof(optOut), "%s/no-asset-seed", docsSeed);

					if (access(seedMarker, F_OK) != 0 && access(optOut, F_OK) != 0) {
						fprintf(stderr, "INFO: seeding Documents with bundled game data "
						                "(one time; enables ~100MB code-only updates)\n");
						fflush(stderr);
						std::error_code copyError;
						std::filesystem::copy(bundleData, docsSeed,
							std::filesystem::copy_options::recursive |
							std::filesystem::copy_options::overwrite_existing,
							copyError);
						if (copyError) {
							fprintf(stderr, "WARNING: asset seed failed: %s\n",
							        copyError.message().c_str());
						} else {
							FILE *m = fopen(seedMarker, "w");
							if (m != nullptr) { fclose(m); }
							fprintf(stderr, "INFO: asset seed complete\n");
						}
						fflush(stderr);
					}
				}

				// One-time tidy-up: remove asset copies from Documents now that
				// the bundle carries them. Guarded by a sentinel so it truly runs
				// once — Documents is exposed via the Files app, and anything the
				// user places there later (mods, custom maps) must never be touched.
				// "Maps" is deliberately NOT in the list: it is where user maps live.
				//
				// Skipped entirely once the seed above has run: those copies are now
				// deliberate, and deleting them would defeat the whole point.
				char docs[1024];
				snprintf(docs, sizeof(docs), "%s/Documents", home);
				char seededMarker[1024];
				snprintf(seededMarker, sizeof(seededMarker), "%s/.assets-seeded", docs);
				char sentinel[1024];
				snprintf(sentinel, sizeof(sentinel), "%s/.bundle-assets-tidied", docs);
				if (access(sentinel, F_OK) != 0 && access(seededMarker, F_OK) != 0) {
					std::error_code fsError;
					for (const auto &entry : std::filesystem::directory_iterator(docs, fsError)) {
						const std::string name = entry.path().filename().string();
						const bool isShippedAsset =
							(name.size() > 4 && name.compare(name.size() - 4, 4, ".big") == 0) ||
							name == "Data" || name == "Window" || name == "ZH_Generals" ||
							name == "fonts" || name == "_CommonRedist" ||
							name == "dxvk.conf" || name == "GeneralsXZH.dxvk-cache" ||
							name == "GeneralsXZH_d3d9.log";
						if (isShippedAsset) {
							fprintf(stderr, "INFO: tidy-up removing shipped asset copy: %s\n", name.c_str());
							std::error_code removeError;
							std::filesystem::remove_all(entry.path(), removeError);
						}
					}
					if (!fsError) {  // a failed scan must retry next launch, not fail closed forever
						FILE *s = fopen(sentinel, "w");
						if (s) fclose(s);
					}
				}
			}
		}
	}
#endif

	fprintf(stderr, "=================================================\n");
	fprintf(stderr, " Command & Conquer Generals: Zero Hour (Linux)\n");
	fprintf(stderr, " SDL3 + DXVK Build\n");
	fprintf(stderr, "=================================================\n\n");

	try {
		// Initialize critical sections (required by game engine)
		TheAsciiStringCriticalSection = &critSec1;
		TheUnicodeStringCriticalSection = &critSec2;
		TheDmaCriticalSection = &critSec3;
		TheMemoryPoolCriticalSection = &critSec4;
		TheDebugLogCriticalSection = &critSec5;

		// Initialize memory manager early (required by NEW operator)
		initMemoryManager();

		// GeneralsX: Initialize Version singleton
		// GameEngine::init() calls updateWindowTitle() which uses TheVersion
		// Must be created before GameMain() to avoid nullptr dereference
		TheVersion = NEW Version;

		// Parse command line (CommandLine class handles argc/argv internally)
		// TheSuperHackers @build felipebraz 10/02/2026 Phase 1.5
		// Store argc/argv for CommandLine parser to access via _NSGetArgc/_NSGetArgv or /proc/self/cmdline
		// For now, let CommandLine::parseCommandLineForStartup() handle this
		CommandLine::parseCommandLineForStartup();

		// Mirror stderr into the user-data folder: a Finder launch sends stderr to /dev/null, losing "[CRC] MISMATCH".
		// After parseCommandLineForStartup(), which constructs TheGlobalData, so getPath_UserData() is the real path.
		// Earlier output is not captured. No-op on iOS (its own sink) and Linux (stderr already captured).
		if (TheGlobalData != nullptr && GXStderrLog_Install(TheGlobalData->getPath_UserData().str())) {
			fprintf(stderr, "[gx] stderr mirror installed: %sgenerals-stderr.log\n",
				TheGlobalData->getPath_UserData().str());
#if !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
			// The [GXDXVK] line at the top of main() runs before this mirror
			// exists, so it never reached generals-stderr.log. Said again here.
			const char *dxvkLog = getenv("DXVK_LOG_PATH");
			const char *dxvkCache = getenv("DXVK_STATE_CACHE_PATH");
			fprintf(stderr, "[GXDXVK] log=%s cache=%s\n", dxvkLog ? dxvkLog : "(unset)", dxvkCache ? dxvkCache : "(unset)");
#endif
		}

#if !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
		// macOS and Linux: <userdata>/CrashLogs/, then the
		// handlers. iOS did both before GlobalData existed (above). A crash before this line still
		// reaches only the OS's own report, exactly as before.
		if (TheGlobalData != nullptr)
			GXCrashLog_Install(TheGlobalData->getPath_UserData().str(), crashBuildLine());
#ifdef GX_HAVE_CRASH_BACKTRACE
		s_crashLogFd = GXStderrLog_GetFd();  // -1 on Linux, which mirrors nothing
		installCrashHandlers();
#endif
#endif
		// The save gate writes a crash log for a load it stopped
		// because it would have crashed (SaveLoadFeedback.cpp); Core code reaches the writer through this.
		TheGXCrashLogWriter = GXCrashLog_Write;
		TheGXCrashLogContext = GXCrashLog_SetContext;	// GeneralsX: and where/on what it stopped
		TheGXCrashLogFrame = GXCrashLog_SetFrame;

		// Skip SDL3 window bootstrap for CLI/headless replay execution.
		const bool isHeadlessMode = (TheGlobalData != nullptr && TheGlobalData->m_headless);
		if (isHeadlessMode) {
			fprintf(stderr, "INFO: Headless mode detected, skipping SDL3 video/Vulkan window initialization\n");
		} else {

		// GeneralsX @bugfix felipebraz 16/02/2026
		// Initialize SDL3 and Vulkan BEFORE creating GameEngine (fighter19 pattern)
		// This prevents LLVM SIGSEGV crash during Vulkan driver enumeration
		// Must be done here, not in SDL3GameEngine::init() which is too late
		fprintf(stderr, "INFO: Initializing SDL3 video subsystem...\n");
		bool useVulkan = true;
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
		// All mouse events are synthesized by the gesture translator in
		// SDL3GameEngine.cpp; SDL's automatic touch->mouse synthesis would
		// double-deliver finger 1 and fight the two-finger pan logic.
		SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
#endif
#ifdef __ANDROID__
		useVulkan = GXAndroidUsesVulkan();
		const char *androidRenderer = getenv("VANGUARD_ANDROID_RENDERER");
		if (androidRenderer && strcmp(androidRenderer, "gles_angle") == 0) {
			SDL_SetHint(SDL_HINT_EGL_LIBRARY, "libEGL_angle.so");
			SDL_SetHint(SDL_HINT_OPENGL_LIBRARY, "libGLESv2_angle.so");
			setenv("ANGLE_FEATURE_OVERRIDES_DISABLED", "enablePreRotateSurfaces", 0);
		}
		if (!useVulkan)
			SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
		SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
		SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
		// A stylus (S Pen) is a mouse: tip = left button, barrel button = right button, hovering moves the cursor.
		// SDL would also send it as a finger, which the gesture translator would turn into a second click.
		SDL_SetHint(SDL_HINT_PEN_MOUSE_EVENTS, "1");
		SDL_SetHint(SDL_HINT_PEN_TOUCH_EVENTS, "0");
		// A resizable SDL window otherwise lets Android rotate the game into portrait,
		// overriding the activity's sensorLandscape.
		SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
		// Do not minimise on focus loss: the "auto" default minimises exclusive fullscreen on Cocoa, so alt-tab dropped the
		// window out of fullscreen, rebuilt the backbuffer at the wrong size and left the cursor grabbed to the small window.
		// Desktop fullscreen would avoid that but pillarboxes around the notch strip. Set before SDL_InitSubSystem.
		SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
			fprintf(stderr, "FATAL: Failed to initialize SDL3: %s\n", SDL_GetError());
			return 1;
		}
#ifdef __ANDROID__
		// One finger on the map scrolls it (Options.ini GXTouchOneFingerPan): a filter in front of the touch translator.
		GXTouchPanInstall();
#endif

		// Set DXVK WSI driver before loading Vulkan
		setenv("DXVK_WSI_DRIVER", "SDL3", 1);

#ifndef __ANDROID__
		// GeneralsX: Exclude LLVMpipe Vulkan ICD before loading Vulkan.
		// libvulkan_lvp.so crashes during static initialization with LLVM 20.x when the Vulkan
		// loader enumerates all ICDs. Restrict to hardware ICDs first.
		FilterSoftwareVulkanICDs();
		FilterPipeWireOpenAL();
#endif

#ifdef GX_RENDER_NATIVE
		// native-device session: name the Vulkan loader before SDL
		// loads Vulkan, so SDL and the native device share ONE Vulkan implementation; S8 then qualifies the outcome. Only when
		// the process asked for the native session - a classic launch keeps today's SDL choice byte for byte.
		// the first reader of the renderer switch (Options.ini GXRenderer, GX_RENDERER over it);
		// TheGlobalData exists since parseCommandLineForStartup, so the key is readable here and every later reader agrees.
		if (GxNative::Requested())
			GXRender::Vk::sdl3PreferVulkanLoader();
#endif

		// Load Vulkan library for DXVK DirectX8→Vulkan translation
		if (useVulkan)
			fprintf(stderr, "INFO: Loading Vulkan library...\n");
		if (useVulkan && !SDL_Vulkan_LoadLibrary(nullptr)) {
#ifdef __ANDROID__
			const std::string error = SDL_GetError();
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Vulkan initialization failed: %s", error.c_str());
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Generals Vanguard requires Vulkan",
			                         error.c_str(), nullptr);
			SDL_Quit();
			return 1;
#else
			fprintf(stderr, "WARNING: Failed to load Vulkan: %s\n", SDL_GetError());
			fprintf(stderr, "WARNING: Continuing without Vulkan (may use software rendering)\n");
#endif
		}
#ifdef __ANDROID__
		if (!useVulkan && !GXAndroidConfigureGles()) {
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "OpenGL ES setup failed: %s", SDL_GetError());
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Generals Vanguard", SDL_GetError(), nullptr);
			SDL_Quit();
			return 1;
		}
#endif
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
		// Which MoltenVK SDL got (see the SDL_HINT_VULKAN_LIBRARY note
		// above): the image its vkGetInstanceProcAddr lives in - Frameworks/MoltenVK.framework/MoltenVK when
		// SDL shares DXVK's copy, the executable when it fell back to the static one.
		{
			Dl_info mvkImage;
			const void *gipa = (const void *)SDL_Vulkan_GetVkGetInstanceProcAddr();
			fprintf(stderr, "[GXMVK] SDL Vulkan library: %s (the image SDL's vkGetInstanceProcAddr is in)\n",
				(gipa != nullptr && dladdr(gipa, &mvkImage) != 0 && mvkImage.dli_fname != nullptr)
					? mvkImage.dli_fname : "(unknown: Vulkan not loaded)");
		}
#endif

		// Create SDL3 window with Vulkan support
		const char *backendName = useVulkan ? "Vulkan" : "OpenGL ES";
		fprintf(stderr, "INFO: Creating SDL3 %s window...\n", backendName);
		Uint32 windowFlags = (useVulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL) | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN;
#if defined(__APPLE__)
		// Request a native-resolution Metal drawable. Without it the swapchain is built at point size and the
		// compositor upscales the window (blurry, oversized UI, tiny cursor). Needed on Retina Macs too; no-op at 1.0.
		windowFlags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
#ifdef __ANDROID__
		// GameActivity owns immersive mode. SDL's Android fullscreen request
		// synchronously waits for a Java surface resize during window creation.
		windowFlags &= ~SDL_WINDOW_HIDDEN;
		SDL_Log("Vanguard is creating the Android %s window", backendName);
#endif
		TheSDL3Window = SDL_CreateWindow(
			"Command & Conquer Generals: Zero Hour",
			1024, 768,  // Default resolution
			windowFlags
		);

		if (!TheSDL3Window) {
			fprintf(stderr, "FATAL: Failed to create SDL3 window: %s\n", SDL_GetError());
#ifdef __ANDROID__
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Android window creation failed: %s", SDL_GetError());
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Generals Vanguard",
			                         SDL_GetError(), nullptr);
#endif
			SDL_Quit();
			return 1;
		}

		// Store window handle globally (cast SDL_Window* to HWND for compatibility)
		ApplicationHWnd = (HWND)TheSDL3Window;
		fprintf(stderr, "INFO: SDL3 window created successfully\n");

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
		// Match the game's internal resolution to the phone screen's aspect ratio.
		// Without this the engine runs its 4:3 default inside the 19.5:9 display:
		// pillarboxed picture and a skewed window->game coordinate mapping. Height
		// stays at the engine's 600px design baseline (UI layouts assume >= 600);
		// width follows the real aspect. Injected as -xres/-yres argv entries so
		// the normal command-line path applies them (user-passed flags still win
		// because the parser lets later arguments override earlier ones... ours go
		// last, so only add them if the user didn't pass explicit -xres/-yres).
		{
			bool userSetRes = false;
			for (int i = 1; i < __argc; ++i) {
				if (strcmp(__argv[i], "-xres") == 0 || strcmp(__argv[i], "-yres") == 0) {
					userSetRes = true;
					break;
				}
			}
			// Use the pixel size of the high-density drawable: the game renders
			// 1:1 into the native-resolution swapchain, and fonts/UI rescale via
			// the engine's resolution-aware font scaling (GlobalLanguage).
			int winW = 0, winH = 0;
			SDL_GetWindowSizeInPixels(TheSDL3Window, &winW, &winH);
			if (!userSetRes && winW > 0 && winH > 0 && winW > winH) {
				static char xresVal[16], yresVal[16];
				static char xresFlag[] = "-xres";
				static char yresFlag[] = "-yres";
				const int yres = winH;
				int xres = winW;
				xres &= ~1;  // keep it even
				snprintf(xresVal, sizeof(xresVal), "%d", xres);
				snprintf(yresVal, sizeof(yresVal), "%d", yres);

				static char* newArgv[64];
				int n = 0;
				for (int i = 0; i < __argc && n < 59; ++i) {
					newArgv[n++] = __argv[i];
				}
				newArgv[n++] = xresFlag;
				newArgv[n++] = xresVal;
				newArgv[n++] = yresFlag;
				newArgv[n++] = yresVal;
				newArgv[n] = nullptr;
				__argv = newArgv;
				__argc = n;
				fprintf(stderr, "INFO: iOS internal resolution set to %sx%s (window %dx%d)\n",
				        xresVal, yresVal, winW, winH);
			}
		}

		// iOS has no command line, so -autoload is switched on by dropping a file
		// named "autoload" into the app's Documents folder — reachable from the
		// Files app, so it can be toggled on device without a rebuild. Resumes the
		// most recent save instead of stopping at the main menu, which is the
		// difference between reproducing an in-game bug in seconds and clicking
		// through the shell every time.
		{
			const char *docHome = getenv("HOME");
			if (docHome != nullptr) {
				// Match case-insensitively, file or folder. The Files app will not
				// create an empty file, only a folder, and it names new folders
				// "untitled folder" — so this has to be forgiving about what the user
				// managed to produce, rather than demanding an exact lowercase name.
				bool wantAutoload = false;
				char docsDir[1024];
				snprintf(docsDir, sizeof(docsDir), "%s/Documents", docHome);
				if (DIR *dp = opendir(docsDir)) {
					for (struct dirent *de = readdir(dp); de != nullptr; de = readdir(dp)) {
						if (strcasecmp(de->d_name, "autoload") == 0) {
							wantAutoload = true;
							break;
						}
					}
					closedir(dp);
				}
				if (wantAutoload) {
					static char autoloadFlag[] = "-autoload";
					static char* alArgv[66];
					int n = 0;
					for (int i = 0; i < __argc && n < 64; ++i) {
						alArgv[n++] = __argv[i];
					}
					alArgv[n++] = autoloadFlag;
					alArgv[n] = nullptr;
					__argv = alArgv;
					__argc = n;
					fprintf(stderr, "INFO: Documents/autoload present - resuming most recent save\n");
				}
			}
		}
#endif
		}

		// Call cross-platform game entry point
#ifdef __ANDROID__
		SDL_Log("Vanguard is entering GameMain");
#endif
		exitcode = GameMain();

		fprintf(stderr, "INFO: GameMain() returned with code %d\n", exitcode);

	} catch (const std::exception& e) {
		fprintf(stderr, "FATAL: Unhandled exception in main(): %s\n", e.what());
		exitcode = 1;
	} catch (...) {
		fprintf(stderr, "FATAL: Unknown exception in main()\n");
		exitcode = 1;
	}

#ifdef GX_RENDER_NATIVE
	// the native session's final stats line if its device outlived
	// the engine's teardown: _exit() below runs no atexit handler, and the line allocates - so here, before the memory manager goes.
	// and before SDL destroys the window: the flush first joins the native renderer's submit
	// thread (lever 3, A21 am. 4), which may still be presenting to that window's swapchain.
	GxNative::FlushFinalStats();
#endif

	// Cleanup SDL3 resources
#ifdef __ANDROID__
	GXAndroidShutdownGraphics();
#endif
	if (TheSDL3Window) {
		SDL_DestroyWindow(TheSDL3Window);
		TheSDL3Window = nullptr;
		ApplicationHWnd = nullptr;
	}
	SDL_Quit();

	// GeneralsX: Cleanup Version singleton
	if (TheVersion) {
		delete TheVersion;
		TheVersion = nullptr;
	}

	// GeneralsX: Shutdown memory manager BEFORE nulling critical
	// sections. Without this, global pool destructors (ObjectPoolClass) crash during atexit()
	// because they call ::operator delete after the memory manager is already gone (SIGSEGV).
	// Matches WinMain.cpp cleanup order: TheVersion -> shutdownMemoryManager -> null critSecs.
	shutdownMemoryManager();

	// Cleanup critical sections (after memory manager, which may use them during shutdown)
	TheAsciiStringCriticalSection = nullptr;
	TheUnicodeStringCriticalSection = nullptr;
	TheDmaCriticalSection = nullptr;
	TheMemoryPoolCriticalSection = nullptr;
	TheDebugLogCriticalSection = nullptr;

	// The _exit below runs no static destructors - print every
	// [GXHOOK] timer's open frame and window and the "[GXHOOK] exit" line now, before the queue is settled (test-instruments only)
	GX_HOOK_FLUSH_ALL();
	fprintf(stderr, "\nExiting with code %d\n", exitcode);
	GXStderrLog_Settle();  // _exit runs no atexit: write out the queue first

	// GeneralsX: — use _exit() to skip C++ global destructors.
	// On macOS, __cxa_finalize_ranges runs ObjectPoolClass<X,256> global dtors after main() returns.
	// Those dtors crash with a corrupted BlockListHead (SIGSEGV at 0x4ade32ec4ade0018) because
	// pool block memory was already reused/overwritten during game shutdown.
	// Windows never had this problem — ExitProcess() terminates without running C++ global dtors.
	// _exit() matches that behavior. Explicit cleanup already done above (SDL_Quit, shutdownMemoryManager).
	_exit(exitcode);
}

#endif // !_WIN32
