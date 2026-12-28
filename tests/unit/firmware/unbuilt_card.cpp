// The SD card below its file system, which the instrument tests don't build: the disk access FatFs calls
// (RZA1/diskio.c), the card's asynchronous reads (RZA1/sdhi) and the firmware's card routine (drivers/sd/sd.c). FatFs
// itself is built. No card is in (unbuilt.h), unless a test puts in one held in memory (firmware_host::CardIn): a blank
// FAT16 volume, which FatFs reads and writes as it does a card's sectors.
#include "firmware_host.h"
#include "storage/storage_manager.h"
#include "unbuilt.h"
#include <array>
#include <cstring>
#include <vector>

extern "C" {
#include "RZA1/sdhi/inc/sd_async.h"
#include "diskio.h"
#include "ff.h"
}

namespace {
constexpr UINT kSectorSize = 512;
// 16 MiB, at 4 sectors a cluster: FAT16, which needs 4,085 clusters or more.
constexpr DWORD kSectors = 32768;
constexpr BYTE kSectorsPerCluster = 4;
constexpr WORD kRootEntries = 512;
constexpr WORD kSectorsPerFat = 32;

// The card in memory, a sector after another; empty when no card is in.
std::vector<BYTE>& card() {
	static std::vector<BYTE> sectors;
	return sectors;
}
bool cardIn() {
	return !card().empty();
}

void put16(std::vector<BYTE>& to, size_t at, WORD value) {
	to[at] = static_cast<BYTE>(value);
	to[at + 1] = static_cast<BYTE>(value >> 8);
}
void put32(std::vector<BYTE>& to, size_t at, DWORD value) {
	put16(to, at, static_cast<WORD>(value));
	put16(to, at + 2, static_cast<WORD>(value >> 16));
}

// A blank FAT16 volume over the whole card, as a card formatted without a partition table: its boot sector, two empty
// FATs and an empty root directory. FatFs is built without f_mkfs() (ffconf.h), so the tests format it themselves.
void format(std::vector<BYTE>& sectors) {
	sectors.assign(static_cast<size_t>(kSectors) * kSectorSize, 0);
	constexpr std::array<BYTE, 3> kJump{0xEB, 0x3C, 0x90};
	std::memcpy(sectors.data(), kJump.data(), kJump.size());
	std::memcpy(&sectors[3], "MSDOS5.0", 8);
	put16(sectors, 11, kSectorSize);
	sectors[13] = kSectorsPerCluster;
	put16(sectors, 14, 1); // Reserved sectors: the boot sector
	sectors[16] = 2;       // FATs
	put16(sectors, 17, kRootEntries);
	put16(sectors, 19, static_cast<WORD>(kSectors));
	sectors[21] = 0xF8; // A fixed disk
	put16(sectors, 22, kSectorsPerFat);
	put16(sectors, 24, 63);  // Sectors a track
	put16(sectors, 26, 255); // Heads
	sectors[36] = 0x80;      // Drive number
	sectors[38] = 0x29;      // Extended boot signature
	put32(sectors, 39, 0x12345678);
	std::memcpy(&sectors[43], "NO NAME    ", 11);
	std::memcpy(&sectors[54], "FAT16   ", 8);
	sectors[510] = 0x55;
	sectors[511] = 0xAA;
	// Each FAT's first two entries: the media and an end of chain.
	for (size_t fat = 0; fat < 2; ++fat) {
		size_t at = (1 + fat * kSectorsPerFat) * kSectorSize;
		put16(sectors, at, 0xFFF8);
		put16(sectors, at + 2, 0xFFFF);
	}
}
} // namespace

namespace firmware_host {
Error insertCard() {
	format(card());
	// Mounted at once, as start-up mounts a card it finds, which reads how much of it is free (fileSystem.free_clst):
	// a mount left until the first access reads as a full card to the firmware's check (checkSpaceOnCard()).
	if (!fileSystem.mount(1)) {
		return Error::SD_CARD;
	}
	return StorageManager::initSD();
}
void removeCard() {
	f_mount(nullptr, "", 0);
	card().clear();
	card().shrink_to_fit();
}
} // namespace firmware_host

