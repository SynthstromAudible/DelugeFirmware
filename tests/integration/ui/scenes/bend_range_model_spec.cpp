// A clipless track's bend ranges are the model's (P5-4a2c3b3, decision 8): a range a MIDI message or a learn sets on a
// synth track with no clip is a track setting (with no undo step, as no setting takes one), saved on the track's
// element only when one was set, read back, and carried by the track's set to its first clip. A range never set writes
// nothing.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/bend_range_for.h"
#include "model/edits/expression_set.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "plugin/types/param.h"
#include "ports/automation_facts.h"
#include "ports/host_ports.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "storage/document_format.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/model_reader.h"

#include "integration/scenarios/drivers/driver.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "ui/scenes/bind/ports/automation_types.h"

#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "serialization/value.h"
#include "support/current_song.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

namespace {

using deluge::project::SettingAddress;
using deluge::project::SettingGroupId;

/// @brief A song with one synth track and no clips, whose element says @p attributes. Only a synth holds a set with
///        no clip (a MIDI or CV track with none holds no collections, so a range sent to one goes nowhere).
std::string clipless_synth_xml(std::string_view attributes = {}) {
	return std::string{R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound presetName="BR1" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none" )"}
	       + std::string{attributes} + R"(>
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<defaultParams volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" />
		</sound>
	</instruments>
	<sessionClips>
	</sessionClips>
</song>
)";
}

/// @brief The first synth track of @p song.
SoundInstrument* synth_of(Song& song) {
	return deluge::ui::scenes::spec::first_synth(song);
}

/// @brief @p song as it saves, as text.
std::string saved(Song& song) {
	std::vector<char> buffer(1u << 20);
	const long length = deluge::scenarios::driver::saveSongCapture(song, buffer.data(), buffer.size());
	return length > 0 ? std::string(buffer.data(), static_cast<size_t>(length)) : std::string{};
}

/// @brief @p output's track-group address in @p song.
SettingAddress track_of(Song& song, Output& output) {
	return {SettingGroupId::TRACK, *deluge::bridge::trackAddressOf(output, song)};
}

/// @brief The record's value at @p path, as text.
std::string recorded(Song& song, const SettingAddress& address, std::string_view path) {
	const auto value = deluge::project::read_setting(song.project, address, path);
	return value ? value->str() : std::string{"<none>"};
}

/// @brief The engine's value at @p path, as text.
std::string projected(Song& song, const SettingAddress& address, std::string_view path) {
	const auto value = deluge::bridge::engineSettingValue(song, address, path);
	return value ? value->str() : std::string{"<none>"};
}

/// @brief Range @p which of the clipless set @p output holds, or -1 for none.
int32_t clipless_range(Song& song, Output& output, int32_t which) {
	ParamManager* params = output.getParamManager(&song);
	const ExpressionParamSet* expression = params != nullptr ? params->getExpressionParamSet() : nullptr;
	return expression != nullptr ? expression->bendRange(which) : -1;
}

} // namespace

