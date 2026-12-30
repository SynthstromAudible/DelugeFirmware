#pragma once

/// @file
/// @brief Songs with a track's values layered over several clips, read as song files are: a synth of several clips
/// and #5425's kit fixture split in two, for the specs that edit a track's baselines (a preset save, Track Link).

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "plugin/types/param.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/while_recording.h"
#include "storage/save/document_jobs.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "support/test_paths.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

import deluge.instruments.classic.patch;

namespace deluge::ui::scenes::spec::layered {

/// @brief A song of one synth "LYR" (its own filter frequency 0x20000000) with a session clip per entry of
/// @p clips (each its `soundParams` attributes), and a synth "OTHER" with a clip of its own.
inline std::string song_xml(const std::vector<std::string>& clips) {
	std::string xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound presetName="LYR" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<defaultParams lpfFrequency="0x20000000" />
		</sound>
		<sound presetName="OTHER" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
		</sound>
	</instruments>
	<sessionClips>
)";
	for (const std::string& params : clips) {
		const bool children = params.find('>') != std::string::npos;
		xml +=
		    R"(		<instrumentClip instrumentPresetName="LYR" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams )"
		    + params + (children ? "</soundParams>" : " />") + R"(
		</instrumentClip>
)";
	}
	xml +=
	    R"(		<instrumentClip instrumentPresetName="OTHER" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams lpfFrequency="0x08000000" />
		</instrumentClip>
	</sessionClips>
</song>
)";
	return xml;
}

inline std::string lpf(int32_t value) {
	std::ostringstream text;
	text << R"(lpfFrequency="0x)" << std::hex << std::uppercase << value << '"';
	return text.str();
}

/// A #5425 fixture's text.
inline std::string fixture(std::string_view name) {
	const std::filesystem::path path = deluge::test::repo_root() / "tests/fixtures/upstream_5425" / name;
	std::ifstream file{path};
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

/// The first element @p tag at or after @p from.
inline std::size_t find_element(std::string_view xml, std::string_view tag, std::size_t from = 0) {
	const std::string open = "<" + std::string{tag};
	for (std::size_t at = xml.find(open, from); at != std::string_view::npos; at = xml.find(open, at + 1)) {
		const std::size_t next = at + open.size();
		if (next < xml.size()
		    && (xml[next] == ' ' || xml[next] == '\t' || xml[next] == '\n' || xml[next] == '>' || xml[next] == '/'
		        || xml[next] == '\r')) {
			return at;
		}
	}
	return std::string_view::npos;
}

/// @p xml's kit drums given ids, and its rows naming them by id (#5425's fixtures name them by index).
inline std::string with_drum_ids(std::string xml) {
	const std::size_t sources = xml.find("<soundSources>");
	const std::size_t sources_end = xml.find("</soundSources>", sources);
	int id = 1;
	for (std::size_t at = find_element(xml, "sound", sources); at != std::string::npos && at < sources_end;
	     at = find_element(xml, "sound", at + 1)) {
		xml.insert(at + 6, " id=\"" + std::to_string(id++) + "\"");
	}
	for (std::size_t at = xml.find("drumIndex=\""); at != std::string::npos; at = xml.find("drumIndex=\"", at)) {
		const std::size_t value = at + 11;
		const std::size_t value_end = xml.find('"', value);
		const int index = std::stoi(xml.substr(value, value_end - value));
		xml.replace(at, value_end + 1 - at, "drumId=\"" + std::to_string(index + 1) + "\"");
	}
	return xml;
}

/// #5425's kit fixture with its kit clip split in two: the first plays the first drum's row, the second (after it)
/// the second drum's.
inline std::string split_kit_song() {
	std::string xml = fixture("KIT_LAYERED.XML");
	const std::size_t named = xml.find(R"(instrumentPresetName="RSK")");
	const std::size_t start = xml.rfind("<instrumentClip", named);
	const std::size_t end = xml.find("</instrumentClip>", named) + std::string_view{"</instrumentClip>"}.size();
	const std::string block = xml.substr(start, end - start);
	const auto without_row = [&](int row) {
		std::string copy = block;
		std::size_t at = find_element(copy, "noteRow");
		for (int r = 0; r < row; r++) {
			at = find_element(copy, "noteRow", at + 1);
		}
		const std::size_t row_end = copy.find("</noteRow>", at) + std::string_view{"</noteRow>"}.size();
		copy.erase(at, row_end - at);
		return copy;
	};
	std::string second = without_row(0);
	// One clip plays: the first
	if (const std::size_t playing = second.find(R"(isPlaying="1")"); playing != std::string::npos) {
		second.replace(playing, 13, R"(isPlaying="0")");
	}
	if (const std::size_t selected = second.find(R"(selected="1")"); selected != std::string::npos) {
		second.replace(selected, 12, R"(selected="0")");
	}
	xml.replace(start, end - start, without_row(1) + "\n\t\t" + second);
	return with_drum_ids(xml);
}

/// The loaded song's synth "LYR", its clips in session order, and its owner.
/// #5425's kit fixture with its kit clip played twice: a second clip after it, a copy of it, not playing. Both play
/// both drums' rows.
inline std::string doubled_kit_song() {
	std::string xml = fixture("KIT_LAYERED.XML");
	const std::size_t named = xml.find(R"(instrumentPresetName="RSK")");
	const std::size_t start = xml.rfind("<instrumentClip", named);
	const std::size_t end = xml.find("</instrumentClip>", named) + std::string_view{"</instrumentClip>"}.size();
	std::string second = xml.substr(start, end - start);
	if (const std::size_t playing = second.find(R"(isPlaying="1")"); playing != std::string::npos) {
		second.replace(playing, 13, R"(isPlaying="0")");
	}
	if (const std::size_t selected = second.find(R"(selected="1")"); selected != std::string::npos) {
		second.replace(selected, 12, R"(selected="0")");
	}
	xml.insert(end, "\n\t\t" + second);
	return with_drum_ids(xml);
}

struct Loaded {
	Song* song = nullptr;
	SoundInstrument* synth = nullptr;
	std::vector<Clip*> clips;
	deluge::project::OwnerId owner;
};

inline Loaded load(const std::vector<std::string>& clips) {
	Loaded out;
	out.song = load_song(song_xml(clips));
	if (out.song == nullptr) {
		return out;
	}
	out.synth = first_synth(*out.song);
	for (Clip* clip : out.song->live.clips.session_clips) {
		if (clip->output == out.synth) {
			out.clips.push_back(clip);
		}
	}
	if (out.synth != nullptr && out.synth->id()) {
		out.owner = deluge::project::OwnerId::instrument(*out.synth->id());
	}
	make_current(out.song);
	return out;
}

/// @p song's session clips of @p output, in session order.
inline std::vector<Clip*> clips_of(Song& song, const Output* output) {
	std::vector<Clip*> out;
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output == output) {
			out.push_back(clip);
		}
	}
	return out;
}

