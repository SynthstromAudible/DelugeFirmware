/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "modulation/params/param_descriptor.h"
#include "util/misc.h"
#include <algorithm>
#include <cstdint>

/// \namespace deluge::modulation::params
/// "Param"s are at the heart of the Deluge's modulation capabilities.
///
/// Each Param is identified by its Kind and its Type.
/// The Kind identifies how the numeric value of the Type should be interpreted.
///
/// Params have 4 separate modes via which they can be combined:
///   - Linear params have different sources multiplied together, then multiplied by the neutral value.
///   - Volume params act like linear params in how they are combined, but the sum is squared at the end.
///   - Hybrid params have different sources added together, then added to the neutral value
///   - Exp (exponential) params have different sources added together, converted to an exponential scale, then
///   multiplied by the neutral value

class ModControllableAudio;

namespace deluge::modulation::params {
enum class Kind : int32_t {
	NONE,

	/// Voice-local parameters which can be modulated via the mod matrix
	PATCHED,
	/// Parameters which apply to the internal sound engine specifically
	UNPATCHED_SOUND,
	/// Parameters which can not be modulated and apply to the whole Output
	UNPATCHED_GLOBAL,
	/// Unused
	STATIC,
	/// Internal representation for MIDI CCs
	MIDI,
	/// Modulates the strength of the modulation between a mod source and another param
	PATCH_CABLE,
	/// Parameter connected to an MPE expression axis
	EXPRESSION,
};

/// Integer type used for all Param enumerations.
///
/// Should be as small as possible for efficiency. Some things might also depend on this being exactly uint8_t, so try
/// to audit for that if you need to change it.
using ParamType = uint8_t;

/// "Local" patched params, which apply to individual voices within the sound
enum Local : ParamType {
	// Local linear params begin
	LOCAL_OSC_A_VOLUME,
	LOCAL_OSC_B_VOLUME,
	LOCAL_VOLUME,
	LOCAL_NOISE_VOLUME,
	LOCAL_MODULATOR_0_VOLUME,
	LOCAL_MODULATOR_1_VOLUME,
	LOCAL_FOLD,

	// Local non-volume params begin
	FIRST_LOCAL_NON_VOLUME,
	LOCAL_MODULATOR_0_FEEDBACK = FIRST_LOCAL_NON_VOLUME,
	LOCAL_MODULATOR_1_FEEDBACK,
	LOCAL_CARRIER_0_FEEDBACK,
	LOCAL_CARRIER_1_FEEDBACK,
	LOCAL_LPF_RESONANCE,
	LOCAL_HPF_RESONANCE,
	LOCAL_ENV_0_SUSTAIN,
	LOCAL_ENV_1_SUSTAIN,
	LOCAL_ENV_2_SUSTAIN,
	LOCAL_ENV_3_SUSTAIN,
	LOCAL_LPF_MORPH,
	LOCAL_HPF_MORPH,

	// Local hybrid params begin
	FIRST_LOCAL__HYBRID,
	LOCAL_OSC_A_PHASE_WIDTH = FIRST_LOCAL__HYBRID,
	LOCAL_OSC_B_PHASE_WIDTH,
	LOCAL_OSC_A_WAVE_INDEX,
	LOCAL_OSC_B_WAVE_INDEX,
	LOCAL_MODULATOR_0_PHASE_WIDTH, ///< A warper's timbre (warpUses())
	LOCAL_MODULATOR_1_PHASE_WIDTH,
	LOCAL_PAN,

