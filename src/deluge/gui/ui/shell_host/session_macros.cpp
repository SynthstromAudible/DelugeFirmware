#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "ui/scenes/services/macro_cell.h"
#include "ui/widgets/grid/columns.h"

#include <optional>
#include <utility>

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
	return &currentSong->project.arrangement.session_macros[y];
}

/// The clip a macro names, or none the song holds (`gui/views/view.cpp`'s `macroClip`).
::Clip* macro_clip(const deluge::project::SessionMacro& m) {
	return m.clip_id ? currentSong->clipForId(*m.clip_id) : nullptr;
}

/// The song's macros, read and run as `View::renderMacros` and `View::activateMacro` do.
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
		// `View::activateMacro`, with the two buttons it reads given by the press.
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
			if (::Clip* next = view.findNextClipForOutput(output); next != nullptr) {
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
		deluge::project::SessionMacro& m = currentSong->project.arrangement.session_macros[y];
		m.kind = deluge::project::SessionMacroKind::CLIP_LAUNCH;
		m.clip_id = clip->id();
		m.output_id = currentSong->outputIdFor(*clip->output);
		m.section = clip->section();
	}

	void cycle_kind(uint8_t y) override {
		// Its second press on the same pad.
		if (currentSong == nullptr || y >= kSlots) {
			return;
		}
		deluge::project::SessionMacro& m = currentSong->project.arrangement.session_macros[y];
		int32_t kind = std::to_underlying(m.kind) + 1;
		if (kind == std::to_underlying(deluge::project::SessionMacroKind::NUM_KINDS)) {
			kind = 0;
		}
		m.kind = static_cast<deluge::project::SessionMacroKind>(kind);
	}
};

} // namespace

deluge::ui::scenes::bind::SessionMacros& session_macros() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostSessionMacros host;
	return host;
}

RGB session_macro_pad(uint8_t y, bool held) {
	return deluge::ui::widgets::grid::macro_colour(
	    deluge::ui::scenes::services::macro_cell(session_macros().macro(y), deluge::gui::ui::armFlashOn(), held), false,
	    false);
}

} // namespace deluge::gui::shell_host
