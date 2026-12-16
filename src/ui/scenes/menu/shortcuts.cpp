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
/// @brief The seven legacy shortcut tables, transcribed cell by cell as `Node` pointers.
///
/// Each table below is written **column-major, exactly as legacy writes it** -- one braced line per
/// pad column `x`, eight cells `y = 0..7` -- so a reviewer can diff it line for line against
/// `origin/main:src/deluge/gui/ui/menus.cpp`. `from_columns` transposes them once, at compile time, into the row-major
/// `Cells` the lookups index. A `comingSoonMenu` cell becomes `nullptr` (legacy pops up
/// "unimplemented" and goes nowhere, in `SoundEditor::potentialShortcutPadAction`) and says so in the line comment.
///
/// The transcription is not trusted on its own: `tests/integration/ui/scenes/shortcuts_spec.cpp` walks every
/// `(x, y)` of every legacy array and of every port layer and asserts the two agree in both
/// directions.
///
/// @note **Both layers are here.** The tables below are the default (`SHORTCUTS_VERSION_3`) layout, which is what the
///       legacy arrays hold as written; `kSoundV1Cells`, `kDrumV1Cells` and `kAudioClipV1Cells` are the pre-3.0 one,
///       and the device's `pads/shortcutsVersion` row (`shortcuts_version`) selects between them for every lookup in
///       this file; the setting item `nodes::shortcuts_version` writes the row. `SoundEditor::setShortcutsVersion`
///       (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) reaches the same layout by *writing* into the V3 arrays --
///       see `menu::shortcuts_version` for the two ways that differs.

#include "ui/scenes/menu/shortcuts.h"

#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_compressor.h"
#include "ui/scenes/menu/nodes/sound_env.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_lfo.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_randomizer.h"
#include "ui/scenes/menu/nodes/sound_sidechain.h"
#include "ui/scenes/menu/nodes/sound_unison.h"
#include "ui/scenes/menu/nodes/sound_voice.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::ui::scenes::menu {

