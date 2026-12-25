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

// Every setting row a menu shows names the texts it showed before `setting_names` moved into the scenes' services:
// its title, its name and its choices' long and short spellings, for every owner, with an audio input plugged in and
// without, and a row whose short spellings are labels shows each choice's label; and every engine param the table
// names shows its name as before. Every other row names none.

#include "ui/scenes/services/setting_names.h"

#include "effects/words.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "project/setting_group.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import std.compat;

using deluge::effects::HpfMode;
using deluge::effects::LpfMode;
using deluge::plugin::ParamId;
using deluge::project::SettingGroupId;
using deluge::ui::scenes::services::NamesOwner;
using deluge::ui::scenes::services::SettingNames;
namespace plugin = deluge::plugin;
namespace services = deluge::ui::scenes::services;

namespace {

/// @brief A row's texts: its owner and path, its title and name, whether its short spellings are labels, and its
///        choices' long and short spellings, each list joined by `|`.
struct RowTexts {
	NamesOwner owner;
	std::string_view path;
	std::string_view title;
	std::string_view name;
	bool short_from_labels;
	std::string_view choices;
	std::string_view short_choices;
};

/// @brief Every owner a row can have: the setting groups, the engines with names and another engine.
const std::array<NamesOwner, 16> kOwners{{
    SettingGroupId::SONG,
    SettingGroupId::TRACK,
    SettingGroupId::INSTRUMENT_DEVICE,
    SettingGroupId::LANE,
    SettingGroupId::NOTE_ROW,
    SettingGroupId::AUDIO_CLIP,
    SettingGroupId::CLIP,
    SettingGroupId::CLIP_VALUES,
    SettingGroupId::AUDIO_INPUT,
    SettingGroupId::CLIP_ARP,
    SettingGroupId::LANE_ARP,
    SettingGroupId::SOUND_ROUTING,
    SettingGroupId::DEVICE,
    plugin::kDelugeInstrument,
    plugin::kGlobalEffectable,
    plugin::kDelugeEffects,
}};

/// @brief Every path a row of the table has, under any owner.
constexpr std::array<std::string_view, 240> kPaths{{
    "arpeggiator/arpMode",
    "arpeggiator/bassProbability",
    "arpeggiator/chordPolyphony",
    "arpeggiator/chordProbability",
    "arpeggiator/chordType",
    "arpeggiator/gate",
    "arpeggiator/glideProbability",
    "arpeggiator/kitArp",
    "arpeggiator/mpeVelocity",
    "arpeggiator/noteMode",
    "arpeggiator/noteProbability",
    "arpeggiator/numOctaves",
    "arpeggiator/octaveMode",
    "arpeggiator/preset",
    "arpeggiator/randomizerLock",
    "arpeggiator/ratchetAmount",
    "arpeggiator/ratchetProbability",
    "arpeggiator/rate",
    "arpeggiator/rhythm",
    "arpeggiator/sequenceLength",
    "arpeggiator/spreadGate",
    "arpeggiator/spreadOctave",
    "arpeggiator/spreadVelocity",
    "arpeggiator/stepRepeat",
    "arpeggiator/swapProbability",
    "arpeggiator/syncLevel",
    "attack",
    "audioCompressor/attack",
    "audioCompressor/compBlend",
    "audioCompressor/compHPF",
    "audioCompressor/ratio",
    "audioCompressor/release",
    "bendRange",
    "bendRangeMPE",
    "clippingAmount",
    "clock/midiIn",
    "clock/midiOut",
    "clock/tempoMagnitudeMatching",
    "clock/triggerIn/autoStart",
    "clock/triggerIn/ppqn",
    "clock/triggerOut/ppqn",
    "collapseAftertouch",
    "collapseMpe",
    "cv/0/transpose",
    "cv/0/voltsPerOctave",
    "cv/1/transpose",
    "cv/1/voltsPerOctave",
    "cv2Source",
    "defaults/automation/clear",
    "defaults/automation/interpolate",
    "defaults/automation/noAuditionShortcuts",
    "defaults/automation/nudgeNote",
    "defaults/automation/shift",
    "defaults/bendRange",
    "defaults/cpuIndicator",
    "defaults/holdTime",
    "defaults/key/lower",
    "defaults/key/upper",
    "defaults/magnitude",
    "defaults/metronomeVolume",
    "defaults/newClipType",
    "defaults/patchCablePolarity",
    "defaults/recordMargins",
    "defaults/recordQuantize",
    "defaults/scale",
    "defaults/sliceMode",
    "defaults/startupSong",
    "defaults/swing/lower",
    "defaults/swing/upper",
    "defaults/swingInterval",
    "defaults/tempo/lower",
    "defaults/tempo/upper",
    "defaults/thresholdRecording",
    "defaults/useLastClipType",
    "defaults/velocity",
    "delay/pingPong",
    "delay/syncLevel",
    "delay/type",
    "deviceDefinitionFileName",
    "dx7/retrigPhase",
    "dx7/transpose",
    "envelope1Settings/curve",
    "envelope1Settings/follow",
    "envelope1Settings/mode",
    "envelope2Settings/curve",
    "envelope2Settings/follow",
    "envelope2Settings/mode",
    "envelope3Settings/curve",
    "envelope3Settings/follow",
    "envelope3Settings/mode",
    "envelope4Settings/curve",
    "envelope4Settings/follow",
    "envelope4Settings/mode",
    "features/altGoldenKnobDelayParams",
    "features/alternativePlaybackStartBehaviour",
    "features/alternativeTapTempoBehaviour",
    "features/catchNotes",
    "features/deleteUnusedKitRows",
    "features/displayChordKeyboard",
    "features/displayNornsLayout",
    "features/drumRandomizer",
    "features/enableGridViewLoopPads",
    "features/enableHorizontalMenus",
    "features/enableKeyboardViewSidebarMenuExit",
    "features/enableLaunchEventPlayhead",
    "features/fineTempoKnob",
    "features/highlightIncomingNotes",
    "features/lightShift",
    "features/quantize",
    "features/roundedCorners",
    "features/shortcutOverlay",
    "features/showBatteryLevel",
    "features/stickyShift",
    "features/syncScalingAction",
    "features/trimFromStartOfAudioClip",
    "filterRoute",
    "gate/0/mode",
    "gate/1/mode",
    "gate/2/mode",
    "gate/3/mode",
    "gate/minOffTime",
    "hideUnlabeledCC",
    "hpfMode",
    "inputChannel",
    "lfo1/syncLevel",
    "lfo1/type",
    "lfo2/syncLevel",
    "lfo2/type",
    "lfo3/syncLevel",
    "lfo3/type",
    "lfo4/syncLevel",
    "lfo4/type",
    "linearInterpolation",
    "lpfMode",
    "maxVoices",
    "midi/differentiateInputs",
    "midi/selectKitRow",
    "midi/takeover",
    "midi/thru",
    "midi/transpose",
    "midiBank",
    "midiFollow/displayParam",
    "midiFollow/feedback/automation",
    "midiFollow/feedback/channel",
    "midiFollow/feedback/filter",
    "midiFollow/kitRootNote",
    "midiOutput/channel",
    "midiOutput/noteForDrum",
    "midiPGM",
    "midiSub",
    "modFXType",
    "mode",
    "modulator1/retrigPhase",
    "modulator1/transpose",
    "modulator2/retrigPhase",
    "modulator2/toModulator1",
    "modulator2/transpose",
    "osc1/linearInterpolation",
    "osc1/loopMode",
    "osc1/retrigPhase",
    "osc1/reversed",
    "osc1/timeStretchAmount",
    "osc1/timeStretchEnable",
    "osc1/transpose",
    "osc1/type",
    "osc2/linearInterpolation",
    "osc2/loopMode",
    "osc2/oscillatorSync",
    "osc2/retrigPhase",
    "osc2/reversed",
    "osc2/timeStretchAmount",
    "osc2/timeStretchEnable",
    "osc2/transpose",
    "osc2/type",
    "outputMpeY",
    "outputRecordingFrom",
    "pads/colour/active",
    "pads/colour/fill",
    "pads/colour/muted",
    "pads/colour/once",
    "pads/colour/soloed",
    "pads/colour/stopped",
    "pads/playCursor",
    "pads/shortcutsVersion",
    "pads/textKeyboardLayout",
    "pitchSpeedIndependent",
    "polyphonic",
    "priority",
    "recording/countIn",
    "recording/monitorMode",
    "reverb/compressor/attack",
    "reverb/compressor/release",
    "reverb/compressor/shape",
    "reverb/dampening",
    "reverb/hpf",
    "reverb/lpf",
    "reverb/model",
    "reverb/pan",
    "reverb/roomSize",
    "reverb/width",
    "reversed",
    "sequenceDirection",
    "sideChainSend",
    "sidechain/attack",
    "sidechain/release",
    "sidechain/syncLevel",
    "stemExport/kitFx",
    "stemExport/mixdown",
    "stemExport/normalize",
    "stemExport/normalizeDrums",
    "stemExport/offline",
    "stemExport/songFx",
    "stemExport/toSilence",
    "stutter/quantized",
    "swingInterval",
    "trackLink",
    "transpose",
    "ui/accessibilityShortcuts",
    "ui/favouritesLayout",
    "ui/grid/activeMode",
    "ui/grid/allowGreenSelection",
    "ui/grid/emptyPadsCreateRec",
    "ui/grid/emptyPadsUnarm",
    "ui/keyboard/modwheelMomentary",
    "ui/keyboard/velocityMomentary",
    "ui/keyboardLayout",
    "ui/menuHighlighting",
    "ui/padBrightness",
    "ui/samplePreview",
    "ui/screensaver/mode",
    "ui/screensaver/timeout",
    "ui/sessionLayout",
    "unison/detune",
    "unison/num",
    "unison/spread",
    "usb/role",
    "usbAudio/directMonitoring",
    "usbAudio/enabled",
    "usbAudio/outputSource",
    "voicePriority",
}};

/// @brief Every row a menu shows, by owner and path.
const std::array kRows{
    RowTexts{SettingGroupId::SONG, "reverb/compressor/attack", "Sidech attack", "Attack", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/compressor/release", "Sidech release", "Release", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/compressor/shape", "Sidech shape", "Shape", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/dampening", "Damping", "Damping", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/hpf", "Hpf", "Hpf", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/lpf", "Lpf", "Lpf", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/model", "Model", "Model", false, "Freeverb|Mutable|Digital", ""},
    RowTexts{SettingGroupId::SONG, "reverb/pan", "Reverb pan", "Pan", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/roomSize", "Time", "Time", false, "", ""},
    RowTexts{SettingGroupId::SONG, "reverb/width", "Diffusion", "Diffusion", false, "", ""},
    RowTexts{SettingGroupId::SONG, "swingInterval", "Swing Interval", "Swing Interval", false, "", ""},
    RowTexts{SettingGroupId::TRACK, "trackLink", "Track Link", "Track Link", false, "", ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "collapseAftertouch", "Aftertouch", "Aftertouch", false, "", ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "collapseMpe", "MPE", "MPE", false, "", ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "cv2Source", "CV 2 Source", "CV 2 Source", false,
	         "Off|MPE Y|Aftertouch|Velocity", ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "deviceDefinitionFileName", "File Linked", "File Linked", false, "",
	         ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "hideUnlabeledCC", "Hide Unlabeled CC", "Hide Unlabeled CC", false, "",
	         ""},
    RowTexts{SettingGroupId::INSTRUMENT_DEVICE, "outputMpeY", "Send Y as CC1", "Send Y as CC1", false, "", ""},
    RowTexts{SettingGroupId::NOTE_ROW, "bendRange", "Bend range", "Bend range", false, "", ""},
    RowTexts{SettingGroupId::NOTE_ROW, "sequenceDirection", "Play direction", "Play direction", false,
	         "Forward|Reversed|Ping-Pong|None", ""},
    RowTexts{SettingGroupId::AUDIO_CLIP, "attack", "Attack", "Attack", false, "", ""},
    RowTexts{SettingGroupId::AUDIO_CLIP, "linearInterpolation", "AUDIO INTERP.", "Interpolation", false, "Linear|Sinc",
	         ""},
    RowTexts{SettingGroupId::AUDIO_CLIP, "pitchSpeedIndependent", "Pitch/Speed", "Pitch/Speed", false,
	         "Linked|Independent", ""},
    RowTexts{SettingGroupId::AUDIO_CLIP, "priority", "Priority", "Priority", false, "Low|Medium|High", "Low|MED|High"},
    RowTexts{SettingGroupId::AUDIO_CLIP, "reversed", "Reverse", "Reverse", false, "", ""},
    RowTexts{SettingGroupId::AUDIO_CLIP, "transpose", "Transpose", "Transpose", false, "", ""},
    RowTexts{SettingGroupId::CLIP, "sequenceDirection", "Play direction", "Play direction", false,
	         "Forward|Reversed|Ping-Pong", ""},
    RowTexts{SettingGroupId::CLIP_VALUES, "bendRange", "Normal", "Normal", false, "", ""},
    RowTexts{SettingGroupId::CLIP_VALUES, "bendRangeMPE", "Poly / Finger / MPE", "Poly / Finger / MPE", false, "", ""},
    RowTexts{SettingGroupId::CLIP_VALUES, "midiBank", "MIDI bank", "Bank", false, "", ""},
    RowTexts{SettingGroupId::CLIP_VALUES, "midiPGM", "MIDI PGM number", "Pgm", false, "", ""},
    RowTexts{SettingGroupId::CLIP_VALUES, "midiSub", "MIDI sub-bank", "Sub", false, "", ""},
    RowTexts{SettingGroupId::AUDIO_INPUT, "inputChannel", "Audio source", "Audio source", false, "", ""},
    RowTexts{SettingGroupId::AUDIO_INPUT, "mode", "Audio source", "Audio source", false, "", ""},
    RowTexts{SettingGroupId::AUDIO_INPUT, "outputRecordingFrom", "Specific Track", "Specific Track", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/arpMode", "Arp enabled", "Enabled", false, "Off|On", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/bassProbability", "Arp bass prob", "Bass Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/chordPolyphony", "Arp chord poly", "Chord Polyphony", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/chordProbability", "Arp chord prob", "Chord Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/chordType", "Arp chord sim", "Chord Simulator", false,
	         "None|5th|Sus2|Min|Maj|Sus4|Min7|Dom7|Maj7", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/gate", "Arp gate", "Gate", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/glideProbability", "Arp glide prob", "Glide Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/kitArp", "Include in Kit Arp", "Include in Kit Arp", false,
	         "Off|On", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/mpeVelocity", "Velocity", "Velocity", false,
	         "Disabled|Aftertouch|MPE Y", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/noteMode", "Arp note mode", "Note Mode", true,
	         "Up|Down|Up & Down|Random|Walk1|Walk2|Walk3|Played Order|Pattern", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/noteProbability", "Note prob", "Note Probability", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/numOctaves", "Arp octaves", "Octaves", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/octaveMode", "Arp octave mode", "Octave Mode", true,
	         "Up|Down|Up & Down|Alternate|Random", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/preset", "Arp preset", "Preset", false,
	         "Off|Up|Down|Both|Random|Walk|Custom", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/randomizerLock", "Arp lock rand", "Lock Randomizer", false,
	         "Off|On", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/ratchetAmount", "Arp ratc amount", "Ratchet Amount", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/ratchetProbability", "Arp ratc prob", "Ratchet Probability", false,
	         "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/rate", "Arp rate", "Rate", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/rhythm", "Arp rhythm", "Rhythm", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/sequenceLength", "Arp seq length", "Sequence Length", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/spreadGate", "Arp gate spread", "Gate Spread", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/spreadOctave", "Arp octa spread", "Octave Spread", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/spreadVelocity", "Velocity spread", "Velocity Spread", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/stepRepeat", "Arp step repeat", "Step Repeat", false, "", ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/swapProbability", "Arp swap prob", "Swap Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::CLIP_ARP, "arpeggiator/syncLevel", "Arp sync", "Sync", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/arpMode", "Arp enabled", "Enabled", false, "Off|On", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/bassProbability", "Arp bass prob", "Bass Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/chordPolyphony", "Arp chord poly", "Chord Polyphony", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/chordProbability", "Arp chord prob", "Chord Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/chordType", "Arp chord sim", "Chord Simulator", false,
	         "None|5th|Sus2|Min|Maj|Sus4|Min7|Dom7|Maj7", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/gate", "Arp gate", "Gate", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/glideProbability", "Arp glide prob", "Glide Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/kitArp", "Include in Kit Arp", "Include in Kit Arp", false,
	         "Off|On", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/mpeVelocity", "Velocity", "Velocity", false,
	         "Disabled|Aftertouch|MPE Y", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/noteMode", "Arp note mode", "Note Mode", true,
	         "Up|Down|Up & Down|Random|Walk1|Walk2|Walk3|Played Order|Pattern", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/noteProbability", "Note prob", "Note Probability", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/numOctaves", "Arp octaves", "Octaves", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/octaveMode", "Arp octave mode", "Octave Mode", true,
	         "Up|Down|Up & Down|Alternate|Random", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/preset", "Arp preset", "Preset", false,
	         "Off|Up|Down|Both|Random|Walk|Custom", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/randomizerLock", "Arp lock rand", "Lock Randomizer", false,
	         "Off|On", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/ratchetAmount", "Arp ratc amount", "Ratchet Amount", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/ratchetProbability", "Arp ratc prob", "Ratchet Probability", false,
	         "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/rate", "Arp rate", "Rate", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/rhythm", "Arp rhythm", "Rhythm", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/sequenceLength", "Arp seq length", "Sequence Length", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/spreadGate", "Arp gate spread", "Gate Spread", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/spreadOctave", "Arp octa spread", "Octave Spread", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/spreadVelocity", "Velocity spread", "Velocity Spread", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/stepRepeat", "Arp step repeat", "Step Repeat", false, "", ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/swapProbability", "Arp swap prob", "Swap Probability", false, "",
	         ""},
    RowTexts{SettingGroupId::LANE_ARP, "arpeggiator/syncLevel", "Arp sync", "Sync", false, "", ""},
    RowTexts{SettingGroupId::SOUND_ROUTING, "midiOutput/channel", "Channel", "Channel", false, "", ""},
    RowTexts{SettingGroupId::SOUND_ROUTING, "midiOutput/noteForDrum", "Note", "Note", false, "", ""},
    RowTexts{SettingGroupId::SOUND_ROUTING, "sideChainSend", "Send to sidech", "Send to sidechain", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/midiIn", "MIDI clock in", "Input", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/midiOut", "MIDI clock out", "Output", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/tempoMagnitudeMatching", "Tempo Magnitude Matching",
	         "Tempo Magnitude Matching", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/triggerIn/autoStart", "Auto-Start", "Auto-Start", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/triggerIn/ppqn", "Input PPQN", "PPQN", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "clock/triggerOut/ppqn", "Output PPQN", "PPQN", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "cv/0/transpose", "CV* transpose", "Transpose", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "cv/0/voltsPerOctave", "CV* V/octave", "Volts per Octave", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "cv/1/transpose", "CV* transpose", "Transpose", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "cv/1/voltsPerOctave", "CV* V/octave", "Volts per Octave", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/automation/clear", "Clear", "Clear", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/automation/interpolate", "Interpolation", "Interpolation", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/automation/noAuditionShortcuts", "Disable Audition Pad Shortcuts",
	         "Disable Audition Pad Shortcuts", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/automation/nudgeNote", "Nudge Note", "Nudge Note", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/automation/shift", "Shift", "Shift", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/bendRange", "Default bend r", "Bend range", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/cpuIndicator", "High CPU Indicator", "High CPU Indicator", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/holdTime", "Hold Press Time", "Hold Press Time", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/key/lower", "Default key", "Key", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/key/upper", "Default key", "Key", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/magnitude", "Default resol", "Resolution", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/metronomeVolume", "Default metro", "Metronome", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/newClipType", "New Clip Type", "New Clip Type", false,
	         "SYNTH|KIT|MIDI|CV|AUDIO", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/patchCablePolarity", "Patch cable polarity", "Patch cable polarity",
	         false, "unipolar|bipolar", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/recordMargins", "Loop margins", "Loop margins", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/recordQuantize", "Quantization", "Quantization", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/scale", "Init Scale", "Init Scale", false,
	         "MAJOR|MINOR|DORIAN|PHRYGIAN|LYDIAN|MIXOLYDIAN|LOCRIAN|MELODIC MINOR|HARMONIC MINOR|HUNGARIAN "
	         "MINOR|MARVA|ARABIAN|WHOLE TONE|BLUES|PENTATONIC MINOR|HIRAJOSHI|RANDOM|NONE",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/sliceMode", "Sample Slice Mode", "Sample Slice Mode", false,
	         "Cut|Once|Loop|Stretch", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/startupSong", "Startup Song", "Startup Song", false,
	         "New song|Template song (Default.xml)|Last opened song|Last saved song", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/swing/lower", "Default swing", "Swing Amount", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/swing/upper", "Default swing", "Swing Amount", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/swingInterval", "Default swing", "Swing Interval", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/tempo/lower", "Default tempo", "Tempo", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/tempo/upper", "Default tempo", "Tempo", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/thresholdRecording", "Mode", "Mode", false, "Disabled|Low|Medium|High",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/useLastClipType", "Use Last Clip Type", "Use Last Clip Type", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "defaults/velocity", "Default veloc", "Velocity", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/altGoldenKnobDelayParams", "Alternative Golden Knob Delay Params",
	         "Alternative Golden Knob Delay Params", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/alternativePlaybackStartBehaviour",
	         "Alternative Playback Start Behaviour", "Alternative Playback Start Behaviour", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/alternativeTapTempoBehaviour", "Alternative Tap Tempo Behaviour",
	         "Alternative Tap Tempo Behaviour", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/catchNotes", "Catch Notes", "Catch Notes", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/deleteUnusedKitRows", "Delete Unused Kit Rows", "Delete Unused Kit Rows",
	         false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/displayChordKeyboard", "Chord Keyboards", "Chord Keyboards", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "features/displayNornsLayout", "Display Norns Layout", "Display Norns Layout",
	         false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/drumRandomizer", "Drum Randomizer", "Drum Randomizer", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/enableGridViewLoopPads", "Grid View Loop Layer Pads",
	         "Grid View Loop Layer Pads", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/enableHorizontalMenus", "Horizontal Menus", "Horizontal Menus", false,
	         "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/enableKeyboardViewSidebarMenuExit", "KB View Sidebar Menu Exit",
	         "KB View Sidebar Menu Exit", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/enableLaunchEventPlayhead", "Launch Event Playhead",
	         "Launch Event Playhead", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/fineTempoKnob", "Fine Tempo Knob", "Fine Tempo Knob", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/highlightIncomingNotes", "Highlight Incoming Notes",
	         "Highlight Incoming Notes", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/lightShift", "Light Shift", "Light Shift", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/quantize", "Quantize", "Quantize", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/roundedCorners", "Rounded Corners", "Rounded Corners", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/shortcutOverlay", "Shortcut Overlay", "Shortcut Overlay", false,
	         "Off|On - Menu only|On - Menu + Clip", ""},
    RowTexts{SettingGroupId::DEVICE, "features/showBatteryLevel", "Show Battery Level", "Show Battery Level", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "features/stickyShift", "Sticky Shift", "Sticky Shift", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "features/syncScalingAction", "Sync Scaling Action", "Sync Scaling Action", false,
	         "Sync Scaling|Fill mode", ""},
    RowTexts{SettingGroupId::DEVICE, "features/trimFromStartOfAudioClip", "Trim From Start Of Audio Clips",
	         "Trim From Start Of Audio Clips", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "gate/0/mode", "Gate out* mode", "Gate out* mode", false, "V-Trig|S-Trig", ""},
    RowTexts{SettingGroupId::DEVICE, "gate/1/mode", "Gate out* mode", "Gate out* mode", false, "V-Trig|S-Trig", ""},
    RowTexts{SettingGroupId::DEVICE, "gate/2/mode", "Gate out* mode", "Gate out* mode", false,
	         "V-Trig|S-Trig|Run signal", ""},
    RowTexts{SettingGroupId::DEVICE, "gate/3/mode", "Gate out* mode", "Gate out* mode", false, "V-Trig|S-Trig|Clock",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "gate/minOffTime", "Minimum Off-Time", "Minimum Off-Time", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "midi/differentiateInputs", "Differentiate inputs", "Differentiate inputs", false,
	         "", ""},
    RowTexts{SettingGroupId::DEVICE, "midi/selectKitRow", "Select Kit Row", "Select Kit Row", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "midi/takeover", "Takeover", "Takeover", false, "Jump|Pickup|Scale|Relative", ""},
    RowTexts{SettingGroupId::DEVICE, "midi/thru", "MIDI-Thru", "MIDI-Thru", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "midi/transpose", "Transpose", "Transpose", false, "In Key|Chromatic", ""},
    RowTexts{SettingGroupId::DEVICE, "midiFollow/displayParam", "Display Param", "Display Param", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "midiFollow/feedback/automation", "Automation Feedback", "Automation Feedback",
	         false, "Disabled|Low|Medium|High", ""},
    RowTexts{SettingGroupId::DEVICE, "midiFollow/feedback/channel", "Channel", "Channel", false,
	         "None|Channel A|Channel B|Channel C|Channel Track|Channel Track + Channel A|Channel Track + Channel "
	         "B|Channel Track + Channel C",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "midiFollow/feedback/filter", "Filter Responses", "Filter Responses", false, "",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "midiFollow/kitRootNote", "Kit Root Note", "Kit Root Note", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/active", "Active", "Active", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/fill", "Fill", "Fill", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/muted", "Muted", "Muted", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/once", "Once", "Once", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/soloed", "Soloed", "Soloed", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/colour/stopped", "Stopped", "Stopped", false,
	         "Red|Green|Blue|Yellow|Cyan|Purple|Amber|White|Pink", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/playCursor", "Play-Cursor", "Play-Cursor", false, "Fast|Disabled|Slow", ""},
    RowTexts{SettingGroupId::DEVICE, "pads/shortcutsVersion", "Shortcuts vers", "Shortcut Version", false, "1.0|3.0",
	         ""},
    RowTexts{SettingGroupId::DEVICE, "pads/textKeyboardLayout", "Key layout", "Keyboard for Text", false,
	         "QWERTY|AZERTY|QWERTZ", ""},
    RowTexts{SettingGroupId::DEVICE, "recording/countIn", "Rec count-in bars", "Count-in bars", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "recording/monitorMode", "Monitoring", "Sampling monitoring", false,
	         "Conditional|Enabled|Disabled", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/kitFx", "Kit FX", "Kit FX", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/mixdown", "Export Mixdown", "Export Mixdown", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/normalize", "Normalization", "Normalization", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/normalizeDrums", "Normalization", "Normalization", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/offline", "Offline Rendering", "Offline Rendering", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/songFx", "Song FX", "Song FX", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "stemExport/toSilence", "Export to Silence", "Export to Silence", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/accessibilityShortcuts", "Shortcuts", "Shortcuts", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/favouritesLayout", "Favourites", "Favourites", false,
	         "Favourites Only|Favourites and Banks|Off", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/grid/activeMode", "Default active mode", "Default active mode", false,
	         "Selection|Green|Blue", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/grid/allowGreenSelection", "Select in green mode", "Select in green mode",
	         false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/grid/emptyPadsCreateRec", "Create + Record", "Create + Record", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/grid/emptyPadsUnarm", "Unarm", "Unarm", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/keyboard/modwheelMomentary", "Momentary Modwheel", "Momentary Modwheel", false,
	         "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/keyboard/velocityMomentary", "Momentary Velocity", "Momentary Velocity", false,
	         "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/keyboardLayout", "Layout", "Layout", false, "Isomorphic|In-Key|Piano", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/menuHighlighting", "Menu Highlighting", "Menu Highlighting", false,
	         "Full inversion|Partial inversion|No inversion", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/padBrightness", "Pad brightness", "Pad Brightness", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/samplePreview", "Sample Preview", "Sample Preview", false,
	         "Disabled|Conditional|Enabled", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/screensaver/mode", "Mode", "Mode", false, "Off|Blank|Starscape|Deluge", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/screensaver/timeout", "Timeout", "Timeout", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "ui/sessionLayout", "Layout", "Layout", false, "Rows|Grid", ""},
    RowTexts{SettingGroupId::DEVICE, "usb/role", "USB port", "USB port", false, "Auto|Computer|Devices", ""},
    RowTexts{SettingGroupId::DEVICE, "usbAudio/directMonitoring", "USB input", "USB Smart Monitor", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "usbAudio/enabled", "USB audio", "Enabled", false, "", ""},
    RowTexts{SettingGroupId::DEVICE, "usbAudio/outputSource", "USB output", "Output", false, "Main mix|Line in", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/arpMode", "Arp enabled", "Enabled", false, "Off|On", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/chordType", "Arp chord sim", "Chord Simulator", false,
	         "None|5th|Sus2|Min|Maj|Sus4|Min7|Dom7|Maj7", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/kitArp", "Include in Kit Arp", "Include in Kit Arp", false,
	         "Off|On", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/mpeVelocity", "Velocity", "Velocity", false,
	         "Disabled|Aftertouch|MPE Y", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/noteMode", "Arp note mode", "Note Mode", true,
	         "Up|Down|Up & Down|Random|Walk1|Walk2|Walk3|Played Order|Pattern", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/numOctaves", "Arp octaves", "Octaves", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/octaveMode", "Arp octave mode", "Octave Mode", true,
	         "Up|Down|Up & Down|Alternate|Random", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/preset", "Arp preset", "Preset", false,
	         "Off|Up|Down|Both|Random|Walk|Custom", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/randomizerLock", "Arp lock rand", "Lock Randomizer", false,
	         "Off|On", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/stepRepeat", "Arp step repeat", "Step Repeat", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "arpeggiator/syncLevel", "Arp sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "audioCompressor/attack", "Attack", "Attack", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "audioCompressor/compBlend", "Blend", "Blend", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "audioCompressor/compHPF", "Hpf", "Hpf", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "audioCompressor/ratio", "Ratio", "Ratio", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "audioCompressor/release", "Release", "Release", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "clippingAmount", "Saturation", "Saturation", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "delay/pingPong", "Delay pingpong", "Pingpong", false, "Off|On", ""},
    RowTexts{plugin::kDelugeInstrument, "delay/syncLevel", "Delay sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "delay/type", "Delay type", "Type", false, "Off|Digital|Analog",
	         "Off|Digital|ANLG"},
    RowTexts{plugin::kDelugeInstrument, "dx7/retrigPhase", "Retrigger phase", "Retrigger phase", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "dx7/transpose", "Transpose", "Transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope1Settings/curve", "Env* curve", "Curve", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope1Settings/follow", "Env* follow", "Follow", false,
	         "Pressure (Z)|Mod wheel (Y)", "Z|Y"},
    RowTexts{plugin::kDelugeInstrument, "envelope1Settings/mode", "Env* mode", "Mode", false, "ADSR|AHD|AR|MPE", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope2Settings/curve", "Env* curve", "Curve", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope2Settings/follow", "Env* follow", "Follow", false,
	         "Pressure (Z)|Mod wheel (Y)", "Z|Y"},
    RowTexts{plugin::kDelugeInstrument, "envelope2Settings/mode", "Env* mode", "Mode", false, "ADSR|AHD|AR|MPE", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope3Settings/curve", "Env* curve", "Curve", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope3Settings/follow", "Env* follow", "Follow", false,
	         "Pressure (Z)|Mod wheel (Y)", "Z|Y"},
    RowTexts{plugin::kDelugeInstrument, "envelope3Settings/mode", "Env* mode", "Mode", false, "ADSR|AHD|AR|MPE", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope4Settings/curve", "Env* curve", "Curve", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "envelope4Settings/follow", "Env* follow", "Follow", false,
	         "Pressure (Z)|Mod wheel (Y)", "Z|Y"},
    RowTexts{plugin::kDelugeInstrument, "envelope4Settings/mode", "Env* mode", "Mode", false, "ADSR|AHD|AR|MPE", ""},
    RowTexts{plugin::kDelugeInstrument, "filterRoute", "Filter Route", "Filter Route", false,
	         "Hpf > Lpf|Lpf > Hpf|Parallel", ""},
    RowTexts{plugin::kDelugeInstrument, "hpfMode", "HPF mode", "Mode", false, "SVF Bandpass|SVF Notch|HP Ladder|Off",
	         "BP|NTCH|12dB|Off"},
    RowTexts{plugin::kDelugeInstrument, "lfo1/syncLevel", "LFO* sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "lfo1/type", "LFO* shape", "Shape", false,
	         "Sine|Triangle|Square|Saw|S&H|Random Walk|Warble", "Sine|Triangle|Square|Saw|S&H|Walk|Warble"},
    RowTexts{plugin::kDelugeInstrument, "lfo2/syncLevel", "LFO* sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "lfo2/type", "LFO* shape", "Shape", false,
	         "Sine|Triangle|Square|Saw|S&H|Random Walk|Warble", "Sine|Triangle|Square|Saw|S&H|Walk|Warble"},
    RowTexts{plugin::kDelugeInstrument, "lfo3/syncLevel", "LFO* sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "lfo3/type", "LFO* shape", "Shape", false,
	         "Sine|Triangle|Square|Saw|S&H|Random Walk|Warble", "Sine|Triangle|Square|Saw|S&H|Walk|Warble"},
    RowTexts{plugin::kDelugeInstrument, "lfo4/syncLevel", "LFO* sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "lfo4/type", "LFO* shape", "Shape", false,
	         "Sine|Triangle|Square|Saw|S&H|Random Walk|Warble", "Sine|Triangle|Square|Saw|S&H|Walk|Warble"},
    RowTexts{plugin::kDelugeInstrument, "lpfMode", "LPF mode", "Mode", false,
	         "12dB Ladder|24dB Ladder|Drive|SVF Bandpass|SVF Notch|Off", "12dB|24dB|Drive|BP|NTCH|Off"},
    RowTexts{plugin::kDelugeInstrument, "maxVoices", "Max Voices", "Max Voices", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "modFXType", "MOD-FX type", "Type", false,
	         "Disabled|Flanger|Chorus|Phaser|Stereo Chorus|Warble|Dimension|Grain", ""},
    RowTexts{plugin::kDelugeInstrument, "mode", "Synth Mode", "Synth Mode", false, "Subtractive|Fm|Ringmod|Dx7", ""},
    RowTexts{plugin::kDelugeInstrument, "modulator1/retrigPhase", "FM Mod* retrig", "Retrigger phase", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "modulator1/transpose", "FM Mod* tran", "Transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "modulator2/retrigPhase", "FM Mod* retrig", "Retrigger phase", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "modulator2/toModulator1", "FM Mod2 dest", "Destination", true,
	         "Carriers|Modulator 1", ""},
    RowTexts{plugin::kDelugeInstrument, "modulator2/transpose", "FM Mod* tran", "Transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/linearInterpolation", "Samp* interp", "Interpolation", false,
	         "Linear|Sinc", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/loopMode", "Samp* repeat", "Repeat Mode", false, "Cut|Once|Loop|Stretch",
	         ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/retrigPhase", "Osc* r. phase", "Retrigger phase", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/reversed", "Samp* reverse", "Reverse", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/timeStretchAmount", "Samp* speed", "Speed", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/timeStretchEnable", "Pitch/Speed", "Pitch/Speed", false,
	         "Linked|Independent", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/transpose", "Osc* transpose", "Transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc1/type", "Osc* type", "Type", false,
	         "Sine|Triangle|Square|Analog square|Saw|Analog saw|Supersaw|Wavetable|Sample|Dx7|Input (left)|Input "
	         "(right)|Input (stereo)",
	         ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/linearInterpolation", "Samp* interp", "Interpolation", false,
	         "Linear|Sinc", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/loopMode", "Samp* repeat", "Repeat Mode", false, "Cut|Once|Loop|Stretch",
	         ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/oscillatorSync", "Oscillator sync", "Oscillator sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/retrigPhase", "Osc* r. phase", "Retrigger phase", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/reversed", "Samp* reverse", "Reverse", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/timeStretchAmount", "Samp* speed", "Speed", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/timeStretchEnable", "Pitch/Speed", "Pitch/Speed", false,
	         "Linked|Independent", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/transpose", "Osc* transpose", "Transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/type", "Osc* type", "Type", false,
	         "Sine|Triangle|Square|Analog square|Saw|Analog saw|Supersaw|Wavetable|Sample|Dx7|Input (left)|Input "
	         "(right)|Input (stereo)",
	         ""},
    RowTexts{plugin::kDelugeInstrument, "polyphonic", "Polyphony", "Polyphony", false,
	         "Auto|Polyphonic|Monophonic|Legato|Choke", ""},
    RowTexts{plugin::kDelugeInstrument, "sidechain/attack", "Sidech attack", "Attack", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "sidechain/release", "Sidech release", "Release", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "sidechain/syncLevel", "Sidechain sync", "Sync", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "stutter/quantized", "Quantize", "Quantize", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "transpose", "Master trans", "Master transpose", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "unison/detune", "Unison detune", "Detune", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "unison/num", "Unison number", "Number", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "unison/spread", "Unison stereo spread", "Spread", false, "", ""},
    RowTexts{plugin::kDelugeInstrument, "voicePriority", "Priority", "Priority", false, "Low|Medium|High",
	         "Low|MED|High"},
    RowTexts{plugin::kGlobalEffectable, "audioCompressor/attack", "Attack", "Attack", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "audioCompressor/compBlend", "Blend", "Blend", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "audioCompressor/compHPF", "Hpf", "Hpf", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "audioCompressor/ratio", "Ratio", "Ratio", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "audioCompressor/release", "Release", "Release", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "clippingAmount", "Saturation", "Saturation", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "delay/pingPong", "Delay pingpong", "Pingpong", false, "Off|On", ""},
    RowTexts{plugin::kGlobalEffectable, "delay/syncLevel", "Delay sync", "Sync", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "delay/type", "Delay type", "Type", false, "Off|Digital|Analog",
	         "Off|Digital|ANLG"},
    RowTexts{plugin::kGlobalEffectable, "filterRoute", "Filter Route", "Filter Route", false,
	         "Hpf > Lpf|Lpf > Hpf|Parallel", ""},
    RowTexts{plugin::kGlobalEffectable, "hpfMode", "HPF mode", "Mode", false, "SVF Bandpass|SVF Notch|HP Ladder|Off",
	         "BP|NTCH|12dB|Off"},
    RowTexts{plugin::kGlobalEffectable, "lpfMode", "LPF mode", "Mode", false,
	         "12dB Ladder|24dB Ladder|Drive|SVF Bandpass|SVF Notch|Off", "12dB|24dB|Drive|BP|NTCH|Off"},
    RowTexts{plugin::kGlobalEffectable, "modFXType", "MOD-FX type", "Type", false,
	         "Disabled|Flanger|Chorus|Phaser|Stereo Chorus|Warble|Dimension|Grain", ""},
    RowTexts{plugin::kGlobalEffectable, "sidechain/attack", "Sidech attack", "Attack", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "sidechain/release", "Sidech release", "Release", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "sidechain/syncLevel", "Sidechain sync", "Sync", false, "", ""},
    RowTexts{plugin::kGlobalEffectable, "stutter/quantized", "Quantize", "Quantize", false, "", ""},
};

/// @brief The rows that read differently with no audio input plugged in.
const std::array kUnpluggedRows{
    RowTexts{plugin::kDelugeInstrument, "osc1/type", "Osc* type", "Type", false,
	         "Sine|Triangle|Square|Analog square|Saw|Analog saw|Supersaw|Wavetable|Sample|Dx7|Input|Input "
	         "(right)|Input (stereo)",
	         ""},
    RowTexts{plugin::kDelugeInstrument, "osc2/type", "Osc* type", "Type", false,
	         "Sine|Triangle|Square|Analog square|Saw|Analog saw|Supersaw|Wavetable|Sample|Dx7|Input|Input "
	         "(right)|Input (stereo)",
	         ""},
};

/// @brief An engine param's name: the engine (0 the Deluge instrument, 1 the global effectable), its id and name.
struct EngineText {
	size_t engine;
	uint32_t id;
	std::string_view text;
};

struct FilteredEngineText {
	size_t engine;
	uint32_t id;
	LpfMode lpf;
	HpfMode hpf;
	std::string_view text;
};

const std::array<plugin::PluginId, 3> kEngines{plugin::kDelugeInstrument, plugin::kGlobalEffectable,
                                               plugin::kDelugeEffects};
constexpr std::array kLpfModes{LpfMode::Transistor12dB, LpfMode::Transistor24dB, LpfMode::Transistor24dBDrive,
                               LpfMode::SvfBand,        LpfMode::SvfNotch,       LpfMode::Off};
constexpr std::array kHpfModes{HpfMode::SvfBand, HpfMode::SvfNotch, HpfMode::HpLadder, HpfMode::Off};

constexpr std::array kEngineTexts{
    EngineText{0, 0, "Osc1 level"},
    EngineText{0, 1, "Osc2 level"},
    EngineText{0, 2, "Level"},
    EngineText{0, 3, "Noise level"},
    EngineText{0, 4, "FM mod1 level"},
    EngineText{0, 5, "FM mod2 level"},
    EngineText{0, 6, "Wavefolder"},
    EngineText{0, 7, "FM mod1 feedback"},
    EngineText{0, 8, "FM mod2 feedback"},
    EngineText{0, 9, "Osc1 feedback"},
    EngineText{0, 10, "Osc2 feedback"},
    EngineText{0, 11, "LPF resonance"},
    EngineText{0, 12, "HPF resonance"},
    EngineText{0, 13, "Env1 sustain"},
    EngineText{0, 14, "Env2 sustain"},
    EngineText{0, 15, "Env3 sustain"},
    EngineText{0, 16, "Env4 sustain"},
    EngineText{0, 17, "LPF drive"},
    EngineText{0, 18, "HPF FM"},
    EngineText{0, 19, "Osc1 pulse width"},
    EngineText{0, 20, "Osc2 pulse width"},
    EngineText{0, 21, "Osc1 wave position"},
    EngineText{0, 22, "Osc2 wave position"},
    EngineText{0, 23, "Master Pan"},
    EngineText{0, 24, "LPF frequency"},
    EngineText{0, 25, "Master Pitch"},
    EngineText{0, 26, "Osc1 pitch"},
    EngineText{0, 27, "Osc2 pitch"},
    EngineText{0, 28, "FM mod1 pitch"},
    EngineText{0, 29, "FM mod2 pitch"},
    EngineText{0, 30, "HPF frequency"},
    EngineText{0, 31, "LFO2 rate"},
    EngineText{0, 32, "LFO4 rate"},
    EngineText{0, 33, "Env1 attack"},
    EngineText{0, 34, "Env2 attack"},
    EngineText{0, 35, "Env3 attack"},
    EngineText{0, 36, "Env4 attack"},
    EngineText{0, 37, "Env1 decay"},
    EngineText{0, 38, "Env2 decay"},
    EngineText{0, 39, "Env3 decay"},
    EngineText{0, 40, "Env4 decay"},
    EngineText{0, 41, "Env1 release"},
    EngineText{0, 42, "Env2 release"},
    EngineText{0, 43, "Env3 release"},
    EngineText{0, 44, "Env4 release"},
    EngineText{0, 45, "Master Level"},
    EngineText{0, 46, "Sidechain Level"},
    EngineText{0, 47, "Reverb amount"},
    EngineText{0, 48, "Mod-FX depth"},
    EngineText{0, 49, "Delay amount"},
    EngineText{0, 50, "Delay rate"},
    EngineText{0, 51, "Mod-FX rate"},
    EngineText{0, 52, "LFO1 rate"},
    EngineText{0, 53, "LFO3 rate"},
    EngineText{0, 54, "Arp rate"},
    EngineText{0, 55, "DX7 level"},
    EngineText{0, 56, "DX7 amp mod"},
    EngineText{0, 57, "DX7 pitch"},
    EngineText{0, 90, "Stutter Rate"},
    EngineText{0, 91, "Bass"},
    EngineText{0, 92, "Treble"},
    EngineText{0, 93, "Bass Frequency"},
    EngineText{0, 94, "Treble Frequency"},
    EngineText{0, 95, "Decimation"},
    EngineText{0, 96, "Bitcrush"},
    EngineText{0, 97, "MOD-FX offset"},
    EngineText{0, 98, "MOD-FX feedback"},
    EngineText{0, 99, "Sidechain shape"},
    EngineText{0, 100, "Threshold"},
    EngineText{0, 101, "Portamento"},
    EngineText{1, 90, "Stutter Rate"},
    EngineText{1, 91, "Bass"},
    EngineText{1, 92, "Treble"},
    EngineText{1, 93, "Bass Frequency"},
    EngineText{1, 94, "Treble Frequency"},
    EngineText{1, 95, "Decimation"},
    EngineText{1, 96, "Bitcrush"},
    EngineText{1, 97, "MOD-FX offset"},
    EngineText{1, 98, "MOD-FX feedback"},
    EngineText{1, 99, "Sidechain shape"},
    EngineText{1, 100, "Threshold"},
    EngineText{1, 101, "MOD FX rate"},
    EngineText{1, 102, "MOD FX depth"},
    EngineText{1, 103, "Delay rate"},
    EngineText{1, 104, "Delay amount"},
    EngineText{1, 105, "Pan"},
    EngineText{1, 106, "LPF frequency"},
    EngineText{1, 107, "LPF resonance"},
    EngineText{1, 108, "LPF drive"},
    EngineText{1, 109, "HPF frequency"},
    EngineText{1, 110, "HPF resonance"},
    EngineText{1, 111, "HPF FM"},
    EngineText{1, 112, "Reverb amount"},
    EngineText{1, 113, "Master level"},
    EngineText{1, 114, "Sidechain level"},
    EngineText{1, 115, "Master pitch"},
    EngineText{1, 116, "Tempo"},
};

constexpr std::array kFilteredEngineTexts{
    FilteredEngineText{0, 17, LpfMode::SvfBand, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfBand, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfBand, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfBand, HpfMode::Off, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfNotch, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfNotch, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfNotch, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::SvfNotch, HpfMode::Off, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::Off, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::Off, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::Off, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{0, 17, LpfMode::Off, HpfMode::Off, "LPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor12dB, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor12dB, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor12dB, HpfMode::Off, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dB, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dB, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dB, HpfMode::Off, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Transistor24dBDrive, HpfMode::Off, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfBand, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfBand, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfBand, HpfMode::Off, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfNotch, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfNotch, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::SvfNotch, HpfMode::Off, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Off, HpfMode::SvfBand, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Off, HpfMode::SvfNotch, "HPF morph"},
    FilteredEngineText{0, 18, LpfMode::Off, HpfMode::Off, "HPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfBand, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfBand, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfBand, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfBand, HpfMode::Off, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfNotch, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfNotch, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfNotch, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::SvfNotch, HpfMode::Off, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::Off, HpfMode::SvfBand, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::Off, HpfMode::SvfNotch, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::Off, HpfMode::HpLadder, "LPF morph"},
    FilteredEngineText{1, 108, LpfMode::Off, HpfMode::Off, "LPF morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor12dB, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor12dB, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor12dB, HpfMode::Off, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dB, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dB, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dB, HpfMode::Off, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dBDrive, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dBDrive, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Transistor24dBDrive, HpfMode::Off, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfBand, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfBand, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfBand, HpfMode::Off, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfNotch, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfNotch, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::SvfNotch, HpfMode::Off, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Off, HpfMode::SvfBand, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Off, HpfMode::SvfNotch, "HPF Morph"},
    FilteredEngineText{1, 111, LpfMode::Off, HpfMode::Off, "HPF Morph"},
};

std::string text_of(deluge::ui::l10n::TextId id) {
	return std::string{deluge::ui::l10n::text(id)};
}

/// @brief @p ids' texts, joined by `|`.
std::string joined(std::span<const deluge::ui::l10n::TextId> ids) {
	std::string out;
	for (size_t i = 0; i < ids.size(); ++i) {
		out += i == 0 ? "" : "|";
		out += text_of(ids[i]);
	}
	return out;
}

/// @brief @p names as a row's texts read, or "(none)" for no row.
std::string shown(const SettingNames* names) {
	if (names == nullptr) {
		return "(none)";
	}
	return text_of(names->title) + " / " + text_of(names->name) + " / " + (names->short_from_labels ? "labels" : "own")
	       + " / " + joined(names->choices) + " / " + joined(names->short_choices);
}

/// @brief The texts @p row gives, as `shown` reads a row.
std::string shown(const RowTexts& row) {
	return std::string{row.title} + " / " + std::string{row.name} + " / " + (row.short_from_labels ? "labels" : "own")
	       + " / " + std::string{row.choices} + " / " + std::string{row.short_choices};
}

/// @brief The texts @p table gives @p owner's row at @p path, or @p fallback.
template <typename Table>
std::string expected(const Table& table, NamesOwner owner, std::string_view path, const std::string& fallback) {
	const auto found =
	    std::ranges::find_if(table, [&](const RowTexts& row) { return row.owner == owner && row.path == path; });
	return found != table.end() ? shown(*found) : fallback;
}

/// @brief A row whose short spellings are labels: its owner and path, and each choice's `l10n::label` (its catalog
///        `short`, else its text), as the menu's short form shows it, joined by `|`.
struct LabelRow {
	NamesOwner owner;
	std::string_view path;
	std::string_view labels;
};

/// @brief Every row whose short spellings are labels, and the labels its choices showed before `setting_names` moved.
const std::array kLabelRows{
    LabelRow{SettingGroupId::CLIP_ARP, "arpeggiator/noteMode", "UP|DOWN|UPDN|RAND|WLK1|WLK2|WLK3|PLAY|PATT"},
    LabelRow{SettingGroupId::CLIP_ARP, "arpeggiator/octaveMode", "UP|DOWN|UPDN|ALT|RAND"},
    LabelRow{SettingGroupId::LANE_ARP, "arpeggiator/noteMode", "UP|DOWN|UPDN|RAND|WLK1|WLK2|WLK3|PLAY|PATT"},
    LabelRow{SettingGroupId::LANE_ARP, "arpeggiator/octaveMode", "UP|DOWN|UPDN|ALT|RAND"},
    LabelRow{plugin::kDelugeInstrument, "arpeggiator/noteMode", "UP|DOWN|UPDN|RAND|WLK1|WLK2|WLK3|PLAY|PATT"},
    LabelRow{plugin::kDelugeInstrument, "arpeggiator/octaveMode", "UP|DOWN|UPDN|ALT|RAND"},
    LabelRow{plugin::kDelugeInstrument, "modulator2/toModulator1", "Carriers|Mod1"},
};

/// @brief @p ids' labels, joined by `|`.
std::string labels(std::span<const deluge::ui::l10n::TextId> ids) {
	std::string out;
	for (size_t i = 0; i < ids.size(); ++i) {
		out += i == 0 ? "" : "|";
		out += deluge::ui::l10n::label(ids[i]);
	}
	return out;
}

} // namespace

// clang-format off
describe setting_name_texts("services' setting names", ${
	it("names every owner's every row as before", _ {
		for (const NamesOwner owner : kOwners) {
			for (const std::string_view path : kPaths) {
				expect(shown(services::setting_names(owner, path))).to_equal(expected(kRows, owner, path, "(none)"));
			}
		}
	});
	it("names every row as before with an audio input plugged in and without", _ {
		for (const NamesOwner owner : kOwners) {
			for (const std::string_view path : kPaths) {
				const std::string plugged = expected(kRows, owner, path, "(none)");
				plugin::SettingContext shown_for{};
				shown_for.audio_inputs_present = true;
				expect(shown(services::setting_names(owner, path, shown_for))).to_equal(plugged);
				shown_for.audio_inputs_present = false;
				expect(shown(services::setting_names(owner, path, shown_for))).to_equal(expected(kUnpluggedRows, owner, path, plugged));
			}
		}
	});
	it("labels every choice of a row whose short spellings are labels, as the menu shows them", _ {
		size_t rows = 0;
		for (const NamesOwner owner : kOwners) {
			for (const std::string_view path : kPaths) {
				const SettingNames* names = services::setting_names(owner, path);
				if (names == nullptr || !names->short_from_labels) {
					continue;
				}
				++rows;
				const auto found = std::ranges::find_if(kLabelRows, [&](const LabelRow& row) { return row.owner == owner && row.path == path; });
				expect(labels(names->choices)).to_equal(found != kLabelRows.end() ? std::string{found->labels} : std::string{"(no golden row)"});
			}
		}
		expect(rows).to_equal(kLabelRows.size());
	});
	it("names every engine param as before, renamed under the filter modes", _ {
		for (size_t engine = 0; engine < kEngines.size(); ++engine) {
			for (uint32_t id = 0; id < 512; ++id) {
				const auto plain_found = std::ranges::find_if(kEngineTexts, [&](const EngineText& e) { return e.engine == engine && e.id == id; });
				const std::string plain{plain_found != kEngineTexts.end() ? plain_found->text : "None"};
				expect(text_of(services::param_name(kEngines[engine], ParamId{id}))).to_equal(plain);
				for (const LpfMode lpf : kLpfModes) {
					for (const HpfMode hpf : kHpfModes) {
						const auto found = std::ranges::find_if(kFilteredEngineTexts, [&](const FilteredEngineText& e) { return e.engine == engine && e.id == id && e.lpf == lpf && e.hpf == hpf; });
						expect(text_of(services::param_name(kEngines[engine], ParamId{id}, {.lpf_mode = lpf, .hpf_mode = hpf}))).to_equal(found != kFilteredEngineTexts.end() ? std::string{found->text} : plain);
					}
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(setting_name_texts_spec, setting_name_texts)
