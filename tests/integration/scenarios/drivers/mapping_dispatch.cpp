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
/// @brief The mapping index against the scans incoming MIDI matched learned bindings with: a seeded property.
///
/// A small song (two synths, a kit of sound, MIDI and gate rows, a hibernating kit of a MIDI and a gate row, a MIDI
/// track, an audio track, session clips and an arrangement-only clip) is given random mapping tables: every target
/// kind, channels and MPE zones with their CC and program-change encodings, sources from any device, from DIN, from
/// upstream USB or from a hosted device the Deluge did not know. Each table is projected onto the engine fields and
/// the index rebuilt. Each random message (from DIN or upstream USB, with inputs told apart by device or not, and
/// random MPE zones on both cables) is then matched by the index and by a transcription of the scans the dispatch makes
/// (an owner's knobs read from the mapping table in table order, the rest over the engine fields), and the two
/// sequences of hits (target and position, in order) must be equal.
///
/// Projecting a binding to a hosted device the Deluge did not know makes the device an entry, as a song's load does,
/// which no message arrives on. A section's command is not projected, so a section learned from a device the Deluge
/// still does not know is kept as such: its hosted sources name a device nothing else names.
///
/// Then the legs. First the dispatch's: a message sent in through the app's MIDI input does what its bindings say. A
/// note toggles a learned clip, launches a section, mutes and sounds a kit row; a CC moves a learned knob's param; a
/// note learned to a section and a clip launches the section and then toggles the clip; and the clips one note
/// toggles are toggled once each, from the session's end, a clip a toggle before deletes never. Then the index
/// follows the song and the devices. A binding to a device plugged in after it was learned starts matching, and stops
/// when it is unplugged; an any-device binding matches every cable; a hibernated kit's rows and knobs stop matching and
/// match again once it wakes; a session clip reordered and a kit row removed are offered at their new places. Each
/// change reaches the index through the step the app loop takes before it matches a message. The table writes the
/// render holds land, in order, through every rebuild; an app-loop clone writes the table at once; a write held for a
/// song a swap replaced never lands on the incoming one.
///
/// No arguments. Prints `MAPPING-DISPATCH cases=<n> mismatches=<m> ...` and a line per leg, and exits 0 when no
/// message's hits differ, every kind of hit was seen and every leg held.
///
/// Gate mapping-dispatch:
///     the mapping index matches incoming MIDI as the dispatch's scans of the engine fields do: over seeded random
///     mapping tables of a small song (every target kind, channels, MPE zones and their CC and program-change
///     encodings, sources from any device, a known one or one the Deluge does not know) and random messages (from DIN
///     or upstream USB, inputs told apart by device or not, random MPE zones on both cables), the sections and session
///     clips, each owner's learned knobs and each kit's rows the index finds are those the scans find, in their order;
///     and the index follows the song and the devices: a binding to a hosted device plugged in after it was learned
///     starts matching and stops when it is unplugged, an any-device binding matches every cable, a hibernated kit's
///     rows and knobs stop matching until it wakes, and a reordered session clip and a kit row after a removed one are
///     offered at their new places, each through the refresh the app loop runs before it matches a message; and the
///     dispatch acts on what the index finds: a message sent in through the app's MIDI input toggles a learned clip,
///     launches a section, mutes and sounds a kit row and moves a learned knob's param (a synth's, a sound row's, a
///     kit's and the song's, and a pitch bend learned to one), a program change launches a learned section, a CC
///     toggles a learned clip above zero and not at zero, a note learned to a section and a clip does both in that
///     order, and the clips one note toggles are toggled once each from the session's end, a clip an earlier toggle
///     deletes never (self-checking)

#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/mapping_index.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "project/capture_stores.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "support/current_song.h"
#include "support/midi_live_group.h"
#include "util/output_trace.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import deluge.midi.device;
import deluge.midi.protocol;
import deluge.midi.wire;
import deluge.instruments.classic.patch;
import deluge.host.midi.control;

using deluge::midi::Message;

namespace {

using deluge::project::ControlsAddress;
using deluge::project::Mapping;
using deluge::project::MappingTable;
using deluge::project::MappingTarget;
using deluge::project::MidiCommand;
using deluge::project::MidiDeviceRef;
namespace params = deluge::modulation::params;

constexpr uint32_t kSeed = 0x5eed1c00;
constexpr int32_t kTables = 300;
constexpr int32_t kMessagesPerTable = 40;

constexpr const char* kSongText = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound presetName="MDS1" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<unison num="1" detune="8" />
		</sound>
		<sound presetName="MDS2" presetFolder="SYNTHS" clipInstances="0x000000000000060080000000" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
			<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<unison num="1" detune="8" />
		</sound>
		<kit presetName="MDK1" presetFolder="KITS" defaultVelocity="100" modFXCurrentParam="feedback" modFXType="none" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L">
			<delay pingPong="1" analog="0" syncLevel="7" syncType="0" />
			<audioCompressor attack="83886080" release="83886080" thresh="0" ratio="1073741824" compHPF="0" compBlend="2147483647" />
			<soundSources>
				<sound name="MDD1" id="1" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
					<osc1 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<unison num="1" detune="8" />
				</sound>
				<sound name="MDD2" id="2" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
					<osc1 type="saw" transpose="0" cents="0" retrigPhase="-1" />
					<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<unison num="1" detune="8" />
				</sound>
				<midiOutput id="3" channel="1" note="40" />
				<gateOutput id="4" channel="0" />
				<sound name="MDD3" id="5" polyphonic="poly" voicePriority="1" mode="subtractive" lpfMode="24dB" modFXType="none">
					<osc1 type="sine" transpose="0" cents="0" retrigPhase="-1" />
					<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
					<unison num="1" detune="8" />
				</sound>
			</soundSources>
		</kit>
		<midiChannel channel="2" />
		<audioTrack name="MDAUD" modFXCurrentParam="feedback" modFXType="none" lpfMode="24dB" hpfMode="HPLadder" filterRoute="H2L">
			<delay pingPong="1" analog="0" syncLevel="7" syncType="0" />
			<audioCompressor attack="83886080" release="83886080" thresh="0" ratio="1073741824" compHPF="0" compBlend="2147483647" />
		</audioTrack>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="MDS1" instrumentPresetFolder="SYNTHS" isPlaying="1" length="1536" section="0">
			<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
				<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
				<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
				<patchCables>
					<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
				</patchCables>
				<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
			</soundParams>
		</instrumentClip>
		<instrumentClip instrumentPresetName="MDS1" instrumentPresetFolder="SYNTHS" length="1536" section="1">
			<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
				<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
				<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
				<patchCables>
					<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
				</patchCables>
				<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
			</soundParams>
		</instrumentClip>
		<instrumentClip instrumentPresetName="MDS2" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
				<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
				<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
				<patchCables>
					<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
				</patchCables>
				<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
			</soundParams>
		</instrumentClip>
		<instrumentClip instrumentPresetName="MDK1" instrumentPresetFolder="KITS" isPlaying="1" length="1536" section="2">
			<kitParams reverbAmount="0x80000000" volume="0x00000000" pan="0x00000000" modFXDepth="0x00000000" modFXRate="0xE0000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" compressorThreshold="0x00000000"><delay rate="0x00000000" feedback="0x80000000" /><lpf frequency="0x7FFFFFFF" resonance="0x80000000" /><hpf frequency="0x80000000" resonance="0x80000000" /><equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" /></kitParams>
			<noteRows>
				<noteRow drumId="1">
					<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
						<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
						<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
						<patchCables>
							<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
						</patchCables>
						<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
					</soundParams>
				</noteRow>
				<noteRow drumId="2">
					<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
						<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
						<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
						<patchCables>
							<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
						</patchCables>
						<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
					</soundParams>
				</noteRow>
				<noteRow drumId="3" />
				<noteRow drumId="4" />
				<noteRow drumId="5">
					<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
						<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
						<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
						<patchCables>
							<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
						</patchCables>
						<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
					</soundParams>
				</noteRow>
			</noteRows>
		</instrumentClip>
		<instrumentClip midiChannel="2" length="1536" section="1" />
		<audioClip trackName="MDAUD" length="1536" section="0">
			<params reverbAmount="0x80000000" volume="0x00000000" pan="0x00000000" modFXDepth="0x00000000" modFXRate="0xE0000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" compressorThreshold="0x00000000"><delay rate="0x00000000" feedback="0x80000000" /><lpf frequency="0x7FFFFFFF" resonance="0x80000000" /><hpf frequency="0x80000000" resonance="0x80000000" /><equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" /></params>
		</audioClip>
	</sessionClips>
	<arrangementOnlyTracks>
		<instrumentClip instrumentPresetName="MDS2" instrumentPresetFolder="SYNTHS" length="1536" section="0">
			<soundParams arpeggiatorGate="0x00000000" portamento="0x80000000" compressorShape="0xDC28F5B2" oscAVolume="0x7FFFFFFF" oscAPulseWidth="0x00000000" oscBVolume="0x80000000" oscBPulseWidth="0x00000000" noiseVolume="0x80000000" volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" lpfResonance="0x80000000" hpfFrequency="0x80000000" hpfResonance="0x80000000" lfo1Rate="0x1999997E" lfo2Rate="0x00000000" modulator1Amount="0x80000000" modulator1Feedback="0x80000000" modulator2Amount="0x80000000" modulator2Feedback="0x80000000" carrier1Feedback="0x80000000" carrier2Feedback="0x80000000" modFXRate="0x00000000" modFXDepth="0x00000000" delayRate="0x00000000" delayFeedback="0x80000000" reverbAmount="0x80000000" arpeggiatorRate="0x00000000" stutterRate="0x00000000" sampleRateReduction="0x80000000" bitCrush="0x80000000" modFXOffset="0x00000000" modFXFeedback="0x00000000" waveFold="0x00000000">
				<envelope1 attack="0x80000000" decay="0xE6666654" sustain="0x7FFFFFFF" release="0x80000000" />
				<envelope2 attack="0xE6666654" decay="0xE6666654" sustain="0xFFFFFFE9" release="0xE6666654" />
				<patchCables>
					<patchCable source="velocity" destination="volume" amount="0x3FFFFFE8" />
				</patchCables>
				<equalizer bass="0x00000000" treble="0x00000000" bassFrequency="0x00000000" trebleFrequency="0x00000000" />
			</soundParams>
		</instrumentClip>
	</arrangementOnlyTracks>
</song>
)";

/// The song in @p text, loaded as the app loads a song and made current; nullptr on a load failure, which is printed to
/// @p err. The song is never freed, here or by the legs that load another: the driver is a one-shot process, and a
/// Song's teardown reaches the audio engine's voices and the UI's globals, which a driver that runs no app loop leaves
/// unset.
Song* loadSong(std::string_view text, FILE* err) {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	std::optional<deluge::serialization::Value> tree = parseDocument(text, deluge::storage::DocumentFormat::XML);
	if (!tree) {
		std::fprintf(err, "MAPPING-DISPATCH FAIL the song does not parse\n");
		return nullptr;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, deluge::storage::SourceFormat::Xml);
	Error e = openTreeFile(adapter, "song");
	if (e == Error::NONE) {
		e = deluge::bridge::loadSong(*song, adapter);
	}
	if (e != Error::NONE) {
		std::fprintf(err, "MAPPING-DISPATCH FAIL the song's load failed: error %d\n", static_cast<int>(e));
		return nullptr;
	}
	deluge::test::make_current(song);
	song->setCurrentClip(nullptr);
	// Its reverb's knobs came with its settings part at the promote; the model is rebuilt here, as at a swap
	AudioEngine::setReverbModel(static_cast<deluge::effects::ReverbModel>(song->settings().reverb.model));
	return song;
}