namespace {

namespace n = nodes;

/// @brief One layer, row-major: `cells[y * kShortcutCols + x]`.
using Cells = std::array<const Node*, static_cast<size_t>(kShortcutCols) * kShortcutRows>;

constexpr size_t cell_index(uint8_t x, uint8_t y) {
	return static_cast<size_t>(y) * kShortcutCols + x;
}

/// @brief Transpose a legacy `[x][y]` table into row-major cells.
constexpr Cells from_columns(const Node* const (&cols)[kShortcutCols][kShortcutRows]) {
	Cells out{};
	for (uint8_t x = 0; x < kShortcutCols; x++) {
		for (uint8_t y = 0; y < kShortcutRows; y++) {
			out[cell_index(x, y)] = cols[x][y];
		}
	}
	return out;
}

/// @brief A legacy one-dimensional table, laid into column 11 -- the column
///        `potentialShortcutPadAction` and `updatePadLightsFor` index it at.
constexpr Cells from_column11(const Node* const (&col)[kShortcutRows]) {
	Cells out{};
	for (uint8_t y = 0; y < kShortcutRows; y++) {
		out[cell_index(11, y)] = col[y];
	}
	return out;
}

/// @brief @p base with the name-editor cell swapped for the drum one.
///
/// Legacy does this at lookup time rather than in the table: `potentialShortcutPadAction`
/// rewrites `editNameMenu` to `drumNameEditMenu` for a
/// kit output or a non-audio drum row, and `updatePadLightsFor` does the
/// same on the way back. Baking it into a per-root layer keeps both directions of the lookup pure
/// table reads, and keeps `shortcut_layer` honest about what a root's grid actually holds.
constexpr Cells with_drum_name(Cells base) {
	base[cell_index(11, 5)] = &n::drum_name_edit;
	return base;
}

constexpr Cells kNoCells{};

// clang-format off

/// `paramShortcutsForSounds` (`origin/main:src/deluge/gui/ui/menus.cpp`).
constexpr const Node* kSoundColumns[kShortcutCols][kShortcutRows] = {
    {&n::sample0_repeat   , &n::sample0_reverse     , &n::sample0_time_stretch, &n::sample0_pitch_speed, &n::sample0_recorder     , &n::file0_selector     , &n::sample0_interpolation, &n::sample0_start}, // x=0
    {&n::sample1_repeat   , &n::sample1_reverse     , &n::sample1_time_stretch, &n::sample1_pitch_speed, &n::sample1_recorder     , &n::file1_selector     , &n::sample1_interpolation, &n::sample1_start}, // x=1
    {&n::source0_volume   , &n::source0_transpose   , &n::osc0_type           , &n::osc0_pulse_width   , &n::osc0_phase           , &n::source0_feedback   , &n::source0_wave_index   , &n::noise}, // x=2
    {&n::source1_volume   , &n::source1_transpose   , &n::osc1_type           , &n::osc1_pulse_width   , &n::osc1_phase           , &n::source1_feedback   , &n::source1_wave_index   , &n::osc_sync}, // x=3
    {&n::modulator0_volume, &n::modulator0_transpose, nullptr                 , nullptr                , &n::modulator0_phase_node, &n::modulator0_feedback, nullptr                  , &n::sequence_direction}, // x=4; comingSoonMenu at y=2,3,6
    {&n::modulator1_volume, &n::modulator1_transpose, nullptr                 , nullptr                , &n::modulator1_phase_node, &n::modulator1_feedback, &n::modulator_dest       , &n::stutter_rate}, // x=5; comingSoonMenu at y=2,3
    {&n::master_volume    , &n::master_transpose    , &n::vibrato             , &n::master_pan         , &n::synth_mode           , &n::decimation         , &n::bitcrush             , &n::saturation}, // x=6
    {&n::portamento       , &n::polyphony           , &n::voice_priority      , &n::unison_detune      , &n::unison_count         , &n::comp_threshold     , nullptr                  , &n::wavefold}, // x=7
    {&n::env1_release     , &n::env1_sustain        , &n::env1_decay          , &n::env1_attack        , &n::lpf_morph            , &n::lpf_mode           , &n::lpf_res              , &n::lpf_freq}, // x=8
    {&n::env2_release     , &n::env2_sustain        , &n::env2_decay          , &n::env2_attack        , &n::hpf_morph            , &n::hpf_mode           , &n::hpf_res              , &n::hpf_freq}, // x=9
    {&n::sidechain_release, &n::sidechain_sync      , &n::sidechain_volume    , &n::sidechain_attack   , &n::sidechain_shape      , &n::sidechain_send     , &n::eq_bass              , &n::eq_bass_freq}, // x=10
    {&n::arp_rate         , &n::arp_sync            , &n::arp_gate            , &n::arp_octaves        , &n::arp_preset           , &n::edit_name          , &n::eq_treble            , &n::eq_treble_freq}, // x=11
    {&n::lfo1_rate        , &n::lfo1_sync           , &n::lfo1_type           , &n::mod_fx_type        , &n::mod_fx_offset        , &n::mod_fx_feedback    , &n::mod_fx_depth         , &n::mod_fx_rate}, // x=12
    {&n::lfo2_rate        , &n::lfo2_sync           , &n::lfo2_type           , &n::reverb_amount      , &n::reverb_pan           , &n::reverb_width       , &n::reverb_damping       , &n::reverb_room_size}, // x=13
    {&n::delay_rate       , &n::delay_sync          , &n::delay_type          , &n::delay_amount       , &n::delay_ping_pong      , nullptr                , nullptr                  , nullptr}, // x=14
    {nullptr              , &n::spread_velocity     , &n::randomizer_lock     , &n::note_probability   , nullptr                  , nullptr                , nullptr                  , nullptr}, // x=15
};

/// `paramShortcutsForSoundsSecondLayer` (`origin/main:src/deluge/gui/ui/menus.cpp`).
constexpr const Node* kSoundSecondColumns[kShortcutCols][kShortcutRows] = {
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=0
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=1
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=2
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=3
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=4
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, &n::stutter_direction}, // x=5
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=6
    {nullptr         , &n::voice_count , nullptr       , nullptr        , &n::unison_spread, &n::comp_ratio, nullptr, nullptr}, // x=7
    {&n::env3_release, &n::env3_sustain, &n::env3_decay, &n::env3_attack, nullptr          , nullptr       , nullptr, nullptr}, // x=8
    {&n::env4_release, &n::env4_sustain, &n::env4_decay, &n::env4_attack, nullptr          , nullptr       , nullptr, nullptr}, // x=9
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=10
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=11
    {&n::lfo3_rate   , &n::lfo3_sync   , &n::lfo3_type , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=12
    {&n::lfo4_rate   , &n::lfo4_sync   , &n::lfo4_type , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=13
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=14
    {nullptr         , nullptr         , nullptr       , nullptr        , nullptr          , nullptr       , nullptr, nullptr}, // x=15
};

/// `paramShortcutsForAudioClips` (`origin/main:src/deluge/gui/ui/menus.cpp`).
///
/// `audio_clip_waveform` is `audioClipSampleMarkerEditorMenuEnd`, the only marker item this table holds under
/// `SHORTCUTS_VERSION_3`; the START item is `audio_clip_waveform_start`, in the V1 table alone.
constexpr const Node* kAudioClipColumns[kShortcutCols][kShortcutRows] = {
    {nullptr              , &n::audio_clip_reverse  , nullptr                    , &n::sample0_pitch_speed , nullptr             , &n::file0_selector , &n::audio_clip_interpolation, &n::audio_clip_waveform}, // x=0
    {nullptr              , &n::audio_clip_reverse  , nullptr                    , &n::sample0_pitch_speed , nullptr             , &n::file0_selector , &n::audio_clip_interpolation, &n::audio_clip_waveform}, // x=1
    {nullptr              , &n::audio_clip_transpose, nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                     , nullptr}, // x=2
    {nullptr              , &n::audio_clip_transpose, nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                     , nullptr}, // x=3
    {nullptr              , nullptr                 , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                     , nullptr}, // x=4
    {nullptr              , nullptr                 , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                     , &n::stutter_rate}, // x=5
    {&n::global_level     , &n::audio_clip_transpose, nullptr                    , &n::global_pan          , nullptr             , &n::decimation     , &n::bitcrush                , &n::saturation}, // x=6
    {nullptr              , nullptr                 , &n::voice_priority         , nullptr                 , nullptr             , &n::comp_threshold , nullptr                     , nullptr}, // x=7; comingSoonMenu at y=7
    {nullptr              , nullptr                 , nullptr                    , &n::audio_clip_attack   , &n::global_lpf_morph, &n::lpf_mode       , &n::global_lpf_res          , &n::global_lpf_freq}, // x=8
    {nullptr              , nullptr                 , nullptr                    , &n::audio_clip_attack   , &n::global_hpf_morph, &n::hpf_mode       , &n::global_hpf_res          , &n::global_hpf_freq}, // x=9
    {&n::sidechain_release, &n::sidechain_sync      , &n::global_sidechain_volume, &n::sidechain_attack    , &n::sidechain_shape , nullptr            , &n::eq_bass                 , &n::eq_bass_freq}, // x=10
    {nullptr              , nullptr                 , nullptr                    , nullptr                 , nullptr             , &n::edit_name      , &n::eq_treble               , &n::eq_treble_freq}, // x=11
    {nullptr              , nullptr                 , nullptr                    , &n::mod_fx_type         , &n::mod_fx_offset   , &n::mod_fx_feedback, &n::global_mod_fx_depth     , &n::global_mod_fx_rate}, // x=12
    {nullptr              , nullptr                 , nullptr                    , &n::global_reverb_amount, &n::reverb_pan      , &n::reverb_width   , &n::reverb_damping          , &n::reverb_room_size}, // x=13
    {&n::global_delay_rate, &n::delay_sync          , &n::delay_type             , &n::global_delay_amount , &n::delay_ping_pong , nullptr            , nullptr                     , nullptr}, // x=14
    {nullptr              , nullptr                 , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                     , nullptr}, // x=15
};

/// `paramShortcutsForSongView` (`origin/main:src/deluge/gui/ui/menus.cpp`).
constexpr const Node* kSongColumns[kShortcutCols][kShortcutRows] = {
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=0
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=1
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=2
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=3
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=4
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , &n::stutter_rate}, // x=5
    {&n::global_level     , nullptr       , nullptr       , &n::global_pan          , nullptr             , &n::decimation     , &n::bitcrush           , nullptr}, // x=6
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , &n::comp_threshold , nullptr                , nullptr}, // x=7
    {nullptr              , nullptr       , nullptr       , nullptr                 , &n::global_lpf_morph, &n::lpf_mode       , &n::global_lpf_res     , &n::global_lpf_freq}, // x=8
    {nullptr              , nullptr       , nullptr       , nullptr                 , &n::global_hpf_morph, &n::hpf_mode       , &n::global_hpf_res     , &n::global_hpf_freq}, // x=9
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , &n::eq_bass            , &n::eq_bass_freq}, // x=10
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , &n::eq_treble          , &n::eq_treble_freq}, // x=11
    {nullptr              , nullptr       , nullptr       , &n::mod_fx_type         , &n::mod_fx_offset   , &n::mod_fx_feedback, &n::global_mod_fx_depth, &n::global_mod_fx_rate}, // x=12
    {nullptr              , nullptr       , nullptr       , &n::global_reverb_amount, &n::reverb_pan      , &n::reverb_width   , &n::reverb_damping     , &n::reverb_room_size}, // x=13
    {&n::global_delay_rate, &n::delay_sync, &n::delay_type, &n::global_delay_amount , &n::delay_ping_pong , nullptr            , nullptr                , nullptr}, // x=14
    {nullptr              , nullptr       , nullptr       , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=15
};

