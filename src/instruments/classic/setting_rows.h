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

#pragma once

/// @file
/// @brief The classic instrument's setting rows, at compile time: its own rows (kRows), each naming a setting's path,
/// kind, range or words, and when a menu offers it. settings.cpp adds the effects' rows and answers from them; the
/// sound's schema keys and rules its fields by them.

#include "instruments/classic/codec.h"
#include "instruments/classic/words.h"
#include "plugin/types/display_mapping.h"
#include "plugin/types/setting.h"
#include "plugin/types/setting_units.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "synth/modulation/envelope_state.h"

import std.compat;

/// The menu-time tables: read when a menu or an Edit looks a setting up, never by the audio tier or an interrupt.
/// The device image places this namespace's data in SDRAM (linker/sdram_sections.x matches its name).
namespace deluge::instruments::classic::setting_rows::inline menu_tables {

using plugin::SettingInfo;
using enum plugin::SettingKind;

/// The names a file writes for each value of @p Enum, from its first to @p last.
template <class Enum, size_t N>
constexpr std::array<std::string_view, N> names_of() {
	std::array<std::string_view, N> names{};
	for (size_t i = 0; i < N; ++i) {
		names[i] = to_string(static_cast<Enum>(i));
	}
	return names;
}

inline constexpr auto kPolyphony = names_of<PolyphonyMode, 5>();
inline constexpr auto kSynthModes = names_of<SynthMode, 4>();
// InputStereo is the last type, so the list grows with the enum.
inline constexpr auto kOscTypes = names_of<OscType, static_cast<size_t>(OscType::InputStereo) + 1>();
inline constexpr auto kLfoTypes = names_of<LFOType, 7>();
/// A synced rate's type, as its stored number (even, triplet, dotted).
inline constexpr std::array<std::string_view, 3> kSyncTypes{"0", "10", "19"};

/// An envelope's modes and follow inputs, as main's words.
inline constexpr std::array<std::string_view, 4> kEnvelopeModes{"adsr", "ahd", "ar", "mpe"};
inline constexpr std::array<std::string_view, 2> kEnvelopeFollows{"z", "y"};

inline constexpr int32_t kTransposeRange = 96; ///< semitones either way: the transpose menus' ±9600 cents
inline constexpr int32_t kCentsRange = 50;
/// A retrigger phase as a file writes it: the 32-bit phase (a fraction of 2^32) as a signed integer, −1
/// (kFreeRunningPhase) free-running. The menu's degrees are 11930464 apart.
inline constexpr int32_t kPhaseMin = std::numeric_limits<int32_t>::min();
inline constexpr int32_t kPhaseMax = std::numeric_limits<int32_t>::max();
/// The voice limit the max-voices menu's "off" writes: 1–16 are limits, this one is none in practice.
inline constexpr int32_t kMaxVoicesOff = 127;
/// The greatest limit the max-voices menu offers.
inline constexpr int32_t kMaxVoicesMenu = 16;
/// The max-voices menu's 0 is "off", stored as kMaxVoicesOff.
inline constexpr std::array<plugin::SettingSentinel, 1> kMaxVoicesSentinels{{{.user = 0, .stored = kMaxVoicesOff}}};

/// A sample's repeat mode as its stored number, in SampleRepeatMode's order (cut, once, loop, stretch).
inline constexpr std::array<std::string_view, 4> kLoopModes{"0", "1", "2", "3"};
static_assert(std::to_underlying(SampleRepeatMode::Stretch) + 1 == kLoopModes.size());

/// The owners a kit lane stands for.
inline constexpr std::array<int32_t, 1> kKitLaneOwner{std::to_underlying(plugin::SettingContext::Owner::KitLane)};
/// A kit lane: it alone offers choke (which shares a kit's voices among its lanes).
inline constexpr std::array kOnKitLane{plugin::owner_is(kKitLaneOwner)};
inline constexpr std::array kPolyphonyWhen{
    plugin::ChoiceCondition{.choice = std::to_underlying(PolyphonyMode::Choke), .when = kOnKitLane}};
inline constexpr plugin::SettingDescriptorExtras kPolyphonyExtras{.choice_when = kPolyphonyWhen};

/// The synth modes, as the "mode" row stores them.
inline constexpr std::array<int32_t, 1> kSubtractiveValue{std::to_underlying(SynthMode::Subtractive)};
inline constexpr std::array<int32_t, 1> kFmValue{std::to_underlying(SynthMode::Fm)};
inline constexpr std::array<int32_t, 1> kRingModeValue{std::to_underlying(SynthMode::Ringmod)};
inline constexpr std::array<int32_t, 1> kDx7Value{std::to_underlying(SynthMode::Dx7)};

/// The DX7's own rows apply in DX7 mode; the oscillators' outside it.
inline constexpr std::array kIsDx7{plugin::setting_is("mode", kDx7Value)};
inline constexpr std::array kNotDx7{plugin::setting_is_not("mode", kDx7Value)};

/// Ring mod mixes oscillators alone, so it offers no sample or input.
inline constexpr std::array kNotRingMode{plugin::setting_is_not("mode", kRingModeValue)};
/// With no audio input plugged in, one input entry (the left input's) stands for the three.
inline constexpr std::array kInputConditions{plugin::setting_is_not("mode", kRingModeValue), plugin::inputs_are(true)};
/// No oscillator's menu offers DX7: it is a sound's engine, not an oscillator's type.
inline constexpr std::array kNeverOffered{plugin::never()};

/// The oscillator type menu's conditions; the choice list is shared, since stored indices are what files hold.
inline constexpr std::array<plugin::ChoiceCondition, 5> kOscTypeWhen{
    {{.choice = std::to_underlying(OscType::Sample), .when = kNotRingMode},
	 {.choice = std::to_underlying(OscType::Dx7), .when = kNeverOffered},
	 {.choice = std::to_underlying(OscType::InputL), .when = kNotRingMode},
	 {.choice = std::to_underlying(OscType::InputR), .when = kInputConditions},
	 {.choice = std::to_underlying(OscType::InputStereo), .when = kInputConditions}}};
/// FM's carriers are sines, and the DX7 plays no oscillator: an oscillator's type menu shows outside both.
inline constexpr std::array kNotFmNorDx7{plugin::setting_is_not("mode", kFmValue),
                                         plugin::setting_is_not("mode", kDx7Value)};
inline constexpr std::array kOscTypeExtras{
    plugin::SettingDescriptorExtras{.applies_when = kNotFmNorDx7, .choice_when = kOscTypeWhen},
    plugin::SettingDescriptorExtras{.applies_when = kNotFmNorDx7, .choice_when = kOscTypeWhen}};

/// The oscillator types ring mod can ring, as allows_setting has them: every type up to the wavetable.
inline constexpr auto kRingableTypes = [] {
	std::array<int32_t, std::to_underlying(OscType::Wavetable) + 1> types{};
	for (std::size_t i = 0; i < types.size(); ++i) {
		types[i] = static_cast<int32_t>(i);
	}
	return types;
}();
/// The synth mode menu shows on every sound, the way into the DX7 and FM whatever the oscillators play; it offers ring
/// mod only where neither oscillator is past a wavetable.
inline constexpr std::array kRingable{plugin::setting_is("osc1/type", kRingableTypes),
                                      plugin::setting_is("osc2/type", kRingableTypes)};
inline constexpr std::array kModeWhen{
    plugin::ChoiceCondition{.choice = std::to_underlying(SynthMode::Ringmod), .when = kRingable}};
inline constexpr plugin::SettingDescriptorExtras kModeExtras{.choice_when = kModeWhen};

/// The polyphony that has a voice count to limit.
inline constexpr std::array<int32_t, 1> kPolyValue{std::to_underlying(PolyphonyMode::Poly)};
inline constexpr std::array kPolyConditions{plugin::setting_is("polyphonic", kPolyValue)};

/// A stored limit past the menu's (none a menu writes) shows as off; the limit shows for a polyphonic sound alone.
inline constexpr plugin::SettingDescriptorExtras kMaxVoicesExtras{
    .mapping = {.kind = plugin::DisplayMappingKind::ClampHigh, .clamp_to = 0}, .applies_when = kPolyConditions};

/// An oscillator's sample playback rows: a subtractive sound's sample source with a file loaded.
inline constexpr std::array<int32_t, 1> kSampleValue{std::to_underlying(OscType::Sample)};
inline constexpr std::array<std::array<plugin::SettingCondition, 3>, 2> kSamplePlaybackConditions{{
    {plugin::setting_is("mode", kSubtractiveValue), plugin::setting_is("osc1/type", kSampleValue),
	 plugin::source_loaded(0)},
    {plugin::setting_is("mode", kSubtractiveValue), plugin::setting_is("osc2/type", kSampleValue),
	 plugin::source_loaded(1)},
}};
inline constexpr std::array kSamplePlaybackExtras{
    plugin::SettingDescriptorExtras{.applies_when = kSamplePlaybackConditions[0]},
    plugin::SettingDescriptorExtras{.applies_when = kSamplePlaybackConditions[1]}};

/// Oscillator sync resets the second oscillator from the first's cycle: neither may be a sample, nor the sound FM.
inline constexpr std::array kOscSyncConditions{
    plugin::setting_is_not("mode", kFmValue), plugin::setting_is_not("mode", kDx7Value),
    plugin::setting_is_not("osc1/type", kSampleValue), plugin::setting_is_not("osc2/type", kSampleValue)};
inline constexpr plugin::SettingDescriptorExtras kOscSyncExtras{.applies_when = kOscSyncConditions};

/// The modulators play in FM alone.
inline constexpr std::array kFmConditions{plugin::setting_is("mode", kFmValue)};
inline constexpr plugin::SettingDescriptorExtras kFmExtras{.applies_when = kFmConditions};

/// Each oscillator's type row, and the conditions on it and on its file that its tuning, phase and interpolation menus
/// show under: an oscillator playing a file shows them only once the file is loaded.
inline constexpr std::array<std::string_view, 2> kOscTypePaths{"osc1/type", "osc2/type"};
inline constexpr std::array<int32_t, 2> kFileTypes{std::to_underlying(OscType::Sample),
                                                   std::to_underlying(OscType::Wavetable)};
inline constexpr std::array<int32_t, 1> kWavetableValue{std::to_underlying(OscType::Wavetable)};
inline constexpr std::array<int32_t, 3> kInputTypes{
    std::to_underlying(OscType::InputL), std::to_underlying(OscType::InputR), std::to_underlying(OscType::InputStereo)};
inline constexpr std::array kSubtractiveConditions{plugin::setting_is("mode", kSubtractiveValue)};

/// Per oscillator (index 0 the first): its type plays no file; its file is loaded; it plays a loaded wavetable; it
/// holds a sample in FM; it plays a loaded sample; it plays an input; it is not a wavetable.
template <std::size_t N>
using Conditions = std::array<plugin::SettingCondition, N>;
inline constexpr std::array<Conditions<1>, 2> kPlaysNoFile{
    {{plugin::setting_is_not(kOscTypePaths[0], kFileTypes)}, {plugin::setting_is_not(kOscTypePaths[1], kFileTypes)}}};
inline constexpr std::array<Conditions<1>, 2> kFileLoaded{{{plugin::source_loaded(0)}, {plugin::source_loaded(1)}}};
inline constexpr std::array<Conditions<2>, 2> kLoadedWavetable{
    {{plugin::setting_is(kOscTypePaths[0], kWavetableValue), plugin::source_loaded(0)},
	 {plugin::setting_is(kOscTypePaths[1], kWavetableValue), plugin::source_loaded(1)}}};
inline constexpr std::array<Conditions<2>, 2> kSampleInFm{
    {{plugin::setting_is(kOscTypePaths[0], kSampleValue), plugin::setting_is("mode", kFmValue)},
	 {plugin::setting_is(kOscTypePaths[1], kSampleValue), plugin::setting_is("mode", kFmValue)}}};
inline constexpr std::array<Conditions<2>, 2> kLoadedSample{
    {{plugin::setting_is(kOscTypePaths[0], kSampleValue), plugin::source_loaded(0)},
	 {plugin::setting_is(kOscTypePaths[1], kSampleValue), plugin::source_loaded(1)}}};
inline constexpr std::array<Conditions<1>, 2> kPlaysInput{
    {{plugin::setting_is(kOscTypePaths[0], kInputTypes)}, {plugin::setting_is(kOscTypePaths[1], kInputTypes)}}};
inline constexpr std::array<Conditions<1>, 2> kNotWavetable{
    {{plugin::setting_is_not(kOscTypePaths[0], kWavetableValue)},
	 {plugin::setting_is_not(kOscTypePaths[1], kWavetableValue)}}};

using Alternatives = std::span<const plugin::SettingCondition>;
/// An oscillator's transpose (and cents): any type that plays no file, or a loaded file.
inline constexpr std::array<std::array<Alternatives, 2>, 2> kOscTuningAny{
    {{kPlaysNoFile[0], kFileLoaded[0]}, {kPlaysNoFile[1], kFileLoaded[1]}}};
/// An oscillator's retrigger phase: a loaded wavetable, a type that plays no file, or a sample in FM.
inline constexpr std::array<std::array<Alternatives, 3>, 2> kOscPhaseAny{
    {{kLoadedWavetable[0], kPlaysNoFile[0], kSampleInFm[0]}, {kLoadedWavetable[1], kPlaysNoFile[1], kSampleInFm[1]}}};
/// An oscillator's interpolation, in subtractive: a loaded sample or an input.
inline constexpr std::array<std::array<Alternatives, 2>, 2> kInterpolationAny{
    {{kLoadedSample[0], kPlaysInput[0]}, {kLoadedSample[1], kPlaysInput[1]}}};
/// A modulator's retrigger phase, in FM: its oscillator not a wavetable, or its file loaded.
inline constexpr std::array<std::array<Alternatives, 2>, 2> kModulatorPhaseAny{
    {{kNotWavetable[0], kFileLoaded[0]}, {kNotWavetable[1], kFileLoaded[1]}}};

/// A retrigger phase menu: degrees, or −1 for free-running.
inline constexpr plugin::DisplayMapping kPhaseMapping =
    plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::PhaseDegrees);
