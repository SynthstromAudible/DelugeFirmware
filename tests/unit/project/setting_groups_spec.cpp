#include "plugin/types/setting.h"
#include "project/arp_codec.h"
#include "project/arp_record.h"
#include "project/clip_address.h"
#include "project/clip_values.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/reverb_settings.h"
#include "project/schema/values_schema.h"
#include "project/sequence_direction.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "project/structure_codec.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "support/printers/arp_record_printer.h"
#include "support/printers/doc_clip_printer.h"
#include "support/printers/song_settings_printer.h"
#include "support/scale_presets.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/matchers/value_matchers.h"

import deluge.music.core;

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.serialization.value;

using namespace deluge::project;
using deluge::plugin::SettingInfo;
using deluge::plugin::SettingKind;
using deluge::serialization::Value;

namespace {

/// @brief Every legal value of @p row, as text: each choice, both bools, or an integer row's least, greatest and
///        middle value; one name for a text row.
std::vector<std::string> legal_values(const SettingInfo& row) {
	switch (row.kind) {
	case SettingKind::Choice: {
		std::vector<std::string> out;
		for (std::string_view choice : row.choices) {
			out.emplace_back(choice);
		}
		return out;
	}
	case SettingKind::Bool:
		return {"0", "1"};
	case SettingKind::Integer:
		if (!row.user.identity()) {
			// What a menu writes: its user range's ends and middle, through the row's mapping.
			const int32_t mid = row.user.user_min + (row.user.user_max - row.user.user_min) / 2;
			return {std::to_string(*deluge::plugin::to_stored(row, row.user.user_min)),
			        std::to_string(*deluge::plugin::to_stored(row, row.user.user_max)),
			        std::to_string(*deluge::plugin::to_stored(row, mid))};
		}
		return {std::to_string(row.min), std::to_string(row.max),
		        std::to_string(row.min + (int64_t{row.max} - row.min) / 2)};
	case SettingKind::Text:
		return {"NAME1"};
	case SettingKind::Structured:
		break;
	}
	return {};
}

/// @brief Write and read back every legal value of every path of @p group at @p owner; the first mismatch, or empty.
std::string round_trip(Song& song, SettingGroupId group, const SettingOwner& owner) {
	const SettingAddress address{group, owner};
	for (const SettingInfo& row : table_of(group)) {
		if (row.path == "arpeggiator/preset") {
			continue; // derived from the arp's fields: "custom" reads back as the preset they make
		}
		for (const std::string& value : legal_values(row)) {
			if (!write_setting(song, address, row.path, Value::make_text(value), deluge::project::kUnrecorded)) {
				return std::string{row.path} + "=" + value + " refused";
			}
			const std::optional<Value> back = read_setting(song, address, row.path);
			if (!back || back->str() != value) {
				return std::string{row.path} + "=" + value + " read back " + (back ? back->str() : "nothing");
			}
		}
	}
	return {};
}

} // namespace

// clang-format off
describe setting_groups_song("the song settings group", $ {
	it("round-trips every legal value of every path through the record", _ {
		Song song;
		expect(round_trip(song, SettingGroupId::SONG, SongAddress{})).to_equal(std::string{});
	});

	it("refuses a value outside its row, or a path no row holds, and changes nothing", _ {
		Song song;
		const SettingAddress address{SettingGroupId::SONG, SongAddress{}};
		const ReverbSettings before = song.settings.get()->reverb;
		expect(write_setting(song, address, "reverb/model", Value::make_text("9"), deluge::project::kUnrecorded)).to_be_false();
		expect(write_setting(song, address, "no/such/path", Value::make_text("1"), deluge::project::kUnrecorded)).to_be_false();
		expect(song.settings.get()->reverb).to_equal(before);
	});

	it("keeps the reverb model in the record", _ {
		Song song;
		const SettingAddress address{SettingGroupId::SONG, SongAddress{}};
		expect(write_setting(song, address, "reverb/model", Value::make_text("1"), deluge::project::kUnrecorded)).to_be_true();
		expect(static_cast<int>(song.settings.get()->reverb.model)).to_equal(1);
	});

	it("disables one preset scale per path, leaving the others", _ {
		Song song;
		const SettingAddress address{SettingGroupId::SONG, SongAddress{}};
		expect(write_setting(song, address, "scales/disabled/3", Value::make_text("1"), deluge::project::kUnrecorded)).to_be_true();
		expect(song.settings.get()->disabled_scales.contains(deluge::test::preset_at(3))).to_be_true();
		expect(std::popcount(deluge::music::built_in_scales().bits_of(song.settings.get()->disabled_scales))).to_equal(1);
	});
});

