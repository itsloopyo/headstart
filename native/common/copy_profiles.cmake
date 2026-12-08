# cmake -DFROM=<native/backend> -DPRIVATE=<headstart-prerelease's native, or empty> -DTO=<folder> -P copy_profiles.cmake
# Run after a backend's DLL is built (UHT_COPY_PROFILES, prerelease.cmake). Either profiles
# folder may be missing: a backend whose games are all pre-release has none here, and CI has
# no headstart-prerelease.
get_filename_component(backend ${FROM} NAME)
if(NOT PRIVATE AND NOT DEFINED ENV{CI} AND NOT DEFINED ENV{HEADSTART_NO_PRERELEASE})
    message(FATAL_ERROR "this build folder was configured without headstart-prerelease (CI or HEADSTART_NO_PRERELEASE was set then), so it would leave out the pre-release games: delete its CMakeCache.txt and build again")
endif()
if(EXISTS ${FROM}/profiles)
    file(COPY ${FROM}/profiles DESTINATION ${TO})
endif()
if(PRIVATE)
    if(NOT IS_DIRECTORY ${PRIVATE})
        message(FATAL_ERROR "this build folder was configured to take the pre-release games from ${PRIVATE}, which is gone: delete its CMakeCache.txt and build again")
    endif()
    if(EXISTS ${PRIVATE}/${backend}/profiles)
        file(COPY ${PRIVATE}/${backend}/profiles DESTINATION ${TO})
    endif()
    if(EXISTS ${PRIVATE}/${backend}/manifest.prerelease.toml)
        file(COPY ${PRIVATE}/${backend}/manifest.prerelease.toml DESTINATION ${TO})
    endif()
endif()
