/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

// Every error code names the text it showed before `error_messages` moved into the scenes' services.

#include "ui/scenes/services/error_messages.h"

#include "base/error.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import std.compat;

using deluge::Error;

namespace {

/// @brief A code with a text of its own, and that text.
struct ErrorText {
	Error error;
	std::string_view text;
};

/// @brief The text every other code shows.
constexpr std::string_view kGeneric = "You've encountered an unspecified error. Please report this bug.";

/// @brief The codes with a text of their own, in code order.
constexpr std::array kErrorTexts{
    ErrorText{Error::INSUFFICIENT_RAM, "Insufficient RAM"},
    ErrorText{Error::SD_CARD, "SD card error"},
    ErrorText{Error::NO_FURTHER_PRESETS, "No more presets found"},
    ErrorText{Error::FILE_CORRUPTED, "File corrupted"},
    ErrorText{Error::FILE_UNREADABLE, "File unreadable"},
    ErrorText{Error::FILE_UNSUPPORTED, "File unsupported"},
    ErrorText{Error::FILE_FIRMWARE_VERSION_TOO_NEW, "Your firmware version is too old to open this file"},
    ErrorText{Error::FOLDER_DOESNT_EXIST, "Folder not found"},
    ErrorText{Error::WRITE_PROTECTED, "Card is write-protected"},
    ErrorText{Error::BUG, "Bug encountered"},
    ErrorText{Error::WRITE_FAIL, "SD card write error"},
    ErrorText{Error::FILE_TOO_BIG, "File too large"},
    ErrorText{Error::PRESET_IN_USE, "This preset is in-use elsewhere in your song"},
    ErrorText{Error::NO_FURTHER_FILES_THIS_DIRECTION, "No more presets found"},
    ErrorText{Error::FILE_NOT_FOUND, "File not found"},
    ErrorText{Error::MAX_FILE_SIZE_REACHED, "Maximum file size reached"},
    ErrorText{Error::SD_CARD_FULL, "SD card full"},
    ErrorText{Error::FILE_NOT_LOADABLE_AS_WAVETABLE, "File does not contain wavetable data"},
    ErrorText{Error::FILE_NOT_LOADABLE_AS_WAVETABLE_BECAUSE_STEREO, "Stereo files cannot be used as wavetables"},
    ErrorText{Error::INSUFFICIENT_RAM_FOR_FOLDER_CONTENTS_SIZE, "Too many files in folder"},
    ErrorText{Error::SD_CARD_NOT_PRESENT, "No SD card present"},
    ErrorText{Error::SD_CARD_NO_FILESYSTEM, "Please use FAT32-formatted card"},
    ErrorText{Error::POS_PAST_STRING, "Messed up moving strings around"},
    ErrorText{Error::FILE_NOT_SAVED, "Must save file before loading / cloning it"},
    ErrorText{Error::TOO_MANY_OPEN_STREAMS, "Too many samples open at once"},
    ErrorText{Error::TooManyPatchCables, "Too many patch cables"},
};

/// @brief The text @p error shows.
std::string shown(Error error) {
	return std::string{deluge::ui::l10n::text(deluge::ui::scenes::services::error_message(error))};
}

/// @brief The text the table gives @p error, or the generic one.
std::string expected(Error error) {
	const auto* found = std::ranges::find(kErrorTexts, error, &ErrorText::error);
	return std::string{found != kErrorTexts.end() ? found->text : kGeneric};
}

} // namespace

// clang-format off
describe error_message_texts("services::error_message", ${
	it("names every code's text as before", _ {
		for (size_t code = 0; code < deluge::kErrorCount; ++code) {
			const auto error = static_cast<Error>(code);
			expect(shown(error)).to_equal(expected(error));
		}
	});
	it("names the generic text for a value past the codes", _ {
		expect(shown(static_cast<Error>(deluge::kErrorCount))).to_equal(std::string{kGeneric});
		expect(shown(static_cast<Error>(-1))).to_equal(std::string{kGeneric});
	});
});
// clang-format on

DELUGE_SPEC(error_message_texts_spec, error_message_texts)
