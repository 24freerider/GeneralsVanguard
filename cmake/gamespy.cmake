set(GS_OPENSSL FALSE)
set(GAMESPY_SERVER_NAME "server.cnc-online.net")

if(ANDROID)
    set(_gamespy_patch "${CMAKE_COMMAND}" "-DSOURCE=<SOURCE_DIR>"
        "-DPATCH=${CMAKE_CURRENT_LIST_DIR}/../Patches/gamespy-android.patch"
        -P "${CMAKE_CURRENT_LIST_DIR}/apply-dependency-patch.cmake")
endif()
FetchContent_Declare(
    gamespy
    GIT_REPOSITORY https://github.com/TheSuperHackers/GamespySDK.git
    GIT_TAG        07e3d15c500415abc281efb74322ab6d9c857eb8
    PATCH_COMMAND ${_gamespy_patch}
)

FetchContent_MakeAvailable(gamespy)
