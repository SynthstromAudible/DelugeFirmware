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

// engine_settings <song|preset> <SONG|SYNTH|KIT> — a sound's settings through its slot. Every output's and sound
// drum's sound in a loaded song or preset is bound to its slot; so is a synth added to a running song and one that
// replaces another. Every legal value of every setting path an Edit maps is set on every bound sound through
// SetEngineSetting: after each, the slot holds the value, the slot's instrument entries are the encoding of the
// sound's state (equation 1), and the sound's snapshot is the one its state projects (equation 2); then the old value
// is restored. Each oscillator keeps its tuning while FM. A loaded sample oscillator's own tuning is in its range
// and a ring-mod sound's sample oscillator loads as a wavetable one. A kit's affect-entire leg sets one path on all its
// sound drums at once. Exit: 0 every check holds; 1 the file does not load; 2 usage/IO; 3 a check fails (printed).

#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "extern.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/set_source_ranges.h"
#include "model/fx/chain_params.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/project_bridge/source_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/song_settings.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "scenarios/slot_coherence.h"
#include "serialization/tree.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"
#include "storage/value_serializer.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

import deluge.serialization.value;

namespace {

/// @brief Apply @p edit as the app applies an Edit in a job of its own: the job's end publishes the lanes the Edit
///        marked and clears the marks. Without it each later Edit would match every collection an earlier one marked
///        against its snapshot again.
Error applyAsJob(deluge::edits::Context& ctx, deluge::edits::Edit& edit) {
	const Error error = deluge::edits::apply(ctx, edit);
	deluge::modulation::publishDirtyLanes(true);
	return error;
}

using deluge::serialization::Value;

using deluge::scenarios::driver::Io;

/// Where this driver's prints go.
Io io{};

/// A song for a file to be loaded into.
Song* freshSong() {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	return song;
}

/// The song in @p bytes (of @p format), loaded as the app loads a song; nullptr on a load failure.
Song* loadSong(std::string_view bytes, deluge::storage::DocumentFormat format) {
	Song* song = freshSong();
	std::optional<deluge::serialization::Value> tree = parseDocument(bytes, format);
	if (!tree) {
		return nullptr;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
	Error e = openTreeFile(adapter, "song", format);
	if (e == Error::NONE) {
		e = deluge::bridge::loadSong(*song, adapter);
	}
	if (e != Error::NONE) {
		return nullptr;
	}
	deluge::test::make_current(song);
	song->setCurrentClip(nullptr);
	return song;
}

/// The instrument the preset in @p bytes (written as @p format) holds, read into @p song as the app reads a preset (not
/// yet in its outputs).
Instrument* loadPreset(std::string_view bytes, deluge::storage::DocumentFormat format, OutputType type, Song& song) {
	char const* firstTag = nullptr;
	char const* altTag = nullptr;
	StorageManager::instrumentDocumentTags(type, &firstTag, &altTag);
	deluge::storage::TreeDocument document;
	if (document.open(std::span{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()},
	                  format == deluge::storage::DocumentFormat::JSON, firstTag, altTag)
	    != Error::NONE) {
		return nullptr;
	}
	Instrument* instrument = nullptr;
	std::string name = "PRESET";
	std::string dir = type == OutputType::SYNTH ? "SYNTHS" : "KITS";
	const Error e =
	    StorageManager::parseInstrumentDocument(document, &song, nullptr, type, false, &instrument, &name, &dir);
	document.release();
	return e == Error::NONE ? instrument : nullptr;
}

/// Every sound of @p output: a synth's own, or a kit's sound drums.
void forEachSound(Output& output, const std::function<void(Sound&, const char*)>& visit) {
	if (output.type == OutputType::SYNTH) {
		visit(*static_cast<SoundInstrument*>(&output), "synth");
	}
	else if (output.type == OutputType::KIT) {
		for (Drum* drum : static_cast<Kit*>(&output)->drums()) {
			if (drum->type == DrumType::SOUND) {
				visit(*static_cast<SoundDrum*>(drum), "drum");
			}
		}
	}
}

/// 0 when every sound of @p output is bound to its slot, else 3 after printing the first that is not.
int expectBound(Output& output, const char* how) {
	int code = 0;
	if (output.doc() == nullptr) {
		std::fprintf(io.err, "UNBOUND %s: output %s has no record\n", how, output.name.c_str());
		return 3;
	}
	forEachSound(output, [&](Sound& sound, const char* kind) {
		const bool slotted = kind == std::string_view{"synth"}
		                         ? output.doc()->instrument.has_value()
		                         : (static_cast<SoundDrum&>(sound).doc() != nullptr
		                            && static_cast<SoundDrum&>(sound).doc()->instrument.has_value());
		if (code == 0 && !slotted) {
			std::fprintf(io.err, "UNBOUND %s: a %s of %s has no slot\n", how, kind, output.name.c_str());
			code = 3;
		}
	});
	return code;
}

/// The setting paths an Edit maps so far.
constexpr std::array<std::string_view, 70> kEditedPaths{
    "polyphonic",
    "voicePriority",
    "maxVoices",
    "mode",
    "transpose",
    "cents",
    "osc1/type",
    "osc1/transpose",
    "osc1/cents",
    "osc1/retrigPhase",
    "osc1/loopMode",
    "osc1/reversed",
    "osc1/timeStretchEnable",
    "osc1/timeStretchAmount",
    "osc1/linearInterpolation",
    "osc2/type",
    "osc2/transpose",
    "osc2/cents",
    "osc2/retrigPhase",
    "osc2/loopMode",
    "osc2/reversed",
    "osc2/timeStretchEnable",
    "osc2/timeStretchAmount",
    "osc2/linearInterpolation",
    "osc2/oscillatorSync",
    "lfo1/type",
    "lfo1/syncLevel",
    "lfo1/syncType",
    "lfo2/type",
    "lfo2/syncLevel",
    "lfo2/syncType",
    "lfo3/type",
    "lfo3/syncLevel",
    "lfo3/syncType",
    "lfo4/type",
    "lfo4/syncLevel",
    "lfo4/syncType",
    "unison/num",
    "unison/detune",
    "unison/spread",
    "modulator1/transpose",
    "modulator1/cents",
    "modulator1/retrigPhase",
    "modulator2/transpose",
    "modulator2/cents",
    "modulator2/retrigPhase",
    "modulator2/toModulator1",
    "modFXType",
    "lpfMode",
    "hpfMode",
    "filterRoute",
    "clippingAmount",
    "delay/pingPong",
    "delay/type",
    "delay/syncLevel",
    "delay/syncType",
    "sidechain/attack",
    "sidechain/release",
    "sidechain/syncLevel",
    "sidechain/syncType",
    "audioCompressor/attack",
    "audioCompressor/release",
    "audioCompressor/thresh",
    "audioCompressor/ratio",
    "audioCompressor/compHPF",
    "audioCompressor/compBlend",
    "stutter/quantized",
    "stutter/reverse",
    "stutter/pingPong",
    "stutter/useSongStutter",
};

/// Whether @p path is a sample-playback setting, which only a sample source of a non-FM sound takes.
bool isSamplePlayback(std::string_view path) {
	for (std::string_view name :
	     {"/loopMode", "/reversed", "/timeStretchEnable", "/timeStretchAmount", "/linearInterpolation"}) {
		if (path.ends_with(name)) {
			return true;
		}
	}
	return false;
}

/// Whether @p sound's source that @p path names (`oscN/…`) takes the sample-playback setting: a sample source of a
/// non-FM sound, or for interpolation a live-input one too.
bool playsSamples(Sound& sound, std::string_view path) {
	const OscType type = sound.oscType(path[3] - '1');
	const bool input = type == OscType::InputL || type == OscType::InputR || type == OscType::InputStereo;
	return sound.getSynthMode() != SynthMode::Fm
	       && (type == OscType::Sample || (input && path.ends_with("/linearInterpolation")));
}

/// The node at @p path (slash-separated) in @p tree, or nullptr.
const Value* leafAt(const Value& tree, std::string_view path) {
	const Value* at = &tree;
	while (at != nullptr && !path.empty()) {
		const size_t slash = path.find('/');
		at = at->is_map() ? at->find(path.substr(0, slash)) : nullptr;
		path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
	}
	return at;
}

/// The legal values of @p row worth setting, given the slot's @p current text: an integer row's ends and the value
/// after the current one, a choice row's every name, a bool's both.
std::vector<Value> legalValues(const deluge::plugin::SettingInfo& row, const std::string* current) {
	using Kind = deluge::plugin::SettingKind;
	std::vector<Value> values;
	switch (row.kind) {
	case Kind::Integer: {
		values.push_back(Value::make_integer(row.min));
		values.push_back(Value::make_integer(row.max));
		int64_t now = 0;
		if (current != nullptr
		    && std::from_chars(current->data(), current->data() + current->size(), now).ec == std::errc{}
		    && now + 1 >= row.min && now + 1 <= row.max) {
			values.push_back(Value::make_integer(now + 1));
		}
		break;
	}
	case Kind::Choice:
		for (std::string_view name : row.choices) {
			// The type list keeps DX7's stored index, but no oscillator holds a DX7: it is a sound's engine
			if (std::string_view{row.path}.ends_with("/type") && name == "dx7") {
				continue;
			}
			values.push_back(Value::make_text(std::string(name)));
		}
		break;
	case Kind::Bool:
		values.push_back(Value::make_integer(0));
		values.push_back(Value::make_integer(1));
		break;
	case Kind::Structured:
	case Kind::Text:
		break;
	}
	return values;
}

/// @p value as the slot holds it: an LFO's sync level relative to the song's tick magnitude, as a file writes it;
/// everything else as the Edit takes it.
Value slotForm(std::string_view path, const Value& value, Song& song) {
	if (!path.ends_with("/syncLevel")) {
		return value;
	}
	const int32_t level = deluge::serialization::int_of(&value).value_or(0);
	return Value::make_integer(deluge::plugin::sync_level_to_file(level, song.getInputTickMagnitude()));
}

/// The slot's @p held value as an Edit takes it: the inverse of slotForm.
Value editForm(std::string_view path, const Value& held, Song& song) {
	if (!path.ends_with("/syncLevel")) {
		return held;
	}
	const int32_t file = deluge::serialization::int_of(&held).value_or(0);
	return Value::make_integer(deluge::plugin::sync_level_from_file(file, song.getInputTickMagnitude()));
}

/// Empty when @p sound's slot agrees with its state after setting @p path to @p value, else which check fails.
std::string_view coherence(Sound& sound, Song& song, std::string_view path, const Value& value) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	const deluge::project::InstrumentSlot* slot = address ? song.project.resolveSlot(*address) : nullptr;
	if (slot == nullptr) {
		return "no slot";
	}
	const Value encoded =
	    deluge::instruments::classic::encode(sound.state(), {.input_tick_magnitude = song.getInputTickMagnitude()});
	const Value held_tree = slot->state.encode({.input_tick_magnitude = slot->tick_magnitude});
	const std::string* held = deluge::serialization::text_of(leafAt(held_tree, path));
	if (leafAt(encoded, path) != nullptr && (held == nullptr || *held != slotForm(path, value, song).str())) {
		return "value";
	}
	if (const std::string what = deluge::harness::soundIncoherence(sound, song); !what.empty()) {
		std::fprintf(io.err, "%s\n", what.c_str());
		if (what.starts_with("runtime")) {
			return "equation 0";
		}
		if (what.starts_with("slot")) {
			return "equation 1";
		}
		if (what.starts_with("decode")) {
			return "equation 4";
		}
		return what.starts_with("controls") ? "controls" : "equation 2";
	}
	return {};
}

/// Whether @p sound takes a setting at @p path at all: sample playback only on a source that uses it; an oscillator's
/// own transpose and cents only on a source that plays no samples (a sample source's tuning is its ranges'); an
/// oscillator's type and modulators each only where an FM file holds them; everything else always.
bool takes(Sound& sound, std::string_view path) {
	if (isSamplePlayback(path)) {
		return playsSamples(sound, path);
	}
	if (path.starts_with("osc") && path.ends_with("/type")) {
		return sound.getSynthMode() != SynthMode::Fm;
	}
	if (path.starts_with("osc") && (path.ends_with("/transpose") || path.ends_with("/cents"))) {
		return sound.getSynthMode() == SynthMode::Fm || sound.oscType(path[3] - '1') != OscType::Sample;
	}
	if (path.starts_with("modulator")) {
		return sound.getSynthMode() == SynthMode::Fm;
	}
	return true;
}

/// 0 when every legal value of every edited path, set on @p sound through SetEngineSetting and then undone, leaves its
/// slot coherent; else 3 after printing the first that does not.
int settingLegs(Sound& sound, Song& song, const char* name) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	if (!address) {
		return 0;
	}
	deluge::edits::Context ctx{song, song.project};
	for (std::string_view path : kEditedPaths) {
		const deluge::plugin::SettingInfo* row =
		    deluge::plugin::find_setting(deluge::instruments::classic::kSettings, path);
		if (!takes(sound, path)) {
			deluge::edits::SetEngineSetting refused{*address, std::string(path), Value::make_integer(row->min)};
			if (applyAsJob(ctx, refused) == Error::NONE) {
				std::fprintf(io.err, "%s %.*s: taken by a sound or source that does not use it\n", name,
				             static_cast<int>(path.size()), path.data());
				return 3;
			}
			continue;
		}
		const Value slotNow = *deluge::harness::encodedSlot(song, *address);
		const Value* held = leafAt(slotNow, path);
		const std::optional<Value> old =
		    held != nullptr ? std::optional<Value>{editForm(path, *held, song)} : std::nullopt;
		for (const Value& value : legalValues(*row, old ? &old->str() : nullptr)) {
			const Value slotBefore = (*deluge::harness::encodedSlot(song, *address));
			deluge::edits::SetEngineSetting edit{*address, std::string(path), value};
			if (!deluge::instruments::classic::allows_setting(sound.state(), path, value)) {
				// Ring mod and an oscillator it cannot ring: refused, the slot as it was.
				if (applyAsJob(ctx, edit) == Error::NONE
				    || !deluge::serialization::first_difference((*deluge::harness::encodedSlot(song, *address)),
				                                                slotBefore)
				            .empty()) {
					std::fprintf(io.err, "%s %.*s=%s: taken where ring mod does not allow it\n", name,
					             static_cast<int>(path.size()), path.data(), value.str().c_str());
					return 3;
				}
				continue;
			}
			std::string_view failed =
			    applyAsJob(ctx, edit) != Error::NONE ? "refused" : coherence(sound, song, path, value);
			if (failed.empty() && old && deluge::instruments::classic::check_setting(path, *old)) {
				deluge::edits::SetEngineSetting restore{*address, std::string(path), *old};
				failed =
				    applyAsJob(ctx, restore) != Error::NONE ? "restore refused" : coherence(sound, song, path, *old);
				// A subtractive sound's oscillator set to another type and back is the oscillator it was, ranges
				// included — except between sample and wavetable, whose ranges are of different kinds: the runtime
				// keeps only each range's top note across that change, as the menu always has.
				const bool rangeKindChanges = (old->str() == "sample" && value.str() == "wavetable")
				                              || (old->str() == "wavetable" && value.str() == "sample");
				if (failed.empty() && path.ends_with("/type") && sound.getSynthMode() == SynthMode::Subtractive
				    && !rangeKindChanges) {
					const Value now = *deluge::harness::encodedSlot(song, *address);
					if (std::string d = deluge::serialization::first_difference(now, slotBefore); !d.empty()) {
						std::fprintf(io.err, "type round trip differs at %s\n", d.c_str());
						failed = "type round trip";
					}
				}
			}
			if (!failed.empty()) {
				std::fprintf(io.err, "%s %.*s=%s: %.*s\n", name, static_cast<int>(path.size()), path.data(),
				             value.str().c_str(), static_cast<int>(failed.size()), failed.data());
				return 3;
			}
		}
	}
	return 0;
}