/// The table's name for patched param @p p of a sound, or (when @p unpatchedKind is given) unpatched param @p p of that
/// kind.
deluge::project::ParamTarget knobParam(int32_t p, std::optional<params::Kind> unpatchedKind = std::nullopt) {
	deluge::instruments::classic::patch::CableTarget descriptor =
	    deluge::instruments::classic::patch::CableTarget::param(unpatchedKind ? params::UNPATCHED_START + p : p);
	return deluge::project::engine_target(
	    deluge::bridge::controlTargetOf(deluge::modulation::knobTargetOf(descriptor),
		                                unpatchedKind.value_or(params::Kind::UnpatchedSound))
	        .id.value);
}

/// One match: what it reaches, and its position (a section's number, a clip's session index, a knob's place in its
/// owner's list, a row's place in its kit).
struct Hit {
	MappingTarget target;
	uint32_t ordinal;
	bool operator==(const Hit&) const = default;
};

std::string describe(const Hit& hit) {
	char buf[64];
	std::visit(
	    [&]<typename T>(const T& t) {
		    if constexpr (std::is_same_v<T, deluge::project::OwnerParamTarget>) {
			    snprintf(buf, sizeof buf, "knob(%d:%u)#%u", static_cast<int>(t.owner.kind), t.owner.id, hit.ordinal);
		    }
		    else if constexpr (std::is_same_v<T, deluge::project::ClipMuteTarget>) {
			    snprintf(buf, sizeof buf, "clip(%u)#%u", t.clip_id, hit.ordinal);
		    }
		    else if constexpr (std::is_same_v<T, deluge::project::DrumMuteTarget>) {
			    snprintf(buf, sizeof buf, "rowmute(%u)#%u", t.drum_id, hit.ordinal);
		    }
		    else if constexpr (std::is_same_v<T, deluge::project::SectionLaunchTarget>) {
			    snprintf(buf, sizeof buf, "section(%u)", static_cast<unsigned>(t.section));
		    }
		    else if constexpr (std::is_same_v<T, deluge::project::TrackInputTarget>) {
			    snprintf(buf, sizeof buf, "track(%u)", t.output_id);
		    }
		    else {
			    snprintf(buf, sizeof buf, "rowinput(%u)#%u", t.drum_id, hit.ordinal);
		    }
	    },
	    hit.target);
	return buf;
}

std::string describe(const std::vector<Hit>& hits) {
	std::string out = "[";
	for (const Hit& hit : hits) {
		out += (out.size() > 1 ? " " : "") + describe(hit);
	}
	return out + "]";
}

/// What the song holds that bindings can reach.
struct Fixture {
	Song* song{};
	std::vector<uint32_t> clipIds;   ///< session and arrangement-only
	std::vector<uint32_t> outputIds; ///< playing and hibernating
	std::vector<uint32_t> kitIds;    ///< playing and hibernating
	std::vector<uint32_t> drumIds;   ///< every kit's
	std::vector<ControlsAddress> owners;
	std::vector<bool> ownerIsSound;
};

bool playing(Song& song, const Output* output) {
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

/// The oracle: today's scan of sections and session clips (PlaybackHandler::offerNoteToLearnedThings).
std::vector<Hit> engineCommands(Song& song, deluge::midi::Device& cable, int32_t channel, int32_t note) {
	std::vector<Hit> hits;
	for (int32_t s = 0; s < kMaxNumSections; s++) {
		if (deluge::bridge::matches(deluge::bridge::sectionCommand(song.project.mappings, s), cable, channel, note)) {
			hits.push_back({deluge::project::SectionLaunchTarget{static_cast<uint8_t>(s)}, static_cast<uint32_t>(s)});
		}
	}
	for (int32_t c = std::ssize(song.live.clips.session_clips) - 1; c >= 0; c--) {
		Clip* clip = song.live.clips.session_clips[c];
		const MappingTarget target = deluge::project::ClipMuteTarget{clip->id()};
		if (clip->muteMIDICommand.equalsNoteOrCC(&cable, channel, note)) {
			hits.push_back({target, static_cast<uint32_t>(c)});
		}
	}
	return hits;
}

/// The oracle: each of one owner's learned knobs, in the table's order for the owner, that the message triggers. A
/// hibernating owner is never offered MIDI.
std::vector<Hit> tableKnobs(Song& song, ControlsAddress owner, deluge::midi::Device& cable, int32_t channel,
                            int32_t cc) {
	std::vector<Hit> hits;
	if (!deluge::bridge::effectsOwnerAt(song, owner)) {
		return hits;
	}
	if (owner.kind != ControlsAddress::Kind::SONG) {
		bool awake = false;
		for (Output* o = song.live.media.first_output; o != nullptr && !awake; o = o->next) {
			if (owner.kind == ControlsAddress::Kind::OUTPUT) {
				awake = o->id() == owner.id;
			}
			else if (o->type == OutputType::KIT) {
				awake = static_cast<Kit*>(o)->drum(deluge::project::KitRowId{owner.id}) != nullptr;
			}
		}
		if (!awake) {
			return hits;
		}
	}
	const std::vector<Mapping> entries = song.project.mappings.params_of(owner);
	for (size_t i = 0; i < entries.size(); i++) {
		if (deluge::bridge::matches(entries[i].source, cable, channel, cc)) {
			hits.push_back({entries[i].target, static_cast<uint32_t>(i)});
		}
	}
	return hits;
}

/// The oracle: today's scan of a kit's rows after its own input (Kit::offerReceivedNote): a row's input, or failing
/// that its mute. A hibernating kit is never offered MIDI.
std::vector<Hit> engineLanes(Song& song, uint32_t kitId, deluge::midi::Device& cable, int32_t channel, int32_t note) {
	std::vector<Hit> hits;
	Kit* kit = nullptr;
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (o->type == OutputType::KIT && o->id() == kitId) {
			kit = static_cast<Kit*>(o);
		}
	}
	if (kit == nullptr) {
		return hits;
	}
	uint32_t ordinal = 0;
	for (Drum* drum = kit->drum_at(ordinal); drum != nullptr; drum = kit->drum_at(++ordinal)) {
		const MappingTarget input = deluge::project::LaneInputTarget{*drum->id()};
		const MappingTarget mute = deluge::project::DrumMuteTarget{*drum->id()};
		if (drum->midiInput.equalsNoteOrCCAllowMPE(deluge::test::group_of(cable), channel, note)) {
			hits.push_back({input, ordinal});
		}
		else if (drum->muteMIDICommand.equalsNoteOrCC(&cable, channel, note)) {
			hits.push_back({mute, ordinal});
		}
	}
	return hits;
}

Hit hitOf(const deluge::midi::IndexedEntry& entry) {
	return {entry.target, entry.ordinal};
}

/// The hosted device a section's command names: no binding that is projected names it, so the Deluge never knows it.
MidiDeviceRef unknownToSections() {
	return MidiDeviceRef{
	    deluge::project::MidiUsbDownstream{.name = "MAPPING DISPATCH NEVER", .vendor_id = 0x1209, .product_id = 2}};
}

/// A random source: a channel, MPE zone or their CC or program-change encodings, a small note or CC (pitch bend among
/// them), and any device, DIN, upstream USB or a hosted device the Deluge did not know.
MidiCommand randomSource(std::mt19937& rng) {
	constexpr std::array<uint8_t, 7> kChannels{
	    0, 1, 2, 14, 15, MIDI_CHANNEL_MPE_LOWER_ZONE, MIDI_CHANNEL_MPE_UPPER_ZONE};
	MidiCommand source;
	source.channel_or_zone = kChannels[rng() % kChannels.size()];
	switch (rng() % 4) {
	case 0:
		source.channel_or_zone += IS_A_CC;
		break;
	case 1:
		if (source.channel_or_zone < 16) {
			source.channel_or_zone += IS_A_PC;
		}
		break;
	default:
		break;
	}
	source.note_or_cc = rng() % 8 == 0 ? 128 : rng() % 4;
	switch (rng() % 4) {
	case 0:
		break;
	case 1:
		source.device = MidiDeviceRef{deluge::project::MidiDin{}};
		break;
	case 2:
		source.device = MidiDeviceRef{deluge::project::MidiUsbUpstream{.port = 1}};
		break;
	default:
		source.device = MidiDeviceRef{deluge::project::MidiUsbDownstream{
		    .name = "MAPPING DISPATCH ABSENT", .vendor_id = 0x1209, .product_id = 1}};
		break;
	}
	return source;
}

MappingTable randomTable(std::mt19937& rng, const Fixture& f) {
	MappingTable table;
	const int32_t n = static_cast<int32_t>(rng() % 40);
	for (int32_t i = 0; i < n; i++) {
		Mapping mapping{.source = randomSource(rng)};
		switch (rng() % 6) {
		case 0: {
			const size_t o = rng() % f.owners.size();
			const deluge::project::ParamTarget param =
			    f.ownerIsSound[o] ? (rng() % 2 ? knobParam(params::LOCAL_PAN) : knobParam(params::LOCAL_LPF_FREQ))
				                  : knobParam(rng() % 2 ? params::UNPATCHED_DELAY_AMOUNT : params::UNPATCHED_LPF_FREQ,
				                              params::Kind::UnpatchedGlobal);
			mapping.target = deluge::project::OwnerParamTarget{f.owners[o], param};
			break;
		}
		case 1:
			mapping.target = deluge::project::ClipMuteTarget{f.clipIds[rng() % f.clipIds.size()]};
			break;
		case 2:
			mapping.target = deluge::project::DrumMuteTarget{f.drumIds[rng() % f.drumIds.size()]};
			break;
		case 3:
			mapping.target = deluge::project::LaneInputTarget{f.drumIds[rng() % f.drumIds.size()]};
			break;
		case 4:
			mapping.target = deluge::project::SectionLaunchTarget{static_cast<uint8_t>(rng() % kMaxNumSections)};
			if (mapping.source.device
			    && std::holds_alternative<deluge::project::MidiUsbDownstream>(*mapping.source.device)) {
				mapping.source.device = unknownToSections();
			}
			break;
		default:
			mapping.target = deluge::project::TrackInputTarget{f.outputIds[rng() % f.outputIds.size()]};
			break;
		}
		table.learn(mapping, deluge::project::kUnrecorded);
	}
	return table;
}

/// Make @p f's song's table @p table and its engine fields the projection of it.
void install(const Fixture& f, MappingTable table) {
	Song& song = *f.song;
	song.project.mappings = std::move(table);
	for (uint32_t id : f.clipIds) {
		(void)deluge::bridge::projectMapping(song, deluge::project::ClipMuteTarget{id});
	}
	for (uint32_t id : f.drumIds) {
		(void)deluge::bridge::projectMapping(song, deluge::project::DrumMuteTarget{id});
		(void)deluge::bridge::projectMapping(song, deluge::project::LaneInputTarget{id});
	}
	for (uint32_t id : f.outputIds) {
		(void)deluge::bridge::projectMapping(song, deluge::project::TrackInputTarget{id});
	}
	deluge::midi::rebuildMappingIndex(song); // the knobs play from the table
}

/// Random MPE zones on @p port: each zone off half the time.
void randomZones(std::mt19937& rng, deluge::midi::ExpressionInput& port) {
	const auto lower_last = static_cast<uint8_t>(rng() % 2 ? 0 : 1 + rng() % 14);
	const auto upper_last = static_cast<uint8_t>(rng() % 2 ? 15 : 1 + rng() % 14);
	(void)port.set_zones(deluge::midi::MpeZones::with_last_members(lower_last, upper_last));
}

// ---- The legs: the index follows the song and the devices ----