/// `paramShortcutsForKitGlobalFX` (`origin/main:src/deluge/gui/ui/menus.cpp`).
constexpr const Node* kKitGlobalFxColumns[kShortcutCols][kShortcutRows] = {
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=0
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=1
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=2
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=3
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=4
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , nullptr            , nullptr                , nullptr}, // x=5
    {&n::global_level     , &n::global_pitch   , nullptr                    , &n::global_pan          , nullptr             , &n::decimation     , &n::bitcrush           , nullptr}, // x=6
    {nullptr              , nullptr            , nullptr                    , nullptr                 , nullptr             , &n::comp_threshold , nullptr                , nullptr}, // x=7
    {nullptr              , nullptr            , nullptr                    , nullptr                 , &n::global_lpf_morph, &n::lpf_mode       , &n::global_lpf_res     , &n::global_lpf_freq}, // x=8
    {nullptr              , nullptr            , nullptr                    , nullptr                 , &n::global_hpf_morph, &n::hpf_mode       , &n::global_hpf_res     , &n::global_hpf_freq}, // x=9
    {&n::sidechain_release, &n::sidechain_sync , &n::global_sidechain_volume, &n::sidechain_attack    , &n::sidechain_shape , nullptr            , &n::eq_bass            , &n::eq_bass_freq}, // x=10
    {&n::arp_rate         , &n::arp_sync       , &n::arp_gate               , &n::arp_octaves         , &n::arp_preset      , &n::edit_name      , &n::eq_treble          , &n::eq_treble_freq}, // x=11
    {nullptr              , nullptr            , nullptr                    , &n::mod_fx_type         , &n::mod_fx_offset   , &n::mod_fx_feedback, &n::global_mod_fx_depth, &n::global_mod_fx_rate}, // x=12
    {nullptr              , nullptr            , nullptr                    , &n::global_reverb_amount, &n::reverb_pan      , &n::reverb_width   , &n::reverb_damping     , &n::reverb_room_size}, // x=13
    {&n::global_delay_rate, &n::delay_sync     , &n::delay_type             , &n::global_delay_amount , &n::delay_ping_pong , nullptr            , nullptr                , nullptr}, // x=14
    {nullptr              , &n::spread_velocity, &n::randomizer_lock        , &n::note_probability    , nullptr             , nullptr            , nullptr                , nullptr}, // x=15
};