/// Whether @p a and @p b are the same oscillator in what no FM file holds: its type, ranges and playback.
bool sameHiddenSource(const deluge::instruments::classic::SoundState& a,
                      const deluge::instruments::classic::SoundState& b, deluge::instruments::classic::SourceId id) {
	namespace instrument = deluge::instruments::classic;
	return instrument::source_type(a, id) == instrument::source_type(b, id)
	       && instrument::source_ranges(a, id) == instrument::source_ranges(b, id)
	       && instrument::sample_playback(a, id) == instrument::sample_playback(b, id);
}

/// The oscillator slots a sound has, in file order.
constexpr std::array<deluge::instruments::classic::SourceId, 2> kSourceIds{deluge::instruments::classic::SourceId::A,
                                                                           deluge::instruments::classic::SourceId::B};

/// The mode pair: @p sound set to subtractive, FM, then subtractive again, its slot coherent after each, holding the
/// modulators only while FM, and its oscillators afterwards what they were (the types and samples no FM file holds);
/// then its old mode back. While FM, each oscillator's tuning is the one it had: FM's carriers play it. 0 when each
/// holds, else 3 after printing the first that does not.
int modePairLeg(Sound& sound, Song& song, const char* name) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	if (!address) {
		return 0;
	}
	const deluge::instruments::classic::SoundState before = sound.state();
	const auto tuningOf = [](const deluge::instruments::classic::SoundState& state,
	                         deluge::instruments::classic::SourceId id) {
		const deluge::instruments::classic::Tuning tuning = deluge::instruments::classic::source_tuning(state, id);
		return std::pair{tuning.transpose, tuning.cents};
	};
	deluge::edits::Context ctx{song, song.project};
	const Value old = *leafAt((*deluge::harness::encodedSlot(song, *address)), "mode");
	for (std::string_view mode : {"subtractive", "fm", "subtractive"}) {
		const Value value = Value::make_text(std::string(mode));
		deluge::edits::SetEngineSetting edit{*address, "mode", value};
		std::string_view failed =
		    applyAsJob(ctx, edit) != Error::NONE ? "refused" : coherence(sound, song, "mode", value);
		const bool modulators = (*deluge::harness::encodedSlot(song, *address)).find("modulator1") != nullptr;
		if (failed.empty() && modulators != (mode == "fm")) {
			failed = modulators ? "modulators kept" : "no modulators";
		}
		if (!failed.empty()) {
			std::fprintf(io.err, "%s mode pair %.*s: %.*s\n", name, static_cast<int>(mode.size()), mode.data(),
			             static_cast<int>(failed.size()), failed.data());
			return 3;
		}
		if (mode != "fm") {
			continue;
		}
		for (size_t s = 0; s < kSourceIds.size(); s++) {
			const auto now = tuningOf(sound.state(), kSourceIds[s]);
			const auto was = tuningOf(before, kSourceIds[s]);
			if (now != was) {
				std::fprintf(io.err, "%s mode pair: osc%zu's tuning while FM is %d/%d, it was %d/%d\n", name, s + 1,
				             now.first, now.second, was.first, was.second);
				return 3;
			}
		}
		// While FM, each oscillator's own tuning moves and comes back: its entry changes, and what no FM file holds of
		// it must outlast that.
		for (std::string path : {"osc1/transpose", "osc2/transpose"}) {
			const int32_t was = static_cast<int32_t>(
			    deluge::instruments::classic::source_tuning(sound.state(), kSourceIds[path[3] - '1']).transpose);
			for (int32_t to : {was < 96 ? was + 1 : was - 1, was}) {
				deluge::edits::SetEngineSetting tune{*address, path, Value::make_integer(to)};
				if (applyAsJob(ctx, tune) != Error::NONE) {
					std::fprintf(io.err, "%s mode pair: %s=%d refused while FM\n", name, path.c_str(), to);
					return 3;
				}
			}
		}
	}
	for (size_t s = 0; s < kSourceIds.size(); s++) {
		if (!sameHiddenSource(sound.state(), before, kSourceIds[s])) {
			std::fprintf(io.err, "%s mode pair: osc%zu is not the oscillator it was\n", name, s + 1);
			return 3;
		}
	}
	deluge::edits::SetEngineSetting restore{*address, "mode", old};
	return applyAsJob(ctx, restore) == Error::NONE ? 0 : 3;
}

