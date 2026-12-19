# deluge_link_closure(<name> ROOTS <target>...)
#
# Writes the static archives the <target>s reach, for the Rust link scripts and the build tools to read instead of
# keeping lists of their own (scripts/tasks/link_closure.py reads them):
#
# - ${CMAKE_BINARY_DIR}/link_closure/<name>/<config>.txt on a multi-config generator, closure.txt on a single-config
#   one: one absolute archive path per line, each library after the libraries it links;
# - ${CMAKE_BINARY_DIR}/link_closure/<name>/targets.txt: the roots, then the targets behind those archives, one per
#   line, for a build of everything the link needs.
#
# The walk follows LINK_LIBRARIES and INTERFACE_LINK_LIBRARIES through OBJECT and INTERFACE libraries, aliases and the
# $<LINK_ONLY:...> CMake wraps a static library's private links in. It lists no imported archive (a Rust staticlib is
# linked by its own crate) and no system library.
#
# Order matters only where several libraries compile the same inline function: the device link keeps the copy it loads
# first. Dependencies first, that is the lowest layer's copy, however many libraries are added above it.
#
# The writing is deferred to the end of the top-level directory, so every target the roots reach exists by then,
# whichever directory defines it.
include_guard(GLOBAL)

# The target an entry of a link list names, or "" when it names none: CMake marks a link made from another directory
# with a ::@(directory-id) suffix and brackets such links between ::@ entries, and wraps some in generator expressions
# that name a target whatever the configuration. $<COMPILE_ONLY:...> links nothing; any other generator expression
# (a configuration's link, say) would hide a library from the walk, so it is refused.
function(_deluge_closure_entry entry out)
  set(name "${entry}")
  string(REGEX REPLACE "::@\\([^)]*\\)$" "" name "${name}")
  while(name MATCHES "^\\$<(LINK_ONLY|BUILD_INTERFACE|BUILD_LOCAL_INTERFACE|TARGET_NAME_IF_EXISTS):(.*)>$")
    set(name "${CMAKE_MATCH_2}")
  endwhile()
  if(name MATCHES "^\\$<" AND NOT name MATCHES "^\\$<COMPILE_ONLY:")
    message(FATAL_ERROR "deluge_link_closure: cannot follow the link '${entry}': name the library outright, or extend "
                        "_deluge_closure_entry")
  endif()
  if(name MATCHES "^::@" OR NOT TARGET "${name}")
    set(name "")
  endif()
  set(${out} "${name}" PARENT_SCOPE)
endfunction()

# Visits `target` depth first, appending each static library after the libraries it links: a post-order, so every
# library comes after everything it reaches.
function(_deluge_closure_visit target order_var seen_var)
  set(order ${${order_var}})
  set(seen ${${seen_var}})
  get_target_property(aliased ${target} ALIASED_TARGET)
  if(aliased)
    set(target ${aliased})
  endif()
  if(NOT target IN_LIST seen)
    list(APPEND seen ${target})
    set(links)
    get_target_property(type ${target} TYPE)
    set(properties INTERFACE_LINK_LIBRARIES)
    if(NOT type STREQUAL "INTERFACE_LIBRARY")
      list(APPEND properties LINK_LIBRARIES)
    endif()
    foreach(property IN LISTS properties)
      get_target_property(value ${target} ${property})
      if(value)
        list(APPEND links ${value})
      endif()
    endforeach()
    foreach(entry IN LISTS links)
      _deluge_closure_entry("${entry}" link)
      if(link)
        _deluge_closure_visit(${link} order seen)
      endif()
    endforeach()
    get_target_property(imported ${target} IMPORTED)
    if(type STREQUAL "STATIC_LIBRARY" AND NOT imported)
      list(APPEND order ${target})
    endif()
  endif()
  set(${order_var} ${order} PARENT_SCOPE)
  set(${seen_var} ${seen} PARENT_SCOPE)
endfunction()

function(_deluge_link_closure_write name)
  set(order)
  set(seen)
  foreach(root IN LISTS ARGN)
    _deluge_closure_visit(${root} order seen)
  endforeach()
  set(dir ${CMAKE_BINARY_DIR}/link_closure/${name})
  set(archives "")
  foreach(target IN LISTS order)
    string(APPEND archives "$<TARGET_LINKER_FILE:${target}>\n")
  endforeach()
  get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(multi)
    file(GENERATE OUTPUT ${dir}/$<CONFIG>.txt CONTENT "${archives}")
  else()
    file(GENERATE OUTPUT ${dir}/closure.txt CONTENT "${archives}")
  endif()
  set(targets ${ARGN})
  foreach(target IN LISTS order)
    if(NOT target IN_LIST targets)
      list(APPEND targets ${target})
    endif()
  endforeach()
  list(JOIN targets "\n" lines)
  file(WRITE ${dir}/targets.txt "${lines}\n")
endfunction()

function(deluge_link_closure name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "ROOTS")
  if(NOT arg_ROOTS)
    message(FATAL_ERROR "deluge_link_closure(${name}): name its ROOTS")
  endif()
  foreach(root IN LISTS arg_ROOTS)
    if(NOT TARGET ${root})
      message(FATAL_ERROR "deluge_link_closure(${name}): ${root} is not a target; call it after the root is defined")
    endif()
  endforeach()
  # A deferred call reads its ${...} arguments when it runs, in the top-level scope: spell the values in now.
  list(JOIN arg_ROOTS " " roots)
  cmake_language(EVAL CODE
    "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _deluge_link_closure_write [[${name}]] ${roots})")
endfunction()