/// A hosted device the legs plug in and out. The Deluge knows nothing of it when its bindings are learned.
struct LateDevice {
	const char* name;
	uint16_t product;
	int32_t slot; ///< its place among the devices on the USB host port

	[[nodiscard]] MidiDeviceRef ref() const {
		return MidiDeviceRef{
		    deluge::project::MidiUsbDownstream{.name = name, .vendor_id = 0x1209, .product_id = product}};
	}
	void plugIn() const {
		DelugeMidiEndpoint endpoint{};
		endpoint.vendor_id = 0x1209;
		endpoint.product_id = product;
		endpoint.cables_from_device = 1;
		endpoint.cables_to_device = 1;
		const std::string_view text{name};
		std::copy_n(text.data(), std::min(text.size(), sizeof(endpoint.name) - 1), endpoint.name);
		deluge_host_usb_endpoint_attach(static_cast<uint8_t>(slot), &endpoint);
		midiEngine.checkIncomingUsbMidi(); // connects what the board reports
		MIDIDeviceManager::slowRoutine();  // runs its connect hook
	}
	void unplug() const {
		deluge_host_usb_endpoint_detach(static_cast<uint8_t>(slot));
		midiEngine.checkIncomingUsbMidi(); // connects what the board reports
		MIDIDeviceManager::slowRoutine();  // runs its connect hook
	}
};

/// Played by a kit row's and a track's inputs: projecting them makes it an entry before it is plugged in.
constexpr LateDevice kLate{"MAPPING DISPATCH LATE", 0x0de1, 1};
/// Played by a section's command alone, which is not projected: the Deluge first knows it when it is plugged in.
constexpr LateDevice kLateToSection{"MAPPING DISPATCH LATE SECTION", 0x0de2, 2};

/// Learn @p mapping as MIDI learn does: whether the Edit took it.
bool learn(Song& song, const Mapping& mapping) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::LearnMapping edit{mapping};
	return deluge::edits::apply(ctx, edit) == Error::NONE;
}

/// The index's command hits for a note.
std::vector<Hit> commandHits(deluge::midi::Device& cable, int32_t channel, int32_t note) {
	std::vector<Hit> hits;
	const deluge::host::midi::control::Control control{.kind = deluge::host::midi::control::ControlKind::Note,
	                                                   .channel = static_cast<uint8_t>(channel),
	                                                   .zone = std::nullopt,
	                                                   .number = note};
	deluge::midi::mappingIndex().forEachCommand(deluge::test::group_of(cable), control,
	                                            [&](const deluge::midi::IndexedEntry& e) { hits.push_back(hitOf(e)); });
	return hits;
}

/// The index's hits among kit @p kit's rows for a note.
std::vector<Hit> laneHits(uint32_t kit, deluge::midi::Device& cable, int32_t channel, int32_t note) {
	std::vector<Hit> hits;
	deluge::midi::mappingIndex().forEachLaneMatch(
	    kit, deluge::test::group_of(cable), channel, note,
	    [&](const deluge::midi::IndexedEntry& e) { hits.push_back(hitOf(e)); });
	return hits;
}

/// The index's hits among @p owner's learned knobs for a CC.
std::vector<Hit> knobHits(const ControlsAddress& owner, deluge::midi::Device& cable, int32_t channel, int32_t cc) {
	std::vector<Hit> hits;
	deluge::midi::mappingIndex().forEachKnob(owner, deluge::test::group_of(cable), channel, cc,
	                                         [&](const deluge::midi::IndexedEntry& e) { hits.push_back(hitOf(e)); });
	return hits;
}

/// The hit on @p target among @p hits, if any.
std::optional<Hit> hitOn(const std::vector<Hit>& hits, const MappingTarget& target) {
	const auto it = std::ranges::find(hits, target, &Hit::target);
	return it != hits.end() ? std::optional{*it} : std::nullopt;
}

/// The app loop's step before it matches an incoming message, run as the loop runs it until nothing waits; @p what is
/// set when a change it should act on is still waiting after the second. A projection that makes a device entry marks
/// the devices once more, and the next refresh finds that entry and marks nothing.
void refresh(std::string& what) {
	deluge::midi::refreshMappingIndex();
	if (deluge::mappingIndexStale()) {
		deluge::midi::refreshMappingIndex();
	}
	if (what.empty() && deluge::mappingIndexStale()) {
		what = "two refreshes left the index marked stale";
	}
}

/// What the legs drive: the fixture's playing kit and synth, and the cables messages arrive on.
struct Stage {
	Song& song;
	Kit& kit;
	Instrument& synth;
	std::array<deluge::midi::Device*, 2> cables;
};

/// A binding to a device plugged in after it was learned starts matching once the device is plugged in, and unplugging
/// it stops it: a binding never listens to a cable that can still send unless it names it, and the device plugged back
/// in plays it again. A section's command names one device; a kit row's and a track's input another. The plugging in
/// and out goes through the host seam's hosted slots, as the board reports them.
std::string lateDeviceLeg(Stage& s) {
	if (deluge::bridge::find_cable(kLate.ref()) != nullptr
	    || deluge::bridge::find_cable(kLateToSection.ref()) != nullptr) {
		return "a late device is known before it is plugged in";
	}
	const Mapping section{.source = {.channel_or_zone = 4, .note_or_cc = 60, .device = kLateToSection.ref()},
	                      .target = deluge::project::SectionLaunchTarget{3}};
	const Mapping rowInput{.source = {.channel_or_zone = 5, .note_or_cc = 61, .device = kLate.ref()},
	                       .target = deluge::project::LaneInputTarget{*s.kit.drum_at(0)->id()}};
	const Mapping trackInput{.source = {.channel_or_zone = 6, .note_or_cc = 62, .device = kLate.ref()},
	                         .target = deluge::project::TrackInputTarget{*s.synth.id()}};
	for (const Mapping& mapping : {section, rowInput, trackInput}) {
		if (!learn(s.song, mapping)) {
			return "a learn was refused";
		}
	}
	std::string what;
	refresh(what);
	// Nothing that can send plays a binding to a device not plugged in.
	auto silentElsewhere = [&](const char* when) {
		for (deluge::midi::Device* cable : s.cables) {
			const char* name = cable == s.cables[0] ? "DIN" : "upstream USB";
			if (hitOn(commandHits(*cable, 4, 60), section.target)) {
				return std::string{when} + ": " + name + " launches a section learned from a late device";
			}
			if (hitOn(laneHits(*s.kit.id(), *cable, 5, 61), rowInput.target)) {
				return std::string{when} + ": " + name + " sounds a kit row learned from a late device";
			}
			if (s.synth.midiInput.checkMatch(deluge::test::group_of(*cable), 6) != MIDIMatchType::NO_MATCH) {
				return std::string{when} + ": " + name + " plays a track whose input is a late device";
			}
		}
		return std::string{};
	};
	if (what.empty()) {
		what = silentElsewhere("before they are plugged in");
	}

	kLate.plugIn();
	kLateToSection.plugIn();
	refresh(what);
	deluge::midi::Device* plugged = deluge::bridge::find_cable(kLate.ref());
	deluge::midi::Device* pluggedToSection = deluge::bridge::find_cable(kLateToSection.ref());
	if (what.empty()
	    && (plugged == nullptr || plugged->attachment().slots == 0 || pluggedToSection == nullptr
	        || pluggedToSection->attachment().slots == 0)) {
		what = "a plugged-in device has no connected cable";
	}
	auto playsFromLate = [&](const char* when) {
		if (!hitOn(commandHits(*pluggedToSection, 4, 60), section.target)) {
			return std::string{when} + ": the late device does not launch its section";
		}
		if (!hitOn(laneHits(*s.kit.id(), *plugged, 5, 61), rowInput.target)) {
			return std::string{when} + ": the late device does not sound its kit row";
		}
		if (s.synth.midiInput.checkMatch(deluge::test::group_of(*plugged), 6) != MIDIMatchType::CHANNEL) {
			return std::string{when} + ": the late device does not play its track";
		}
		return std::string{};
	};
	if (what.empty()) {
		what = playsFromLate("plugged in");
	}
	if (what.empty()) {
		what = silentElsewhere("plugged in");
	}

	kLate.unplug();
	kLateToSection.unplug();
	refresh(what);
	if (what.empty() && (plugged->attachment().slots != 0 || pluggedToSection->attachment().slots != 0)) {
		what = "an unplugged device's cable is still connected";
	}
	if (what.empty()) {
		what = silentElsewhere("unplugged");
	}
	if (what.empty()
	    && (deluge::bridge::find_cable(kLate.ref()) != plugged
	        || deluge::bridge::find_cable(kLateToSection.ref()) != pluggedToSection)) {
		what = "an unplugged device's bindings no longer resolve to its cable";
	}
	kLate.plugIn();
	kLateToSection.plugIn();
	refresh(what);
	if (what.empty()) {
		what = playsFromLate("plugged back in");
	}
	kLate.unplug();
	kLateToSection.unplug();
	refresh(what);
	return what;
}

/// Which hosted devices are sent MIDI: none of the Synthstrom Foot Controller and the LUMI Keys BLOCK, which take no
/// MIDI from the Deluge, and any other device.
std::string hosted_send_policy_leg(Stage& /*s*/) {
	constexpr std::array<LateDevice, 3> kDevices{{
	    {.name = "Synthstrom MIDI Foot Controller", .product = 0x0df1, .slot = 3},
	    {.name = "LUMI Keys BLOCK", .product = 0x0df2, .slot = 4},
	    {.name = "MAPPING DISPATCH SEND POLICY", .product = 0x0df3, .slot = 5},
	}};
	constexpr std::array<bool, 3> kSent{false, false, true};
	for (const LateDevice& device : kDevices) {
		device.plugIn();
	}
	std::string what;
	for (size_t i = 0; i < kDevices.size(); i++) {
		// Sent to when the port's policy sends everything; its route can carry output either way (it has a cable
		// towards it), the policy alone deciding
		const deluge::midi::Device* port =
		    deluge::test::cable_device(connectedUSBMIDIDevices[0][kDevices[i].slot].connection, 0);
		const bool sent = port != nullptr && port->policy().sends == deluge::midi::Sends::Everything;
		const bool routed =
		    port != nullptr && !port->routes().entries().empty() && port->routes().entries().front().may_send;
		if (sent != kSent[i] && what.empty()) {
			what = std::string{kDevices[i].name} + (sent ? " is sent MIDI" : " is not sent MIDI");
		}
		if (!routed && what.empty()) {
			what = std::string{kDevices[i].name} + "'s route cannot carry output";
		}
	}
	for (const LateDevice& device : kDevices) {
		device.unplug();
	}
	return what;
}

/// MIDI thru forwards what arrived, as it arrived: a note-on of velocity 0 (played as a note-off) as a note-on, a
/// 1-byte message with the data bytes a DIN parser left in its buffer, an undefined system byte, and a clock. The
/// output trace records each, the system ones with their function in the channel field.
std::string thru_forwards_what_arrived_leg(Stage& /*s*/) {
	deluge::midi::Device& din = MIDIDeviceManager::dinMIDIPorts;
	const bool thru = din.settings().thru;
	const bool receive_clock = din.settings().receive_clock;
	din.settings().thru = true;
	din.settings().receive_clock = false;
	deluge::output_trace::midi.reset();
	midiEngine.midiMessageReceived(deluge::test::group_of(din), Message::note_on(15, 60, 0));
	midiEngine.midiMessageReceived(deluge::test::group_of(din), Message::from_status(0xF6, 0x12, 0x34));
	midiEngine.midiMessageReceived(deluge::test::group_of(din), Message::from_status(0xF9, 0, 0));
	midiEngine.midiMessageReceived(deluge::test::group_of(din), Message::clock());
	const deluge::output_trace::Digest sent = deluge::output_trace::midi;
	din.settings().thru = thru;
	din.settings().receive_clock = receive_clock;

	deluge::output_trace::Digest expected;
	for (const uint32_t word : {0x003C0F09u, 0x3412060Fu, 0x0000090Fu, 0x0000080Fu}) {
		expected.add(word);
	}
	if (sent.count != expected.count) {
		return "thru sent " + std::to_string(sent.count) + " messages, not " + std::to_string(expected.count);
	}
	if (sent.hash != expected.hash) {
		return "thru sent other words than those that arrived";
	}
	return {};
}

