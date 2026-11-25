# GeneralsX: MSVC profile-guided optimisation of the simulation, Windows only.
#
# GX_MSVC_PGO selects the stage, OFF by default (an OFF build is the plain RelWithDebInfo /Ob2 build, no flag added):
#   GEN  instrumented exe: /GL on the simulation libraries, exe linked /LTCG /GENPROFILE. Each run of it that exits
#        normally writes generalszh!N.pgc (pgort140.dll must sit beside the exe or on PATH; VCPROFILE_PATH picks the
#        directory). Merge the runs into the .pgd with `pgomgr /merge <pgc> <pgd>`.
#   USE  optimised exe: the same objects, exe linked /LTCG /USEPROFILE with that .pgd.
# GX_MSVC_PGO_PGD is the .pgd path; GEN writes it, USE reads it and relinks when it changes (LINK_DEPENDS).
#
# Only the simulation libraries get /GL, because PGO compiles every function its training never ran for size, and the
# training is headless replays: the renderer (z_gameenginedevice, z_ww3d2, the GXRender libraries), audio and the exe's
# own sources compile exactly as without PGO. z_gameengine still holds the game client (GameClient/), which a headless
# replay does not run, so that part IS compiled cold: a rendered A/B against the OFF build is owed before PGO ships.
# The link keeps /OPT:NOICF (GeneralsMD/Code/Main/CMakeLists.txt). PGO changes code layout and inlining, never the
# semantics /fp:precise fixes, but SimID cannot see the stage or the .pgd: a USE exe is only the tested one with its .pgd.
set(GX_MSVC_PGO "OFF" CACHE STRING "MSVC profile-guided optimisation of the simulation: OFF, GEN (instrument) or USE")
set_property(CACHE GX_MSVC_PGO PROPERTY STRINGS OFF GEN USE)
set(GX_MSVC_PGO_PGD "${CMAKE_BINARY_DIR}/pgo/generalszh.pgd" CACHE FILEPATH "The .pgd GX_MSVC_PGO=GEN writes and USE reads")

function(gx_msvc_pgo exe)
    if(GX_MSVC_PGO STREQUAL "OFF")
        return()
    endif()
    if(NOT GX_MSVC_PGO MATCHES "^(GEN|USE)$")
        message(FATAL_ERROR "GX_MSVC_PGO must be OFF, GEN or USE, not '${GX_MSVC_PGO}'")
    endif()
    if(NOT MSVC)
        message(FATAL_ERROR "GX_MSVC_PGO=${GX_MSVC_PGO} needs MSVC")
    endif()
    # /GL lands on the core_* libraries both games link, and the base game keeps its retail code generation by construction
    # (GeneralsMD/CMakeLists.txt, A1a: no replay corpus to prove a codegen change against). So PGO is a Zero Hour-only configure.
    if(RTS_BUILD_GENERALS)
        message(FATAL_ERROR "GX_MSVC_PGO=${GX_MSVC_PGO} needs a Zero Hour-only configure (-DRTS_BUILD_GENERALS=OFF): build Generals in a tree without PGO")
    endif()
    # The shipped config only: a Debug or Release build in the same tree stays as it was.
    set(_cfg "$<CONFIG:RelWithDebInfo>")
    foreach(_lib IN LISTS ARGN)
        if(NOT TARGET ${_lib})
            message(FATAL_ERROR "gx_msvc_pgo: no target ${_lib}")
        endif()
        target_compile_options(${_lib} PRIVATE "$<${_cfg}:/GL>")
        set_property(TARGET ${_lib} APPEND PROPERTY STATIC_LIBRARY_OPTIONS "$<${_cfg}:/LTCG>")
    endforeach()
    file(TO_NATIVE_PATH "${GX_MSVC_PGO_PGD}" _pgd)
    if(GX_MSVC_PGO STREQUAL "GEN")
        get_filename_component(_dir "${GX_MSVC_PGO_PGD}" DIRECTORY)
        file(MAKE_DIRECTORY "${_dir}")
        target_link_options(${exe} PRIVATE "$<${_cfg}:/LTCG>" "$<${_cfg}:/GENPROFILE:PGD=${_pgd}>")
    else()
        if(NOT EXISTS "${GX_MSVC_PGO_PGD}")
            message(FATAL_ERROR "GX_MSVC_PGO=USE: no profile at ${GX_MSVC_PGO_PGD} (build GEN, run it, merge the .pgc files)")
        endif()
        target_link_options(${exe} PRIVATE "$<${_cfg}:/LTCG>" "$<${_cfg}:/USEPROFILE:PGD=${_pgd}>")
        set_property(TARGET ${exe} APPEND PROPERTY LINK_DEPENDS "${GX_MSVC_PGO_PGD}")
    endif()
    message(STATUS "GX_MSVC_PGO=${GX_MSVC_PGO}: /GL on ${ARGN}; ${exe} links /LTCG with ${_pgd}")
endfunction()
