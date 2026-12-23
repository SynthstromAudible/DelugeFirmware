#include "../menu_item/randomizer/midi_cv/note_probability.h"
#include "gui/l10n/strings.h"
#include "gui/menu_item/active_scales.h"
#include "gui/menu_item/arpeggiator/arp_unpatched_param.h"
#include "gui/menu_item/arpeggiator/chord_type.h"
#include "gui/menu_item/arpeggiator/freeze.h"
#include "gui/menu_item/arpeggiator/include_in_kit_arp.h"
#include "gui/menu_item/arpeggiator/midi_cv/gate.h"
#include "gui/menu_item/arpeggiator/midi_cv/rate.h"
#include "gui/menu_item/arpeggiator/midi_cv/rhythm.h"
#include "gui/menu_item/arpeggiator/midi_cv/sequence_length.h"
#include "gui/menu_item/arpeggiator/mode.h"
#include "gui/menu_item/arpeggiator/mpe_velocity.h"
#include "gui/menu_item/arpeggiator/note_mode.h"
#include "gui/menu_item/arpeggiator/note_mode_for_drums.h"
#include "gui/menu_item/arpeggiator/octave_mode.h"
#include "gui/menu_item/arpeggiator/octaves.h"
#include "gui/menu_item/arpeggiator/preset_mode.h"
#include "gui/menu_item/arpeggiator/rate.h"
#include "gui/menu_item/arpeggiator/rhythm.h"
#include "gui/menu_item/arpeggiator/sequence_length.h"
#include "gui/menu_item/arpeggiator/step_repeat.h"
#include "gui/menu_item/arpeggiator/sync.h"
#include "gui/menu_item/audio_clip/attack.h"
#include "gui/menu_item/audio_clip/audio_source_selector.h"
#include "gui/menu_item/audio_clip/reverse.h"
#include "gui/menu_item/audio_clip/sample_marker_editor.h"
#include "gui/menu_item/audio_clip/set_clip_length_equal_to_sample_length.h"
#include "gui/menu_item/audio_clip/transpose.h"
#include "gui/menu_item/audio_compressor/compressor_params.h"
#include "gui/menu_item/audio_compressor/compressor_values.h"
#include "gui/menu_item/audio_interpolation.h"
#include "gui/menu_item/battery/level.h"
#include "gui/menu_item/bend_range/main.h"
#include "gui/menu_item/bend_range/per_finger.h"
#include "gui/menu_item/colour.h"
#include "gui/menu_item/cpu/render_headroom.h"
#include "gui/menu_item/cpu/voice_usage.h"
#include "gui/menu_item/cv/cv2Mapping.h"
#include "gui/menu_item/cv/selection.h"
#include "gui/menu_item/cv/submenu.h"
#include "gui/menu_item/cv/transpose.h"
#include "gui/menu_item/cv/volts.h"
#include "gui/menu_item/defaults/accessibility_menu_highlighting.h"
#include "gui/menu_item/defaults/bend_range.h"
#include "gui/menu_item/defaults/favourites_layout.h"
#include "gui/menu_item/defaults/grid_default_active_mode.h"
#include "gui/menu_item/defaults/hold_time.h"
#include "gui/menu_item/defaults/keyboard_layout.h"
#include "gui/menu_item/defaults/magnitude.h"
#include "gui/menu_item/defaults/metronome_volume.h"
#include "gui/menu_item/defaults/pad_brightness.h"
#include "gui/menu_item/defaults/patch_cable_polarity.h"
#include "gui/menu_item/defaults/scale.h"
#include "gui/menu_item/defaults/screensaver.h"
#include "gui/menu_item/defaults/session_layout.h"
#include "gui/menu_item/defaults/slice_mode.h"
#include "gui/menu_item/defaults/startup_song_mode.h"
#include "gui/menu_item/defaults/swing_interval.h"
#include "gui/menu_item/defaults/ui/clip_type/default_new_clip_type.h"
#include "gui/menu_item/defaults/velocity.h"
#include "gui/menu_item/delay/amount.h"
#include "gui/menu_item/delay/amount_unpatched.h"
#include "gui/menu_item/delay/analog.h"
#include "gui/menu_item/delay/feedback.h"
#include "gui/menu_item/delay/mode.h"
#include "gui/menu_item/delay/ping_pong.h"
#include "gui/menu_item/delay/sync.h"
#include "gui/menu_item/dx/browse.h"
#include "gui/menu_item/dx/engine_select.h"
#include "gui/menu_item/dx/global_params.h"
#include "gui/menu_item/edit_name.h"
#include "gui/menu_item/encoder_multiplier.h"
#include "gui/menu_item/envelope/envelope_menu.h"
#include "gui/menu_item/envelope/segment.h"
#include "gui/menu_item/envelope/settings.h"
#include "gui/menu_item/eq/eq_menu.h"
#include "gui/menu_item/eq/eq_unpatched_param.h"
#include "gui/menu_item/file_selector.h"
#include "gui/menu_item/filter/filter_container.h"
#include "gui/menu_item/filter/mode.h"
#include "gui/menu_item/filter/param.h"
#include "gui/menu_item/filter_route.h"
#include "gui/menu_item/firmware/version.h"
#include "gui/menu_item/flash/status.h"
#include "gui/menu_item/fx/clipping.h"
#include "gui/menu_item/fx/distortion_mode.h"
#include "gui/menu_item/fx/saturation.h"
#include "gui/menu_item/gate/mode.h"
#include "gui/menu_item/gate/off_time.h"
#include "gui/menu_item/gate/selection.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/horizontal_menu_container.h"
#include "gui/menu_item/horizontal_menu_group.h"
#include "gui/menu_item/integer_range.h"
#include "gui/menu_item/key_range.h"
#include "gui/menu_item/keyboard/layout.h"
#include "gui/menu_item/lfo/sync.h"
#include "gui/menu_item/lfo/type.h"
#include "gui/menu_item/master_transpose.h"
#include "gui/menu_item/menu_item.h"
#include "gui/menu_item/mic_velocity/mic_velocity.h"
#include "gui/menu_item/midi/additional_channels.h"
#include "gui/menu_item/midi/after_touch_to_mono.h"
#include "gui/menu_item/midi/bank.h"
#include "gui/menu_item/midi/command.h"
#include "gui/menu_item/midi/default_velocity_to_level.h"
#include "gui/menu_item/midi/device.h"
#include "gui/menu_item/midi/device_definition/hide_unlabeled.h"
#include "gui/menu_item/midi/device_definition/linked.h"
#include "gui/menu_item/midi/device_definition/submenu.h"
#include "gui/menu_item/midi/device_is_relative.h"
#include "gui/menu_item/midi/device_receive_clock.h"
#include "gui/menu_item/midi/device_send_clock.h"
#include "gui/menu_item/midi/device_send_thru.h"
#include "gui/menu_item/midi/devices.h"
#include "gui/menu_item/midi/follow/follow_channel.h"
#include "gui/menu_item/midi/follow/follow_feedback_automation.h"
#include "gui/menu_item/midi/follow/follow_feedback_channel_type.h"
#include "gui/menu_item/midi/follow/follow_kit_root_note.h"
#include "gui/menu_item/midi/learn_list.h"
#include "gui/menu_item/midi/mpe_to_mono.h"
#include "gui/menu_item/midi/pgm.h"
#include "gui/menu_item/midi/program.h"
#include "gui/menu_item/midi/receive_clock.h"
#include "gui/menu_item/midi/send_clock.h"
#include "gui/menu_item/midi/sound/channel.h"
#include "gui/menu_item/midi/sound/note_for_drum.h"
#include "gui/menu_item/midi/sub.h"
#include "gui/menu_item/midi/takeover.h"
#include "gui/menu_item/midi/transpose.h"
#include "gui/menu_item/mod_fx/depth_patched.h"
#include "gui/menu_item/mod_fx/depth_unpatched.h"
#include "gui/menu_item/mod_fx/feedback.h"
#include "gui/menu_item/mod_fx/offset.h"
#include "gui/menu_item/mod_fx/rate.h"
#include "gui/menu_item/mod_fx/rate_unpatched.h"
#include "gui/menu_item/mod_fx/type.h"
#include "gui/menu_item/modulator/destination.h"
#include "gui/menu_item/modulator/pulse_width.h"
#include "gui/menu_item/modulator/transpose.h"
#include "gui/menu_item/modulator/warp_type.h"
#include "gui/menu_item/monitor/mode.h"
#include "gui/menu_item/mpe/direction_selector.h"
#include "gui/menu_item/note/clipboard.h"
#include "gui/menu_item/note/fill.h"
#include "gui/menu_item/note/iterance_divisor.h"
#include "gui/menu_item/note/iterance_preset.h"
#include "gui/menu_item/note/iterance_step_toggle.h"
#include "gui/menu_item/note/param_locks.h"
#include "gui/menu_item/note/placement.h"
#include "gui/menu_item/note/probability.h"
#include "gui/menu_item/note/velocity.h"
#include "gui/menu_item/note_row/fill.h"
#include "gui/menu_item/note_row/iterance_divisor.h"
#include "gui/menu_item/note_row/iterance_preset.h"
#include "gui/menu_item/note_row/iterance_step_toggle.h"
#include "gui/menu_item/note_row/probability.h"
#include "gui/menu_item/osc/audio_recorder.h"
#include "gui/menu_item/osc/pulse_width.h"
#include "gui/menu_item/osc/retrigger_phase.h"
#include "gui/menu_item/osc/source/feedback.h"
#include "gui/menu_item/osc/source/volume.h"
#include "gui/menu_item/osc/source/wave_index.h"
#include "gui/menu_item/osc/sync.h"
#include "gui/menu_item/osc/type.h"
#include "gui/menu_item/patch_cable_strength/fixed.h"
#include "gui/menu_item/patch_cables.h"
#include "gui/menu_item/patched_param/integer.h"
#include "gui/menu_item/patched_param/integer_non_fm.h"
#include "gui/menu_item/patched_param/pan.h"
#include "gui/menu_item/performance_session_view/editing_mode.h"
#include "gui/menu_item/randomizer/midi_cv/bass_probability.h"
#include "gui/menu_item/randomizer/midi_cv/chord_polyphony.h"
#include "gui/menu_item/randomizer/midi_cv/chord_probability.h"
#include "gui/menu_item/randomizer/midi_cv/glide_probability.h"
#include "gui/menu_item/randomizer/midi_cv/ratchet_amount.h"
#include "gui/menu_item/randomizer/midi_cv/ratchet_probability.h"
#include "gui/menu_item/randomizer/midi_cv/spread_gate.h"
#include "gui/menu_item/randomizer/midi_cv/spread_octave.h"
#include "gui/menu_item/randomizer/midi_cv/spread_velocity.h"
#include "gui/menu_item/randomizer/midi_cv/swap_probability.h"
#include "gui/menu_item/randomizer/randomizer_lock.h"
#include "gui/menu_item/randomizer/randomizer_unpatched_param.h"
#include "gui/menu_item/record/countin.h"
#include "gui/menu_item/record/quantize.h"
#include "gui/menu_item/record/threshold_mode.h"
#include "gui/menu_item/reset_param_values.h"
#include "gui/menu_item/reset_settings/reset.h"
#include "gui/menu_item/reverb/amount.h"
#include "gui/menu_item/reverb/amount_unpatched.h"
#include "gui/menu_item/reverb/damping.h"
#include "gui/menu_item/reverb/hpf.h"
#include "gui/menu_item/reverb/lpf.h"
#include "gui/menu_item/reverb/model.h"
#include "gui/menu_item/reverb/pan.h"
#include "gui/menu_item/reverb/room_size.h"
#include "gui/menu_item/reverb/sidechain/shape.h"
#include "gui/menu_item/reverb/sidechain/volume.h"
#include "gui/menu_item/reverb/width.h"
#include "gui/menu_item/runtime_feature/settings.h"
#include "gui/menu_item/sample/browser_preview/mode.h"
#include "gui/menu_item/sample/end.h"
#include "gui/menu_item/sample/interpolation.h"
#include "gui/menu_item/sample/loop_crossfade.h"
#include "gui/menu_item/sample/pitch_speed.h"
#include "gui/menu_item/sample/repeat.h"
#include "gui/menu_item/sample/reverse.h"
#include "gui/menu_item/sample/round_robin.h"
#include "gui/menu_item/sample/slot_picker.h"
#include "gui/menu_item/sample/start.h"
#include "gui/menu_item/sample/time_stretch.h"
#include "gui/menu_item/sample/transpose.h"
#include "gui/menu_item/sequence/direction.h"
#include "gui/menu_item/shortcuts/version.h"
#include "gui/menu_item/sidechain/attack.h"
#include "gui/menu_item/sidechain/release.h"
#include "gui/menu_item/sidechain/send.h"
#include "gui/menu_item/sidechain/shape.h"
#include "gui/menu_item/sidechain/sync.h"
#include "gui/menu_item/sidechain/volume.h"
#include "gui/menu_item/sidechain/volume_global.h"
#include "gui/menu_item/song/configure_macros.h"
#include "gui/menu_item/song/midi_learn.h"
#include "gui/menu_item/sound_template.h"
#include "gui/menu_item/source/patched_param/modulator_feedback.h"
#include "gui/menu_item/source/patched_param/modulator_level.h"
#include "gui/menu_item/stem_export/start.h"
#include "gui/menu_item/stereo_width.h"
#include "gui/menu_item/stutter/direction.h"
#include "gui/menu_item/stutter/quantized.h"
#include "gui/menu_item/stutter/rate.h"
#include "gui/menu_item/submenu.h"
#include "gui/menu_item/submenu/MPE.h"
#include "gui/menu_item/submenu/actual_source.h"
#include "gui/menu_item/submenu/arp_mpe_submenu.h"
#include "gui/menu_item/submenu/bend.h"
#include "gui/menu_item/submenu/mod_fx.h"
#include "gui/menu_item/submenu/modulator.h"
#include "gui/menu_item/submenu/unison.h"
#include "gui/menu_item/swing/interval.h"
#include "gui/menu_item/synth_mode.h"
#include "gui/menu_item/time_signature.h"
#include "gui/menu_item/toggle.h"
#include "gui/menu_item/track_link.h"
#include "gui/menu_item/trigger/in/ppqn.h"
#include "gui/menu_item/trigger/out/ppqn.h"
#include "gui/menu_item/unison/count.h"
#include "gui/menu_item/unison/detune.h"
#include "gui/menu_item/unison/stereoSpread.h"
#include "gui/menu_item/unpatched_param.h"
#include "gui/menu_item/unpatched_param/pan.h"
#include "gui/menu_item/usb/audio.h"
#include "gui/menu_item/voice/polyphony.h"
#include "gui/menu_item/voice/portamento.h"
#include "gui/menu_item/voice/priority.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/session_view.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "model/settings/runtime_feature_settings.h"
#include "modulation/params/param.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"

using enum l10n::String;
using namespace deluge::modulation;
using namespace deluge;
using namespace gui::menu_item;
using namespace gui;
namespace params = deluge::modulation::params;

#include "gui/menu_item/audio_clip/specific_output_source_selector.h"
#include "gui/menu_item/midi/y_axis_to_cc1.h"