/// @brief @p job's document, as the save writes it into the shared serialiser.
inline std::string write(deluge::storage::save::DocumentJob& job) {
	smSerializer.reset();
	smSerializer.setMemoryBased();
	const bool written = deluge::storage::save::serialize(job);
	const int32_t length = smSerializer.bytesWritten();
	std::string text = written ? std::string{smSerializer.getBufferPtr(), static_cast<std::size_t>(std::max(length, 0))}
	                           : std::string{};
	smSerializer.clearMemoryBased();
	return text;
}

/// @brief What the save does once @p job's document is on the card, the preset named "SAVED".
inline void written(const deluge::storage::save::DocumentJob& job) {
	deluge::storage::save::after_write(job, {.mayOverwrite = false,
	                                         .collectingSamples = false,
	                                         .filePath = "SYNTHS/SAVED.XML",
	                                         .enteredText = "SAVED",
	                                         .dirPath = "SYNTHS"});
}

/// @brief Save @p instrument's preset from @p clip, as the save browser does; its document.
inline std::string save_preset(Instrument& instrument, Clip& clip, OutputType type) {
	deluge::storage::save::DocumentJob job{.kind = deluge::storage::save::DocumentKind::InstrumentPreset,
	                                       .output_type = type,
	                                       .instrument = &instrument,
	                                       .clip = &clip};
	std::string text = write(job);
	written(job);
	return text;
}

/// The model's lane of param @p id of @p owner in @p clip's set, or null.
inline const deluge::project::DocAutoParam* lane_of(Song& song, const deluge::project::OwnerId& owner, const Clip* clip,
                                                    deluge::plugin::ParamId id) {
	const deluge::project::DocParamManager* set = song.project.backed_params.find(owner, clip->id());
	return set != nullptr ? set->findEngineParam(id) : nullptr;
}

/// The value @p owner's param @p id holds in @p clip: its clip value over the owner's baseline.
inline int64_t value_of(Song& song, const deluge::project::OwnerId& owner, const Clip* clip,
                        deluge::plugin::ParamId id) {
	const deluge::project::DocAutoParam* lane = lane_of(song, owner, clip, id);
	return lane != nullptr ? deluge::project::clip_value(song.project.baselines.param(owner, id), *lane) : -1;
}

/// @brief Patch @p source to @p target in @p clip of @p owner, at depth @p amount, as the patch menu does.
inline bool patch(Song& song, const deluge::project::OwnerId& owner, const Clip* clip, PatchSource source,
                  deluge::instruments::classic::patch::CableTarget target, int32_t amount,
                  deluge::instruments::classic::patch::CablePolarity polarity =
                      deluge::instruments::classic::patch::CablePolarity::Bipolar) {
	const deluge::project::ParamAddress at{.owner = owner, .clip_id = clip->id()};
	if (!deluge::edits::cables::add(song, at, {.source = source, .target = target, .polarity = polarity}).has_value()) {
		return false;
	}
	if (amount == 0) {
		return true;
	}
	const std::optional<deluge::bridge::LaneTarget> lane =
	    deluge::edits::cableDepthLaneForEdit(song, at, source, target);
	const std::optional<deluge::project::ParamAddress> address = lane ? deluge::edits::addressFor(*lane) : std::nullopt;
	if (!address) {
		return false;
	}
	deluge::edits::SetParamValue write{*address, amount, deluge::project::WhileRecording::Record,
	                                   0,        0,      deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(ctx, write) == Error::NONE;
}

} // namespace deluge::ui::scenes::spec::layered
