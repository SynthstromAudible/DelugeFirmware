# The release version header (serialization/release_version.h), from the calling project's version and RELEASE_TYPE,
# at configure time only: no git, so no commit rebuilds anything.
#
# PROJECT_VERSION must be three parts (major.minor.patch), the form every reader's string is spelled from; a tree with
# none (the spec trees) reports 0.0.0. RELEASE_TYPE must be one of the release types the build offers; a tree with none
# (the host sim, the spec trees) has no prerelease and is not a release.

set(DELUGE_RELEASE_TYPES dev nightly alpha beta rc release)

function(deluge_configure_release_version template output)
  if("${PROJECT_VERSION}" STREQUAL "")
    set(RELEASE_VERSION_MAJOR 0)
    set(RELEASE_VERSION_MINOR 0)
    set(RELEASE_VERSION_PATCH 0)
  elseif(PROJECT_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    set(RELEASE_VERSION_MAJOR ${CMAKE_MATCH_1})
    set(RELEASE_VERSION_MINOR ${CMAKE_MATCH_2})
    set(RELEASE_VERSION_PATCH ${CMAKE_MATCH_3})
  else()
    message(FATAL_ERROR "The project version '${PROJECT_VERSION}' is not major.minor.patch: the firmware's version "
                        "strings are spelled from all three parts")
  endif()

  if("${RELEASE_TYPE}" STREQUAL "")
    set(RELEASE_IS_RELEASE false)
    set(RELEASE_PRERELEASE "")
  elseif(NOT RELEASE_TYPE IN_LIST DELUGE_RELEASE_TYPES)
    message(FATAL_ERROR "RELEASE_TYPE '${RELEASE_TYPE}' is not one of: ${DELUGE_RELEASE_TYPES}")
  elseif(RELEASE_TYPE STREQUAL "release")
    set(RELEASE_IS_RELEASE true)
    set(RELEASE_PRERELEASE "")
  else()
    set(RELEASE_IS_RELEASE false)
    set(RELEASE_PRERELEASE "-${RELEASE_TYPE}")
  endif()

  configure_file(${template} ${output} @ONLY)
endfunction()