	// Local exp params begin
	FIRST_LOCAL_EXP,
	LOCAL_LPF_FREQ = FIRST_LOCAL_EXP,
	LOCAL_PITCH_ADJUST,
	LOCAL_OSC_A_PITCH_ADJUST,
	LOCAL_OSC_B_PITCH_ADJUST,
	LOCAL_MODULATOR_0_PITCH_ADJUST,
	LOCAL_MODULATOR_1_PITCH_ADJUST,
	LOCAL_HPF_FREQ,
	LOCAL_LFO_LOCAL_FREQ_1,
	LOCAL_LFO_LOCAL_FREQ_2,
	LOCAL_ENV_0_ATTACK,
	LOCAL_ENV_1_ATTACK,
	LOCAL_ENV_2_ATTACK,
	LOCAL_ENV_3_ATTACK,
	LOCAL_ENV_0_DECAY,
	LOCAL_ENV_1_DECAY,
	LOCAL_ENV_2_DECAY,
	LOCAL_ENV_3_DECAY,
	LOCAL_ENV_0_RELEASE,
	LOCAL_ENV_1_RELEASE,
	LOCAL_ENV_2_RELEASE,
	LOCAL_ENV_3_RELEASE,

	// SynthMode::KEOS's own params (src/dsp/keos). Exp class, like the rest of this section; their final-value
	// mappings are the custom branches in getFinalParameterValueExpWithDumbEnvelopeHack() (functions.cpp), written
	// against the +-2^29 patched range an unpatched LOCAL param arrives as (AGENTS.md §3.1)
	LOCAL_KEOS_SHAPE_A,     ///< The oscillator's wavetable morph position, 0..511 (the 64-table ladder)
	LOCAL_KEOS_LEVEL_A,     ///< The oscillator's level, 0..127
	LOCAL_KEOS_SUB_LEVEL,   ///< The sub oscillator's level, 0..127 (0 off)
	LOCAL_KEOS_SUB_OCTAVE,  ///< The sub's octave below the note, -2 .. 0
	LOCAL_KEOS_FILTER_TYPE, ///< The engine's filter: 0 LP12, 1 LP24, 2 BP, 3 HP
	LOCAL_KEOS_AIR_AMOUNT,  ///< The exciter's "air", 0..127 (0 off)
	LOCAL_KEOS_AIR_TONE,    ///< The exciter's crossover height, 0..127
	LOCAL_KEOS_FOLD_A,      ///< The wavefolder, 0..127 (0 off)
	LOCAL_KEOS_DRIVE_A,     ///< The drive, 0..127 (0 off)
	LOCAL_KEOS_CUTOFF,      ///< The engine's filter cutoff, 0..127. Its own param, not LOCAL_LPF_FREQ: that one's
	                        ///< final value is exponential (getExp) while the engine's cutoff is linear in semitones,
	                        ///< so reusing it would give a compressed, dead-feeling knob (AGENTS.md §3.1)
	LOCAL_KEOS_RESONANCE,   ///< The engine's filter resonance peak, 0..127
	LOCAL_KEOS_SUB_SHAPE,   ///< The sub's wavetable position, 0..5 — six equal regions of the knob
	LOCAL_KEOS_KEY_FOLLOW,  ///< How much the played note opens the cutoff, 0..127 (max: +36 semitones at the top)
	LOCAL_KEOS_OCTAVE,      ///< The main osc's octave shift: -2..+2, five regions of the knob (centre = 0)
	LOCAL_KEOS_WIDTH,       ///< Stereo width: a wide +-8-cent pair of osc 1 rides over the filtered core (0 = mono)
	LOCAL_KEOS_SUPERSAW,    ///< The supersaw: six detuned copies of osc 1's shape ride over the core (0 = off)
	LOCAL_KEOS_SPREAD,      ///< The supersaw's spread: scales the side saws' detune (tight -> wide); never mutes them

	/// Special value used to chain in to the Global params.
	LOCAL_LAST,
};

/// "Global" patched params, which apply to the whole sound.
/// ANY TIME YOU UPDATE THIS LIST, please also update getParamDisplayName and paramNameForFile!
enum Global : ParamType {
	FIRST_GLOBAL = LOCAL_LAST,
	// Global (linear) params begin
	GLOBAL_VOLUME_POST_FX = FIRST_GLOBAL,
	GLOBAL_VOLUME_POST_REVERB_SEND,
	GLOBAL_REVERB_AMOUNT,
	GLOBAL_MOD_FX_DEPTH,

	// Global non-volume params begin
	FIRST_GLOBAL_NON_VOLUME,
	GLOBAL_DELAY_FEEDBACK = FIRST_GLOBAL_NON_VOLUME,

