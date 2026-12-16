// The firmware's start-up and main loop (deluge.cpp), which the instrument tests don't build. Each function has the
// firmware's signature and fails the test which calls it (unbuilt.h); each variable has its type and the value
// deluge.cpp gives it.
#include "deluge.h"
#include "extern.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "unbuilt.h"

// Declared by the firmware where it calls them (load_song_ui.cpp), and defined in deluge.cpp.
void setUIForLoadedSong(Song* song);
void setupBlankSong();
// Declared by the firmware where it calls them (ui_timer_manager.cpp).
void inputRoutine();
void batteryLEDBlink();

void setUIForLoadedSong(Song* /*song*/) {
	unbuiltFirmware();
}
void setupBlankSong() {
	unbuiltFirmware();
}
void inputRoutine() {
	unbuiltFirmware();
}
void batteryLEDBlink() {
	unbuiltFirmware();
}
void deleteOldSongBeforeLoadingNew() {
	unbuiltFirmware();
}
// The keyboard's drum layout asks it of every pad pressed, so it has deluge.cpp's body.
bool isShortPress(uint32_t pressTime) {
	return ((int32_t)(AudioEngine::audioSampleTimer - pressTime) < FlashStorage::holdTime);
}
namespace Deluge {
void factoryReset() {
	unbuiltFirmware();
}
} // namespace Deluge

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
// The song the firmware works on. The tests make their own.
Song* currentSong = nullptr;
Song* preLoadedSong = nullptr;
bool preLoadedSongIsComplete = false;
bool sdRoutineLock = false;
bool allowSomeUserActionsEvenWhenInCardRoutine = false;
uint16_t batteryMV = 0;
uint32_t picFirmwareVersion = 0;

// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