namespace deluge::gui {

// Autogenerated menu structures
#include "gui/menu_item/generate/g_menus.inc"

// Variant slot pickers: the slot step of the oscillator FILE, START, END and TRANSPOSE shortcut pads, on an
// oscillator that uses variants. See sample::SlotPicker.
extern sample::SlotPicker sample0SlotPickerMenu;
extern sample::SlotPicker sample1SlotPickerMenu;
sample::SlotPickerRow sample0SlotPickerRow1{STRING_FOR_VARIANT_SLOT_1, sample0SlotPickerMenu, 0};
sample::SlotPickerRow sample0SlotPickerRow2{STRING_FOR_VARIANT_SLOT_2, sample0SlotPickerMenu, 1};
sample::SlotPickerRow sample0SlotPickerRow3{STRING_FOR_VARIANT_SLOT_3, sample0SlotPickerMenu, 2};
sample::SlotPickerRow sample0SlotPickerRow4{STRING_FOR_VARIANT_SLOT_4, sample0SlotPickerMenu, 3};
std::array<MenuItem*, sample::kNumVariantSlots> sample0SlotPickerRows = {
    &sample0SlotPickerRow1, &sample0SlotPickerRow2, &sample0SlotPickerRow3, &sample0SlotPickerRow4};
sample::SlotPicker sample0SlotPickerMenu{
    STRING_FOR_VARIANT_SLOT_PICKER,
    sample0SlotPickerRows,
    0,
    {&sample0RRFile1, &sample0RRFile2, &sample0RRFile3, &sample0RRFile4},
    {&sample0RRStart1, &sample0RRStart2, &sample0RRStart3, &sample0RRStart4},
    {&sample0RREnd1, &sample0RREnd2, &sample0RREnd3, &sample0RREnd4},
    {&sample0RoundRobinSlot1Menu, &sample0RoundRobinSlot2Menu, &sample0RoundRobinSlot3Menu,
     &sample0RoundRobinSlot4Menu},
    {&sample0RRTranspose1, &sample0RRTranspose2, &sample0RRTranspose3, &sample0RRTranspose4},
};
sample::SlotPickerRow sample1SlotPickerRow1{STRING_FOR_VARIANT_SLOT_1, sample1SlotPickerMenu, 0};
sample::SlotPickerRow sample1SlotPickerRow2{STRING_FOR_VARIANT_SLOT_2, sample1SlotPickerMenu, 1};
sample::SlotPickerRow sample1SlotPickerRow3{STRING_FOR_VARIANT_SLOT_3, sample1SlotPickerMenu, 2};
sample::SlotPickerRow sample1SlotPickerRow4{STRING_FOR_VARIANT_SLOT_4, sample1SlotPickerMenu, 3};
std::array<MenuItem*, sample::kNumVariantSlots> sample1SlotPickerRows = {
    &sample1SlotPickerRow1, &sample1SlotPickerRow2, &sample1SlotPickerRow3, &sample1SlotPickerRow4};
sample::SlotPicker sample1SlotPickerMenu{
    STRING_FOR_VARIANT_SLOT_PICKER,
    sample1SlotPickerRows,
    1,
    {&sample1RRFile1, &sample1RRFile2, &sample1RRFile3, &sample1RRFile4},
    {&sample1RRStart1, &sample1RRStart2, &sample1RRStart3, &sample1RRStart4},
    {&sample1RREnd1, &sample1RREnd2, &sample1RREnd3, &sample1RREnd4},
    {&sample1RoundRobinSlot1Menu, &sample1RoundRobinSlot2Menu, &sample1RoundRobinSlot3Menu,
     &sample1RoundRobinSlot4Menu},
    {&sample1RRTranspose1, &sample1RRTranspose2, &sample1RRTranspose3, &sample1RRTranspose4},
};

sample::SlotPicker* getSlotPickerForShortcut(MenuItem* item, ModControllableAudio* modControllable,
                                             sample::SlotPickerTarget* target) {
	struct Route {
		MenuItem* pad;
		sample::SlotPicker* picker;
		sample::SlotPickerTarget target;
	};
	using enum sample::SlotPickerTarget;
	const Route routes[] = {
	    {&file0SelectorMenu, &sample0SlotPickerMenu, FILE}, {&sample0StartMenu, &sample0SlotPickerMenu, START},
	    {&sample0EndMenu, &sample0SlotPickerMenu, END},     {&source0TransposeMenu, &sample0SlotPickerMenu, TRANSPOSE},
	    {&file1SelectorMenu, &sample1SlotPickerMenu, FILE}, {&sample1StartMenu, &sample1SlotPickerMenu, START},
	    {&sample1EndMenu, &sample1SlotPickerMenu, END},     {&source1TransposeMenu, &sample1SlotPickerMenu, TRANSPOSE},
	};
	if (item == nullptr || modControllable == nullptr) {
		return nullptr;
	}
	// An audio clip shares the FILE pad with the oscillators, but what it hands us is the clip's own
	// ModControllableAudio, not a Sound - and the pickers below cast it to one.
	if (Clip* clip = getCurrentClip(); clip == nullptr || clip->type == ClipType::AUDIO) {
		return nullptr;
	}
	for (const Route& route : routes) {
		if (route.pad != item) {
			continue;
		}
		if (!route.picker->isRelevant(modControllable, route.picker->getSourceId())) {
			return nullptr;
		}
		if (target != nullptr) {
			*target = route.target;
		}
		return route.picker;
	}
	return nullptr;
}

// Arp --------------------------------------------------------------------------------------
arpeggiator::PresetMode arpPresetModeMenu{STRING_FOR_PRESET, STRING_FOR_ARP_PRESET_MENU_TITLE};
// Rate
arpeggiator::Mode arpModeMenu{STRING_FOR_ENABLED, STRING_FOR_ARP_MODE_MENU_TITLE};
arpeggiator::Sync arpSyncMenu{STRING_FOR_SYNC, STRING_FOR_ARP_SYNC_MENU_TITLE};
arpeggiator::Rate arpRateMenu{STRING_FOR_RATE, STRING_FOR_ARP_RATE_MENU_TITLE, params::GLOBAL_ARP_RATE};
arpeggiator::KitRate arpKitRateMenu{STRING_FOR_RATE, STRING_FOR_ARP_RATE_MENU_TITLE, params::UNPATCHED_ARP_RATE};
arpeggiator::midi_cv::Rate arpRateMenuMIDIOrCV{STRING_FOR_RATE, STRING_FOR_ARP_RATE_MENU_TITLE};
// Pattern
arpeggiator::Octaves arpOctavesMenu{STRING_FOR_NUMBER_OF_OCTAVES, STRING_FOR_ARP_OCTAVES_MENU_TITLE};
arpeggiator::OctaveMode arpOctaveModeMenu{STRING_FOR_OCTAVE_MODE, STRING_FOR_ARP_OCTAVE_MODE_MENU_TITLE};
arpeggiator::OctaveModeToNoteMode arpeggiator::arpOctaveModeToNoteModeMenu{STRING_FOR_OCTAVE_MODE,
                                                                           STRING_FOR_ARP_OCTAVE_MODE_MENU_TITLE};
arpeggiator::OctaveModeToNoteModeForDrums arpeggiator::arpOctaveModeToNoteModeMenuForDrums{
    STRING_FOR_OCTAVE_MODE, STRING_FOR_ARP_OCTAVE_MODE_MENU_TITLE};
arpeggiator::NoteMode arpNoteModeMenu{STRING_FOR_NOTE_MODE, STRING_FOR_ARP_NOTE_MODE_MENU_TITLE};
arpeggiator::NoteModeForDrums arpNoteModeMenuForDrums{STRING_FOR_NOTE_MODE, STRING_FOR_ARP_NOTE_MODE_MENU_TITLE};
arpeggiator::NoteModeFromOctaveMode arpeggiator::arpNoteModeFromOctaveModeMenu{STRING_FOR_NOTE_MODE,
                                                                               STRING_FOR_ARP_NOTE_MODE_MENU_TITLE};
arpeggiator::NoteModeFromOctaveModeForDrums arpeggiator::arpNoteModeFromOctaveModeMenuForDrums{
    STRING_FOR_NOTE_MODE, STRING_FOR_ARP_NOTE_MODE_MENU_TITLE};
arpeggiator::ChordType arpChordSimulatorMenuKit{STRING_FOR_CHORD_SIMULATOR, STRING_FOR_ARP_CHORD_SIMULATOR_MENU_TITLE};
arpeggiator::StepRepeat arpStepRepeatMenu{STRING_FOR_STEP_REPEAT, STRING_FOR_ARP_STEP_REPEAT_MENU_TITLE};
// Note and rhythm settings
arpeggiator::ArpUnpatchedParam arpGateMenu{STRING_FOR_GATE, STRING_FOR_ARP_GATE_MENU_TITLE, params::UNPATCHED_ARP_GATE,
                                           RenderingStyle::LENGTH_SLIDER};
arpeggiator::midi_cv::Gate arpGateMenuMIDIOrCV{STRING_FOR_GATE, STRING_FOR_ARP_GATE_MENU_TITLE};
arpeggiator::Rhythm arpRhythmMenu{STRING_FOR_RHYTHM, STRING_FOR_ARP_RHYTHM_MENU_TITLE, params::UNPATCHED_ARP_RHYTHM};
arpeggiator::midi_cv::Rhythm arpRhythmMenuMIDIOrCV{STRING_FOR_RHYTHM, STRING_FOR_ARP_RHYTHM_MENU_TITLE};

arpeggiator::SequenceLength arpSequenceLengthMenu{STRING_FOR_SEQUENCE_LENGTH, STRING_FOR_ARP_SEQUENCE_LENGTH_MENU_TITLE,
                                                  params::UNPATCHED_ARP_SEQUENCE_LENGTH};
arpeggiator::midi_cv::SequenceLength arpSequenceLengthMenuMIDIOrCV{STRING_FOR_SEQUENCE_LENGTH,
                                                                   STRING_FOR_ARP_SEQUENCE_LENGTH_MENU_TITLE};

arpeggiator::IncludeInKitArp arpIncludeInKitArpMenu{STRING_FOR_INCLUDE_IN_KIT_ARP, STRING_FOR_INCLUDE_IN_KIT_ARP};

// Randomizer ---------------------------------
randomizer::RandomizerLock randomizerLockMenu{STRING_FOR_RANDOMIZER_LOCK, STRING_FOR_ARP_RANDOMIZER_LOCK_TITLE};
randomizer::RandomizerUnpatchedParam spreadGateMenu{STRING_FOR_SPREAD_GATE, STRING_FOR_ARP_SPREAD_GATE_MENU_TITLE,
                                                    params::UNPATCHED_ARP_SPREAD_GATE, BAR};
randomizer::midi_cv::SpreadGate spreadGateMenuMIDIOrCV{STRING_FOR_SPREAD_GATE, STRING_FOR_ARP_SPREAD_GATE_MENU_TITLE};
randomizer::RandomizerSoundOnlyUnpatchedParam spreadOctaveMenu{
    STRING_FOR_SPREAD_OCTAVE, STRING_FOR_ARP_SPREAD_OCTAVE_MENU_TITLE, params::UNPATCHED_ARP_SPREAD_OCTAVE, BAR};
randomizer::midi_cv::SpreadOctave spreadOctaveMenuMIDIOrCV{STRING_FOR_SPREAD_OCTAVE,
                                                           STRING_FOR_ARP_SPREAD_OCTAVE_MENU_TITLE};
randomizer::RandomizerUnpatchedParam spreadVelocityMenu{
    STRING_FOR_SPREAD_VELOCITY, STRING_FOR_SPREAD_VELOCITY_MENU_TITLE, params::UNPATCHED_SPREAD_VELOCITY, BAR};
randomizer::midi_cv::SpreadVelocity spreadVelocityMenuMIDIOrCV{STRING_FOR_SPREAD_VELOCITY,
                                                               STRING_FOR_SPREAD_VELOCITY_MENU_TITLE};
randomizer::RandomizerUnpatchedParam ratchetAmountMenu{
    STRING_FOR_NUMBER_OF_RATCHETS, STRING_FOR_ARP_RATCHETS_MENU_TITLE, params::UNPATCHED_ARP_RATCHET_AMOUNT, BAR};
randomizer::midi_cv::RatchetAmount ratchetAmountMenuMIDIOrCV{STRING_FOR_NUMBER_OF_RATCHETS,
                                                             STRING_FOR_ARP_RATCHETS_MENU_TITLE};
randomizer::RandomizerUnpatchedParam ratchetProbabilityMenu{STRING_FOR_RATCHET_PROBABILITY,
                                                            STRING_FOR_ARP_RATCHET_PROBABILITY_MENU_TITLE,
                                                            params::UNPATCHED_ARP_RATCHET_PROBABILITY, PERCENT};
randomizer::midi_cv::RatchetProbability ratchetProbabilityMenuMIDIOrCV{STRING_FOR_RATCHET_PROBABILITY,
                                                                       STRING_FOR_ARP_RATCHET_PROBABILITY_MENU_TITLE};
randomizer::RandomizerNonKitSoundUnpatchedParam chordPolyphonyMenu{
    STRING_FOR_CHORD_POLYPHONY, STRING_FOR_ARP_CHORD_POLYPHONY_MENU_TITLE, params::UNPATCHED_ARP_CHORD_POLYPHONY, BAR};
randomizer::midi_cv::ChordPolyphony chordPolyphonyMenuMIDIOrCV{STRING_FOR_CHORD_POLYPHONY,
                                                               STRING_FOR_ARP_CHORD_POLYPHONY_MENU_TITLE};
randomizer::RandomizerNonKitSoundUnpatchedParam chordProbabilityMenu{STRING_FOR_CHORD_PROBABILITY,
                                                                     STRING_FOR_ARP_CHORD_PROBABILITY_MENU_TITLE,
                                                                     params::UNPATCHED_ARP_CHORD_PROBABILITY, PERCENT};
randomizer::midi_cv::ChordProbability chordProbabilityMenuMIDIOrCV{STRING_FOR_CHORD_PROBABILITY,
                                                                   STRING_FOR_ARP_CHORD_PROBABILITY_MENU_TITLE};
randomizer::RandomizerUnpatchedParam randomizerNoteProbabilityMenu{
    STRING_FOR_NOTE_PROBABILITY, STRING_FOR_NOTE_PROBABILITY_MENU_TITLE, params::UNPATCHED_NOTE_PROBABILITY, PERCENT};
randomizer::midi_cv::NoteProbability randomizerNoteProbabilityMenuMIDIOrCV{STRING_FOR_NOTE_PROBABILITY,
                                                                           STRING_FOR_NOTE_PROBABILITY_MENU_TITLE};
randomizer::RandomizerUnpatchedParam swapProbabilityMenu{STRING_FOR_SWAP_PROBABILITY,
                                                         STRING_FOR_ARP_SWAP_PROBABILITY_MENU_TITLE,
                                                         params::UNPATCHED_ARP_SWAP_PROBABILITY, PERCENT};
randomizer::midi_cv::SwapProbability swapProbabilityMenuMIDIOrCV{STRING_FOR_SWAP_PROBABILITY,
                                                                 STRING_FOR_ARP_SWAP_PROBABILITY_MENU_TITLE};
randomizer::RandomizerUnpatchedParam bassProbabilityMenu{STRING_FOR_BASS_PROBABILITY,
                                                         STRING_FOR_ARP_BASS_PROBABILITY_MENU_TITLE,
                                                         params::UNPATCHED_ARP_BASS_PROBABILITY, PERCENT};
randomizer::midi_cv::BassProbability bassProbabilityMenuMIDIOrCV{STRING_FOR_BASS_PROBABILITY,
                                                                 STRING_FOR_ARP_BASS_PROBABILITY_MENU_TITLE};

randomizer::RandomizerUnpatchedParam glideProbabilityMenu{STRING_FOR_GLIDE_PROBABILITY,
                                                          STRING_FOR_ARP_GLIDE_PROBABILITY_MENU_TITLE,
                                                          params::UNPATCHED_ARP_GLIDE_PROBABILITY, PERCENT};
randomizer::midi_cv::GlideProbability glideProbabilityMenuMIDIOrCV{STRING_FOR_GLIDE_PROBABILITY,
                                                                   STRING_FOR_ARP_GLIDE_PROBABILITY_MENU_TITLE};
randomizer::RandomizerUnpatchedParam reverseProbabilityMenu{STRING_FOR_REVERSE_PROBABILITY,
                                                            STRING_FOR_REVERSE_PROBABILITY_MENU_TITLE,
                                                            params::UNPATCHED_REVERSE_PROBABILITY, PERCENT};

HorizontalMenu randomizerMenu{STRING_FOR_RANDOMIZER,
                              {// Lock
                               &randomizerLockMenu,
                               // Spreads
                               &spreadGateMenu, &spreadGateMenuMIDIOrCV, &spreadOctaveMenu, &spreadOctaveMenuMIDIOrCV,
                               &spreadVelocityMenu, &spreadVelocityMenuMIDIOrCV,
                               // Ratchets: Amount
                               &ratchetAmountMenu, &ratchetAmountMenuMIDIOrCV,
                               // Ratchets: Probability
                               &ratchetProbabilityMenu, &ratchetProbabilityMenuMIDIOrCV,
                               // Chords: Polyphony
                               &chordPolyphonyMenu, &chordPolyphonyMenuMIDIOrCV,
                               // Chords: Probability
                               &chordProbabilityMenu, &chordProbabilityMenuMIDIOrCV,
                               // Note
                               &randomizerNoteProbabilityMenu, &randomizerNoteProbabilityMenuMIDIOrCV,
                               // Swap
                               &swapProbabilityMenu, &swapProbabilityMenuMIDIOrCV,
                               // Bass
                               &bassProbabilityMenu, &bassProbabilityMenuMIDIOrCV,
                               // Glide
                               &glideProbabilityMenu, &glideProbabilityMenuMIDIOrCV,
                               // Reverse
                               &reverseProbabilityMenu}};

// Arp: Freeze
arpeggiator::Freeze arp_freeze_menu{STRING_FOR_FREEZE};

// Arp: Basic
HorizontalMenu arpBasicMenu{
    STRING_FOR_BASIC, STRING_FOR_ARP_BASIC_MENU_TITLE, {&arpPresetModeMenu, &arpGateMenu, &arpSyncMenu, &arpRateMenu}};
HorizontalMenu arpBasicMenuKit{STRING_FOR_BASIC,
                               STRING_FOR_ARP_BASIC_MENU_TITLE,
                               {&arpPresetModeMenu, &arpGateMenu, &arpSyncMenu, &arpKitRateMenu}};
HorizontalMenu arpBasicMenuMIDIOrCV{STRING_FOR_BASIC,
                                    STRING_FOR_ARP_BASIC_MENU_TITLE,
                                    {&arpPresetModeMenu, &arpGateMenuMIDIOrCV, &arpSyncMenu, &arpRateMenuMIDIOrCV}};

// Arp: Pattern
HorizontalMenu arpPatternMenu{STRING_FOR_PATTERN,
                              STRING_FOR_ARP_PATTERN_MENU_TITLE,
                              {// Pattern
                               &arpOctavesMenu, &arpStepRepeatMenu, &arpOctaveModeMenu, &arpNoteModeMenu,
                               &arpNoteModeMenuForDrums, &arpChordSimulatorMenuKit,
                               // Note and rhythm settings
                               &arpRhythmMenu, &arpRhythmMenuMIDIOrCV, &arpSequenceLengthMenu,
                               &arpSequenceLengthMenuMIDIOrCV,
                               // Freeze
                               &arp_freeze_menu}};

HorizontalMenuGroup arpMenuGroup{{&arpBasicMenu, &arpPatternMenu}};
HorizontalMenuGroup arpMenuGroupKit{{&arpBasicMenuKit, &arpPatternMenu}};
HorizontalMenuGroup arpMenuGroupMIDIOrCV{{&arpBasicMenuMIDIOrCV, &arpPatternMenu}};

// Arp: MPE
arpeggiator::ArpMpeVelocity arpMpeVelocityMenu{STRING_FOR_VELOCITY, STRING_FOR_VELOCITY};
submenu::ArpMpeSubmenu arpMpeMenu{STRING_FOR_MPE, {&arpMpeVelocityMenu}};

Submenu arpMenu{
    STRING_FOR_ARPEGGIATOR,
    {
        // Mode
        &arpModeMenu,
        // Basic
        &arpBasicMenu,
        // Pattern
        &arpPatternMenu,
        // MPE
        &arpMpeMenu,
        // Include in kit arp
        &arpIncludeInKitArpMenu,
    },
};

Submenu arpMenuMIDIOrCV{
    STRING_FOR_ARPEGGIATOR,
    {
        // Mode
        &arpModeMenu,
        // Basic
        &arpBasicMenuMIDIOrCV,
        // Pattern
        &arpPatternMenu,
        // MPE
        &arpMpeMenu,
        // Include in kit arp
        &arpIncludeInKitArpMenu,
    },
};

Submenu kitArpMenu{
    STRING_FOR_KIT_ARPEGGIATOR,
    {
        // Mode
        &arpModeMenu,
        // Basic
        &arpBasicMenuKit,
        // Pattern
        &arpPatternMenu,
        // Randomizer
        &randomizerMenu,
    },
};

// Voice menu ----------------------------------------------------------------------------------------------------

voice::PolyphonyType polyphonyMenu{STRING_FOR_POLYPHONY};
voice::VoiceCount voice::polyphonicVoiceCountMenu{STRING_FOR_MAX_VOICES};
voice::ChokeGroup voice::chokeGroupMenu{STRING_FOR_CHOKE_GROUP};
voice::Portamento portaMenu{STRING_FOR_PORTAMENTO};
voice::Priority priorityMenu{STRING_FOR_PRIORITY};

HorizontalMenu voiceMenu{
    STRING_FOR_VOICE,
    {&priorityMenu, &polyphonyMenu, &voice::polyphonicVoiceCountMenu, &voice::chokeGroupMenu, &portaMenu, &unisonMenu},
    HorizontalMenu::Layout::FIXED};
HorizontalMenu voiceMenuWithoutUnison{
    STRING_FOR_VOICE,
    {&priorityMenu, &polyphonyMenu, &voice::polyphonicVoiceCountMenu, &voice::chokeGroupMenu, &portaMenu},
    HorizontalMenu::Layout::FIXED};
HorizontalMenuGroup voiceMenuGroup{{&unisonMenu, &voiceMenuWithoutUnison}};

// Envelope 1-4 menu -----------------------------------------------------------------------------
HorizontalMenuGroup envMenuGroup{{&env1Menu, &env2Menu, &env3Menu, &env4Menu}};

// LFO 1-4 menu -----------------------------------------------------------------------------
HorizontalMenuGroup lfoMenuGroup{{&lfo1Menu, &lfo2Menu, &lfo3Menu, &lfo4Menu}};

// Mod FX ----------------------------------------------------------------------------------
mod_fx::Type modFXTypeMenu{STRING_FOR_TYPE, STRING_FOR_MODFX_TYPE};
mod_fx::Rate modFXRateMenu{STRING_FOR_RATE, STRING_FOR_MODFX_RATE, params::GLOBAL_MOD_FX_RATE};
mod_fx::Feedback modFXFeedbackMenu{STRING_FOR_FEEDBACK, STRING_FOR_MODFX_FEEDBACK, params::UNPATCHED_MOD_FX_FEEDBACK};
mod_fx::Depth_Patched modFXDepthMenu{STRING_FOR_DEPTH, STRING_FOR_MODFX_DEPTH, params::GLOBAL_MOD_FX_DEPTH};
mod_fx::Offset modFXOffsetMenu{STRING_FOR_OFFSET, STRING_FOR_MODFX_OFFSET, params::UNPATCHED_MOD_FX_OFFSET};

submenu::ModFxHorizontalMenu modFXMenu{
    STRING_FOR_MOD_FX,
    {
        &modFXTypeMenu,
        &modFXDepthMenu,
        &modFXRateMenu,
        &modFXFeedbackMenu,
        &modFXOffsetMenu,
    },
};

// EQ -------------------------------------------------------------------------------------
eq::EqUnpatchedParam bassMenu{STRING_FOR_BASS, params::UNPATCHED_BASS};
eq::EqUnpatchedParam trebleMenu{STRING_FOR_TREBLE, params::UNPATCHED_TREBLE};
eq::EqUnpatchedParam bassFreqMenu{STRING_FOR_BASS_FREQUENCY, STRING_FOR_BASS_FREQUENCY_SHORT,
                                  params::UNPATCHED_BASS_FREQ};
eq::EqUnpatchedParam trebleFreqMenu{STRING_FOR_TREBLE_FREQUENCY, STRING_FOR_TREBLE_FREQUENCY_SHORT,
                                    params::UNPATCHED_TREBLE_FREQ};

eq::EqMenu eqMenu{
    STRING_FOR_EQ,
    {
        &bassMenu,
        &trebleMenu,
        &bassFreqMenu,
        &trebleFreqMenu,
    },
};

// Delay ---------------------------------------------------------------------------------
delay::Amount delayFeedbackMenu{STRING_FOR_AMOUNT, STRING_FOR_DELAY_AMOUNT, params::GLOBAL_DELAY_FEEDBACK};
// Shared with the global effectables. delayFeedbackMenu is the amount
delay::Mode delayModeMenu{STRING_FOR_MODE, STRING_FOR_DELAY_MODE};
delay::Feedback delayOwnFeedbackMenu{STRING_FOR_FEEDBACK, STRING_FOR_DELAY_FEEDBACK, params::UNPATCHED_DELAY_FEEDBACK};
patched_param::Integer delayRateMenu{STRING_FOR_RATE, STRING_FOR_DELAY_RATE, params::GLOBAL_DELAY_RATE};
delay::PingPong delayPingPongMenu{STRING_FOR_PINGPONG, STRING_FOR_DELAY_PINGPONG};
delay::Analog delayAnalogMenu{STRING_FOR_TYPE, STRING_FOR_DELAY_TYPE};
delay::Sync delaySyncMenu{STRING_FOR_SYNC, STRING_FOR_DELAY_SYNC};

HorizontalMenu delayMenu{
    STRING_FOR_DELAY,
    {
        &delayFeedbackMenu,
        &delayModeMenu,
        &delayOwnFeedbackMenu,
        &delayPingPongMenu,
        &delaySyncMenu,
        &delayRateMenu,
        &delayAnalogMenu,
    },
};

// Stutter ----------------------------------------------------------------------------------
stutter::StutterDirection stutterDirectionMenu{STRING_FOR_DIRECTION, STRING_FOR_DIRECTION};
stutter::QuantizedStutter stutterQuantizedMenu{STRING_FOR_QUANTIZE, STRING_FOR_QUANTIZE};
stutter::Rate stutterRateMenu{STRING_FOR_RATE, STRING_FOR_STUTTER_RATE};

HorizontalMenu stutterMenu{STRING_FOR_STUTTER,
                           {&stutterRateMenu, &stutterDirectionMenu, &stutterQuantizedMenu},
                           HorizontalMenu::Layout::FIXED};

// Bend Ranges -------------------------------------------------------------------------------

bend_range::Main mainBendRangeMenu{STRING_FOR_NORMAL};
bend_range::PerFinger perFingerBendRangeMenu{STRING_FOR_POLY_FINGER_MPE};

submenu::Bend bendMenu{
    STRING_FOR_BEND_RANGE,
    {
        &mainBendRangeMenu,
        &perFingerBendRangeMenu,
    },
};

// Sidechain-----------------------------------------------------------------------

sidechain::Send sidechainSendMenu{STRING_FOR_SEND_TO_SIDECHAIN, STRING_FOR_SEND_TO_SIDECH_MENU_TITLE};
sidechain::VolumeShortcut sidechainVolumeShortcutMenu{STRING_FOR_VOLUME_DUCKING, params::GLOBAL_VOLUME_POST_REVERB_SEND,
                                                      PatchSource::SIDECHAIN};
sidechain::Sync sidechainSyncMenu{STRING_FOR_SYNC, STRING_FOR_SIDECHAIN_SYNC, false};
sidechain::Attack sidechainAttackMenu{STRING_FOR_ATTACK, STRING_FOR_SIDECH_ATTACK_MENU_TITLE};
sidechain::Release sidechainReleaseMenu{STRING_FOR_RELEASE, STRING_FOR_SIDECH_RELEASE_MENU_TITLE};
sidechain::Shape sidechainShapeMenu{STRING_FOR_SHAPE, STRING_FOR_SIDECH_SHAPE_MENU_TITLE,
                                    params::UNPATCHED_SIDECHAIN_SHAPE};

HorizontalMenu sidechainMenu{STRING_FOR_SIDECHAIN,
                             STRING_FOR_SIDECHAIN,
                             {
                                 &sidechainVolumeShortcutMenu,
                                 &sidechainSyncMenu,
                                 &sidechainShapeMenu,
                                 &sidechainSendMenu,
                                 &sidechainAttackMenu,
                                 &sidechainReleaseMenu,
                             }};

// Reverb sidechain -----------------------------------------------------------------------

reverb::sidechain::Volume reverbSidechainVolumeMenu{STRING_FOR_VOLUME_DUCKING};
sidechain::Sync reverbSidechainSyncMenu{STRING_FOR_SYNC, STRING_FOR_SIDECHAIN_SYNC, true};
sidechain::Attack reverbSidechainAttackMenu{STRING_FOR_ATTACK, STRING_FOR_SIDECH_ATTACK_MENU_TITLE, true};
sidechain::Release reverbSidechainReleaseMenu{STRING_FOR_RELEASE, STRING_FOR_SIDECH_RELEASE_MENU_TITLE, true};
reverb::sidechain::Shape reverbSidechainShapeMenu{STRING_FOR_SHAPE, STRING_FOR_SIDECH_SHAPE_MENU_TITLE};

HorizontalMenu reverbSidechainMenu{STRING_FOR_REVERB_SIDECHAIN,
                                   STRING_FOR_REVERB_SIDECH_MENU_TITLE,
                                   {
                                       &reverbSidechainVolumeMenu,
                                       &reverbSidechainShapeMenu,
                                       &reverbSidechainAttackMenu,
                                       &reverbSidechainReleaseMenu,
                                       &reverbSidechainSyncMenu,
                                   },
                                   HorizontalMenu::FIXED};

// Reverb ----------------------------------------------------------------------------------
reverb::Amount reverbAmountMenu{STRING_FOR_AMOUNT, STRING_FOR_REVERB_AMOUNT, params::GLOBAL_REVERB_AMOUNT};
reverb::RoomSize reverbRoomSizeMenu{STRING_FOR_ROOM_SIZE};
reverb::Damping reverbDampingMenu{STRING_FOR_DAMPING};
reverb::Width reverbWidthMenu{STRING_FOR_WIDTH, STRING_FOR_REVERB_WIDTH};
reverb::Pan reverbPanMenu{STRING_FOR_PAN, STRING_FOR_REVERB_PAN};
reverb::Model reverbModelMenu{STRING_FOR_MODEL};
reverb::HPF reverbHPFMenu{STRING_FOR_HPF};
reverb::LPF reverbLPFMenu{STRING_FOR_LPF};

HorizontalMenu reverbMenu{
    STRING_FOR_REVERB,
    {
        &reverbAmountMenu,
        &reverbRoomSizeMenu,
        &reverbDampingMenu,
        &reverbWidthMenu,
        &reverbModelMenu,
        &reverbPanMenu,
        &reverbHPFMenu,
        &reverbLPFMenu,
        &reverbSidechainMenu,
    },
};
HorizontalMenu reverbMenuWithoutSidechain{
    STRING_FOR_REVERB,
    {&reverbAmountMenu, &reverbRoomSizeMenu, &reverbDampingMenu, &reverbWidthMenu, &reverbModelMenu, &reverbPanMenu,
     &reverbHPFMenu, &reverbLPFMenu},
};
HorizontalMenuGroup reverbMenuGroup{{&reverbMenuWithoutSidechain, &reverbSidechainMenu}};

// Filters ------------------------------------------------------------------------------------
HorizontalMenu routingHorizontal{STRING_FOR_FILTER_ROUTE, {&filterRoutingMenu}};
HorizontalMenuGroup filtersMenuGroup{{&lpfMenu, &hpfMenu, &routingHorizontal}};

// FX ----------------------------------------------------------------------------------------
fx::DistortionModeSelection distortionModeMenu{STRING_FOR_TYPE};
fx::Clipping clippingMenu{STRING_FOR_SATURATION};
fx::Saturation saturationMenu{STRING_FOR_SATURATION, params::UNPATCHED_SATURATION, RenderingStyle::BAR};
UnpatchedParam srrMenu{STRING_FOR_DECIMATION, params::UNPATCHED_SAMPLE_RATE_REDUCTION, RenderingStyle::BAR};
UnpatchedParam bitcrushMenu{STRING_FOR_BITCRUSH, params::UNPATCHED_BITCRUSHING, RenderingStyle::BAR};
patched_param::Integer foldMenu{STRING_FOR_WAVEFOLD, STRING_FOR_WAVEFOLD, params::LOCAL_FOLD, RenderingStyle::BAR};

HorizontalMenu soundDistortionMenu{
    STRING_FOR_DISTORTION,
    {
        &distortionModeMenu,
        &clippingMenu,
        &saturationMenu,
        &bitcrushMenu,
        &srrMenu,
        &foldMenu,
    },
};

// Output MIDI for sound drums --------------------------------------------------------------
midi::sound::OutputMidiChannel outputMidiChannelMenu{STRING_FOR_CHANNEL, STRING_FOR_CHANNEL};
midi::sound::OutputMidiNoteForDrum outputMidiNoteForDrumMenu{STRING_FOR_NOTE, STRING_FOR_NOTE};
Submenu outputMidiSubmenu{STRING_FOR_MIDI, {&outputMidiChannelMenu, &outputMidiNoteForDrumMenu}};

// MIDIInstrument menu ----------------------------------------------------------------------
midi::device_definition::Linked midiDeviceLinkedMenu{
    STRING_FOR_MIDI_DEVICE_DEFINITION_LINKED,
    STRING_FOR_MIDI_DEVICE_DEFINITION_LINKED,
};
midi::device_definition::HideUnlabeled hideUnlabeledCCMenu{
    STRING_FOR_MIDI_DEVICE_DEFINITION_HIDE,
    STRING_FOR_MIDI_DEVICE_DEFINITION_HIDE,
};

midi::device_definition::DeviceDefinitionSubmenu midiDeviceDefinitionMenu{
    STRING_FOR_MIDI_DEVICE_DEFINITION,
    {
        &midiDeviceLinkedMenu,
        &hideUnlabeledCCMenu,
    },
};

midi::AdditionalChannelsAllToggle additionalChannelsAllMenu{STRING_FOR_ADDITIONAL_CHANNELS_ALL,
                                                            STRING_FOR_ADDITIONAL_CHANNELS_ALL};
midi::AdditionalChannelToggle additionalChannel1Menu{STRING_FOR_CHANNEL, 0};
midi::AdditionalChannelToggle additionalChannel2Menu{STRING_FOR_CHANNEL, 1};
midi::AdditionalChannelToggle additionalChannel3Menu{STRING_FOR_CHANNEL, 2};
midi::AdditionalChannelToggle additionalChannel4Menu{STRING_FOR_CHANNEL, 3};
midi::AdditionalChannelToggle additionalChannel5Menu{STRING_FOR_CHANNEL, 4};
midi::AdditionalChannelToggle additionalChannel6Menu{STRING_FOR_CHANNEL, 5};
midi::AdditionalChannelToggle additionalChannel7Menu{STRING_FOR_CHANNEL, 6};
midi::AdditionalChannelToggle additionalChannel8Menu{STRING_FOR_CHANNEL, 7};
midi::AdditionalChannelToggle additionalChannel9Menu{STRING_FOR_CHANNEL, 8};
midi::AdditionalChannelToggle additionalChannel10Menu{STRING_FOR_CHANNEL, 9};
midi::AdditionalChannelToggle additionalChannel11Menu{STRING_FOR_CHANNEL, 10};
midi::AdditionalChannelToggle additionalChannel12Menu{STRING_FOR_CHANNEL, 11};
midi::AdditionalChannelToggle additionalChannel13Menu{STRING_FOR_CHANNEL, 12};
midi::AdditionalChannelToggle additionalChannel14Menu{STRING_FOR_CHANNEL, 13};
midi::AdditionalChannelToggle additionalChannel15Menu{STRING_FOR_CHANNEL, 14};
midi::AdditionalChannelToggle additionalChannel16Menu{STRING_FOR_CHANNEL, 15};

midi::AdditionalChannelsSubmenu midiAdditionalChannelsMenu{
    STRING_FOR_ADDITIONAL_CHANNEL,
    STRING_FOR_ADDITIONAL_CHANNEL_MENU_TITLE,
    {
        &additionalChannelsAllMenu,
        &additionalChannel1Menu,
        &additionalChannel2Menu,
        &additionalChannel3Menu,
        &additionalChannel4Menu,
        &additionalChannel5Menu,
        &additionalChannel6Menu,
        &additionalChannel7Menu,
        &additionalChannel8Menu,
        &additionalChannel9Menu,
        &additionalChannel10Menu,
        &additionalChannel11Menu,
        &additionalChannel12Menu,
        &additionalChannel13Menu,
        &additionalChannel14Menu,
        &additionalChannel15Menu,
        &additionalChannel16Menu,
    },
};

midi::Bank midiBankMenu{STRING_FOR_BANK, STRING_FOR_MIDI_BANK};
midi::Sub midiSubMenu{STRING_FOR_SUB_BANK_SHORT, STRING_FOR_MIDI_SUB_BANK};
midi::PGM midiPGMMenu{STRING_FOR_PGM, STRING_FOR_MIDI_PGM_NUMB_MENU_TITLE};
midi::MPEYToModWheel mpeyToModWheelMenu{STRING_FOR_Y_AXIS_CONVERSION, STRING_FOR_Y_AXIS_CONVERSION};
cv::DualCVSelection cv2SourceMenu{STRING_FOR_CV2_SOURCE};
midi::AftertouchToMono midiAftertouchCollapseMenu{STRING_FOR_PATCH_SOURCE_AFTERTOUCH,
                                                  STRING_FOR_PATCH_SOURCE_AFTERTOUCH};
midi::MPEToMono midiMPECollapseMenu{STRING_FOR_MPE, STRING_FOR_MPE};
submenu::PolyMonoConversion midiMPEMenu{STRING_FOR_MPE_MONO, {&midiAftertouchCollapseMenu, &midiMPECollapseMenu}};
// Clip-level stuff --------------------------------------------------------------------------

sequence::Direction sequenceDirectionMenu{STRING_FOR_PLAY_DIRECTION};
// The clip's time signature: the song's, its section's, or its own (gui/menu_item/time_signature.h).
Submenu timeSignatureMenu{
    STRING_FOR_TIME_SIGNATURE,
    {&time_signature::followsMenu, &time_signature::beatsMenu, &time_signature::unitMenu},
};
// The song's time signature, which sections and clips without their own follow.
Submenu songTimeSignatureMenu{
    STRING_FOR_TIME_SIGNATURE,
    {&time_signature::songBeatsMenu, &time_signature::songUnitMenu},
};

// Global FX Menu

// Volume
UnpatchedParam globalLevelMenu{STRING_FOR_VOLUME_LEVEL, params::UNPATCHED_VOLUME, BAR};

// Pitch
UnpatchedParam globalPitchMenu{STRING_FOR_PITCH, params::UNPATCHED_PITCH_ADJUST};

// Pan
unpatched_param::Pan globalPanMenu{STRING_FOR_PAN, params::UNPATCHED_PAN};

// Stereo width, of whichever sound, kit, audio clip or song is being edited
StereoWidth stereoWidthMenu{STRING_FOR_WIDTH, STRING_FOR_STEREO_WIDTH};

HorizontalMenu songMasterMenu{
    STRING_FOR_MASTER,
    {
        &globalLevelMenu,
        &globalPanMenu,
        &stereoWidthMenu,
    },
};

HorizontalMenu kitClipMasterMenu{
    STRING_FOR_MASTER,
    {
        &globalLevelMenu,
        &globalPanMenu,
        &stereoWidthMenu,
        &globalPitchMenu,
    },
};

// LPF Menu
filter::UnpatchedFilterParam globalLPFFreqMenu{STRING_FOR_FREQUENCY, STRING_FOR_LPF_FREQUENCY,
                                               params::UNPATCHED_LPF_FREQ, filter::FilterSlot::LPF,
                                               filter::FilterParamType::FREQUENCY};
filter::UnpatchedFilterParam globalLPFResMenu{STRING_FOR_RESONANCE, STRING_FOR_LPF_RESONANCE, params::UNPATCHED_LPF_RES,
                                              filter::FilterSlot::LPF, filter::FilterParamType::RESONANCE};
filter::UnpatchedFilterParam globalLPFMorphMenu{STRING_FOR_MORPH, STRING_FOR_LPF_MORPH, params::UNPATCHED_LPF_MORPH,
                                                filter::FilterSlot::LPF, filter::FilterParamType::MORPH};
HorizontalMenu globalLPFMenu{STRING_FOR_LPF,
                             {&lpfModeMenu, &globalLPFFreqMenu, &globalLPFResMenu, &globalLPFMorphMenu}};

// HPF Menu
filter::UnpatchedFilterParam globalHPFFreqMenu{STRING_FOR_FREQUENCY, STRING_FOR_HPF_FREQUENCY,
                                               params::UNPATCHED_HPF_FREQ, filter::FilterSlot::HPF,
                                               filter::FilterParamType::FREQUENCY};
filter::UnpatchedFilterParam globalHPFResMenu{STRING_FOR_RESONANCE, STRING_FOR_HPF_RESONANCE, params::UNPATCHED_HPF_RES,
                                              filter::FilterSlot::HPF, filter::FilterParamType::RESONANCE};
filter::UnpatchedFilterParam globalHPFMorphMenu{STRING_FOR_MORPH, STRING_FOR_HPF_MORPH, params::UNPATCHED_HPF_MORPH,
                                                filter::FilterSlot::HPF, filter::FilterParamType::MORPH};

HorizontalMenu globalHPFMenu{STRING_FOR_HPF,
                             {&hpfModeMenu, &globalHPFFreqMenu, &globalHPFResMenu, &globalHPFMorphMenu}};

Submenu globalFiltersMenu{
    STRING_FOR_FILTERS,
    {
        &globalLPFMenu,
        &globalHPFMenu,
        &filterRoutingMenu,
    },
};

HorizontalMenuGroup globalFiltersMenuGroup{{&globalLPFMenu, &globalHPFMenu, &routingHorizontal}};

// EQ Menu

eq::EqMenu globalEQMenu{
    STRING_FOR_EQ,
    {
        &bassMenu,
        &trebleMenu,
        &bassFreqMenu,
        &trebleFreqMenu,
    },
};

// Delay Menu
delay::Amount_Unpatched globalDelayFeedbackMenu{STRING_FOR_AMOUNT, STRING_FOR_DELAY_AMOUNT,
                                                params::UNPATCHED_DELAY_AMOUNT};
UnpatchedParam globalDelayRateMenu{STRING_FOR_RATE, STRING_FOR_DELAY_RATE, params::UNPATCHED_DELAY_RATE};

HorizontalMenu globalDelayMenu{
    STRING_FOR_DELAY,
    {
        &globalDelayFeedbackMenu,
        &delayModeMenu,
        &delayOwnFeedbackMenu,
        &delayPingPongMenu,
        &delaySyncMenu,
        &globalDelayRateMenu,
        &delayAnalogMenu,
    },
};

// Reverb Menu

reverb::Amount_Unpatched globalReverbSendAmountMenu{
    STRING_FOR_AMOUNT,
    STRING_FOR_REVERB_AMOUNT,
    params::UNPATCHED_REVERB_SEND_AMOUNT,
};

HorizontalMenu globalReverbMenu{
    STRING_FOR_REVERB,
    {
        &globalReverbSendAmountMenu,
        &reverbRoomSizeMenu,
        &reverbDampingMenu,
        &reverbWidthMenu,
        &reverbModelMenu,
        &reverbPanMenu,
        &reverbHPFMenu,
        &reverbLPFMenu,
        &reverbSidechainMenu,
    },
};

HorizontalMenu globalReverbMenuWithoutSidechain{
    STRING_FOR_REVERB,
    {
        &globalReverbSendAmountMenu,
        &reverbRoomSizeMenu,
        &reverbDampingMenu,
        &reverbWidthMenu,
        &reverbModelMenu,
        &reverbPanMenu,
        &reverbHPFMenu,
        &reverbLPFMenu,
    },
};
HorizontalMenuGroup globalReverbMenuGroup{{&globalReverbMenuWithoutSidechain, &reverbSidechainMenu}};

// Mod FX Menu

mod_fx::Depth_Unpatched globalModFXDepthMenu{STRING_FOR_DEPTH, STRING_FOR_MOD_FX_DEPTH, params::UNPATCHED_MOD_FX_DEPTH};
mod_fx::Rate_Unpatched globalModFXRateMenu{STRING_FOR_RATE, STRING_FOR_MOD_FX_RATE, params::UNPATCHED_MOD_FX_RATE};

submenu::ModFxHorizontalMenu globalModFXMenu{
    STRING_FOR_MOD_FX,
    {
        &modFXTypeMenu,
        &globalModFXDepthMenu,
        &globalModFXRateMenu,
        &modFXFeedbackMenu,
        &modFXOffsetMenu,
    },
};

HorizontalMenu globalDistortionMenu{
    STRING_FOR_DISTORTION,
    {
        &distortionModeMenu,
        &srrMenu,
        &bitcrushMenu,
    },
};

Submenu globalFXMenu{
    STRING_FOR_FX,
    {
        &globalEQMenu,
        &globalDelayMenu,
        &globalReverbMenu,
        &stutterMenu,
        &globalModFXMenu,
        &globalDistortionMenu,
    },
};

// Sidechain menu
sidechain::GlobalVolume globalSidechainVolumeMenu{STRING_FOR_VOLUME_DUCKING, params::UNPATCHED_SIDECHAIN_VOLUME};

HorizontalMenu globalSidechainMenu{
    STRING_FOR_SIDECHAIN,
    {
        &globalSidechainVolumeMenu,
        &sidechainSyncMenu,
        &sidechainShapeMenu,
        &sidechainAttackMenu,
        &sidechainReleaseMenu,
    },
};

// AudioClip stuff ---------------------------------------------------------------------------

menu_item::EditName nameEditMenu{STRING_FOR_RENAME_CLIP, menu_item::EditName::Target::CLIP};
menu_item::EditName drumNameEditMenu{STRING_FOR_RENAME_DRUM, menu_item::EditName::Target::DRUM};
menu_item::EditName audioOutputNameEditMenu{STRING_FOR_EDIT_TRACK_NAME, menu_item::EditName::Target::AUDIO_OUTPUT};
menu_item::EditName audioClipNameEditMenu{STRING_FOR_EDIT_CLIP_NAME, menu_item::EditName::Target::CLIP};

audio_clip::SetClipLengthEqualToSampleLength setClipLengthMenu{STRING_FOR_SET_CLIP_LENGTH_EQUAL_TO_SAMPLE_LENGTH};

Submenu editNameMenu{
    STRING_FOR_EDIT_NAME,
    {
        &audioOutputNameEditMenu,
        &audioClipNameEditMenu,
    },
};

menu_item::TrackLink track_link_menu{STRING_FOR_TRACK_LINK};
menu_item::ResetParamValues reset_param_values_menu{STRING_FOR_RESET_PARAM_VALUES};

Submenu audioClipActionsMenu{
    STRING_FOR_ACTIONS,
    {
        &editNameMenu,
        &reset_param_values_menu,
        &track_link_menu,
        &setClipLengthMenu,
    },
};

audio_clip::AudioSourceSelector audioSourceSelectorMenu{STRING_FOR_AUDIO_SOURCE};
audio_clip::SpecificSourceOutputSelector specificOutputSelectorMenu{STRING_FOR_TRACK};
audio_clip::Transpose audioClipTransposeMenu{STRING_FOR_TRANSPOSE};

HorizontalMenu audioClipMasterMenu{
    STRING_FOR_MASTER,
    {&globalLevelMenu, &globalPanMenu, &stereoWidthMenu},
};

HorizontalMenu audioClipDistortionMenu{
    STRING_FOR_DISTORTION,
    {
        &distortionModeMenu,
        &clippingMenu,
        &saturationMenu,
        &bitcrushMenu,
        &srrMenu,
    },
};

Submenu audioClipFXMenu{
    STRING_FOR_FX,
    {
        &eqMenu,
        &globalDelayMenu,
        &globalReverbMenu,
        &stutterMenu,
        &globalModFXMenu,
        &audioClipDistortionMenu,
    },
};

// Sample Menu
audio_clip::Reverse audioClipReverseMenu{STRING_FOR_REVERSE};
audio_clip::SampleMarkerEditor audioClipSampleMarkerEditorMenuStart{EMPTY_STRING, MarkerType::START};
audio_clip::SampleMarkerEditor audioClipSampleMarkerEditorMenuEnd{STRING_FOR_WAVEFORM, MarkerType::END};
AudioInterpolation audioClipInterpolationMenu{STRING_FOR_INTERPOLATION, STRING_FOR_AUDIO_INTERPOLATION};

HorizontalMenu audioClipSampleMenu{
    STRING_FOR_SAMPLE,
    {
        &file0SelectorMenu,
        &audioClipTransposeMenu,
        &audioClipReverseMenu,
        &sample0PitchSpeedMenu,
        &audioClipSampleMarkerEditorMenuEnd,
        &audioClipInterpolationMenu,
    },
};

audio_clip::Attack audioClipAttackMenu{STRING_FOR_ATTACK};

const MenuItem* midiOrCVParamShortcuts[kDisplayHeight] = {
    &arpRateMenuMIDIOrCV,
    &arpSyncMenu,
    &arpGateMenuMIDIOrCV,
    &arpOctavesMenu,
    &arpPresetModeMenu,
    &editNameMenu,
    nullptr,
    nullptr,
};

const MenuItem* gateDrumParamShortcuts[kDisplayHeight] = {
    &arpRateMenuMIDIOrCV,
    &arpSyncMenu,
    &arpGateMenuMIDIOrCV,
    &arpRhythmMenuMIDIOrCV,
    &arpModeMenu,
    &drumNameEditMenu,
    nullptr,
    nullptr,
};

// Gate stuff
gate::Mode gateModeMenu;
gate::OffTime gateOffTimeMenu{EMPTY_STRING, STRING_FOR_MINIMUM_OFF_TIME};

// Root menu

// CV Menu
cv::Volts cvVoltsMenu{STRING_FOR_VOLTS_PER_OCTAVE, STRING_FOR_CV_V_PER_OCTAVE_MENU_TITLE};
cv::Transpose cvTransposeMenu{STRING_FOR_TRANSPOSE, STRING_FOR_CV_TRANSPOSE_MENU_TITLE};

cv::Submenu cvSubmenu{STRING_FOR_CV_OUTPUT_N, {&cvVoltsMenu, &cvTransposeMenu}};

cv::Selection cvSelectionMenu{STRING_FOR_CV, STRING_FOR_CV_OUTPUTS};
gate::Selection gateSelectionMenu{STRING_FOR_GATE, STRING_FOR_GATE_OUTPUTS};

swing::Interval swingIntervalMenu{STRING_FOR_SWING_INTERVAL};

EncoderMultiplier gold_multiplier_menu{STRING_FOR_GOLD_MULTIPLIER, FlashStorage::gold_encoder_multiplier,
                                       FlashStorage::kMaxGoldEncoderMultiplier};
EncoderMultiplier black_multiplier_menu{STRING_FOR_BLACK_MULTIPLIER, FlashStorage::black_encoder_multiplier,
                                        FlashStorage::kMaxBlackEncoderMultiplier};
Submenu acceleration_submenu{STRING_FOR_ACCELERATION, {&gold_multiplier_menu, &black_multiplier_menu}};
Submenu encoders_submenu{STRING_FOR_ENCODERS, {&acceleration_submenu}};

// Pads menu
shortcuts::Version shortcutsVersionMenu{STRING_FOR_SHORTCUTS_VERSION, STRING_FOR_SHORTCUTS_VER_MENU_TITLE};
menu_item::keyboard::Layout keyboardLayoutMenu{STRING_FOR_KEYBOARD_FOR_TEXT, STRING_FOR_KEY_LAYOUT};

// Colours submenu
Submenu coloursSubmenu{
    STRING_FOR_COLOURS,
    {
        &activeColourMenu,
        &stoppedColourMenu,
        &mutedColourMenu,
        &soloColourMenu,
        &fillColourMenu,
        &onceColourMenu,
    },
};

// Mic velocity
menu_item::mic_velocity::Calibrate micVelocityCalibrateMenu{STRING_FOR_CALIBRATE};
menu_item::mic_velocity::CalibrateSpeakers micVelocitySpeakersMenu{STRING_FOR_CALIBRATE_SPEAKERS};
menu_item::mic_velocity::Enabled micVelocityEnabledMenu{STRING_FOR_ENABLED, STRING_FOR_MIC_VELOCITY};
menu_item::mic_velocity::MinVelocity micVelocityMinMenu{STRING_FOR_MIN_VELOCITY};
menu_item::mic_velocity::MaxVelocity micVelocityMaxMenu{STRING_FOR_MAX_VELOCITY};
menu_item::mic_velocity::Curve micVelocityCurveMenu{STRING_FOR_CURVE};
Submenu micVelocitySubmenu{
    STRING_FOR_MIC_VELOCITY,
    {
        &micVelocityCalibrateMenu,
        &micVelocitySpeakersMenu,
        &micVelocityEnabledMenu,
        &micVelocityMinMenu,
        &micVelocityMaxMenu,
        &micVelocityCurveMenu,
    },
};

Submenu padsSubmenu{
    STRING_FOR_PADS,
    {
        &shortcutsVersionMenu,
        &keyboardLayoutMenu,
        &coloursSubmenu,
        &micVelocitySubmenu,
    },
};

// Record submenu
record::Quantize recordQuantizeMenu{STRING_FOR_QUANTIZATION};
ToggleBool recordMarginsMenu{STRING_FOR_LOOP_MARGINS, STRING_FOR_LOOP_MARGINS, FlashStorage::audioClipRecordMargins};
record::CountIn recordCountInMenu{STRING_FOR_COUNT_IN, STRING_FOR_REC_COUNT_IN};
monitor::Mode monitorModeMenu{STRING_FOR_SAMPLING_MONITORING, STRING_FOR_MONITORING};

record::ThresholdMode defaultThresholdRecordingModeMenu{STRING_FOR_MODE, record::ThresholdMode::DEFAULT};

Submenu defaultThresholdRecordingSubmenu{
    STRING_FOR_THRESHOLD_RECORDING,
    {
        &defaultThresholdRecordingModeMenu,
    },
};

Submenu recordSubmenu{
    STRING_FOR_RECORDING,
    {
        &recordCountInMenu,
        &recordQuantizeMenu,
        &recordMarginsMenu,
        &monitorModeMenu,
        &defaultThresholdRecordingSubmenu,
    },
};

sample::browser_preview::Mode sampleBrowserPreviewModeMenu{STRING_FOR_SAMPLE_PREVIEW};

flash::Status flashStatusMenu{STRING_FOR_PLAY_CURSOR};
usb::Audio usbAudioEnabledMenu{STRING_FOR_MODE, STRING_FOR_USB_AUDIO};
// Per track, in the synth, kit and audio clip menus. Only shown while multitrack USB audio is on
usb::TrackBus usbTrackBusMenu{STRING_FOR_USB_BUS};
usb::DirectMonitoring usbAudioInputMenu{STRING_FOR_USB_SMART_MONITORING, STRING_FOR_USB_INPUT};
usb::OutputSource usbAudioOutputMenu{STRING_FOR_OUTPUT, STRING_FOR_USB_OUTPUT};
// In the song menu
usb::ReverbSend reverbSendUSBMenu{STRING_FOR_REVERB_SEND_ROUTING};
Submenu usbAudioMenu{
    STRING_FOR_USB_AUDIO,
    {
        &usbAudioEnabledMenu,
        &usbAudioInputMenu,
        &usbAudioOutputMenu,
    },
};

firmware::Version firmwareVersionMenu{STRING_FOR_FIRMWARE_VERSION, STRING_FOR_FIRMWARE_VER_MENU_TITLE};

battery::Level batteryLevelMenu{STRING_FOR_BATTERY_LEVEL, STRING_FOR_BATTERY_LEVEL_MENU_TITLE};
cpu::VoiceUsage voiceUsageMenu{STRING_FOR_VOICE_USAGE, STRING_FOR_VOICE_USAGE};
cpu::RenderHeadroom renderHeadroomMenu{STRING_FOR_RENDER_HEADROOM, STRING_FOR_RENDER_HEADROOM};

runtime_feature::Settings runtimeFeatureSettingsMenu{STRING_FOR_COMMUNITY_FTS, STRING_FOR_COMMUNITY_FTS_MENU_TITLE};

// CV menu

// MIDI
// MIDI thru
ToggleBool midiThruMenu{STRING_FOR_MIDI_THRU, STRING_FOR_MIDI_THRU, midiEngine.midiThru};

// MIDI Takeover
midi::Takeover midiTakeoverMenu{STRING_FOR_TAKEOVER};

// MIDI Follow
midi::FollowChannel midiFollowChannelAMenu{STRING_FOR_FOLLOW_CHANNEL_A, STRING_FOR_FOLLOW_CHANNEL_A,
                                           MIDIFollowChannelType::A};
midi::FollowChannel midiFollowChannelBMenu{STRING_FOR_FOLLOW_CHANNEL_B, STRING_FOR_FOLLOW_CHANNEL_B,
                                           MIDIFollowChannelType::B};
midi::FollowChannel midiFollowChannelCMenu{STRING_FOR_FOLLOW_CHANNEL_C, STRING_FOR_FOLLOW_CHANNEL_C,
                                           MIDIFollowChannelType::C};
midi::FollowChannelTrack midiFollowChannelTrack1Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track1, 1};
midi::FollowChannelTrack midiFollowChannelTrack2Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track2, 2};
midi::FollowChannelTrack midiFollowChannelTrack3Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track3, 3};
midi::FollowChannelTrack midiFollowChannelTrack4Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track4, 4};
midi::FollowChannelTrack midiFollowChannelTrack5Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track5, 5};
midi::FollowChannelTrack midiFollowChannelTrack6Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track6, 6};
midi::FollowChannelTrack midiFollowChannelTrack7Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track7, 7};
midi::FollowChannelTrack midiFollowChannelTrack8Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track8, 8};
midi::FollowChannelTrack midiFollowChannelTrack9Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                     MIDIFollowChannelType::Track9, 9};
midi::FollowChannelTrack midiFollowChannelTrack10Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track10, 10};
midi::FollowChannelTrack midiFollowChannelTrack11Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track11, 11};
midi::FollowChannelTrack midiFollowChannelTrack12Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track12, 12};
midi::FollowChannelTrack midiFollowChannelTrack13Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track13, 13};
midi::FollowChannelTrack midiFollowChannelTrack14Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track14, 14};
midi::FollowChannelTrack midiFollowChannelTrack15Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track15, 15};
midi::FollowChannelTrack midiFollowChannelTrack16Menu{STRING_FOR_FOLLOW_CHANNEL_TRACK, STRING_FOR_FOLLOW_CHANNEL_TRACK,
                                                      MIDIFollowChannelType::Track16, 16};
