# The compiler cache every CMake tree that builds the app compiles through: the device build, the host trees
# (src/platform/host/: the simulator, build/host-app and its TSan variant, the loadcheck build) and the test trees. The
# same sources are compiled in each tree, and harness work rebuilds them often -- a neutering and its restore rebuild
# the same objects twice -- so a hit saves the whole compile.
#
# DELUGE_COMPILE_CACHE chooses it. Set as a cache entry (-D), it is the tree's choice; left empty, the default, the
# environment variable of that name chooses at each configure (so a tree follows a change of mode), else ccache:
#   ccache  -- ccache when it is installed (CI's). It caches no module unit, and a hit needs the checkout at the same
#              path, so it shares little between worktrees.
#   sccache -- local only: sccache, through scripts/build/relpath_launcher.py, which makes each compile command
#              independent of the checkout's path, so worktrees of one commit share their objects, module units
#              included. It needs the CMake that scripts/build/build_cmake_bmi.sh builds (its version ends in
#              -deluge-bmi; stock CMake names module files by their absolute path) and sccache on the PATH. Chosen
#              by -D, it refuses to configure without either; asked for by the environment, it warns and takes ccache,
#              so a tool that configures a tree of its own with stock CMake (the include check's) still can. ./dbt
#              configures with that CMake when the environment asks for this mode (docs/dev/compile_cache.md).
#   off     -- no cache.
set(DELUGE_COMPILE_CACHE "" CACHE STRING "The compiler cache: ccache, sccache or off (empty: the environment's, else ccache)")
set_property(CACHE DELUGE_COMPILE_CACHE PROPERTY STRINGS "" ccache sccache off)
set(_deluge_cache_mode "${DELUGE_COMPILE_CACHE}")
set(_deluge_cache_from_env FALSE)
if(_deluge_cache_mode STREQUAL "" AND NOT "$ENV{DELUGE_COMPILE_CACHE}" STREQUAL "")
	set(_deluge_cache_mode "$ENV{DELUGE_COMPILE_CACHE}")
	set(_deluge_cache_from_env TRUE)
elseif(_deluge_cache_mode STREQUAL "")
	set(_deluge_cache_mode ccache)
endif()

if(_deluge_cache_mode STREQUAL "sccache")
	set(_deluge_sccache_missing "")
	if(NOT CMAKE_VERSION MATCHES "-deluge-bmi$")
		string(CONCAT _deluge_sccache_missing "the CMake that scripts/build/build_cmake_bmi.sh builds (this is "
			"${CMAKE_VERSION}, which names module files by their absolute path, so no worktree would share them)")
	else()
		find_program(DELUGE_SCCACHE_PROGRAM sccache)
		if(NOT DELUGE_SCCACHE_PROGRAM)
			set(_deluge_sccache_missing "sccache on the PATH")
		endif()
	endif()
	if(_deluge_sccache_missing AND _deluge_cache_from_env)
		message(WARNING "The environment asks for DELUGE_COMPILE_CACHE=sccache, which needs ${_deluge_sccache_missing}; "
			"this tree compiles through ccache")
		set(_deluge_cache_mode ccache)
	elseif(_deluge_sccache_missing)
		message(FATAL_ERROR "DELUGE_COMPILE_CACHE=sccache needs ${_deluge_sccache_missing}")
	endif()
endif()

if(_deluge_cache_mode STREQUAL "ccache")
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
elseif(_deluge_cache_mode STREQUAL "sccache")
	find_program(DELUGE_LAUNCHER_PYTHON NAMES python3 python REQUIRED)
	# The global rule launcher is the only setting that reaches CMake's own std module targets (a target's
	# CXX_COMPILER_LAUNCHER does not). It wraps every compile rule, module scans included, which the launcher runs as
	# written.
	set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE
		"${DELUGE_LAUNCHER_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/../scripts/build/relpath_launcher.py ${DELUGE_SCCACHE_PROGRAM}")
	message(STATUS "Compile cache: sccache (${DELUGE_SCCACHE_PROGRAM}) through scripts/build/relpath_launcher.py")
elseif(_deluge_cache_mode STREQUAL "off")
	message(STATUS "Compile cache: off")
else()
	message(FATAL_ERROR "DELUGE_COMPILE_CACHE is ${_deluge_cache_mode}: choose ccache, sccache or off")
endif()
