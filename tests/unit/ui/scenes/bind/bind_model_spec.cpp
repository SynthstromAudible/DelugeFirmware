#include "plugin/types/setting.h"
#include "project/clip_address.h"
#include "project/setting_group.h"
#include "project/unrecorded.h"
#include "support/model_fixture.h"
#include "ui/scenes/bind/dispatch.h"
#include "ui/scenes/bind/setting_context.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/services/setting_names.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

import deluge.serialization.value;

using namespace deluge::ui::scenes::bind;
using deluge::plugin::SettingContext;
using deluge::project::SettingAddress;
using deluge::project::SettingGroupId;
using deluge::serialization::Value;
using namespace deluge::ui::scenes::bind::test;

namespace {

using Instrument = SettingContext::Instrument;

Target model(SettingGroupId group, std::string_view path) {
	return {.kind = Target::Kind::MODEL, .path = path, .group = group};
}

/// The menu value the record at @p address holds for @p path, as the row converts it.
int32_t record_menu(ModelFixture& fixture, const SettingAddress& address, std::string_view path) {
	const deluge::plugin::SettingInfo& row =
	    *deluge::plugin::find_setting(deluge::project::table_of(address.group), path);
	const auto text = deluge::project::read_setting(fixture.song, address, path);
	return deluge::plugin::to_menu(row, deluge::plugin::stored_value(row, text->str()).value_or(-999));
}

/// Whether @p target's row shows at @p where.
bool applies(ModelFixture& fixture, const Target& target, const Addresses& where) {
	const auto shown = view(target, &fixture.song, where, fixture.ports());
	return shown.has_value() && shown->applies;
}

} // namespace