midi::FollowKitRootNote midiFollowKitRootNoteMenu{STRING_FOR_FOLLOW_KIT_ROOT_NOTE};
ToggleBool midiFollowDisplayParamMenu{STRING_FOR_FOLLOW_DISPLAY_PARAM, STRING_FOR_FOLLOW_DISPLAY_PARAM,
                                      midiEngine.midiFollowDisplayParam};
midi::FollowFeedbackChannelType midiFollowFeedbackChannelMenu{STRING_FOR_CHANNEL};
midi::FollowFeedbackAutomation midiFollowFeedbackAutomationMenu{STRING_FOR_FOLLOW_FEEDBACK_AUTOMATION};
ToggleBool midiFollowFeedbackFilterMenu{STRING_FOR_FOLLOW_FEEDBACK_FILTER, STRING_FOR_FOLLOW_FEEDBACK_FILTER,
                                        midiEngine.midiFollowFeedbackFilter};

Submenu midiFollowChannelSubmenu{
    STRING_FOR_CHANNEL,
    STRING_FOR_CHANNEL,
    {
        &midiFollowChannelAMenu,       &midiFollowChannelBMenu,       &midiFollowChannelCMenu,
        &midiFollowChannelTrack1Menu,  &midiFollowChannelTrack2Menu,  &midiFollowChannelTrack3Menu,
        &midiFollowChannelTrack4Menu,  &midiFollowChannelTrack5Menu,  &midiFollowChannelTrack6Menu,
        &midiFollowChannelTrack7Menu,  &midiFollowChannelTrack8Menu,  &midiFollowChannelTrack9Menu,
        &midiFollowChannelTrack10Menu, &midiFollowChannelTrack11Menu, &midiFollowChannelTrack12Menu,
        &midiFollowChannelTrack13Menu, &midiFollowChannelTrack14Menu, &midiFollowChannelTrack15Menu,
        &midiFollowChannelTrack16Menu,
    },
};