/// `midiOrCVParamShortcuts` (`origin/main:src/deluge/gui/ui/menus.cpp`) -- one column, `y = 0..7`.
constexpr const Node* kMidiOrCvColumn[kShortcutRows] = {
    &n::arp_rate_midi, &n::arp_sync, &n::arp_gate_midi, &n::arp_octaves, &n::arp_preset, &n::edit_name, nullptr, nullptr,
};

/// `gateDrumParamShortcuts` (`origin/main:src/deluge/gui/ui/menus.cpp`) -- one column, `y = 0..7`.
constexpr const Node* kGateDrumColumn[kShortcutRows] = {
    &n::arp_rate_midi, &n::arp_sync, &n::arp_gate_midi, &n::arp_rhythm_midi, &n::arp_mode, &n::drum_name_edit, nullptr, nullptr,
};

// clang-format on

constexpr Cells kSoundCells = from_columns(kSoundColumns);
constexpr Cells kSoundSecondCells = from_columns(kSoundSecondColumns);
constexpr Cells kAudioClipCells = from_columns(kAudioClipColumns);
constexpr Cells kSongCells = from_columns(kSongColumns);
constexpr Cells kKitGlobalFxCells = from_columns(kKitGlobalFxColumns);
constexpr Cells kMidiOrCvCells = from_column11(kMidiOrCvColumn);
constexpr Cells kGateDrumCells = from_column11(kGateDrumColumn);