/// The ring-mod leg: a sound outside FM whose first oscillator plays samples is refused ring mod, which rings only
/// oscillators up to a wavetable, and keeps its samples and its slot. 0 when each holds (or the sound has no such
/// oscillator), else 3 after printing the first that does not.
int ringModLeg(Sound& sound, Song& song, const char* name) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	if (!address || sound.getSynthMode() == SynthMode::Fm || sound.oscType(0) != OscType::Sample) {
		return 0;
	}
	const std::vector<deluge::instruments::classic::state::SourceRange> ranges =
	    deluge::instruments::classic::source_ranges(sound.state(), deluge::instruments::classic::SourceId::A);
	const Value slotBefore = (*deluge::harness::encodedSlot(song, *address));
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetEngineSetting ringMod{*address, "mode", Value::make_text("ringmod")};
	std::string_view failed;
	if (applyAsJob(ctx, ringMod) == Error::NONE) {
		failed = "taken";
	}
	else if (sound.getSynthMode() == SynthMode::Ringmod || sound.oscType(0) != OscType::Sample
	         || deluge::instruments::classic::source_ranges(sound.state(), deluge::instruments::classic::SourceId::A)
	                != ranges
	         || !deluge::serialization::first_difference((*deluge::harness::encodedSlot(song, *address)), slotBefore)
	                 .empty()) {
		failed = "the refusal changed the sound";
	}
	if (!failed.empty()) {
		std::fprintf(io.err, "%s ring mod: %.*s\n", name, static_cast<int>(failed.size()), failed.data());
		return 3;
	}
	return 0;
}