inline constexpr std::array kOscPhaseExtras{
    plugin::SettingDescriptorExtras{.mapping = kPhaseMapping, .applies_when = kNotDx7, .applies_any = kOscPhaseAny[0]},
    plugin::SettingDescriptorExtras{.mapping = kPhaseMapping, .applies_when = kNotDx7, .applies_any = kOscPhaseAny[1]}};
/// The DX7's retrigger phase, in DX7 mode.
inline constexpr plugin::SettingDescriptorExtras kDx7PhaseExtras{.mapping = kPhaseMapping, .applies_when = kIsDx7};
inline constexpr std::array kModulatorPhaseExtras{
    plugin::SettingDescriptorExtras{
        .mapping = kPhaseMapping, .applies_when = kFmConditions, .applies_any = kModulatorPhaseAny[0]},
    plugin::SettingDescriptorExtras{
        .mapping = kPhaseMapping, .applies_when = kFmConditions, .applies_any = kModulatorPhaseAny[1]}};
/// The interpolation menu lists linear first: menu 0 stores 1.
inline constexpr plugin::DisplayMapping kInterpolationMapping =
    plugin::DisplayMapping::of_kind(plugin::DisplayMappingKind::InvertedBool);
inline constexpr std::array kInterpolationExtras{
    plugin::SettingDescriptorExtras{
        .mapping = kInterpolationMapping, .applies_when = kSubtractiveConditions, .applies_any = kInterpolationAny[0]},
    plugin::SettingDescriptorExtras{
        .mapping = kInterpolationMapping, .applies_when = kSubtractiveConditions, .applies_any = kInterpolationAny[1]}};

