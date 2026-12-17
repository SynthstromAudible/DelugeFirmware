#include "project/midi_channels.h"
#include "project/track_kind.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

// Both answer at compile time.
static_assert(track_kind_name(TrackKind::AUDIO, AudioMode::Looper) == "Audio Looper");
static_assert(track_kind_name(TrackKind::MIDI_OUT, track_kind_detail_of(TrackKind::MIDI_OUT, 17)) == "MPE");

namespace {

/// @brief One row of the name table: a kind, a detail and the words main shows for them.
struct NameRow {
	TrackKind kind;
	TrackKindDetail detail;
	std::string_view words;
};

/// @brief One row of the stored-value table: a kind, the engine's stored value, and the words main shows for them.
struct StoredRow {
	TrackKind kind;
	int32_t value;
	std::string_view words;
};

/// @brief Every row whose name is not its words, one line each; empty when all match.
template <typename Row, typename Name>
std::string mismatches(const std::vector<Row>& rows, Name name) {
	std::string out;
	for (size_t i = 0; i < rows.size(); ++i) {
		const Row& row = rows[i];
		const std::string_view got = name(row);
		if (got != row.words) {
			out += "row " + std::to_string(i) + ": got \"" + std::string{got} + "\", want \"" + std::string{row.words}
			       + "\"\n";
		}
	}
	return out;
}

constexpr TrackKindDetail kNone{};

/// @brief @p detail as words a failure can show: its alternative and value.
std::string detail_text(const TrackKindDetail& detail) {
	if (const auto* channel = std::get_if<MidiChannel>(&detail)) {
		return "channel " + std::to_string(channel->index());
	}
	if (const auto* zone = std::get_if<MpeZone>(&detail)) {
		return *zone == MpeZone::Lower ? "lower zone" : "upper zone";
	}
	if (std::holds_alternative<MidiInternalDestination>(detail)) {
		return "transpose";
	}
	if (const auto* cv = std::get_if<CvChannel>(&detail)) {
		return "cv " + std::to_string(static_cast<int>(*cv));
	}
	if (const auto* mode = std::get_if<AudioMode>(&detail)) {
		return "mode " + std::to_string(static_cast<int>(*mode));
	}
	return "none";
}

} // namespace

// The words are main's: `getOutputTypeName` (origin/main src/deluge/util/functions.cpp), which
// main's `View::displayOutputName` (gui/views/view.cpp) feeds a MIDI or CV track's channel or an audio track's
// `AudioOutputMode`, and `SpecificSourceOutputSelector::drawPixelsForOled`
// (gui/menu_item/audio_clip/specific_output_source_selector.h) a MIDI track's channel and 0 for every other track.