// The two drum variants exist only because of the name-editor swap; if the cell they rewrite ever
// stops being the name editor, the swap is rewriting the wrong pad and this stops the build.
static_assert(kSoundCells[cell_index(11, 5)] == &n::edit_name);
static_assert(kMidiOrCvCells[cell_index(11, 5)] == &n::edit_name);
constexpr Cells kDrumCells = with_drum_name(kSoundCells);
constexpr Cells kMidiDrumCells = with_drum_name(kMidiOrCvCells);

/// @brief @p base with the cell at (@p x, @p y) replaced -- one of `setShortcutsVersion`'s writes.
constexpr Cells with_cell(Cells base, uint8_t x, uint8_t y, const Node* node) {
	base[cell_index(x, y)] = node;
	return base;
}

/// @name The `SHORTCUTS_VERSION_1` layers.
///
/// `SoundEditor::setShortcutsVersion`'s V1 arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), as whole tables
/// rather than as writes into the V3 ones -- see the note on `menu::shortcuts_version`, which
/// also accounts for the six of legacy's ten assignments that produce no difference here.
///
/// The `static_assert`s pin what each write is replacing: if a future edit to the V3 table moves
/// interpolation or the marker editor off these pads, the substitution is landing on the wrong cell
/// and the build stops rather than silently shipping a wrong V1 layout.
/// @{
static_assert(kSoundCells[cell_index(0, 6)] == &n::sample0_interpolation);
static_assert(kSoundCells[cell_index(1, 6)] == &n::sample1_interpolation);
constexpr Cells kSoundV1Cells = with_cell(with_cell(kSoundCells, 0, 6, &n::sample0_end), 1, 6, &n::sample1_end);
constexpr Cells kDrumV1Cells = with_drum_name(kSoundV1Cells);

// `setShortcutsVersion(V1)` assigns `paramShortcutsForAudioClips[0..1][7]` the marker editor's START item and
// `[0..1][6]` its END item.
static_assert(kAudioClipCells[cell_index(0, 7)] == &n::audio_clip_waveform);
static_assert(kAudioClipCells[cell_index(1, 7)] == &n::audio_clip_waveform);
static_assert(kAudioClipCells[cell_index(0, 6)] == &n::audio_clip_interpolation);
static_assert(kAudioClipCells[cell_index(1, 6)] == &n::audio_clip_interpolation);
constexpr Cells kAudioClipV1Cells = with_cell(
    with_cell(with_cell(with_cell(kAudioClipCells, 0, 6, &n::audio_clip_waveform), 1, 6, &n::audio_clip_waveform), 0, 7,
              &n::audio_clip_waveform_start),
    1, 7, &n::audio_clip_waveform_start);
/// @}