// clang-format off
describe bind_model("a model target", ${
	it("reads each group's record through its row, from the owner the addresses name", _ {
		ModelFixture f;
		struct Case {
			SettingAddress address;
			std::string_view path;
			Value value;
			Addresses where;
		};
		const Case cases[] = {
		    {{SettingGroupId::SONG, deluge::project::SongAddress{}}, "reverb/roomSize", Value::make_integer(1073741824), {}},
		    {{SettingGroupId::INSTRUMENT_DEVICE, kCvTrack}, "cv2Source", Value::make_integer(3),
		     {.track = kCvTrack, .instrument = Instrument::Cv}},
		    {{SettingGroupId::CLIP_VALUES, kMidiClip}, "midiPGM", Value::make_integer(17),
		     {.clip = kMidiClip, .track = kMidiTrack, .instrument = Instrument::Midi}},
		    {{SettingGroupId::AUDIO_CLIP, kAudioClip}, "reversed", Value::make_integer(1),
		     {.clip = kAudioClip, .track = kAudioTrack, .instrument = Instrument::Audio}},
		    {{SettingGroupId::NOTE_ROW, kSoundRow}, "bendRange", Value::make_integer(5),
		     {.clip = kKitClip, .note_row = kSoundRow, .instrument = Instrument::Kit}},
		    {{SettingGroupId::CLIP_ARP, kSynthClip}, "arpeggiator/numOctaves", Value::make_integer(3),
		     {.clip = kSynthClip, .instrument = Instrument::Synth}},
		};
		for (const Case& c : cases) {
			expect(deluge::project::write_setting(f.song, c.address, c.path, c.value, deluge::project::kUnrecorded)).to_be_true();
			const auto shown = view(model(c.address.group, c.path), &f.song, c.where, f.ports());
			expect(std::string{c.path} + "=" + (shown ? std::to_string(shown->value) : "none"))
			    .to_equal(std::string{c.path} + "=" + std::to_string(record_menu(f, c.address, c.path)));
		}
	});

	it("reads a kit lane's arp, not its kit clip's, when the addresses name the lane", _ {
		ModelFixture f;
		const auto octaves = [&](const SettingAddress& address, int64_t n) {
			expect(deluge::project::write_setting(f.song, address, "arpeggiator/numOctaves", Value::make_integer(n), deluge::project::kUnrecorded))
			    .to_be_true();
		};
		octaves({SettingGroupId::CLIP_ARP, kKitClip}, 2);
		octaves({SettingGroupId::LANE_ARP, kSoundLane}, 4);
		const Target arp = model(SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves");
		const auto on_lane =
		    view(arp, &f.song, {.clip = kKitClip, .lane = kSoundLane, .instrument = Instrument::Kit}, f.ports());
		const auto on_kit = view(arp, &f.song, {.clip = kKitClip, .instrument = Instrument::Kit}, f.ports());
		expect(on_lane.has_value()).to_be_true();
		expect(on_kit.has_value()).to_be_true();
		expect(on_lane->value).to_equal(record_menu(f, {SettingGroupId::LANE_ARP, kSoundLane}, "arpeggiator/numOctaves"));
		expect(on_kit->value).to_equal(record_menu(f, {SettingGroupId::CLIP_ARP, kKitClip}, "arpeggiator/numOctaves"));
		expect(on_lane->value).not_().to_equal(on_kit->value);
	});

	it("shows the device's default bend range for a bend a clip or kit row does not hold", _ {
		ModelFixture f;
		const Addresses midi{.clip = kMidiClip, .track = kMidiTrack, .instrument = Instrument::Midi};
		const auto shown = [&](SettingGroupId group, std::string_view path, const Addresses& where) {
			const auto v = view(model(group, path), &f.song, where, f.ports());
			return v ? v->value : -1;
		};
		expect(shown(SettingGroupId::CLIP_VALUES, "bendRange", midi)).to_equal(kDeviceBendRange);
		expect(shown(SettingGroupId::CLIP_VALUES, "bendRangeMPE", midi)).to_equal(kDeviceBendRangeMpe);
		const Addresses row{.clip = kKitClip, .note_row = kSoundRow, .instrument = Instrument::Kit};
		expect(shown(SettingGroupId::NOTE_ROW, "bendRange", row)).to_equal(kDeviceBendRange); // a drum's starts at main
		expect(deluge::project::write_setting(f.song, {SettingGroupId::CLIP_VALUES, kMidiClip}, "bendRange",
		                                      Value::make_integer(12), deluge::project::kUnrecorded))
		    .to_be_true();
		expect(shown(SettingGroupId::CLIP_VALUES, "bendRange", midi)).to_equal(12);
	});

	it("shows a choice its record holds no word for as the row's default, and lets it be chosen again", _ {
		ModelFixture f;
		(*f.song.output_structure.write(kMidiTrack.output_id, deluge::project::kUnrecorded)).device.write().output_mpe_y = 2; // a file's CC 2
		const Addresses midi{.track = kMidiTrack, .instrument = Instrument::Midi};
		const Target y = model(SettingGroupId::INSTRUMENT_DEVICE, "outputMpeY");
		const auto shown = view(y, &f.song, midi, f.ports());
		expect(shown.has_value()).to_be_true();
		expect(shown->value).to_equal(0); // CC 74, as legacy shows any CC other than 1
		const auto request = request_for(y, &f.song, midi, f.ports(), 1);
		expect(request.has_value()).to_be_true();
		expect(request->menu_value).to_equal(1);
	});

	it("applies a row as its conditions say in the owner's context", _ {
		ModelFixture f;
		const Target cv2 = model(SettingGroupId::INSTRUMENT_DEVICE, "cv2Source");
		expect(applies(f, cv2, {.track = kCvTrack, .instrument = Instrument::Cv})).to_be_true();
		expect(applies(f, cv2, {.track = kMidiTrack, .instrument = Instrument::Midi})).to_be_false();
		expect(applies(f, model(SettingGroupId::CLIP, "sequenceDirection"),
		               {.clip = kKitClip, .instrument = Instrument::Kit}))
		    .to_be_true();
	});

	it("names a song row through the song group's table", _ {
		ModelFixture f;
		std::array<ChoiceName, 32> out{};
		const size_t count = choice_names(model(SettingGroupId::SONG, "reverb/model"), &f.song, {}, f.ports(), out);
		const auto* names = deluge::ui::scenes::services::setting_names(SettingGroupId::SONG, "reverb/model",
		                                                SettingContext{.owner = SettingContext::Owner::Song});
		expect(names).not_().to_be_null();
		expect(count).to_equal(names->choices.size());
		for (size_t i = 0; i < count; ++i) {
			expect(out[i].name).to_equal(names->choices[i]);
		}
	});

	it("builds a coherent context for every owner", _ {
		ModelFixture f;
		const std::vector<std::pair<SettingAddress, Instrument>> owners{
		    {{SettingGroupId::SONG, deluge::project::SongAddress{}}, Instrument::None},
		    {{SettingGroupId::INSTRUMENT_DEVICE, kMidiTrack}, Instrument::Midi},
		    {{SettingGroupId::AUDIO_INPUT, kAudioTrack}, Instrument::Audio},
		    {{SettingGroupId::CLIP_VALUES, kMidiClip}, Instrument::Midi},
		    {{SettingGroupId::AUDIO_CLIP, kAudioClip}, Instrument::Audio},
		    {{SettingGroupId::CLIP_ARP, kKitClip}, Instrument::Kit},
		    {{SettingGroupId::LANE_ARP, kSoundLane}, Instrument::Kit},
		    {{SettingGroupId::LANE_ARP, kMidiLane}, Instrument::Kit},
		    {{SettingGroupId::LANE_ARP, kGateLane}, Instrument::Kit},
		    {{SettingGroupId::NOTE_ROW, kSoundRow}, Instrument::Kit},
		};
		for (const auto& [address, instrument] : owners) {
			expect(deluge::plugin::context_is_coherent(setting_context(f.song, address, instrument, f.host.audio)))
			    .to_be_true();
		}
		expect(setting_context(f.song, {SettingGroupId::LANE_ARP, kGateLane}, Instrument::Kit, f.host.audio).instrument)
		    .to_equal(Instrument::GateDrum);
	});

	it("reads an audio clip's own row for a sound setting an audio clip also has", _ {
		ModelFixture f;
		expect(deluge::project::write_setting(f.song, {SettingGroupId::AUDIO_CLIP, kAudioClip}, "priority",
		                                      Value::make_text("2"), deluge::project::kUnrecorded))
		    .to_be_true();
		const Target priority{.kind = Target::Kind::SOUND, .path = "voicePriority", .audio_clip_path = "priority"};
		const auto shown = view(priority, &f.song,
		                        {.clip = kAudioClip, .track = kAudioTrack, .instrument = Instrument::Audio}, f.ports());
		expect(shown.has_value()).to_be_true();
		expect(shown->value).to_equal(2);
		std::array<ChoiceName, 32> out{};
		const size_t count = choice_names(
		    priority, &f.song, {.clip = kAudioClip, .track = kAudioTrack, .instrument = Instrument::Audio}, f.ports(), out);
		const auto* names = deluge::ui::scenes::services::setting_names(SettingGroupId::AUDIO_CLIP, "priority",
		                                                SettingContext{.owner = SettingContext::Owner::Clip,
		                                                               .instrument = Instrument::Audio});
		expect(names).not_().to_be_null();
		expect(count).to_equal(names->choices.size());
	});

	it("shows a twin page only on its own kind of root: a kit lane, or every other", _ {
		ModelFixture f;
		Target on_lane = model(SettingGroupId::CLIP_ARP, "arpeggiator/noteMode");
		on_lane.shown_on = Target::ShownOn::ON_LANE;
		Target off_lane = on_lane;
		off_lane.shown_on = Target::ShownOn::OFF_LANE;
		const Addresses lane{.clip = kKitClip, .lane = kSoundLane, .instrument = Instrument::Kit};
		const Addresses clip{.clip = kSynthClip, .instrument = Instrument::Synth};
		expect(view(on_lane, &f.song, lane, f.ports()).has_value()).to_be_true();
		expect(view(on_lane, &f.song, clip, f.ports()).has_value()).to_be_false();
		expect(view(off_lane, &f.song, clip, f.ports()).has_value()).to_be_true();
		expect(view(off_lane, &f.song, lane, f.ports()).has_value()).to_be_false();
		expect(request_for(on_lane, &f.song, clip, f.ports(), 0).has_value()).to_be_false();
	});

	it("resolves nothing for an owner the song does not hold", _ {
		ModelFixture f;
		const auto shown = view(model(SettingGroupId::CLIP_VALUES, "midiPGM"), &f.song,
		                        {.clip = deluge::project::ClipAddress{999}, .instrument = Instrument::Midi}, f.ports());
		expect(shown.has_value()).to_be_false();
	});
});

CPPSPEC_SPEC(bind_model)