/// A binding learned from any device matches every cable: DIN, upstream USB and a hosted device.
std::string anyDeviceLeg(Stage& s) {
	const ControlsAddress kitKnobs{ControlsAddress::Kind::OUTPUT, *s.kit.id()};
	const Mapping section{.source = {.channel_or_zone = 7, .note_or_cc = 63},
	                      .target = deluge::project::SectionLaunchTarget{5}};
	const Mapping clip{.source = {.channel_or_zone = 8, .note_or_cc = 64},
	                   .target = deluge::project::ClipMuteTarget{s.song.live.clips.session_clips[0]->id()}};
	const Mapping knob{.source = {.channel_or_zone = 9, .note_or_cc = 10},
	                   .target = deluge::project::OwnerParamTarget{
	                       kitKnobs, knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)}};
	for (const Mapping& mapping : {section, clip, knob}) {
		if (!learn(s.song, mapping)) {
			return "a learn was refused";
		}
	}
	std::string what;
	kLate.plugIn();
	refresh(what);
	deluge::midi::Device* plugged = deluge::bridge::find_cable(kLate.ref());
	if (what.empty() && plugged == nullptr) {
		what = "the plugged-in device has no cable";
	}
	for (deluge::midi::Device* cable : {s.cables[0], s.cables[1], plugged}) {
		if (!what.empty()) {
			break;
		}
		const char* name = cable == s.cables[0] ? "DIN" : cable == s.cables[1] ? "upstream USB" : "the hosted device";
		if (!hitOn(commandHits(*cable, 7, 63), section.target)) {
			what = std::string{name} + " does not launch an any-device section";
		}
		else if (!hitOn(commandHits(*cable, 8, 64), clip.target)) {
			what = std::string{name} + " does not toggle an any-device clip";
		}
		else if (!hitOn(knobHits(kitKnobs, *cable, 9, 10), knob.target)) {
			what = std::string{name} + " does not move an any-device knob";
		}
	}
	kLate.unplug();
	refresh(what);
	return what;
}

/// A hibernated kit's row input and knobs do not match; waking the kit makes them match again.
std::string hibernationLeg(Stage& s) {
	static ParamManagerForTimeline kitParams;
	Instrument* kit = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	if (kit == nullptr) {
		return "no kit to put to sleep";
	}
	deluge::bridge::hold_params(*kit, nullptr, &kitParams, true);
	s.song.addOutput(kit);
	static_cast<Kit*>(kit)->addDrum(StorageManager::createNewDrum(DrumType::MIDI), &s.song);
	const uint32_t kitId = *kit->id();
	const ControlsAddress knobs{ControlsAddress::Kind::OUTPUT, kitId};
	const Mapping rowInput{
	    .source = {.channel_or_zone = 10, .note_or_cc = 65, .device = MidiDeviceRef{deluge::project::MidiDin{}}},
	    .target = deluge::project::LaneInputTarget{*static_cast<Kit*>(kit)->drum_at(0)->id()}};
	const Mapping knob{.source = {.channel_or_zone = 11, .note_or_cc = 20},
	                   .target = deluge::project::OwnerParamTarget{
	                       knobs, knobParam(params::UNPATCHED_DELAY_AMOUNT, params::Kind::UnpatchedGlobal)}};
	if (!learn(s.song, rowInput) || !learn(s.song, knob)) {
		return "a learn was refused";
	}
	deluge::midi::Device& din = *s.cables[0];
	std::string what;
	auto matches = [&](bool expected, const char* when) {
		refresh(what);
		if (!what.empty()) {
			return;
		}
		if (hitOn(laneHits(kitId, din, 10, 65), rowInput.target).has_value() != expected) {
			what = std::string{when} + (expected ? ": its row input does not match" : ": its row input matches");
		}
		else if (hitOn(knobHits(knobs, din, 11, 20), knob.target).has_value() != expected) {
			what = std::string{when} + (expected ? ": its knob does not match" : ": its knob matches");
		}
	};
	matches(true, "playing");
	kit->editedByUser = true;
	s.song.deleteOrHibernateOutput(kit);
	if (what.empty() && s.song.live.parked.parked().head() != kit) {
		what = "the kit did not hibernate";
	}
	matches(false, "hibernated");
	s.song.removeInstrumentFromHibernationList(kit);
	s.song.addOutput(kit);
	matches(true, "woken");
	return what;
}

/// A clip's mute command is offered at the clip's place in the session after the session's clips are reordered.
std::string sessionOrderLeg(Stage& s) {
	ClipArray& clips = s.song.live.clips.session_clips;
	const int32_t last = static_cast<int32_t>(clips.size()) - 1;
	const Mapping mute{.source = {.channel_or_zone = 12, .note_or_cc = 66},
	                   .target = deluge::project::ClipMuteTarget{clips[0]->id()}};
	if (!learn(s.song, mute)) {
		return "a learn was refused";
	}
	std::string what;
	clips.swapClips(0, last);
	deluge::model::clip_writes::adopt(s.song, *clips[0]);
	deluge::model::clip_writes::adopt(s.song, *clips[last]);
	refresh(what);
	const std::optional<Hit> hit = hitOn(commandHits(*s.cables[0], 12, 66), mute.target);
	if (what.empty() && (!hit || hit->ordinal != static_cast<uint32_t>(last))) {
		what = "the moved clip's mute is offered at " + (hit ? std::to_string(hit->ordinal) : std::string{"no place"})
		       + ", not its session index " + std::to_string(last);
	}
	clips.swapClips(0, last);
	deluge::model::clip_writes::adopt(s.song, *clips[0]);
	deluge::model::clip_writes::adopt(s.song, *clips[last]);
	refresh(what);
	return what;
}

/// A kit row's input is offered at its new place after a row before it is removed.
std::string rowRemovedLeg(Stage& s) {
	static ParamManagerForTimeline kitParams;
	Instrument* instrument = StorageManager::createNewInstrument(OutputType::KIT, &kitParams);
	if (instrument == nullptr) {
		return "no kit";
	}
	Kit& kit = *static_cast<Kit*>(instrument);
	deluge::bridge::hold_params(kit, nullptr, &kitParams, true);
	s.song.addOutput(&kit);
	Drum* removed = StorageManager::createNewDrum(DrumType::MIDI);
	Drum* kept = StorageManager::createNewDrum(DrumType::GATE);
	kit.addDrum(removed, &s.song);
	kit.addDrum(kept, &s.song);
	const Mapping input{
	    .source = {.channel_or_zone = 13, .note_or_cc = 67, .device = MidiDeviceRef{deluge::project::MidiDin{}}},
	    .target = deluge::project::LaneInputTarget{*kept->id()}};
	if (!learn(s.song, input)) {
		return "a learn was refused";
	}
	std::string what;
	kit.removeDrum(removed);
	refresh(what);
	const std::optional<Hit> hit = hitOn(laneHits(*kit.id(), *s.cables[0], 13, 67), input.target);
	if (what.empty() && (!hit || hit->ordinal != 0)) {
		what = "the remaining row's input is offered at "
		       + (hit ? std::to_string(hit->ordinal) : std::string{"no place"}) + ", not 0";
	}
	return what;
}

/// A new audio track made a clone of @p from, as an auto-overdub's clone of an audio track is: its knobs come from the
/// table's copy (cloneOutputMappings), none from the clone itself.
Output* audioClone(Song& song, Output& from) {
	std::vector<Output*> before;
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		before.push_back(o);
	}
	(void)song.createNewAudioOutput();
	Output* to = nullptr;
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (std::ranges::find(before, o) == before.end()) {
			to = o;
		}
	}
	if (from.type != OutputType::AUDIO || to == nullptr || to->type != OutputType::AUDIO) {
		return nullptr;
	}
	static_cast<AudioOutput*>(to)->cloneFrom(static_cast<AudioOutput*>(&from));
	return to;
}

/// An auto-overdub's clone of an audio track, made on the song's tick, which may be the audio tier: the table and the
/// device list are untouched until the app loop's refresh (which runs before any message is matched), and the refresh
/// leaves the table as a clone on the app loop would, the index offering the clone's knobs. The tick's own entry point
/// (AudioClip::cloneOutput) is reached only by linear recording starting on a pending overdub, so the leg makes the
/// same calls it makes: a new audio track cloned from its source, then cloneOutputMappings, inside the render block. A
/// full queue falls back to copying the clone's knobs from its source's.
std::string cloneLeg(Stage& s) {
	Output* from = nullptr;
	for (Output* o = s.song.live.media.first_output; o != nullptr && from == nullptr; o = o->next) {
		if (o->type == OutputType::AUDIO) {
			from = o;
		}
	}
	if (from == nullptr) {
		return "no audio track to clone";
	}
	const ControlsAddress fromKnobs{ControlsAddress::Kind::OUTPUT, *from->id()};
	const MidiDeviceRef unknown{deluge::project::MidiUsbDownstream{
	    .name = "MAPPING DISPATCH CLONE", .vendor_id = 0x1209, .product_id = 0x0de3}};
	if (!learn(s.song, Mapping{.source = {.channel_or_zone = 14,
	                                      .note_or_cc = 31,
	                                      .device = MidiDeviceRef{deluge::project::MidiDin{}}},
	                           .target = deluge::project::OwnerParamTarget{
	                               fromKnobs, knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)}})) {
		return "a learn was refused";
	}
	// A knob naming a device the Deluge does not know, written to the table alone as a load reads it before anything
	// projects it.
	s.song.project.mappings.learn(
	    Mapping{.source = {.channel_or_zone = 14, .note_or_cc = 30, .device = unknown},
		        .target = deluge::project::OwnerParamTarget{fromKnobs, knobParam(params::UNPATCHED_DELAY_AMOUNT,
		                                                                         params::Kind::UnpatchedGlobal)}},
	    deluge::edits::sink<deluge::project::MappingRecords>(s.song.project));
	std::string what;
	refresh(what);

	Output* to = audioClone(s.song, *from);
	if (to == nullptr) {
		return "no clone";
	}
	const ControlsAddress toKnobs{ControlsAddress::Kind::OUTPUT, *to->id()};
	MappingTable expected = s.song.project.mappings;
	expected.copy_params(*from->id(), *to->id(), deluge::project::kUnrecorded);
	const std::vector<Mapping> before{s.song.project.mappings.entries().begin(),
	                                  s.song.project.mappings.entries().end()};
	deluge::memory::noteRenderBlock(true); // the song's tick, on the render
	deluge::bridge::cloneOutputMappings(*from, *to, s.song);
	deluge::memory::noteRenderBlock(false);
	if (what.empty()
	    && !std::ranges::equal(before, std::vector<Mapping>{s.song.project.mappings.entries().begin(),
	                                                        s.song.project.mappings.entries().end()})) {
		what = "the clone wrote the table before the refresh";
	}
	if (what.empty() && deluge::bridge::find_cable(unknown) != nullptr) {
		what = "the clone made a device entry before the refresh";
	}
	if (what.empty()
	    && !hitOn(knobHits(fromKnobs, *s.cables[0], 14, 31),
	              deluge::project::OwnerParamTarget{
	                  fromKnobs, knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)})) {
		what = "the source's knob stopped matching";
	}
	if (what.empty() && !deluge::mappingIndexStale()) {
		what = "the clone left nothing for the refresh";
	}
	refresh(what);
	const std::vector<Mapping> after{s.song.project.mappings.entries().begin(),
	                                 s.song.project.mappings.entries().end()};
	if (what.empty()
	    && !std::ranges::equal(after, std::vector<Mapping>{expected.entries().begin(), expected.entries().end()})) {
		what = "after the refresh the table is not what a clone on the app loop makes";
	}
	deluge::midi::Device* made = deluge::bridge::find_cable(unknown);
	if (what.empty() && (made == nullptr || made->attachment().slots != 0)) {
		what = "the refresh made no unconnected entry for the device";
	}
	if (what.empty() && made != nullptr
	    && !hitOn(knobHits(toKnobs, *made, 14, 30),
	              deluge::project::OwnerParamTarget{
	                  toKnobs, knobParam(params::UNPATCHED_DELAY_AMOUNT, params::Kind::UnpatchedGlobal)})) {
		what = "the index does not offer the clone's knob on the device's entry";
	}
	if (what.empty()
	    && !hitOn(knobHits(toKnobs, *s.cables[0], 14, 31),
	              deluge::project::OwnerParamTarget{
	                  toKnobs, knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)})) {
		what = "the index does not offer the clone's knob";
	}

	// A full queue: the clone's knobs are copied from its source's.
	Output* overflowed = audioClone(s.song, *from);
	if (what.empty() && overflowed == nullptr) {
		what = "no second clone";
	}
	if (what.empty()) {
		deluge::memory::noteRenderBlock(true);
		for (size_t i = 0; i < deluge::bridge::kPendingMappingOps; i++) {
			deluge::bridge::cloneOutputMappings(*to, *to, s.song);
		}
		deluge::bridge::cloneOutputMappings(*from, *overflowed, s.song);
		deluge::memory::noteRenderBlock(false);
		refresh(what);
		const ControlsAddress overflowedKnobs{ControlsAddress::Kind::OUTPUT, *overflowed->id()};
		std::vector<Mapping> wanted = s.song.project.mappings.params_of(fromKnobs);
		for (Mapping& knob : wanted) {
			std::get<deluge::project::OwnerParamTarget>(knob.target).owner = overflowedKnobs;
		}
		if (what.empty() && (wanted.empty() || s.song.project.mappings.params_of(overflowedKnobs) != wanted)) {
			what = "after a full queue the clone's knobs are not its source's";
		}
	}
	return what;
}