// clang-format off
describe bend_range_model("a clipless track's bend ranges, by Edit", ${
	it("records a clipless track's range as its track setting, and projects it", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		expect(song).not_().to_be_null();
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		expect(synth).not_().to_be_null();
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_MAIN, 12);
		expect(recorded(*song, track_of(*song, *synth), "bendRange")).to_equal(std::string{"12"});
		expect(projected(*song, track_of(*song, *synth), "bendRange")).to_equal(std::string{"12"});
		expect(clipless_range(*song, *synth, BEND_RANGE_MAIN)).to_equal(12);
		deluge::test::make_current(nullptr);
	});

	it("takes no undo step for a clipless track's range, as no setting does", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		SoundInstrument* synth = synth_of(*song);
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_FINGER_LEVEL, 24);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(false);
		expect(recorded(*song, track_of(*song, *synth), "bendRangeMPE")).to_equal(std::string{"24"});
		expect(clipless_range(*song, *synth, BEND_RANGE_FINGER_LEVEL)).to_equal(24);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		deluge::test::make_current(nullptr);
	});

	it("saves a clipless track's ranges on its element and reads them back", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_MAIN, 12);
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_FINGER_LEVEL, 24);
		const std::string text = saved(*song);
		deluge::test::make_current(nullptr);
		expect(text).to_contain(std::string{R"("bendRange": 12)"});
		expect(text).to_contain(std::string{R"("bendRangeMPE": 24)"});
		Song* again = deluge::ui::scenes::spec::load_song(text, deluge::storage::DocumentFormat::JSON); // a save's form
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		SoundInstrument* reread = synth_of(*again);
		expect(recorded(*again, track_of(*again, *reread), "bendRange")).to_equal(std::string{"12"});
		expect(recorded(*again, track_of(*again, *reread), "bendRangeMPE")).to_equal(std::string{"24"});
		expect(clipless_range(*again, *reread, BEND_RANGE_MAIN)).to_equal(12);
		expect(clipless_range(*again, *reread, BEND_RANGE_FINGER_LEVEL)).to_equal(24);
	});

	it("writes nothing for a range never set", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song); // a save reads the song's tick magnitude through it
		expect(saved(*song)).not_().to_contain(std::string{"bendRange"});
		deluge::test::make_current(nullptr);
	});

	it("gives a clipless track's ranges to its first clip with its set", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml(R"(bendRange="7")"));
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		expect(clipless_range(*song, *synth, BEND_RANGE_MAIN)).to_equal(7);
		// A clip made for the track, as a new clip is: it takes the clipless set
		auto* clip = new (GeneralMemoryAllocator::get().alloc(sizeof(InstrumentClip))) InstrumentClip(*song);
		ParamManager made;
		clip->setInstrument(synth, song, &made);
		const ExpressionParamSet* expression = clip->paramManager.getExpressionParamSet();
		expect(expression != nullptr ? static_cast<int32_t>(expression->bendRange(BEND_RANGE_MAIN)) : -1).to_equal(7);
		deluge::test::make_current(nullptr);
	});

	it("takes the range a clip played back onto the track when the clip's set returns, and saves that", _ {
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_MAIN, 7);
		auto* clip = new (GeneralMemoryAllocator::get().alloc(sizeof(InstrumentClip))) InstrumentClip(*song);
		ParamManager made;
		clip->setInstrument(synth, song, &made);
		// The clip's own range, changed while it plays
		deluge::edits::bendRangeFor(*synth, clip, nullptr, BEND_RANGE_MAIN, 12);
		// Its last clip gone: its set goes back to the track, as a clip's deletion puts it
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::hold_params(*synth, nullptr, &clip->paramManager, true);
		}
		expect(recorded(*song, track_of(*song, *synth), "bendRange")).to_equal(std::string{"12"});
		expect(clipless_range(*song, *synth, BEND_RANGE_MAIN)).to_equal(12);
		const std::string text = saved(*song);
		deluge::test::make_current(nullptr);
		expect(text).to_contain(std::string{R"("bendRange": 12)"});
		expect(text).not_().to_contain(std::string{R"("bendRange": 7)"});
	});

	it("reads a clipless track's unset range as what it plays, the device's default at its set's making", _ {
		const uint8_t saved_default = FlashStorage::defaultBendRange[BEND_RANGE_MAIN];
		FlashStorage::defaultBendRange[BEND_RANGE_MAIN] = 12;
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		const SettingAddress track = track_of(*song, *synth);
		const deluge::ui::scenes::bind::ModelReader reader{song->project, track,
		                                                   deluge::ports::host_ports()};
		expect(reader.read("bendRange")).to_equal(std::optional<int32_t>{clipless_range(*song, *synth, BEND_RANGE_MAIN) >= 0
		                                                                     ? clipless_range(*song, *synth, BEND_RANGE_MAIN)
		                                                                     : 12});
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_MAIN, 5);
		expect(reader.read("bendRange")).to_equal(std::optional<int32_t>{5});
		FlashStorage::defaultBendRange[BEND_RANGE_MAIN] = saved_default;
		deluge::test::make_current(nullptr);
	});

	it("records the other range a set made for one range takes, so the record reads what plays", _ {
		const uint8_t saved_default = FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL];
		FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL] = 20;
		Song* song = deluge::ui::scenes::spec::load_song(clipless_synth_xml());
		deluge::test::make_current(song);
		SoundInstrument* synth = synth_of(*song);
		const SettingAddress track = track_of(*song, *synth);
		expect(clipless_range(*song, *synth, BEND_RANGE_FINGER_LEVEL)).to_equal(-1); // no set yet
		deluge::edits::bendRangeFor(*synth, nullptr, nullptr, BEND_RANGE_MAIN, 12);
		expect(clipless_range(*song, *synth, BEND_RANGE_FINGER_LEVEL)).to_equal(20);
		expect(recorded(*song, track, "bendRangeMPE")).to_equal(std::string{"20"});
		expect(projected(*song, track, "bendRangeMPE")).to_equal(std::string{"20"});
		FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL] = saved_default;
		deluge::test::make_current(nullptr);
	});

	it("records no track range for a kit, which bends by its rows", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_kit_song();
		deluge::test::make_current(f.song);
		deluge::edits::bendRangeFor(*f.instrument, nullptr, nullptr, BEND_RANGE_MAIN, 5);
		expect(f.instrument->doc()->bend_range).to_equal(std::optional<int32_t>{});
		deluge::test::make_current(nullptr);
	});

	// The set a pitch-bend write makes goes with that write's undo; a range the menu set on it after the write is no
	// part of the write, so the set stays, as `main`'s never drops it, and the save keeps the range.
	it("keeps a bend range set after the write that made the expression set when an undo takes the write back", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
		deluge::test::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		const deluge::ui::scenes::bind::LaneOwner owner = deluge::ports::automation_facts().owner_of(
		    deluge::project::ClipAddress{.clip_id = f.clip->id()}, false);
		const deluge::project::ParamAddress bend = deluge::project::ParamAddress::of(
		    owner.owner, {deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}}, owner.clip_id);
		expect(deluge::edits::make_expression_set(*f.song, bend)).to_equal(true);
		deluge::edits::bendRangeFor(*f.instrument, f.clip, nullptr, BEND_RANGE_MAIN, 24);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(f.clip->paramManager.getExpressionParamSet()).not_().to_be_null();
		expect(f.clip->docClip_->values.bend_range).to_equal(std::optional<int32_t>{24});
		const std::string text = saved(*f.song);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		deluge::test::make_current(nullptr);
		expect(text).to_contain(std::string{R"("bendRange": 24)"});
	});

	// An undo with the range untouched still takes the set back, so no empty set is left behind.
	it("drops the expression set an undo takes back when no range was set on it", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
		deluge::test::make_current(f.song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		const deluge::ui::scenes::bind::LaneOwner owner = deluge::ports::automation_facts().owner_of(
		    deluge::project::ClipAddress{.clip_id = f.clip->id()}, false);
		const deluge::project::ParamAddress bend = deluge::project::ParamAddress::of(
		    owner.owner, {deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}}, owner.clip_id);
		expect(deluge::edits::make_expression_set(*f.song, bend)).to_equal(true);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(f.clip->paramManager.getExpressionParamSet()).to_be_null();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
		deluge::test::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(bend_range_model)