Submenu midiFollowFeedbackSubmenu{
    STRING_FOR_FOLLOW_FEEDBACK,
    STRING_FOR_FOLLOW_FEEDBACK,
    {
        &midiFollowFeedbackChannelMenu,
        &midiFollowFeedbackAutomationMenu,
        &midiFollowFeedbackFilterMenu,
    },
};

Submenu midiFollowSubmenu{
    STRING_FOR_FOLLOW_TITLE,
    STRING_FOR_FOLLOW_TITLE,
    {
        &midiFollowChannelSubmenu,
        &midiFollowKitRootNoteMenu,
        &midiFollowFeedbackSubmenu,
        &midiFollowDisplayParamMenu,
    },
};

// MIDI select kit row
ToggleBool midiSelectKitRowMenu{STRING_FOR_SELECT_KIT_ROW, STRING_FOR_SELECT_KIT_ROW, midiEngine.midiSelectKitRow};

// MIDI transpose menu

midi::TransposeChannel midi_transpose_channel_menu{STRING_FOR_CHANNEL, STRING_FOR_CHANNEL};
midi::Transpose midi_transpose_mode_menu{STRING_FOR_MODE};

Submenu midiTransposeSubmenu{
    STRING_FOR_TRANSPOSE,
    STRING_FOR_TRANSPOSE,
    {
        &midi_transpose_channel_menu,
        &midi_transpose_mode_menu,
    },
};