	// Global hybrid params begin

	// There are no global hybrid params, so FIRST_GLOBAL_EXP is set to the same value. If you add a GLOBAL_HYBRID
	// param, make sure you undo that!
	FIRST_GLOBAL_HYBRID,

	// Global exp params begin
	FIRST_GLOBAL_EXP = FIRST_GLOBAL_HYBRID,
	GLOBAL_DELAY_RATE = FIRST_GLOBAL_EXP,
	GLOBAL_MOD_FX_RATE,
	GLOBAL_LFO_FREQ_1,
	GLOBAL_LFO_FREQ_2,
	GLOBAL_ARP_RATE,
	GLOBAL_KEOS_LIMITER, ///< SynthMode::KEOS's fast peak limiter's ceiling (src/dsp/keos's output, sound.cpp's render).
	                     ///< Global, not local: the limiter runs after the voices sum, so it's one value per sound,
	                     ///< not one per voice. 0..2^30 unipolar (functions.cpp): knob 0 bypasses the limiter,
	                     ///< above that the ceiling sweeps -1..-25 dBFS; the default (-6 dB) leaves headroom
	                     ///< for the FX
	GLOBAL_KEOS_CHORUS,  ///< SynthMode::KEOS's per-sound chorus depth (sound.cpp's render, before the limiter).
	                     ///< Global, not local: like the limiter it runs after the voices sum, one value per sound.
	                     ///< 0..2^30 unipolar (functions.cpp): knob 0 bypasses the chorus, above that the wet
	                     ///< fraction rises to 0.30; the default is off, so existing patches render unchanged
	GLOBAL_KEOS_DELAY,   ///< SynthMode::KEOS's per-sound stereo delay (sound.cpp's render, after the limiter).
	                     ///< Global, not local: like the chorus it runs after the voices sum, one value per sound.
	                     ///< Bipolar passthrough (functions.cpp): knob 0 delays L up to 5 ms, 25 = off, 50 delays R
	                     ///< up to 5 ms — the Haas spread that positions the image; the default is off
	GLOBAL_NONE,
};

/// Fake param IDs for use when loading old presets
enum Placeholder : ParamType {
	/// Not a real param. For the purpose of reading old files from before V3.2.0
	PLACEHOLDER_RANGE = 89,
};

static_assert(util::to_underlying(PLACEHOLDER_RANGE) > util::to_underlying(GLOBAL_NONE),
              "RANGE placeholder collides with global params");

/// Offset to use for the start of unpatched params when patched and unpatched params need to be compressed in to a
/// single array.
constexpr ParamType UNPATCHED_START = 90;
static_assert(UNPATCHED_START > PLACEHOLDER_RANGE, "UNPATCHED params collide with placeholders");

/// IDs for UNPATCHED_* params, for all ModControllables. This is the prefix of UNPATCHED params shared between Sounds
/// and GlobalEffectables.
/// ANY TIME YOU UPDATE THIS LIST! paramNameForFile() in param.cpp
enum UnpatchedShared : ParamType {
	UNPATCHED_STUTTER_RATE,
	UNPATCHED_BASS,
	UNPATCHED_TREBLE,
	UNPATCHED_BASS_FREQ,
	UNPATCHED_TREBLE_FREQ,
	UNPATCHED_SAMPLE_RATE_REDUCTION,
	UNPATCHED_BITCRUSHING,
	UNPATCHED_MOD_FX_OFFSET,
	UNPATCHED_MOD_FX_FEEDBACK,
	UNPATCHED_SIDECHAIN_SHAPE,
	UNPATCHED_COMPRESSOR_THRESHOLD,
	/// The smooth saturation's drive (DistortionMode::SMOOTH). The legacy saturation is ModControllableAudio's
	/// clippingAmount, not a param
	UNPATCHED_SATURATION,
	// Arp
	UNPATCHED_FIRST_ARP_PARAM,
	UNPATCHED_ARP_GATE = UNPATCHED_FIRST_ARP_PARAM,
	UNPATCHED_ARP_RHYTHM,
	UNPATCHED_ARP_SEQUENCE_LENGTH,
	UNPATCHED_ARP_CHORD_POLYPHONY,
	UNPATCHED_ARP_RATCHET_AMOUNT,
	UNPATCHED_NOTE_PROBABILITY,
	UNPATCHED_REVERSE_PROBABILITY,
	UNPATCHED_ARP_BASS_PROBABILITY,
	UNPATCHED_ARP_SWAP_PROBABILITY,
	UNPATCHED_ARP_GLIDE_PROBABILITY,
	UNPATCHED_ARP_CHORD_PROBABILITY,
	UNPATCHED_ARP_RATCHET_PROBABILITY,
	UNPATCHED_ARP_SPREAD_GATE,
	UNPATCHED_ARP_SPREAD_OCTAVE,
	UNPATCHED_SPREAD_VELOCITY,
	UNPATCHED_LAST_ARP_PARAM,
	/// Special value for chaining the UNPATCHED_* params
	UNPATCHED_NUM_SHARED = UNPATCHED_LAST_ARP_PARAM,
};

/// Unpatched params which are only used for Sounds
enum UnpatchedSound : ParamType {
	UNPATCHED_PORTAMENTO = UNPATCHED_NUM_SHARED,
	UNPATCHED_SOUND_MAX_NUM,
};

/// Just for GlobalEffectables
enum UnpatchedGlobal : ParamType {
	UNPATCHED_MOD_FX_RATE = UNPATCHED_NUM_SHARED,
	UNPATCHED_MOD_FX_DEPTH,
	UNPATCHED_DELAY_RATE,
	UNPATCHED_DELAY_AMOUNT,
	UNPATCHED_ARP_RATE,
	UNPATCHED_PAN,
	UNPATCHED_LPF_FREQ,
	UNPATCHED_LPF_RES,
	UNPATCHED_LPF_MORPH,
	UNPATCHED_HPF_FREQ,
	UNPATCHED_HPF_RES,
	UNPATCHED_HPF_MORPH,
	UNPATCHED_REVERB_SEND_AMOUNT,
	UNPATCHED_VOLUME,
	UNPATCHED_SIDECHAIN_VOLUME,
	UNPATCHED_PITCH_ADJUST,
	UNPATCHED_TEMPO,
	UNPATCHED_GLOBAL_MAX_NUM,
};

constexpr ParamType STATIC_START = 162;

enum Static : ParamType {
	STATIC_SIDECHAIN_ATTACK = STATIC_START,
	STATIC_SIDECHAIN_RELEASE,