// The names are the firmware's.
// NOLINTBEGIN(readability-identifier-naming)
extern "C" {
// Declared by the firmware where it calls it (audio_file_manager.cpp).
DRESULT disk_read_without_streaming_first(BYTE pdrv, BYTE* buff, DWORD sector, UINT count);

// Without a card in, the firmware asks, and leaves the card alone (e.g. the audio routine's cluster loading). With the
// card in memory in, it's ready, as a card the firmware has initialised.
DSTATUS disk_initialize(BYTE /*pdrv*/) {
	return cardIn() ? 0 : STA_NOINIT | STA_NODISK;
}
DSTATUS disk_status(BYTE /*pdrv*/) {
	return cardIn() ? 0 : STA_NOINIT | STA_NODISK;
}
DRESULT disk_read(BYTE /*pdrv*/, BYTE* buff, LBA_t sector, UINT count) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
	if (sector + count > kSectors) {
		return RES_PARERR;
	}
	std::memcpy(buff, &card()[static_cast<size_t>(sector) * kSectorSize], static_cast<size_t>(count) * kSectorSize);
	return RES_OK;
}
DRESULT disk_read_without_streaming_first(BYTE pdrv, BYTE* buff, DWORD sector, UINT count) {
	return disk_read(pdrv, buff, sector, count);
}
DRESULT disk_write(BYTE /*pdrv*/, const BYTE* buff, LBA_t sector, UINT count) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
	if (sector + count > kSectors) {
		return RES_PARERR;
	}
	std::memcpy(&card()[static_cast<size_t>(sector) * kSectorSize], buff, static_cast<size_t>(count) * kSectorSize);
	return RES_OK;
}
DRESULT disk_ioctl(BYTE /*pdrv*/, BYTE cmd, void* buff) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
	switch (cmd) {
	case CTRL_SYNC:
		return RES_OK;
	case GET_SECTOR_COUNT:
		*static_cast<LBA_t*>(buff) = kSectors;
		return RES_OK;
	case GET_SECTOR_SIZE:
		*static_cast<WORD*>(buff) = kSectorSize;
		return RES_OK;
	case GET_BLOCK_SIZE:
		*static_cast<DWORD*>(buff) = 1;
		return RES_OK;
	default:
		return RES_PARERR;
	}
}
// Every file written to the card in memory is dated 1 January 2026, midnight.
DWORD get_fattime(void) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
	return (static_cast<DWORD>(2026 - 1980) << 25) | (1U << 21) | (1U << 16);
}
void sd_async_init(int /*sd_port*/, SdAsyncNextFn /*next*/, SdAsyncDoneFn /*done*/) {
	unbuiltFirmware();
}
// The card's asynchronous reads, which stream samples' clusters (AudioFileManager::loadAnyEnqueuedClusters()). The card
// in memory streams none: the firmware kicks and checks them between its other reads, which come to nothing, so a
// test loading a sample would find its clusters never arrive.
void sd_async_kick(void) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
}
void sd_async_check_timeout(void) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
}
void sd_async_recover(void) {
	if (!cardIn()) {
		unbuiltFirmware();
	}
}
// The audio and the other routines the device runs while it waits for its card, which the tests don't: with the card in
// memory in, a read or write doesn't wait.
void routineForSD(void) {
	if (firmware_host::card_routine) {
		firmware_host::card_routine();
		return;
	}
	if (!cardIn()) {
		unbuiltFirmware();
	}
}

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
volatile uint32_t sdCardChangeCount = 0;
uint8_t currentlyAccessingCard = 0;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
}
// NOLINTEND(readability-identifier-naming)

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::function<void()> firmware_host::card_routine;
