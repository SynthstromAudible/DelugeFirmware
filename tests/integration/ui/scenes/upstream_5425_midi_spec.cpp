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

/// @file
/// @brief A MIDI track #5425's firmware saved: each clip's `valueLayered` CCs over the track's `presetMidiValues`, a
/// MIDI preset's CC baselines, and the first playback start after a load, which sends every automated CC once (what an
/// external synth last received is unknown).

#include "integration/scenarios/drivers/tree_load.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_manager.h"
#include "playback/playback_handler.h"
#include "processing/players/reaction_counts.h"
#include "project/baselines.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"
#include "support/card_access.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;

namespace {

constexpr int32_t kLength = 1536;

/// A #5425 fixture's text.
std::string fixture(std::string_view name) {
	const std::filesystem::path path = std::filesystem::path(DELUGE_REPO_ROOT) / "tests/fixtures/upstream_5425" / name;
	std::ifstream file{path};
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

/// @p xml with the first @p from after @p at replaced by @p to (unchanged if there is none).
std::string replaced(std::string xml, std::string_view from, std::string_view to, std::size_t at = 0) {
	const std::size_t found = xml.find(from, at);
	if (found != std::string::npos) {
		xml.replace(found, from.size(), to);
	}
	return xml;
}

/// The first MIDI track of @p song.
MIDIInstrument* first_midi(Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::MIDI_OUT) {
			return static_cast<MIDIInstrument*>(output);
		}
	}
	return nullptr;
}

/// @p song's session clips of @p output, in session order.
std::vector<InstrumentClip*> clips_of(Song& song, const Output* output) {
	std::vector<InstrumentClip*> out;
	for (Clip* clip : song.live.clips.session_clips) {
		if (clip->output == output) {
			out.push_back(static_cast<InstrumentClip*>(clip));
		}
	}
	return out;
}

/// @p output's CC baselines, as (cc, value), in CC order.
std::vector<std::pair<int32_t, int32_t>> cc_baselines(Song& song, const Output& output) {
	std::vector<std::pair<int32_t, int32_t>> out;
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	for (const auto& [cc, value] :
	     (*song.project.baselines.by_owner.write(project::OwnerId::instrument(output.id().value_or(0)))).ccs) {
		out.emplace_back(cc, value);
	}
	return out;
}

/// The value @p clip's lane of CC @p cc plays at @p pos, over the baseline it is played with; nullopt if it has none.
std::optional<int32_t> cc_at(InstrumentClip* clip, int32_t cc, int32_t pos) {
	MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
	if (ccs == nullptr || ccs->params.getParamFromCC(cc) == nullptr) {
		return std::nullopt;
	}
	return project::getValueAtPos(ccs->playedLane(cc), static_cast<uint32_t>(pos), kLength, false);
}

/// @p clip's model lane of CC @p cc, or null.
const project::DocAutoParam* cc_lane(InstrumentClip* clip, int32_t cc) {
	MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
	MIDIParam* param = ccs != nullptr ? ccs->params.getParamFromCC(cc) : nullptr;
	return param != nullptr ? ccs->docForParam(static_cast<int32_t>(param - &ccs->params[0])) : nullptr;
}

/// The CCs a playback start from stopped sends, as MIDIInstrument::ccValueChanged counts them.
uint32_t sent_at_start(Song& song) {
	spec::make_current(&song);
	spec::QuietAudio quiet;
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	const uint32_t before = deluge::players::reactionCounts().cc_send;
	playbackHandler.setupPlaybackUsingInternalClock(0, false);
	const uint32_t sent = deluge::players::reactionCounts().cc_send - before;
	playbackHandler.endPlayback();
	return sent;
}

/// A MIDI preset document's instrument, read as the preset browser reads it.
MIDIInstrument* load_midi_preset(Song& song, std::string_view xml) {
	deluge::storage::TreeDocument document;
	const std::span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(xml.data()), xml.size()};
	if (document.open(bytes, false, "midi") != Error::NONE) {
		return nullptr;
	}
	Instrument* instrument = nullptr;
	std::string name{"MIDI_LAYERED"};
	std::string dir{"MIDI"};
	const Error error = StorageManager::parseInstrumentDocument(document, &song, nullptr, OutputType::MIDI_OUT, false,
	                                                            &instrument, &name, &dir);
	return error == Error::NONE ? static_cast<MIDIInstrument*>(instrument) : nullptr;
}