/// @brief The four cells the MIDI/CV and non-audio-drum arm resolves that are **not** in any legacy table --
///        `potentialShortcutPadAction`'s own `else if` chain (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
///
/// Legacy spells them inline rather than in a table: `(4, 7)` opens `sequenceDirectionMenu` and
/// `(15, 1..3)` the MIDI/CV randomizer trio, for `editingCVOrMIDIClip() || editingNonAudioDrumRow()`
/// -- i.e. `Root::MidiOrCv`, `Root::MidiDrum` and `Root::GateDrum`.
///
/// **Resolve-only, and that asymmetry is deliberate.** `updatePadLightsFor`'s MIDI/CV and gate-drum arms
/// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) scan column 11 and *nothing else*, so legacy never blinks these
/// four pads even though pressing them navigates. `shortcut_node` therefore consults this overlay; `shortcut_layer` and
/// `shortcut_pos` do not, so the reverse lookup blinks exactly the pads legacy blinks and no more.
///
/// The other two arms of that same `if` stay out, because neither is a table cell: the DX7 pad
/// grid (which `dxParam` answers for itself) and the patching-source column
/// (`x in {14, 15}`, which walks `patchingSourceShortcutPress` up the menu stack).
constexpr Cells kMidiExtraCells = [] {
	Cells out{};
	// Each cell: `SoundEditor::get_basic_shortcut_action` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	out[cell_index(4, 7)] = &n::sequence_direction;
	out[cell_index(15, 1)] = &n::spread_velocity_midi;
	out[cell_index(15, 2)] = &n::randomizer_lock;
	out[cell_index(15, 3)] = &n::note_probability_midi;
	return out;
}();

/// @brief Does a press at (@p x, @p y) reach `paramShortcutsForKitGlobalFX` at all?
///
/// The mirror of `kMidiExtraCells`, and the other half of the same guard asymmetry. The kit global-FX arm is gated
/// `if ((x <= (kDisplayWidth - 2)) || (x == 15 && y ==
/// 1))` (`SoundEditor::get_basic_shortcut_action` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`), so **column 15
/// is admitted only at y == 1** -- legacy can never press the table's own `(15, 2)` and `(15, 3)` cells
/// (`randomizerLockMenu`, `randomizerNoteProbabilityMenu`), even though it transcribes them. The blink side does not
/// share the guard: `SoundEditor::setupShortcutsBlinkFromTable` scans the whole 16x8 table, so those two cells *do*
/// blink when their item is open.
///
/// So this is press-only, exactly as `kMidiExtraCells` is: there the press side sees pads the blink
/// side does not, here the blink side sees cells the press side does not. Both are read by
/// `shortcut_node` and by nothing else, which is what keeps `shortcut_pos` a faithful port of
/// `updatePadLightsFor`.
///
/// The other four roots' guards were checked against their tables and need none: the song arm
/// (`SoundEditor::get_basic_shortcut_action` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`) and the audio-clip
/// arm (the same function's) admit `x <= 14` / `x <= 14` and neither table has a column-15 cell, and the sound arm's
/// guard (`SoundEditor::potentialShortcutPadAction`) admits exactly the cells `paramShortcutsForSounds` fills there.
using PressGateFn = bool (*)(uint8_t x, uint8_t y);

constexpr bool kit_global_fx_press_gate(uint8_t x, uint8_t y) {
	return x <= kShortcutCols - 2 || (x == 15 && y == 1);
}

/// @brief A root's two layers, plus any resolve-only overlay and any press-only gate.
///
/// `second` is `first` for every root without a second legacy table. `resolve_only` is null except
/// on the three roots that carry `kMidiExtraCells`; `press_gate` is null except on
/// `Root::KitGlobalFx`. Both are read by `shortcut_node` alone.
struct Layers {
	const Cells* first;
	const Cells* second;
	const Cells* resolve_only = nullptr;
	PressGateFn press_gate = nullptr;
};