/// @p ranges with each range's tuning nudged and its zone's start moved on by one sample where the zone has room: an
/// in-place change of every range.
std::vector<deluge::instruments::classic::state::SourceRange>
nudged(std::vector<deluge::instruments::classic::state::SourceRange> ranges) {
	for (deluge::instruments::classic::state::SourceRange& range : ranges) {
		range.tuning.transpose = static_cast<int16_t>(range.tuning.transpose == 0 ? 1 : 0);
		if (range.zone.start + 1 < range.zone.end) {
			range.zone.start++;
		}
	}
	return ranges;
}

/// The range leg: every sample source of @p sound has its ranges nudged in place through SetSourceRanges, the sound
/// checked, then the old ranges set back. 0 when each holds, else 3 after printing the first that does not.
int rangeLeg(Sound& sound, Song& song, const char* name) {
	const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(sound);
	if (!address) {
		return 0;
	}
	deluge::edits::Context ctx{song, song.project};
	for (int32_t s = 0; s < kNumSources; s++) {
		if (!playsSamples(sound, s == 0 ? "osc1/loopMode" : "osc2/loopMode")
		    || sound.sourceResources[s].ranges.empty()) {
			continue;
		}
		const std::vector<deluge::instruments::classic::state::SourceRange> old =
		    deluge::bridge::rangesOf(sound.sourceResources[s]);
		for (const auto& ranges : {nudged(old), old}) {
			deluge::edits::SetSourceRanges edit{*address, static_cast<uint8_t>(s), ranges};
			const std::string failed =
			    applyAsJob(ctx, edit) != Error::NONE ? "refused" : deluge::harness::soundIncoherence(sound, song);
			if (!failed.empty()) {
				std::fprintf(io.err, "%s osc%d ranges: %s\n", name, static_cast<int>(s + 1), failed.c_str());
				return 3;
			}
		}
	}
	return 0;
}

/// The kit-wide range leg: range 0 of every sample drum's first source nudged, one Edit each, as the sample transpose
/// menu does with affect-entire held, then every drum checked. 0 when each holds, else 3 after printing the first that
/// does not.
int affectEntireRangeLeg(Kit& kit, Song& song) {
	deluge::edits::Context ctx{song, song.project};
	std::vector<SoundDrum*> nudgedDrums;
	std::vector<std::vector<deluge::instruments::classic::state::SourceRange>> before;
	for (Drum* drum : kit.drums()) {
		auto* soundDrum = drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum) : nullptr;
		const auto address = soundDrum != nullptr ? deluge::bridge::slotAddressOf(*soundDrum) : std::nullopt;
		if (!address || !playsSamples(*soundDrum, "osc1/loopMode") || soundDrum->sourceResources[0].ranges.empty()) {
			continue;
		}
		before.push_back(deluge::bridge::rangesOf(soundDrum->sourceResources[0]));
		deluge::edits::SetSourceRanges edit{*address, 0, nudged(before.back())};
		if (applyAsJob(ctx, edit) != Error::NONE) {
			std::fprintf(io.err, "kit %s affect-entire ranges on %s: refused\n", kit.name.c_str(),
			             soundDrum->name().c_str());
			return 3;
		}
		nudgedDrums.push_back(soundDrum);
	}
	for (SoundDrum* drum : nudgedDrums) {
		if (const std::string failed = deluge::harness::soundIncoherence(*drum, song); !failed.empty()) {
			std::fprintf(io.err, "kit %s affect-entire ranges on %s: %s\n", kit.name.c_str(), drum->name().c_str(),
			             failed.c_str());
			return 3;
		}
	}
	for (size_t i = 0; i < nudgedDrums.size(); i++) {
		deluge::edits::SetSourceRanges back{*deluge::bridge::slotAddressOf(*nudgedDrums[i]), 0, before[i]};
		(void)applyAsJob(ctx, back);
	}
	return 0;
}

