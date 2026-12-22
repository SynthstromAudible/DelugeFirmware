# The compiler cache every CMake tree that builds the app compiles through: the device build, the host trees
# (src/platform/host/: the simulator, build/host-app and its TSan variant, the loadcheck build) and the test trees. The
# same sources are compiled in each tree, and harness work rebuilds them often -- a neutering and its restore rebuild
# the same objects twice -- so a hit saves the whole compile.
#
# DELUGE_COMPILE_CACHE chooses it: the environment variable of that name when it is set (at every configure, so a tree
# follows a change of mode), else the cache entry, ccache at first:
#   ccache  -- ccache when it is installed (CI's). It caches no module unit, and a hit needs the checkout at the same
#              path, so it shares little between worktrees.
#   sccache -- local only: sccache, through scripts/build/relpath_launcher.py, which makes each compile command
#              independent of the checkout's path, so worktrees of one commit share their objects, module units
#              included. It needs the CMake that scripts/build/build_cmake_bmi.sh builds (its version ends in
#              -deluge-bmi; stock CMake names module files by their absolute path) and sccache on the PATH, and
#              refuses to configure without either; ./dbt configures with that CMake in this mode (docs/dev/compile_cache.md).
#   off     -- no cache.
set(DELUGE_COMPILE_CACHE ccache CACHE STRING "The compiler cache: ccache, sccache or off")
if(DEFINED ENV{DELUGE_COMPILE_CACHE} AND NOT "$ENV{DELUGE_COMPILE_CACHE}" STREQUAL "")
	set_property(CACHE DELUGE_COMPILE_CACHE PROPERTY VALUE "$ENV{DELUGE_COMPILE_CACHE}")
endif()
set_property(CACHE DELUGE_COMPILE_CACHE PROPERTY STRINGS ccache sccache off)

if(DELUGE_COMPILE_CACHE STREQUAL "ccache")
	if(NOT CMAKE_CXX_COMPILER_LAUNCHER)
		find_program(DELUGE_CCACHE_PROGRAM ccache)
		if(DELUGE_CCACHE_PROGRAM)
			set(CMAKE_C_COMPILER_LAUNCHER "${DELUGE_CCACHE_PROGRAM}")
			set(CMAKE_CXX_COMPILER_LAUNCHER "${DELUGE_CCACHE_PROGRAM}")
			message(STATUS "Compile cache: ccache (${DELUGE_CCACHE_PROGRAM})")
		else()
			message(STATUS "Compile cache: none (ccache is not installed)")
		endif()
	endif()
elseif(DELUGE_COMPILE_CACHE STREQUAL "sccache")
	if(NOT CMAKE_VERSION MATCHES "-deluge-bmi$")
		message(FATAL_ERROR "DELUGE_COMPILE_CACHE=sccache needs the CMake that scripts/build/build_cmake_bmi.sh builds "
			"(this is ${CMAKE_VERSION}, which names module files by their absolute path, so no worktree would share them): "
			"build it, then configure with its bin/cmake")
	endif()
	find_program(DELUGE_SCCACHE_PROGRAM sccache)
	if(NOT DELUGE_SCCACHE_PROGRAM)
		message(FATAL_ERROR "DELUGE_COMPILE_CACHE=sccache: sccache is not on the PATH")
	endif()
	find_program(DELUGE_LAUNCHER_PYTHON NAMES python3 python REQUIRED)
	# The global rule launcher is the only setting that reaches CMake's own std module targets (a target's
	# CXX_COMPILER_LAUNCHER does not). It wraps every compile rule, module scans included, which the launcher runs as
	# written.
	set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE
		"${DELUGE_LAUNCHER_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/../scripts/build/relpath_launcher.py ${DELUGE_SCCACHE_PROGRAM}")
	message(STATUS "Compile cache: sccache (${DELUGE_SCCACHE_PROGRAM}) through scripts/build/relpath_launcher.py")
elseif(DELUGE_COMPILE_CACHE STREQUAL "off")
	message(STATUS "Compile cache: off")
else()
	message(FATAL_ERROR "DELUGE_COMPILE_CACHE is ${DELUGE_COMPILE_CACHE}: choose ccache, sccache or off")
endif()
