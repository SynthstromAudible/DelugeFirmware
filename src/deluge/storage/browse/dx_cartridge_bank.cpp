/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "storage/browse/dx_cartridge_bank.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/source_constants.h"
#include "io/file.hpp"
#include "libdeluge/file_io.h"
#include "memory/allocate_unique.h"
#include "memory/sdram_allocator.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_instrument.h"
#include "storage/DX7Cartridge.h"
#include "util/functions.h"
#include "util/outcome.h"
import std.compat;
import deluge.serialization.value;

namespace {

/// @brief The cartridge refused, the UI told why.
void refuseCartridge(deluge::base::notify::DxCartridgeError why) {
	deluge::outcome::failed(Error::NONE, deluge::base::notify::Where::Cartridge, std::to_underlying(why));
}

/// Everything from the size check onward: no file, no card, just bytes. Both arms end here, so the
/// popups and the checksum-tolerance rule have exactly one home.
bool parseCartridge(std::span<std::byte> readbuffer, DX7Cartridge* data) {
	using namespace deluge;
	using enum deluge::base::notify::DxCartridgeError;
	constexpr size_t minSize = kSmallSysexSize;

	if (readbuffer.size() < minSize) {
		refuseCartridge(FileTooSmall);
	}

	base::notify::DxCartridgeError error = data->load(readbuffer);
	if (error != None) {
		// Allow loading to continue for checksum errors, but fail for other errors
		if (error != ChecksumFail) {
			refuseCartridge(error);
			return false;
		}
	}

	return true;
}

bool openFile(std::string_view path, DX7Cartridge* data) {
	using namespace deluge;
	using enum deluge::base::notify::DxCartridgeError;
	constexpr size_t minSize = kSmallSysexSize;

	auto opened = io::File::open(path, DELUGE_FILE_READ);
	if (!opened) {
		return false; // fail quickly if the file doesn't exist / can't open
	}
	io::File file = std::move(*opened);

	const auto size = file.size();
	if (!size) {
		return false;
	}
	const uint32_t filesize = *size;
	if (filesize < minSize) {
		refuseCartridge(FileTooSmall);
	}

	int readsize = std::min((int)filesize, 8192);

	auto allocated = allocate_unique<std::byte, memory::sdram_allocator>(readsize);
	if (!allocated) {
		refuseCartridge(ReadError);
		return false;
	}
	std::unique_ptr buffer = std::move(*allocated);

	const auto read = file.read(std::span<std::byte>(buffer.get(), static_cast<size_t>(readsize)));
	if (!read) {
		return false;
	}
	return parseCartridge(*read, data);
}

} // namespace

namespace deluge::storage::browse {

DX7Cartridge*& dxCartridgeBank() {
	static DX7Cartridge* bank = nullptr;
	return bank;
}

bool loadDxCartridgeFile(std::string_view path) {
	DX7Cartridge*& bank = dxCartridgeBank();
	if (bank == nullptr) {
		bank = new DX7Cartridge();
	}
	return openFile(path, bank);
}

bool loadDxCartridgeBytes(std::span<std::byte> bytes) {
	DX7Cartridge*& bank = dxCartridgeBank();
	if (bank == nullptr) {
		bank = new DX7Cartridge();
	}
	return parseCartridge(bytes, bank);
}

void loadDxProgram(::Sound& sound, DX7Cartridge& cartridge, int32_t program,
                   const std::optional<deluge::edits::StepOpening>& step) {
	if (sound.getSynthMode() != SynthMode::Dx7 || sound.dx7Patch.ensure() == nullptr) {
		return;
	}
	std::optional<deluge::instruments::classic::DxPatchState> patch = sound.dx7Patch.state();
	cartridge.unpackProgram(patch->params, program);
	deluge::edits::dxPatchFor(sound, *patch, step);
	sound.killAllVoices();
	// The synth a DX7 bank is loaded into takes the program's name until it is saved. A drum's kit keeps its own.
	if (sound.isDrum()) {
		return;
	}
	Instrument* instrument = static_cast<SoundInstrument*>(&sound);
	if (instrument->type == OutputType::SYNTH && !instrument->mightExistOnCard) {
		char name[11];
		cartridge.getProgramName(program, name);
		if (name[0] != 0) {
			deluge::edits::trackSettingFor(*instrument, "name", deluge::serialization::Value::make_text(name), step);
		}
	}
}

} // namespace deluge::storage::browse
