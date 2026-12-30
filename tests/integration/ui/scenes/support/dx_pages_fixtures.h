#pragma once

/// @file
/// @brief The fixtures of the DX7 menu pages: a runtime feature held for one example, the keyboard screen as the root
///        on the isomorphic layout, the patches the parameter page is drawn over and the keyboard layouts the
///        breakpoint pad is asked over.

#include "app/hosts.h"
#include "model/clip/instrument_clip.h"
#include "model/settings/runtime_feature_settings.h"
#include "ports/view.h"
#include "project/keyboard_state.h"
#include "support/root_view_is.h"
#include "support/shell_reach.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

#include "model/song/song.h"
#include "ui/scenes/root_kinds.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace deluge::ui::scenes::spec::dxpages {

/// @brief A runtime feature set for one example, put back as it was after.
struct Feature {
	RuntimeFeatureSettingType type;
	uint32_t saved;
	Feature(RuntimeFeatureSettingType t, uint32_t value) : type(t), saved(runtimeFeatureSettings.get(t)) {
		runtimeFeatureSettings.set(t, value);
	}
	~Feature() { runtimeFeatureSettings.set(type, saved); }
	Feature(const Feature&) = delete;
	Feature& operator=(const Feature&) = delete;
};

/// @brief The keyboard screen as the root UI on the isomorphic layout, over the rig's clip, put back after.
struct IsomorphicRoot {
	std::optional<deluge::ports::view::RootKind> saved = deluge::ui::scenes::spec::app_root_kind();
	/// The keyboard the ports read as the root, as legacy's is set below.
	deluge::ui::scenes::spec::RootAs keyboard_root{deluge::ui::scenes::keyboard::kKeyboardSceneKind};
	InstrumentClip* clip;
	deluge::project::KeyboardState saved_state;
	explicit IsomorphicRoot(InstrumentClip* c) : clip(c), saved_state(c->keyboardState) {
		currentSong->setCurrentClip(clip);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		clip->keyboardState.layout = deluge::project::KeyboardLayout::Isomorphic;
	}
	~IsomorphicRoot() {
		clip->keyboardState = saved_state;
		if (saved) {
			deluge::app::seat_root(*saved);
		}
	}
	IsomorphicRoot(const IsomorphicRoot&) = delete;
	IsomorphicRoot& operator=(const IsomorphicRoot&) = delete;
};

} // namespace deluge::ui::scenes::spec::dxpages
