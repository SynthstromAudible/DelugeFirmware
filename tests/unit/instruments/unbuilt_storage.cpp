// Firmware the instrument tests refer to and don't build. The SD card: files, clusters and loading.
// Each function here has the firmware's signature and fails the test which calls it (unbuilt.h).
#include "deluge.h"
#include "diskio.h"
#include "fatfs/fatfs.hpp"
#include "ff.h"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/wave_table/wave_table.h"
#include "unbuilt.h"

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
void AudioFile::addReason() {
	unbuiltFirmware();
}
void AudioFile::removeReason(char const* /*errorCode*/) {
	unbuiltFirmware();
}
void AudioFileManager::claimPrefetch(Cluster const* /*cluster*/) {
	unbuiltFirmware();
}
void AudioFileManager::firstCardRead() {
	unbuiltFirmware();
}
AudioFile* AudioFileManager::getAudioFileFromFilename(String& /*fileName*/, bool /*mayReadCard*/, Error* /*error*/,
                                                      FilePointer* /*filePointer*/, AudioFileType /*type*/,
                                                      bool /*makeWaveTableWorkAtAllCosts*/) {
	unbuiltFirmware();
}
bool AudioFileManager::loadCluster(Cluster& /*cluster*/, int32_t /*minNumReasonsAfter*/) {
	unbuiltFirmware();
}
bool AudioFileManager::loadEnqueuedClusterNow(Cluster& /*cluster*/) {
	unbuiltFirmware();
}
bool AudioFileManager::prefetchCluster(Sample* /*sample*/, int32_t /*clusterIndex*/) {
	unbuiltFirmware();
}
void AudioFileManager::releaseAllPrefetches() {
	unbuiltFirmware();
}
void AudioFileManager::releasePrefetchesForSample(Sample const* /*sample*/) {
	unbuiltFirmware();
}
void AudioFileManager::removeReasonFromCluster(Cluster& /*cluster*/, char const* /*errorCode*/, bool /*deletingSong*/) {
	unbuiltFirmware();
}
Error AudioFileManager::setupAlternateAudioFileDir(String& /*newPath*/, char const* /*rootDir*/,
                                                   const char* /*songFilenameWithoutExtension*/) {
	unbuiltFirmware();
}
void AudioFileManager::thingBeginningLoading(ThingType /*newThingType*/) {
	unbuiltFirmware();
}
void AudioFileManager::thingFinishedLoading() {
	unbuiltFirmware();
}
void Cluster::addReason() {
	unbuiltFirmware();
}
Cluster* Cluster::create(Cluster::Type /*type*/, bool /*shouldAddReasons*/, void* /*dontStealFromThing*/) {
	unbuiltFirmware();
}
void Cluster::destroy() {
	unbuiltFirmware();
}
uint32_t WaveTable::render(int32_t* /*outputBuffer*/, int32_t /*numSamples*/, uint32_t /*phaseIncrementNow*/,
                           uint32_t /*phase*/, bool /*doOscSync*/, uint32_t /*resetterPhase*/,
                           uint32_t /*resetterPhaseIncrement*/, int32_t /*resetterDivideByPhaseIncrement*/,
                           uint32_t /*retriggerPhase*/, int32_t /*waveIndex*/, int32_t /*waveIndexIncrement*/) {
	unbuiltFirmware();
}
namespace FatFS {
std::expected<void, Error> mkdir(std::string_view /*path*/) {
	unbuiltFirmware();
}
std::expected<File, Error> File::open(std::string_view /*path*/, FileAccessMode /*mode*/) {
	unbuiltFirmware();
}
std::expected<bool, Error> Filesystem::mount(BYTE /*opt*/, char const* /*path*/) {
	unbuiltFirmware();
}
} // namespace FatFS
extern "C" {
// The card's driver and FatFs.
void routineForSD(void) {
	unbuiltFirmware();
}
DSTATUS disk_status(BYTE /*pdrv*/) {
	unbuiltFirmware();
}
FRESULT f_close(FIL* /*fp*/) {
	unbuiltFirmware();
}
FRESULT f_closedir(DIR* /*dp*/) {
	unbuiltFirmware();
}
FRESULT f_lseek(FIL* /*fp*/, FSIZE_t /*ofs*/) {
	unbuiltFirmware();
}
FRESULT f_open(FIL* /*fp*/, const TCHAR* /*path*/, BYTE /*mode*/) {
	unbuiltFirmware();
}
FRESULT f_read(FIL* /*fp*/, void* /*buff*/, UINT /*btr*/, UINT* /*br*/) {
	unbuiltFirmware();
}
FRESULT f_write(FIL* /*fp*/, const void* /*buff*/, UINT /*btw*/, UINT* /*bw*/) {
	unbuiltFirmware();
}
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)