/// The affect-entire leg: @p path set to @p value on every sound drum of @p kit, one Edit each, as the menus do with
/// affect-entire held. A drum that takes the setting holds it coherently afterwards; one that does not refuses it and
/// keeps its slot. 0 when each holds, else 3 after printing the first that does not.
int affectEntireLeg(Kit& kit, Song& song, std::string_view path, const Value& value) {
	deluge::edits::Context ctx{song, song.project};
	std::vector<SoundDrum*> taking;
	for (Drum* drum : kit.drums()) {
		auto* soundDrum = drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum) : nullptr;
		const auto address = soundDrum != nullptr ? deluge::bridge::slotAddressOf(*soundDrum) : std::nullopt;
		if (!address) {
			continue;
		}
		const bool shouldTake = takes(*soundDrum, path);
		const Value before = (*deluge::harness::encodedSlot(song, *address));
		deluge::edits::SetEngineSetting edit{*address, std::string(path), value};
		const bool took = applyAsJob(ctx, edit) == Error::NONE;
		std::string_view failed;
		if (took != shouldTake) {
			failed = took ? "taken by a drum that does not use it" : "refused";
		}
		else if (!took
		         && !deluge::serialization::first_difference((*deluge::harness::encodedSlot(song, *address)), before)
		                 .empty()) {
			failed = "a refusal changed the slot";
		}
		if (!failed.empty()) {
			std::fprintf(io.err, "kit %s affect-entire %.*s=%s on %s: %.*s\n", kit.name.c_str(),
			             static_cast<int>(path.size()), path.data(), value.str().c_str(), soundDrum->name().c_str(),
			             static_cast<int>(failed.size()), failed.data());
			return 3;
		}
		if (took) {
			taking.push_back(soundDrum);
		}
	}
	for (SoundDrum* drum : taking) {
		const std::string_view failed = coherence(*drum, song, path, value);
		if (!failed.empty()) {
			std::fprintf(io.err, "kit %s affect-entire %.*s=%s on %s: %.*s\n", kit.name.c_str(),
			             static_cast<int>(path.size()), path.data(), value.str().c_str(), drum->name().c_str(),
			             static_cast<int>(failed.size()), failed.data());
			return 3;
		}
	}
	return 0;
}

/// Every setting leg on every sound of @p output, and the affect-entire leg on a kit.
int settingsOf(Output& output, Song& song) {
	int code = 0;
	forEachSound(output, [&](Sound& sound, const char* kind) {
		if (code == 0) {
			std::string name = std::string(kind) + " of " + output.name.c_str();
			code = settingLegs(sound, song, name.c_str());
			if (code == 0) {
				code = rangeLeg(sound, song, name.c_str());
			}
			if (code == 0) {
				code = modePairLeg(sound, song, name.c_str());
			}
			if (code == 0) {
				code = ringModLeg(sound, song, name.c_str());
			}
		}
	});
	if (code == 0 && output.type == OutputType::KIT) {
		if (code == 0) {
			code = affectEntireRangeLeg(static_cast<Kit&>(output), song);
		}
		// A kit of sample drums is made mixed: its first sound drum's oscillator becomes a saw, which plays no samples.
		for (Drum* drum : static_cast<Kit&>(output).drums()) {
			if (drum->type != DrumType::SOUND) {
				continue;
			}
			if (const auto address = deluge::bridge::slotAddressOf(*static_cast<SoundDrum*>(drum))) {
				deluge::edits::Context ctx{song, song.project};
				deluge::edits::SetEngineSetting saw{*address, "osc1/type", Value::make_text("saw")};
				(void)applyAsJob(ctx, saw);
			}
			break;
		}
		// Plain, with side effects (voices re-tuned, the FM switch), and refused by the drums that do not use it.
		const std::array<std::pair<std::string_view, Value>, 6> legs{{
		    {"polyphonic", Value::make_text("mono")},
		    {"osc1/reversed", Value::make_integer(1)},
		    {"unison/num", Value::make_integer(4)},
		    {"osc1/transpose", Value::make_integer(7)},
		    {"mode", Value::make_text("fm")},
		    {"modulator1/transpose", Value::make_integer(5)},
		}};
		for (const auto& [path, value] : legs) {
			if (code == 0) {
				code = affectEntireLeg(static_cast<Kit&>(output), song, path, value);
			}
		}
	}
	return code;
}

/// The live-unison leg: a note sounds on the first synth of @p song with a clip, and its unison count changes under it
/// through an Edit; the voice keeps sounding and the slot stays coherent. 0 when each holds (or no synth sounds), else
/// 3 after printing the first that does not.
int liveUnisonLeg(Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (output->type != OutputType::SYNTH || clip == nullptr) {
			continue;
		}
		auto* synth = static_cast<SoundInstrument*>(output);
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(*synth);
		if (!address) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* ms =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, &song, synth, clip, &clip->paramManager);
		synth->Sound::noteOn(ms, &synth->arpeggiator, 60, zeroMPEValues);
		const size_t sounding = synth->numActiveVoices();
		if (sounding == 0) {
			continue; // a source with nothing to play: try the next synth
		}
		deluge::edits::Context ctx{song, song.project};
		for (int32_t num : {4, 1, 8}) {
			const Value value = Value::make_integer(num);
			deluge::edits::SetEngineSetting edit{*address, "unison/num", value};
			std::string_view failed =
			    applyAsJob(ctx, edit) != Error::NONE ? "refused" : coherence(*synth, song, "unison/num", value);
			if (failed.empty() && synth->numActiveVoices() != sounding) {
				failed = "the sounding note stopped";
			}
			if (!failed.empty()) {
				std::fprintf(io.err, "synth %s live unison/num=%d: %.*s\n", synth->name.c_str(), num,
				             static_cast<int>(failed.size()), failed.data());
				return 3;
			}
		}
		synth->killAllVoices();
		std::fprintf(io.err, "live unison: %zu voices of %s re-tuned\n", sounding, synth->name.c_str());
		return 0;
	}
	return 0;
}

/// The live-mode leg: a note sounds on the first synth of @p song with a clip, and its engine changes under it
/// through an Edit; the voice stops, as the mode menu stops every voice before it changes the engine, and the slot
/// stays coherent. 0 when each holds (or no synth sounds), else 3 after printing the first that does not.
int liveModeLeg(Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (output->type != OutputType::SYNTH || clip == nullptr) {
			continue;
		}
		auto* synth = static_cast<SoundInstrument*>(output);
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(*synth);
		if (!address) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* ms =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, &song, synth, clip, &clip->paramManager);
		synth->Sound::noteOn(ms, &synth->arpeggiator, 60, zeroMPEValues);
		if (synth->numActiveVoices() == 0) {
			continue; // a source with nothing to play: try the next synth
		}
		deluge::edits::Context ctx{song, song.project};
		const std::string_view to = synth->getSynthMode() == SynthMode::Fm ? "subtractive" : "fm";
		const Value value = Value::make_text(std::string(to));
		deluge::edits::SetEngineSetting edit{*address, "mode", value};
		std::string_view failed =
		    applyAsJob(ctx, edit) != Error::NONE ? "refused" : coherence(*synth, song, "mode", value);
		if (failed.empty() && synth->numActiveVoices() != 0) {
			failed = "a voice kept sounding";
		}
		synth->killAllVoices();
		if (!failed.empty()) {
			std::fprintf(io.err, "synth %s live mode=%.*s: %.*s\n", synth->name.c_str(), static_cast<int>(to.size()),
			             to.data(), static_cast<int>(failed.size()), failed.data());
			return 3;
		}
		std::fprintf(io.err, "live mode: the voices of %s stopped\n", synth->name.c_str());
		return 0;
	}
	return 0;
}

