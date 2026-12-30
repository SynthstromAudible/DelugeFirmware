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

#include "ui/scenes/services/setting_names.h"

#include "effects/words.h"
#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "project/device_settings.h"
#include "project/setting_group.h"

import deluge.ui.l10n.id;
import std.compat;
import deluge.instruments.classic.params;

namespace deluge::ui::scenes::services {
namespace {
/// The menu-time tables: read when a menu or an Edit looks a setting up, never by the audio tier or an interrupt.
/// The device image places this namespace's data in SDRAM (linker/sdram_sections.x matches its name).
inline namespace menu_tables {

using l10n::TextId;
using plugin::ParamId;
using project::SettingGroupId;

/// @name The choice lists a row's options are named by, shared where rows list the same options.
/// @{
constexpr std::array<TextId, 2> kArpeggiatorArpModeChoices{{
    TextId::Off,
    TextId::On,
}};

constexpr std::array<TextId, 9> kArpeggiatorChordTypeChoices{{
    TextId::None,
    TextId::Fifth,
    TextId::Sus2,
    TextId::Minor,
    TextId::Major,
    TextId::Sus4,
    TextId::Minor7,
    TextId::Dominant7,
    TextId::Major7,
}};

constexpr std::array<TextId, 3> kArpeggiatorMpeVelocityChoices{{
    TextId::Disabled,
    TextId::PatchSourceAftertouch,
    TextId::PatchSourceY,
}};

constexpr std::array<TextId, 9> kArpeggiatorNoteModeChoices{{
    TextId::Up,
    TextId::Down,
    TextId::UpDown,
    TextId::Random,
    TextId::Walk1,
    TextId::Walk2,
    TextId::Walk3,
    TextId::AsPlayed,
    TextId::Pattern,
}};

constexpr std::array<TextId, 5> kArpeggiatorOctaveModeChoices{{
    TextId::Up,
    TextId::Down,
    TextId::UpDown,
    TextId::Alternate,
    TextId::Random,
}};

constexpr std::array<TextId, 7> kArpeggiatorPresetChoices{{
    TextId::Off,
    TextId::Up,
    TextId::Down,
    TextId::Both,
    TextId::Random,
    TextId::Walk,
    TextId::Custom,
}};

constexpr std::array<TextId, 4> kCv2SourceChoices{{
    TextId::Off,
    TextId::PatchSourceY,
    TextId::PatchSourceAftertouch,
    TextId::Velocity,
}};

constexpr std::array<TextId, 3> kDelayTypeChoices{{
    TextId::Off,
    TextId::Digital,
    TextId::Analog,
}};

constexpr std::array<TextId, 3> kDelayTypeShortChoices{{
    TextId::Off,
    TextId::Digital,
    TextId::AnalogShort,
}};

constexpr std::array<TextId, 3> kFilterRouteChoices{{
    TextId::HpfToLpf,
    TextId::LpfToHpf,
    TextId::Parallel,
}};

constexpr std::array<TextId, 4> kHpfModeChoices{{
    TextId::SvfBand,
    TextId::SvfNotch,
    TextId::Hpladder,
    TextId::Off,
}};

constexpr std::array<TextId, 4> kHpfModeShortChoices{{
    TextId::SvfBandShort,
    TextId::SvfNotchShort,
    TextId::Ladder12dbShort,
    TextId::Off,
}};

constexpr std::array<TextId, 7> kLfo1TypeChoices{{
    TextId::Sine,
    TextId::Triangle,
    TextId::Square,
    TextId::Saw,
    TextId::SampleAndHold,
    TextId::RandomWalk,
    TextId::Warble,
}};

constexpr std::array<TextId, 7> kLfo1TypeShortChoices{{
    TextId::Sine,
    TextId::Triangle,
    TextId::Square,
    TextId::Saw,
    TextId::SampleAndHold,
    TextId::RandomWalkShort,
    TextId::Warble,
}};

constexpr std::array<TextId, 2> kLinearInterpolationChoices{{
    TextId::Linear,
    TextId::Sinc,
}};

constexpr std::array<TextId, 6> kLpfModeChoices{{
    TextId::Ladder12db,
    TextId::Ladder24db,
    TextId::Drive,
    TextId::SvfBand,
    TextId::SvfNotch,
    TextId::Off,
}};

constexpr std::array<TextId, 6> kLpfModeShortChoices{{
    TextId::Ladder12dbShort,
    TextId::Ladder24dbShort,
    TextId::Drive,
    TextId::SvfBandShort,
    TextId::SvfNotchShort,
    TextId::Off,
}};

constexpr std::array<TextId, 8> kModFXTypeChoices{{
    TextId::Disabled,
    TextId::Flanger,
    TextId::Chorus,
    TextId::Phaser,
    TextId::StereoChorus,
    TextId::Warble,
    TextId::Dimension,
    TextId::Grain,
}};

constexpr std::array<TextId, 4> kModeChoices{{
    TextId::Subtractive,
    TextId::Fm,
    TextId::Ringmod,
    TextId::Dx7,
}};

constexpr std::array<TextId, 2> kModulator2ToModulator1Choices{{
    TextId::Carriers,
    TextId::Modulator1,
}};

constexpr std::array<TextId, 4> kOsc1LoopModeChoices{{
    TextId::Cut,
    TextId::Once,
    TextId::Loop,
    TextId::Stretch,
}};

constexpr std::array<TextId, 2> kOsc1TimeStretchEnableChoices{{
    TextId::Linked,
    TextId::Independent,
}};

constexpr std::array<TextId, 13> kOsc1TypeChoices{{
    TextId::Sine,
    TextId::Triangle,
    TextId::Square,
    TextId::AnalogSquare,
    TextId::Saw,
    TextId::AnalogSaw,
    TextId::Supersaw,
    TextId::Wavetable,
    TextId::Sample,
    TextId::Dx7,
    TextId::InputLeft,
    TextId::InputRight,
    TextId::InputStereo,
}};

/// With no audio input plugged in, the menu lists the left input's choice alone, as "Input".
constexpr std::array<TextId, 13> kOsc1TypeUnpluggedChoices{{
    TextId::Sine,
    TextId::Triangle,
    TextId::Square,
    TextId::AnalogSquare,
    TextId::Saw,
    TextId::AnalogSaw,
    TextId::Supersaw,
    TextId::Wavetable,
    TextId::Sample,
    TextId::Dx7,
    TextId::Input,
    TextId::InputRight,
    TextId::InputStereo,
}};

constexpr std::array<TextId, 5> kPolyphonicChoices{{
    TextId::Auto,
    TextId::Polyphonic,
    TextId::Monophonic,
    TextId::Legato,
    TextId::Choke,
}};

constexpr std::array<TextId, 3> kPriorityChoices{{
    TextId::Low,
    TextId::Medium,
    TextId::High,
}};

constexpr std::array<TextId, 3> kPriorityShortChoices{{
    TextId::Low,
    TextId::MediumShort,
    TextId::High,
}};

constexpr std::array<TextId, 3> kReverbModelChoices{{
    TextId::Freeverb,
    TextId::Mutable,
    TextId::Digital,
}};

constexpr std::array<TextId, 4> kSequenceDirectionChoices{{
    TextId::Forward,
    TextId::Reversed,
    TextId::PingPong,
    TextId::None,
}};
/// @}

/// @name The names rows have, shared by every owner and path that shows a row alike.
/// @{
constexpr SettingNames kArpeggiatorArpModeNames{
    .title = TextId::ArpModeMenuTitle, .name = TextId::Enabled, .choices = kArpeggiatorArpModeChoices};
constexpr SettingNames kArpeggiatorBassProbabilityNames{.title = TextId::ArpBassProbabilityMenuTitle,
                                                        .name = TextId::BassProbability};
constexpr SettingNames kArpeggiatorChordPolyphonyNames{.title = TextId::ArpChordPolyphonyMenuTitle,
                                                       .name = TextId::ChordPolyphony};
constexpr SettingNames kArpeggiatorChordProbabilityNames{.title = TextId::ArpChordProbabilityMenuTitle,
                                                         .name = TextId::ChordProbability};
constexpr SettingNames kArpeggiatorChordTypeNames{.title = TextId::ArpChordSimulatorMenuTitle,
                                                  .name = TextId::ChordSimulator,
                                                  .choices = kArpeggiatorChordTypeChoices};
constexpr SettingNames kArpeggiatorGateNames{.title = TextId::ArpGateMenuTitle, .name = TextId::Gate};
constexpr SettingNames kArpeggiatorGlideProbabilityNames{.title = TextId::ArpGlideProbabilityMenuTitle,
                                                         .name = TextId::GlideProbability};
constexpr SettingNames kArpeggiatorKitArpNames{
    .title = TextId::IncludeInKitArp, .name = TextId::IncludeInKitArp, .choices = kArpeggiatorArpModeChoices};
constexpr SettingNames kArpeggiatorMpeVelocityNames{
    .title = TextId::Velocity, .name = TextId::Velocity, .choices = kArpeggiatorMpeVelocityChoices};
constexpr SettingNames kArpeggiatorNoteModeNames{.title = TextId::ArpNoteModeMenuTitle,
                                                 .name = TextId::NoteMode,
                                                 .choices = kArpeggiatorNoteModeChoices,
                                                 .short_from_labels = true};
constexpr SettingNames kArpeggiatorNoteProbabilityNames{.title = TextId::NoteProbabilityMenuTitle,
                                                        .name = TextId::NoteProbability};
constexpr SettingNames kArpeggiatorNumOctavesNames{.title = TextId::ArpOctavesMenuTitle,
                                                   .name = TextId::NumberOfOctaves};
constexpr SettingNames kArpeggiatorOctaveModeNames{.title = TextId::ArpOctaveModeMenuTitle,
                                                   .name = TextId::OctaveMode,
                                                   .choices = kArpeggiatorOctaveModeChoices,
                                                   .short_from_labels = true};
constexpr SettingNames kArpeggiatorPresetNames{
    .title = TextId::ArpPresetMenuTitle, .name = TextId::Preset, .choices = kArpeggiatorPresetChoices};
constexpr SettingNames kArpeggiatorRandomizerLockNames{
    .title = TextId::ArpRandomizerLockTitle, .name = TextId::RandomizerLock, .choices = kArpeggiatorArpModeChoices};
constexpr SettingNames kArpeggiatorRatchetAmountNames{.title = TextId::ArpRatchetsMenuTitle,
                                                      .name = TextId::NumberOfRatchets};
constexpr SettingNames kArpeggiatorRatchetProbabilityNames{.title = TextId::ArpRatchetProbabilityMenuTitle,
                                                           .name = TextId::RatchetProbability};
constexpr SettingNames kArpeggiatorRateNames{.title = TextId::ArpRateMenuTitle, .name = TextId::Rate};
constexpr SettingNames kArpeggiatorRhythmNames{.title = TextId::ArpRhythmMenuTitle, .name = TextId::Rhythm};
constexpr SettingNames kArpeggiatorSequenceLengthNames{.title = TextId::ArpSequenceLengthMenuTitle,
                                                       .name = TextId::SequenceLength};
constexpr SettingNames kArpeggiatorSpreadGateNames{.title = TextId::ArpSpreadGateMenuTitle, .name = TextId::SpreadGate};
constexpr SettingNames kArpeggiatorSpreadOctaveNames{.title = TextId::ArpSpreadOctaveMenuTitle,
                                                     .name = TextId::SpreadOctave};
constexpr SettingNames kArpeggiatorSpreadVelocityNames{.title = TextId::SpreadVelocityMenuTitle,
                                                       .name = TextId::SpreadVelocity};
constexpr SettingNames kArpeggiatorStepRepeatNames{.title = TextId::ArpStepRepeatMenuTitle, .name = TextId::StepRepeat};
constexpr SettingNames kArpeggiatorSwapProbabilityNames{.title = TextId::ArpSwapProbabilityMenuTitle,
                                                        .name = TextId::SwapProbability};
constexpr SettingNames kArpeggiatorSyncLevelNames{.title = TextId::ArpSyncMenuTitle, .name = TextId::Sync};
constexpr SettingNames kAttackNames{.title = TextId::Attack, .name = TextId::Attack};
constexpr SettingNames kAudioCompressorCompBlendNames{.title = TextId::Blend, .name = TextId::Blend};
constexpr SettingNames kAudioCompressorCompHPFNames{.title = TextId::Hpf, .name = TextId::Hpf};
constexpr SettingNames kAudioCompressorRatioNames{.title = TextId::Ratio, .name = TextId::Ratio};
constexpr SettingNames kAudioCompressorReleaseNames{.title = TextId::Release, .name = TextId::Release};
constexpr SettingNames kBendRangeNames{.title = TextId::Normal, .name = TextId::Normal};
/// A kit row's own bend range: `drumBendRangeMenu`, the one bend item a kit row shows.
constexpr SettingNames kDrumBendRangeNames{.title = TextId::BendRange, .name = TextId::BendRange};
constexpr SettingNames kBendRangeNames2{.title = TextId::PolyFingerMpe, .name = TextId::PolyFingerMpe};
constexpr SettingNames kClippingAmountNames{.title = TextId::Saturation, .name = TextId::Saturation};
constexpr SettingNames kCollapseAftertouchNames{.title = TextId::PatchSourceAftertouch,
                                                .name = TextId::PatchSourceAftertouch};
constexpr SettingNames kCollapseMpeNames{.title = TextId::Mpe, .name = TextId::Mpe};
constexpr SettingNames kCv2SourceNames{
    .title = TextId::Cv2Source, .name = TextId::Cv2Source, .choices = kCv2SourceChoices};
constexpr SettingNames kDelayPingPongNames{
    .title = TextId::DelayPingpong, .name = TextId::Pingpong, .choices = kArpeggiatorArpModeChoices};
constexpr SettingNames kDelaySyncLevelNames{.title = TextId::DelaySync, .name = TextId::Sync};
constexpr SettingNames kDelayTypeNames{.title = TextId::DelayType,
                                       .name = TextId::Type,
                                       .choices = kDelayTypeChoices,
                                       .short_choices = kDelayTypeShortChoices};
constexpr std::array<TextId, 4> kEnvelopeModeChoices{{TextId::Adsr, TextId::Ahd, TextId::Ar, TextId::Mpe}};
constexpr std::array<TextId, 2> kEnvelopeFollowChoices{{TextId::EnvFollowZ, TextId::EnvFollowY}};
constexpr std::array<TextId, 2> kEnvelopeFollowShortChoices{{TextId::EnvFollowZShort, TextId::EnvFollowYShort}};
constexpr SettingNames kEnvelopeModeNames{
    .title = TextId::EnvModeMenuTitle, .name = TextId::Mode, .choices = kEnvelopeModeChoices};
constexpr SettingNames kEnvelopeCurveNames{.title = TextId::EnvCurveMenuTitle, .name = TextId::Curve};
constexpr SettingNames kEnvelopeFollowNames{.title = TextId::EnvFollowMenuTitle,
                                            .name = TextId::Follow,
                                            .choices = kEnvelopeFollowChoices,
                                            .short_choices = kEnvelopeFollowShortChoices};
constexpr SettingNames kDeviceDefinitionFileNameNames{.title = TextId::MidiDeviceDefinitionLinked,
                                                      .name = TextId::MidiDeviceDefinitionLinked};
constexpr SettingNames kFilterRouteNames{
    .title = TextId::FilterRoute, .name = TextId::FilterRoute, .choices = kFilterRouteChoices};
constexpr SettingNames kHideUnlabeledCCNames{.title = TextId::MidiDeviceDefinitionHide,
                                             .name = TextId::MidiDeviceDefinitionHide};
constexpr SettingNames kHpfModeNames{
    .title = TextId::HpfMode, .name = TextId::Mode, .choices = kHpfModeChoices, .short_choices = kHpfModeShortChoices};
constexpr SettingNames kInputChannelNames{.title = TextId::AudioSource, .name = TextId::AudioSource};
constexpr SettingNames kLfo1SyncLevelNames{.title = TextId::LfoSync, .name = TextId::Sync};
constexpr SettingNames kLfo1TypeNames{.title = TextId::LfoType,
                                      .name = TextId::Shape,
                                      .choices = kLfo1TypeChoices,
                                      .short_choices = kLfo1TypeShortChoices};
constexpr SettingNames kLinearInterpolationNames{
    .title = TextId::AudioInterpolation, .name = TextId::Interpolation, .choices = kLinearInterpolationChoices};
constexpr SettingNames kLpfModeNames{
    .title = TextId::LpfMode, .name = TextId::Mode, .choices = kLpfModeChoices, .short_choices = kLpfModeShortChoices};
constexpr SettingNames kMaxVoicesNames{.title = TextId::MaxVoices, .name = TextId::MaxVoices};
constexpr SettingNames kMidiBankNames{.title = TextId::MidiBank, .name = TextId::Bank};
constexpr SettingNames kMidiOutputChannelNames{.title = TextId::Channel, .name = TextId::Channel};
constexpr SettingNames kMidiOutputNoteForDrumNames{.title = TextId::Note, .name = TextId::Note};
constexpr SettingNames kMidiPGMNames{.title = TextId::MidiPgmNumbMenuTitle, .name = TextId::Pgm};
constexpr SettingNames kMidiSubNames{.title = TextId::MidiSubBank, .name = TextId::SubBankShort};
constexpr SettingNames kModFXTypeNames{.title = TextId::ModfxType, .name = TextId::Type, .choices = kModFXTypeChoices};
constexpr SettingNames kModeNames{.title = TextId::SynthMode, .name = TextId::SynthMode, .choices = kModeChoices};
constexpr SettingNames kModulator1RetrigPhaseNames{.title = TextId::FmModRetrigMenuTitle,
                                                   .name = TextId::RetriggerPhase};
constexpr SettingNames kModulator1TransposeNames{.title = TextId::FmModTranMenuTitle, .name = TextId::Transpose};
constexpr SettingNames kModulator2ToModulator1Names{.title = TextId::FmMod2DestMenuTitle,
                                                    .name = TextId::Destination,
                                                    .choices = kModulator2ToModulator1Choices,
                                                    .short_from_labels = true};
constexpr SettingNames kOsc1LinearInterpolationNames{
    .title = TextId::SampInterpMenuTitle, .name = TextId::Interpolation, .choices = kLinearInterpolationChoices};
constexpr SettingNames kOsc1LoopModeNames{
    .title = TextId::SampRepeatMenuTitle, .name = TextId::RepeatMode, .choices = kOsc1LoopModeChoices};
constexpr SettingNames kOsc1RetrigPhaseNames{.title = TextId::OscRPhaseMenuTitle, .name = TextId::RetriggerPhase};
constexpr SettingNames kOsc1ReversedNames{.title = TextId::SampReverseMenuTitle, .name = TextId::Reverse};
constexpr SettingNames kOsc1TimeStretchAmountNames{.title = TextId::SampSpeedMenuTitle, .name = TextId::Speed};
constexpr SettingNames kOsc1TimeStretchEnableNames{
    .title = TextId::PitchSpeed, .name = TextId::PitchSpeed, .choices = kOsc1TimeStretchEnableChoices};
constexpr SettingNames kOsc1TransposeNames{.title = TextId::OscTransposeMenuTitle, .name = TextId::Transpose};
/// The DX7's pitch, on its page (OSC1's in DX7 mode): no oscillator number in its titles.
constexpr SettingNames kDx7TransposeNames{.title = TextId::Transpose, .name = TextId::Transpose};
constexpr SettingNames kDx7RetrigPhaseNames{.title = TextId::RetriggerPhase, .name = TextId::RetriggerPhase};
constexpr SettingNames kOsc1TypeNames{
    .title = TextId::OscTypeMenuTitle, .name = TextId::Type, .choices = kOsc1TypeChoices};
constexpr SettingNames kOsc1TypeUnpluggedNames{
    .title = TextId::OscTypeMenuTitle, .name = TextId::Type, .choices = kOsc1TypeUnpluggedChoices};
constexpr SettingNames kOsc2OscillatorSyncNames{.title = TextId::OscillatorSync, .name = TextId::OscillatorSync};
constexpr SettingNames kOutputMpeYNames{.title = TextId::YAxisConversion, .name = TextId::YAxisConversion};
constexpr SettingNames kOutputRecordingFromNames{.title = TextId::Track, .name = TextId::Track};
constexpr SettingNames kPolyphonicNames{
    .title = TextId::Polyphony, .name = TextId::Polyphony, .choices = kPolyphonicChoices};
constexpr SettingNames kPriorityNames{.title = TextId::Priority,
                                      .name = TextId::Priority,
                                      .choices = kPriorityChoices,
                                      .short_choices = kPriorityShortChoices};
constexpr SettingNames kReverbCompressorAttackNames{.title = TextId::SidechAttackMenuTitle, .name = TextId::Attack};
constexpr SettingNames kReverbCompressorReleaseNames{.title = TextId::SidechReleaseMenuTitle, .name = TextId::Release};
constexpr SettingNames kReverbCompressorShapeNames{.title = TextId::SidechShapeMenuTitle, .name = TextId::Shape};
constexpr SettingNames kReverbDampeningNames{.title = TextId::Damping, .name = TextId::Damping};
constexpr SettingNames kReverbLpfNames{.title = TextId::Lpf, .name = TextId::Lpf};
constexpr SettingNames kReverbModelNames{.title = TextId::Model, .name = TextId::Model, .choices = kReverbModelChoices};
constexpr SettingNames kReverbPanNames{.title = TextId::ReverbPan, .name = TextId::Pan};
constexpr SettingNames kReverbRoomSizeNames{.title = TextId::Time, .name = TextId::Time};
constexpr SettingNames kReverbWidthNames{.title = TextId::Diffusion, .name = TextId::Diffusion};
constexpr SettingNames kReversedNames{.title = TextId::Reverse, .name = TextId::Reverse};
constexpr SettingNames kSequenceDirectionNames{
    .title = TextId::PlayDirection, .name = TextId::PlayDirection, .choices = kSequenceDirectionChoices};
/// A clip's directions are the first three: it has no parent to obey.
constexpr SettingNames kClipSequenceDirectionNames{.title = TextId::PlayDirection,
                                                   .name = TextId::PlayDirection,
                                                   .choices = std::span{kSequenceDirectionChoices}.first(3)};
constexpr SettingNames kSideChainSendNames{.title = TextId::SendToSidechMenuTitle, .name = TextId::SendToSidechain};
constexpr SettingNames kSidechainSyncLevelNames{.title = TextId::SidechainSync, .name = TextId::Sync};
constexpr SettingNames kStutterQuantizedNames{.title = TextId::Quantize, .name = TextId::Quantize};
constexpr SettingNames kSwingIntervalNames{.title = TextId::SwingInterval, .name = TextId::SwingInterval};
constexpr SettingNames kTrackLinkNames{.title = TextId::TrackLink, .name = TextId::TrackLink};
constexpr SettingNames kTransposeNames{.title = TextId::MasterTranMenuTitle, .name = TextId::MasterTranspose};
constexpr SettingNames kTransposeNames2{.title = TextId::Transpose, .name = TextId::Transpose};
constexpr SettingNames kUnisonDetuneNames{.title = TextId::UnisonDetuneMenuTitle, .name = TextId::UnisonDetune};
constexpr SettingNames kUnisonNumNames{.title = TextId::UnisonNumberMenuTitle, .name = TextId::UnisonNumber};
constexpr SettingNames kUnisonSpreadNames{.title = TextId::UnisonStereoSpreadMenuTitle,
                                          .name = TextId::UnisonStereoSpread};

/// @name The device's own settings' names.
/// @{
constexpr std::array<TextId, 2> kPatchCablePolarityChoices{{TextId::PolarityUnipolar, TextId::PolarityBipolar}};
constexpr SettingNames kPatchCablePolarityNames{
    .title = TextId::DefaultPolarity, .name = TextId::DefaultPolarity, .choices = kPatchCablePolarityChoices};
/// The defaults page's rows. A default range's two ends are named as their one item is.
constexpr SettingNames kDefaultTempoNames{.title = TextId::DefaultTempo, .name = TextId::Tempo};
constexpr SettingNames kDefaultSwingNames{.title = TextId::DefaultSwing, .name = TextId::SwingAmount};
constexpr SettingNames kDefaultKeyNames{.title = TextId::DefaultKey, .name = TextId::Key};
constexpr SettingNames kDefaultMagnitudeNames{.title = TextId::DefaultResolMenuTitle, .name = TextId::Resolution};
constexpr SettingNames kDefaultSwingIntervalNames{.title = TextId::DefaultSwing, .name = TextId::SwingInterval};
/// The preset scales in their own order, then random and none: the scales' own names.
constexpr std::array<TextId, 18> kDefaultScaleChoices{{
    TextId::ScaleMajor,
    TextId::ScaleMinor,
    TextId::ScaleDorian,
    TextId::ScalePhrygian,
    TextId::ScaleLydian,
    TextId::ScaleMixolydian,
    TextId::ScaleLocrian,
    TextId::ScaleMelodicMinor,
    TextId::ScaleHarmonicMinor,
    TextId::ScaleHungarianMinor,
    TextId::ScaleMarva,
    TextId::ScaleArabian,
    TextId::ScaleWholeTone,
    TextId::ScaleBlues,
    TextId::ScalePentatonicMinor,
    TextId::ScaleHirajoshi,
    TextId::ScaleRandom,
    TextId::ScaleNone,
}};
constexpr SettingNames kDefaultScaleNames{
    .title = TextId::InitScale, .name = TextId::InitScale, .choices = kDefaultScaleChoices};
constexpr SettingNames kDefaultVelocityNames{.title = TextId::DefaultVelocMenuTitle, .name = TextId::Velocity};
constexpr SettingNames kDefaultBendRangeNames{.title = TextId::DefaultBendR, .name = TextId::BendRange};
constexpr SettingNames kDefaultMetronomeVolumeNames{.title = TextId::DefaultMetroMenuTitle, .name = TextId::Metronome};
constexpr std::array<TextId, 4> kDefaultStartupSongChoices{{
    TextId::DefaultUiDefaultStartupSongModeBlank,
    TextId::DefaultUiDefaultStartupSongModeTemplate,
    TextId::DefaultUiDefaultStartupSongModeLastOpened,
    TextId::DefaultUiDefaultStartupSongModeLastSaved,
}};
constexpr SettingNames kDefaultStartupSongNames{.title = TextId::DefaultUiDefaultStartupSongMode,
                                                .name = TextId::DefaultUiDefaultStartupSongMode,
                                                .choices = kDefaultStartupSongChoices};
constexpr std::array<TextId, 4> kDefaultSliceModeChoices{{
    TextId::Cut,
    TextId::Once,
    TextId::Loop,
    TextId::Stretch,
}};
constexpr SettingNames kDefaultSliceModeNames{
    .title = TextId::DefaultSliceModeMenuTitle, .name = TextId::DefaultSliceMode, .choices = kDefaultSliceModeChoices};
constexpr SettingNames kDefaultCpuIndicatorNames{.title = TextId::DefaultHighCpuUsageIndicator,
                                                 .name = TextId::DefaultHighCpuUsageIndicator};
constexpr SettingNames kDefaultHoldTimeNames{.title = TextId::HoldTime, .name = TextId::HoldTime};
constexpr SettingNames kDefaultRecordQuantizeNames{.title = TextId::Quantization, .name = TextId::Quantization};
constexpr SettingNames kDefaultRecordMarginsNames{.title = TextId::LoopMargins, .name = TextId::LoopMargins};
constexpr std::array<TextId, 4> kDefaultThresholdRecordingChoices{{
    TextId::Disabled,
    TextId::Low,
    TextId::Medium,
    TextId::High,
}};
constexpr SettingNames kDefaultThresholdRecordingNames{
    .title = TextId::Mode, .name = TextId::Mode, .choices = kDefaultThresholdRecordingChoices};
constexpr std::array<TextId, 5> kDefaultNewClipTypeChoices{{
    TextId::NewClipTypeSynth,
    TextId::NewClipTypeKit,
    TextId::NewClipTypeMidi,
    TextId::NewClipTypeCv,
    TextId::NewClipTypeAudio,
}};
constexpr SettingNames kDefaultNewClipTypeNames{
    .title = TextId::DefaultNewClipType, .name = TextId::DefaultNewClipType, .choices = kDefaultNewClipTypeChoices};
constexpr SettingNames kDefaultUseLastClipTypeNames{.title = TextId::DefaultUseLastClipType,
                                                    .name = TextId::DefaultUseLastClipType};
constexpr SettingNames kDefaultAutomationInterpolateNames{.title = TextId::DefaultAutomationInterpolation,
                                                          .name = TextId::DefaultAutomationInterpolation};
constexpr SettingNames kDefaultAutomationClearNames{.title = TextId::DefaultAutomationClear,
                                                    .name = TextId::DefaultAutomationClear};
constexpr SettingNames kDefaultAutomationShiftNames{.title = TextId::DefaultAutomationShift,
                                                    .name = TextId::DefaultAutomationShift};
constexpr SettingNames kDefaultAutomationNudgeNoteNames{.title = TextId::DefaultAutomationNudgeNote,
                                                        .name = TextId::DefaultAutomationNudgeNote};
constexpr SettingNames kDefaultAutomationNoAuditionShortcutsNames{
    .title = TextId::DefaultAutomationDisableAuditionPadShortcuts,
    .name = TextId::DefaultAutomationDisableAuditionPadShortcuts};
/// The play cursor's forms, in the row's order: fast, off, slow.
constexpr std::array<TextId, 3> kPlayCursorChoices{{TextId::Fast, TextId::Disabled, TextId::Slow}};
constexpr SettingNames kPlayCursorNames{
    .title = TextId::PlayCursor, .name = TextId::PlayCursor, .choices = kPlayCursorChoices};
constexpr std::array<TextId, 2> kShortcutsVersionChoices{{TextId::ShortcutsVersion1, TextId::ShortcutsVersion3}};
constexpr SettingNames kShortcutsVersionNames{
    .title = TextId::ShortcutsVerMenuTitle, .name = TextId::ShortcutsVersion, .choices = kShortcutsVersionChoices};
/// The pads' and the screen's rows, each named as its menu item is.
constexpr std::array<TextId, 3> kTextKeyboardChoices{
    {TextId::TextKeyboardQwerty, TextId::TextKeyboardAzerty, TextId::TextKeyboardQwertz}};
constexpr SettingNames kTextKeyboardNames{
    .title = TextId::KeyLayout, .name = TextId::KeyboardForText, .choices = kTextKeyboardChoices};
/// The nine pad colours, in the rows' order.
constexpr std::array<TextId, 9> kPadColourChoices{{
    TextId::Red,
    TextId::Green,
    TextId::Blue,
    TextId::Yellow,
    TextId::Cyan,
    TextId::Magenta,
    TextId::Amber,
    TextId::White,
    TextId::Pink,
}};
constexpr SettingNames kPadColourActiveNames{
    .title = TextId::Active, .name = TextId::Active, .choices = kPadColourChoices};
constexpr SettingNames kPadColourStoppedNames{
    .title = TextId::Stopped, .name = TextId::Stopped, .choices = kPadColourChoices};
constexpr SettingNames kPadColourMutedNames{
    .title = TextId::Muted, .name = TextId::Muted, .choices = kPadColourChoices};
constexpr SettingNames kPadColourSoloedNames{
    .title = TextId::Soloed, .name = TextId::Soloed, .choices = kPadColourChoices};
constexpr SettingNames kPadColourFillNames{.title = TextId::Fill, .name = TextId::Fill, .choices = kPadColourChoices};
constexpr SettingNames kPadColourOnceNames{.title = TextId::Once, .name = TextId::Once, .choices = kPadColourChoices};
constexpr SettingNames kAccessibilityShortcutsNames{.title = TextId::DefaultAccessibilityShortcuts,
                                                    .name = TextId::DefaultAccessibilityShortcuts};
constexpr std::array<TextId, 3> kMenuHighlightingChoices{
    {TextId::FullInversion, TextId::PartialInversion, TextId::NoInversion}};
constexpr SettingNames kMenuHighlightingNames{.title = TextId::DefaultAccessibilityMenuHighlighting,
                                              .name = TextId::DefaultAccessibilityMenuHighlighting,
                                              .choices = kMenuHighlightingChoices};
constexpr std::array<TextId, 2> kSessionLayoutChoices{{TextId::DefaultUiSongLayoutRows, TextId::DefaultUiGrid}};
constexpr SettingNames kSessionLayoutNames{
    .title = TextId::DefaultUiLayout, .name = TextId::DefaultUiLayout, .choices = kSessionLayoutChoices};
constexpr std::array<TextId, 3> kGridActiveModeChoices{
    {TextId::DefaultUiDefaultGridActiveModeSelection, TextId::Green, TextId::Blue}};
constexpr SettingNames kGridActiveModeNames{.title = TextId::DefaultUiDefaultGridActiveMode,
                                            .name = TextId::DefaultUiDefaultGridActiveMode,
                                            .choices = kGridActiveModeChoices};
constexpr SettingNames kGridAllowGreenSelectionNames{.title = TextId::DefaultUiDefaultGridAllowGreenSelection,
                                                     .name = TextId::DefaultUiDefaultGridAllowGreenSelection};
constexpr SettingNames kGridEmptyPadsUnarmNames{.title = TextId::DefaultUiDefaultGridEmptyPadsUnarm,
                                                .name = TextId::DefaultUiDefaultGridEmptyPadsUnarm};
constexpr SettingNames kGridEmptyPadsCreateRecNames{.title = TextId::DefaultUiDefaultGridEmptyPadsCreateRec,
                                                    .name = TextId::DefaultUiDefaultGridEmptyPadsCreateRec};
constexpr std::array<TextId, 3> kKeyboardLayoutChoices{
    {TextId::KeyboardLayoutIsomorphic, TextId::KeyboardLayoutInKey, TextId::KeyboardLayoutPiano}};
constexpr SettingNames kKeyboardLayoutNames{
    .title = TextId::DefaultUiLayout, .name = TextId::DefaultUiLayout, .choices = kKeyboardLayoutChoices};
constexpr SettingNames kVelocityMomentaryNames{.title = TextId::DefaultUiKbControlsVelocityMomentary,
                                               .name = TextId::DefaultUiKbControlsVelocityMomentary};
constexpr SettingNames kModwheelMomentaryNames{.title = TextId::DefaultUiKbControlsModwheelMomentary,
                                               .name = TextId::DefaultUiKbControlsModwheelMomentary};
constexpr std::array<TextId, 3> kFavouritesLayoutChoices{{TextId::DefaultUiDefaultFavouritesLayoutFavourites,
                                                          TextId::DefaultUiDefaultFavouritesLayoutFavouritesAndBanks,
                                                          TextId::Off}};
constexpr SettingNames kFavouritesLayoutNames{
    .title = TextId::DefaultUiFavourites, .name = TextId::DefaultUiFavourites, .choices = kFavouritesLayoutChoices};
constexpr SettingNames kPadBrightnessNames{.title = TextId::DefaultPadBrightnessMenuTitle,
                                           .name = TextId::DefaultPadBrightness};
constexpr std::array<TextId, 4> kScreensaverModeChoices{
    {TextId::Off, TextId::ScreensaverModeBlank, TextId::ScreensaverModeStarscape, TextId::ScreensaverModeDeluge}};
constexpr SettingNames kScreensaverModeNames{
    .title = TextId::ScreensaverMode, .name = TextId::ScreensaverMode, .choices = kScreensaverModeChoices};
constexpr SettingNames kScreensaverTimeoutNames{.title = TextId::ScreensaverTimeout,
                                                .name = TextId::ScreensaverTimeout};
constexpr std::array<TextId, 3> kSamplePreviewChoices{{TextId::Disabled, TextId::Conditional, TextId::Enabled}};
constexpr SettingNames kSamplePreviewNames{
    .title = TextId::SamplePreview, .name = TextId::SamplePreview, .choices = kSamplePreviewChoices};
constexpr SettingNames kCountInNames{.title = TextId::RecCountIn, .name = TextId::CountIn};
constexpr std::array<TextId, 3> kMonitorModeChoices{{TextId::Conditional, TextId::Enabled, TextId::Disabled}};
constexpr SettingNames kMonitorModeNames{
    .title = TextId::Monitoring, .name = TextId::SamplingMonitoring, .choices = kMonitorModeChoices};
constexpr SettingNames kUsbAudioEnabledNames{.title = TextId::UsbAudio, .name = TextId::Enabled};
constexpr SettingNames kUsbDirectMonitoringNames{.title = TextId::UsbInput, .name = TextId::UsbSmartMonitoring};
constexpr std::array<TextId, 2> kUsbOutputSourceChoices{{TextId::MainMix, TextId::LineIn}};
constexpr SettingNames kUsbOutputSourceNames{
    .title = TextId::UsbOutput, .name = TextId::Output, .choices = kUsbOutputSourceChoices};
constexpr std::array<TextId, 3> kUsbRoleChoices{{TextId::Auto, TextId::Computer, TextId::Devices}};
constexpr SettingNames kUsbRoleNames{.title = TextId::UsbPort, .name = TextId::UsbPort, .choices = kUsbRoleChoices};
constexpr SettingNames kTriggerInPpqnNames{.title = TextId::InputPpqn, .name = TextId::Ppqn};
constexpr SettingNames kTriggerInAutoStartNames{.title = TextId::AutoStart, .name = TextId::AutoStart};
constexpr SettingNames kTriggerOutPpqnNames{.title = TextId::OutputPpqn, .name = TextId::Ppqn};
constexpr SettingNames kMidiClockOutNames{.title = TextId::MidiClockOut, .name = TextId::Output};
constexpr SettingNames kMidiClockInNames{.title = TextId::MidiClockIn, .name = TextId::Input};
constexpr SettingNames kTempoMagnitudeMatchingNames{.title = TextId::TempoMagnitudeMatching,
                                                    .name = TextId::TempoMagnitudeMatching};
/// MIDI follow's rows and the MIDI page's own. The feedback channels after the follow channels' own names are the
/// track's channel alone and with each of them, as the feedback's channel item names them.
constexpr SettingNames kFollowKitRootNoteNames{.title = TextId::FollowKitRootNote, .name = TextId::FollowKitRootNote};
constexpr std::array<TextId, 8> kFollowFeedbackChannelChoices{{
    TextId::None,
    TextId::FollowChannelA,
    TextId::FollowChannelB,
    TextId::FollowChannelC,
    TextId::FollowFeedbackChannelTrack,
    TextId::FollowFeedbackChannelTrackAndA,
    TextId::FollowFeedbackChannelTrackAndB,
    TextId::FollowFeedbackChannelTrackAndC,
}};
constexpr SettingNames kFollowFeedbackChannelNames{
    .title = TextId::Channel, .name = TextId::Channel, .choices = kFollowFeedbackChannelChoices};
constexpr std::array<TextId, 4> kFollowFeedbackAutomationChoices{{
    TextId::Disabled,
    TextId::Low,
    TextId::Medium,
    TextId::High,
}};
constexpr SettingNames kFollowFeedbackAutomationNames{.title = TextId::FollowFeedbackAutomation,
                                                      .name = TextId::FollowFeedbackAutomation,
                                                      .choices = kFollowFeedbackAutomationChoices};
constexpr SettingNames kFollowFeedbackFilterNames{.title = TextId::FollowFeedbackFilter,
                                                  .name = TextId::FollowFeedbackFilter};
constexpr SettingNames kFollowDisplayParamNames{.title = TextId::FollowDisplayParam,
                                                .name = TextId::FollowDisplayParam};
constexpr SettingNames kMidiSelectKitRowNames{.title = TextId::SelectKitRow, .name = TextId::SelectKitRow};
constexpr SettingNames kMidiThruNames{.title = TextId::MidiThru, .name = TextId::MidiThru};
constexpr std::array<TextId, 2> kMidiTransposeChoices{{TextId::TransposeInkey, TextId::TransposeChromatic}};
constexpr SettingNames kMidiTransposeNames{
    .title = TextId::Transpose, .name = TextId::Transpose, .choices = kMidiTransposeChoices};
constexpr std::array<TextId, 4> kMidiTakeoverChoices{{TextId::Jump, TextId::PickUp, TextId::Scale, TextId::Relative}};
constexpr SettingNames kMidiTakeoverNames{
    .title = TextId::Takeover, .name = TextId::Takeover, .choices = kMidiTakeoverChoices};
constexpr SettingNames kDifferentiateInputsNames{.title = TextId::DifferentiateInputs,
                                                 .name = TextId::DifferentiateInputs};
/// The CV outputs' and the gate outputs' rows. Every output's row of a kind shares its names; a gate's mode lists the
/// clock or the run signal only on the gate whose row has that choice.
constexpr SettingNames kCvVoltsPerOctaveNames{.title = TextId::CvVPerOctaveMenuTitle, .name = TextId::VoltsPerOctave};
constexpr SettingNames kCvTransposeNames{.title = TextId::CvTransposeMenuTitle, .name = TextId::Transpose};
constexpr std::array<TextId, 2> kGateModeChoices{{TextId::VTrigger, TextId::STrigger}};
constexpr SettingNames kGateModeNames{
    .title = TextId::GateModeTitle, .name = TextId::GateModeTitle, .choices = kGateModeChoices};
constexpr std::array<TextId, 3> kRunGateModeChoices{{TextId::VTrigger, TextId::STrigger, TextId::RunSignal}};
constexpr SettingNames kRunGateModeNames{
    .title = TextId::GateModeTitle, .name = TextId::GateModeTitle, .choices = kRunGateModeChoices};
constexpr std::array<TextId, 3> kClockGateModeChoices{{TextId::VTrigger, TextId::STrigger, TextId::Clock}};
constexpr SettingNames kClockGateModeNames{
    .title = TextId::GateModeTitle, .name = TextId::GateModeTitle, .choices = kClockGateModeChoices};
constexpr SettingNames kGateMinOffTimeNames{.title = TextId::MinimumOffTime, .name = TextId::MinimumOffTime};
/// The stem export's options: the plain and the drums' normalization share their item's name.
constexpr SettingNames kStemNormalizeNames{.title = TextId::ConfigureExportStemsNormalization,
                                           .name = TextId::ConfigureExportStemsNormalization};
constexpr SettingNames kStemToSilenceNames{.title = TextId::ConfigureExportStemsSilence,
                                           .name = TextId::ConfigureExportStemsSilence};
constexpr SettingNames kStemSongFxNames{.title = TextId::ConfigureExportStemsSongfx,
                                        .name = TextId::ConfigureExportStemsSongfx};
constexpr SettingNames kStemKitFxNames{.title = TextId::ConfigureExportStemsKitfx,
                                       .name = TextId::ConfigureExportStemsKitfx};
constexpr SettingNames kStemOfflineNames{.title = TextId::ConfigureExportStemsOfflineRendering,
                                         .name = TextId::ConfigureExportStemsOfflineRendering};
constexpr SettingNames kStemMixdownNames{.title = TextId::ConfigureExportStemsMixdown,
                                         .name = TextId::ConfigureExportStemsMixdown};
/// The community features' names: each row's name is its menu item's, and a feature with choices of its own names
/// them in its values' order.
constexpr std::array<TextId, 2> kSyncScalingActionChoices{
    {TextId::SyncScalingActionSyncScaling, TextId::SyncScalingActionFill}};
constexpr std::array<TextId, 3> kShortcutOverlayChoices{
    {TextId::Off, TextId::ShortcutOverlayMenuOnly, TextId::ShortcutOverlayMenuAndClip}};
constexpr SettingNames kFeatureDrumRandomizerNames{.title = TextId::CommunityFeatureDrumRandomizer,
                                                   .name = TextId::CommunityFeatureDrumRandomizer};
constexpr SettingNames kFeatureQuantizeNames{.title = TextId::CommunityFeatureQuantize,
                                             .name = TextId::CommunityFeatureQuantize};
constexpr SettingNames kFeatureFineTempoKnobNames{.title = TextId::CommunityFeatureFineTempoKnob,
                                                  .name = TextId::CommunityFeatureFineTempoKnob};
constexpr SettingNames kFeatureCatchNotesNames{.title = TextId::CommunityFeatureCatchNotes,
                                               .name = TextId::CommunityFeatureCatchNotes};
constexpr SettingNames kFeatureDeleteUnusedKitRowsNames{.title = TextId::CommunityFeatureDeleteUnusedKitRows,
                                                        .name = TextId::CommunityFeatureDeleteUnusedKitRows};
constexpr SettingNames kFeatureAltGoldenKnobDelayParamsNames{.title = TextId::CommunityFeatureAltDelayParams,
                                                             .name = TextId::CommunityFeatureAltDelayParams};
constexpr SettingNames kFeatureSyncScalingActionNames{.title = TextId::CommunityFeatureSyncScalingAction,
                                                      .name = TextId::CommunityFeatureSyncScalingAction,
                                                      .choices = kSyncScalingActionChoices};
constexpr SettingNames kFeatureHighlightIncomingNotesNames{.title = TextId::CommunityFeatureHighlightIncomingNotes,
                                                           .name = TextId::CommunityFeatureHighlightIncomingNotes};
constexpr SettingNames kFeatureDisplayNornsLayoutNames{.title = TextId::CommunityFeatureNornsLayout,
                                                       .name = TextId::CommunityFeatureNornsLayout};
constexpr SettingNames kFeatureStickyShiftNames{.title = TextId::CommunityFeatureStickyShift,
                                                .name = TextId::CommunityFeatureStickyShift};
constexpr SettingNames kFeatureLightShiftNames{.title = TextId::CommunityFeatureLightShift,
                                               .name = TextId::CommunityFeatureLightShift};
constexpr SettingNames kFeatureEnableKeyboardViewSidebarMenuExitNames{
    .title = TextId::CommunityFeatureKeyboardViewSidebarMenuExit,
    .name = TextId::CommunityFeatureKeyboardViewSidebarMenuExit};
constexpr SettingNames kFeatureEnableLaunchEventPlayheadNames{.title = TextId::CommunityFeatureLaunchEventPlayhead,
                                                              .name = TextId::CommunityFeatureLaunchEventPlayhead};
constexpr SettingNames kFeatureDisplayChordKeyboardNames{.title = TextId::CommunityFeatureChordKeyboard,
                                                         .name = TextId::CommunityFeatureChordKeyboard};
constexpr SettingNames kFeatureAlternativePlaybackStartBehaviourNames{
    .title = TextId::CommunityFeatureAlternativePlaybackStartBehaviour,
    .name = TextId::CommunityFeatureAlternativePlaybackStartBehaviour};
constexpr SettingNames kFeatureEnableGridViewLoopPadsNames{.title = TextId::CommunityFeatureGridViewLoopPads,
                                                           .name = TextId::CommunityFeatureGridViewLoopPads};
constexpr SettingNames kFeatureAlternativeTapTempoBehaviourNames{
    .title = TextId::CommunityFeatureAlternativeTapTempoBehaviour,
    .name = TextId::CommunityFeatureAlternativeTapTempoBehaviour};
constexpr SettingNames kFeatureEnableHorizontalMenusNames{.title = TextId::CommunityFeatureHorizontalMenus,
                                                          .name = TextId::CommunityFeatureHorizontalMenus};
constexpr SettingNames kFeatureTrimFromStartOfAudioClipNames{.title = TextId::CommunityFeatureTrimFromStartOfAudioClip,
                                                             .name = TextId::CommunityFeatureTrimFromStartOfAudioClip};
constexpr SettingNames kFeatureShowBatteryLevelNames{.title = TextId::CommunityFeatureShowBatteryLevel,
                                                     .name = TextId::CommunityFeatureShowBatteryLevel};
constexpr SettingNames kFeatureRoundedCornersNames{.title = TextId::CommunityFeatureRoundedCorners,
                                                   .name = TextId::CommunityFeatureRoundedCorners};
constexpr SettingNames kFeatureShortcutOverlayNames{.title = TextId::CommunityFeatureShortcutOverlay,
                                                    .name = TextId::CommunityFeatureShortcutOverlay,
                                                    .choices = kShortcutOverlayChoices};
/// @}

/// @brief The tables several owners' menus show alike, stored once and keyed after the owners: the arp's setting rows
/// (a clip's, a kit row's and a sound's arp), its host rows (a clip's and a kit row's), and the effects (the Deluge
/// instrument's and the global effectable's).
enum class Shared : uint8_t { ArpSettings = NamesOwner::kCount, ArpHost, Effects };

/// @brief One row's names, under its owner's index or a shared table's.
struct Entry {
	uint8_t owner;
	std::string_view path;
	const SettingNames* names;

	constexpr Entry(NamesOwner owner, std::string_view path, const SettingNames* names)
	    : owner{owner.index()}, path{path}, names{names} {}
	constexpr Entry(Shared owner, std::string_view path, const SettingNames* names)
	    : owner{std::to_underlying(owner)}, path{path}, names{names} {}
};

/// @brief The order kEntries is searched in: owners by index (the setting groups, then the engines, then the shared
/// tables), then paths.
constexpr auto key_of(uint8_t owner, std::string_view path) {
	return std::tuple{owner, path};
}

/// Every setting row a menu shows, sorted by owner and path.
constexpr std::array<Entry, 244> kEntries{{
    Entry{SettingGroupId::SONG, "reverb/compressor/attack", &kReverbCompressorAttackNames},
    Entry{SettingGroupId::SONG, "reverb/compressor/release", &kReverbCompressorReleaseNames},
    Entry{SettingGroupId::SONG, "reverb/compressor/shape", &kReverbCompressorShapeNames},
    Entry{SettingGroupId::SONG, "reverb/dampening", &kReverbDampeningNames},
    Entry{SettingGroupId::SONG, "reverb/hpf", &kAudioCompressorCompHPFNames},
    Entry{SettingGroupId::SONG, "reverb/lpf", &kReverbLpfNames},
    Entry{SettingGroupId::SONG, "reverb/model", &kReverbModelNames},
    Entry{SettingGroupId::SONG, "reverb/pan", &kReverbPanNames},
    Entry{SettingGroupId::SONG, "reverb/roomSize", &kReverbRoomSizeNames},
    Entry{SettingGroupId::SONG, "reverb/width", &kReverbWidthNames},
    Entry{SettingGroupId::SONG, "swingInterval", &kSwingIntervalNames},
    Entry{SettingGroupId::TRACK, "trackLink", &kTrackLinkNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "collapseAftertouch", &kCollapseAftertouchNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "collapseMpe", &kCollapseMpeNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "cv2Source", &kCv2SourceNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "deviceDefinitionFileName", &kDeviceDefinitionFileNameNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "hideUnlabeledCC", &kHideUnlabeledCCNames},
    Entry{SettingGroupId::INSTRUMENT_DEVICE, "outputMpeY", &kOutputMpeYNames},
    Entry{SettingGroupId::NOTE_ROW, "bendRange", &kDrumBendRangeNames},
    Entry{SettingGroupId::NOTE_ROW, "sequenceDirection", &kSequenceDirectionNames},
    Entry{SettingGroupId::AUDIO_CLIP, "attack", &kAttackNames},
    Entry{SettingGroupId::AUDIO_CLIP, "linearInterpolation", &kLinearInterpolationNames},
    Entry{SettingGroupId::AUDIO_CLIP, "pitchSpeedIndependent", &kOsc1TimeStretchEnableNames},
    Entry{SettingGroupId::AUDIO_CLIP, "priority", &kPriorityNames},
    Entry{SettingGroupId::AUDIO_CLIP, "reversed", &kReversedNames},
    Entry{SettingGroupId::AUDIO_CLIP, "transpose", &kTransposeNames2},
    Entry{SettingGroupId::CLIP, "sequenceDirection", &kClipSequenceDirectionNames},
    Entry{SettingGroupId::CLIP_VALUES, "bendRange", &kBendRangeNames},
    Entry{SettingGroupId::CLIP_VALUES, "bendRangeMPE", &kBendRangeNames2},
    Entry{SettingGroupId::CLIP_VALUES, "midiBank", &kMidiBankNames},
    Entry{SettingGroupId::CLIP_VALUES, "midiPGM", &kMidiPGMNames},
    Entry{SettingGroupId::CLIP_VALUES, "midiSub", &kMidiSubNames},
    Entry{SettingGroupId::AUDIO_INPUT, "inputChannel", &kInputChannelNames},
    Entry{SettingGroupId::AUDIO_INPUT, "mode", &kInputChannelNames},
    Entry{SettingGroupId::AUDIO_INPUT, "outputRecordingFrom", &kOutputRecordingFromNames},
    Entry{SettingGroupId::SOUND_ROUTING, "midiOutput/channel", &kMidiOutputChannelNames},
    Entry{SettingGroupId::SOUND_ROUTING, "midiOutput/noteForDrum", &kMidiOutputNoteForDrumNames},
    Entry{SettingGroupId::SOUND_ROUTING, "sideChainSend", &kSideChainSendNames},
    // A DEVICE row named by a `device_path` constant shares its one stored copy with the row (`project::kStoredText`);
    // the built feature, CV and gate paths keep their own copy here, in the same SDRAM table.
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/midiIn">, &kMidiClockInNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/midiOut">, &kMidiClockOutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/tempoMagnitudeMatching">, &kTempoMagnitudeMatchingNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/triggerIn/autoStart">, &kTriggerInAutoStartNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/triggerIn/ppqn">, &kTriggerInPpqnNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"clock/triggerOut/ppqn">, &kTriggerOutPpqnNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"cv/0/transpose">, &kCvTransposeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"cv/0/voltsPerOctave">, &kCvVoltsPerOctaveNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"cv/1/transpose">, &kCvTransposeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"cv/1/voltsPerOctave">, &kCvVoltsPerOctaveNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/automation/clear">, &kDefaultAutomationClearNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/automation/interpolate">,
	      &kDefaultAutomationInterpolateNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/automation/noAuditionShortcuts">,
	      &kDefaultAutomationNoAuditionShortcutsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/automation/nudgeNote">,
	      &kDefaultAutomationNudgeNoteNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/automation/shift">, &kDefaultAutomationShiftNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/bendRange">, &kDefaultBendRangeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/cpuIndicator">, &kDefaultCpuIndicatorNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/holdTime">, &kDefaultHoldTimeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/key/lower">, &kDefaultKeyNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/key/upper">, &kDefaultKeyNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/magnitude">, &kDefaultMagnitudeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/metronomeVolume">, &kDefaultMetronomeVolumeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/newClipType">, &kDefaultNewClipTypeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/patchCablePolarity">, &kPatchCablePolarityNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/recordMargins">, &kDefaultRecordMarginsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/recordQuantize">, &kDefaultRecordQuantizeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/scale">, &kDefaultScaleNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/sliceMode">, &kDefaultSliceModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/startupSong">, &kDefaultStartupSongNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/swing/lower">, &kDefaultSwingNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/swing/upper">, &kDefaultSwingNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/swingInterval">, &kDefaultSwingIntervalNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/tempo/lower">, &kDefaultTempoNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/tempo/upper">, &kDefaultTempoNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/thresholdRecording">,
	      &kDefaultThresholdRecordingNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/useLastClipType">, &kDefaultUseLastClipTypeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"defaults/velocity">, &kDefaultVelocityNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/altGoldenKnobDelayParams">,
	      &kFeatureAltGoldenKnobDelayParamsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/alternativePlaybackStartBehaviour">,
	      &kFeatureAlternativePlaybackStartBehaviourNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/alternativeTapTempoBehaviour">,
	      &kFeatureAlternativeTapTempoBehaviourNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/catchNotes">, &kFeatureCatchNotesNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/deleteUnusedKitRows">,
	      &kFeatureDeleteUnusedKitRowsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/displayChordKeyboard">,
	      &kFeatureDisplayChordKeyboardNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/displayNornsLayout">,
	      &kFeatureDisplayNornsLayoutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/drumRandomizer">, &kFeatureDrumRandomizerNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/enableGridViewLoopPads">,
	      &kFeatureEnableGridViewLoopPadsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/enableHorizontalMenus">,
	      &kFeatureEnableHorizontalMenusNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/enableKeyboardViewSidebarMenuExit">,
	      &kFeatureEnableKeyboardViewSidebarMenuExitNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/enableLaunchEventPlayhead">,
	      &kFeatureEnableLaunchEventPlayheadNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/fineTempoKnob">, &kFeatureFineTempoKnobNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/highlightIncomingNotes">,
	      &kFeatureHighlightIncomingNotesNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/lightShift">, &kFeatureLightShiftNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/quantize">, &kFeatureQuantizeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/roundedCorners">, &kFeatureRoundedCornersNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/shortcutOverlay">, &kFeatureShortcutOverlayNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/showBatteryLevel">, &kFeatureShowBatteryLevelNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/stickyShift">, &kFeatureStickyShiftNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/syncScalingAction">, &kFeatureSyncScalingActionNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"features/trimFromStartOfAudioClip">,
	      &kFeatureTrimFromStartOfAudioClipNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"gate/0/mode">, &kGateModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"gate/1/mode">, &kGateModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"gate/2/mode">, &kRunGateModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"gate/3/mode">, &kClockGateModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"gate/minOffTime">, &kGateMinOffTimeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midi/differentiateInputs">, &kDifferentiateInputsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midi/selectKitRow">, &kMidiSelectKitRowNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midi/takeover">, &kMidiTakeoverNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midi/thru">, &kMidiThruNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midi/transpose">, &kMidiTransposeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midiFollow/displayParam">, &kFollowDisplayParamNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midiFollow/feedback/automation">,
	      &kFollowFeedbackAutomationNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midiFollow/feedback/channel">, &kFollowFeedbackChannelNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midiFollow/feedback/filter">, &kFollowFeedbackFilterNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"midiFollow/kitRootNote">, &kFollowKitRootNoteNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/active">, &kPadColourActiveNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/fill">, &kPadColourFillNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/muted">, &kPadColourMutedNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/once">, &kPadColourOnceNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/soloed">, &kPadColourSoloedNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/colour/stopped">, &kPadColourStoppedNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/playCursor">, &kPlayCursorNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/shortcutsVersion">, &kShortcutsVersionNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"pads/textKeyboardLayout">, &kTextKeyboardNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"recording/countIn">, &kCountInNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"recording/monitorMode">, &kMonitorModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/kitFx">, &kStemKitFxNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/mixdown">, &kStemMixdownNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/normalize">, &kStemNormalizeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/normalizeDrums">, &kStemNormalizeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/offline">, &kStemOfflineNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/songFx">, &kStemSongFxNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"stemExport/toSilence">, &kStemToSilenceNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/accessibilityShortcuts">, &kAccessibilityShortcutsNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/favouritesLayout">, &kFavouritesLayoutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/grid/activeMode">, &kGridActiveModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/grid/allowGreenSelection">, &kGridAllowGreenSelectionNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/grid/emptyPadsCreateRec">, &kGridEmptyPadsCreateRecNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/grid/emptyPadsUnarm">, &kGridEmptyPadsUnarmNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/keyboard/modwheelMomentary">, &kModwheelMomentaryNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/keyboard/velocityMomentary">, &kVelocityMomentaryNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/keyboardLayout">, &kKeyboardLayoutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/menuHighlighting">, &kMenuHighlightingNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/padBrightness">, &kPadBrightnessNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/samplePreview">, &kSamplePreviewNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/screensaver/mode">, &kScreensaverModeNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/screensaver/timeout">, &kScreensaverTimeoutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"ui/sessionLayout">, &kSessionLayoutNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"usb/role">, &kUsbRoleNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"usbAudio/directMonitoring">, &kUsbDirectMonitoringNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"usbAudio/enabled">, &kUsbAudioEnabledNames},
    Entry{SettingGroupId::DEVICE, project::stored_text<"usbAudio/outputSource">, &kUsbOutputSourceNames},
    Entry{plugin::kDelugeInstrument, "dx7/retrigPhase", &kDx7RetrigPhaseNames},
    Entry{plugin::kDelugeInstrument, "dx7/transpose", &kDx7TransposeNames},
    Entry{plugin::kDelugeInstrument, "envelope1Settings/curve", &kEnvelopeCurveNames},
    Entry{plugin::kDelugeInstrument, "envelope1Settings/follow", &kEnvelopeFollowNames},
    Entry{plugin::kDelugeInstrument, "envelope1Settings/mode", &kEnvelopeModeNames},
    Entry{plugin::kDelugeInstrument, "envelope2Settings/curve", &kEnvelopeCurveNames},
    Entry{plugin::kDelugeInstrument, "envelope2Settings/follow", &kEnvelopeFollowNames},
    Entry{plugin::kDelugeInstrument, "envelope2Settings/mode", &kEnvelopeModeNames},
    Entry{plugin::kDelugeInstrument, "envelope3Settings/curve", &kEnvelopeCurveNames},
    Entry{plugin::kDelugeInstrument, "envelope3Settings/follow", &kEnvelopeFollowNames},
    Entry{plugin::kDelugeInstrument, "envelope3Settings/mode", &kEnvelopeModeNames},
    Entry{plugin::kDelugeInstrument, "envelope4Settings/curve", &kEnvelopeCurveNames},
    Entry{plugin::kDelugeInstrument, "envelope4Settings/follow", &kEnvelopeFollowNames},
    Entry{plugin::kDelugeInstrument, "envelope4Settings/mode", &kEnvelopeModeNames},
    Entry{plugin::kDelugeInstrument, "lfo1/syncLevel", &kLfo1SyncLevelNames},
    Entry{plugin::kDelugeInstrument, "lfo1/type", &kLfo1TypeNames},
    Entry{plugin::kDelugeInstrument, "lfo2/syncLevel", &kLfo1SyncLevelNames},
    Entry{plugin::kDelugeInstrument, "lfo2/type", &kLfo1TypeNames},
    Entry{plugin::kDelugeInstrument, "lfo3/syncLevel", &kLfo1SyncLevelNames},
    Entry{plugin::kDelugeInstrument, "lfo3/type", &kLfo1TypeNames},
    Entry{plugin::kDelugeInstrument, "lfo4/syncLevel", &kLfo1SyncLevelNames},
    Entry{plugin::kDelugeInstrument, "lfo4/type", &kLfo1TypeNames},
    Entry{plugin::kDelugeInstrument, "maxVoices", &kMaxVoicesNames},
    Entry{plugin::kDelugeInstrument, "mode", &kModeNames},
    Entry{plugin::kDelugeInstrument, "modulator1/retrigPhase", &kModulator1RetrigPhaseNames},
    Entry{plugin::kDelugeInstrument, "modulator1/transpose", &kModulator1TransposeNames},
    Entry{plugin::kDelugeInstrument, "modulator2/retrigPhase", &kModulator1RetrigPhaseNames},
    Entry{plugin::kDelugeInstrument, "modulator2/toModulator1", &kModulator2ToModulator1Names},
    Entry{plugin::kDelugeInstrument, "modulator2/transpose", &kModulator1TransposeNames},
    Entry{plugin::kDelugeInstrument, "osc1/linearInterpolation", &kOsc1LinearInterpolationNames},
    Entry{plugin::kDelugeInstrument, "osc1/loopMode", &kOsc1LoopModeNames},
    Entry{plugin::kDelugeInstrument, "osc1/retrigPhase", &kOsc1RetrigPhaseNames},
    Entry{plugin::kDelugeInstrument, "osc1/reversed", &kOsc1ReversedNames},
    Entry{plugin::kDelugeInstrument, "osc1/timeStretchAmount", &kOsc1TimeStretchAmountNames},
    Entry{plugin::kDelugeInstrument, "osc1/timeStretchEnable", &kOsc1TimeStretchEnableNames},
    Entry{plugin::kDelugeInstrument, "osc1/transpose", &kOsc1TransposeNames},
    Entry{plugin::kDelugeInstrument, "osc1/type", &kOsc1TypeNames},
    Entry{plugin::kDelugeInstrument, "osc2/linearInterpolation", &kOsc1LinearInterpolationNames},
    Entry{plugin::kDelugeInstrument, "osc2/loopMode", &kOsc1LoopModeNames},
    Entry{plugin::kDelugeInstrument, "osc2/oscillatorSync", &kOsc2OscillatorSyncNames},
    Entry{plugin::kDelugeInstrument, "osc2/retrigPhase", &kOsc1RetrigPhaseNames},
    Entry{plugin::kDelugeInstrument, "osc2/reversed", &kOsc1ReversedNames},
    Entry{plugin::kDelugeInstrument, "osc2/timeStretchAmount", &kOsc1TimeStretchAmountNames},
    Entry{plugin::kDelugeInstrument, "osc2/timeStretchEnable", &kOsc1TimeStretchEnableNames},
    Entry{plugin::kDelugeInstrument, "osc2/transpose", &kOsc1TransposeNames},
    Entry{plugin::kDelugeInstrument, "osc2/type", &kOsc1TypeNames},
    Entry{plugin::kDelugeInstrument, "polyphonic", &kPolyphonicNames},
    Entry{plugin::kDelugeInstrument, "transpose", &kTransposeNames},
    Entry{plugin::kDelugeInstrument, "unison/detune", &kUnisonDetuneNames},
    Entry{plugin::kDelugeInstrument, "unison/num", &kUnisonNumNames},
    Entry{plugin::kDelugeInstrument, "unison/spread", &kUnisonSpreadNames},
    Entry{plugin::kDelugeInstrument, "voicePriority", &kPriorityNames},
    Entry{Shared::ArpSettings, "arpeggiator/arpMode", &kArpeggiatorArpModeNames},
    Entry{Shared::ArpSettings, "arpeggiator/chordType", &kArpeggiatorChordTypeNames},
    Entry{Shared::ArpSettings, "arpeggiator/kitArp", &kArpeggiatorKitArpNames},
    Entry{Shared::ArpSettings, "arpeggiator/mpeVelocity", &kArpeggiatorMpeVelocityNames},
    Entry{Shared::ArpSettings, "arpeggiator/noteMode", &kArpeggiatorNoteModeNames},
    Entry{Shared::ArpSettings, "arpeggiator/numOctaves", &kArpeggiatorNumOctavesNames},
    Entry{Shared::ArpSettings, "arpeggiator/octaveMode", &kArpeggiatorOctaveModeNames},
    Entry{Shared::ArpSettings, "arpeggiator/preset", &kArpeggiatorPresetNames},
    Entry{Shared::ArpSettings, "arpeggiator/randomizerLock", &kArpeggiatorRandomizerLockNames},
    Entry{Shared::ArpSettings, "arpeggiator/stepRepeat", &kArpeggiatorStepRepeatNames},
    Entry{Shared::ArpSettings, "arpeggiator/syncLevel", &kArpeggiatorSyncLevelNames},
    Entry{Shared::ArpHost, "arpeggiator/bassProbability", &kArpeggiatorBassProbabilityNames},
    Entry{Shared::ArpHost, "arpeggiator/chordPolyphony", &kArpeggiatorChordPolyphonyNames},
    Entry{Shared::ArpHost, "arpeggiator/chordProbability", &kArpeggiatorChordProbabilityNames},
    Entry{Shared::ArpHost, "arpeggiator/gate", &kArpeggiatorGateNames},
    Entry{Shared::ArpHost, "arpeggiator/glideProbability", &kArpeggiatorGlideProbabilityNames},
    Entry{Shared::ArpHost, "arpeggiator/noteProbability", &kArpeggiatorNoteProbabilityNames},
    Entry{Shared::ArpHost, "arpeggiator/ratchetAmount", &kArpeggiatorRatchetAmountNames},
    Entry{Shared::ArpHost, "arpeggiator/ratchetProbability", &kArpeggiatorRatchetProbabilityNames},
    Entry{Shared::ArpHost, "arpeggiator/rate", &kArpeggiatorRateNames},
    Entry{Shared::ArpHost, "arpeggiator/rhythm", &kArpeggiatorRhythmNames},
    Entry{Shared::ArpHost, "arpeggiator/sequenceLength", &kArpeggiatorSequenceLengthNames},
    Entry{Shared::ArpHost, "arpeggiator/spreadGate", &kArpeggiatorSpreadGateNames},
    Entry{Shared::ArpHost, "arpeggiator/spreadOctave", &kArpeggiatorSpreadOctaveNames},
    Entry{Shared::ArpHost, "arpeggiator/spreadVelocity", &kArpeggiatorSpreadVelocityNames},
    Entry{Shared::ArpHost, "arpeggiator/swapProbability", &kArpeggiatorSwapProbabilityNames},
    Entry{Shared::Effects, "audioCompressor/attack", &kAttackNames},
    Entry{Shared::Effects, "audioCompressor/compBlend", &kAudioCompressorCompBlendNames},
    Entry{Shared::Effects, "audioCompressor/compHPF", &kAudioCompressorCompHPFNames},
    Entry{Shared::Effects, "audioCompressor/ratio", &kAudioCompressorRatioNames},
    Entry{Shared::Effects, "audioCompressor/release", &kAudioCompressorReleaseNames},
    Entry{Shared::Effects, "clippingAmount", &kClippingAmountNames},
    Entry{Shared::Effects, "delay/pingPong", &kDelayPingPongNames},
    Entry{Shared::Effects, "delay/syncLevel", &kDelaySyncLevelNames},
    Entry{Shared::Effects, "delay/type", &kDelayTypeNames},
    Entry{Shared::Effects, "filterRoute", &kFilterRouteNames},
    Entry{Shared::Effects, "hpfMode", &kHpfModeNames},
    Entry{Shared::Effects, "lpfMode", &kLpfModeNames},
    Entry{Shared::Effects, "modFXType", &kModFXTypeNames},
    Entry{Shared::Effects, "sidechain/attack", &kReverbCompressorAttackNames},
    Entry{Shared::Effects, "sidechain/release", &kReverbCompressorReleaseNames},
    Entry{Shared::Effects, "sidechain/syncLevel", &kSidechainSyncLevelNames},
    Entry{Shared::Effects, "stutter/quantized", &kStutterQuantizedNames},
}};

static_assert(std::ranges::adjacent_find(kEntries,
                                         [](const Entry& a, const Entry& b) {
	                                         return key_of(a.owner, a.path) >= key_of(b.owner, b.path);
                                         })
                  == kEntries.end(),
              "kEntries is searched by owner and path: keep it sorted, with no key twice");

/// The rows whose names differ while no audio input is plugged in, sorted as kEntries is.
constexpr std::array<Entry, 2> kUnpluggedEntries{{
    Entry{plugin::kDelugeInstrument, "osc1/type", &kOsc1TypeUnpluggedNames},
    Entry{plugin::kDelugeInstrument, "osc2/type", &kOsc1TypeUnpluggedNames},
}};
static_assert(std::ranges::adjacent_find(kUnpluggedEntries,
                                         [](const Entry& a, const Entry& b) {
	                                         return key_of(a.owner, a.path) >= key_of(b.owner, b.path);
                                         })
                  == kUnpluggedEntries.end(),
              "kUnpluggedEntries is searched by owner and path: keep it sorted, with no key twice");

/// @brief A param's name.
struct ParamName {
	ParamId id;
	TextId name;
};

/// The Deluge instrument's own params, sorted by id: the shared ones aside.
constexpr std::array<ParamName, 59> kInstrumentParamNames{{
    ParamName{.id = ParamId{0}, .name = TextId::ParamLocalOscAVolume},             // oscAVolume
    ParamName{.id = ParamId{1}, .name = TextId::ParamLocalOscBVolume},             // oscBVolume
    ParamName{.id = ParamId{2}, .name = TextId::ParamLocalVolume},                 // volume
    ParamName{.id = ParamId{3}, .name = TextId::ParamLocalNoiseVolume},            // noiseVolume
    ParamName{.id = ParamId{4}, .name = TextId::ParamLocalModulator0Volume},       // modulator1Volume
    ParamName{.id = ParamId{5}, .name = TextId::ParamLocalModulator1Volume},       // modulator2Volume
    ParamName{.id = ParamId{6}, .name = TextId::Wavefolder},                       // waveFold
    ParamName{.id = ParamId{7}, .name = TextId::ParamLocalModulator0Feedback},     // modulator1Feedback
    ParamName{.id = ParamId{8}, .name = TextId::ParamLocalModulator1Feedback},     // modulator2Feedback
    ParamName{.id = ParamId{9}, .name = TextId::ParamLocalCarrier0Feedback},       // carrier1Feedback
    ParamName{.id = ParamId{10}, .name = TextId::ParamLocalCarrier1Feedback},      // carrier2Feedback
    ParamName{.id = ParamId{11}, .name = TextId::ParamLocalLpfResonance},          // lpfResonance
    ParamName{.id = ParamId{12}, .name = TextId::ParamLocalHpfResonance},          // hpfResonance
    ParamName{.id = ParamId{13}, .name = TextId::ParamLocalEnv0Sustain},           // env1Sustain
    ParamName{.id = ParamId{14}, .name = TextId::ParamLocalEnv1Sustain},           // env2Sustain
    ParamName{.id = ParamId{15}, .name = TextId::ParamLocalEnv2Sustain},           // env3Sustain
    ParamName{.id = ParamId{16}, .name = TextId::ParamLocalEnv3Sustain},           // env4Sustain
    ParamName{.id = ParamId{17}, .name = TextId::ParamLocalLpfMorph},              // lpfMorph
    ParamName{.id = ParamId{18}, .name = TextId::ParamLocalHpfMorph},              // hpfMorph
    ParamName{.id = ParamId{19}, .name = TextId::ParamLocalOscAPhaseWidth},        // oscAPhaseWidth
    ParamName{.id = ParamId{20}, .name = TextId::ParamLocalOscBPhaseWidth},        // oscBPhaseWidth
    ParamName{.id = ParamId{21}, .name = TextId::ParamLocalOscAWaveIndex},         // oscAWavetablePosition
    ParamName{.id = ParamId{22}, .name = TextId::ParamLocalOscBWaveIndex},         // oscBWavetablePosition
    ParamName{.id = ParamId{23}, .name = TextId::ParamLocalPan},                   // pan
    ParamName{.id = ParamId{24}, .name = TextId::ParamLocalLpfFreq},               // lpfFrequency
    ParamName{.id = ParamId{25}, .name = TextId::ParamLocalPitchAdjust},           // pitch
    ParamName{.id = ParamId{26}, .name = TextId::ParamLocalOscAPitchAdjust},       // oscAPitch
    ParamName{.id = ParamId{27}, .name = TextId::ParamLocalOscBPitchAdjust},       // oscBPitch
    ParamName{.id = ParamId{28}, .name = TextId::ParamLocalModulator0PitchAdjust}, // modulator1Pitch
    ParamName{.id = ParamId{29}, .name = TextId::ParamLocalModulator1PitchAdjust}, // modulator2Pitch
    ParamName{.id = ParamId{30}, .name = TextId::ParamLocalHpfFreq},               // hpfFrequency
    ParamName{.id = ParamId{31}, .name = TextId::ParamLocalLfoLocalFreq1},         // lfo2Rate
    ParamName{.id = ParamId{32}, .name = TextId::ParamLocalLfoLocalFreq2},         // lfo4Rate
    ParamName{.id = ParamId{33}, .name = TextId::ParamLocalEnv0Attack},            // env1Attack
    ParamName{.id = ParamId{34}, .name = TextId::ParamLocalEnv1Attack},            // env2Attack
    ParamName{.id = ParamId{35}, .name = TextId::ParamLocalEnv2Attack},            // env3Attack
    ParamName{.id = ParamId{36}, .name = TextId::ParamLocalEnv3Attack},            // env4Attack
    ParamName{.id = ParamId{37}, .name = TextId::ParamLocalEnv0Decay},             // env1Decay
    ParamName{.id = ParamId{38}, .name = TextId::ParamLocalEnv1Decay},             // env2Decay
    ParamName{.id = ParamId{39}, .name = TextId::ParamLocalEnv2Decay},             // env3Decay
    ParamName{.id = ParamId{40}, .name = TextId::ParamLocalEnv3Decay},             // env4Decay
    ParamName{.id = ParamId{41}, .name = TextId::ParamLocalEnv0Release},           // env1Release
    ParamName{.id = ParamId{42}, .name = TextId::ParamLocalEnv1Release},           // env2Release
    ParamName{.id = ParamId{43}, .name = TextId::ParamLocalEnv2Release},           // env3Release
    ParamName{.id = ParamId{44}, .name = TextId::ParamLocalEnv3Release},           // env4Release
    ParamName{.id = ParamId{45}, .name = TextId::ParamGlobalVolumePostFx},         // volumePostFX
    ParamName{.id = ParamId{46}, .name = TextId::ParamGlobalVolumePostReverbSend}, // volumePostReverbSend
    ParamName{.id = ParamId{47}, .name = TextId::ParamGlobalReverbAmount},         // reverbAmount
    ParamName{.id = ParamId{48}, .name = TextId::ParamGlobalModFxDepth},           // modFXDepth
    ParamName{.id = ParamId{49}, .name = TextId::ParamGlobalDelayFeedback},        // delayFeedback
    ParamName{.id = ParamId{50}, .name = TextId::ParamGlobalDelayRate},            // delayRate
    ParamName{.id = ParamId{51}, .name = TextId::ParamGlobalModFxRate},            // modFXRate
    ParamName{.id = ParamId{52}, .name = TextId::ParamGlobalLfoFreq1},             // lfo1Rate
    ParamName{.id = ParamId{53}, .name = TextId::ParamGlobalLfoFreq2},             // lfo3Rate
    ParamName{.id = ParamId{54}, .name = TextId::ParamGlobalArpRate},              // arpRate
    ParamName{.id = ParamId{55}, .name = TextId::ParamLocalDx7Level},              // dx7Level
    ParamName{.id = ParamId{56}, .name = TextId::ParamLocalDx7AmpMod},             // dx7AmpMod
    ParamName{.id = ParamId{57}, .name = TextId::ParamLocalDx7PitchAdjust},        // dx7PitchAdjust
    ParamName{.id = ParamId{101}, .name = TextId::Portamento},                     // portamento
}};

/// The global effectable's own params, sorted by id: the shared ones aside.
constexpr std::array<ParamName, 16> kGlobalEffectableParamNames{{
    ParamName{.id = ParamId{101}, .name = TextId::ModFxRate},      // modFXRate
    ParamName{.id = ParamId{102}, .name = TextId::ModFxDepth},     // modFXDepth
    ParamName{.id = ParamId{103}, .name = TextId::DelayRate},      // delayRate
    ParamName{.id = ParamId{104}, .name = TextId::DelayAmount},    // delayFeedback
    ParamName{.id = ParamId{105}, .name = TextId::Pan},            // pan
    ParamName{.id = ParamId{106}, .name = TextId::LpfFrequency},   // lpfFrequency
    ParamName{.id = ParamId{107}, .name = TextId::LpfResonance},   // lpfResonance
    ParamName{.id = ParamId{108}, .name = TextId::LpfMorph},       // lpfMorph
    ParamName{.id = ParamId{109}, .name = TextId::HpfFrequency},   // hpfFrequency
    ParamName{.id = ParamId{110}, .name = TextId::HpfResonance},   // hpfResonance
    ParamName{.id = ParamId{111}, .name = TextId::HpfMorph},       // hpfMorph
    ParamName{.id = ParamId{112}, .name = TextId::ReverbAmount},   // reverbAmount
    ParamName{.id = ParamId{113}, .name = TextId::MasterLevel},    // volume
    ParamName{.id = ParamId{114}, .name = TextId::SidechainLevel}, // sidechainCompressorVolume
    ParamName{.id = ParamId{115}, .name = TextId::MasterPitch},    // pitchAdjust
    ParamName{.id = ParamId{116}, .name = TextId::Tempo},          // tempo
}};

/// The params both engines have under one id and name, sorted by id: each engine's lookup falls through to them.
constexpr std::array<ParamName, 11> kSharedParamNames{{
    ParamName{.id = ParamId{90}, .name = TextId::StutterRate},     // stutterRate
    ParamName{.id = ParamId{91}, .name = TextId::Bass},            // bass
    ParamName{.id = ParamId{92}, .name = TextId::Treble},          // treble
    ParamName{.id = ParamId{93}, .name = TextId::BassFrequency},   // bassFreq
    ParamName{.id = ParamId{94}, .name = TextId::TrebleFrequency}, // trebleFreq
    ParamName{.id = ParamId{95}, .name = TextId::Decimation},      // sampleRateReduction
    ParamName{.id = ParamId{96}, .name = TextId::Bitcrush},        // bitcrushAmount
    ParamName{.id = ParamId{97}, .name = TextId::ModfxOffset},     // modFXOffset
    ParamName{.id = ParamId{98}, .name = TextId::ModfxFeedback},   // modFXFeedback
    ParamName{.id = ParamId{99}, .name = TextId::SidechainShape},  // compressorShape
    ParamName{.id = ParamId{100}, .name = TextId::Threshold},      // compressorThreshold
}};

constexpr auto id_of(const ParamName& param) {
	return param.id;
}

constexpr bool sorted_and_distinct(std::span<const ParamName> table) {
	return std::ranges::is_sorted(table, std::ranges::less{}, id_of)
	       && std::ranges::adjacent_find(table, std::ranges::equal_to{}, id_of) == table.end();
}
static_assert(sorted_and_distinct(kInstrumentParamNames) && sorted_and_distinct(kGlobalEffectableParamNames)
              && sorted_and_distinct(kSharedParamNames));

/// @brief Whether @p table names none of the shared ids, so falling through to the shared names changes no answer.
constexpr bool shares_no_id(std::span<const ParamName> table) {
	return std::ranges::none_of(table, [](const ParamName& param) {
		return std::ranges::binary_search(kSharedParamNames, param.id, std::ranges::less{}, id_of);
	});
}
static_assert(shares_no_id(kInstrumentParamNames) && shares_no_id(kGlobalEffectableParamNames));

/// @brief @p id's name in @p table, else in the shared names.
TextId name_in(std::span<const ParamName> table, ParamId id) {
	for (const std::span<const ParamName> names : {table, std::span<const ParamName>{kSharedParamNames}}) {
		const auto it = std::ranges::lower_bound(names, id, std::ranges::less{}, id_of);
		if (it != names.end() && it->id == id) {
			return it->name;
		}
	}
	return TextId::None;
}

/// @brief The row of @p entries (kEntries unless given) at @p owner's index and @p path, or nullptr.
constexpr const SettingNames* find_entry(uint8_t owner, std::string_view path,
                                         std::span<const Entry> entries = kEntries) {
	const auto key = key_of(owner, path);
	const auto it = std::ranges::lower_bound(entries, key, std::ranges::less{},
	                                         [](const Entry& e) { return key_of(e.owner, e.path); });
	return it != entries.end() && key_of(it->owner, it->path) == key ? it->names : nullptr;
}

/// @brief The shared tables the owner at @p owner's index shows besides its own rows.
constexpr std::span<const Shared> shared_of(uint8_t owner) {
	static constexpr std::array kArp{Shared::ArpSettings, Shared::ArpHost};
	static constexpr std::array kInstrument{Shared::ArpSettings, Shared::Effects};
	static constexpr std::array kEffects{Shared::Effects};
	if (owner == NamesOwner{SettingGroupId::CLIP_ARP}.index()
	    || owner == NamesOwner{SettingGroupId::LANE_ARP}.index()) {
		return kArp;
	}
	if (owner == NamesOwner{plugin::kDelugeInstrument}.index()) {
		return kInstrument;
	}
	if (owner == NamesOwner{plugin::kGlobalEffectable}.index()) {
		return kEffects;
	}
	return {};
}

static_assert(std::ranges::none_of(kEntries,
                                   [](const Entry& e) {
	                                   return std::ranges::any_of(shared_of(e.owner), [&](Shared shared) {
		                                   return find_entry(std::to_underlying(shared), e.path) != nullptr;
	                                   });
                                   }),
              "an owner's own row would hide a shared table's row of the same path");

} // namespace menu_tables
} // namespace