/// The song fixture with the first clip's CC lanes left out, and its automated CCs' strings as legacy ones.
constexpr std::string_view kFirstClipCcs = R"(			<midiParams>
				<param
					cc="1"
					valueLayered="1:200000000000000000000000000000C030000000" />
				<param
					cc="74"
					valueLayered="1:0000000080000000000000008000018060000000" />
			</midiParams>
)";

} // namespace

// clang-format off
describe upstream_5425_midi("a MIDI track #5425's firmware saved", ${
	it("reads a #5425 MIDI clip's CCs and their baselines", _ {
		Song* song = spec::load_song(fixture("MIDI_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		MIDIInstrument* midi = first_midi(*song);
		const std::vector<InstrumentClip*> clips = clips_of(*song, midi);
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2) {
			return;
		}
		// The table names CC 1; CC 74, which it leaves out, is 0
		const std::vector<std::pair<int32_t, int32_t>> baselines{{1, 536870912}, {74, 0}};
		expect(cc_baselines(*song, *midi)).to_equal(baselines);
		const std::vector<std::optional<int32_t>> first{cc_at(clips[0], 1, 0), cc_at(clips[0], 1, 192),
		                                                cc_at(clips[0], 74, 0), cc_at(clips[0], 74, 384)};
		const std::vector<std::optional<int32_t>> first_expected{0x20000000, 0x50000000, 0, 0x60000000};
		expect(first).to_equal(first_expected);
		const std::vector<std::optional<int32_t>> second{cc_at(clips[1], 1, 0), cc_at(clips[1], 1, 96),
		                                                 cc_at(clips[1], 74, 0), cc_at(clips[1], 74, 576)};
		const std::vector<std::optional<int32_t>> second_expected{0x60000000, 0, 0x70000000, 0x10000000};
		expect(second).to_equal(second_expected);
	});

	it("keeps a CC's wide clip value and its node through a load and the CCs made after it", _ {
		// LayeredStringSurvivesLoadAndVectorRelocation: clip value INT32_MAX + 1000, a node 30 below INT32_MAX
		const std::string xml = replaced(fixture("MIDI_LAYERED.XML"), "1:0000000080000000000000008000018060000000",
		                                 "1:w00000000800003E700000000FFFFFBFA");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		MIDIParamCollection& ccs = *clip->paramManager.getMIDIParamCollection();
		for (int32_t cc = 119; cc >= 0; --cc) {
			expect(ccs.params.getOrCreateParamFromCC(cc, 0)).not_().to_be_null();
		}
		const project::DocAutoParam* lane = cc_lane(clip, 74);
		expect(lane).not_().to_be_null();
		if (lane == nullptr) {
			return;
		}
		expect(lane->clip_offset).to_equal(int64_t{std::numeric_limits<int32_t>::max()} + 1000);
		expect(lane->nodes().size()).to_equal(std::size_t{1});
		if (lane->nodes().size() == 1) {
			expect(lane->nodes()[0].offset()).to_equal(int64_t{-1030});
		}
	});

	it("leaves a CC an unreadable string names alone", _ {
		// AnUnreadableMidiValueLeavesItsCcAlone: the CC is made by its cc, and a string not version 1 leaves it unset
		const std::string xml = replaced(fixture("MIDI_LAYERED.XML"), "1:0000000080000000000000008000018060000000",
		                                 "2:40000000");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		const project::DocAutoParam* lane = cc_lane(clip, 74);
		expect(lane).not_().to_be_null();
		if (lane != nullptr) {
			expect(lane->nodes().size()).to_equal(std::size_t{0});
			expect(lane->clip_offset).to_equal(int64_t{0});
		}
		// Only CC 1 has automation to send
		expect(sent_at_start(*song)).to_equal(uint32_t{1});
	});

	it("reads a CC table's extremes and passes over keys that name no CC, XML or JSON", _ {
		// upstream's JsonParameterTablesReadValuesAndLeaveFollowingSibling and UnknownJsonFieldsAreSkippedWithout-
		// LosingNextParameter: a CC is 0 to 127, so p255 and the full-width ids are passed over, as are p-1 and p1x
		const std::string xml = replaced(fixture("MIDI_LAYERED.XML"), R"(p1="536870912")",
		                                 R"(p0="-2147483648" p127="2147483647" p255="42" p4294967295="42" p-1="2" )"
		                                 R"(p1x="3" p4294967296="9" p2="4")");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		// CC 1, which the table no longer names, is 0; the track's clips after the table are read
		const std::vector<std::pair<int32_t, int32_t>> baselines{
		    {0, INT32_MIN}, {1, 0}, {2, 4}, {74, 0}, {127, INT32_MAX}};
		MIDIInstrument* midi = first_midi(*song);
		expect(cc_baselines(*song, *midi)).to_equal(baselines);
		expect(clips_of(*song, midi).size()).to_equal(std::size_t{2});
		const std::string json = spec::with_member(
		    spec::saved_json(*song), "presetMidiValues",
		    R"({"future":{"nested":1},"p0":-2147483648,"p127":2147483647,"p255":42,"p4294967295":42,"p-1":2,)"
		    R"("p1x":3,"p4294967296":9,"p2":4})");
		expect(json.empty()).to_equal(false);
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		// Our JSON's baselines hold only the table's CCs (one it leaves out is 0 all the same)
		MIDIInstrument* reread = first_midi(*again);
		const std::vector<std::pair<int32_t, int32_t>> json_baselines{{0, INT32_MIN}, {2, 4}, {127, INT32_MAX}};
		expect(cc_baselines(*again, *reread)).to_equal(json_baselines);
		expect(clips_of(*again, reread).size()).to_equal(std::size_t{2});
	});

	it("makes every CC 0 under an empty CC table, and reads on after it", _ {
		// upstream's EmptyJsonParameterTableDoesNotConsumeNextValue: a table naming no CC still names the CCs, so none
		// takes the first clip's value
		Song* song = spec::load_song(replaced(fixture("MIDI_LAYERED.XML"), R"(p1="536870912")", ""));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		MIDIInstrument* midi = first_midi(*song);
		const std::vector<std::pair<int32_t, int32_t>> baselines{{1, 0}, {74, 0}};
		expect(cc_baselines(*song, *midi)).to_equal(baselines);
		const std::vector<InstrumentClip*> clips = clips_of(*song, midi);
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() == 2) {
			expect(cc_at(clips[0], 1, 0)).to_equal(std::optional<int32_t>{0x20000000});
		}
	});

	it("passes over a CC value that is not a whole number, reading the next", _ {
		// upstream's ANestedJsonParameterValueIsSkippedWhole and AJsonParameterValueOfAnotherTypeIsSkippedWhole. Ours
		// passes over 1.5 and -2e3 too, where upstream reads 1 and -2: our saves write whole numbers only
		Song* song = spec::load_song(fixture("MIDI_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		const std::string json = spec::with_member(
		    spec::saved_json(*song), "presetMidiValues",
		    R"({"p2":{"future":3},"p3":4,"p4":[1,{"x":2}],"p5":5,"p6":"x","p7":true,"p8":null,"p9":1.5,)"
		    R"("p10":-2e3,"p11":11})");
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		const std::vector<std::pair<int32_t, int32_t>> baselines{{3, 4}, {5, 5}, {11, 11}};
		expect(cc_baselines(*again, *first_midi(*again))).to_equal(baselines);
	});

	it("plays a layered pitch bend's automation", _ {
		// A dimension read from `valueLayered` is automated as one read from `value` is
		const std::string xml = replaced(fixture("MIDI_LAYERED.XML"), "<midiParams>",
		                                 R"(<midiParams><param cc="bend" valueLayered="1:00000000)"
		                                 R"(0000000010000000800000C030000000" />)");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		const std::vector<InstrumentClip*> clips = clips_of(*song, first_midi(*song));
		expect(clips.size()).to_equal(std::size_t{2});
		if (clips.size() != 2) {
			return;
		}
		ParamCollectionSummary* summary = clips[0]->paramManager.getExpressionParamSetSummary();
		expect(summary).not_().to_be_null();
		if (summary != nullptr) {
			expect(summary->whichParamsAreAutomated[0] & 1U).to_equal(1U);
		}
	});

	it("loads a #5425 MIDI preset's CC baselines", _ {
		// The song's first clip with no CC lanes, so the preset's values are all it plays
		Song* song = spec::load_song(replaced(fixture("MIDI_LAYERED.XML"), kFirstClipCcs, ""));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		expect(cc_at(clip, 1, 0).has_value()).to_equal(false);
		MIDIInstrument* preset = load_midi_preset(*song, fixture("MIDI/MIDI_LAYERED.XML"));
		expect(preset).not_().to_be_null();
		if (preset == nullptr) {
			return;
		}
		song->addOutput(preset);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		const deluge::project::LaneWriteScope seed2{deluge::project::LaneWrite::Fresh}; // the spec's seed
		const Error error = clip->changeInstrument(setupModelStackWithTimelineCounter(memory, song, clip), preset,
		                                           nullptr, InstrumentRemoval::NONE);
		expect(static_cast<int>(error)).to_equal(static_cast<int>(Error::NONE));
		const std::vector<std::optional<int32_t>> values{cc_at(clip, 1, 0), cc_at(clip, 74, 0)};
		const std::vector<std::optional<int32_t>> expected{536870912, std::nullopt};
		expect(values).to_equal(expected);
	});

	it("gives a browsed preset's CC values in place of the last preset's", _ {
		// Browsing presets changes the clip's instrument each time: the values one preset gave go with it
		Song* song = spec::load_song(replaced(fixture("MIDI_LAYERED.XML"), kFirstClipCcs, ""));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		const auto browse = [&](std::string_view value) {
			MIDIInstrument* preset =
			    load_midi_preset(*song, replaced(fixture("MIDI/MIDI_LAYERED.XML"), R"(p1="536870912")",
			                                     std::string{"p1=\""} + std::string{value} + "\""));
			if (preset == nullptr) {
				return Error::FILE_CORRUPTED;
			}
			song->addOutput(preset);
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			const deluge::project::LaneWriteScope seed3{deluge::project::LaneWrite::Fresh}; // the spec's seed
			return clip->changeInstrument(setupModelStackWithTimelineCounter(memory, song, clip), preset, nullptr,
			                              InstrumentRemoval::NONE);
		};
		std::vector<std::optional<int32_t>> values;
		for (std::string_view value : {"100000000", "900000000"}) {
			expect(static_cast<int>(browse(value))).to_equal(static_cast<int>(Error::NONE));
			values.push_back(cc_at(clip, 1, 0));
		}
		const std::vector<std::optional<int32_t>> expected{100000000, 900000000};
		expect(values).to_equal(expected);
	});

	it("sends each automated CC at the first play after a load", _ {
		Song* song = spec::load_song(fixture("MIDI_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		// The playing clip's two automated CCs, unchanged at the start, are sent once; the next start sends none
		const std::vector<uint32_t> sent{sent_at_start(*song), sent_at_start(*song)};
		const std::vector<uint32_t> expected{2, 0};
		expect(sent).to_equal(expected);
	});

	it("keeps the first-play send in a copy of the CCs made before the first play", _ {
		// A clip duplicated between the load and the first play sends its CCs at its first play too
		Song* song = spec::load_song(fixture("MIDI_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		MIDIParamCollection* ccs = clips_of(*song, first_midi(*song)).front()->paramManager.getMIDIParamCollection();
		expect(ccs).not_().to_be_null();
		if (ccs == nullptr) {
			return;
		}
		const MIDIParamCollection copy{*ccs};
		expect(copy.sendsEveryValueAtNextStart()).to_equal(ccs->sendsEveryValueAtNextStart());
		expect(copy.sendsEveryValueAtNextStart()).to_equal(true);
	});

	it("keeps the first-play send for a start that cannot send", _ {
		Song* song = spec::load_song(fixture("MIDI_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		clip->activeIfNoSolo = false; // muted: its CCs cannot be sent
		const uint32_t muted = sent_at_start(*song);
		clip->activeIfNoSolo = true;
		const std::vector<uint32_t> sent{muted, sent_at_start(*song), sent_at_start(*song)};
		const std::vector<uint32_t> expected{0, 2, 0};
		expect(sent).to_equal(expected);
	});

	it("sends an older song's CCs at the first play too", _ {
		// AnOlderSongsCcIsSentOnTheFirstPlay: the first clip's CCs as a song before layers saves them
		std::string xml = replaced(fixture("MIDI_LAYERED.XML"), R"(earliestCompatibleFirmware="c1.4.0")",
		                           R"(earliestCompatibleFirmware="4.1.0-alpha")");
		xml = replaced(xml, R"(valueLayered="1:200000000000000000000000000000C030000000")",
		               R"(value="0x20000000200000000000000050000000000000C0")");
		xml = replaced(xml, R"(valueLayered="1:0000000080000000000000008000018060000000")",
		               R"(value="0x0000000000000000800000006000000080000180")");
		xml = replaced(xml, R"(valueLayered="1:60000000000000000000000000000060A0000000")",
		               R"(value="0x6000000060000000000000000000000000000060")");
		xml = replaced(xml, R"(valueLayered="1:70000000800000000000000080000240A0000000")",
		               R"(value="0x7000000070000000800000001000000080000240")");
		Song* song = spec::load_song(xml);
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		InstrumentClip* clip = clips_of(*song, first_midi(*song)).front();
		expect(cc_at(clip, 1, 192)).to_equal(std::optional<int32_t>{0x50000000});
		const std::vector<uint32_t> sent{sent_at_start(*song), sent_at_start(*song)};
		const std::vector<uint32_t> expected{2, 0};
		expect(sent).to_equal(expected);
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_5425_midi)