/// The live-range leg: a note sounds on the first synth of @p song with a clip and a source with ranges, and a range
/// of that source changes in place through an Edit; the voice keeps sounding and the sound stays coherent. 0 when each
/// holds (or no such synth sounds), else 3 after printing the first that does not.
int liveRangeLeg(Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		auto* clip = static_cast<InstrumentClip*>(output->getActiveClip());
		if (output->type != OutputType::SYNTH || clip == nullptr) {
			continue;
		}
		auto* synth = static_cast<SoundInstrument*>(output);
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(*synth);
		int32_t s = 0;
		while (s < kNumSources && synth->sourceResources[s].ranges.empty()) {
			s++;
		}
		if (!address || s == kNumSources) {
			continue;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* ms =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, &song, synth, clip, &clip->paramManager);
		synth->Sound::noteOn(ms, &synth->arpeggiator, 60, zeroMPEValues);
		const size_t sounding = synth->numActiveVoices();
		if (sounding == 0) {
			continue;
		}
		std::vector<deluge::instruments::classic::state::SourceRange> ranges =
		    deluge::bridge::rangesOf(synth->sourceResources[s]);
		if (synth->oscType(s) == OscType::Sample) {
			ranges.back().tuning.transpose = static_cast<int16_t>(ranges.back().tuning.transpose == 0 ? 1 : 0);
		}
		else {
			ranges.back().top_note = static_cast<int16_t>(ranges.back().top_note - 1);
		}
		deluge::edits::Context ctx{song, song.project};
		deluge::edits::SetSourceRanges edit{*address, static_cast<uint8_t>(s), ranges};
		std::string failed =
		    applyAsJob(ctx, edit) != Error::NONE ? "refused" : deluge::harness::soundIncoherence(*synth, song);
		if (failed.empty() && synth->numActiveVoices() != sounding) {
			failed = "the sounding note stopped";
		}
		synth->killAllVoices();
		if (!failed.empty()) {
			std::fprintf(io.err, "synth %s live osc%d ranges: %s\n", synth->name.c_str(), static_cast<int>(s + 1),
			             failed.c_str());
			return 3;
		}
		std::fprintf(io.err, "live ranges: %zu voices of %s kept\n", sounding, synth->name.c_str());
		return 0;
	}
	return 0;
}

/// Every bound sound of @p output: a synth's own, or each sound drum of a kit.
void collectBoundSounds(Output& output, std::vector<Sound*>& sounds) {
	if (output.type == OutputType::SYNTH) {
		sounds.push_back(static_cast<SoundInstrument*>(&output));
	}
	else if (output.type == OutputType::KIT) {
		for (Drum* drum : static_cast<Kit&>(output).drums()) {
			if (drum->type == DrumType::SOUND) {
				sounds.push_back(static_cast<SoundDrum*>(drum));
			}
		}
	}
}

/// The magnitude leg: the song's tick magnitude moves on by one, as a tempo-scale change moves it, and every bound
/// sound takes an Edit that changes nothing; its LFO sync levels are unchanged and it stays coherent, since its slot's
/// sync levels are relative to the magnitude the slot was written at. Then the magnitude goes back. 0 when each holds,
/// else 3 after printing the first that does not.
int magnitudeLeg(Song& song) {
	std::vector<Sound*> sounds;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		collectBoundSounds(*output, sounds);
	}
	for (Instrument* sleeping = static_cast<Instrument*>(song.live.parked.parked().head()); sleeping != nullptr;
	     sleeping = static_cast<Instrument*>(sleeping->next)) {
		collectBoundSounds(*sleeping, sounds);
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song.settings();
		written.clock_scale++;
		song.writeSettings(written);
	}
	int result = 0;
	deluge::edits::Context ctx{song, song.project};
	for (Sound* sound : sounds) {
		const std::optional<deluge::project::SlotAddress> address = deluge::bridge::slotAddressOf(*sound);
		if (!address) {
			continue;
		}
		const auto lfoLevels = [sound] {
			std::array<deluge::plugin::SyncLevel, 4> levels{};
			for (size_t l = 0; l < levels.size(); l++) {
				levels[l] = deluge::instruments::classic::lfo(sound->state(), l).sync_level;
			}
			return levels;
		};
		const auto levels = lfoLevels();
		const deluge::effects::EffectStates effects = deluge::instruments::classic::sound_effects(sound->state());
		const Value priority = *leafAt((*deluge::harness::encodedSlot(song, *address)), "voicePriority");
		deluge::edits::SetEngineSetting edit{*address, "voicePriority", priority};
		std::string failed = applyAsJob(ctx, edit) != Error::NONE ? "refused" : "";
		// The delay's own sync level, set to what it is: an Edit that changes nothing.
		deluge::edits::SetEngineSetting delay{*address, "delay/syncLevel",
		                                      Value::make_integer(deluge::plugin::index_of(effects.delay.sync_level))};
		if (failed.empty() && applyAsJob(ctx, delay) != Error::NONE) {
			failed = "delay/syncLevel refused";
		}
		if (failed.empty() && lfoLevels() != levels) {
			failed = "the LFO sync levels moved";
		}
		if (failed.empty()
		    && (deluge::instruments::classic::sound_effects(sound->state()).delay.sync_level != effects.delay.sync_level
		        || deluge::instruments::classic::sound_effects(sound->state()).sidechain.sync_level
		               != effects.sidechain.sync_level)) {
			failed = "the delay's or sidechain's sync level moved";
		}
		if (failed.empty()) {
			failed = deluge::harness::soundIncoherence(*sound, song);
		}
		if (!failed.empty()) {
			std::fprintf(io.err, "magnitude +1: %s\n", failed.c_str());
			result = 3;
			break;
		}
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song.settings();
		written.clock_scale--;
		song.writeSettings(written);
	}
	return result;
}

