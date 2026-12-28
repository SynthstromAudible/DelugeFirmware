#include "gui/ui/menu_view_of.h"

#include "definitions_cxx.hpp"
#include "ports/view.h"
#include "project/clip_address.h"
#include "project/setting_group.h"
#include "project/track_kind.h"

#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/views/automation_root.h"

#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/view_state.h"
#include "util/functions.h"

namespace deluge::gui {

deluge::ui::scenes::services::MenuView menuViewOf(::Clip* clip) {
	deluge::ui::scenes::services::MenuView view;
	if (clip == nullptr || clip->output == nullptr || !clip->output->id()) {
		return view;
	}
	view.clip = project::ClipAddress{clip->id()};
	view.track = project::TrackAddress{*clip->output->id()};
	view.audio_clip = clip->type == ClipType::AUDIO;
	view.kind = trackKindOf(clip->output->type).value_or(project::TrackKind::SYNTH);
	if (clip->type == ClipType::INSTRUMENT) {
		auto* instrumentClip = static_cast<InstrumentClip*>(clip);
		view.affect_entire = instrumentClip->affectEntire;
		if (clip->output->type == OutputType::KIT) {
			const Drum* selected = static_cast<Kit*>(clip->output)->selected_drum();
			if (selected != nullptr && selected->id()) {
				view.selected_row = *selected->id();
				view.selected_row_type = selected->type;
				if (const NoteRow* row = instrumentClip->getNoteRowForDrum(const_cast<Drum*>(selected))) {
					view.row_in_clip = true;
					view.selected_note_row = row->row_id();
				}
			}
		}
	}
	return view;
}

deluge::ui::scenes::menu::RootView menuRootView() {
	using deluge::ui::scenes::menu::RootView;
	if (!deluge::ports::view::root_kind()) {
		return RootView::Other;
	}
	switch (deluge::gui::ui::shellRootView.getUIType()) {
	case UIType::SESSION:
		return RootView::Session;
	case UIType::ARRANGER:
		return RootView::Arranger;
	case UIType::INSTRUMENT_CLIP:
		return RootView::InstrumentClip;
	case UIType::AUDIO_CLIP:
		return RootView::AudioClip;
	case UIType::AUTOMATION:
		return RootView::Automation;
	case UIType::KEYBOARD_SCREEN:
		return RootView::Keyboard;
	case UIType::PERFORMANCE:
		return RootView::Performance;
	default:
		return RootView::Other;
	}
}

deluge::ui::scenes::menu::MenuContext::RootGreyout menuRootGreyout() {
	using RootGreyout = deluge::ui::scenes::menu::MenuContext::RootGreyout;
	if (!deluge::ports::view::root_kind()) {
		return RootGreyout::Menu;
	}
	switch (deluge::gui::ui::shellRootView.getUIType()) {
	case UIType::KEYBOARD_SCREEN:
		return RootGreyout::Nothing;
	case UIType::AUTOMATION:
		return automation_in_automation_editor() ? RootGreyout::Nothing : RootGreyout::SpareSidebar;
	case UIType::INSTRUMENT_CLIP:
		return RootGreyout::InstrumentClip;
	default:
		return RootGreyout::Menu;
	}
}

} // namespace deluge::gui