/// Writes the render makes to the table are held for the app loop and land in order. A pending overdub deleted on the
/// song's tick (Song::deletePendingOverdubs, as Session's launch handling calls it) is noted for the next commit, which
/// removes it; its clip's mute command stays in the table until the refresh drops it. A clone held and then a forget of
/// the clone end with the clone's knobs gone.
std::string renderWritesLeg(Stage& s) {
	ClipArray& clips = s.song.live.clips.session_clips;
	Clip* clip = clips[1];
	const deluge::project::ClipMuteTarget mute{clip->id()};
	if (!learn(s.song, Mapping{.source = {.channel_or_zone = 15, .note_or_cc = 70}, .target = mute})) {
		return "a learn was refused";
	}
	std::string what;
	refresh(what);
	clip->isPendingOverdub = true;
	deluge::memory::noteRenderBlock(true); // the song's tick, on the render
	(void)s.song.deletePendingOverdubs();
	deluge::memory::noteRenderBlock(false);
	if (what.empty() && !deluge::channel::dropped(*clip)) {
		what = "the render did not note the pending overdub for removal";
	}
	if (what.empty() && s.song.project.mappings.find(mute) == nullptr) {
		what = "the render wrote the table: the deleted clip's mute command is gone before the refresh";
	}
	deluge::channel::remove_dropped_clips(s.song); // the app loop's job start removes it
	if (what.empty() && std::ranges::find(clips, clip) != clips.end()) {
		what = "the commit did not remove the pending overdub";
	}
	if (what.empty() && !deluge::mappingIndexStale()) {
		what = "the delete left nothing for the refresh";
	}
	refresh(what);
	if (what.empty() && s.song.project.mappings.find(mute) != nullptr) {
		what = "the refresh did not drop the deleted clip's mute command";
	}

	Output* from = nullptr;
	for (Output* o = s.song.live.media.first_output; o != nullptr && from == nullptr; o = o->next) {
		if (o->type == OutputType::AUDIO) {
			from = o;
		}
	}
	if (what.empty()
	    && (from == nullptr
	        || !learn(s.song, Mapping{.source = {.channel_or_zone = 15, .note_or_cc = 71},
	                                  .target = deluge::project::OwnerParamTarget{
	                                      {ControlsAddress::Kind::OUTPUT, *from->id()},
	                                      knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)}}))) {
		what = "no audio track learned a knob";
	}
	Output* to = from != nullptr ? audioClone(s.song, *from) : nullptr;
	if (what.empty() && to == nullptr) {
		what = "no audio track with knobs to clone";
	}
	if (what.empty()) {
		deluge::memory::noteRenderBlock(true);
		deluge::bridge::cloneOutputMappings(*from, *to, s.song);
		deluge::bridge::forgetOutputMappings(s.song, *to->id());
		deluge::memory::noteRenderBlock(false);
		refresh(what);
		if (what.empty() && !s.song.project.mappings.params_of({ControlsAddress::Kind::OUTPUT, *to->id()}).empty()) {
			what = "a clone held before a forget of it left its knobs in the table";
		}
	}
	return what;
}

/// A rebuild of the index made directly (a preset change projects its new instrument and rebuilds) while the render
/// holds a write leaves nothing waiting: the held write lands and the index is current, so the next refresh has
/// nothing to do and offers nothing the write dropped.
std::string rebuildDrainsLeg(Stage& s) {
	Clip* clip = s.song.live.clips.session_clips[0];
	const deluge::project::ClipMuteTarget mute{clip->id()};
	if (!learn(s.song, Mapping{.source = {.channel_or_zone = 12, .note_or_cc = 50}, .target = mute})) {
		return "a learn was refused";
	}
	std::string what;
	refresh(what);
	deluge::memory::noteRenderBlock(true); // the song's tick, on the render
	deluge::bridge::forgetClipMappings(s.song, clip->id());
	deluge::memory::noteRenderBlock(false);
	deluge::bridge::projectOutputMappings(s.song, *s.synth.id());
	if (what.empty() && deluge::mappingIndexStale()) {
		what = "a direct rebuild left the index marked stale";
	}
	if (what.empty() && s.song.project.mappings.find(mute) != nullptr) {
		what = "a direct rebuild left a held write waiting: the forgotten clip's mute command is still in the table";
	}
	refresh(what);
	if (what.empty() && s.song.project.mappings.find(mute) != nullptr) {
		what = "a held write was stranded past the refresh: the forgotten clip's mute command is still in the table";
	}
	if (what.empty() && hitOn(commandHits(*s.cables[0], 12, 50), mute)) {
		what = "the index still offers the forgotten clip's mute command";
	}

	// The rebuild itself, with no writer before it to apply the held write.
	if (what.empty() && !learn(s.song, Mapping{.source = {.channel_or_zone = 12, .note_or_cc = 50}, .target = mute})) {
		what = "a second learn was refused";
	}
	refresh(what);
	deluge::memory::noteRenderBlock(true);
	deluge::bridge::forgetClipMappings(s.song, clip->id());
	deluge::memory::noteRenderBlock(false);
	deluge::midi::rebuildMappingIndex(s.song);
	refresh(what);
	if (what.empty() && s.song.project.mappings.find(mute) != nullptr) {
		what = "a rebuild cleared the stale mark over a held write: the forgotten clip's mute command is still in the "
		       "table";
	}
	return what;
}

/// An overdub's clone of an audio track made on the app loop (linear recording begun by the record or play button,
/// through Session::resetPlayPos) writes the table at once: the queue is the render's alone. The leg makes the calls
/// AudioClip::cloneOutput makes, on the app loop.
std::string appLoopCloneLeg(Stage& s) {
	Output* from = nullptr;
	for (Output* o = s.song.live.media.first_output; o != nullptr && from == nullptr; o = o->next) {
		if (o->type == OutputType::AUDIO) {
			from = o;
		}
	}
	if (from == nullptr) {
		return "no audio track to clone";
	}
	const ControlsAddress fromKnobs{ControlsAddress::Kind::OUTPUT, *from->id()};
	const deluge::project::OwnerParamTarget knob{fromKnobs,
	                                             knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)};
	if (!learn(s.song, Mapping{.source = {.channel_or_zone = 13, .note_or_cc = 40}, .target = knob})) {
		return "a learn was refused";
	}
	std::string what;
	refresh(what);
	Output* to = audioClone(s.song, *from);
	if (to == nullptr) {
		return "no clone";
	}
	const ControlsAddress toKnobs{ControlsAddress::Kind::OUTPUT, *to->id()};
	MappingTable expected = s.song.project.mappings;
	expected.copy_params(*from->id(), *to->id(), deluge::project::kUnrecorded);
	deluge::bridge::cloneOutputMappings(*from, *to, s.song);
	if (what.empty() && s.song.project.mappings.params_of(toKnobs) != expected.params_of(toKnobs)) {
		what = "a clone on the app loop was held for the refresh: the table does not hold the clone's knobs at once";
	}
	refresh(what);
	if (what.empty()
	    && !hitOn(knobHits(toKnobs, *s.cables[0], 13, 40), deluge::project::OwnerParamTarget{toKnobs, knob.param})) {
		what = "the index does not offer the clone's knob";
	}
	return what;
}

/// A write the render held for the outgoing song never lands on the incoming one, even when the tick makes it after
/// the swap dropped the queue and before the incoming song is current.
std::string songSwapLeg(Stage& s) {
	Clip* clip = s.song.live.clips.session_clips[0];
	const deluge::project::ClipMuteTarget mute{clip->id()};
	const Mapping command{.source = {.channel_or_zone = 11, .note_or_cc = 52}, .target = mute};
	if (!learn(s.song, command)) {
		return "a learn was refused";
	}
	std::string what;
	refresh(what);
	Song* incoming = loadSong(kSongText, stderr);
	deluge::test::make_current(&s.song);
	if (incoming == nullptr) {
		return "the incoming song did not load";
	}
	incoming->project.mappings.learn(command,
	                                 deluge::edits::sink<deluge::project::MappingRecords>(
	                                     incoming->project)); // the same clip id, learned in the incoming song too
	// The swap's own steps, with the song's tick between dropping the queue and the incoming song becoming current.
	deluge::bridge::discardPendingMappingOps();
	deluge::memory::noteRenderBlock(true);
	deluge::bridge::forgetClipMappings(s.song, clip->id());
	deluge::memory::noteRenderBlock(false);
	deluge::test::make_current(incoming);
	deluge::markMappingIndexStale();
	refresh(what);
	if (what.empty() && incoming->project.mappings.find(mute) == nullptr) {
		what = "a write the render held for the outgoing song landed on the incoming one";
	}
	deluge::test::make_current(&s.song);
	deluge::markMappingIndexStale();
	refresh(what);
	return what;
}

// ---- The dispatch: what a learned binding does when its message arrives ----

/// Send a message in through the app's MIDI input, as one arriving on @p cable is.
void send(deluge::midi::Device& cable, const Message& message) {
	midiEngine.midiMessageReceived(deluge::test::group_of(cable), message);
}

