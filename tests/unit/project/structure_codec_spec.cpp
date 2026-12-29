#include "codec_support.h"
#include "instrument_test_plugins.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "plugin/state_handle.h"
#include "plugin/types/interpolation_mode.h"
#include "plugin/types/voice_priority.h"
#include "project/codec.h"
#include "project/cv_mode.h"
#include "project/doc_audio_clip.h"
#include "project/doc_clip.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/drum_type.h"
#include "project/launch_style.h"
#include "project/midi_channels.h"
#include "project/parts.h"
#include "project/sequence_direction.h"
#include "project/structure_codec.h"
#include "project/topology/ids.h"
#include "serialization/parse_xml.h"
#include "support/printers/doc_clip_printer.h"
#include "support/printers/doc_output_printer.h"
#include "support/printers/project_result_printer.h"

#include <cstdint>
#include <utility>

#include <cppspec.hpp>

import deluge.serialization.version;
import deluge.serialization.value;

using namespace deluge::project;
using deluge::project::test::both_shapes;
using deluge::serialization::Value;
namespace sv = deluge::serialization::version;

// clang-format off
describe structure_codec("the structure records", ${
	it("round-trips a clip and reads its legacy length and clamps", _ {
		DocClip c{.fields = {.loop_length = 384, .colour_offset = -12, .launch_style = LaunchStyle::FILL, .section = 4}};
		DocClip back;
		expect(decode(encode(c), back)).to_have_value();
		expect(back).to_equal(c);
		both_shapes(R"(<song trackLength="0" section="40" colourOffset="3"/>)",
		            R"({"song": {"trackLength": 0, "section": 40, "colourOffset": 3}})", [&](const Value& clip) {
			DocClip read;
			(void)decode(clip, read);
			expect(read.fields.loop_length).to_equal(1);
			expect(static_cast<int>(read.fields.section)).to_equal(23);
			expect(static_cast<int>(read.fields.colour_offset)).to_equal(3);
		});
	});

	it("round-trips a note row and keeps rows in rising y", _ {
		DocNoteRow r{.y = 60, .loop_length_if_independent = 96, .colour_offset = 0,
		             .sequence_direction = SequenceDirection::PINGPONG, .muted = true};
		DocNoteRow back{.sequence_direction = SequenceDirection::OBEY_PARENT};
		int32_t minY = -32768;
		expect(decode(encode(r, false), back, minY, DecodeContext{})).to_have_value();
		expect(back).to_equal(r);
		expect(minY).to_equal(61);
		both_shapes(R"(<song y="10"/>)", R"({"song": {"y": 10}})", [&](const Value& row) {
			DocNoteRow read;
			int32_t floor = 20;
			(void)decode(row, read, floor, DecodeContext{});
			expect(static_cast<int>(read.y)).to_equal(20);
			expect(floor).to_equal(21);
		});
	});

	it("round-trips a kit row's drum by its id, and a drumless row with none", _ {
		DocNoteRow r{.colour_offset = 3};
		r.kit_row = KitRowId{9};
		const Value written = encode(r, true);
		expect(written.find("drumId")).not_().to_be_null();
		expect(written.find("drumIndex")).to_be_null();
		DocNoteRow back;
		int32_t minY = -32768;
		expect(decode(written, back, minY, DecodeContext{})).to_have_value();
		expect(back.kit_row.has_value()).to_be_true();
		expect(std::to_underlying(back.kit_row.value_or(KitRowId{0}))).to_equal(9U);
		DocNoteRow none{.colour_offset = 1};
		DocNoteRow none_back;
		(void)decode(encode(none, true), none_back, minY, DecodeContext{});
		expect(none_back.kit_row.has_value()).to_be_false();
	});

	it("round-trips an audio clip, its sample positions as the int32 the file holds", _ {
		DocAudioClip a{.file_path = "SAMPLES/A \"b\".WAV", .start_pos = 10, .end_pos = 0x90000000u, .transpose = -3,
		               .cents = 7, .interpolation_mode = deluge::plugin::InterpolationMode::Linear,
		               .pitch_and_speed_independent = false, .reversed = true, .attack = 5,
		               .voice_priority = deluge::plugin::VoicePriority::High, .overdubs_should_clone = false};
		DocAudioClip back;
		(void)decode(encode(a), back);
		expect(back.end_pos).to_equal(uint64_t{0xFFFFFFFF90000000}); // sign-extended, as the reader does
		back.end_pos = a.end_pos;
		expect(back).to_equal(a);
	});

	it("round-trips the identity of every output type", _ {
		using deluge::project::ArrangementFlags;
		using deluge::project::OutputDevice;
		using deluge::project::OutputIdentity;
		using deluge::project::Part;
		DocOutput synth{.identity = Part{OutputIdentity{.name = "PAD", .colour = 5, .dir_path = "SYNTHS/X",
		                                                .default_velocity = 90}},
		                .arrangement = Part{ArrangementFlags{.muted_in_arrangement = true}},
		                .mod_knob_mode = 2};
		DocOutput midi{.identity = Part{OutputIdentity{.name = "", .colour = 1, .default_velocity = 64}},
		               .device = Part{OutputDevice{.channel = 16,
		                                           .channel_suffix = 2,
		                                           .device_definition_file_name = "MIDI_DEVICES/A.XML",
		                                           .collapse_aftertouch = true,
		                                           .collapse_mpe = false,
		                                           .output_mpe_y = 74}}};
		DocOutput cv{.device = Part{OutputDevice{.channel = 1, .cv2_source = CVMode::OFF}}};
		DocOutput audio{.identity = Part{OutputIdentity{.name = "AUDIO1", .colour = 9}},
		                .arrangement = Part{ArrangementFlags{.armed_for_recording = true}}};
		for (auto [element, record] : {std::pair{"sound", synth}, std::pair{"midi", midi}, std::pair{"cvChannel", cv},
		                               std::pair{"audioTrack", audio}}) {
			DocOutput back;
			(void)decode_identity(encode_identity(record, element), element, back);
			expect(back).to_equal(record);
		}
	});

	it("keeps the record default velocity when the file holds none or an invalid one", _ {
		both_shapes(R"(<song defaultVelocity="0"/>)", R"({"song": {"defaultVelocity": 0}})", [&](const Value& out) {
			DocOutput read{.identity = deluge::project::Part{deluge::project::OutputIdentity{.default_velocity = 77}}};
			(void)decode_identity(out, "sound", read);
			expect(static_cast<int>(read.identity->default_velocity)).to_equal(77);
		});
	});

	it("reads a MIDI output channel as a zone, an internal destination or a number", _ {
		both_shapes(R"(<song zone="upper"/>)", R"({"song": {"zone": "upper"}})", [&](const Value& out) {
			DocOutput read;
			(void)decode_identity(out, "midi", read);
			expect(read.device->channel).to_equal(17);
		});
		both_shapes(R"(<song internalDest="transpose"/>)", R"({"song": {"internalDest": "transpose"}})",
		            [&](const Value& out) {
			DocOutput read;
			(void)decode_identity(out, "midi", read);
			expect(read.device->channel).to_equal(kMidiChannelTranspose);
		});
	});

	it("starts a new output from its type defaults, so a MIDI output that never set its MPE Y CC sends CC 74", _ {
		both_shapes(R"(<song channel="3"/>)", R"({"song": {"channel": 3}})", [&](const Value& out) {
			DocOutput read = new_output("midi");
			(void)decode_identity(out, "midi", read);
			expect(static_cast<int>(read.device->output_mpe_y)).to_equal(74);
			expect(read.device->collapse_mpe).to_be_true();
		});
	});

	it("starts a new output's gold knobs where the engine's output starts them: the second set, a MIDI output's first", _ {
		for (const char* element : {"sound", "kit", "audioTrack", "cvChannel"}) {
			expect(int{new_output(element).mod_knob_mode}).to_equal(1);
		}
		for (const char* element : {"midi", "midiChannel", "mpeZone"}) {
			expect(int{new_output(element).mod_knob_mode}).to_equal(0);
		}
	});

	it("round-trips the identity of every drum type", _ {
		for (auto [element, record] :
		     {std::pair{"sound", DocDrum::with_identity({.drum_type = DrumType::SOUND, .name = "KICK"})},
		      std::pair{"midiOutput", DocDrum::with_identity({.drum_type = DrumType::MIDI, .channel = 3, .note = 36, .name = "M"})},
		      std::pair{"gateOutput", DocDrum::with_identity({.drum_type = DrumType::GATE, .channel = 2, .name = "G"})}}) {
			DocDrum back;
			(void)decode_identity(encode_identity(record), element, back);
			expect(back).to_equal(record);
		}
	});

	it("hands a synth track's element to its instrument, which writes back its settings and not the model's keys", _ {
		auto doc = deluge::serialization::parse_xml(R"(<sound id="3" presetName="Bass" colour="5" polyphonic="poly")"
		                                           R"( mode="fm"><osc1 type="sine"/><unison num="1"/></sound>)");
		const deluge::plugin::StateHandle state =
		    test::test_instrument_codec().decode(*doc->find("sound"), 2, sv::FirmwareVersion::official({}));
		expect(deluge::instruments::classic::synth_mode(*state.as<deluge::instruments::classic::DelugeSynth>()))
		    .to_equal(deluge::instruments::classic::SynthMode::Fm);
		deluge::serialization::Value written = deluge::serialization::Value::make_map();
		test::test_instrument_codec().encode(state, written, 2);
		expect(written.find("polyphonic")).not_().to_be_null();
		for (const char* key : {"id", "presetName", "colour"}) {
			expect(written.find(key)).to_be_null();
		}
	});

	it("leaves a sound kit row's id, name, arp, mute command and input to their own records", _ {
		auto doc = deluge::serialization::parse_xml(
		    R"(<sound id="9" name="KICK" mode="subtractive"><osc1 type="sample"/><arpeggiator arpMode="arp"/>)"
		    R"(<midiMuteCommand channel="2" note="40"/><midiInput channel="3" note="36"/></sound>)");
		const deluge::plugin::StateHandle state =
		    test::test_instrument_codec().decode(*doc->find("sound"), 3, sv::FirmwareVersion::official({}));
		deluge::serialization::Value written = deluge::serialization::Value::make_map();
		test::test_instrument_codec().encode(state, written, 3);
		expect(written.find("osc1")).not_().to_be_null();
		for (const char* key : {"id", "name", "arpeggiator", "midiMuteCommand", "midiInput"}) {
			expect(written.find(key)).to_be_null();
		}
	});
});

CPPSPEC_SPEC(structure_codec)
