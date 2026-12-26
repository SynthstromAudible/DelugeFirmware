#include "controls_test_plugins.h"
#include "project/arrangement.h"
#include "project/clean_codec.h"
#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/document.h"
#include "project/drum_type.h"
#include "project/instrument_slot.h"
#include "project/song.h"
#include "project/song_codec.h"
#include "project/topology/ids.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/write_json.h"
#include "support/printers/song_document_printer.h"
#include "support/printers/sound_routing_printer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <cppspec.hpp>

using namespace deluge::project;
using deluge::serialization::parse_json;
using deluge::serialization::parse_xml;
using deluge::serialization::write_json;

namespace {

constexpr const char* kSong =
    R"(<song firmwareVersion="4.1.0" inputTickMagnitude="2" timePerTimerTick="11" timerTickFraction="-5" swingAmount="5" swingInterval="7" rootNote="2">
<modeNotes><modeNote>0</modeNote><modeNote>3</modeNote><modeNote>7</modeNote></modeNotes>
<reverb roomSize="1000000" pan="4"><compressor attack="3" syncLevel="6"/></reverb>
<instruments>
<sound id="1" presetName="PAD" defaultVelocity="64" colour="3"/>
<kit id="2" presetName="KIT"><soundSources><sound name="K" id="5"/><midiOutput name="M" channel="2" note="40" id="6"/></soundSources></kit>
<audioTrack id="3" name="AUDIO1"/>
<midi id="4" channel="9" suffix="1"/>
</instruments>
<sessionClips>
<instrumentClip id="10" length="96" colourOffset="3"><noteRows><noteRow y="60"/><noteRow y="62" muted="1"/></noteRows></instrumentClip>
<instrumentClip id="11" length="96"><kitParams/><noteRows><noteRow colourOffset="2"/><noteRow/></noteRows></instrumentClip>
<audioClip id="12" filePath="a.wav" length="48" startSamplePos="10"/>
</sessionClips>
<arrangementOnlyTracks><instrumentClip id="13" length="48" section="2"/></arrangementOnlyTracks>
<sections><section id="0" numRepeats="2" midiCommandChannel="1" midiCommandNote="60"/></sections>
<sessionMacros><macro kind="clip_launch" clipId="10"/><macro kind="output_cycle" output="1"/></sessionMacros>
</song>)";

SongDocument decoded(const char* xml) {
	auto root = parse_xml(xml);
	return *decode_song(*root, SongSource::MainXml, deluge::project::test::test_plugins());
}

SongDocument through_json(const SongDocument& document) {
	auto root = parse_json(write_json(encode_song(document, "c1.0.0", deluge::project::test::test_plugins())));
	return *decode_song(*root, SongSource::NextJson, deluge::project::test::test_plugins());
}

} // namespace