/// The session's clips and whether each plays, put back as they were when it goes out of scope.
class SessionPlaying {
public:
	explicit SessionPlaying(Song& song) {
		for (Clip* clip : song.live.clips.session_clips) {
			clips_.emplace_back(clip, clip->activeIfNoSolo);
		}
	}
	SessionPlaying(const SessionPlaying&) = delete;
	SessionPlaying& operator=(const SessionPlaying&) = delete;
	~SessionPlaying() {
		for (auto [clip, active] : clips_) {
			clip->activeIfNoSolo = active;
			clip->armState = ArmState::OFF;
		}
	}

private:
	std::vector<std::pair<Clip*, bool>> clips_;
};

/// The session clips the dispatch legs drive: the synth's two, another synth's, the MIDI track's and the kit's. A leg
/// sets which play before it sends a message whose effect depends on it.
struct DispatchClips {
	Clip* z{};   ///< the synth's first, in section 0
	Clip* s{};   ///< the synth's second, in section 1
	Clip* x{};   ///< the other synth's, in section 0
	Clip* y{};   ///< the MIDI track's, in section 1
	Clip* kit{}; ///< the kit's, its active clip, in section 2
};

/// The fixture's dispatch clips, or nullopt when the session is not the fixture's (a leg that deletes a session clip
/// runs after the dispatch legs).

std::optional<DispatchClips> dispatchClips(Stage& s) {
	DispatchClips c;
	for (Clip* clip : s.song.live.clips.session_clips) {
		if (clip->output == &s.synth) {
			(c.z == nullptr ? c.z : c.s) = clip;
		}
		else if (clip->output->type == OutputType::SYNTH && c.x == nullptr) {
			c.x = clip;
		}
		else if (clip->output->type == OutputType::MIDI_OUT && c.y == nullptr) {
			c.y = clip;
		}
		else if (clip->output == &s.kit) {
			c.kit = clip;
		}
	}
	if (c.z == nullptr || c.s == nullptr || c.x == nullptr || c.y == nullptr || c.kit == nullptr
	    || s.kit.getActiveClip() != c.kit) {
		return std::nullopt;
	}
	return c;
}

/// A note learned to a session clip's mute toggles the clip; its note-off does not.
std::string clipToggleLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 72},
	                    .target = deluge::project::ClipMuteTarget{c->x->id()}})) {
		return "a learn was refused";
	}
	c->x->activeIfNoSolo = false;
	send(*s.cables[0], Message::note_on(0, 72, 100));
	if (!c->x->activeIfNoSolo) {
		return "the note did not start the clip";
	}
	send(*s.cables[0], Message::note_off(0, 72, 0));
	if (!c->x->activeIfNoSolo) {
		return "the note-off stopped the clip";
	}
	send(*s.cables[0], Message::note_on(0, 72, 100));
	if (c->x->activeIfNoSolo) {
		return "the second note did not stop the clip";
	}
	return {};
}

/// A note learned to a section launches it: its clips play and the others stop.
std::string sectionArmLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 73},
	                    .target = deluge::project::SectionLaunchTarget{1}})) {
		return "a learn was refused";
	}
	send(*s.cables[0], Message::note_on(0, 73, 100));
	if (!c->s->activeIfNoSolo || !c->y->activeIfNoSolo) {
		return "the section's clips do not play";
	}
	if (c->z->activeIfNoSolo || c->x->activeIfNoSolo || c->kit->activeIfNoSolo) {
		return "a clip of another section still plays";
	}
	return {};
}

/// The kit clip's row for the kit's first row.
NoteRow* firstRowOf(Stage& s, Clip& kitClip) {
	return static_cast<InstrumentClip&>(kitClip).getNoteRowForDrum(s.kit.drum_at(0));
}

/// A note learned to a kit row's mute mutes the row in the kit's clip, and unmutes it again.
std::string rowMuteLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	NoteRow* row = firstRowOf(s, *c->kit);
	if (row == nullptr || row->muted()) {
		return "the kit clip has no unmuted row for the kit's first row";
	}
	if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 74},
	                    .target = deluge::project::DrumMuteTarget{*s.kit.drum_at(0)->id()}})) {
		return "a learn was refused";
	}
	send(*s.cables[0], Message::note_on(0, 74, 100));
	if (!row->muted()) {
		return "the note did not mute the row";
	}
	send(*s.cables[0], Message::note_off(0, 74, 0));
	if (!row->muted()) {
		return "the note-off unmuted the row";
	}
	send(*s.cables[0], Message::note_on(0, 74, 100));
	if (row->muted()) {
		return "the second note did not unmute the row";
	}
	return {};
}

/// A note learned to a kit row's input sounds the row, and its note-off stops it.
std::string rowSoundLeg(Stage& s) {
	Drum* drum = s.kit.drum_at(0);
	if (!learn(s.song,
	           {.source = {.channel_or_zone = 0, .note_or_cc = 75, .device = MidiDeviceRef{deluge::project::MidiDin{}}},
	            .target = deluge::project::LaneInputTarget{*drum->id()}})) {
		return "a learn was refused";
	}
	if (drum->auditioned) {
		return "the row sounds before its note";
	}
	send(*s.cables[1], Message::note_on(0, 75, 100));
	if (drum->auditioned) {
		return "a note from another device sounded the row";
	}
	send(*s.cables[0], Message::note_on(0, 75, 100));
	if (!drum->auditioned) {
		return "the note did not sound the row";
	}
	send(*s.cables[0], Message::note_off(0, 75, 0));
	if (drum->auditioned) {
		return "the note-off did not stop the row";
	}
	return {};
}

/// A CC learned to a knob moves its param.
std::string knobLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	const MIDITakeoverMode takeover = midiEngine.midiTakeover;
	midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
	// A knob before it, on another CC, so the moved knob is not the owner's first.
	for (const auto& [cc, param] : {std::pair{21, params::LOCAL_PAN}, std::pair{20, params::LOCAL_LPF_FREQ}}) {
		if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = static_cast<uint8_t>(cc)},
		                    .target = deluge::project::OwnerParamTarget{{ControlsAddress::Kind::OUTPUT, *s.synth.id()},
		                                                                knobParam(param)}})) {
			midiEngine.midiTakeover = takeover;
			return "a learn was refused";
		}
	}
	Clip* active = s.synth.getActiveClip();
	if (active == nullptr) {
		midiEngine.midiTakeover = takeover;
		return "the synth has no clip";
	}
	PatchedParamSet& patched = *active->paramManager.getPatchedParamSet();
	const int32_t freq = deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ);
	const int32_t pan = deluge::players::shownValue(patched, params::LOCAL_PAN);
	std::string what;
	// A value in the middle of the range: absolute, whether or not the knob was learned as sending relative changes.
	send(*s.cables[0], Message::control_change(0, 20, 32));
	if (deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ) == freq) {
		what = "the CC did not move its knob's param";
	}
	else if (deluge::players::shownValue(patched, params::LOCAL_PAN) != pan) {
		what = "the CC moved another knob's param";
	}
	// Its top is what the CC at 127 leaves, whatever the fixture started at: a second round lands on the same value.
	send(*s.cables[0], Message::control_change(0, 20, 127));
	const int32_t top = deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ);
	send(*s.cables[0], Message::control_change(0, 20, 32));
	const int32_t middle = deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ);
	send(*s.cables[0], Message::control_change(0, 20, 127));
	if (what.empty() && middle == top) {
		what = "the CC in the middle left the param at its top";
	}
	else if (what.empty() && deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ) != top) {
		what = "the CC at its top did not put the param back at its top";
	}
	midiEngine.midiTakeover = takeover;
	return what;
}

/// A CC on cable 0, channel 0, learned to @p target moves the param @p read reads: the CC in the middle moves it off
/// where it started, and the CC at its top puts it where the first one at its top left it, however many rounds.
/// @return What went wrong, or empty.
template <typename Read>
std::string ccMovesParam(Stage& s, const MappingTarget& target, uint8_t cc, Read&& read) {
	const MIDITakeoverMode takeover = midiEngine.midiTakeover;
	midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
	std::string what;
	if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = cc}, .target = target})) {
		what = "a learn was refused";
	}
	else {
		const int32_t start = read();
		// A value in the middle of the range: absolute, whether or not the knob was learned as relative.
		send(*s.cables[0], Message::control_change(0, cc, 32));
		const int32_t middle = read();
		send(*s.cables[0], Message::control_change(0, cc, 127));
		const int32_t top = read();
		send(*s.cables[0], Message::control_change(0, cc, 32));
		const int32_t again = read();
		send(*s.cables[0], Message::control_change(0, cc, 127));
		if (middle == start && middle == top) {
			what = "the CC did not move its knob's param";
		}
		else if (middle == top || again != middle) {
			what = "the CC in the middle did not move the param off its top";
		}
		else if (read() != top) {
			what = "the CC at its top did not put the param back at its top";
		}
	}
	midiEngine.midiTakeover = takeover;
	return what;
}

/// A CC learned to a sound kit row's knob (a drum owner's) moves the row's param in the kit clip.
std::string drumKnobLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	NoteRow* row = firstRowOf(s, *c->kit);
	if (row == nullptr || s.kit.drum_at(0)->type != DrumType::SOUND) {
		return "the kit's first row is not a sound row of the kit clip";
	}
	return ccMovesParam(
	    s,
	    deluge::project::OwnerParamTarget{{ControlsAddress::Kind::DRUM, *s.kit.drum_at(0)->id()},
		                                  knobParam(params::LOCAL_LPF_FREQ)},
	    30,
	    [&] { return deluge::players::shownValue(*row->paramManager.getPatchedParamSet(), params::LOCAL_LPF_FREQ); });
}

/// A CC learned to a kit's own knob (an output owner of global params) moves the kit clip's param.
std::string kitKnobLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	return ccMovesParam(
	    s,
	    deluge::project::OwnerParamTarget{{ControlsAddress::Kind::OUTPUT, *s.kit.id()},
		                                  knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)},
	    31, [&] {
		    return deluge::players::shownValue(*c->kit->paramManager.getUnpatchedParamSet(),
			                                   params::UNPATCHED_LPF_FREQ);
	    });
}

/// A CC learned to the song's knob moves the song's param.
std::string songKnobLeg(Stage& s) {
	return ccMovesParam(
	    s,
	    deluge::project::OwnerParamTarget{{ControlsAddress::Kind::SONG, 0},
		                                  knobParam(params::UNPATCHED_LPF_FREQ, params::Kind::UnpatchedGlobal)},
	    32, [&] {
		    return deluge::players::shownValue(*s.song.paramManager.getUnpatchedParamSet(), params::UNPATCHED_LPF_FREQ);
	    });
}

/// A pitch bend learned to a knob (CC number 128) sets its param from the 14-bit value, and no other knob's.
std::string pitchBendKnobLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	const ControlsAddress owner{ControlsAddress::Kind::OUTPUT, *s.synth.id()};
	if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 128},
	                    .target = deluge::project::OwnerParamTarget{owner, knobParam(params::LOCAL_PAN)}})) {
		return "a learn was refused";
	}
	Clip* active = s.synth.getActiveClip();
	if (active == nullptr) {
		return "the synth has no clip";
	}
	PatchedParamSet& patched = *active->paramManager.getPatchedParamSet();
	const int32_t freq = deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ);
	// The 14-bit value (data1 low, data2 high) scaled over the whole range.
	const auto expected = [](uint8_t low, uint8_t high) {
		const uint32_t value14 = uint32_t{low} | (uint32_t{high} << 7);
		return static_cast<int32_t>((value14 << 18) - 0x80000000u);
	};
	send(*s.cables[0], Message::pitch_bend(0, 0x10 | (0x60 << 7)));
	if (deluge::players::shownValue(patched, params::LOCAL_PAN) != expected(0x10, 0x60)) {
		return "the pitch bend did not set its knob's param";
	}
	send(*s.cables[0], Message::pitch_bend(0, 0));
	if (deluge::players::shownValue(patched, params::LOCAL_PAN) != expected(0, 0)) {
		return "the pitch bend at its bottom did not put the param at its bottom";
	}
	send(*s.cables[0], Message::pitch_bend(1, 0x10 | (0x60 << 7)));
	if (deluge::players::shownValue(patched, params::LOCAL_PAN) != expected(0, 0)) {
		return "a pitch bend on another channel moved the param";
	}
	if (deluge::players::shownValue(patched, params::LOCAL_LPF_FREQ) != freq) {
		return "the pitch bend moved another param";
	}
	return {};
}