/// The hibernation leg, for a song with no hibernating sound: a synth added to it and hibernated (as replacing an
/// edited instrument hibernates it) keeps its slot, and its settings' Edits reach it there. 0 when each holds, else 3
/// after printing the first that does not.
int hibernationLeg(Song& song) {
	for (Instrument* sleeping = static_cast<Instrument*>(song.live.parked.parked().head()); sleeping != nullptr;
	     sleeping = static_cast<Instrument*>(sleeping->next)) {
		if (sleeping->type == OutputType::SYNTH || sleeping->type == OutputType::KIT) {
			return 0; // the song's own hibernating sound had every leg
		}
	}
	ParamManagerForTimeline paramManager;
	Instrument* synth = StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager);
	if (synth == nullptr) {
		std::fprintf(io.err, "hibernation: no new synth\n");
		return 3;
	}
	// Its params go to the song's backups, as an instrument with no clip keeps them; a setting's side effects reach
	// them.
	deluge::bridge::hold_params(*synth, nullptr, &paramManager, true);
	song.addOutput(synth);
	synth->editedByUser = true;
	song.deleteOrHibernateOutput(synth);
	if (song.live.parked.parked().head() != synth) {
		std::fprintf(io.err, "hibernation: the synth did not hibernate\n");
		return 3;
	}
	if (int r = expectBound(*synth, "hibernated")) {
		return r;
	}
	return settingsOf(*synth, song);
}

/// @p bytes (a song's XML) with the first kit's first sound drums given @p ids, in order; empty when the song has no
/// kit with that many sound drums.
std::string withDrumIds(std::string_view bytes, std::span<const std::string_view> ids) {
	const size_t kit = bytes.find("<kit");
	const size_t sources = kit == std::string_view::npos ? kit : bytes.find("<soundSources", kit);
	if (sources == std::string_view::npos) {
		return {};
	}
	std::string out(bytes);
	size_t at = sources + 1;
	for (std::string_view given : ids) {
		size_t tag = out.find("<sound", at);
		while (tag != std::string::npos && out.compare(tag, 13, "<soundSources") == 0) {
			tag = out.find("<sound", tag + 1);
		}
		if (tag == std::string::npos) {
			return {};
		}
		const size_t end = out.find('>', tag);
		const size_t id = out.find(" id=\"", tag);
		if (id != std::string::npos && id < end) {
			const size_t value = id + 5;
			out.replace(value, out.find('"', value) - value, given);
		}
		else {
			out.insert(tag + 6, " id=\"" + std::string(given) + "\"");
		}
		at = out.find('>', tag) + 1;
	}
	return out;
}

/// The duplicate-id leg: the song read again with two of a kit's drums sharing an id; every sound drum must have a
/// record of its own. 0 when they do (or the song has no kit of two sound drums), else 3 after printing.
int sharedDrumIdLeg(std::string_view bytes, deluge::storage::DocumentFormat format) {
	if (format != deluge::storage::DocumentFormat::XML) {
		return 0;
	}
	constexpr std::array<std::string_view, 2> kShared{"424242", "424242"};
	const std::string shared = withDrumIds(bytes, kShared);
	if (shared.empty()) {
		return 0;
	}
	// A second drum on one id gets a fresh one, which must not be an id a later drum of the file holds.
	constexpr std::array<std::string_view, 3> kLaterId{"0", "0", "1"};
	if (const std::string later = withDrumIds(bytes, kLaterId); !later.empty()) {
		Song* song = loadSong(later, format);
		if (song == nullptr) {
			std::fprintf(io.err, "LOADFAIL later-id song\n");
			return 1;
		}
		for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			if (output->type != OutputType::KIT) {
				continue;
			}
			int32_t sounds = 0;
			for (Drum* drum : static_cast<Kit*>(output)->drums()) {
				if (drum->type == DrumType::SOUND && ++sounds == 3 && drum->id() != std::optional<uint32_t>{1}) {
					std::fprintf(io.err, "drum lost its file id in kit %s\n", output->name.c_str());
					return 3;
				}
			}
			break;
		}
	}
	Song* song = loadSong(shared, format);
	if (song == nullptr) {
		std::fprintf(io.err, "LOADFAIL shared-id song\n");
		return 1;
	}
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		std::vector<const void*> records;
		for (Drum* drum : static_cast<Kit*>(output)->drums()) {
			if (drum->type != DrumType::SOUND || drum->doc() == nullptr) {
				continue;
			}
			if (std::ranges::find(records, static_cast<const void*>(drum->doc())) != records.end()) {
				std::fprintf(io.err, "SHARED drum record in kit %s\n", output->name.c_str());
				return 3;
			}
			records.push_back(drum->doc());
		}
	}
	return 0;
}

/// A synth preset loaded into a song keeps the arp its file holds as the track's own, which a new clip on it starts
/// from, and the song saves it; a preset with none saves none.
int presetArpLeg(std::string_view bytes, deluge::storage::DocumentFormat format, Instrument& synth, Song& song) {
	std::optional<deluge::serialization::Value> tree = parseDocument(bytes, format);
	const deluge::serialization::Value* element = tree ? tree->find("sound") : nullptr;
	const bool held = element != nullptr && element->find("arpeggiator") != nullptr;
	const bool recorded = synth.doc() != nullptr && synth.doc()->arp.has_value();
	ValueSerializer writer(ValueSerializer::Writes::ITEMS);
	{
		ActiveWriterScope scope(writer);
		synth.writeToFile(nullptr, &song); // a song's save of the track
	}
	std::optional<deluge::serialization::Value> items = writer.finish();
	const bool saved = items && items->is_array() && items->items().size() == 1
	                   && items->items().front().entries().size() == 1
	                   && items->items().front().entries().front().second.find("arpeggiator") != nullptr;
	if (recorded != held || saved != held) {
		std::fprintf(io.err, "FAIL preset arp: file=%d record=%d saved=%d\n", held ? 1 : 0, recorded ? 1 : 0,
		             saved ? 1 : 0);
		return 3;
	}
	return 0;
}

/// A sound as a preset holds it, its first oscillator a sample one (the sample/mono render golden's): @p mode its
/// engine, @p tuning its own transpose and cents attributes.
std::string samplePreset(std::string_view mode, std::string_view tuning) {
	std::string text = R"PRESET(<?xml version="1.0" encoding="UTF-8"?>
<sound firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" polyphonic="poly" voicePriority="1" mode="@MODE@" lpfMode="24dB" modFXType="none">
	<osc1 type="sample" loopMode="2" reversed="0" timeStretchEnable="0" timeStretchAmount="0" @TUNING@ fileName="SAMPLES/WT.WAV">
		<zone startSamplePos="0" endSamplePos="4096" />
	</osc1>
	<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
	<lfo1 type="triangle" syncLevel="0" />
	<lfo2 type="triangle" />
	<unison num="1" detune="8" />
	<delay pingPong="1" analog="0" syncLevel="7" />
	<defaultParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
		<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
		<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
		<patchCables>
			<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
		</patchCables>
		<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
	</defaultParams>
</sound>
)PRESET";
	text.replace(text.find("@MODE@"), 6, mode);
	text.replace(text.find("@TUNING@"), 8, tuning);
	return text;
}

