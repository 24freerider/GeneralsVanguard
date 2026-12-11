
# Print some information
message(STATUS "CMAKE_CXX_COMPILER: ${CMAKE_CXX_COMPILER}")
message(STATUS "CMAKE_CXX_COMPILER_ID: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "CMAKE_CXX_COMPILER_VERSION: ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "CMAKE_INSTALL_PREFIX: ${CMAKE_INSTALL_PREFIX}")
if (DEFINED MSVC_VERSION)
    message(STATUS "MSVC_VERSION: ${MSVC_VERSION}")
endif()

# TheSuperHackers @build JohnsterID 05/01/2026 Add MinGW-w64 detection and configure compiler flags
# Detect MinGW-w64
if(MINGW)
    message(STATUS "MinGW-w64 detected")
    set(IS_MINGW_BUILD TRUE)
else()
    set(IS_MINGW_BUILD FALSE)
endif()

# Set variable for VS6 to handle special cases.
if (DEFINED MSVC_VERSION AND MSVC_VERSION LESS 1300)
    set(IS_VS6_BUILD TRUE)
else()
    set(IS_VS6_BUILD FALSE)
endif()

# Make release builds have debug information too.
if(MSVC)
    # Create PDB for Release as long as debug info was generated during compile.
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    
    # /INCREMENTAL:NO prevents PDB size bloat in Debug configuration(s).
    add_link_options("/INCREMENTAL:NO")
elseif(NOT ANDROID)
    # We go a bit wild here and assume any other compiler we are going to use supports -g for debug info.
    # Add debug symbols to Release builds for crash dump analysis, profiling, and post-mortem debugging.
    # For MinGW, symbols will be stripped to separate .debug files (matching MSVC PDB workflow).
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -g")
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g")
endif()

# GeneralsX: (security-hygiene-0991) Release binaries stop naming the build machine's folders
# (the 0.9.80 downloads carried the build machines' folder names): __FILE__ and the debug
# info name sources relative to the source root, and Apple's debug map (the OSO entries) names objects the same way.
# ON in the shipping presets. A build you debug in place: run lldb/gdb from the source root, or configure with OFF.
option(GX_STRIP_BUILD_PATHS "Keep build-machine folder names out of binaries (shipping presets)" OFF)
if(GX_STRIP_BUILD_PATHS)
    if(MSVC)
        # The PDB's folder (the exe's debug directory) becomes its bare name. cl.exe documents no __FILE__ remap: try
        # /pathmap and keep it only if this cl accepts it.
        add_link_options("/PDBALTPATH:%_PDB%")
        file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" _gx_native_src)
        include(CheckCXXCompilerFlag)
        # The probe only asks whether cl accepts /pathmap, so it takes CMake's own forward-slash path: the check re-parses its
        # flag as CMake code, and the native path's backslashes (C:\dev\...) fail there as invalid escapes (\d). The real
        # option below keeps the native path, which is what cl matches against.
        check_cxx_compiler_flag("/pathmap:${CMAKE_SOURCE_DIR}=." GX_CL_PATHMAP)
        if(GX_CL_PATHMAP)
            add_compile_options("/pathmap:${_gx_native_src}=.")
        endif()
    else()
        # Two maps, so a build folder outside the source tree is covered too; inside it either map leaves no path.
        add_compile_options("-ffile-prefix-map=${CMAKE_BINARY_DIR}=build" "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
        if(APPLE)
            add_link_options("LINKER:-oso_prefix,${CMAKE_SOURCE_DIR}/")
        endif()
    endif()
endif()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)  # Ensures only ISO features are used

if (NOT IS_VS6_BUILD)
    if (MSVC)
        # Multithreaded build.
        add_compile_options(/MP)
        # Enforce strict __cplusplus version
        add_compile_options(/Zc:__cplusplus)
        # GeneralsX: SimID WINDOWS HOOK - not exercised by any
        # current target (every Windows preset in CMakePresets.json is 32-bit Win32 and
        # no x64 preset exists yet). Nothing in the SimID identity measures
        # floating-point behaviour at runtime, so the flags have to be right at build
        # time. The non-MSVC arm below already carries -ffp-contract=off; without this,
        # an MSVC build could contract multiply-adds that Apple clang does not and
        # desync while reporting a fully matching engineID. This is a prerequisite for
        # the Windows port, not a fix that makes cross-play work - see platformID in
        # Core/GameEngine/Source/Common/Diagnostic/SimulationId.cpp.
        add_compile_options(/fp:precise)
    else()
        add_compile_options(-Wsuggest-override)
        # GeneralsX @build fbraz 03/05/2026 Disable FMA contraction to avoid
        # cross-platform rounding divergence in deterministic math paths.
        # Upstream reference: Okladnoj, PR #2670
        # https://github.com/TheSuperHackers/GeneralsGameCode/pull/2670
        add_compile_options(-ffp-contract=off)
    endif()
else()
    if(RTS_BUILD_OPTION_VC6_FULL_DEBUG)
        set_property(GLOBAL PROPERTY JOB_POOLS compile=1 link=1)
    else()
        # Define two pools: 'compile' with plenty of slots, 'link' with just one
        set_property(GLOBAL PROPERTY JOB_POOLS compile=0 link=1)
    endif()

    # Tell CMake that all compile steps go into 'compile'
    set(CMAKE_JOB_POOL_COMPILE compile)
    # and all link steps go into 'link' (so only one link ever runs since vc6 can't handle multithreaded linking)
    set(CMAKE_JOB_POOL_LINK link)
endif()

if(RTS_BUILD_OPTION_ASAN)
    if(MSVC)
        set(ENV{ASAN_OPTIONS} "shadow_scale=2")
        add_compile_options(/fsanitize=address)
        add_link_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address)
        add_link_options(-fsanitize=address)
    endif()
endif()
