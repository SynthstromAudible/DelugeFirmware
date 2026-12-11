# deluge_resources: the shared resource provider (float wavetables leased by path, built-in or from WAV files, built
# off the audio tier) and the desktop's seams (a worker thread, the disk, the heap). Hosts link it; the plugin
# contract (deluge_plugin) stays header-only and thread-free. Not built for the device: its host (F5) gives its own
# seams.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
  return()
endif()

find_package(Threads REQUIRED)
add_library(deluge_resources STATIC
  resource_provider.cpp
  wav_reader.cpp
  host_seams.cpp
)
deluge_library_target(deluge_resources)
target_include_directories(deluge_resources PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
target_link_libraries(deluge_resources PUBLIC deluge_plugin deluge_dsp_float PRIVATE Threads::Threads)
