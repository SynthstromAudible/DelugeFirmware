// The SD card below its file system, which the instrument tests don't build: the disk access FatFs calls
// (RZA1/diskio.c), the card's asynchronous reads (RZA1/sdhi) and the firmware's card routine (drivers/sd/sd.c). FatFs
// itself is built. No card is in (unbuilt.h).
#include "firmware_host.h"
#include "unbuilt.h"

extern "C" {
#include "RZA1/sdhi/inc/sd_async.h"
#include "diskio.h"
#include "ff.h"
}

// The names are the firmware's.
// NOLINTBEGIN(readability-identifier-naming)
extern "C" {
// Declared by the firmware where it calls it (audio_file_manager.cpp).
DRESULT disk_read_without_streaming_first(BYTE pdrv, BYTE* buff, DWORD sector, UINT count);

// No card is in: the firmware asks, and leaves the card alone (e.g. the audio routine's cluster loading).
DSTATUS disk_initialize(BYTE /*pdrv*/) {
	return STA_NOINIT | STA_NODISK;
}
DSTATUS disk_status(BYTE /*pdrv*/) {
	return STA_NOINIT | STA_NODISK;
}
DRESULT disk_read(BYTE /*pdrv*/, BYTE* /*buff*/, LBA_t /*sector*/, UINT /*count*/) {
	unbuiltFirmware();
}
DRESULT disk_read_without_streaming_first(BYTE /*pdrv*/, BYTE* /*buff*/, DWORD /*sector*/, UINT /*count*/) {
	unbuiltFirmware();
}
DRESULT disk_write(BYTE /*pdrv*/, const BYTE* /*buff*/, LBA_t /*sector*/, UINT /*count*/) {
	unbuiltFirmware();
}
DRESULT disk_ioctl(BYTE /*pdrv*/, BYTE /*cmd*/, void* /*buff*/) {
	unbuiltFirmware();
}
DWORD get_fattime(void) {
	unbuiltFirmware();
}
void sd_async_init(int /*sd_port*/, SdAsyncNextFn /*next*/, SdAsyncDoneFn /*done*/) {
	unbuiltFirmware();
}
void sd_async_kick(void) {
	unbuiltFirmware();
}
void sd_async_check_timeout(void) {
	unbuiltFirmware();
}
void sd_async_recover(void) {
	unbuiltFirmware();
}
void routineForSD(void) {
	if (firmware_host::card_routine) {
		firmware_host::card_routine();
		return;
	}
	unbuiltFirmware();
}

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
volatile uint32_t sdCardChangeCount = 0;
uint8_t currentlyAccessingCard = 0;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
}
// NOLINTEND(readability-identifier-naming)

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::function<void()> firmware_host::card_routine;
