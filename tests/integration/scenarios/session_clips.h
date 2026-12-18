#pragma once

/// @file
/// @brief The session's clip gestures as the scenarios drive them: a clip made, removed, cloned or converted through
/// the
///        host's model (`model/session/session_model.h`), at the rows layout's row as the press named it, which the
///        legacy session view once offered the scenarios as its own members.

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/session/session_model.h"
#include "model/song/song.h"

#include <cstdint>

namespace deluge::storage {
struct AcquireResult;
}

namespace scenario_session {

/// @brief The session index the rows layout's row @p yDisplay names.
[[nodiscard]] inline int32_t row_index(int32_t yDisplay) {
	return yDisplay + currentSong->persistentView.songViewYScroll;
}

/// @brief A clip of @p type on a new track at row @p yDisplay, a synth or kit on the preset @p acquired holds.
/// @return The clip, or null when it could not be made.
[[nodiscard]] inline Clip* new_instrument_clip(OutputType type, int32_t yDisplay,
                                               const deluge::storage::AcquireResult* acquired) {
	const auto made = deluge::model::session_model::create_instrument_clip(type, row_index(yDisplay), acquired);
	return made ? *made : nullptr;
}

/// @brief An audio clip on a new audio track at row @p yDisplay.
/// @return The clip, or null when it could not be made.
[[nodiscard]] inline Clip* new_audio_clip(int32_t yDisplay) {
	const auto made = deluge::model::session_model::create_audio_clip(row_index(yDisplay));
	return made ? *made : nullptr;
}

/// @brief A clip of @p type at row @p yDisplay, audio or instrument (`createNewClip` in the rows layout).
/// @return The clip, or null when it could not be made.
[[nodiscard]] inline Clip* new_clip(OutputType type, int32_t yDisplay,
                                    const deluge::storage::AcquireResult* acquired = nullptr) {
	return type == OutputType::AUDIO ? new_audio_clip(yDisplay) : new_instrument_clip(type, yDisplay, acquired);
}

/// @brief @p clip deleted from the session, as its delete gesture does.
inline void remove_clip(Clip* clip) {
	if (clip != nullptr) {
		(void)deluge::model::session_model::remove_clip(*clip, false);
	}
}

/// @brief The clip on row @p yDisplayFrom cloned onto row @p yDisplayTo, as the rows' clone gesture does.
inline void clone_clip(uint8_t yDisplayFrom, uint8_t yDisplayTo) {
	const int32_t from = row_index(yDisplayFrom);
	auto& clips = currentSong->live.clips.session_clips;
	if (from < 0 || from >= static_cast<int32_t>(clips.size())) {
		return;
	}
	(void)deluge::model::session_model::clone_rows(*clips[from], row_index(yDisplayTo), yDisplayTo < yDisplayFrom);
}

/// @brief @p clip, an instrument clip, made an audio clip, as Convert to Audio does.
inline void convert_to_audio(Clip* clip) {
	if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
		(void)deluge::model::session_model::convert_to_audio(*clip);
	}
}

} // namespace scenario_session
