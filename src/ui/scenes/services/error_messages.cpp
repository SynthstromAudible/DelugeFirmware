#include "ui/scenes/services/error_messages.h"

#include "base/error.h"

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

using l10n::TextId;

TextId error_message(Error error) {
	switch (error) {
	case Error::INSUFFICIENT_RAM:
		return TextId::ErrorInsufficientRam;
	case Error::INSUFFICIENT_RAM_FOR_FOLDER_CONTENTS_SIZE:
		return TextId::ErrorInsufficientRamForFolderContentsSize;
	case Error::SD_CARD:
		return TextId::ErrorSdCard;
	case Error::SD_CARD_NOT_PRESENT:
		return TextId::ErrorSdCardNotPresent;
	case Error::SD_CARD_NO_FILESYSTEM:
		return TextId::ErrorSdCardNoFilesystem;
	case Error::FILE_CORRUPTED:
		return TextId::ErrorFileCorrupted;
	case Error::FILE_NOT_FOUND:
		return TextId::ErrorFileNotFound;
	case Error::FILE_UNREADABLE:
		return TextId::ErrorFileUnreadable;
	case Error::FILE_UNSUPPORTED:
		return TextId::ErrorFileUnsupported;
	case Error::FILE_FIRMWARE_VERSION_TOO_NEW:
		return TextId::ErrorFileFirmwareVersionTooNew;
	case Error::FOLDER_DOESNT_EXIST:
		return TextId::ErrorFolderDoesntExist;
	case Error::BUG:
		return TextId::ErrorBug;
	case Error::WRITE_FAIL:
		return TextId::ErrorWriteFail;
	case Error::FILE_TOO_BIG:
		return TextId::ErrorFileTooBig;
	case Error::PRESET_IN_USE:
		return TextId::ErrorPresetInUse;
	case Error::NO_FURTHER_PRESETS:
	case Error::NO_FURTHER_FILES_THIS_DIRECTION:
		return TextId::ErrorNoFurtherFilesThisDirection;
	case Error::MAX_FILE_SIZE_REACHED:
		return TextId::ErrorMaxFileSizeReached;
	case Error::SD_CARD_FULL:
		return TextId::ErrorSdCardFull;
	case Error::FILE_NOT_LOADABLE_AS_WAVETABLE:
		return TextId::ErrorFileNotLoadableAsWavetable;
	case Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO:
		return TextId::ErrorFileNotLoadableAsWavetableBecauseStereo;
	case Error::WRITE_PROTECTED:
		return TextId::ErrorWriteProtected;
	case Error::POS_PAST_STRING:
		return TextId::StringError;
	case Error::FILE_NOT_SAVED:
		return TextId::ErrorFileNotSaved;
	case Error::TOO_MANY_OPEN_STREAMS:
		return TextId::ErrorTooManyOpenStreams;
	case Error::TooManyPatchCables:
		return TextId::ErrorTooManyPatchCables;

	default:
		return TextId::ErrorGeneric;
	}
}

} // namespace deluge::ui::scenes::services