// MIDI commands submenu
midi::Command playbackRestartMidiCommand{STRING_FOR_RESTART, GlobalMIDICommand::PLAYBACK_RESTART};
midi::Command playMidiCommand{STRING_FOR_PLAY, GlobalMIDICommand::PLAY};
midi::Command recordMidiCommand{STRING_FOR_RECORD, GlobalMIDICommand::RECORD};
midi::Command tapMidiCommand{STRING_FOR_TAP_TEMPO, GlobalMIDICommand::TAP};
midi::Command undoMidiCommand{STRING_FOR_UNDO, GlobalMIDICommand::UNDO};
midi::Command redoMidiCommand{STRING_FOR_REDO, GlobalMIDICommand::REDO};
midi::Command loopMidiCommand{STRING_FOR_LOOP, GlobalMIDICommand::LOOP};
midi::Command loopContinuousLayeringMidiCommand{STRING_FOR_LAYERING_LOOP, GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING};
midi::Command fillMidiCommand{STRING_FOR_FILL, GlobalMIDICommand::FILL};
midi::Command nextSongMidiCommand{STRING_FOR_SONG_LOAD_NEXT, GlobalMIDICommand::NEXT_SONG};
midi::Command shiftMidiCommand{STRING_FOR_SHIFT, GlobalMIDICommand::SHIFT};

Submenu midiCommandsMenu{
    STRING_FOR_COMMANDS,
    {&playMidiCommand, &playbackRestartMidiCommand, &recordMidiCommand, &tapMidiCommand, &undoMidiCommand,
     &redoMidiCommand, &loopMidiCommand, &loopContinuousLayeringMidiCommand, &fillMidiCommand, &nextSongMidiCommand,
     &shiftMidiCommand},
};

// MIDI device submenu - for after we've selected which device we want it for

midi::DefaultVelocityToLevel defaultVelocityToLevelMenu{STRING_FOR_VELOCITY};
midi::DeviceSendClock device_send_clock_menu{STRING_FOR_CLOCK_OUT};
midi::DeviceReceiveClock device_receive_clock_menu{STRING_FOR_CLOCK_IN};
midi::DeviceIsRelative device_is_relative_menu{STRING_FOR_IS_RELATIVE};
midi::DeviceSendThru device_send_thru_menu{STRING_FOR_MIDI_THRU};
midi::Device midiDeviceMenu{
    EMPTY_STRING,
    {
        &mpe::directionSelectorMenu,
        &defaultVelocityToLevelMenu,
        &device_send_clock_menu,
        &device_receive_clock_menu,
        &device_is_relative_menu,
        &device_send_thru_menu,
    },
};

// MIDI input differentiation menu
ToggleBool midiInputDifferentiationMenu{STRING_FOR_DIFFERENTIATE_INPUTS, STRING_FOR_DIFFERENTIATE_INPUTS,
                                        MIDIDeviceManager::differentiatingInputsByDevice};

// MIDI clock menu
midi::SendClock send_clock_menu{STRING_FOR_OUTPUT, STRING_FOR_MIDI_CLOCK_OUT, playbackHandler.midiOutClockEnabled};
midi::ReceiveClock receive_clock_menu{STRING_FOR_INPUT, STRING_FOR_MIDI_CLOCK_IN, playbackHandler.midiInClockEnabled};
ToggleBool tempoMagnitudeMatchingMenu{STRING_FOR_TEMPO_MAGNITUDE_MATCHING, STRING_FOR_TEMPO_MAGNITUDE_MATCHING,
                                      playbackHandler.tempoMagnitudeMatchingEnabled};

// Midi devices menu
midi::Devices midi::devicesMenu{STRING_FOR_DEVICES, STRING_FOR_MIDI_DEVICES};
mpe::DirectionSelector mpe::directionSelectorMenu{STRING_FOR_MPE};

// MIDI menu
Submenu midiClockMenu{
    STRING_FOR_CLOCK,
    STRING_FOR_MIDI_CLOCK,
    {
        &send_clock_menu,
        &receive_clock_menu,
        &tempoMagnitudeMatchingMenu,
    },
};
midi::LearnList midi_mapping_details;
midi::LearnList midi_mappings{&midi_mapping_details};
midi::LearnMenu midi_learn_settings_menu{midi_mappings, midiFollowSubmenu, midiCommandsMenu, midiTransposeSubmenu};
Submenu midiMenu{
    STRING_FOR_MIDI,
    {
        &midiClockMenu,
        &midi_learn_settings_menu,
        &midiSelectKitRowMenu,
        &midiThruMenu,
        &midiTakeoverMenu,
        &midiInputDifferentiationMenu,
        &midi::devicesMenu,
    },
};

// Clock menu
// Trigger clock in menu
trigger::in::PPQN triggerInPPQNMenu{STRING_FOR_PPQN, STRING_FOR_INPUT_PPQN};
ToggleBool triggerInAutoStartMenu{STRING_FOR_AUTO_START, STRING_FOR_AUTO_START,
                                  playbackHandler.analogClockInputAutoStart};
