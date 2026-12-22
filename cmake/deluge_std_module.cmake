# `import std;` and `import std.compat;` for every C++ compile. CMake builds the two modules itself for every target
# that scans for modules, once for each set of compile options that changes the language (Thumb and ARM, the
# sanitizers, -fsigned-char), since a module's BMI loads only into a compile with its own options. It takes their
# sources from CMAKE_CXX_STDLIB_MODULES_JSON, which each tree sets before project() to the manifest written here: the
# standard library's own sources, fixed by scripts/std_module_source.py (in the build tree's std_module/, each module's
# declarations in a system header its unit includes), with the fixed headers of std_overlay/ searched first.
#
# Every C++ compile but a module unit's also includes the std prelude first (scripts/std_prelude.py): it imports std and
# std.compat and makes any later include of a standard header parse nothing, so no file, the third-party headers' (ETL,
# simde, the C library's <math.h> wrappers) included, parses the library a second time after the import.
#
# CMake leaves a scanned source out of its unity batches, so a unity-built target's C++ sources are compiled in batches
# written here (_deluge_unity_cxx) instead, the same batches CMake would make, each compiled as one scanned source.
#
# The manifest, the prelude and the batches are written at the end of the tree's top-level directory
# (deluge_std_module_setup, deferred), when every target and compile option the tree adds is known.

if(DEFINED _DELUGE_STD_MODULE_INCLUDED)
  return()
