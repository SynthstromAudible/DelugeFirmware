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
#include "ports/status_pad.h"

#include "definitions_cxx.hpp"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/shell_guest_knobs.h"
#include "ports/view.h"
#include "project/launch_style.h"
#include "project/mapping_table.h"
#include "storage/flash_storage.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"

import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.sidebar;
import deluge.ui.shell.gesture;

namespace deluge::ports {
namespace {
deluge::ui::widgets::grid::LaunchStyle launch_style(project::LaunchStyle style) {
	switch (style) {
	case project::LaunchStyle::FILL:
		return deluge::ui::widgets::grid::LaunchStyle::Fill;
	case project::LaunchStyle::ONCE:
		return deluge::ui::widgets::grid::LaunchStyle::Once;
	default:
		return deluge::ui::widgets::grid::LaunchStyle::Default;
	}
}
} // namespace

deluge::ui::widgets::grid::StatusPad status_pad_of(const Clip& clip, bool allow_midi_flash) {
	const deluge::ui::scenes::services::MidiLearn& learn = gui::ui::sharedMidiLearn();
	const bool audio = clip.type == ClipType::AUDIO;
	return {
	    .active = clip.activeIfNoSolo,
	    .soloing_or_armed_solo = clip.soloingInSessionMode || clip.armState == ArmState::ON_TO_SOLO,
	    .armed = clip.armState != ArmState::OFF,
	    .armed_for_recording = clip.armedForRecording,
	    .wants_linear_record = const_cast<Clip&>(clip).wantsToBeginLinearRecording(currentSong),
	    .overdub_clone = audio && static_cast<const AudioClip&>(clip).overdubsShouldCloneOutput,
	    .any_soloing = currentSong != nullptr && currentSong->getAnyClipsSoloing(),
	    .arm_flash_on = gui::ui::sharedGlobalControls().clip_arm_flash_on(),
	    .midi_flash_on = learn.flash_on(),
	    .allow_midi_flash = allow_midi_flash,
	    .viewing_record_arming = deluge::ports::view::held(deluge::ui::shell::Gesture::ViewingRecordArming),
	    .blink_on = false,
	    .has_midi_command = clip.muteMIDICommand.containsSomething(),
	    .midi_learn_selected = learn.pressed().mapping == project::MappingTarget{project::ClipMuteTarget{clip.id()}},
	    .launch = launch_style(clip.launchStyle()),
	};
}

deluge::ui::widgets::grid::StatusColours status_colours() {
	deluge::ui::widgets::grid::StatusColours colours = deluge::ui::widgets::grid::kDefaultStatusColours;
	const auto chosen = [](FlashStorage::PadColourSlot slot) {
		return deluge::ui::gfx::colors::kPadChoices[FlashStorage::padColours[slot]];
	};
	colours.active = chosen(FlashStorage::PAD_COLOUR_ACTIVE);
	colours.stopped = chosen(FlashStorage::PAD_COLOUR_STOPPED);
	colours.solo = chosen(FlashStorage::PAD_COLOUR_SOLOED);
	colours.fill = chosen(FlashStorage::PAD_COLOUR_FILL);
	colours.once = chosen(FlashStorage::PAD_COLOUR_ONCE);
	return colours;
}

} // namespace deluge::ports