/// @brief Which table each root reads, i.e. legacy's chain of context tests
///        (`SoundEditor::potentialShortcutPadAction` for the jump, `updatePadLightsFor` for the blink) resolved once.
///
/// * `Sound` / `Drum` -- `paramShortcutsForSounds`, the `else` arm; `Drum` is the kit-drum output
///   whose name editor is the drum one. Both carry the second layer.
/// * `MidiOrCv` / `MidiDrum` -- `midiOrCVParamShortcuts`; `MidiDrum` again swaps the name editor.
/// * `GateDrum` -- `gateDrumParamShortcuts` (`potentialShortcutPadAction`'s `editingGateDrumRow()` arm).
/// * `AudioClip` -- `paramShortcutsForAudioClips`.
/// * `Performance` / `Song` -- `paramShortcutsForSongView`, legacy's `!rootUIIsClipMinderScreen()`.
/// * `KitGlobalFx` -- `paramShortcutsForKitGlobalFX` (`setupKitGlobalFXMenu`).
/// * `Settings` -- nothing, per `updatePadLightsFor`'s `!inSettingsMenu()` guard.
/// * `NoteEditor` / `NoteRowEditor` -- nothing either: `padAction`'s own gate (`SoundEditor::padAction` in
///   `origin/main:src/deluge/gui/ui/sound_editor.cpp`) skips `potentialShortcutPadAction` on both, exactly as it does
///   for `Settings`, so neither root's blink or press table is ever consulted.
///
/// The three MIDI/CV-and-drum roots additionally carry `kMidiExtraCells` as a resolve-only overlay.
constexpr Layers kByRootV3[static_cast<size_t>(MenuContext::Root::Count)] = {
    {&kSoundCells, &kSoundSecondCells},                                          // Sound
    {&kDrumCells, &kSoundSecondCells},                                           // Drum
    {&kMidiOrCvCells, &kMidiOrCvCells, &kMidiExtraCells},                        // MidiOrCv
    {&kMidiDrumCells, &kMidiDrumCells, &kMidiExtraCells},                        // MidiDrum
    {&kGateDrumCells, &kGateDrumCells, &kMidiExtraCells},                        // GateDrum
    {&kAudioClipCells, &kAudioClipCells},                                        // AudioClip
    {&kSongCells, &kSongCells},                                                  // Performance
    {&kSongCells, &kSongCells},                                                  // Song
    {&kKitGlobalFxCells, &kKitGlobalFxCells, nullptr, kit_global_fx_press_gate}, // KitGlobalFx
    {&kNoCells, &kNoCells},                                                      // Settings
    {&kNoCells, &kNoCells},                                                      // NoteEditor
    {&kNoCells, &kNoCells},                                                      // NoteRowEditor
};

/// @brief The same table under `SHORTCUTS_VERSION_1`.
///
/// Three roots differ -- the two that read `paramShortcutsForSounds` and the one that reads
/// `paramShortcutsForAudioClips`. The rest are the identical layers, not copies of them.
constexpr Layers kByRootV1[static_cast<size_t>(MenuContext::Root::Count)] = {
    {&kSoundV1Cells, &kSoundSecondCells},                                        // Sound
    {&kDrumV1Cells, &kSoundSecondCells},                                         // Drum
    {&kMidiOrCvCells, &kMidiOrCvCells, &kMidiExtraCells},                        // MidiOrCv
    {&kMidiDrumCells, &kMidiDrumCells, &kMidiExtraCells},                        // MidiDrum
    {&kGateDrumCells, &kGateDrumCells, &kMidiExtraCells},                        // GateDrum
    {&kAudioClipV1Cells, &kAudioClipV1Cells},                                    // AudioClip
    {&kSongCells, &kSongCells},                                                  // Performance
    {&kSongCells, &kSongCells},                                                  // Song
    {&kKitGlobalFxCells, &kKitGlobalFxCells, nullptr, kit_global_fx_press_gate}, // KitGlobalFx
    {&kNoCells, &kNoCells},                                                      // Settings
    {&kNoCells, &kNoCells},                                                      // NoteEditor
    {&kNoCells, &kNoCells},                                                      // NoteRowEditor
};