endif()
set(_DELUGE_STD_MODULE_INCLUDED TRUE)
set(_DELUGE_STD_MODULE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../scripts/std_module_source.py")
set(_DELUGE_STD_PRELUDE_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../scripts/std_prelude.py")
set(_DELUGE_STD_PRELUDE "${CMAKE_BINARY_DIR}/std_module/prelude.h")
if(NOT CMAKE_CXX_STDLIB_MODULES_JSON STREQUAL "${CMAKE_BINARY_DIR}/std_module/modules.json")
  message(FATAL_ERROR "import std: set CMAKE_CXX_STDLIB_MODULES_JSON to \${CMAKE_BINARY_DIR}/std_module/modules.json "
    "before project() (cmake/deluge_std_module.cmake writes it)")
endif()

# Fixed copies of standard library headers (std_module_source.py --overlay), searched before the library's own: every
# C++ compile, the std modules' included, so the module and textual includes see the same declarations.
set(_DELUGE_STD_OVERLAY "${CMAKE_BINARY_DIR}/std_overlay")
file(MAKE_DIRECTORY "${_DELUGE_STD_OVERLAY}")
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-isystem${_DELUGE_STD_OVERLAY}>")
# A target with precompiled headers takes the prelude per source instead (DELUGE_STD_PRELUDE_PER_SOURCE), so its PCH,
# which compiles with the target's options but not its sources', holds none: a PCH that parsed the prelude leaves the
# C library's declarations in std (std::strcmp) unreachable from the files that use it, import or no import.
add_compile_options(
  "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<BOOL:$<TARGET_PROPERTY:DELUGE_STD_PRELUDE_PER_SOURCE>>>>:-include${_DELUGE_STD_PRELUDE}>")

# The standard library's module sources, written to <out>/std.cppm and std.compat.cppm, with the manifest CMake builds
# them from (<out>/modules.json), and the std prelude.
function(_deluge_std_module_sources out)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  # The flags that choose the standard library: CMAKE_CXX_FLAGS, the compiler target and sysroot, and the
  # directory's compile options that apply to C++ (the device toolchain file adds --target and --sysroot as
  # `$<$<COMPILE_LANGUAGE:C,CXX>:…>`).
  separate_arguments(flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS}")
  if(CMAKE_CXX_COMPILER_TARGET)
    list(APPEND flags "--target=${CMAKE_CXX_COMPILER_TARGET}")
  endif()
  if(CMAKE_SYSROOT)
    list(APPEND flags "--sysroot=${CMAKE_SYSROOT}")
  endif()
  get_property(options DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY COMPILE_OPTIONS)
  foreach(option IN LISTS options)
    if(option MATCHES "^\\$<\\$<COMPILE_LANGUAGE:([A-Z,]+)>:(.*)>$")
      set(value "${CMAKE_MATCH_2}") # the next MATCHES resets CMAKE_MATCH_<n>
      if(CMAKE_MATCH_1 MATCHES "(^|,)CXX(,|$)")
        list(APPEND flags "${value}")
      endif()
    elseif(NOT option MATCHES "\\$<")
      list(APPEND flags "${option}")
    endif()
  endforeach()
  # The C++ library the flags choose: libc++ where they say so (the device's LLVM runtimes) and on Apple.
  set(library libstdc++)
  if(APPLE OR "-stdlib=libc++" IN_LIST flags)
    set(library libc++)
  endif()
  # A bare-metal clang searches only the sysroot's base multilib, so the device toolchain's (DELUGE_MULTILIB) is named;
  # the LLVM runtimes' sysroot is one multilib, its manifest directly in lib/.
  set(manifest "")
  foreach(candidate "${DELUGE_SYSROOT}/lib/${DELUGE_MULTILIB}/${library}.modules.json"
      "${DELUGE_SYSROOT}/lib/${library}.modules.json")
    if(DELUGE_SYSROOT AND NOT manifest AND EXISTS "${candidate}")
      set(manifest "${candidate}")
    endif()
  endforeach()
  if(NOT manifest)
    execute_process(
      COMMAND ${CMAKE_CXX_COMPILER} ${flags} -print-file-name=${library}.modules.json
      OUTPUT_VARIABLE manifest OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  if(NOT IS_ABSOLUTE "${manifest}" OR NOT EXISTS "${manifest}")
    message(FATAL_ERROR "import std: ${CMAKE_CXX_COMPILER} finds no ${library}.modules.json")
  endif()
  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
  file(READ "${manifest}" json)
  string(JSON path GET "${json}" modules 0 source-path)
  cmake_path(GET manifest PARENT_PATH manifest_dir)
  cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${manifest_dir}" NORMALIZE)
  # The directories the module sources search: the fixed headers first, then the library's own (libc++'s holds the
  # std/*.inc its std.cppm includes), and libstdc++'s backward/, which clang's bare-metal driver doesn't search.
  set(directories "${_DELUGE_STD_OVERLAY}")
  string(JSON count ERROR_VARIABLE none LENGTH "${json}" modules 0 local-arguments system-include-directories)
  if(NOT none AND count GREATER 0)
    math(EXPR last "${count} - 1")
    foreach(i RANGE ${last})
      string(JSON directory GET "${json}" modules 0 local-arguments system-include-directories ${i})
      cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${manifest_dir}" NORMALIZE)
      list(APPEND directories "${directory}")
    endforeach()
  endif()
  if(library STREQUAL "libstdc++")
    cmake_path(GET path PARENT_PATH bits)
    cmake_path(GET bits PARENT_PATH include)
    list(APPEND directories "${include}/backward")
  endif()

  # The headers a compile of the library's std module source parses, with that compile's flags: the prelude guards them,
  # the overlay holds fixed copies of those that need them, and their directory, the library's public headers', is
  # libstdc++'s module source's parent's parent and libc++'s <__config>'s.
  # The listing searches the library's directories alone (not the overlay, among the directory's options too): through
  # the overlay it would list the fixed copies instead.
  file(MAKE_DIRECTORY "${out}")
  set(deps "${out}/std.d")
  set(searched "${directories}")
  list(REMOVE_ITEM searched "${_DELUGE_STD_OVERLAY}")
  list(TRANSFORM searched PREPEND "-isystem")
  set(listing_flags "${flags}")
  list(FILTER listing_flags EXCLUDE REGEX "${_DELUGE_STD_OVERLAY}")
  execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} ${listing_flags} -std=gnu++${DELUGE_CXX_STANDARD} -w
      -Wno-reserved-module-identifier ${searched} -M -MF "${deps}" -x c++ "${path}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  if(result)
    message(FATAL_ERROR "import std: listing the headers of ${path} failed:\n${error}")
  endif()
  if(library STREQUAL "libc++")
    file(READ "${deps}" listed)
    if(NOT listed MATCHES "([^ \t\n\\]+)/__config[ \t\n\\]")
      message(FATAL_ERROR "import std: a compile of ${path} parses no <__config>")
    endif()
    set(include "${CMAKE_MATCH_1}")
  endif()
  execute_process(COMMAND ${Python3_EXECUTABLE} ${_DELUGE_STD_MODULE_SCRIPT} "${manifest}" "${out}"
    --overlay "${_DELUGE_STD_OVERLAY}" --deps "${deps}"
    RESULT_VARIABLE result)
  if(result)
    message(FATAL_ERROR "import std: scripts/std_module_source.py failed for ${manifest}")
  endif()

  # The manifest CMake builds std and std.compat from. Each compiles with the options of the target that imports it,
  # plus those directories and DELUGE_MODULE_UNIT, which empties the prelude every C++ compile includes.
  list(TRANSFORM directories PREPEND "\"" OUTPUT_VARIABLE quoted)
  list(TRANSFORM quoted APPEND "\"")
  list(JOIN quoted ", " quoted)
  set(entries "")
  foreach(name std std.compat)
    string(CONFIGURE [=[
  {"logical-name": "@name@", "source-path": "@out@/@name@.cppm", "is-std-library": true,
   "local-arguments": {"system-include-directories": [@quoted@],
                       "definitions": [{"name": "DELUGE_MODULE_UNIT", "value": "1"}]}}]=] entry @ONLY)
    list(APPEND entries "${entry}")
  endforeach()
  list(JOIN entries ",\n" entries)
  file(CONFIGURE OUTPUT "${out}/modules.json"
    CONTENT "{\"version\": 1, \"revision\": 1, \"modules\": [\n${entries}]}\n")

  execute_process(COMMAND ${Python3_EXECUTABLE} ${_DELUGE_STD_PRELUDE_SCRIPT} "${deps}" "${include}" "${_DELUGE_STD_PRELUDE}" RESULT_VARIABLE result)
  if(result)
    message(FATAL_ERROR "import std: scripts/std_prelude.py failed")
  endif()
endfunction()

# Hands the prelude to each of <target>'s C++ sources rather than the whole target (DELUGE_STD_PRELUDE_PER_SOURCE).
function(_deluge_prelude_per_source target)
  set_target_properties(${target} PROPERTIES DELUGE_STD_PRELUDE_PER_SOURCE TRUE)
  get_target_property(sources ${target} SOURCES)
  get_target_property(source_dir ${target} SOURCE_DIR)
  foreach(source IN LISTS sources)
    if(source MATCHES "\\$<" OR NOT source MATCHES "\\.(cpp|cc|cxx)$")
      continue()
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_dir}" NORMALIZE)
    set_property(SOURCE "${source}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_OPTIONS
      "-include${_DELUGE_STD_PRELUDE}")
  endforeach()
endfunction()

# The sources of <target>'s C++ module file sets.
function(_deluge_module_set_files target out)
  set(files "")
  get_target_property(sets ${target} CXX_MODULE_SETS)
  foreach(set IN LISTS sets)
    if(set STREQUAL "CXX_MODULES")
      get_target_property(set_files ${target} CXX_MODULE_SET)
    else()
      get_target_property(set_files ${target} CXX_MODULE_SET_${set})
    endif()
    list(APPEND files ${set_files})
  endforeach()
  set(${out} "${files}" PARENT_SCOPE)
endfunction()

# Whether <source> (an absolute path), a source outside the module file sets, is an implementation unit: a file that
# opens with `module;` or a module declaration. The declaration opens the file after its licence and comments, so only
# the file's head is read.
function(_deluge_is_module_unit source out)
  file(STRINGS "${source}" declaration REGEX "^(export )?module( [A-Za-z_][A-Za-z0-9_.:]*)?;" LIMIT_COUNT 1
    LIMIT_INPUT 16384)
  if(declaration)
    set(${out} TRUE PARENT_SCOPE)
  else()
    set(${out} FALSE PARENT_SCOPE)
  endif()
endfunction()

# Marks <target>'s module units DELUGE_MODULE_UNIT, which empties the std prelude for them: nothing may precede their
# module declaration. Its module file sets' files are interfaces; any other C++ source may be an implementation unit
# (_deluge_is_module_unit()), a target without module file sets too (a test variant compiling its library's sources
# again).
function(_deluge_mark_module_units target)
  get_target_property(sources ${target} SOURCES)
  _deluge_module_set_files(${target} files)
  list(APPEND sources ${files})
  get_target_property(source_dir ${target} SOURCE_DIR)
  set(interfaces "")
  foreach(file IN LISTS files)
    cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${source_dir}" NORMALIZE)
    list(APPEND interfaces "${file}")
  endforeach()
  foreach(source IN LISTS sources)
    if(source MATCHES "\\$<" OR NOT source MATCHES "\\.(cppm|cpp|cc|cxx)$")
      continue()
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${source_dir}" NORMALIZE)
    if(source IN_LIST interfaces)
      set(unit TRUE)
    else()
      _deluge_is_module_unit("${source}" unit)
    endif()
    if(unit)
      set_property(SOURCE "${source}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS
        DELUGE_MODULE_UNIT)
    endif()
  endforeach()
endfunction()

# Compiles the C++ sources of the unity-built <target> in batches of its UNITY_BUILD_BATCH_SIZE (8 unset), in source
# order, each batch one scanned source that includes them, where CMake writes its own batches
# (CMakeFiles/<target>.dir/Unity/unity_<n>_cxx.cxx in its binary directory): the batches CMake's unity build would make,
# which leaves out any scanned source. A source CMake would leave out of a
# batch stays out: one with its own compile options, definitions, flags or include directories, one marked
# SKIP_UNITY_BUILD_INCLUSION or CXX_SCAN_FOR_MODULES, and a module unit (an implementation unit's declaration must open
# its file).
function(_deluge_unity_cxx target)
  get_target_property(size ${target} UNITY_BUILD_BATCH_SIZE)
  if(NOT size)
    set(size 8)
  endif()
  get_target_property(sources ${target} SOURCES)
  get_target_property(source_dir ${target} SOURCE_DIR)
  get_target_property(binary_dir ${target} BINARY_DIR)
  _deluge_module_set_files(${target} module_files)
  set(batched "")
  set(kept "")
  foreach(listed IN LISTS sources)
    if(listed MATCHES "\\$<" OR NOT listed MATCHES "\\.(cpp|cc|cxx)$" OR listed IN_LIST module_files)
      list(APPEND kept "${listed}")
      continue()
    endif()
    cmake_path(ABSOLUTE_PATH listed BASE_DIRECTORY "${source_dir}" NORMALIZE OUTPUT_VARIABLE source)
    set(own FALSE)
    foreach(property COMPILE_OPTIONS COMPILE_DEFINITIONS COMPILE_FLAGS INCLUDE_DIRECTORIES SKIP_UNITY_BUILD_INCLUSION
                     CXX_SCAN_FOR_MODULES HEADER_FILE_ONLY)
      get_source_file_property(value "${source}" TARGET_DIRECTORY ${target} ${property})
      if(value AND NOT value STREQUAL "NOTFOUND")
        set(own TRUE)
      endif()
    endforeach()
    if(NOT own)
      _deluge_is_module_unit("${source}" own)
    endif()
    if(own)
      list(APPEND kept "${listed}")
    else()
      list(APPEND batched "${source}")
    endif()
  endforeach()
  if(NOT batched)
    return()
  endif()
  # The batched sources leave the target's own list: a source property would reach every target of the directory
  # that lists the file (a library and its variants, tests/support/cmake/libs.cmake), leaving the later ones nothing.
  set_property(TARGET ${target} PROPERTY SOURCES "${kept}")
  # A batch names a source in the checkout by its path below the checkout's root, found through -iquote <root>: the
  # batch's text is then the same in every checkout of one commit (an absolute #include would make each checkout's
  # batch, and its cached object, its own), and the source's __FILE__ is still <root>/<path>, as when it is compiled
  # alone. A source outside the checkout (a generated one) keeps its absolute path.
  cmake_path(SET root NORMALIZE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
  string(REGEX REPLACE "/$" "" root "${root}")
  set(quote_root FALSE)
  list(LENGTH batched count)
  set(batch 0)
  set(index 0)
  while(index LESS count)
    set(text "/* generated by cmake/deluge_std_module.cmake */\n\n")
    set(in_batch 0)
    while(index LESS count AND in_batch LESS size)
      list(GET batched ${index} source)
      cmake_path(IS_PREFIX root "${source}" NORMALIZE in_checkout)
      if(in_checkout)
        cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${root}")
        set(quote_root TRUE)
      endif()
      string(APPEND text "/* NOLINTNEXTLINE(bugprone-suspicious-include,misc-include-cleaner) */\n"
        "#include \"${source}\"\n\n")
      math(EXPR index "${index} + 1")
      math(EXPR in_batch "${in_batch} + 1")
    endwhile()
    set(file "${binary_dir}/CMakeFiles/${target}.dir/Unity/unity_${batch}_cxx.cxx")
    file(CONFIGURE OUTPUT "${file}" CONTENT "${text}")
    target_sources(${target} PRIVATE "${file}")
    math(EXPR batch "${batch} + 1")
  endwhile()
  if(quote_root)
    target_compile_options(${target} PRIVATE "SHELL:-iquote ${root}")
  endif()
endfunction()

# The targets <item>, one entry of a LINK_LIBRARIES or INTERFACE_LINK_LIBRARIES list, names: itself, or the target a
# $<LINK_ONLY:…>, $<COMPILE_ONLY:…> or $<BUILD_INTERFACE:…> wraps, aliases resolved. Any other generator expression names
# none here.
function(_deluge_link_item_target item out)
  set(${out} "" PARENT_SCOPE)
  # target_link_libraries() from another directory marks the items it adds (::@(<directory id>) and a bare ::@).
  string(REGEX REPLACE "::@(\\([^)]*\\))?$" "" item "${item}")
  while(item MATCHES "^\\$<(LINK_ONLY|COMPILE_ONLY|BUILD_INTERFACE):(.*)>$")
    set(item "${CMAKE_MATCH_2}")
  endwhile()
  if(item MATCHES "\\$<" OR NOT TARGET "${item}")
    return()
  endif()
  get_target_property(aliased "${item}" ALIASED_TARGET)
  if(aliased)
    set(item "${aliased}")
  endif()
  set(${out} "${item}" PARENT_SCOPE)
endfunction()

# Links <target> directly to every module library of the project it reaches only through other targets. CMake 4.5
# compiles an imported module library's interfaces once per importer's compile options (a synthesized target) only for
# the libraries an importer links directly: one reached through an INTERFACE library or another target's PUBLIC link is
# handed over as its own build, whose BMIs import the std built with its options, while the importer's sources get the
# std built with the importer's. The collator then finds std twice ("Disagreement of the location of the 'std' module"),
# and clang may crash on a compile given both. A direct link (LINK_LIBRARIES, which leaves the target's usage
# requirements alone) makes CMake synthesize the library for the importer.
function(_deluge_link_reached_modules target)
  get_target_property(direct ${target} LINK_LIBRARIES)
  if(NOT direct)
    return()
  endif()
  set(linked "")
  foreach(item IN LISTS direct)
    _deluge_link_item_target("${item}" name)
    if(name)
      list(APPEND linked "${name}")
    endif()
  endforeach()
  set(pending "${linked}")
  set(seen "${linked}")
  set(reached "")
  while(pending)
    list(POP_FRONT pending dependency)
    get_target_property(imported ${dependency} IMPORTED)
    get_target_property(sets ${dependency} CXX_MODULE_SETS)
    if(sets AND NOT imported AND NOT dependency IN_LIST linked)
      list(APPEND reached "${dependency}")
    endif()
    get_target_property(interface ${dependency} INTERFACE_LINK_LIBRARIES)
    if(NOT interface)
      continue()
    endif()
    foreach(item IN LISTS interface)
      _deluge_link_item_target("${item}" name)
      if(name AND NOT name IN_LIST seen)
        list(APPEND seen "${name}")
        list(APPEND pending "${name}")
      endif()
    endforeach()
  endwhile()
  if(reached)
    set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ${reached})
  endif()
endfunction()

# Writes the std module sources, the manifest and the prelude, then, for every C++ target of the tree: its unity
# batches, its module units marked, a direct link to each module library it reaches through others, and a target with
# precompiled headers given the prelude per source. Deferred to the
# end of the tree's top-level directory.
function(deluge_std_module_setup)
  _deluge_std_module_sources("${CMAKE_BINARY_DIR}/std_module")
  set(pending "${CMAKE_SOURCE_DIR}")
  while(pending)
    list(POP_FRONT pending dir)
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    list(APPEND pending ${subdirs})
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
      get_target_property(type ${target} TYPE)
      if(type STREQUAL "INTERFACE_LIBRARY" OR type STREQUAL "UTILITY")
        continue()
      endif()
      get_target_property(pch ${target} PRECOMPILE_HEADERS)
      get_target_property(pch_from ${target} PRECOMPILE_HEADERS_REUSE_FROM)
      get_target_property(unity ${target} UNITY_BUILD)
      # A target with precompiled headers gives each source the prelude, which keeps every one out of a batch.
      if(unity AND NOT pch AND NOT pch_from)
        _deluge_unity_cxx(${target})
      endif()
      _deluge_mark_module_units(${target})
      _deluge_link_reached_modules(${target})
      if(pch OR pch_from)
        _deluge_prelude_per_source(${target})
      endif()
    endforeach()
  endwhile()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL deluge_std_module_setup)