Submenu triggerClockInMenu{
    STRING_FOR_INPUT,
    STRING_FOR_T_CLOCK_INPUT_MENU_TITLE,
    {
        &triggerInPPQNMenu,
        &triggerInAutoStartMenu,
    },
};

// Trigger clock out menu
trigger::out::PPQN triggerOutPPQNMenu{STRING_FOR_PPQN, STRING_FOR_OUTPUT_PPQN};
Submenu triggerClockOutMenu{
    STRING_FOR_OUTPUT,
    STRING_FOR_T_CLOCK_OUT_MENU_TITLE,
    {
        &triggerOutPPQNMenu,
    },
};

// Trigger clock menu
Submenu triggerClockMenu{
    STRING_FOR_TRIGGER_CLOCK,
    {
        &triggerClockInMenu,
        &triggerClockOutMenu,
    },
};

// Defaults menu
defaults::KeyboardLayout defaultKeyboardLayoutMenu{STRING_FOR_DEFAULT_UI_LAYOUT, STRING_FOR_DEFAULT_UI_LAYOUT};

defaults::DefaultFavouritesLayout defaultFavouritesLayout{STRING_FOR_DEFAULT_UI_FAVOURITES,
                                                          STRING_FOR_DEFAULT_UI_FAVOURITES};

InvertedToggleBool defaultUIKeyboardFunctionsVelocityGlide{STRING_FOR_DEFAULT_UI_KB_CONTROLS_VELOCITY_MOMENTARY,
                                                           STRING_FOR_DEFAULT_UI_KB_CONTROLS_VELOCITY_MOMENTARY,
                                                           // This control is inverted, as the default value is true
                                                           // (Enabled) Glide mode is the opposite to Momentary mode
                                                           FlashStorage::keyboardFunctionsVelocityGlide};
InvertedToggleBool defaultUIKeyboardFunctionsModwheelGlide{STRING_FOR_DEFAULT_UI_KB_CONTROLS_MODWHEEL_MOMENTARY,
                                                           STRING_FOR_DEFAULT_UI_KB_CONTROLS_MODWHEEL_MOMENTARY,
                                                           // This control is inverted, as the default value is true
                                                           // (Enabled) Glide mode is the opposite to Momentary mode
                                                           FlashStorage::keyboardFunctionsModwheelGlide};
Submenu defaultKeyboardFunctionsMenu{
    STRING_FOR_DEFAULT_UI_KB_CONTROLS,
    {&defaultUIKeyboardFunctionsVelocityGlide, &defaultUIKeyboardFunctionsModwheelGlide},
};

Submenu defaultUIKeyboard{
    STRING_FOR_DEFAULT_UI_KEYBOARD,
    {&defaultKeyboardLayoutMenu, &defaultKeyboardFunctionsMenu, &defaultFavouritesLayout},
};

ToggleBool defaultgridEmptyPadsUnarm{STRING_FOR_DEFAULT_UI_DEFAULT_GRID_EMPTY_PADS_UNARM,
                                     STRING_FOR_DEFAULT_UI_DEFAULT_GRID_EMPTY_PADS_UNARM,
                                     FlashStorage::gridEmptyPadsUnarm};
ToggleBool defaultGridEmptyPadsCreateRec{STRING_FOR_DEFAULT_UI_DEFAULT_GRID_EMPTY_PADS_CREATE_REC,
                                         STRING_FOR_DEFAULT_UI_DEFAULT_GRID_EMPTY_PADS_CREATE_REC,
                                         FlashStorage::gridEmptyPadsCreateRec};
Submenu defaultEmptyPadMenu{
    STRING_FOR_DEFAULT_UI_DEFAULT_GRID_EMPTY_PADS,
    {&defaultgridEmptyPadsUnarm, &defaultGridEmptyPadsCreateRec},
};

defaults::DefaultGridDefaultActiveMode defaultGridDefaultActiveMode{STRING_FOR_DEFAULT_UI_DEFAULT_GRID_ACTIVE_MODE,
                                                                    STRING_FOR_DEFAULT_UI_DEFAULT_GRID_ACTIVE_MODE};
ToggleBool defaultGridAllowGreenSelection{STRING_FOR_DEFAULT_UI_DEFAULT_GRID_ALLOW_GREEN_SELECTION,
                                          STRING_FOR_DEFAULT_UI_DEFAULT_GRID_ALLOW_GREEN_SELECTION,
                                          FlashStorage::gridAllowGreenSelection};
Submenu defaultSessionGridMenu{
    STRING_FOR_DEFAULT_UI_GRID,
    {&defaultGridDefaultActiveMode, &defaultGridAllowGreenSelection, &defaultEmptyPadMenu},
};

defaults::SessionLayout defaultSessionLayoutMenu{STRING_FOR_DEFAULT_UI_LAYOUT, STRING_FOR_DEFAULT_UI_LAYOUT};
Submenu defaultUISession{
    STRING_FOR_DEFAULT_UI_SONG,
    {&defaultSessionLayoutMenu, &defaultSessionGridMenu},
};

ToggleBool defaultAccessibilityShortcuts{STRING_FOR_DEFAULT_ACCESSIBILITY_SHORTCUTS,
                                         STRING_FOR_DEFAULT_ACCESSIBILITY_SHORTCUTS,
                                         FlashStorage::accessibilityShortcuts};
defaults::AccessibilityMenuHighlighting defaultAccessibilityMenuHighlighting{
    STRING_FOR_DEFAULT_ACCESSIBILITY_MENU_HIGHLIGHTING, STRING_FOR_DEFAULT_ACCESSIBILITY_MENU_HIGHLIGHTING};

Submenu defaultAccessibilityMenu{STRING_FOR_DEFAULT_ACCESSIBILITY,
                                 {
                                     &defaultAccessibilityShortcuts,
                                     &defaultAccessibilityMenuHighlighting,
                                 }};

defaults::ui::clip_type::DefaultNewClipType defaultNewClipTypeMenu{STRING_FOR_DEFAULT_NEW_CLIP_TYPE,
                                                                   STRING_FOR_DEFAULT_NEW_CLIP_TYPE};
ToggleBool defaultUseLastClipTypeMenu{STRING_FOR_DEFAULT_USE_LAST_CLIP_TYPE, STRING_FOR_DEFAULT_USE_LAST_CLIP_TYPE,
                                      FlashStorage::defaultUseLastClipType};

Submenu defaultClipTypeMenu{STRING_FOR_DEFAULT_CLIP_TYPE,
                            {
                                &defaultNewClipTypeMenu,
                                &defaultUseLastClipTypeMenu,
                            }};

Submenu defaultUI{
    STRING_FOR_DEFAULT_UI,
    {&defaultAccessibilityMenu, &defaultUISession, &defaultUIKeyboard, &defaultClipTypeMenu},
};

ToggleBool defaultAutomationInterpolateMenu{STRING_FOR_DEFAULT_AUTOMATION_INTERPOLATION,
                                            STRING_FOR_DEFAULT_AUTOMATION_INTERPOLATION,
                                            FlashStorage::automationInterpolate};

ToggleBool defaultAutomationClearMenu{STRING_FOR_DEFAULT_AUTOMATION_CLEAR, STRING_FOR_DEFAULT_AUTOMATION_CLEAR,
                                      FlashStorage::automationClear};

ToggleBool defaultAutomationShiftMenu{STRING_FOR_DEFAULT_AUTOMATION_SHIFT, STRING_FOR_DEFAULT_AUTOMATION_SHIFT,
                                      FlashStorage::automationShift};

ToggleBool defaultAutomationNudgeNoteMenu{STRING_FOR_DEFAULT_AUTOMATION_NUDGE_NOTE,
                                          STRING_FOR_DEFAULT_AUTOMATION_NUDGE_NOTE, FlashStorage::automationNudgeNote};

ToggleBool defaultAutomationDisableAuditionPadShortcutsMenu{
    STRING_FOR_DEFAULT_AUTOMATION_DISABLE_AUDITION_PAD_SHORTCUTS,
    STRING_FOR_DEFAULT_AUTOMATION_DISABLE_AUDITION_PAD_SHORTCUTS, FlashStorage::automationDisableAuditionPadShortcuts};

Submenu defaultAutomationMenu{
    STRING_FOR_AUTOMATION,
    {
        &defaultAutomationInterpolateMenu,
        &defaultAutomationClearMenu,
        &defaultAutomationShiftMenu,
        &defaultAutomationNudgeNoteMenu,
        &defaultAutomationDisableAuditionPadShortcutsMenu,
    },
};

IntegerRange defaultTempoMenu{STRING_FOR_TEMPO, STRING_FOR_DEFAULT_TEMPO, 60, 240};
IntegerRange defaultSwingAmountMenu{STRING_FOR_SWING_AMOUNT, STRING_FOR_DEFAULT_SWING, 1, 99};
defaults::SwingInterval defaultSwingIntervalMenu{STRING_FOR_SWING_INTERVAL, STRING_FOR_DEFAULT_SWING};
KeyRange defaultKeyMenu{STRING_FOR_KEY, STRING_FOR_DEFAULT_KEY};
defaults::DefaultScale defaultScaleMenu{STRING_FOR_INIT_SCALE};
defaults::Velocity defaultVelocityMenu{STRING_FOR_VELOCITY, STRING_FOR_DEFAULT_VELOC_MENU_TITLE};
defaults::Magnitude defaultMagnitudeMenu{STRING_FOR_RESOLUTION, STRING_FOR_DEFAULT_RESOL_MENU_TITLE};
defaults::BendRange defaultBendRangeMenu{STRING_FOR_BEND_RANGE, STRING_FOR_DEFAULT_BEND_R};
defaults::MetronomeVolume defaultMetronomeVolumeMenu{STRING_FOR_METRONOME, STRING_FOR_DEFAULT_METRO_MENU_TITLE};
defaults::PatchCablePolarity defaultPatchCablePolarityMenu{STRING_FOR_DEFAULT_POLARITY, STRING_FOR_DEFAULT_POLARITY};
defaults::StartupSongModeMenu defaultStartupSongMenu{STRING_FOR_DEFAULT_UI_DEFAULT_STARTUP_SONG_MODE,
                                                     STRING_FOR_DEFAULT_UI_DEFAULT_STARTUP_SONG_MODE};
defaults::PadBrightness defaultPadBrightness{STRING_FOR_DEFAULT_PAD_BRIGHTNESS,
                                             STRING_FOR_DEFAULT_PAD_BRIGHTNESS_MENU_TITLE};
defaults::SliceMode defaultSliceMode{STRING_FOR_DEFAULT_SLICE_MODE, STRING_FOR_DEFAULT_SLICE_MODE_MENU_TITLE};
ToggleBool defaultHighCPUUsageIndicatorMode{STRING_FOR_DEFAULT_HIGH_CPU_USAGE_INDICATOR,
                                            STRING_FOR_DEFAULT_HIGH_CPU_USAGE_INDICATOR,
                                            FlashStorage::highCPUUsageIndicator};
defaults::HoldTime defaultHoldTimeMenu{STRING_FOR_HOLD_TIME, STRING_FOR_HOLD_TIME};

ActiveScaleMenu defaultActiveScaleMenu{STRING_FOR_ACTIVE_SCALES, ActiveScaleMenu::DEFAULT};

Submenu defaultScalesSubmenu{STRING_FOR_SCALE,
                             {
                                 &defaultScaleMenu,
                                 &defaultActiveScaleMenu,
                             }};

defaults::ScreensaverModeMenu screensaverModeMenu{STRING_FOR_SCREENSAVER_MODE, STRING_FOR_SCREENSAVER_MODE};
defaults::ScreensaverTimeout screensaverTimeoutMenu{STRING_FOR_SCREENSAVER_TIMEOUT, STRING_FOR_SCREENSAVER_TIMEOUT};
defaults::ScreensaverSubmenu screensaverSubmenu{
    STRING_FOR_SCREENSAVER,
    {
        &screensaverModeMenu,
        &screensaverTimeoutMenu,
    },
};

Submenu defaultsSubmenu{
    STRING_FOR_DEFAULTS,
    {
        &defaultUI,
        &defaultAutomationMenu,
        &defaultTempoMenu,
        &defaultSwingAmountMenu,
        &defaultSwingIntervalMenu,
        &defaultKeyMenu,
        &defaultScalesSubmenu,
        &defaultVelocityMenu,
        &defaultMagnitudeMenu,
        &defaultBendRangeMenu,
        &defaultMetronomeVolumeMenu,
        &defaultPatchCablePolarityMenu,
        &defaultStartupSongMenu,
        &defaultPadBrightness,
        &defaultSliceMode,
        &defaultHighCPUUsageIndicatorMode,
        &defaultHoldTimeMenu,
        &screensaverSubmenu,
    },
};

// Sound editor menu -----------------------------------------------------------------------------

// FM only
std::array<MenuItem*, 3> dxMenuItems = {
    &dxBrowseMenu,
    &dxGlobalParams,
    &dxEngineSelect,
};
menu_item::Submenu dxMenu{STRING_FOR_DX_1, dxMenuItems};

// Not FM
MasterTranspose masterTransposeMenu{STRING_FOR_MASTER_TRANSPOSE, STRING_FOR_MASTER_TRAN_MENU_TITLE};

patch_cable_strength::Fixed vibratoMenu{STRING_FOR_VIBRATO, params::LOCAL_PITCH_ADJUST, PatchSource::LFO_GLOBAL_1};

// Synth only
SynthModeSelection synthModeMenu{STRING_FOR_SYNTH_MODE};
SoundTemplateSelection soundTemplateMenu{STRING_FOR_SOUND_TEMPLATE};
bend_range::PerFinger drumBendRangeMenu{STRING_FOR_BEND_RANGE}; // The single option available for Drums
patched_param::Integer volumeMenu{STRING_FOR_VOLUME_LEVEL, STRING_FOR_MASTER_LEVEL, params::GLOBAL_VOLUME_POST_FX, BAR};
patched_param::Pan panMenu{STRING_FOR_PAN, params::LOCAL_PAN};

PatchCables patchCablesMenu{STRING_FOR_MOD_MATRIX};

HorizontalMenu soundMasterMenu{
    STRING_FOR_MASTER,
    {&synthModeMenu, &soundTemplateMenu, &volumeMenu, &panMenu, &stereoWidthMenu, &masterTransposeMenu, &vibratoMenu},
};

HorizontalMenuGroup sourceMenuGroup{{&source0Menu, &source1Menu, &modulator0Menu, &modulator1Menu, &oscMixerMenu}};

Submenu soundFXMenu{
    STRING_FOR_FX,
    {
        &eqMenu,
        &delayMenu,
        &reverbMenu,
        &stutterMenu,
        &modFXMenu,
        &soundDistortionMenu,
        &noiseMenu,
    },
};

Submenu soundEditorRootActionsMenu{
    STRING_FOR_ACTIONS,
    {&editNameMenu, &sample0RecorderMenu, &sample1RecorderMenu, &reset_param_values_menu, &track_link_menu},
};

Submenu soundEditorRootDrumActionsMenu{
    STRING_FOR_ACTIONS,
    {&drumNameEditMenu, &sample0RecorderMenu, &sample1RecorderMenu, &reset_param_values_menu, &track_link_menu},
};

Submenu soundEditorRootMenu{
    STRING_FOR_SOUND,
    {
        &soundEditorRootActionsMenu,
        &soundMasterMenu,
        &arpMenu,
        &randomizerMenu,
        &audioCompMenu,
        &soundFiltersMenu,
        &soundFXMenu,
        &sidechainMenu,
        &source0Menu,
        &source1Menu,
        &modulator0Menu,
        &modulator1Menu,
        &oscMixerMenu,
        &env1Menu,
        &env2Menu,
        &env3Menu,
        &env4Menu,
        &lfo1Menu,
        &lfo2Menu,
        &lfo3Menu,
        &lfo4Menu,
        &voiceMenu,
        &bendMenu,
        &drumBendRangeMenu,
        &patchCablesMenu,
        &sequenceDirectionMenu,
        &timeSignatureMenu,
        &outputMidiSubmenu,
        &usbTrackBusMenu,
    },
};

Submenu soundEditorRootMenuDrum{
    STRING_FOR_SOUND,
    {
        &soundEditorRootDrumActionsMenu,
        &soundMasterMenu,
        &arpMenu,
        &randomizerMenu,
        &audioCompMenu,
        &soundFiltersMenu,
        &soundFXMenu,
        &sidechainMenu,
        &source0Menu,
        &source1Menu,
        &modulator0Menu,
        &modulator1Menu,
        &oscMixerMenu,
        &env1Menu,
        &env2Menu,
        &env3Menu,
        &env4Menu,
        &lfo1Menu,
        &lfo2Menu,
        &lfo3Menu,
        &lfo4Menu,
        &voiceMenu,
        &bendMenu,
        &drumBendRangeMenu,
        &patchCablesMenu,
        &sequenceDirectionMenu,
        &timeSignatureMenu,
        &outputMidiSubmenu,
    },
};