const Layers& layers_for(MenuContext::Root root, project::ShortcutsVersion version) {
	const auto i = static_cast<size_t>(root);
	const Layers* by_root = version == project::ShortcutsVersion::V1 ? kByRootV1 : kByRootV3;
	return i < static_cast<size_t>(MenuContext::Root::Count)
	           ? by_root[i]
	           : by_root[static_cast<size_t>(MenuContext::Root::Settings)];
}

const Node* cell_of(const Cells& cells, uint8_t x, uint8_t y) {
	if (x >= kShortcutCols || y >= kShortcutRows) {
		return nullptr;
	}
	return cells[cell_index(x, y)];
}

/// @brief The first pad holding @p node, scanned **column-major** -- `x` outer, `y` inner.
///
/// The order is `updatePadLightsFor`'s own (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), not an implementation
/// detail: it decides which pad blinks for a node that occupies more than one cell, and the
/// audio-clip table has five such nodes (the two sample columns, `x = 0` and `x = 1`, are
/// duplicates). Today every one of them differs only in `x`, so both scan orders would agree --
/// matching legacy's order means they still agree if a future table breaks that.
ShortcutPos find_in(const Cells& cells, const Node& node) {
	for (uint8_t x = 0; x < kShortcutCols; x++) {
		for (uint8_t y = 0; y < kShortcutRows; y++) {
			if (cells[cell_index(x, y)] == &node) {
				return ShortcutPos{x, y, true};
			}
		}
	}
	return ShortcutPos{};
}

} // namespace

std::span<const Node* const> shortcut_layer(MenuContext::Root root, project::ShortcutsVersion version,
                                            bool second_layer) {
	const Layers& l = layers_for(root, version);
	return second_layer ? std::span<const Node* const>{*l.second} : std::span<const Node* const>{*l.first};
}

const Node* shortcut_node(MenuContext::Root root, project::ShortcutsVersion version, bool second_layer, uint8_t x,
                          uint8_t y) {
	const Layers& l = layers_for(root, version);
	// First: the arm's own guard on which pads reach the table at all -- a cell the guard excludes
	// is transcribed (and so still blinks) but was never pressable (`kit_global_fx_press_gate`).
	if (l.press_gate != nullptr && !l.press_gate(x, y)) {
		return nullptr;
	}
	if (second_layer) {
		// Legacy's own fallback: the second layer *replaces* the cell only where it has one
		// (`SoundEditor::potentialShortcutPadAction` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`), so a second
		// press of a pad with no second-layer item re-opens the first-layer item rather than nothing.
		if (const Node* second = cell_of(*l.second, x, y); second != nullptr) {
			return second;
		}
	}
	if (const Node* first = cell_of(*l.first, x, y); first != nullptr) {
		return first;
	}
	// Last: the resolve-only cells legacy spells inline rather than in a table (`kMidiExtraCells`).
	// They are disjoint from the table's own column, so the order only decides what happens if that
	// ever stops being true -- and the table has to win, because it is the transcription.
	return l.resolve_only != nullptr ? cell_of(*l.resolve_only, x, y) : nullptr;
}

bool shortcut_coming_soon(MenuContext::Root root, uint8_t x, uint8_t y) {
	switch (root) {
	case MenuContext::Root::Sound:
	case MenuContext::Root::Drum:
		return (x == 4 && (y == 2 || y == 3 || y == 6)) || (x == 5 && (y == 2 || y == 3));
	case MenuContext::Root::AudioClip:
		return x == 7 && y == 7;
	default:
		return false;
	}
}

ShortcutPos shortcut_pos(MenuContext::Root root, project::ShortcutsVersion version, const Node& node) {
	const Layers& l = layers_for(root, version);
	// Second layer first, the order `updatePadLightsFor` scans in -- an item that is in both layers blinks at the pad
	// it is reached from second.
	if (l.second != l.first) {
		if (ShortcutPos pos = find_in(*l.second, node); pos.valid) {
			pos.second_layer = true;
			return pos;
		}
	}
	return find_in(*l.first, node);
}

project::ShortcutsVersion shortcuts_version(const MenuContext& ctx) {
	return bind::read_device<project::ShortcutsVersion>(ctx.ports.device, project::device_path::kShortcutsVersion);
}

} // namespace deluge::ui::scenes::menu
