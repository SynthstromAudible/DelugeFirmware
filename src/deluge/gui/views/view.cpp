/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "gui/views/view.h"
#include "base/notify/dirty_set.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/views/instrument_clip_root.h"
#include "model/edits/param_address_for.h"
#include "model/fx/song_stutter.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_held.h"
#include "project/edit_keep_alive.h"

#include "board_controls.hpp"
#include "definitions_cxx.hpp"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/pad_colour.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load/preset_acquirer.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/edits/clip_edits.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "plugin/types/arp_rhythm.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/etl_string.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/note_editor_open.h"
#include "util/sound_menu_open.h"
#include <iterator>
#include <optional>
#include <printf/printf.h>

namespace params = deluge::modulation::params;
using namespace deluge;
using namespace gui;

View view{};

View::View() = default;