menu_item::note::IteranceDivisor noteCustomIteranceDivisor{STRING_FOR_ITERANCE_DIVISOR};
menu_item::note::IteranceStepToggle noteCustomIteranceStep1{STRING_FOR_ITERATION_STEP_1, STRING_FOR_ITERATION_STEP_1,
                                                            0};
menu_item::note::IteranceStepToggle noteCustomIteranceStep2{STRING_FOR_ITERATION_STEP_2, STRING_FOR_ITERATION_STEP_2,
                                                            1};
menu_item::note::IteranceStepToggle noteCustomIteranceStep3{STRING_FOR_ITERATION_STEP_3, STRING_FOR_ITERATION_STEP_3,
                                                            2};
menu_item::note::IteranceStepToggle noteCustomIteranceStep4{STRING_FOR_ITERATION_STEP_4, STRING_FOR_ITERATION_STEP_4,
                                                            3};
menu_item::note::IteranceStepToggle noteCustomIteranceStep5{STRING_FOR_ITERATION_STEP_5, STRING_FOR_ITERATION_STEP_5,
                                                            4};
menu_item::note::IteranceStepToggle noteCustomIteranceStep6{STRING_FOR_ITERATION_STEP_6, STRING_FOR_ITERATION_STEP_6,
                                                            5};
menu_item::note::IteranceStepToggle noteCustomIteranceStep7{STRING_FOR_ITERATION_STEP_7, STRING_FOR_ITERATION_STEP_7,
                                                            6};
menu_item::note::IteranceStepToggle noteCustomIteranceStep8{STRING_FOR_ITERATION_STEP_8, STRING_FOR_ITERATION_STEP_8,
                                                            7};

// Root menu for note custom iterance
menu_item::Submenu noteCustomIteranceRootMenu{
    STRING_FOR_CUSTOM,
    {
        &noteCustomIteranceDivisor,
        &noteCustomIteranceStep1,
        &noteCustomIteranceStep2,
        &noteCustomIteranceStep3,
        &noteCustomIteranceStep4,
        &noteCustomIteranceStep5,
        &noteCustomIteranceStep6,
        &noteCustomIteranceStep7,
        &noteCustomIteranceStep8,
    },
};

menu_item::note::Velocity noteVelocityMenu{STRING_FOR_NOTE_EDITOR_VELOCITY};
menu_item::note::Probability noteProbabilityMenu{STRING_FOR_NOTE_EDITOR_PROBABILITY};
menu_item::note::IterancePreset noteIteranceMenu{STRING_FOR_NOTE_EDITOR_ITERANCE};
menu_item::note::Fill noteFillMenu{STRING_FOR_NOTE_EDITOR_FILL};
menu_item::note::ParamLocks noteParamLocksMenu{STRING_FOR_NOTE_EDITOR_PARAM_LOCKS};
menu_item::note::ParamLockValue noteParamLockValueMenu{STRING_FOR_NOTE_EDITOR_PARAM_LOCKS};

using NotePlacement = menu_item::note::Placement;
PLACE_SDRAM_BSS NotePlacement notePositionMenu{STRING_FOR_NOTE_POSITION, STRING_FOR_NOTE_EDITOR_POSITION,
                                               NotePlacement::Kind::POSITION};
PLACE_SDRAM_BSS NotePlacement noteLengthMenu{STRING_FOR_NOTE_LENGTH, STRING_FOR_NOTE_EDITOR_LENGTH,
                                             NotePlacement::Kind::LENGTH};
PLACE_SDRAM_BSS NotePlacement noteNudgeMenu{STRING_FOR_NOTE_NUDGE, STRING_FOR_NOTE_EDITOR_NUDGE,
                                            NotePlacement::Kind::NUDGE};
PLACE_SDRAM_BSS NotePlacement noteRepeatsMenu{STRING_FOR_NOTE_REPEATS, STRING_FOR_NOTE_EDITOR_REPEATS,
                                              NotePlacement::Kind::REPEATS};
PLACE_SDRAM_BSS NotePlacement notePitchMenu{STRING_FOR_NOTE_PITCH, STRING_FOR_NOTE_EDITOR_PITCH,
                                            NotePlacement::Kind::PITCH};

using NoteClipboardMenu = menu_item::note::Clipboard;
PLACE_SDRAM_BSS NoteClipboardMenu noteCutMenu{STRING_FOR_CUT, NoteClipboardMenu::Operation::CUT};
PLACE_SDRAM_BSS NoteClipboardMenu noteCopyMenu{STRING_FOR_NOTE_COPY, NoteClipboardMenu::Operation::COPY};
PLACE_SDRAM_BSS NoteClipboardMenu notePasteFirmlyMenu{STRING_FOR_NOTE_PASTE_FIRMLY,
                                                      NoteClipboardMenu::Operation::PASTE_FIRMLY};
PLACE_SDRAM_BSS NoteClipboardMenu notePasteGentlyMenu{STRING_FOR_NOTE_PASTE_GENTLY,
                                                      NoteClipboardMenu::Operation::PASTE_GENTLY};
PLACE_SDRAM_BSS NoteClipboardMenu noteDeleteMenu{STRING_FOR_DELETE, NoteClipboardMenu::Operation::DELETE};

// Root menu for Note Editor
HorizontalMenu noteEditorRootMenu{STRING_FOR_NOTE_EDITOR,
                                  {
                                      &noteVelocityMenu,
                                      &noteProbabilityMenu,
                                      &noteIteranceMenu,
                                      &noteFillMenu,
                                      &notePitchMenu,
                                      &noteParamLocksMenu,
                                      &notePositionMenu,
                                      &noteNudgeMenu,
                                      &noteRepeatsMenu,
                                      &noteLengthMenu,
                                      &noteCutMenu,
                                      &noteCopyMenu,
                                      &notePasteFirmlyMenu,
                                      &notePasteGentlyMenu,
                                      &noteDeleteMenu,
                                  },
                                  HorizontalMenu::FIXED};

menu_item::note_row::IteranceDivisor noteRowCustomIteranceDivisor{STRING_FOR_ITERANCE_DIVISOR};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep1{STRING_FOR_ITERATION_STEP_1,
                                                                   STRING_FOR_ITERATION_STEP_1, 0};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep2{STRING_FOR_ITERATION_STEP_2,
                                                                   STRING_FOR_ITERATION_STEP_2, 1};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep3{STRING_FOR_ITERATION_STEP_3,
                                                                   STRING_FOR_ITERATION_STEP_3, 2};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep4{STRING_FOR_ITERATION_STEP_4,
                                                                   STRING_FOR_ITERATION_STEP_4, 3};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep5{STRING_FOR_ITERATION_STEP_5,
                                                                   STRING_FOR_ITERATION_STEP_5, 4};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep6{STRING_FOR_ITERATION_STEP_6,
                                                                   STRING_FOR_ITERATION_STEP_6, 5};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep7{STRING_FOR_ITERATION_STEP_7,
                                                                   STRING_FOR_ITERATION_STEP_7, 6};
menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep8{STRING_FOR_ITERATION_STEP_8,
                                                                   STRING_FOR_ITERATION_STEP_8, 7};

// Root menu for note row custom iterance
menu_item::Submenu noteRowCustomIteranceRootMenu{
    STRING_FOR_CUSTOM,
    {
        &noteRowCustomIteranceDivisor,
        &noteRowCustomIteranceStep1,
        &noteRowCustomIteranceStep2,
        &noteRowCustomIteranceStep3,
        &noteRowCustomIteranceStep4,
        &noteRowCustomIteranceStep5,
        &noteRowCustomIteranceStep6,
        &noteRowCustomIteranceStep7,
        &noteRowCustomIteranceStep8,
    },
};

note_row::Probability noteRowProbabilityMenu{STRING_FOR_NOTE_ROW_EDITOR_PROBABILITY};
note_row::IterancePreset noteRowIteranceMenu{STRING_FOR_NOTE_ROW_EDITOR_ITERANCE};
note_row::Fill noteRowFillMenu{STRING_FOR_NOTE_ROW_EDITOR_FILL};

// Root menu for Note Row Editor
HorizontalMenu noteRowEditorRootMenu{STRING_FOR_NOTE_ROW_EDITOR,
                                     {
                                         &sequenceDirectionMenu,
                                         &noteRowProbabilityMenu,
                                         &noteRowIteranceMenu,
                                         &noteRowFillMenu,
                                     }};

menu_item::midi::ProgramSubMenu midiProgramMenu{STRING_FOR_MIDI_PROGRAM_MENU_TITLE,
                                                {
                                                    &midiBankMenu,
                                                    &midiSubMenu,
                                                    &midiPGMMenu,
                                                },
                                                HorizontalMenu::Layout::FIXED,
                                                2};

// Root menu for MIDI / CV
midi::RouteToTranspose midiRouteToTransposeMenu{STRING_FOR_TRANSPOSE, STRING_FOR_TRANSPOSE};

Submenu soundEditorRootActionsMenuMIDIOrCV{
    STRING_FOR_ACTIONS,
    {
        &editNameMenu,
        &reset_param_values_menu,
        &track_link_menu,
        &midiRouteToTransposeMenu,
    },
};

menu_item::Submenu soundEditorRootMenuMIDIOrCV{
    STRING_FOR_MIDI_INST_MENU_TITLE,
    {
        &soundEditorRootActionsMenuMIDIOrCV,
        &midiDeviceDefinitionMenu,
        &midiProgramMenu,
        &midiAdditionalChannelsMenu,
        &arpMenuMIDIOrCV,
        &randomizerMenu,
        &bendMenu,
        &cv2SourceMenu,
        &mpeyToModWheelMenu,
        &midiMPEMenu,
        &sequenceDirectionMenu,
        &timeSignatureMenu,
    },
};

// Root menu for NonAudioDrums (MIDI and Gate drums)
menu_item::Submenu soundEditorRootMenuMidiDrum{
    STRING_FOR_MIDI,
    {
        &soundEditorRootDrumActionsMenu,
        &arpMenuMIDIOrCV,
        &randomizerMenu,
        &timeSignatureMenu,
    },
};
menu_item::Submenu soundEditorRootMenuGateDrum{
    STRING_FOR_GATE,
    {
        &soundEditorRootDrumActionsMenu,
        &arpMenuMIDIOrCV,
        &randomizerMenu,
        &timeSignatureMenu,
    },
};

// Root menu for AudioClips
menu_item::Submenu soundEditorRootMenuAudioClip{
    STRING_FOR_AUDIO_CLIP,
    {
        &audioClipActionsMenu,
        &audioSourceSelectorMenu,
        &specificOutputSelectorMenu,
        &audioClipMasterMenu,
        &audioCompMenu,
        &globalFiltersMenu,
        &audioClipFXMenu,
        &globalSidechainMenu,
        &audioClipSampleMenu,
        &audioClipAttackMenu,
        &priorityMenu,
        &usbTrackBusMenu,
    },
};

// Menu for Performance View Editing Mode
menu_item::performance_session_view::EditingMode performEditorMenu{STRING_FOR_PERFORM_EDITOR};

// Root menu for Performance View
menu_item::Submenu soundEditorRootMenuPerformanceView{
    STRING_FOR_PERFORM_FX,
    {
        &performEditorMenu,
        &globalFiltersMenu,
        &globalFXMenu,
    },
};

// Sub menu for Stem Export
menu_item::stem_export::Start startStemExportMenu{STRING_FOR_START_EXPORT};

ToggleBool configureNormalizationMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_NORMALIZATION,
                                      STRING_FOR_CONFIGURE_EXPORT_STEMS_NORMALIZATION, stemExport.allowNormalization};
ToggleBool configureNormalizationForDrumsMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_NORMALIZATION,
                                              STRING_FOR_CONFIGURE_EXPORT_STEMS_NORMALIZATION,
                                              stemExport.allowNormalizationForDrums};
ToggleBool configureSilenceMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_SILENCE, STRING_FOR_CONFIGURE_EXPORT_STEMS_SILENCE,
                                stemExport.exportToSilence};
ToggleBool configureSongFXMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_SONGFX, STRING_FOR_CONFIGURE_EXPORT_STEMS_SONGFX,
                               stemExport.includeSongFX};
ToggleBool configureKitFXMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_KITFX, STRING_FOR_CONFIGURE_EXPORT_STEMS_KITFX,
                              stemExport.includeKitFX};
ToggleBool configureOfflineRenderingMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_OFFLINE_RENDERING,
                                         STRING_FOR_CONFIGURE_EXPORT_STEMS_OFFLINE_RENDERING, stemExport.renderOffline};
ToggleBool configureMixdownMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS_MIXDOWN, STRING_FOR_CONFIGURE_EXPORT_STEMS_MIXDOWN,
                                stemExport.exportMixdown};
menu_item::Submenu configureStemExportMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS,
                                           {
                                               &configureNormalizationMenu,
                                               &configureSilenceMenu,
                                               &configureSongFXMenu,
                                               &configureOfflineRenderingMenu,
                                               &configureMixdownMenu,
                                           }};

menu_item::Submenu stemExportMenu{
    STRING_FOR_EXPORT_AUDIO,
    {
        &startStemExportMenu,
        &configureStemExportMenu,
    },
};

menu_item::Submenu kitGlobalFXConfigureStemExportMenu{STRING_FOR_CONFIGURE_EXPORT_STEMS,
                                                      {
                                                          &configureKitFXMenu,
                                                          &configureNormalizationForDrumsMenu,
                                                          &configureSilenceMenu,
                                                          &configureSongFXMenu,
                                                          &configureOfflineRenderingMenu,
                                                      }};

menu_item::Submenu kitGlobalFXStemExportMenu{
    STRING_FOR_EXPORT_AUDIO,
    {
        &startStemExportMenu,
        &kitGlobalFXConfigureStemExportMenu,
    },
};

ActiveScaleMenu activeScaleMenu{STRING_FOR_ACTIVE_SCALES, ActiveScaleMenu::SONG};
record::ThresholdMode songThresholdRecordingModeMenu{STRING_FOR_MODE, record::ThresholdMode::SONG};

Submenu songThresholdRecordingSubmenu{
    STRING_FOR_THRESHOLD_RECORDING,
    {
        &songThresholdRecordingModeMenu,
    },
};

song::ConfigureMacros configureSongMacrosMenu{STRING_FOR_CONFIGURE_SONG_MACROS};
song::MidiLearn midiLearnMenu{STRING_FOR_MIDI_LEARN};

class LoopSongMenuToggle final : public ToggleBoolDyn {
public:
	using ToggleBoolDyn::ToggleBoolDyn;
	bool isRelevant(ModControllableAudio*, int32_t) const override {
		UI* activeView = getUIUpOneLevel();
		bool isGridView =
		    activeView == &sessionView && currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
		return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnableLoopSong)
		       && (isGridView || activeView == &arrangerView);
	}
};

PLACE_SDRAM_BSS LoopSongMenuToggle loopSongMenu{STRING_FOR_LOOP_SONG, STRING_FOR_LOOP_SONG,
                                                []() -> bool* { return &currentSong->loopSong; }};
Submenu song_actions_menu{STRING_FOR_ACTIONS, {&reset_param_values_menu}};

// Root menu for Song View
menu_item::Submenu soundEditorRootMenuSongView{
    STRING_FOR_SONG,
    {
        &song_actions_menu,
        &songMasterMenu,
        &globalFiltersMenu,
        &globalFXMenu,
        &swingIntervalMenu,
        &songTimeSignatureMenu,
        &activeScaleMenu,
        &songThresholdRecordingSubmenu,
        &loopSongMenu,
        &reverbSendUSBMenu,
        &configureSongMacrosMenu,
        &midiLearnMenu,
        &stemExportMenu,
    },
};

menu_item::Submenu kitGlobalFXActionsMenu{
    STRING_FOR_ACTIONS,
    {
        &editNameMenu,
        &reset_param_values_menu,
        &track_link_menu,
        &kitGlobalFXStemExportMenu,
    },
};

reset_settings::Reset resetFlashSettingsMenu{STRING_FOR_RESET_FLASH, context_menu::ResetSettingsAction::Flash};
reset_settings::Reset resetCommunityFeaturesSettingsMenu{STRING_FOR_RESET_COMMUNITY_FEATURES,
                                                         context_menu::ResetSettingsAction::CommunityFeatures};
reset_settings::Reset resetMidiFollowSettingsMenu{STRING_FOR_RESET_MIDI_FOLLOW,
                                                  context_menu::ResetSettingsAction::MidiFollow};