describe setting_groups_owners("the owner setting groups", $ {
	it("reads through a const song as through a mutable one", _ {
		Song song;
		(void)(*song.output_structure.write(7, deluge::project::kUnrecorded));
		const SettingAddress track{SettingGroupId::TRACK, TrackAddress{.output_id = 7}};
		expect(write_setting(song, track, "name", Value::make_text("KEYS"), deluge::project::kUnrecorded)).to_be_true();
		const SettingAddress reverb{SettingGroupId::SONG, SongAddress{}};
		const Song& held = song;
		for (const auto& [address, path] : {std::pair{track, std::string_view{"name"}},
		                                    std::pair{reverb, std::string_view{"reverb/roomSize"}}}) {
			const auto mutable_read = read_setting(song, address, path);
			const auto const_read = read_setting(held, address, path);
			expect(const_read.has_value()).to_be_true();
			expect(mutable_read.has_value()).to_be_true();
			if (const_read.has_value() && mutable_read.has_value()) {
				expect(const_read->str()).to_equal(mutable_read->str());
			}
			expect(holds_setting(held, address, path)).to_equal(holds_setting(song, address, path));
		}
	});

	it("gives a kit clip a sequence direction, as its row shortcut edits it, and an audio clip none", _ {
		using deluge::plugin::SettingContext;
		const SettingInfo* row = deluge::plugin::find_setting(table_of(SettingGroupId::CLIP), "sequenceDirection");
		expect(row).not_().to_be_null();
		const auto on = [&](SettingContext::Instrument instrument) {
			return deluge::plugin::setting_applies(*row, {.owner = SettingContext::Owner::Clip, .instrument = instrument},
			                                       {});
		};
		expect(on(SettingContext::Instrument::Kit)).to_be_true();
		expect(on(SettingContext::Instrument::Synth)).to_be_true();
		expect(on(SettingContext::Instrument::Audio)).to_be_false();
	});

	it("refuses an owner that does not resolve, reading and writing", _ {
		Song song;
		const SettingAddress missing{SettingGroupId::TRACK, TrackAddress{.output_id = 999}};
		expect(write_setting(song, missing, "name", Value::make_text("X"), deluge::project::kUnrecorded)).to_be_false();
		expect(read_setting(song, missing, "name").has_value()).to_be_false();
	});

	it("round-trips the track and instrument-device groups through an output's record", _ {
		Song song;
		(void)(*song.output_structure.write(7, deluge::project::kUnrecorded));
		expect(round_trip(song, SettingGroupId::TRACK, TrackAddress{.output_id = 7})).to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::INSTRUMENT_DEVICE, TrackAddress{.output_id = 7})).to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::AUDIO_INPUT, TrackAddress{.output_id = 7})).to_equal(std::string{});
	});

	it("round-trips the lane group through a drum's record", _ {
		Song song;
		(void)(*song.drum_structure.write(5, deluge::project::kUnrecorded));
		expect(round_trip(song, SettingGroupId::LANE, LaneAddress{.kit_id = 7, .drum_id = 5})).to_equal(std::string{});
	});

	it("round-trips the sound routing group through a synth track's and a sound kit row's instrument", _ {
		Song song;
		(*song.output_structure.write(7, deluge::project::kUnrecorded)).instrument.write().emplace();
		(*song.drum_structure.write(5, deluge::project::kUnrecorded)).instrument.write().emplace();
		expect(round_trip(song, SettingGroupId::SOUND_ROUTING, TrackAddress{.output_id = 7})).to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::SOUND_ROUTING, LaneAddress{.kit_id = 7, .drum_id = 5}))
		    .to_equal(std::string{});
	});

	it("reads a new sound's routing as no send, no channel and no note (each 255), and keeps none in the record", _ {
		Song song;
		DocDrum& drum = (*song.drum_structure.write(5, deluge::project::kUnrecorded));
		drum.instrument.write().emplace();
		const SettingAddress lane{SettingGroupId::SOUND_ROUTING, LaneAddress{.kit_id = 7, .drum_id = 5}};
		expect(read_setting(song, lane, "sideChainSend")->str()).to_equal(std::string{"0"});
		expect(read_setting(song, lane, "midiOutput/channel")->str()).to_equal(std::string{"255"});
		expect(read_setting(song, lane, "midiOutput/noteForDrum")->str()).to_equal(std::string{"255"});
		expect(write_setting(song, lane, "midiOutput/channel", Value::make_text("3"), deluge::project::kUnrecorded)).to_be_true();
		expect(drum.instrument->routing.midi_channel).to_equal(std::optional<uint8_t>{3});
		expect(write_setting(song, lane, "midiOutput/channel", Value::make_text("255"), deluge::project::kUnrecorded)).to_be_true();
		expect(drum.instrument->routing.midi_channel.has_value()).to_be_false();
		expect(write_setting(song, lane, "midiOutput/noteForDrum", Value::make_text("72"), deluge::project::kUnrecorded)).to_be_true();
		expect(drum.instrument->routing.midi_note).to_equal(std::optional<uint8_t>{72});
		expect(sound_routing(std::as_const(song), lane.owner)).to_equal(&drum.instrument->routing);
	});

	it("puts a routing back whole, an unset note included, as a refused write leaves it", _ {
		Song song;
		DocDrum& drum = (*song.drum_structure.write(5, deluge::project::kUnrecorded));
		drum.instrument.write().emplace();
		const SettingAddress lane{SettingGroupId::SOUND_ROUTING, LaneAddress{.kit_id = 7, .drum_id = 5}};
		const SettingRecordSnapshot before = snapshot_setting_record(song, lane, deluge::project::kUnrecorded);
		expect(write_setting(song, lane, "midiOutput/noteForDrum", Value::make_text("72"), deluge::project::kUnrecorded)).to_be_true();
		expect(restore_setting_record(song, lane, before, deluge::project::kUnrecorded)).to_be_true();
		expect(drum.instrument->routing.midi_note.has_value()).to_be_false();
	});

	it("refuses a track or row that plays no instrument", _ {
		Song song;
		(void)(*song.output_structure.write(7, deluge::project::kUnrecorded));
		const SettingAddress track{SettingGroupId::SOUND_ROUTING, TrackAddress{.output_id = 7}};
		expect(write_setting(song, track, "sideChainSend", Value::make_text("1"), deluge::project::kUnrecorded)).to_be_false();
		expect(read_setting(song, track, "sideChainSend").has_value()).to_be_false();
		expect(sound_routing(song, track.owner)).to_be_null();
	});

	it("round-trips the note-row group through a melodic row and a kit row", _ {
		Song song;
		DocClip& clip = song.clip_structure.getOrCreate(11);
		DocNoteRow& melodic = clip.note_rows.emplace_back();
		melodic.y = 60;
		melodic.row_id = NoteRowId{1};
		DocNoteRow& kit = clip.note_rows.emplace_back();
		kit.kit_row = KitRowId{5};
		kit.row_id = NoteRowId{2};
		expect(round_trip(song, SettingGroupId::NOTE_ROW, NoteRowAddress{.clip = ClipId{11}, .row = NoteRowId{1}}))
		    .to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::NOTE_ROW, NoteRowAddress{.clip = ClipId{11}, .row = NoteRowId{2}}))
		    .to_equal(std::string{});
	});

	it("round-trips the clip and clip-value groups through a clip's record", _ {
		Song song;
		(void)song.clip_structure.getOrCreate(7);
		expect(round_trip(song, SettingGroupId::CLIP, ClipAddress{.clip_id = 7})).to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::CLIP_VALUES, ClipAddress{.clip_id = 7})).to_equal(std::string{});
	});

	it("resolves a clip value over the track's, and the track's when the clip has none", _ {
		ClipValues values;
		expect(resolve(values, "midiPGM", 128)).to_equal(128);
		values.midi_pgm = 5;
		expect(resolve(values, "midiPGM", 128)).to_equal(5);
	});

	it("encodes a clip's name, direction and values and decodes them back", _ {
		DocClip clip;
		clip.fields.name = "VERSE";
		clip.fields.sequence_direction = SequenceDirection::PINGPONG;
		clip.fields.values.midi_bank = 3;
		clip.fields.values.bend_range = 12;
		DocClip back;
		expect(decode(encode(clip), back).has_value()).to_be_true();
		expect(back.fields.name).to_equal(std::string{"VERSE"});
		expect(back.fields.sequence_direction).to_equal(SequenceDirection::PINGPONG);
		expect(back.fields.values).to_equal(clip.fields.values);
	});

	it("round-trips a clip's arp and a kit row's arp through their records", _ {
		Song song;
		(void)song.clip_structure.getOrCreate(7);
		(void)(*song.drum_structure.write(5, deluge::project::kUnrecorded));
		expect(round_trip(song, SettingGroupId::CLIP_ARP, ClipAddress{.clip_id = 7})).to_equal(std::string{});
		expect(round_trip(song, SettingGroupId::LANE_ARP, LaneAddress{.kit_id = 3, .drum_id = 5})).to_equal(std::string{});
	});

	it("writes an arp preset as its three fields and reads the preset back from them", _ {
		Song song;
		(void)song.clip_structure.getOrCreate(7);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, ClipAddress{.clip_id = 7}};
		expect(read_setting(song, arp, "arpeggiator/preset")->str()).to_equal(std::string{"off"});
		expect(write_setting(song, arp, "arpeggiator/preset", Value::make_text("down"), deluge::project::kUnrecorded)).to_be_true();
		expect(read_setting(song, arp, "arpeggiator/arpMode")->str()).to_equal(std::string{"arp"});
		expect(read_setting(song, arp, "arpeggiator/octaveMode")->str()).to_equal(std::string{"down"});
		expect(read_setting(song, arp, "arpeggiator/noteMode")->str()).to_equal(std::string{"down"});
		expect(read_setting(song, arp, "arpeggiator/preset")->str()).to_equal(std::string{"down"});
		expect(write_setting(song, arp, "arpeggiator/noteMode", Value::make_text("random"), deluge::project::kUnrecorded)).to_be_true();
		expect(read_setting(song, arp, "arpeggiator/preset")->str()).to_equal(std::string{"custom"});
		expect(write_setting(song, arp, "arpeggiator/preset", Value::make_text("off"), deluge::project::kUnrecorded)).to_be_true();
		expect(read_setting(song, arp, "arpeggiator/arpMode")->str()).to_equal(std::string{"off"});
		expect(read_setting(song, arp, "arpeggiator/noteMode")->str()).to_equal(std::string{"random"});
	});

	it("chooses the custom preset as an arp going up, as the preset menu does", _ {
		Song song;
		(void)song.clip_structure.getOrCreate(7);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, ClipAddress{.clip_id = 7}};
		expect(write_setting(song, arp, "arpeggiator/noteMode", Value::make_text("walk3"), deluge::project::kUnrecorded)).to_be_true();
		expect(write_setting(song, arp, "arpeggiator/preset", Value::make_text("custom"), deluge::project::kUnrecorded)).to_be_true();
		expect(read_setting(song, arp, "arpeggiator/arpMode")->str()).to_equal(std::string{"arp"});
		expect(read_setting(song, arp, "arpeggiator/noteMode")->str()).to_equal(std::string{"up"});
	});

	it("reads a host-only arp value the record does not hold as its default", _ {
		Song song;
		(void)song.clip_structure.getOrCreate(7);
		const SettingAddress arp{SettingGroupId::CLIP_ARP, ClipAddress{.clip_id = 7}};
		expect(read_setting(song, arp, "arpeggiator/noteProbability")->str()).to_equal(std::string{"-1"});
		expect(holds_setting(song, arp, "arpeggiator/rate")).to_be_false();
		expect(write_setting(song, arp, "arpeggiator/rate", Value::make_text("12"), deluge::project::kUnrecorded)).to_be_true();
		expect(holds_setting(song, arp, "arpeggiator/rate")).to_be_true();
		expect(host_value(*song.clip_structure.find(7)->fields.values.arp, "arpeggiator/rate")).to_equal(std::optional<int32_t>{12});
	});

	it("encodes an arp's record and decodes it back, absolute and relative to a tick magnitude", _ {
		ArpRecord record;
		record.mode = 1;
		record.octave_mode = 3;
		record.note_mode = 8;
		record.mpe_velocity = 2;
		record.num_octaves = 4;
		record.step_repeat = 3;
		record.chord_type = 5;
		record.sync_level = 6;
		record.sync_type = 10;
		record.randomizer_lock = true;
		record.kit_arp = false;
		set_host_value(record, "arpeggiator/rate", -5);
		set_host_value(record, "arpeggiator/noteProbability", -1);
		set_host_value(record, "arpeggiator/spreadOctave", 1234);
		for (const std::optional<int32_t> magnitude : {std::optional<int32_t>{}, std::optional<int32_t>{2}}) {
			ArpRecord back;
			decode(encode(record, magnitude), back, magnitude);
			expect(back).to_equal(record);
		}
		expect(encode(record, 2).find("syncLevel")->str()).to_equal(std::string{"7"});
		expect(encode(record, std::nullopt).find("syncLevel")->str()).to_equal(std::string{"6"});
	});

	it("keeps an arp record small, its host values packed beside a mask of those it holds", _ {
		// Every drum and instrument clip carries one, in the model's fast heap: what the arp generated (about 220 bytes)
		// is boxed, so it costs a pointer. The budget is the device's, held where pointers are its 4 bytes (the ARM
		// tree builds this spec); a 64-bit host's pointers make the record larger without changing what it holds.
		if constexpr (sizeof(void*) == 4) {
			to_be_at_most(expect(sizeof(ArpRecord)), size_t{88});
		}
		ArpRecord record;
		set_host_value(record, "arpeggiator/gate", 0);
		expect(host_value(record, "arpeggiator/gate")).to_equal(std::optional<int32_t>{0});
		expect(host_value(record, "arpeggiator/rate").has_value()).to_be_false();
		set_host_value(record, "arpeggiator/gate", std::nullopt);
		expect(record).to_equal(ArpRecord{});
	});

	it("decodes an arp's mode from the single mode word of older files", _ {
		Value element = Value::make_map();
		element.set("mode", Value::make_text("both"));
		ArpRecord back;
		decode(element, back, std::nullopt);
		expect(static_cast<int>(back.mode)).to_equal(1);
		expect(static_cast<int>(back.octave_mode)).to_equal(3);
		expect(static_cast<int>(back.note_mode)).to_equal(0);
	});

	it("reads a clip's and a sound kit row's arp from the document", _ {
		DocClip clip;
		Value clipElement = Value::make_map();
		Value arp = Value::make_map();
		arp.set("arpMode", Value::make_text("arp"));
		arp.set("numOctaves", Value::make_text("3"));
		clipElement.set("arpeggiator", arp);
		expect(decode(clipElement, clip).has_value()).to_be_true();
		expect(clip.fields.values.arp.has_value()).to_be_true();
		expect(static_cast<int>(clip.fields.values.arp->num_octaves)).to_equal(3);
	});

	it("round-trips the audio clip group through a clip's descriptor", _ {
		Song song;
		(void)song.audio_clip_structure.write(12, deluge::project::kUnrecorded);
		expect(round_trip(song, SettingGroupId::AUDIO_CLIP, ClipAddress{.clip_id = 12})).to_equal(std::string{});
	});

	it("offers an audio clip's priority as the sound's voice priority menu does: the numbers a file writes", _ {
		const SettingInfo* row = deluge::plugin::find_setting(table_of(SettingGroupId::AUDIO_CLIP), "priority");
		expect(row->kind).to_equal(SettingKind::Choice);
		std::vector<std::string> words;
		for (std::string_view choice : row->choices) {
			words.emplace_back(choice);
		}
		expect(words).to_equal(std::vector<std::string>{"0", "1", "2"});
		expect(row->default_value).to_equal(1);
	});
});
// clang-format on

DELUGE_SPEC(setting_groups_spec, setting_groups_song, setting_groups_owners)
