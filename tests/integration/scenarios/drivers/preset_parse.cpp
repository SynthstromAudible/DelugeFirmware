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

// preset_parse — reading a preset document: a JSON synth preset reads into a kit row as an XML one does, and a preset
// that cannot be read fails to load with an error, leaving nothing behind (the instrument it began is deleted whole).
//
// Gate preset-parse:
//     a JSON synth preset reads into a kit row as an XML one does; a named synth preset read into a kit row keeps its
//     name until the song adopts the drum, whose record takes it; a synth or kit preset that cannot be read (XML or
//     JSON) fails to load with an error and deletes the instrument it began, whole -- freeing it from its allocation's
//     start, not from an interior base; a synth preset or kit row whose build runs out of memory fails with
//     INSUFFICIENT_RAM, no throw escaping, as does a kit preset whose read does (main #4996)

#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_drum.h"
#include "project/param_automation.h"
#include "scenarios/drivers/driver.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"
#include "support/current_song.h"
#include "util/exceptions.h"

#include <cstdint>
#include <cstdio>
#include <new>
#include <span>
#include <string>
#include <string_view>

namespace {

using deluge::scenarios::driver::Io;

/// Where this driver's prints go: what its process wrote to stdout and stderr.
Io io{};
int failures = 0;

void check(bool ok, const char* what) {
	if (!ok) {
		failures++;
		std::fprintf(io.err, "PRESET-PARSE FAIL %s\n", what);
	}
}

/// Loads @p text as a preset of @p type and checks it fails with nothing returned.
void expectFailure(std::string_view text, bool isJson, OutputType type, const char* what) {
	char const* firstTag = nullptr;
	char const* altTag = nullptr;
	StorageManager::instrumentDocumentTags(type, &firstTag, &altTag);
	deluge::storage::TreeDocument document;
	const Error opened =
	    document.open(std::span{reinterpret_cast<const uint8_t*>(text.data()), text.size()}, isJson, firstTag, altTag);
	check(opened == Error::NONE, what);
	Instrument* instrument = nullptr;
	std::string name = "BROKEN";
	std::string dir = type == OutputType::SYNTH ? "SYNTHS" : "KITS";
	const Error error =
	    StorageManager::parseInstrumentDocument(document, currentSong, nullptr, type, false, &instrument, &name, &dir);
	document.release();
	check(error != Error::NONE && instrument == nullptr, what);
}

/// An allocation that throws when it fails while a preset's synth or kit row is built: the voice pool's reserve in
/// the Sound constructor, 384 bytes. Found by failing each size from 1 to 8192 in turn on a full preset: every other
/// allocation, the read's own included, fails without a throw or is caught where it is made. A build that stops making
/// it fails the legs on `consumed`.
constexpr size_t kThrowingAllocation = 384;

/// An allocation that throws when it fails while a kit preset is read: the song's drum record a drum's adoption makes
/// (`Song::adoptDrum`), its shared payload of 72 bytes: its retire link and count, then its five parts. Found as
/// kThrowingAllocation was, on kTwoDrumKit; a read that stops making it fails the leg on `consumed`.
constexpr size_t kThrowingKitReadAllocation = 72;

/// A kit preset of two subtractive drums, in JSON.
constexpr std::string_view kTwoDrumKit =
    R"({"firmwareVersion": "c1.4.0", "kit": {"soundSources": [)"
    R"({"sound": {"name": "KICK", "mode": "subtractive", "defaultParams": {"volume": "0x40000000"}}}, )"
    R"({"sound": {"name": "SNARE", "mode": "subtractive", "defaultParams": {"volume": "0x40000000"}}}], )"
    R"("defaultParams": {"volume": "0x40000000"}}})";

/// Loads kTwoDrumKit with kThrowingKitReadAllocation armed to fail: memory runs out while the kit's drums are read,
/// where `operator new` throws. It must fail with INSUFFICIENT_RAM, return nothing and let no throw out (main #4996).
void expectKitReadOutOfMemory() {
	constexpr const char* kWhat = "a kit preset whose read runs out of memory";
	deluge::storage::TreeDocument document;
	check(document.open(std::span{reinterpret_cast<const uint8_t*>(kTwoDrumKit.data()), kTwoDrumKit.size()}, true,
	                    "kit", "")
	          == Error::NONE,
	      kWhat);
	deluge::memory::failNextAllocationOfSize(kThrowingKitReadAllocation);
	Error error = Error::NONE;
	Instrument* made = nullptr;
	try {
		std::string name = "OOM";
		std::string dir = "KITS";
		error = StorageManager::parseInstrumentDocument(document, currentSong, nullptr, OutputType::KIT, false, &made,
		                                                &name, &dir);
	} catch (deluge::exception) {
		std::fprintf(io.err, "PRESET-PARSE the out-of-memory throw left the load: %s\n", kWhat);
		error = Error::UNSPECIFIED;
	}
	const bool consumed = !deluge::memory::allocationFailurePending();
	if (!consumed) {
		(void)deluge::memory::injectedAllocationFailure(kThrowingKitReadAllocation);
	}
	document.release();
	std::fprintf(io.out, "PRESET-PARSE oom %s error=%d returned=%d consumed=%d\n", kWhat, static_cast<int>(error),
	             made != nullptr ? 1 : 0, consumed ? 1 : 0);
	check(consumed && error == Error::INSUFFICIENT_RAM && made == nullptr, kWhat);
}

/// Loads @p text as a synth preset, or into a kit row with @p drum, with kThrowingAllocation armed to fail: memory runs
/// out while the instrument or drum is built, where `operator new` throws. It must fail with INSUFFICIENT_RAM, return
/// nothing and let no throw out (main #4996).
void expectOutOfMemory(const std::string& text, bool drum, const char* what) {
	deluge::storage::TreeDocument document;
	check(document.open(std::span{reinterpret_cast<const uint8_t*>(text.data()), text.size()}, false, "sound", "synth")
	          == Error::NONE,
	      what);
	deluge::memory::failNextAllocationOfSize(kThrowingAllocation);
	Error error = Error::NONE;
	bool returned = false;
	try {
		if (drum) {
			SoundDrum* made = nullptr;
			error = StorageManager::parseSynthDrumDocument(document, currentSong, nullptr, &made);
			returned = made != nullptr;
		}
		else {
			Instrument* made = nullptr;
			std::string name = "OOM";
			std::string dir = "SYNTHS";
			error = StorageManager::parseInstrumentDocument(document, currentSong, nullptr, OutputType::SYNTH, false,
			                                                &made, &name, &dir);
			returned = made != nullptr;
		}
	} catch (deluge::exception) {
		std::fprintf(io.err, "PRESET-PARSE the out-of-memory throw left the load: %s\n", what);
		error = Error::UNSPECIFIED;
	}
	const bool consumed = !deluge::memory::allocationFailurePending();
	if (!consumed) {
		(void)deluge::memory::injectedAllocationFailure(kThrowingAllocation);
	}
	document.release();
	std::fprintf(io.out, "PRESET-PARSE oom %s error=%d returned=%d consumed=%d\n", what, static_cast<int>(error),
	             returned ? 1 : 0, consumed ? 1 : 0);
	check(consumed && error == Error::INSUFFICIENT_RAM && !returned, what);
}

/// A song for the preset to be loaded into, as a preset is always loaded into one.
Song* freshSong() {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	return song;
}

int preset_parse_main(int /*argc*/, char** /*argv*/, Io driverIo) {
	io = driverIo;
	deluge::test::make_current(freshSong()); // the driver step puts the booted song back afterwards
	expectFailure(R"(<?xml version="1.0" encoding="UTF-8"?><sound mode="subtractive"></sound>)", false,
	              OutputType::SYNTH, "a synth preset without params");
	expectFailure(R"({"firmwareVersion": "c1.3.0", "sound": {"mode": "subtractive"}})", true, OutputType::SYNTH,
	              "a JSON synth preset without params");
	{
		constexpr std::string_view kJsonSynth = R"({"firmwareVersion": "c1.3.0", "sound": {"mode": "subtractive",
			"defaultParams": {"volume": "0x50000000"}}})";
		deluge::storage::TreeDocument document;
		check(document.open(std::span{reinterpret_cast<const uint8_t*>(kJsonSynth.data()), kJsonSynth.size()}, true,
		                    "sound", "synth")
		          == Error::NONE,
		      "a JSON synth preset opens for a kit row");
		SoundDrum* drum = nullptr;
		const Error error = StorageManager::parseSynthDrumDocument(document, currentSong, nullptr, &drum);
		document.release();
		check(error == Error::NONE && drum != nullptr, "a JSON synth preset reads into a kit row");
		check(drum != nullptr && deluge::bridge::held_params(drum, nullptr) != nullptr,
		      "a JSON synth preset read into a kit row has its params");
	}
	{
		// A synth preset carries its name, and a kit row reads it before any song record holds the drum: the drum
		// keeps the name until it is adopted, and its record takes it then.
		constexpr std::string_view kNamedSynth =
		    R"(<?xml version="1.0" encoding="UTF-8"?><sound name="BASS" mode="subtractive">)"
		    R"(<defaultParams volume="0x40000000"/></sound>)";
		deluge::storage::TreeDocument document;
		check(document.open(std::span{reinterpret_cast<const uint8_t*>(kNamedSynth.data()), kNamedSynth.size()}, false,
		                    "sound", "synth")
		          == Error::NONE,
		      "a named synth preset opens for a kit row");
		SoundDrum* drum = nullptr;
		const Error error = StorageManager::parseSynthDrumDocument(document, currentSong, nullptr, &drum);
		document.release();
		check(error == Error::NONE && drum != nullptr, "a named synth preset reads into a kit row");
		if (drum != nullptr) {
			check(drum->name() == "BASS", "a kit row read from a named preset keeps its name before it is adopted");
			currentSong->adoptDrum(drum);
			check(drum->doc() != nullptr && drum->doc()->identity->name == "BASS",
			      "a kit row read from a named preset gives its name to its record");
		}
	}
	{
		// An unstamped synth with its filter open and half resonance: no old-file rule changes it (the upgrader
		// converts files that old), so it reads -- and saves -- as its file says.
		constexpr std::string_view kOldSynth =
		    R"(<?xml version="1.0" encoding="UTF-8"?><sound mode="subtractive"><defaultParams lpfFrequency="0x7FFFFFFF" )"
		    R"(lpfResonance="0x00000000" volume="0x40000000"/></sound>)";
		deluge::storage::TreeDocument document;
		check(document.open(std::span{reinterpret_cast<const uint8_t*>(kOldSynth.data()), kOldSynth.size()}, false,
		                    "sound", "synth")
		          == Error::NONE,
		      "an old synth preset opens");
		Instrument* instrument = nullptr;
		std::string name = "OLD";
		std::string dir = "SYNTHS";
		const Error error = StorageManager::parseInstrumentDocument(document, currentSong, nullptr, OutputType::SYNTH,
		                                                            false, &instrument, &name, &dir);
		document.release();
		check(error == Error::NONE && instrument != nullptr, "an old synth preset loads");
		if (instrument != nullptr) {
			auto* sound = static_cast<SoundInstrument*>(instrument);
			ParamManager* manager = deluge::bridge::held_params(sound, nullptr);
			PatchedParamSet* patched = manager != nullptr ? manager->getPatchedParamSet() : nullptr;
			check(patched != nullptr
			          && base_value(0, *patched->docForParam(deluge::modulation::params::LOCAL_LPF_RESONANCE)) == 0,
			      "an unstamped synth's resonance reads as its file says");
		}
	}
	{
		const std::string synth = R"(<?xml version="1.0" encoding="UTF-8"?><sound mode="subtractive">)"
		                          R"(<defaultParams volume="0x40000000"/></sound>)";
		expectOutOfMemory(synth, false, "a synth preset that runs out of memory");
		expectOutOfMemory(synth, true, "a kit row preset that runs out of memory");
		expectKitReadOutOfMemory();
	}
	if (failures == 0) {
		std::fprintf(io.out, "preset_parse: OK\n");
	}
	return failures ? 1 : 0;
}

} // namespace

DELUGE_DRIVER_SCENARIO(preset_parse, preset_parse_main)