// clang-format off
describe track_kind("track-kind names", ${
	it("names every kind with every detail alternative as main's getOutputTypeName does", _ {
		const std::vector<NameRow> rows{
		    // A synth, a kit and a CV track: the kind alone, whatever the detail.
		    {TrackKind::SYNTH, kNone, "Synth"},
		    {TrackKind::SYNTH, *MidiChannel::of(5), "Synth"},
		    {TrackKind::SYNTH, MpeZone::Lower, "Synth"},
		    {TrackKind::SYNTH, MidiInternalDestination::Transpose, "Synth"},
		    {TrackKind::SYNTH, CvChannel::Both, "Synth"},
		    {TrackKind::SYNTH, AudioMode::Sampler, "Synth"},
		    {TrackKind::KIT, kNone, "Kit"},
		    {TrackKind::KIT, *MidiChannel::of(5), "Kit"},
		    {TrackKind::KIT, MpeZone::Upper, "Kit"},
		    {TrackKind::KIT, MidiInternalDestination::Transpose, "Kit"},
		    {TrackKind::KIT, CvChannel::Two, "Kit"},
		    {TrackKind::KIT, AudioMode::Looper, "Kit"},
		    {TrackKind::CV, kNone, "CV / gate"},
		    {TrackKind::CV, CvChannel::One, "CV / gate"},
		    {TrackKind::CV, CvChannel::Two, "CV / gate"},
		    {TrackKind::CV, CvChannel::Both, "CV / gate"},
		    {TrackKind::CV, *MidiChannel::of(0), "CV / gate"},
		    {TrackKind::CV, AudioMode::Player, "CV / gate"},
		    // A MIDI track: an ordinary channel (main's `channel < 16`), an MPE zone (16, 17), an internal
		    // destination (above them). No detail is main's channel 0.
		    {TrackKind::MIDI_OUT, kNone, "MIDI"},
		    {TrackKind::MIDI_OUT, *MidiChannel::of(0), "MIDI"},
		    {TrackKind::MIDI_OUT, *MidiChannel::of(1), "MIDI"},
		    {TrackKind::MIDI_OUT, *MidiChannel::of(15), "MIDI"},
		    {TrackKind::MIDI_OUT, MpeZone::Lower, "MPE"},
		    {TrackKind::MIDI_OUT, MpeZone::Upper, "MPE"},
		    {TrackKind::MIDI_OUT, MidiInternalDestination::Transpose, "Internal"},
		    {TrackKind::MIDI_OUT, CvChannel::One, "MIDI"},
		    {TrackKind::MIDI_OUT, AudioMode::Sampler, "MIDI"},
		    // An audio track: its mode; past the last mode, the kind alone.
		    {TrackKind::AUDIO, AudioMode::Player, "Audio Player"},
		    {TrackKind::AUDIO, AudioMode::Sampler, "Audio Sampler"},
		    {TrackKind::AUDIO, AudioMode::Looper, "Audio Looper"},
		    {TrackKind::AUDIO, kNone, "Audio"},
		    {TrackKind::AUDIO, *MidiChannel::of(1), "Audio"},
		    {TrackKind::AUDIO, CvChannel::Two, "Audio"},
		};
		expect(mismatches(rows, [](const NameRow& r) { return track_kind_name(r.kind, r.detail); }))
		    .to_equal(std::string{});
	});

	it("reads the engine's stored channel or mode, at every boundary, into the detail main names", _ {
		const std::vector<StoredRow> rows{
		    {TrackKind::SYNTH, 0, "Synth"},
		    {TrackKind::SYNTH, 17, "Synth"},
		    {TrackKind::KIT, 0, "Kit"},
		    {TrackKind::KIT, 2, "Kit"},
		    {TrackKind::CV, -1, "CV / gate"},
		    {TrackKind::CV, 0, "CV / gate"},
		    {TrackKind::CV, 2, "CV / gate"},
		    {TrackKind::CV, 5, "CV / gate"},
		    {TrackKind::MIDI_OUT, -1, "MIDI"},
		    {TrackKind::MIDI_OUT, 0, "MIDI"},
		    {TrackKind::MIDI_OUT, 5, "MIDI"},
		    {TrackKind::MIDI_OUT, 15, "MIDI"},
		    {TrackKind::MIDI_OUT, 16, "MPE"},
		    {TrackKind::MIDI_OUT, 17, "MPE"},
		    {TrackKind::MIDI_OUT, 18, "Internal"},
		    {TrackKind::MIDI_OUT, 54, "Internal"},
		    {TrackKind::MIDI_OUT, 55, "Internal"},
		    {TrackKind::MIDI_OUT, 255, "Internal"},
		    // main casts the value to the uint8_t `AudioOutputMode`: its low byte names the mode.
		    {TrackKind::AUDIO, 0, "Audio Player"},
		    {TrackKind::AUDIO, 1, "Audio Sampler"},
		    {TrackKind::AUDIO, 2, "Audio Looper"},
		    {TrackKind::AUDIO, 3, "Audio"},
		    {TrackKind::AUDIO, 5, "Audio"},
		    {TrackKind::AUDIO, 255, "Audio"},
		    {TrackKind::AUDIO, -1, "Audio"},
		    {TrackKind::AUDIO, 256, "Audio Player"},
		    {TrackKind::AUDIO, 257, "Audio Sampler"},
		};
		expect(mismatches(rows,
		                  [](const StoredRow& r) { return track_kind_name(r.kind, track_kind_detail_of(r.kind, r.value)); }))
		    .to_equal(std::string{});
	});

	it("makes an ordinary MIDI channel only from 0 to 15", _ {
		expect(MidiChannel::of(-1).has_value()).to_be_false();
		expect(MidiChannel::of(0).value_or(*MidiChannel::of(15)).index()).to_equal(uint8_t{0});
		expect(MidiChannel::of(15).value_or(*MidiChannel::of(0)).index()).to_equal(uint8_t{15});
		expect(MidiChannel::of(16).has_value()).to_be_false();
		expect(MidiChannel::of(255).has_value()).to_be_false();
	});

	it("reads an audio mode's word from a track's file", _ {
		expect(detail_text(audio_mode_of_word("Player").value())).to_equal(std::string{"mode 0"});
		expect(detail_text(audio_mode_of_word("Sampler").value())).to_equal(std::string{"mode 1"});
		expect(detail_text(audio_mode_of_word("Looper/FX").value())).to_equal(std::string{"mode 2"});
		expect(audio_mode_of_word("Looper").has_value()).to_be_false();
		expect(audio_mode_of_word("").has_value()).to_be_false();
	});

	it("reads each stored value into its own alternative", _ {
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, 0))).to_equal(std::string{"channel 0"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, 15))).to_equal(std::string{"channel 15"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, -1))).to_equal(std::string{"none"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, 16))).to_equal(std::string{"lower zone"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, 17))).to_equal(std::string{"upper zone"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, 18))).to_equal(std::string{"transpose"});
		expect(detail_text(track_kind_detail_of(TrackKind::MIDI_OUT, kMidiChannelTranspose))).to_equal(std::string{"transpose"});
		expect(detail_text(track_kind_detail_of(TrackKind::CV, -1))).to_equal(std::string{"none"});
		expect(detail_text(track_kind_detail_of(TrackKind::CV, 0))).to_equal(std::string{"cv 0"});
		expect(detail_text(track_kind_detail_of(TrackKind::CV, 1))).to_equal(std::string{"cv 1"});
		expect(detail_text(track_kind_detail_of(TrackKind::CV, 2))).to_equal(std::string{"cv 2"});
		expect(detail_text(track_kind_detail_of(TrackKind::CV, 3))).to_equal(std::string{"none"});
		expect(detail_text(track_kind_detail_of(TrackKind::AUDIO, 1))).to_equal(std::string{"mode 1"});
		expect(detail_text(track_kind_detail_of(TrackKind::AUDIO, 3))).to_equal(std::string{"none"});
		expect(detail_text(track_kind_detail_of(TrackKind::SYNTH, 5))).to_equal(std::string{"none"});
		expect(detail_text(track_kind_detail_of(TrackKind::KIT, 5))).to_equal(std::string{"none"});
	});

});
// clang-format on
CPPSPEC_SPEC(track_kind)
