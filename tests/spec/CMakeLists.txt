include(FetchContent)
FetchContent_Declare(CppSpec
  URL https://github.com/toroidal-code/cppspec/archive/refs/heads/main.tar.gz
)
FetchContent_MakeAvailable(CppSpec)

add_subdirectory(../../src/lib printf)

add_library(deluge_spec STATIC
../../src/deluge/util/semver.cpp
../../src/deluge/util/string.cpp
../../src/deluge/util/cfunctions.c
../../src/deluge/util/format_integer.c
../../src/deluge/util/lookuptables/lookuptables.cpp
../../src/deluge/hid/display/starfield.cpp
../../src/deluge/hid/display/rainfall.cpp
../../src/deluge/dsp/compressor/glue_compressor.cpp
../../src/deluge/dsp/interpolate/interpolate.cpp
../../src/deluge/dsp/limiter/brickwall_limiter.cpp
../../src/deluge/dsp/master_bus.cpp
../../src/deluge/dsp/reverb/freeverb/freeverb.cpp
../../src/dsp/fixed/osc/analog/part.cpp
../../src/deluge/dsp/delay/delay.cpp
../../src/deluge/dsp/delay/delay_buffer.cpp
../../src/deluge/dsp/trio/trio_fx.cpp
../../src/dsp/fixed/osc/physical/part.cpp
../32bit_unit_tests/mocks/mock_display.cpp
../32bit_unit_tests/mocks/mock_print.cpp
)
target_link_libraries(deluge_spec PUBLIC eyalroz_printf argon)

target_include_directories(deluge_spec PUBLIC ../../src/deluge ../../src ../32bit_unit_test/mocks/ ${simde_SOURCE_DIR}/simde)

# The delay checks the stack through the memory allocator, which needs far too much of the app to link here
set_source_files_properties(../../src/deluge/dsp/delay/delay.cpp PROPERTIES
  INCLUDE_DIRECTORIES ${CMAKE_CURRENT_LIST_DIR}/mocks
)

# Turns every DelayLine read outside its own reserved region into a hard failure.
# Compiled out of the firmware; see dsp/reverb/fx_engine.hpp.
target_compile_definitions(deluge_spec PUBLIC DELUGE_DSP_BOUNDS_CHECK=1 DELUGE_PHYSICAL_TEST_INSTRUMENTATION=1)

set_target_properties(deluge_spec PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)

function(create_specs_driver driver_name spec_dir)
  # Discover Specs
  file(GLOB_RECURSE spec_sources RELATIVE ${spec_dir} ${spec_dir}/*_spec.cpp)

  create_test_sourcelist(specs ${driver_name}.cpp ${spec_sources})
  add_executable(${driver_name} ${specs})
  target_link_libraries(${driver_name} PRIVATE c++spec)
  set_target_properties(${driver_name} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED YES
  )

  foreach(spec IN LISTS spec_sources)
    cmake_path(GET spec STEM LAST_ONLY spec_name)
    add_test(
      NAME ${spec_name}
      COMMAND ${driver_name} ${spec_name} --verbose
    )
  endforeach()
endfunction()

create_specs_driver(all_specs ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(all_specs PUBLIC deluge_spec)

# va_part_spec checks the virtual analog engine against a reference worked out a sample at a time, with phases that
# must agree to the bit, and physical_string_spec the physical engine's two string loops against each other. So they
# get the float arithmetic the Deluge has: single precision, every step rounded, a multiply and an add never fused. A
# 32-bit x86 build otherwise does its float maths on the x87, at extended precision, rounded only wherever a value
# happens to be stored. The other physical specs (exciter, modal, part, bench, the mode transforms, routing and the
# voice glue) inline the same engine headers, so they get it too: the engine they test is the one the Deluge runs.
# smooth_distortion_spec needs the same: it checks a stereo frame's two samples come out alike, lane for lane.
set(va_float_options -ffp-contract=off)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i[3-6]86")
  list(APPEND va_float_options -msse2 -mfpmath=sse)
endif ()
set_source_files_properties(va_part_spec.cpp va_glue_spec.cpp smooth_distortion_spec.cpp master_bus_spec.cpp
  ../../src/dsp/fixed/osc/analog/part.cpp
  physical_exciter_spec.cpp physical_string_spec.cpp physical_modal_spec.cpp physical_part_spec.cpp
  physical_bench_spec.cpp physical_transforms_spec.cpp physical_routing_spec.cpp physical_glue_spec.cpp
  ../../src/dsp/fixed/osc/physical/part.cpp
  ../../src/deluge/dsp/compressor/glue_compressor.cpp
  ../../src/deluge/dsp/limiter/brickwall_limiter.cpp
  ../../src/deluge/dsp/master_bus.cpp
  PROPERTIES COMPILE_OPTIONS "${va_float_options}"
)

# Visual harness for the OLED starfield. Renders frames as ASCII so the ported
# animation can be checked by eye without hardware. Deliberately has no add_test:
# it asserts nothing, and its filename avoids the *_spec.cpp glob.
add_executable(StarfieldPreview starfield_preview.cpp)
target_link_libraries(StarfieldPreview PRIVATE deluge_spec)
set_target_properties(StarfieldPreview PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)

# Visual harness for the OLED rain screensaver, on the same terms as StarfieldPreview above.
add_executable(RainfallPreview rainfall_preview.cpp)
target_link_libraries(RainfallPreview PRIVATE deluge_spec)
set_target_properties(RainfallPreview PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)

# Renders the complex synth mode's waveforms for its documentation, from the engine itself: run by
# va_waveform_svg.py, which turns them into the docs' SVGs. On the same terms as StarfieldPreview above.
add_executable(VaWaveformRender va_waveform_render.cpp)
target_link_libraries(VaWaveformRender PRIVATE deluge_spec)
set_target_properties(VaWaveformRender PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)