// clang-format off
describe document("the model's parts of a whole song", ${
	it("survives a JSON round trip", _ {
		SongDocument a = decoded(kSong);
		SongDocument b = through_json(a);
		expect(b).to_equal(a);
		expect(write_json(encode_song(b, "c1.0.0", deluge::project::test::test_plugins()))).to_equal(write_json(encode_song(a, "c1.0.0", deluge::project::test::test_plugins())));
	});

	it("resolves a clip it holds through a const song, and none for another id", _ {
		Song song;
		DocClip& held = song.clip_structure.getOrCreate(7);
		const Song& read = song;
		expect(read.resolveClip(ClipAddress{.clip_id = 7})).to_equal(static_cast<const DocClip*>(&held));
		expect(read.resolveClip(ClipAddress{.clip_id = 8})).to_be_null();
	});

	it("reads every record of the song", _ {
		SongDocument a = decoded(kSong);
		expect(a.clips.size()).to_equal(4u);
		expect(a.audio_clips.size()).to_equal(1u);
		expect(a.outputs.size()).to_equal(4u);
		expect(a.drums.size()).to_equal(2u);
		expect(a.clips.at(10).note_rows.size()).to_equal(2u);
		expect(static_cast<int>(a.clips.at(13).fields.section)).to_equal(255); // arranger-only
		expect(a.outputs.at(2).identity->name).to_equal(std::string("KIT"));
		expect(a.drums.at(6).identity->drum_type).to_equal(DrumType::MIDI);
		expect(a.groove.swing_amount).to_equal(5);
		// a slot's sync levels are relative to the magnitude its song was saved at
		expect(a.outputs.at(1).instrument->tick_magnitude).to_equal(2);
		expect(a.drums.at(5).instrument->tick_magnitude).to_equal(2);
		// a pre-id macro naming its output by position names the output at that position
		expect(a.arrangement.session_macros[1].kind).to_equal(SessionMacroKind::OUTPUT_CYCLE);
		expect(*a.arrangement.session_macros[1].output_id).to_equal(2u);
		expect(*a.arrangement.session_macros[0].clip_id).to_equal(10u);
	});

	it("reads and writes a synth track's arpeggiator, as a kit row's is", _ {
		constexpr const char* kSynthArp =
		    R"(<song firmwareVersion="4.1.0" inputTickMagnitude="2"><instruments>)"
		    R"(<sound id="1" presetName="ARP"><arpeggiator mode="up" numOctaves="3" syncLevel="7"/></sound>)"
		    R"(</instruments></song>)";
		SongDocument a = decoded(kSynthArp);
		expect(a.outputs.at(1).arp.has_value()).to_be_true();
		expect(static_cast<int>(a.outputs.at(1).arp->num_octaves)).to_equal(3);
		expect(a.outputs.at(1).instrument->state.encode({.input_tick_magnitude = 2}).find("arpeggiator")).to_be_null();
		expect(through_json(a)).to_equal(a);
		expect(decoded(kSong).outputs.at(1).arp.has_value()).to_be_false();
	});

	it("reads and writes a synth track's and a sound kit row's routing", _ {
		constexpr const char* kRouted =
		    R"(<song firmwareVersion="4.1.0" inputTickMagnitude="1"><instruments>)"
		    R"(<sound id="1" presetName="SYN" sideChainSend="1234"><midiOutput channel="3" noteForDrum="255"/></sound>)"
		    R"(<kit id="2" presetName="KIT"><soundSources>)"
		    R"(<sound id="5" name="KICK" sideChainSend="2147483647"><midiOutput channel="0" noteForDrum="40"/></sound>)"
		    R"(</soundSources></kit></instruments></song>)";
		SongDocument a = decoded(kRouted);
		expect(a.outputs.at(1).instrument->routing)
		    .to_equal(SoundRouting{.side_chain_send = 1234, .midi_channel = 3});
		expect(a.drums.at(5).instrument->routing)
		    .to_equal(SoundRouting{.side_chain_send = INT32_MAX, .midi_channel = 0, .midi_note = 40});
		expect(through_json(a)).to_equal(a);
	});

	it("tells a kit clip by its rows, so a kit row keeps its colour and takes no y from the file", _ {
		SongDocument a = decoded(kSong);
		expect(a.clip_entry(11)->in_kit).to_be_true();
		expect(a.clip_entry(10)->in_kit).to_be_false();
		expect(static_cast<int>(a.clips.at(11).note_rows.front().colour_offset)).to_equal(2);
	});

	it("links a kit clip's rows to their drums, and a synth clip's rows to none", _ {
		std::string linked = kSong;
		const auto link = [&](const std::string& row, const std::string& with) {
			linked.replace(linked.find(row), row.size(), with);
		};
		link(R"(<noteRow colourOffset="2"/>)", R"(<noteRow colourOffset="2" drumId="5"/>)");
		link(R"(<noteRow y="60"/>)", R"(<noteRow y="60" drumId="5"/>)");
		SongDocument a = decoded(linked.c_str());
		const auto& kit_row = a.clips.at(11).note_rows.front().kit_row;
		expect(kit_row.has_value()).to_be_true();
		expect(std::to_underlying(kit_row.value_or(KitRowId{0}))).to_equal(5U);
		expect(a.clips.at(10).note_rows.front().kit_row.has_value()).to_be_false();
		expect(through_json(a)).to_equal(a);
	});

	it("names each clip's track: a synth or kit by preset name and folder, case ignored", _ {
		constexpr const char* kLinked =
		    R"(<song firmwareVersion="4.1.0"><instruments>)"
		    R"(<kit id="1" presetName="A"/><sound id="2" presetName="A"/><sound id="3" presetName="B" presetFolder="SYNTHS/MINE"/>)"
		    R"(</instruments><sessionClips>)"
		    R"(<instrumentClip id="10" length="96" instrumentPresetName="a"/>)"
		    R"(<instrumentClip id="11" length="96" instrumentPresetName="A"><kitParams/></instrumentClip>)"
		    R"(<instrumentClip id="12" length="96" instrumentPresetName="B" instrumentPresetFolder="synths/mine"/>)"
		    R"(<instrumentClip id="13" length="96" instrumentPresetName="B"/>)"
		    R"(<instrumentClip id="14" length="96" instrumentPresetName="A" instrumentPresetFolder="SYNTHS"/>)"
		    R"(</sessionClips></song>)";
		SongDocument a = decoded(kLinked);
		expect(a.clip_entry(10)->track).to_equal(2U);
		expect(a.clip_entry(11)->track).to_equal(1U);
		expect(a.clip_entry(12)->track).to_equal(3U);
		expect(a.clip_entry(13)->track).to_equal(0U); // B is not in the default folder
		expect(a.clip_entry(14)->track).to_equal(2U);
		expect(a.track_of(ClipId{12})).to_equal(std::optional<TrackId>{TrackId{3}});
		expect(a.track_of(ClipId{13})).to_equal(std::optional<TrackId>{});
		expect(a.track_of(ClipId{99})).to_equal(std::optional<TrackId>{});
		expect(through_json(a)).to_equal(a);
	});

	it("names a MIDI clip's track by channel and suffix, a CV clip's by channel, an audio clip's by track name", _ {
		constexpr const char* kLinked =
		    R"(<song firmwareVersion="4.1.0"><instruments>)"
		    R"(<midi id="1" channel="3"/><midiChannel id="2" channel="3" suffix="1"/>)"
		    R"(<cvChannel id="3" channel="1"/><cvChannel id="4" channel="2"/>)"
		    R"(<audioTrack id="5" name="Vox"/><audioTrack id="6" name="VOX"/>)"
		    R"(</instruments><sessionClips>)"
		    R"(<instrumentClip id="10" length="96" midiChannel="3"/>)"
		    R"(<instrumentClip id="11" length="96" midiChannel="3" midiChannelSuffix="1"/>)"
		    R"(<instrumentClip id="12" length="96" midiChannel="4"/>)"
		    R"(<instrumentClip id="13" length="96" cvChannel="1"/>)"
		    R"(<instrumentClip id="14" length="96" cvChannel="2"/>)"
		    R"(<audioClip id="15" length="96" trackName="vox"/>)"
		    R"(</sessionClips></song>)";
		SongDocument a = decoded(kLinked);
		expect(a.clip_entry(10)->track).to_equal(1U);
		expect(a.clip_entry(11)->track).to_equal(2U);
		expect(a.clip_entry(12)->track).to_equal(0U);
		expect(a.clip_entry(13)->track).to_equal(3U);
		expect(a.clip_entry(14)->track).to_equal(3U); // a clip on both CV channels takes the first CV output
		expect(a.clip_entry(15)->track).to_equal(5U); // the first of two names that differ only in case
		expect(through_json(a)).to_equal(a);
	});

	it("reads a clip's preset slot and sub-slot into the name it looks for, in file order", _ {
		constexpr const char* kSlotted =
		    R"(<song firmwareVersion="4.1.0"><instruments><sound id="1" presetName="007X"/></instruments>)"
		    R"(<sessionClips><instrumentClip id="10" length="96" instrumentPresetSlot="7" instrumentPresetSubSlot="23"/></sessionClips></song>)";
		expect(decoded(kSlotted).clip_entry(10)->track).to_equal(1U);
	});

	it("keeps each clip's track through the clean format", _ {
		constexpr const char* kLinked =
		    R"(<song firmwareVersion="4.1.0"><instruments><sound id="2" presetName="A"/></instruments>)"
		    R"(<sessionClips><instrumentClip id="10" instrumentPresetName="A"/></sessionClips></song>)";
		const SongDocument a = decoded(kLinked);
		auto back = decode_clean(*parse_json(write_json(encode_clean(a, "c1.0.0", deluge::project::test::test_plugins()))),
		                         deluge::project::test::test_plugins());
		expect(back.has_value()).to_be_true();
		expect(back->value.clip_entry(10)->track).to_equal(2U);
	});

	it("gives a pre-id song ids in document order", _ {
		std::string noIds = kSong;
		for (const char* id : {" id=\"1\"", " id=\"2\"", " id=\"3\"", " id=\"4\"", " id=\"5\"", " id=\"6\"",
		                       " id=\"10\"", " id=\"11\"", " id=\"12\"", " id=\"13\""}) {
			noIds.erase(noIds.find(id), std::string(id).size());
		}
		SongDocument a = decoded(noIds.c_str());
		expect(a.outputs.size()).to_equal(4u);
		expect(a.clips.size()).to_equal(4u);
		expect(a.outputs.count(1)).to_equal(1u);
		expect(a.clips.count(1)).to_equal(1u);
		expect(through_json(a)).to_equal(a);
	});
});

CPPSPEC_SPEC(document)
