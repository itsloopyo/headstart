# Pre-release games' profiles and [[game]] tables live in the private headstart-prerelease
# repository beside the main checkout, laid out as native/ is (native/<backend>/profiles/,
# native/<backend>/manifest.prerelease.toml); crates/headstart-core/src/shipped.rs and
# scripts/prerelease.mjs find it the same way. A git worktree shares the main checkout's
# git folder, so it is found from any worktree. CI goes without it where it is missing, and a
# build that sets HEADSTART_NO_PRERELEASE goes without it always. HEADSTART_PRERELEASE,
# the absolute path of another headstart-prerelease checkout, is used instead of the one beside
# the main checkout, which every worktree's build reads: a change to a private profile is tried
# in a worktree of headstart-prerelease named here, never as an uncommitted edit there. The value
# is kept in the cache as UHT_PRERELEASE_ENV, and scripts/native.ps1 configures a tree again when
# it no longer matches the environment.
#
# Each backend includes this file. It sets UHT_PRERELEASE_NATIVE (empty without it) and
# UHT_COPY_PROFILES, the script a backend's POST_BUILD runs to lay out its profiles beside
# its DLL as Headstart installs backend/<name>/:
#   COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}"
#           -DTO=$<TARGET_FILE_DIR:target> -P ${UHT_COPY_PROFILES}

get_property(uht_prerelease_found GLOBAL PROPERTY UHT_PRERELEASE_NATIVE SET)
if(NOT uht_prerelease_found)
    if(DEFINED ENV{HEADSTART_NO_PRERELEASE})
        set(uht_prerelease_env none)
    else()
        set(uht_prerelease_env "$ENV{HEADSTART_PRERELEASE}")
    endif()
    set(UHT_PRERELEASE_ENV "${uht_prerelease_env}" CACHE INTERNAL "HEADSTART_PRERELEASE when this tree was configured, or none for HEADSTART_NO_PRERELEASE")
endif()
if(NOT uht_prerelease_found AND DEFINED ENV{HEADSTART_NO_PRERELEASE})
    set_property(GLOBAL PROPERTY UHT_PRERELEASE_NATIVE "")
elseif(NOT uht_prerelease_found AND DEFINED ENV{HEADSTART_PRERELEASE})
    file(TO_CMAKE_PATH "$ENV{HEADSTART_PRERELEASE}" uht_named)
    if(NOT IS_ABSOLUTE "${uht_named}" OR NOT IS_DIRECTORY "${uht_named}/native")
        message(FATAL_ERROR "HEADSTART_PRERELEASE must be the absolute path of a headstart-prerelease checkout, and '$ENV{HEADSTART_PRERELEASE}' has no native folder")
    endif()
    set_property(GLOBAL PROPERTY UHT_PRERELEASE_NATIVE "${uht_named}/native")
elseif(NOT uht_prerelease_found)
    execute_process(
        COMMAND git rev-parse --path-format=absolute --git-common-dir
        WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
        OUTPUT_VARIABLE uht_git_common OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE uht_git_error
        RESULT_VARIABLE uht_git_result)
    if(NOT uht_git_result EQUAL 0)
        message(FATAL_ERROR "git rev-parse --git-common-dir in ${CMAKE_CURRENT_LIST_DIR}: ${uht_git_error}")
    endif()
    get_filename_component(uht_main_checkout ${uht_git_common} DIRECTORY)
    get_filename_component(uht_beside ${uht_main_checkout} DIRECTORY)
    if(EXISTS ${uht_beside}/headstart-prerelease/.git)
        set_property(GLOBAL PROPERTY UHT_PRERELEASE_NATIVE ${uht_beside}/headstart-prerelease/native)
    elseif(DEFINED ENV{CI})
        set_property(GLOBAL PROPERTY UHT_PRERELEASE_NATIVE "")
    else()
        message(FATAL_ERROR "the pre-release games' repository is missing: clone itsloopyo/headstart-prerelease to ${uht_beside}/headstart-prerelease, or set HEADSTART_NO_PRERELEASE=1 to build without them")
    endif()
endif()
get_property(UHT_PRERELEASE_NATIVE GLOBAL PROPERTY UHT_PRERELEASE_NATIVE)
set(UHT_COPY_PROFILES ${CMAKE_CURRENT_LIST_DIR}/copy_profiles.cmake)

# A backend's tests take UHT_PRERELEASE_PROFILES_DIR, its folder in headstart-prerelease,
# defined only where that repository is. The tests written for pre-release games' profiles
# live there too, as native/<backend>/tests/<stem>.prerelease.inc, which tests/<stem>.cpp (or
# .h, as unreal's ue3_profiles.h) here includes under that define, from that folder on the
# include path. A test here reads those profiles only in a sweep over every shipped profile
# (tests/profile_dirs.h).
function(uht_prerelease_profiles target)
    get_filename_component(backend ${CMAKE_CURRENT_SOURCE_DIR} NAME)
    if(UHT_PRERELEASE_NATIVE)
        target_compile_definitions(${target} PRIVATE UHT_PRERELEASE_PROFILES_DIR="${UHT_PRERELEASE_NATIVE}/${backend}/profiles")
        target_include_directories(${target} PRIVATE ${UHT_PRERELEASE_NATIVE}/${backend}/tests)
    endif()
endfunction()