/// The load-rules leg: a loaded sample oscillator's own tuning is in its range, not on it; a ring-mod sound's sample
/// oscillator loads as a wavetable one. Each is the record the sound plays. 0 when each holds, else 3 after printing.
int loadRulesLeg(Song& song) {
	Instrument* tuned = loadPreset(samplePreset("subtractive", R"(transpose="3" cents="5")"),
	                               deluge::storage::DocumentFormat::XML, OutputType::SYNTH, song);
	Instrument* ringmod = loadPreset(samplePreset("ringmod", R"(transpose="0" cents="0")"),
	                                 deluge::storage::DocumentFormat::XML, OutputType::SYNTH, song);
	if (tuned == nullptr || ringmod == nullptr) {
		std::fprintf(io.err, "LOADFAIL load-rules presets\n");
		return 1;
	}
	const deluge::instruments::classic::SoundState* a = &static_cast<SoundInstrument*>(tuned)->state();
	const deluge::instruments::classic::SoundState* b = &static_cast<SoundInstrument*>(ringmod)->state();
	constexpr deluge::instruments::classic::SourceId kFirst = deluge::instruments::classic::SourceId::A;
	std::string_view failed;
	if (a == nullptr || b == nullptr) {
		failed = "a loaded sound plays no state";
	}
	else if (deluge::instruments::classic::source_tuning(*a, kFirst).transpose != 0
	         || deluge::instruments::classic::source_tuning(*a, kFirst).cents != 0
	         || deluge::instruments::classic::source_ranges(*a, kFirst).size() != 1
	         || deluge::instruments::classic::source_ranges(*a, kFirst)[0].tuning.transpose != 3
	         || deluge::instruments::classic::source_ranges(*a, kFirst)[0].tuning.cents != 5) {
		failed = "a sample oscillator's own tuning is not in its range";
	}
	else if (deluge::instruments::classic::source_type(*b, kFirst) != OscType::Wavetable) {
		failed = "a ring-mod sound's sample oscillator is not a wavetable one";
	}
	if (!failed.empty()) {
		std::fprintf(io.err, "load rules: %.*s\n", static_cast<int>(failed.size()), failed.data());
		return 3;
	}
	return 0;
}

int engine_settings_run(int argc, char** argv, Io driverIo) {
	io = driverIo;
	if (argc < 3) {
		std::fprintf(io.err, "usage: %s <file> <SONG|SYNTH|KIT>\n", argv[0]);
		return 2;
	}
	FILE* f = std::fopen(argv[1], "rb");
	if (f == nullptr) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return 2;
	}
	std::string bytes;
	char chunk[4096];
	for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) {
		bytes.append(chunk, n);
	}
	std::fclose(f);
	const std::string_view kind = argv[2];

	if (kind == "SONG") {
		Song* song = loadSong(bytes, deluge::storage::formatOfPath(argv[1]));
		if (song == nullptr) {
			std::fprintf(io.err, "LOADFAIL\n");
			return 1;
		}
		// Straight from the load, before any Edit: what settling the load did (a delay type its file left unsaid) left
		// each sound's runtime, record, knobs and chains agreeing. The song settings are not held here: a loaded song's
		// reverb room size and its engine copy differ by a rounding step, a separate finding.
		if (deluge::harness::expectSongCoherent(*song, "loaded", {.song_settings = false, .parked = true}) != 0) {
			std::fprintf(io.err, "FAIL loaded song incoherent\n");
			return 3;
		}
		for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			if (int r = expectBound(*output, "loaded song")) {
				return r;
			}
			if (int r = settingsOf(*output, *song)) {
				return r;
			}
		}
		for (Instrument* sleeping = static_cast<Instrument*>(song->live.parked.parked().head()); sleeping != nullptr;
		     sleeping = static_cast<Instrument*>(sleeping->next)) {
			if (int r = expectBound(*sleeping, "hibernating")) {
				return r;
			}
			if (int r = settingsOf(*sleeping, *song)) {
				return r;
			}
		}
		if (int r = liveUnisonLeg(*song)) {
			return r;
		}
		if (int r = liveModeLeg(*song)) {
			return r;
		}
		if (int r = liveRangeLeg(*song)) {
			return r;
		}
		if (int r = hibernationLeg(*song)) {
			return r;
		}
		if (int r = magnitudeLeg(*song)) {
			return r;
		}
		// Last: it reads the song again, and the copy becomes the current song.
		if (int r = sharedDrumIdLeg(bytes, deluge::storage::formatOfPath(argv[1]))) {
			return r;
		}
		std::fprintf(io.err, "every sound of the song is bound and its settings are coherent\n");
		return 0;
	}

	const OutputType type = kind == "KIT" ? OutputType::KIT : OutputType::SYNTH;
	deluge::test::make_current(freshSong());
	Instrument* first = loadPreset(bytes, deluge::storage::formatOfPath(argv[1]), type, *currentSong);
	if (first == nullptr) {
		std::fprintf(io.err, "LOADFAIL\n");
		return 1;
	}
	currentSong->addOutput(first);
	if (int r = expectBound(*first, "added to a running song")) {
		return r;
	}
	if (type == OutputType::SYNTH) {
		if (int r = presetArpLeg(bytes, deluge::storage::formatOfPath(argv[1]), *first, *currentSong)) {
			return r;
		}
		if (int r = loadRulesLeg(*currentSong)) {
			return r;
		}
	}
	Instrument* second = loadPreset(bytes, deluge::storage::formatOfPath(argv[1]), type, *currentSong);
	if (second == nullptr) {
		std::fprintf(io.err, "LOADFAIL second copy\n");
		return 1;
	}
	currentSong->replaceInstrument(first, second);
	if (int r = expectBound(*second, "replacing another")) {
		return r;
	}
	if (int r = settingsOf(*second, *currentSong)) {
		return r;
	}
	std::fprintf(io.err, "added and replacing sounds are bound and their settings are coherent\n");
	return 0;
}

/// The run, with each typed write checked against the decode of its slot with the change written into it.
int engine_settings_main(int argc, char** argv, Io driverIo) {
	deluge::bridge::TypedWriteAudit& audit = deluge::bridge::typedWriteAudit();
	audit = {.enabled = true};
	const int r = engine_settings_run(argc, argv, driverIo);
	std::fprintf(io.err, "SLOT-WRITE-AUDIT writes=%u mismatches=%u %s\n", static_cast<unsigned>(audit.writes),
	             static_cast<unsigned>(audit.mismatches), audit.first.c_str());
	const bool mismatched = audit.mismatches != 0;
	audit = {}; // off for whatever the process runs next
	return r != 0 ? r : (mismatched ? 1 : 0);
}

} // namespace

DELUGE_DRIVER_SCENARIO(engine_settings, engine_settings_main)
