# Build these dependencies for Bionic with the same NDK as the game.
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
FetchContent_Declare(glm
    URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz)
FetchContent_Declare(freetype
    URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-14-1.tar.gz)
# Keep the library type stable on a clean cache and on reconfigure.
block()
    set(BUILD_SHARED_LIBS ON)
    FetchContent_MakeAvailable(glm freetype)
endblock()
add_library(Freetype::Freetype ALIAS freetype)
