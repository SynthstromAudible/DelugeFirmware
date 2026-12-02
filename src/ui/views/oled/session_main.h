#pragma once
#include "ui/views/oled/clip_name.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/frame.h"

#include <string_view>
#include <variant>

namespace deluge::ui::views::oled {

/// @brief Main's resting session screen: the tempo top right with the metronome before it, the song's name in the
///        title face (UNSAVED for an unsaved song), centred or scrolling, and the root note and scale below.
struct SessionResting {
	std::string_view tempo;
	std::string_view song_name; ///< empty for an unsaved song
	std::string_view root_and_scale;
};

/// @brief A notice main draws over the cleared screen in its popup-looking box: the launch countdown ("Bars
///        Remaining: 2"), the loops remaining with a hold up, "Resampling will end...".
struct SessionNotice {
	std::string_view text;
};

/// @brief What the session's screen shows: resting, a held clip's track and clip names, or a notice.
using SessionMain = std::variant<SessionResting, ClipNameScreen, SessionNotice>;

/// @brief Draw main's session screen.
/// @param name_scroll The title's side-scroll (resting's song name, or the held clip's track name).
/// @param info_scroll The held clip's info line's side-scroll.
void session_main(widgets::oled::OledFrame& f, const SessionMain& d, widgets::core::ScrollText& name_scroll,
                  widgets::core::ScrollText& info_scroll);

} // namespace deluge::ui::views::oled