/// A program change learned to a section arms it, as a note does; another program does not, and nor does a note of the
/// same number.
std::string programChangeLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	if (!learn(s.song, {.source = {.channel_or_zone = static_cast<uint8_t>(IS_A_PC), .note_or_cc = 9},
	                    .target = deluge::project::SectionLaunchTarget{1}})) {
		return "a learn was refused";
	}
	const auto sectionPlays = [&] { return c->s->activeIfNoSolo && c->y->activeIfNoSolo; };
	if (sectionPlays()) {
		return "the section plays before its program";
	}
	send(*s.cables[0], Message::program_change(0, 8));
	send(*s.cables[0], Message::note_on(0, 9, 100));
	if (sectionPlays()) {
		return "another program, or a note of its number, launched the section";
	}
	send(*s.cables[0], Message::program_change(0, 9));
	if (!sectionPlays()) {
		return "the program did not launch the section";
	}
	if (c->z->activeIfNoSolo || c->x->activeIfNoSolo || c->kit->activeIfNoSolo) {
		return "a clip of another section still plays";
	}
	return {};
}

/// A CC learned to a clip's mute toggles the clip when its value is above zero, and not at zero.
std::string ccClipToggleLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	if (!learn(s.song, {.source = {.channel_or_zone = static_cast<uint8_t>(IS_A_CC), .note_or_cc = 33},
	                    .target = deluge::project::ClipMuteTarget{c->x->id()}})) {
		return "a learn was refused";
	}
	c->x->activeIfNoSolo = false;
	send(*s.cables[0], Message::control_change(0, 33, 0));
	if (c->x->activeIfNoSolo) {
		return "the CC at zero started the clip";
	}
	send(*s.cables[0], Message::control_change(0, 33, 100));
	if (!c->x->activeIfNoSolo) {
		return "the CC above zero did not start the clip";
	}
	send(*s.cables[0], Message::control_change(0, 33, 0));
	if (!c->x->activeIfNoSolo) {
		return "the CC at zero stopped the clip";
	}
	send(*s.cables[0], Message::control_change(0, 33, 1));
	if (c->x->activeIfNoSolo) {
		return "the next CC above zero did not stop the clip";
	}
	return {};
}

/// The input zones of a cable, put back as they were when it goes out of scope.
class ZonesSet {
public:
	ZonesSet(deluge::midi::Device& cable, uint8_t lower_last)
	    : cable_{cable}, saved_{cable.expression_config().zones(deluge::midi::Direction::In)} {
		deluge::test::set_zones(cable_, deluge::midi::Direction::In, lower_last, saved_.upper_last_member());
	}
	ZonesSet(const ZonesSet&) = delete;
	ZonesSet& operator=(const ZonesSet&) = delete;
	~ZonesSet() {
		deluge::test::set_zones(cable_, deluge::midi::Direction::In, saved_.lower_last_member(),
		                        saved_.upper_last_member());
	}

private:
	deluge::midi::Device& cable_;
	deluge::midi::MpeZones saved_;
};

/// A section and a clip learned on the lower zone answer a note on the zone's master and on a member.
std::string zoneMappingLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	const ZonesSet zones{*s.cables[0], 4};
	if (!learn(s.song, {.source = {.channel_or_zone = MIDI_CHANNEL_MPE_LOWER_ZONE, .note_or_cc = 74},
	                    .target = deluge::project::SectionLaunchTarget{1}})
	    || !learn(s.song, {.source = {.channel_or_zone = MIDI_CHANNEL_MPE_LOWER_ZONE, .note_or_cc = 75},
	                       .target = deluge::project::ClipMuteTarget{c->x->id()}})) {
		return "a learn was refused";
	}
	send(*s.cables[0], Message::note_on(0, 74, 100));
	if (!c->s->activeIfNoSolo || !c->y->activeIfNoSolo) {
		return "the zone's master did not launch the section";
	}
	c->x->activeIfNoSolo = false;
	send(*s.cables[0], Message::note_on(2, 75, 100));
	if (!c->x->activeIfNoSolo) {
		return "a member's note did not start the clip";
	}
	return {};
}

/// A section learned on a CC on channel 0 still launches when channel 0 has become the lower zone's master.
std::string plainCcJoinsZoneLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	if (!learn(s.song, {.source = {.channel_or_zone = static_cast<uint8_t>(IS_A_CC), .note_or_cc = 34},
	                    .target = deluge::project::SectionLaunchTarget{1}})) {
		return "a learn was refused";
	}
	const ZonesSet zones{*s.cables[0], 4};
	send(*s.cables[0], Message::control_change(0, 34, 100));
	if (!c->s->activeIfNoSolo || !c->y->activeIfNoSolo) {
		return "the CC on the now-master channel did not launch the section";
	}
	return {};
}

/// A note learned to a section and to a clip launches the section, then toggles the clip: the clip, of another section,
/// plays.
std::string sectionAndClipLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	for (const MappingTarget& target : {MappingTarget{deluge::project::SectionLaunchTarget{2}},
	                                    MappingTarget{deluge::project::ClipMuteTarget{c->x->id()}}}) {
		if (!learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 76}, .target = target})) {
			return "a learn was refused";
		}
	}
	send(*s.cables[0], Message::note_on(0, 76, 100));
	if (!c->kit->activeIfNoSolo) {
		return "the section did not launch";
	}
	if (!c->x->activeIfNoSolo) {
		return "the clip was not toggled after the section launched";
	}
	if (c->z->activeIfNoSolo) {
		return "the section's launch did not stop the other clips";
	}
	return {};
}

/// A clip toggle that changes the session mid-loop: toggling a clip recording linearly deletes its pending overdub,
/// which sits below it and is learned to the same note. Every other learned clip is toggled once and the deleted one
/// never. Then, two clips of one track learned to one note toggle in the session's order from its end: the later one
/// starts and the first, started after it, stops it.
std::string sessionChangesMidLoopLeg(Stage& s) {
	const std::optional<DispatchClips> c = dispatchClips(s);
	if (!c) {
		return "the song's session is not the fixture's";
	}
	SessionPlaying restore{s.song};
	const SessionLayoutType layout = s.song.persistentView.sessionLayout;
	const int32_t scroll = s.song.persistentView.songViewYScroll;
	s.song.persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	Clip* pending = s.song.createPendingNextOverdubBelowClip(
	    c->s, s.song.live.clips.session_clips.getIndexForClip(c->s), OverDubType::Normal);
	s.song.persistentView.sessionLayout = layout;
	if (pending == nullptr || pending == c->s || !pending->isPendingOverdub) {
		return "no pending overdub was made";
	}
	c->s->activeIfNoSolo = false;
	c->x->activeIfNoSolo = false;
	c->y->activeIfNoSolo = false;
	const uint32_t pendingId = pending->id();
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	(void)c->s->beginLinearRecording(setupModelStackWithTimelineCounter(modelStackMemory, &s.song, c->s), 0);
	c->s->armState = ArmState::ON_NORMAL;
	std::string what;
	for (Clip* clip : {c->s, pending, c->x, c->y}) {
		if (what.empty()
		    && !learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 70},
		                       .target = deluge::project::ClipMuteTarget{clip->id()}})) {
			what = "a learn was refused";
		}
	}
	if (what.empty()) {
		send(*s.cables[0], Message::note_on(0, 70, 100));
		bool pendingGone = true;
		for (Clip* clip : AllClips::everywhere(&s.song)) {
			pendingGone = pendingGone && clip->id() != pendingId;
		}
		if (!pendingGone) {
			what = "the recording clip's toggle did not delete its pending overdub";
		}
		else if (c->s->armState != ArmState::OFF || c->s->activeIfNoSolo) {
			what = "the recording clip was not toggled once";
		}
		else if (!c->x->activeIfNoSolo || !c->y->activeIfNoSolo) {
			what = "a clip learned to the note was not toggled once";
		}
	}
	c->s->abortRecording();
	s.song.persistentView.songViewYScroll = scroll;

	if (what.empty()) {
		c->z->activeIfNoSolo = false;
		for (Clip* clip : {c->z, c->s}) {
			if (what.empty()
			    && !learn(s.song, {.source = {.channel_or_zone = 0, .note_or_cc = 71},
			                       .target = deluge::project::ClipMuteTarget{clip->id()}})) {
				what = "a learn was refused";
			}
		}
		if (what.empty()) {
			send(*s.cables[0], Message::note_on(0, 71, 100));
			if (!c->z->activeIfNoSolo || c->s->activeIfNoSolo) {
				what = "one track's clips were not toggled from the session's end: the first does not play";
			}
		}
	}
	return what;
}

/// Run the legs on @p f's song, each from an empty table; their failures, printed to @p io.
int32_t runLegs(const Fixture& f, std::array<deluge::midi::Device*, 2> cables, deluge::scenarios::driver::Io io) {
	Song& song = *f.song;
	Kit* kit = nullptr;
	Instrument* synth = nullptr;
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (o->type == OutputType::KIT && kit == nullptr) {
			kit = static_cast<Kit*>(o);
		}
		if (o->type == OutputType::SYNTH && synth == nullptr) {
			synth = static_cast<Instrument*>(o);
		}
	}
	if (kit == nullptr || synth == nullptr) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL the legs have no kit or synth\n");
		return 1;
	}
	const bool differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
	MIDIDeviceManager::differentiatingInputsByDevice = true;
	Stage stage{song, *kit, *synth, cables};
	constexpr std::array<std::pair<const char*, std::string (*)(Stage&)>, 27> kLegs{{
	    {"dispatch-clip-toggle", clipToggleLeg},
	    {"dispatch-zone-mapping", zoneMappingLeg},
	    {"dispatch-plain-cc-joins-zone", plainCcJoinsZoneLeg},
	    {"dispatch-cc-clip-toggle", ccClipToggleLeg},
	    {"dispatch-section-arm", sectionArmLeg},
	    {"dispatch-program-change", programChangeLeg},
	    {"dispatch-row-mute", rowMuteLeg},
	    {"dispatch-row-sound", rowSoundLeg},
	    {"dispatch-knob", knobLeg},
	    {"dispatch-pitch-bend-knob", pitchBendKnobLeg},
	    {"dispatch-drum-knob", drumKnobLeg},
	    {"dispatch-kit-knob", kitKnobLeg},
	    {"dispatch-song-knob", songKnobLeg},
	    {"dispatch-section-and-clip", sectionAndClipLeg},
	    {"dispatch-session-changes-mid-loop", sessionChangesMidLoopLeg},
	    {"late-device", lateDeviceLeg},
	    {"hosted-send-policy", hosted_send_policy_leg},
	    {"thru-forwards-what-arrived", thru_forwards_what_arrived_leg},
	    {"any-device", anyDeviceLeg},
	    {"hibernation", hibernationLeg},
	    {"session-order", sessionOrderLeg},
	    {"row-removed", rowRemovedLeg},
	    {"clone", cloneLeg},
	    {"render-writes", renderWritesLeg},
	    {"rebuild-drains", rebuildDrainsLeg},
	    {"app-loop-clone", appLoopCloneLeg},
	    {"song-swap", songSwapLeg},
	}};
	int32_t failures = 0;
	for (const auto& [name, leg] : kLegs) {
		install(f, MappingTable{});
		const std::string what = leg(stage);
		if (what.empty()) {
			std::fprintf(io.out, "MAPPING-DISPATCH leg %s ok\n", name);
		}
		else {
			std::fprintf(io.err, "MAPPING-DISPATCH FAIL leg %s: %s\n", name, what.c_str());
			std::fprintf(io.out, "MAPPING-DISPATCH leg %s FAILED\n", name);
			failures++;
		}
	}
	MIDIDeviceManager::differentiatingInputsByDevice = differentiating;
	install(f, MappingTable{});
	return failures;
}

