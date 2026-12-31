#include "ui/scenes/bind/ports/session_macros.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/session_macros.h"
#include "gui/views/session_root.h"
#include "model/action/step_label.h"
#include "model/clip/clip.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/session_macro_edits.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/session.h"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/macro_cell.h"
#include "ui/widgets/grid/columns.h"

#include "definitions_cxx.hpp"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/session_macros.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::MacroFact;
using deluge::ui::scenes::bind::MacroKind;
using deluge::ui::scenes::bind::MacroPress;

/// The macro in slot @p y of the current song, or none past the eight.
const deluge::project::SessionMacro* slot(uint8_t y) {
	if (currentSong == nullptr || y >= deluge::ui::scenes::bind::SessionMacros::kSlots) {
		return nullptr;
	}
	return &currentSong->project.session_macros.get()->slots[y];
}

/// The clip a macro names, or none the song holds.
::Clip* macro_clip(const deluge::project::SessionMacro& m) {
	return m.clip_id ? currentSong->clipForId(*m.clip_id) : nullptr;
}

/// The song's macros, read and run as main's `View::renderMacros` and `View::activateMacro` do.
class HostSessionMacros final : public deluge::ui::scenes::bind::SessionMacros {
public:
	[[nodiscard]] MacroFact macro(uint8_t y) const override {
		const deluge::project::SessionMacro* m = slot(y);
		if (m == nullptr) {
			return {};
		}
		using deluge::project::SessionMacroKind;
		switch (m->kind) {
		case SessionMacroKind::CLIP_LAUNCH: {
			const ::Clip* clip = macro_clip(*m);
			return {.kind = MacroKind::CLIP_LAUNCH,
			        .has_clip = clip != nullptr,
			        .clip_active = clip != nullptr && clip->activeIfNoSolo,
			        .clip_armed = clip != nullptr && clip->armState != ArmState::OFF,
			        .clip = clip != nullptr ? std::optional{deluge::project::ClipAddress{.clip_id = clip->id()}}
			                                : std::nullopt,
			        .output_id = m->output_id,
			        .section = m->section};
		}
		case SessionMacroKind::OUTPUT_CYCLE:
			return {.kind = MacroKind::OUTPUT_CYCLE, .output_id = m->output_id, .section = m->section};
		case SessionMacroKind::SECTION:
			return {.kind = MacroKind::SECTION, .output_id = m->output_id, .section = m->section};
		case SessionMacroKind::NO_MACRO:
		case SessionMacroKind::NUM_KINDS:
			break;
		}
		return {};
	}

	void activate(uint8_t y, MacroPress press) override {
		// main's `View::activateMacro`, with the two buttons it reads given by the press.
		const deluge::project::SessionMacro* m = slot(y);
		if (m == nullptr) {
			return;
		}
		using deluge::project::SessionMacroKind;
		switch (m->kind) {
		case SessionMacroKind::CLIP_LAUNCH: {
			::Clip* clip = macro_clip(*m);
			if (clip == nullptr) {
				break;
			}
			if (press.affect_entire) {
				if (getCurrentClip() != clip) {
					sessionTransitionToViewForClip(clip);
				}
			}
			else {
				session.apply({.kind = playback::LaunchCommand::Kind::TOGGLE,
				               .clip = project::ClipId{clip->id()},
				               .immediate = press.shift,
				               .button_latency = kInternalButtonPressLatency});
			}
			break;
		}
		case SessionMacroKind::OUTPUT_CYCLE: {
			::Output* output = m->output_id ? currentSong->outputForId(*m->output_id) : nullptr;
			if (::Clip* next = next_session_clip_for(output); next != nullptr) {
				session.apply({.kind = playback::LaunchCommand::Kind::TOGGLE,
				               .clip = project::ClipId{next->id()},
				               .immediate = press.shift,
				               .button_latency = kInternalButtonPressLatency});
			}
			break;
		}
		case SessionMacroKind::SECTION:
			session.armSection(m->section, kInternalButtonPressLatency);
			break;
		case SessionMacroKind::NO_MACRO:
		case SessionMacroKind::NUM_KINDS:
			break;
		}
	}

	void assign_clip(uint8_t y, deluge::project::ClipAddress address) override {
		// `SessionView::gridHandlePadsMacros`'s first press on a clip.
		::Clip* clip = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
		if (clip == nullptr || y >= kSlots) {
			return;
		}
		deluge::project::SessionMacro m = currentSong->project.session_macros.get()->slots[y];
		m.kind = deluge::project::SessionMacroKind::CLIP_LAUNCH;
		m.clip_id = clip->id();
		m.output_id = currentSong->outputIdFor(*clip->output);
		m.section = clip->section();
		set_session_macro(y, m);
	}

	void cycle_kind(uint8_t y) override {
		// Its second press on the same pad.
		if (currentSong == nullptr || y >= kSlots) {
			return;
		}
		deluge::project::SessionMacro m = currentSong->project.session_macros.get()->slots[y];
		int32_t kind = std::to_underlying(m.kind) + 1;
		if (kind == std::to_underlying(deluge::project::SessionMacroKind::NUM_KINDS)) {
			kind = 0;
		}
		m.kind = static_cast<deluge::project::SessionMacroKind>(kind);
		set_session_macro(y, m);
	}
};

} // namespace

::Clip* next_session_clip_for(const ::Output* output) {
	const auto& clips = currentSong->live.clips.session_clips;
	const auto is_its = [output](const ::Clip* clip) { return clip->output == output; };
	const auto active =
	    std::ranges::find_if(clips, [&](const ::Clip* clip) { return is_its(clip) && clip->activeIfNoSolo; });
	if (active != clips.end()) {
		if (const auto after = std::find_if(std::next(active), clips.end(), is_its); after != clips.end()) {
			return *after;
		}
	}
	const auto first = std::find_if(clips.begin(), active, is_its);
	return first != active ? *first : nullptr;
}

void set_session_macro(uint8_t y, const deluge::project::SessionMacro& macro) {
	if (currentSong == nullptr) {
		return;
	}
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetSessionMacro edit{y, macro};
	(void)deluge::edits::apply(ctx, edit, deluge::model::StepLabel{.type = ActionType::MISC});
}

deluge::ui::scenes::bind::SessionMacros& session_macros() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostSessionMacros host;
	return host;
}

Color session_macro_pad(uint8_t y, bool held) {
	return deluge::ui::widgets::grid::macro_colour(
	    deluge::ui::scenes::services::macro_cell(session_macros().macro(y), deluge::gui::ui::armFlashOn(), held), false,
	    false);
}

} // namespace deluge::gui::shell_host