/// A transpose menu: one value in cents over its semitones and its cents row, @p partner.
constexpr plugin::SettingDescriptorExtras transpose_extras(std::string_view partner,
                                                           std::span<const plugin::SettingCondition> when = {},
                                                           std::span<const Alternatives> any = {}) {
	return {.mapping = {.kind = plugin::DisplayMappingKind::TransposeCents, .partner = partner},
	        .applies_when = when,
	        .applies_any = any};
}
inline constexpr plugin::SettingDescriptorExtras kTransposeExtras = transpose_extras("cents");
inline constexpr std::array kOscTransposeExtras{transpose_extras("osc1/cents", kNotDx7, kOscTuningAny[0]),
                                                transpose_extras("osc2/cents", kNotDx7, kOscTuningAny[1])};
/// An oscillator's cents show within its transpose's menu, where that shows.
inline constexpr std::array kOscCentsExtras{
    plugin::SettingDescriptorExtras{.applies_when = kNotDx7, .applies_any = kOscTuningAny[0]},
    plugin::SettingDescriptorExtras{.applies_when = kNotDx7, .applies_any = kOscTuningAny[1]}};
/// The DX7's transpose and cents, in DX7 mode.
inline constexpr plugin::SettingDescriptorExtras kDx7TransposeExtras = transpose_extras("dx7/cents", kIsDx7);
inline constexpr plugin::SettingDescriptorExtras kDx7Extras{.applies_when = kIsDx7};
inline constexpr std::array kModulatorTransposeExtras{transpose_extras("modulator1/cents", kFmConditions),
                                                      transpose_extras("modulator2/cents", kFmConditions)};

