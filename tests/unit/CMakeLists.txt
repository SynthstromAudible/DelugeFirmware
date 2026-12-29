# CppUTest
include(FetchContent)
FetchContent_Declare(
        CppUTest
        GIT_REPOSITORY https://github.com/cpputest/cpputest.git
        GIT_TAG eccbc2190c672e598c1dd2bf5e4295f5ba27aad1
)
FetchContent_Declare(
        etl
        GIT_REPOSITORY https://github.com/ETLCPP/etl
        GIT_TAG 20.39.4
)

FetchContent_MakeAvailable(etl)

# Set this to ON if you want to have the CppUTest's internal tests in your
# project as well.
set(TESTS OFF CACHE BOOL "Switch off CppUTest Test build")
if (WIN32)
    # Memory leak detection is off by default on Windows, setting
    # it here will cause a massive spam of redefinition warning during
    # build.
    #
    # We use things like strncat, which Windows wants to warn about: silence those.
    add_compile_definitions(
            IN_UNIT_TESTS=1
            _CRT_SECURE_NO_WARNINGS=1
    )
else ()
    add_compile_definitions(
            CPPUTEST_MEM_LEAK_DETECTION_DISABLED
            IN_UNIT_TESTS=1
    )
endif ()

FetchContent_MakeAvailable(CppUTest)
if (TESTS_UBSAN)
    # The test framework's own undefined behaviour, e.g. its 32-bit timer overflowing, is its to fix.
    target_compile_options(CppUTest PRIVATE -fno-sanitize=all)
    target_compile_options(CppUTestExt PRIVATE -fno-sanitize=all)
endif ()

file(GLOB_RECURSE deluge_SOURCES
        # Mock implementations
        mocks/*
        # For LFO
        ../../src/deluge/util/d_stringbuf.cpp
        ../../src/deluge/util/lookuptables.cpp
        ../../src/deluge/util/waves.cpp
        ../../src/deluge/modulation/lfo.cpp
        ../../src/deluge/modulation/params/param_value.cpp
        # For value scaling
        ../../src/deluge/gui/menu_item/value_scaling.cpp
        # For scale tests
        ../../src/deluge/model/scale/accidentals.cpp
        ../../src/deluge/model/scale/musical_key.cpp
        ../../src/deluge/model/scale/note_set.cpp
        ../../src/deluge/model/scale/preset_scales.cpp
        ../../src/deluge/model/scale/utils.cpp
        ../../src/deluge/model/scale/preset_scales.cpp
        ../../src/deluge/model/scale/scale_change.cpp
        ../../src/deluge/model/scale/scale_mapper.cpp
        ../../src/deluge/model/scale/scale_degrees.cpp
        # For clip iterator tests
        ../../src/deluge/model/song/clip_iterators.cpp
        # For sync tests
        ../../src/deluge/model/sync.cpp
        # For chord tests
        ../../src/deluge/gui/ui/keyboard/chords.cpp
        # For clock output scheduler tests
        ../../src/deluge/playback/clock_output_scheduler.cpp
        # For name comparison / default naming tests
        ../../src/deluge/util/name_compare.cpp
        ../../src/deluge/gui/ui/browser/default_name.cpp
        # For sample-folder-import velocity parsing tests
        ../../src/deluge/util/sample_velocity_parse.cpp
        # For iterance migration tests (links against the real iterancePresets[]
        # from lookuptables.cpp, already included above)
        ../../src/deluge/model/iterance/iterance_migration.cpp
        # For waveform peak math tests
        ../../src/deluge/gui/waveform/waveform_peak_math.cpp
        # For the Keos engine tests
        ../../src/dsp/keos/keos_engine.cpp
        # For MIDI message / queue tests
        ../../src/deluge/model/midi/message.cpp
        ../../src/deluge/io/midi/midi_queue.cpp
        # For integer formatting tests
        ../../src/deluge/util/format_integer.c
        # For FFT magnitude tests
        ../../src/deluge/util/fast_pythag.cpp
        # For note parameter lock tests
        ../../src/deluge/model/note/note_locks.cpp
        ../../src/deluge/model/note/note_lock_playback.cpp
        # For mic velocity's thump detector and echo canceller
        ../../src/deluge/dsp/mic_velocity/thump_detector.cpp
        ../../src/deluge/dsp/mic_velocity/echo_canceller.cpp
        ../../src/deluge/dsp/mic_velocity/velocity_map.cpp
        ../../src/deluge/dsp/mic_velocity/delay_finder.cpp
        # For odd time signatures
        ../../src/deluge/model/time_signature.cpp
        ../../src/deluge/gui/views/bar_page_layout.cpp
        ../../src/deluge/model/arrangement_meter.cpp
)

add_executable(UnitTests
        RunAllTests.cpp
        scheduler_tests.cpp
        lfo_tests.cpp
        choke_group_tests.cpp
        multisample_round_robin_tests.cpp
        round_robin_parser_tests.cpp
        scale_tests.cpp
        accidentals_tests.cpp
        value_scaling_tests.cpp
        parameter_value_tests.cpp
        clip_iterator_tests.cpp
        function_tests.cpp
        int_to_string_tests.cpp
        volume_param_gain_tests.cpp
        db_shift_tests.cpp
        sync_tests.cpp
        chord_tests.cpp
        time_tests.cpp
        clock_output_scheduler_tests.cpp
        section_sequence_tests.cpp
        name_compare_tests.cpp
        default_name_tests.cpp
        encoder_acceleration_tests.cpp
        rgb_tests.cpp
        notes_state_tests.cpp
        sample_velocity_parse_tests.cpp
        note_edit_math_tests.cpp
        iterance_migration_tests.cpp
        waveform_peak_math_tests.cpp
        midi_queue_tests.cpp
        launch_control_xl_tests.cpp
        fast_pythag_tests.cpp
        fast_divide_tests.cpp
        tick_interpolation_tests.cpp
        envelope_curve_tests.cpp
        note_locks_tests.cpp
        mic_velocity_detector_tests.cpp
        mic_velocity_echo_tests.cpp
        mic_velocity_map_tests.cpp
        mic_velocity_delay_tests.cpp
        sample_folder_index_tests.cpp
        time_signature_tests.cpp
        bar_page_layout_tests.cpp
        unipolar_cable_tests.cpp
        warble_compat_tests.cpp
        arrangement_meter_tests.cpp
        arranger_loop_tests.cpp
        keos_engine_tests.cpp
)
add_test(NAME UnitTests
        COMMAND UnitTests)
target_sources(UnitTests PRIVATE ${deluge_SOURCES})
target_include_directories(UnitTests PRIVATE
        # include the non test project source
        mocks
        ../../src
        ../../src/deluge
        ../../src/dsp
)

set_target_properties(UnitTests
        PROPERTIES
        C_STANDARD 23
        C_STANDARD_REQUIRED ON
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS ON
)

target_link_libraries(UnitTests CppUTestExt etl::etl)

# Recordings from a Deluge's internal mic, for the mic velocity tests
target_compile_definitions(UnitTests PRIVATE MIC_VELOCITY_TEST_DATA="${CMAKE_CURRENT_LIST_DIR}/data/mic_velocity")

# strchr is seemingly different in x86
target_compile_options(UnitTests PUBLIC
        $<$<COMPILE_LANGUAGE:CXX>:-fpermissive>
)