	// Only used for the reverb sidechain. Normally this is done with patching
	STATIC_SIDECHAIN_VOLUME,
};

/// Special case for representing patch cables
constexpr ParamType PATCH_CABLE = 190;

/// None is the last global param, 0 indexed so it's also the number of patched params
constexpr ParamType kNumParams = GLOBAL_NONE;
constexpr ParamType kMaxNumUnpatchedParams =
    std::max<ParamType>(util::to_underlying(UNPATCHED_GLOBAL_MAX_NUM), util::to_underlying(UNPATCHED_SOUND_MAX_NUM));

/// The absolute highest param number used by patched or unpatched params
///
/// fileStrongToParam uses this to iterate over all known parameters.
constexpr ParamType kUnpatchedAndPatchedMaximum = kMaxNumUnpatchedParams + UNPATCHED_START;

static_assert(kMaxNumUnpatchedParams < STATIC_START, "Error: Too many UNPATCHED parameters, (collision with STATIC)");

bool isParamBipolar(Kind kind, int32_t paramID);
bool isParamPan(Kind kind, int32_t paramID);
bool isParamPitch(Kind kind, int32_t paramID);
bool isParamPitchBend(Kind kind, int32_t paramID);
bool isParamArpRhythm(Kind kind, int32_t paramID);
bool isParamStutter(Kind kind, int32_t paramID);
bool isParamQuantizedStutter(Kind kind, int32_t paramID, ModControllableAudio* modControllableAudio);

bool isVibratoPatchCableShortcut(int32_t xDisplay, int32_t yDisplay);
bool isSidechainPatchCableShortcut(int32_t xDisplay, int32_t yDisplay);
bool isPatchCableShortcut(int32_t xDisplay, int32_t yDisplay);
void getPatchCableFromShortcut(int32_t xDisplay, int32_t yDisplay, ParamDescriptor* paramDescriptor);

char const* getPatchedParamDisplayName(int32_t p);
/// Get the short version of a param name, for use in the OLED mod matrix display (maximum 10 characters)
char const* getPatchedParamShortName(ParamType type);
/// As above, but resolves the LPF/HPF morph params to the name the current filter mode gives them. Falls back to the
/// mode-agnostic name if modControllable is null.
char const* getPatchedParamShortName(ParamType type, ModControllableAudio* modControllable);
char const* getParamDisplayName(Kind kind, int32_t p);
/// As above, but resolves the LPF/HPF morph params to the name the current filter mode gives them (the ladder filters
/// call it drive and FM respectively). Falls back to the mode-agnostic name if modControllable is null.
char const* getParamDisplayName(Kind kind, int32_t p, ModControllableAudio* modControllable);

bool paramNeedsLPF(ParamType p, bool fromAutomation);

/// Convert a ParamType (along with its Kind) in to a string suitable for use as an XML attribute name.
///
/// This handles Param::Local and Param::Unpatched. If an Param::Unpatched is passed for param, it *must* be offset by
/// UNPATCHED_START. The Kind is used to distinguish between UNPATCHED_Sound
/// (when kind == UNPATCHED_SOUND) and UNPATCHED_GlobalEffectable (when kind == UNPATCHED_GLOBAL) as these
/// two sub-ranges would otherwise overlap.
char const* paramNameForFile(Kind kind, ParamType param, bool forMidiFollowFile = false);

/// Given a string and the expected Kind, attempts to find the ParamType value for that param.
///
/// As with paramNameForFile, the returned ParamType is offset by UNPATCHED_START for unpatched params.
ParamType fileStringToParam(Kind kind, char const* name, bool allowPatched);

/// The file name to save beside an automation selection (a clip's lastSelectedParamID) of kind @p kind and id @p id:
/// its patched param's, for a patched param or a route (whose descriptor's low byte is its param), else null. Saved by
/// name as well as number so that a param inserted later doesn't move it (selectionFromFile())
char const* selectionNameForFile(Kind kind, int32_t id);

/// An automation selection of kind @p kind read from a file as @p id, numbered as now. @p name is the name saved
/// beside it (selectionNameForFile()), null if the file has none: one saved before the modulators' pulse widths went
/// in just before LOCAL_PAN, which numbered every patched param from there on 2 lower
int32_t selectionFromFile(Kind kind, int32_t id, char const* name);

/// The name a song keys parameter p of a collection of this kind by, with unpatched params offset by UNPATCHED_START.
/// It's paramNameForFile(), which also names the song's tempo, and "none" for a parameter the collection doesn't use.
char const* paramKeyForFile(Kind kind, ParamType param);

/// The parameter of a collection of this kind keyed by name in a song, offset as for paramKeyForFile(), or GLOBAL_NONE.
ParamType fileKeyToParam(Kind kind, char const* name);

/// Magic number which represents an invalid or missing param type
constexpr uint32_t kNoParamID = 0xFFFFFFFF;

/// Grid sized array (patched param version) to assign automatable parameters to the grid
/// used in automation view and in midi follow
// clang-format off
const uint32_t patchedParamShortcuts[kDisplayWidth][kDisplayHeight] = {
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {LOCAL_OSC_A_VOLUME      , LOCAL_OSC_A_PITCH_ADJUST      , kNoParamID                    , LOCAL_OSC_A_PHASE_WIDTH, kNoParamID     , LOCAL_CARRIER_0_FEEDBACK  , LOCAL_OSC_A_WAVE_INDEX, LOCAL_NOISE_VOLUME},
    {LOCAL_OSC_B_VOLUME      , LOCAL_OSC_B_PITCH_ADJUST      , kNoParamID                    , LOCAL_OSC_B_PHASE_WIDTH, kNoParamID     , LOCAL_CARRIER_1_FEEDBACK  , LOCAL_OSC_B_WAVE_INDEX, kNoParamID},
    {LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_0_PITCH_ADJUST, kNoParamID                    , LOCAL_MODULATOR_0_PHASE_WIDTH, kNoParamID, LOCAL_MODULATOR_0_FEEDBACK, kNoParamID            , kNoParamID},
    {LOCAL_MODULATOR_1_VOLUME, LOCAL_MODULATOR_1_PITCH_ADJUST, kNoParamID                    , LOCAL_MODULATOR_1_PHASE_WIDTH, kNoParamID, LOCAL_MODULATOR_1_FEEDBACK, kNoParamID            , kNoParamID},
    {GLOBAL_VOLUME_POST_FX   , LOCAL_PITCH_ADJUST            , kNoParamID                    , LOCAL_PAN              , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , LOCAL_FOLD},
    {LOCAL_ENV_0_RELEASE     , LOCAL_ENV_0_SUSTAIN           , LOCAL_ENV_0_DECAY             , LOCAL_ENV_0_ATTACK     , LOCAL_LPF_MORPH, kNoParamID                , LOCAL_LPF_RESONANCE   , LOCAL_LPF_FREQ},
    {LOCAL_ENV_1_RELEASE     , LOCAL_ENV_1_SUSTAIN           , LOCAL_ENV_1_DECAY             , LOCAL_ENV_1_ATTACK     , LOCAL_HPF_MORPH, kNoParamID                , LOCAL_HPF_RESONANCE   , LOCAL_HPF_FREQ},
    {kNoParamID              , kNoParamID                    , kNoParamID					 , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {GLOBAL_ARP_RATE         , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {GLOBAL_LFO_FREQ_1         , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , GLOBAL_MOD_FX_DEPTH   , GLOBAL_MOD_FX_RATE},
    {LOCAL_LFO_LOCAL_FREQ_1    , kNoParamID                    , kNoParamID                    , GLOBAL_REVERB_AMOUNT   , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {GLOBAL_DELAY_RATE       , kNoParamID                    , kNoParamID                    , GLOBAL_DELAY_FEEDBACK  , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID}
};

const uint32_t patchedParamShortcutsSecondLayer[kDisplayWidth][kDisplayHeight] = {
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID      		 , kNoParamID      				 , kNoParamID                    , kNoParamID			  , kNoParamID     , kNoParamID  			   , kNoParamID				, kNoParamID},
    {kNoParamID      		 , kNoParamID      				 , kNoParamID                    , kNoParamID			  , kNoParamID     , kNoParamID  			   , kNoParamID				, kNoParamID},
    {kNoParamID				 , kNoParamID					 , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID				   , kNoParamID            , kNoParamID},
    {kNoParamID				 , kNoParamID					 , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID				   , kNoParamID            , kNoParamID},
    {kNoParamID   			 , kNoParamID            		 , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {LOCAL_ENV_2_RELEASE     , LOCAL_ENV_2_SUSTAIN           , LOCAL_ENV_2_DECAY             , LOCAL_ENV_2_ATTACK     , kNoParamID	   , kNoParamID                , kNoParamID   			, kNoParamID},
    {LOCAL_ENV_3_RELEASE     , LOCAL_ENV_3_SUSTAIN           , LOCAL_ENV_3_DECAY             , LOCAL_ENV_3_ATTACK     , kNoParamID	   , kNoParamID                , kNoParamID   			, kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID					 , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID         	 , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {GLOBAL_LFO_FREQ_2       , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID   	, kNoParamID                  , kNoParamID   , kNoParamID},
    {LOCAL_LFO_LOCAL_FREQ_2  , kNoParamID                    , kNoParamID                    , kNoParamID    		  , kNoParamID   	, kNoParamID                  , kNoParamID            , kNoParamID},
    {kNoParamID       		 , kNoParamID                    , kNoParamID                    , kNoParamID  			  , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID},
    {kNoParamID              , kNoParamID                    , kNoParamID                    , kNoParamID             , kNoParamID     , kNoParamID                , kNoParamID            , kNoParamID}
};
// clang-format on

/// Grid sized array (unpatched, non-global) to assign automatable parameters to the grid
/// used in automation view and in midi follow
// clang-format off
const uint32_t unpatchedNonGlobalParamShortcuts[kDisplayWidth][kDisplayHeight] = {
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , UNPATCHED_STUTTER_RATE},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , UNPATCHED_SAMPLE_RATE_REDUCTION, UNPATCHED_BITCRUSHING, UNPATCHED_SATURATION},
    {UNPATCHED_PORTAMENTO, kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , UNPATCHED_COMPRESSOR_THRESHOLD , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, UNPATCHED_SIDECHAIN_SHAPE , kNoParamID                     , UNPATCHED_BASS       , UNPATCHED_BASS_FREQ},
    {kNoParamID          , kNoParamID, UNPATCHED_ARP_GATE, kNoParamID, kNoParamID                , kNoParamID                     , UNPATCHED_TREBLE     , UNPATCHED_TREBLE_FREQ},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, UNPATCHED_MOD_FX_OFFSET   , UNPATCHED_MOD_FX_FEEDBACK      , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , kNoParamID, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID},
    {kNoParamID          , UNPATCHED_SPREAD_VELOCITY, kNoParamID        , kNoParamID, kNoParamID                , kNoParamID                     , kNoParamID           , kNoParamID}
};
// clang-format on

/// Grid sized array (unpatched, global) to assign automatable parameters to the grid
/// used in automation view and in midi follow
// clang-format off
const uint32_t unpatchedGlobalParamShortcuts[kDisplayWidth][kDisplayHeight] = {
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , UNPATCHED_STUTTER_RATE},
    {UNPATCHED_VOLUME    , UNPATCHED_PITCH_ADJUST, kNoParamID                , UNPATCHED_PAN               , kNoParamID				   , UNPATCHED_SAMPLE_RATE_REDUCTION, UNPATCHED_BITCRUSHING , UNPATCHED_SATURATION},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , UNPATCHED_COMPRESSOR_THRESHOLD	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , UNPATCHED_LPF_MORPH	   , kNoParamID						, UNPATCHED_LPF_RES     , UNPATCHED_LPF_FREQ},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , UNPATCHED_HPF_MORPH	   , kNoParamID						, UNPATCHED_HPF_RES     , UNPATCHED_HPF_FREQ},
    {kNoParamID          , kNoParamID            , UNPATCHED_SIDECHAIN_VOLUME, kNoParamID                  , UNPATCHED_SIDECHAIN_SHAPE , kNoParamID			   			, UNPATCHED_BASS        , UNPATCHED_BASS_FREQ},
    {UNPATCHED_ARP_RATE  , kNoParamID            , UNPATCHED_ARP_GATE        , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, UNPATCHED_TREBLE      , UNPATCHED_TREBLE_FREQ},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , UNPATCHED_MOD_FX_OFFSET   , UNPATCHED_MOD_FX_FEEDBACK		, UNPATCHED_MOD_FX_DEPTH, UNPATCHED_MOD_FX_RATE},
    {kNoParamID          , kNoParamID            , kNoParamID                , UNPATCHED_REVERB_SEND_AMOUNT, kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID},
    {UNPATCHED_DELAY_RATE, kNoParamID            , kNoParamID                , UNPATCHED_DELAY_AMOUNT      , kNoParamID				   , kNoParamID			  		 	, kNoParamID            , kNoParamID},
    {kNoParamID          , kNoParamID            , kNoParamID                , kNoParamID                  , kNoParamID				   , kNoParamID			   		 	, kNoParamID            , kNoParamID}};
// clang-format on

uint32_t expressionParamFromShortcut(int x, int y);
} // namespace deluge::modulation::params