const SettingNames* setting_names(NamesOwner owner, std::string_view path) {
	if (const SettingNames* names = find_entry(owner.index(), path)) {
		return names;
	}
	for (const Shared shared : shared_of(owner.index())) {
		if (const SettingNames* names = find_entry(std::to_underlying(shared), path)) {
			return names;
		}
	}
	return nullptr;
}

const SettingNames* setting_names(NamesOwner owner, std::string_view path, const plugin::SettingContext& context) {
	if (!context.audio_inputs_present) {
		if (const SettingNames* names = find_entry(owner.index(), path, kUnpluggedEntries)) {
			return names;
		}
	}
	return setting_names(owner, path);
}

TextId param_name(plugin::PluginId engine, ParamId id, const ParamNameContext& state) {
	// The ladder filters repurpose morph, so legacy names it for what it does there; the SVF modes really morph.
	if (engine == plugin::kDelugeInstrument) {
		if (id == instruments::classic::params::kLpfMorph
		    && effects::filter_family(state.lpf_mode) == effects::FilterFamily::LpLadder) {
			return TextId::LpfDrive;
		}
		if (id == instruments::classic::params::kHpfMorph && state.hpf_mode == effects::HpfMode::HpLadder) {
			return TextId::HpfFm;
		}
		return name_in(kInstrumentParamNames, id);
	}
	if (engine == plugin::kGlobalEffectable) {
		if (id == host::chains::param::kLpfMorph
		    && effects::filter_family(state.lpf_mode) == effects::FilterFamily::LpLadder) {
			return TextId::LpfDrive;
		}
		if (id == host::chains::param::kHpfMorph && state.hpf_mode == effects::HpfMode::HpLadder) {
			return TextId::HpfFm;
		}
		return name_in(kGlobalEffectableParamNames, id);
	}
	return TextId::None;
}

} // namespace deluge::ui::scenes::services