int mapping_dispatch_main(int /*argc*/, char** /*argv*/, deluge::scenarios::driver::Io io) {
	Fixture f;
	f.song = loadSong(kSongText, io.err);
	if (f.song == nullptr) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL the song did not load\n");
		return 1;
	}
	Song& song = *f.song;

	// A kit of a MIDI row and a gate row sleeps, as an edited instrument a preset change replaced does: a hibernating
	// output keeps its bindings but is never offered MIDI.
	ParamManagerForTimeline sleeperParams;
	Instrument* sleeper = StorageManager::createNewInstrument(OutputType::KIT, &sleeperParams);
	if (sleeper == nullptr) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL no kit to put to sleep\n");
		return 1;
	}
	deluge::bridge::hold_params(*sleeper, nullptr, &sleeperParams, true);
	song.addOutput(sleeper);
	static_cast<Kit*>(sleeper)->addDrum(StorageManager::createNewDrum(DrumType::MIDI), &song);
	static_cast<Kit*>(sleeper)->addDrum(StorageManager::createNewDrum(DrumType::GATE), &song);
	sleeper->editedByUser = true;
	song.deleteOrHibernateOutput(sleeper);
	if (song.live.parked.parked().head() != sleeper) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL the kit did not hibernate\n");
		return 1;
	}

	if (song.live.clips.arrangement_only_clips.empty()) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL the song has no arrangement-only clip\n");
		return 1;
	}
	for (Clip* clip : AllClips::everywhere(&song)) {
		f.clipIds.push_back(clip->id());
	}
	f.owners.push_back({ControlsAddress::Kind::SONG, 0});
	f.ownerIsSound.push_back(false);
	for (Output* first : {song.live.media.first_output.head(), song.live.parked.parked().head()}) {
		for (Output* o = first; o != nullptr; o = o->next) {
			f.outputIds.push_back(*o->id());
			if (o->type == OutputType::SYNTH || o->type == OutputType::KIT || o->type == OutputType::AUDIO) {
				f.owners.push_back({ControlsAddress::Kind::OUTPUT, *o->id()});
				f.ownerIsSound.push_back(o->type == OutputType::SYNTH);
			}
			if (o->type != OutputType::KIT) {
				continue;
			}
			f.kitIds.push_back(*o->id());
			for (Drum* d : static_cast<Kit*>(o)->drums()) {
				f.drumIds.push_back(*d->id());
				if (d->type == DrumType::SOUND) {
					f.owners.push_back({ControlsAddress::Kind::DRUM, *d->id()});
					f.ownerIsSound.push_back(true);
				}
			}
		}
	}
	std::fprintf(
	    io.out,
	    "MAPPING-DISPATCH song session-clips=%zu arrangement-clips=%zu outputs=%zu kits=%zu drums=%zu owners=%zu\n",
	    song.live.clips.session_clips.size(), song.live.clips.arrangement_only_clips.size(), f.outputIds.size(),
	    f.kitIds.size(), f.drumIds.size(), f.owners.size());

	std::array<deluge::midi::Device*, 2> cables{&MIDIDeviceManager::dinMIDIPorts,
	                                            &MIDIDeviceManager::upstreamUSBMIDICable1};
	const bool differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
	std::array<deluge::midi::ExpressionInput, 2> ports{
	    cables[0]->expression_config().expression(deluge::midi::Direction::In),
	    cables[1]->expression_config().expression(deluge::midi::Direction::In)};

	std::mt19937 rng{kSeed};
	int32_t cases = 0;
	int32_t mismatches = 0;
	std::map<std::string, int32_t> seen;
	auto report = [&](const char* what, const std::string& message, const std::vector<Hit>& index,
	                  const std::vector<Hit>& expected) {
		if (mismatches++ < 10) {
			std::fprintf(io.err, "MAPPING-DISPATCH MISMATCH %s %s index=%s expected=%s\n", what, message.c_str(),
			             describe(index).c_str(), describe(expected).c_str());
		}
	};
	// Count what the expected scan hit, so a run that never reaches a kind of match fails.
	auto tally = [&](const std::vector<Hit>& hits, bool zoned) {
		for (const Hit& hit : hits) {
			constexpr std::array<const char*, 6> kKinds{"knob", "clip", "rowmute", "section", "track", "rowinput"};
			seen[kKinds[hit.target.index()]]++;
			const auto* knob = std::get_if<deluge::project::OwnerParamTarget>(&hit.target);
			const Mapping entry = knob != nullptr ? song.project.mappings.params_of(knob->owner)[hit.ordinal]
			                                      : *song.project.mappings.find(hit.target);
			if (zoned && std::holds_alternative<deluge::project::LaneInputTarget>(hit.target)) {
				seen["zone-rowinput"]++;
			}
			if (!entry.source.device) {
				seen["any-device"]++;
			}
			else if (deluge::midi::Device* named = deluge::bridge::find_cable(*entry.source.device); named == nullptr) {
				seen["absent-device"]++;
			}
			else if (named != cables[0] && named != cables[1]) {
				seen["unconnected-device"]++;
			}
			else if (MIDIDeviceManager::differentiatingInputsByDevice) {
				seen["device-told-apart"]++;
			}
		}
	};
	for (int32_t t = 0; t < kTables; t++) {
		install(f, randomTable(rng, f));
		const deluge::midi::MappingIndex& index = deluge::midi::mappingIndex();
		for (int32_t m = 0; m < kMessagesPerTable; m++) {
			MIDIDeviceManager::differentiatingInputsByDevice = rng() % 2 != 0;
			randomZones(rng, cables[0]->expression_config().expression(deluge::midi::Direction::In));
			randomZones(rng, cables[1]->expression_config().expression(deluge::midi::Direction::In));
			deluge::test::sync_live(*cables[0]);
			deluge::test::sync_live(*cables[1]);
			deluge::midi::Device& cable = *cables[rng() % 2];
			constexpr std::array<int32_t, 7> kChannels{0, 1, 2, 3, 13, 14, 15};
			const int32_t channel = kChannels[rng() % kChannels.size()];
			const int32_t number = rng() % 8 == 0 ? 128 : static_cast<int32_t>(rng() % 4);
			deluge::midi::ExpressionInput& port = cable.expression_config().expression(deluge::midi::Direction::In);
			// A control of each kind on its raw channel, with its zone when the channel is in one: a mapping answers
			// either code, each plus the kind's offset (a CC's +18, a program change's +36).
			const auto kind = static_cast<deluge::host::midi::control::ControlKind>(rng() % 3);
			const int32_t offset = static_cast<int32_t>(kind) * 18;
			const int32_t zoneCode = ::channelOrZone(port.zones(), channel);
			const std::optional<uint8_t> zone =
			    zoneCode != channel ? std::optional<uint8_t>{static_cast<uint8_t>(zoneCode)} : std::nullopt;
			const deluge::host::midi::control::Control control{
			    .kind = kind, .channel = static_cast<uint8_t>(channel), .zone = zone, .number = number};
			char message[96];
			snprintf(message, sizeof message, "table=%d cable=%s diff=%d zones=%u/%u ch=%d kind=%d n=%d", t,
			         &cable == cables[0] ? "din" : "usb1", MIDIDeviceManager::differentiatingInputsByDevice,
			         port.zones().lower_last_member(), port.zones().upper_last_member(), channel,
			         static_cast<int>(kind), number);
			cases++;

			std::vector<Hit> fromIndex;
			index.forEachCommand(deluge::test::group_of(cable), control,
			                     [&](const deluge::midi::IndexedEntry& e) { fromIndex.push_back(hitOf(e)); });
			std::vector<Hit> expected = engineCommands(song, cable, channel + offset, number);
			if (zone) {
				const std::vector<Hit> onZone = engineCommands(song, cable, *zone + offset, number);
				if (!onZone.empty()) {
					seen["zone-command"]++;
				}
				std::ranges::copy(onZone, std::back_inserter(expected));
				// sections by number, then clips by session index from the end, as the dispatch offers them
				std::ranges::stable_sort(expected, {}, [](const Hit& h) {
					const bool clip = std::holds_alternative<deluge::project::ClipMuteTarget>(h.target);
					return std::pair{clip, clip ? -static_cast<int64_t>(h.ordinal) : static_cast<int64_t>(h.ordinal)};
				});
			}
			if (fromIndex != expected) {
				report("commands", message, fromIndex, expected);
			}
			tally(expected, false);

			for (const ControlsAddress& owner : f.owners) {
				fromIndex.clear();
				index.forEachKnob(owner, deluge::test::group_of(cable), channel, number,
				                  [&](const deluge::midi::IndexedEntry& e) { fromIndex.push_back(hitOf(e)); });
				expected = tableKnobs(song, owner, cable, channel, number);
				if (fromIndex != expected) {
					report("knobs", message, fromIndex, expected);
				}
				tally(expected, false);
			}

			for (uint32_t kit : f.kitIds) {
				fromIndex.clear();
				index.forEachLaneMatch(kit, deluge::test::group_of(cable), channel, number,
				                       [&](const deluge::midi::IndexedEntry& e) { fromIndex.push_back(hitOf(e)); });
				expected = engineLanes(song, kit, cable, channel, number);
				if (fromIndex != expected) {
					report("lanes", message, fromIndex, expected);
				}
				tally(expected, ::channelOrZone(port.zones(), channel) != channel);
			}
		}
	}

	MIDIDeviceManager::differentiatingInputsByDevice = differentiating;
	cables[0]->expression_config().expression(deluge::midi::Direction::In) = ports[0];
	cables[1]->expression_config().expression(deluge::midi::Direction::In) = ports[1];
	deluge::test::sync_live(*cables[0]);
	deluge::test::sync_live(*cables[1]);
	const int32_t legFailures = runLegs(f, cables, io);
	deluge::midi::mappingIndex().clear();

	std::string hits;
	for (const auto& [kind, n] : seen) {
		hits += " " + kind + "=" + std::to_string(n);
	}
	std::fprintf(io.out, "MAPPING-DISPATCH cases=%d mismatches=%d hits:%s\n", static_cast<int>(cases),
	             static_cast<int>(mismatches), hits.c_str());
	int32_t failures = mismatches + legFailures;
	constexpr std::array<const char*, 11> kRequired{"knob",
	                                                "clip",
	                                                "rowmute",
	                                                "section",
	                                                "rowinput",
	                                                "zone-rowinput",
	                                                "zone-command",
	                                                "any-device",
	                                                "absent-device",
	                                                "unconnected-device",
	                                                "device-told-apart"};
	if (cases < 10000 || std::ranges::any_of(kRequired, [&](const char* kind) { return seen[kind] == 0; })) {
		std::fprintf(io.err, "MAPPING-DISPATCH FAIL the property did not reach every kind of match\n");
		failures++;
	}
	return failures == 0 ? 0 : 3;
}

} // namespace

DELUGE_DRIVER_SCENARIO(mapping_dispatch, mapping_dispatch_main)