reset_settings::Reset resetMidiDevicesSettingsMenu{STRING_FOR_RESET_MIDI_DEVICES,
                                                   context_menu::ResetSettingsAction::MidiDevices};
reset_settings::Reset resetAllSettingsMenu{STRING_FOR_FACTORY_RESET, context_menu::ResetSettingsAction::All};

Submenu resetSettingsSubmenu{
    STRING_FOR_RESET_SETTINGS,
    {
        &resetFlashSettingsMenu,
        &resetCommunityFeaturesSettingsMenu,
        &resetMidiFollowSettingsMenu,
        &resetMidiDevicesSettingsMenu,
        &resetAllSettingsMenu,
    },
};

Submenu settingsActionsSubmenu{
    STRING_FOR_ACTIONS,
    {
        &resetSettingsSubmenu,
    },
};

// Root menu for Kit Global FX
menu_item::Submenu soundEditorRootMenuKitGlobalFX{
    STRING_FOR_KIT_GLOBAL_FX,
    {
        &kitGlobalFXActionsMenu,
        &kitClipMasterMenu,
        &kitArpMenu,
        &audioCompMenu,
        &globalFiltersMenu,
        &globalFXMenu,
        &globalSidechainMenu,
        &usbTrackBusMenu,
        &timeSignatureMenu,
    },
};

// Root Menu
Submenu settingsRootMenu{
    STRING_FOR_SETTINGS,
    {
        &settingsActionsSubmenu,
        &cvSelectionMenu,
        &gateSelectionMenu,
        &triggerClockMenu,
        &midiMenu,
        &usbAudioMenu,
        &defaultsSubmenu,
        &encoders_submenu,
        &padsSubmenu,
        &sampleBrowserPreviewModeMenu,
        &flashStatusMenu,
        &recordSubmenu,
        &runtimeFeatureSettingsMenu,
        &batteryLevelMenu,
        &voiceUsageMenu,
        &renderHeadroomMenu,
        &firmwareVersionMenu,
    },
};

#define comingSoonMenu reinterpret_cast<MenuItem*>(0xFFFFFFFF)

// clang-format off
MenuItem* paramShortcutsForSounds[][kDisplayHeight] = {
  // Post V3
    {&sample0RepeatMenu,		&sample0ReverseMenu,		&sample0TimeStretchMenu,		&sample0PitchSpeedMenu,			&sample0RecorderMenu,	&file0SelectorMenu,			&sample0InterpolationMenu,		&sample0StartMenu                  },
    {&sample1RepeatMenu,		&sample1ReverseMenu,		&sample1TimeStretchMenu,		&sample1PitchSpeedMenu,			&sample1RecorderMenu,	&file1SelectorMenu,			&sample1InterpolationMenu,		&sample1StartMenu                  },
    {&source0VolumeMenu,		&source0TransposeMenu,		&osc0TypeMenu,					&osc0PulseWidthMenu,			&osc0PhaseMenu,			&source0FeedbackMenu,		&source0WaveIndexMenu,			&noiseMenu                         },
    {&source1VolumeMenu,		&source1TransposeMenu,		&osc1TypeMenu,					&osc1PulseWidthMenu,			&osc1PhaseMenu,			&source1FeedbackMenu,		&source1WaveIndexMenu,			&oscSyncMenu                       },
    {&modulator0Volume,		&modulator0TransposeMenu,	&modulator0WarpTypeMenu,        &modulator0PulseWidthMenu,                 &modulator0PhaseMenu,	&modulator0FeedbackMenu,	comingSoonMenu,					&sequenceDirectionMenu             },
    {&modulator1Volume,		&modulator1TransposeMenu,	&modulator1WarpTypeMenu,        &modulator1PulseWidthMenu,                 &modulator1PhaseMenu,	&modulator1FeedbackMenu,	&modulatorDestMenu,				&stutterRateMenu                   },
    {&volumeMenu,			&masterTransposeMenu,		&vibratoMenu,                   &panMenu,                       &synthModeMenu,			&srrMenu,					&bitcrushMenu,					&saturationMenu                    },
    {&portaMenu,				&polyphonyMenu,				&priorityMenu,                  &unisonDetuneMenu,              &numUnisonMenu,			&threshold,					nullptr,						&foldMenu                          },
    {&env1ReleaseMenu,		&env1SustainMenu,			&env1DecayMenu,                 &env1AttackMenu,                &lpfMorphMenu,			&lpfModeMenu,				&lpfResMenu,					&lpfFreqMenu                       },
    {&env2ReleaseMenu,		&env2SustainMenu,			&env2DecayMenu,                 &env2AttackMenu,                &hpfMorphMenu,			&hpfModeMenu,				&hpfResMenu,					&hpfFreqMenu                       },
    {&sidechainReleaseMenu,	&sidechainSyncMenu,			&sidechainVolumeShortcutMenu,   &sidechainAttackMenu,           &sidechainShapeMenu,	&sidechainSendMenu,			&bassMenu,						&bassFreqMenu                      },
    {&arpRateMenu,			&arpSyncMenu,				&arpGateMenu,                   &arpOctavesMenu,                &arpPresetModeMenu,		&editNameMenu,				&trebleMenu,					&trebleFreqMenu                    },
    {&lfo1RateMenu,			&lfo1SyncMenu,				&lfo1TypeMenu,                  &modFXTypeMenu,                 &modFXOffsetMenu,		&modFXFeedbackMenu,			&modFXDepthMenu,				&modFXRateMenu                     },
    {&lfo2RateMenu,			&lfo2SyncMenu,				&lfo2TypeMenu,                  &reverbAmountMenu,              &reverbPanMenu,			&reverbWidthMenu,			&reverbDampingMenu,				&reverbRoomSizeMenu                },
    {&delayRateMenu,			&delaySyncMenu,				&delayAnalogMenu,               &delayFeedbackMenu,             &delayPingPongMenu,		nullptr,					nullptr,						nullptr                            },
    {nullptr,				&spreadVelocityMenu,		&randomizerLockMenu,            &randomizerNoteProbabilityMenu,        nullptr,				nullptr,					nullptr,						nullptr                            },
};

MenuItem* paramShortcutsForSoundsSecondLayer[][kDisplayHeight] = {
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	&stutterDirectionMenu},
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        &soundTemplateMenu,         nullptr,	nullptr,	nullptr              },
    {nullptr,	        &voice::polyphonicVoiceCountMenu, nullptr,  nullptr,	        &unison::stereoSpreadMenu,  &compRatio,	nullptr,	nullptr              },
    {&env3ReleaseMenu,	&env3SustainMenu,	    &env3DecayMenu,	    &env3AttackMenu,	nullptr,	                nullptr,	nullptr,	nullptr              },
    {&env4ReleaseMenu,	&env4SustainMenu,	    &env4DecayMenu,	    &env4AttackMenu,	nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,					nullptr,	nullptr,	nullptr              },
    {&lfo3RateMenu,	    &lfo3SyncMenu,	        &lfo3TypeMenu,	    nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {&lfo4RateMenu,	    &lfo4SyncMenu,	        &lfo4TypeMenu,	    nullptr,	        nullptr,	                nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        &delayOwnFeedbackMenu, nullptr,                 nullptr,	nullptr,	nullptr              },
    {nullptr,	        nullptr,	            nullptr,	        nullptr,	        nullptr,                    nullptr,	nullptr,	nullptr              },
};

MenuItem* paramShortcutsForAudioClips[kDisplayWidth][kDisplayHeight] = {
    {nullptr,                 &audioClipReverseMenu,   nullptr,                    &sample0PitchSpeedMenu,       nullptr,             &file0SelectorMenu,  &audioClipInterpolationMenu,&audioClipSampleMarkerEditorMenuEnd},
    {nullptr,                 &audioClipReverseMenu,   nullptr,                    &sample0PitchSpeedMenu,       nullptr,             &file0SelectorMenu,  &audioClipInterpolationMenu,&audioClipSampleMarkerEditorMenuEnd},
    {nullptr,                 &audioClipTransposeMenu, nullptr,                    nullptr,                     nullptr,              nullptr,            nullptr,                  nullptr                            },
    {nullptr,                 &audioClipTransposeMenu, nullptr,                    nullptr,                     nullptr,              nullptr,            nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                    nullptr,                     nullptr,              nullptr,            nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                    nullptr,                     nullptr,              nullptr,            nullptr,                  &stutterRateMenu                   },
    {&globalLevelMenu,        &audioClipTransposeMenu, nullptr,                    &globalPanMenu,              nullptr,              &srrMenu,           &bitcrushMenu,            &saturationMenu                    },
    {nullptr,                 nullptr,                 &priorityMenu,              nullptr,                     nullptr,              &threshold,         nullptr,                  comingSoonMenu                     },
    {nullptr,                 nullptr,                 nullptr,                    &audioClipAttackMenu,        &globalLPFMorphMenu,  &lpfModeMenu,       &globalLPFResMenu,        &globalLPFFreqMenu                 },
    {nullptr,                 nullptr,                 nullptr,                    &audioClipAttackMenu,        &globalHPFMorphMenu,  &hpfModeMenu,       &globalHPFResMenu,        &globalHPFFreqMenu                 },
    {&sidechainReleaseMenu,   &sidechainSyncMenu,      &globalSidechainVolumeMenu, &sidechainAttackMenu,        &sidechainShapeMenu,  nullptr,            &bassMenu,                &bassFreqMenu                      },
    {nullptr,                 nullptr,                 nullptr,                    nullptr,                     nullptr,              &editNameMenu,      &trebleMenu,              &trebleFreqMenu                    },
    {nullptr,                 nullptr,                 nullptr,                    &modFXTypeMenu,              &modFXOffsetMenu,     &modFXFeedbackMenu, &globalModFXDepthMenu,    &globalModFXRateMenu               },
    {nullptr,                 nullptr,                 nullptr,                    &globalReverbSendAmountMenu, &reverbPanMenu,       &reverbWidthMenu,   &reverbDampingMenu,       &reverbRoomSizeMenu                },
    {&globalDelayRateMenu,    &delaySyncMenu,          &delayAnalogMenu,           &globalDelayFeedbackMenu,    &delayPingPongMenu,   nullptr,            nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                    nullptr,                     nullptr,              nullptr,            nullptr,                  nullptr                            },
};

MenuItem* paramShortcutsForSongView[][kDisplayHeight] = {
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  &stutterRateMenu                   },
    {&globalLevelMenu,        nullptr,                 nullptr,                        &globalPanMenu,                 nullptr,              &srrMenu,               &bitcrushMenu,            nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              &threshold,             nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        &globalLPFMorphMenu,  &lpfModeMenu,           &globalLPFResMenu,        &globalLPFFreqMenu                 },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        &globalHPFMorphMenu,  &hpfModeMenu,           &globalHPFResMenu,        &globalHPFFreqMenu                 },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                &bassMenu,                &bassFreqMenu                      },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                &trebleMenu,              &trebleFreqMenu                    },
    {nullptr,                 nullptr,                 nullptr,                        &modFXTypeMenu,                 &modFXOffsetMenu,     &modFXFeedbackMenu,     &globalModFXDepthMenu,    &globalModFXRateMenu               },
    {nullptr,                 nullptr,                 nullptr,                        &globalReverbSendAmountMenu,    &reverbPanMenu,       &reverbWidthMenu,       &reverbDampingMenu,       &reverbRoomSizeMenu                },
    {&globalDelayRateMenu,    &delaySyncMenu,          &delayAnalogMenu,               &globalDelayFeedbackMenu,       &delayPingPongMenu,   nullptr,                nullptr,                  nullptr                            },
    {nullptr,          	      nullptr,                 nullptr,                        nullptr,                        nullptr,              nullptr,                nullptr,                  nullptr                            },
};

MenuItem* paramShortcutsForKitGlobalFX[][kDisplayHeight] = {
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        nullptr,                     nullptr,                nullptr,                  nullptr             				 },
    {&globalLevelMenu,        &globalPitchMenu,        nullptr,                        &globalPanMenu,                 nullptr,                     &srrMenu,               &bitcrushMenu,            nullptr                            },
    {nullptr,              	 nullptr,                 nullptr,                        nullptr,                        nullptr,                     &threshold,             nullptr,                  nullptr                            },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        &globalLPFMorphMenu,         &lpfModeMenu,           &globalLPFResMenu,        &globalLPFFreqMenu                 },
    {nullptr,                 nullptr,                 nullptr,                        nullptr,                        &globalHPFMorphMenu,         &hpfModeMenu,           &globalHPFResMenu,        &globalHPFFreqMenu                 },
    {&sidechainReleaseMenu,   &sidechainSyncMenu,      &globalSidechainVolumeMenu,     &sidechainAttackMenu,           &sidechainShapeMenu,         nullptr,                &bassMenu,                &bassFreqMenu                      },
    {&arpRateMenu,            &arpSyncMenu,            &arpGateMenu,                   &arpOctavesMenu,                &arpPresetModeMenu,          &editNameMenu,          &trebleMenu,              &trebleFreqMenu                    },
    {nullptr,                 nullptr,                 nullptr,                        &modFXTypeMenu,                 &modFXOffsetMenu,            &modFXFeedbackMenu,     &globalModFXDepthMenu,    &globalModFXRateMenu               },
    {nullptr,                 nullptr,                 nullptr,                        &globalReverbSendAmountMenu,    &reverbPanMenu,              &reverbWidthMenu,       &reverbDampingMenu,       &reverbRoomSizeMenu                },
    {&globalDelayRateMenu,    &delaySyncMenu,          &delayAnalogMenu,               &globalDelayFeedbackMenu,       &delayPingPongMenu,          nullptr,                nullptr,                  nullptr                            },
    {nullptr,          	     &spreadVelocityMenu,	  &randomizerLockMenu,            &randomizerNoteProbabilityMenu,        nullptr,                     nullptr,                nullptr,                  nullptr                            },
};

deluge::vector<HorizontalMenu*> horizontalMenusChainForSound = {
    &recorderMenu, &soundMasterMenu,
	&sourceMenuGroup, &voiceMenuGroup, &envMenuGroup, &lfoMenuGroup,
	&filtersMenuGroup, &eqMenu, &modFXMenu,
	&reverbMenuGroup, &delayMenu, &soundDistortionMenu,
	&sidechainMenu, &audioCompMenu, &stutterMenu,
	&arpMenuGroup, &randomizerMenu
};

deluge::vector<HorizontalMenu*> horizontalMenusChainForKit = {
	&kitClipMasterMenu,
	&globalFiltersMenuGroup, &globalEQMenu, &globalModFXMenu,
	&globalReverbMenuGroup, &globalDelayMenu, &globalDistortionMenu,
	&globalSidechainMenu, &audioCompMenu, &stutterMenu,
	&arpMenuGroupKit, &randomizerMenu
};

deluge::vector<HorizontalMenu*> horizontalMenusChainForSong = {
	&songMasterMenu,
	&globalFiltersMenuGroup, &globalEQMenu, &globalModFXMenu,
	&globalReverbMenuGroup, &globalDelayMenu, &globalDistortionMenu,
	&audioCompMenu, &stutterMenu
};

deluge::vector<HorizontalMenu*> horizontalMenusChainForAudioClip = {
	&audioClipMasterMenu, &audioClipSampleMenu,
	&globalFiltersMenuGroup, &eqMenu, &globalModFXMenu,
	&globalReverbMenuGroup, &globalDelayMenu, &audioClipDistortionMenu,
	&globalSidechainMenu, &audioCompMenu, &stutterMenu
};

deluge::vector<HorizontalMenu*> horizontalMenusChainForMidiOrCv = {
	&arpMenuGroupMIDIOrCV, &randomizerMenu
};

filter::FilterContainer lpfContainer{{&lpfFreqMenu, &lpfResMenu}, &lpfMorphMenu};
filter::FilterContainer hpfContainer{{&hpfFreqMenu, &hpfResMenu}, &hpfMorphMenu};
filter::FilterContainer globalLpfContainer{{&globalLPFFreqMenu, &globalLPFResMenu}, &globalLPFMorphMenu};
filter::FilterContainer globalHpfContainer{{&globalHPFFreqMenu, &globalHPFResMenu}, &globalHPFMorphMenu};
deluge::vector<HorizontalMenuContainer*> horizontalMenuContainers{&lpfContainer, &hpfContainer, &globalLpfContainer, &globalHpfContainer};

//clang-format on

void setCvNumberForTitle(int32_t num)
{
    num += 1;
    cvSubmenu.format(num);
    cvVoltsMenu.format(num);
    cvTransposeMenu.format(num);
}

MenuItem* legacyShortcutFallback(const MenuItem* item) {
    return (item == &saturationMenu) ? &clippingMenu : nullptr;
}

} // namespace deluge::gui