/// A new sound's settings (a default SoundState's), as the rows store them.
inline constexpr int32_t kDefaultMaxVoices = 8;
inline constexpr int32_t kDefaultUnisonDetune = 8;
inline constexpr std::array<int32_t, 2> kDefaultModulatorTranspose{0, -12};
/// A new sound's oscillators run free; its modulators retrigger at 0.
inline constexpr int32_t kFreeRunning = -1;

#define OSC_ROWS(n)                                                                                                    \
	SettingInfo{.path = "osc" #n "/type",                                                                              \
	            .kind = Choice,                                                                                        \
	            .choices = kOscTypes,                                                                                  \
	            .default_value = std::to_underlying(OscType::Square),                                                  \
	            .extras = &kOscTypeExtras[(n) - 1]},                                                                   \
	    SettingInfo{.path = "osc" #n "/transpose",                                                                     \
		            .min = -kTransposeRange,                                                                           \
		            .max = kTransposeRange,                                                                            \
		            .units = plugin::SettingUnits::Cents,                                                              \
		            .extras = &kOscTransposeExtras[(n) - 1]},                                                          \
	    SettingInfo{.path = "osc" #n "/cents",                                                                         \
		            .min = -kCentsRange,                                                                               \
		            .max = kCentsRange,                                                                                \
		            .units = plugin::SettingUnits::Cents,                                                              \
		            .extras = &kOscCentsExtras[(n) - 1]},                                                              \
	    SettingInfo{.path = "osc" #n "/retrigPhase",                                                                   \
		            .min = kPhaseMin,                                                                                  \
		            .max = kPhaseMax,                                                                                  \
		            .default_value = kFreeRunning,                                                                     \
		            .extras = &kOscPhaseExtras[(n) - 1]},                                                              \
	    SettingInfo{.path = "osc" #n "/loopMode",                                                                      \
		            .kind = Choice,                                                                                    \
		            .choices = kLoopModes,                                                                             \
		            .extras = &kSamplePlaybackExtras[(n) - 1]},                                                        \
	    SettingInfo{.path = "osc" #n "/reversed", .kind = Bool, .extras = &kSamplePlaybackExtras[(n) - 1]},            \
	    SettingInfo{.path = "osc" #n "/timeStretchEnable", .kind = Bool, .extras = &kSamplePlaybackExtras[(n) - 1]},   \
	    SettingInfo{                                                                                                   \
	        .path = "osc" #n "/timeStretchAmount", .min = -48, .max = 48, .extras = &kSamplePlaybackExtras[(n) - 1]},  \
	    SettingInfo{.path = "osc" #n "/linearInterpolation", .kind = Bool, .extras = &kInterpolationExtras[(n) - 1]},  \
	    SettingInfo{.path = "osc" #n "/sampleRanges", .kind = Structured},                                             \
	    SettingInfo{.path = "osc" #n "/wavetableRanges", .kind = Structured},                                          \
	    SettingInfo{.path = "osc" #n "/fileName", .kind = Structured}, SettingInfo {                                   \
		.path = "osc" #n "/zone", .kind = Structured                                                                   \
	}

/// An LFO's sync menu: one value over its level and its type row, @p partner.
constexpr plugin::SettingDescriptorExtras lfo_sync_extras(std::string_view partner) {
	return {.mapping = {.kind = plugin::DisplayMappingKind::CombinedSync, .partner = partner}};
}
inline constexpr std::array kLfoSyncExtras{lfo_sync_extras("lfo1/syncType"), lfo_sync_extras("lfo2/syncType"),
                                           lfo_sync_extras("lfo3/syncType"), lfo_sync_extras("lfo4/syncType")};

// An LFO's syncLevel is the level itself (1–9, 0 = off), whatever the song's tick magnitude; a file, and so a slot,
// writes it relative to that magnitude. Its range is the internal one's, the numbers a song at the default magnitude
// writes.
#define LFO_ROWS(n)                                                                                                    \
	SettingInfo{.path = "lfo" #n "/type",                                                                              \
	            .kind = Choice,                                                                                        \
	            .choices = kLfoTypes,                                                                                  \
	            .default_value = std::to_underlying(LFOType::Triangle)},                                               \
	    SettingInfo{.path = "lfo" #n "/syncLevel",                                                                     \
		            .min = 0,                                                                                          \
		            .max = plugin::kMaxSyncLevel,                                                                      \
		            .units = plugin::SettingUnits::SyncLevel,                                                          \
		            .extras = &kLfoSyncExtras[(n) - 1]},                                                               \
	    SettingInfo {                                                                                                  \
		.path = "lfo" #n "/syncType", .kind = Choice, .choices = kSyncTypes                                            \
	}

/// The follow input shows for an MPE envelope alone.
inline constexpr std::array<int32_t, 1> kMpeValue{std::to_underlying(synth::EnvelopeMode::Mpe)};
inline constexpr std::array<std::array<plugin::SettingCondition, 1>, 4> kEnvelopeIsMpe{
    {{plugin::setting_is("envelope1Settings/mode", kMpeValue)},
	 {plugin::setting_is("envelope2Settings/mode", kMpeValue)},
	 {plugin::setting_is("envelope3Settings/mode", kMpeValue)},
	 {plugin::setting_is("envelope4Settings/mode", kMpeValue)}}};
inline constexpr std::array<plugin::SettingDescriptorExtras, 4> kEnvelopeFollowExtras{
    {{.applies_when = kEnvelopeIsMpe[0]},
	 {.applies_when = kEnvelopeIsMpe[1]},
	 {.applies_when = kEnvelopeIsMpe[2]},
	 {.applies_when = kEnvelopeIsMpe[3]}}};

// An envelope's settings are main's `envelopeNSettings` attributes: its mode, its one curve control (classic 32) and
// what MPE mode follows.
#define ENVELOPE_ROWS(n)                                                                                               \
	SettingInfo{.path = "envelope" #n "Settings/mode", .kind = Choice, .choices = kEnvelopeModes},                     \
	    SettingInfo{.path = "envelope" #n "Settings/curve",                                                            \
		            .choices = {},                                                                                     \
		            .min = synth::kMinCurve,                                                                           \
		            .max = synth::kMaxCurve,                                                                           \
		            .default_value = synth::kClassicCurve},                                                            \
	    SettingInfo {                                                                                                  \
		.path = "envelope" #n "Settings/follow", .kind = Choice, .choices = kEnvelopeFollows,                          \
		.extras = &kEnvelopeFollowExtras[(n) - 1]                                                                      \
	}

#define MODULATOR_ROWS(n)                                                                                              \
	SettingInfo{.path = "modulator" #n "/transpose",                                                                   \
	            .min = -kTransposeRange,                                                                               \
	            .max = kTransposeRange,                                                                                \
	            .default_value = kDefaultModulatorTranspose[(n) - 1],                                                  \
	            .units = plugin::SettingUnits::Cents,                                                                  \
	            .extras = &kModulatorTransposeExtras[(n) - 1]},                                                        \
	    SettingInfo{.path = "modulator" #n "/cents",                                                                   \
		            .min = -kCentsRange,                                                                               \
		            .max = kCentsRange,                                                                                \
		            .units = plugin::SettingUnits::Cents,                                                              \
		            .extras = &kFmExtras},                                                                             \
	    SettingInfo {                                                                                                  \
		.path = "modulator" #n "/retrigPhase", .min = kPhaseMin, .max = kPhaseMax,                                     \
		.extras = &kModulatorPhaseExtras[(n) - 1]                                                                      \
	}

inline constexpr std::array kRows{
    SettingInfo{.path = "polyphonic",
	            .kind = Choice,
	            .choices = kPolyphony,
	            .default_value = std::to_underlying(PolyphonyMode::Poly),
	            .extras = &kPolyphonyExtras},
    SettingInfo{.path = "voicePriority",
	            .kind = Choice,
	            .choices = plugin::kVoicePriorityWords,
	            .default_value = std::to_underlying(plugin::VoicePriority::Medium)},
    SettingInfo{.path = "mode", .kind = Choice, .choices = kSynthModes, .extras = &kModeExtras},
    SettingInfo{.path = "transpose",
	            .min = -kTransposeRange,
	            .max = kTransposeRange,
	            .units = plugin::SettingUnits::Cents,
	            .extras = &kTransposeExtras},
    SettingInfo{.path = "cents", .min = -kCentsRange, .max = kCentsRange, .units = plugin::SettingUnits::Cents},
    // A file holds any limit 1–127; the menu offers 0 (off) to kMaxVoicesMenu.
    SettingInfo{.path = "maxVoices",
	            .min = 1,
	            .max = kMaxVoicesOff,
	            .user = {.user_min = 0,
	                     .user_max = kMaxVoicesMenu,
	                     .stored_min = 0,
	                     .stored_max = kMaxVoicesMenu,
	                     .sentinels = kMaxVoicesSentinels},
	            .default_value = kDefaultMaxVoices,
	            .extras = &kMaxVoicesExtras},
    OSC_ROWS(1),
    OSC_ROWS(2),
    SettingInfo{.path = "osc2/oscillatorSync", .kind = Bool, .extras = &kOscSyncExtras},
    SettingInfo{.path = "dx7/transpose",
	            .choices = {},
	            .min = -kTransposeRange,
	            .max = kTransposeRange,
	            .units = plugin::SettingUnits::Cents,
	            .extras = &kDx7TransposeExtras},
    SettingInfo{.path = "dx7/cents",
	            .choices = {},
	            .min = -kCentsRange,
	            .max = kCentsRange,
	            .units = plugin::SettingUnits::Cents,
	            .extras = &kDx7Extras},
    SettingInfo{.path = "dx7/retrigPhase",
	            .choices = {},
	            .min = kPhaseMin,
	            .max = kPhaseMax,
	            .default_value = kFreeRunning,
	            .extras = &kDx7PhaseExtras},
    LFO_ROWS(1),
    LFO_ROWS(2),
    LFO_ROWS(3),
    LFO_ROWS(4),
    ENVELOPE_ROWS(1),
    ENVELOPE_ROWS(2),
    ENVELOPE_ROWS(3),
    ENVELOPE_ROWS(4),
    MODULATOR_ROWS(1),
    MODULATOR_ROWS(2),
    SettingInfo{.path = "modulator2/toModulator1", .kind = Bool, .extras = &kFmExtras},
    SettingInfo{.path = "unison/num", .min = 1, .max = kMaxUnisonVoices, .default_value = 1},
    SettingInfo{.path = "unison/detune", .min = 0, .max = kMaxUnisonDetune, .default_value = kDefaultUnisonDetune},
    SettingInfo{.path = "unison/spread", .min = 0, .max = kMaxUnisonSpread},
};

#undef OSC_ROWS
#undef LFO_ROWS
#undef MODULATOR_ROWS
#undef ENVELOPE_ROWS

} // namespace deluge::instruments::classic::setting_rows::inline menu_tables
