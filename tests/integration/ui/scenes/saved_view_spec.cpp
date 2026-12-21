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
/// @brief The view a song file records: `inArrangementView`, the current clip's `beingEdited` or `selected`, and the
///        preview picture, which the save asks the UI for through `storage::save::saved_view()`. The port's examples
///        use a source of their own; the UI's examples save the song from each root view, with a UI over it and with
///        the save browser up, and read the same three facts back out of the file.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/led/pad_leds.h"
#include "integration/scenarios/drivers/driver.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "storage/save/view_record.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "util/c_string.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace save = deluge::storage::save;
namespace session_rig = deluge::ui::test::session;
using deluge::ui::gfx::Color;

constexpr std::size_t kCurrent = 3;

[[nodiscard]] int yes(bool v) {
	return v ? 1 : 0;
}

/// @return The clips that carry a mark the current clip carries when @p on.
std::vector<std::size_t> current_if(bool on) {
	return on ? std::vector<std::size_t>{kCurrent} : std::vector<std::size_t>{};
}

/// @brief What a song file says of the view.
struct Recorded {
	bool arrangement = false;
	/// The clips carrying each mark, by their place in the file.
	std::vector<std::size_t> being_edited;
	std::vector<std::size_t> selected;
	std::string preview;
};

/// @return The string value of `"key"` in @p text, or empty.
std::string string_after(const std::string& text, std::string_view key) {
	const std::size_t at = text.find("\"" + std::string{key} + "\"");
	if (at == std::string::npos) {
		return {};
	}
	const std::size_t open = text.find('"', at + key.size() + 2);
	const std::size_t close = open == std::string::npos ? open : text.find('"', open + 1);
	return close == std::string::npos ? std::string{} : text.substr(open + 1, close - open - 1);
}

/// @brief The current song as a save writes it, read for the view.
Recorded recorded() {
	static std::array<char, 1 << 20> buffer{};
	const long length = deluge::scenarios::driver::saveSongCapture(*currentSong, buffer.data(), buffer.size());
	const std::string text = length > 0 ? std::string{buffer.data(), static_cast<std::size_t>(length)} : std::string{};
	Recorded out;
	out.arrangement = text.find("\"inArrangementView\"") != std::string::npos;
	out.preview = string_after(text, "preview");
	// Each clip's attributes open with `isPlaying`, so the marks up to the next belong to the clip it opens
	std::size_t clip = 0;
	std::size_t from = text.find("\"isPlaying\"");
	while (from != std::string::npos) {
		const std::size_t next = text.find("\"isPlaying\"", from + 1);
		const std::string part = text.substr(from, next == std::string::npos ? std::string::npos : next - from);
		if (part.find("\"beingEdited\"") != std::string::npos) {
			out.being_edited.push_back(clip);
		}
		if (part.find("\"selected\"") != std::string::npos) {
			out.selected.push_back(clip);
		}
		++clip;
		from = next;
	}
	return out;
}

using Picture = std::array<std::array<Color, kDisplayWidth + kSideBarWidth>, kDisplayHeight>;

/// @brief A picture no two pads of which are alike.
Picture picture(uint8_t seed) {
	Picture out{};
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			out[y][x] = Color{.r = static_cast<uint8_t>(seed + y * 7),
			                  .g = static_cast<uint8_t>(seed + x * 5),
			                  .b = static_cast<uint8_t>(seed + y * 11 + x)};
		}
	}
	return out;
}

/// @return @p pic as the song file writes a preview: three hex bytes a pad, row by row.
std::string hex_of(const Picture& pic) {
	std::string out;
	for (const auto& row : pic) {
		for (Color pad : row) {
			for (int32_t colour = 0; colour < 3; colour++) {
				char buffer[3];
				byteToHex(pad[colour], buffer);
				out += buffer;
			}
		}
	}
	return out;
}

/// @brief Puts @p pic where the pads' picture of the song is kept.
void put_image_store(const Picture& pic) {
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			PadLEDs::imageStore[y][x] = pic[y][x];
		}
	}
}

/// @brief Puts @p pic on the pads.
void put_image(const Picture& pic) {
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			PadLEDs::image[y][x] = pic[y][x];
		}
	}
}

save::SavedView g_reported;

save::SavedView reported() {
	return g_reported;
}

/// @brief Takes the UIs down after each example and puts the UI's source of the saved view back.
struct Guard {
	Guard() { deluge::gui::shell_host::installEngineHost(); }
	Guard(const Guard&) = delete;
	Guard& operator=(const Guard&) = delete;
	~Guard() {
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		g_reported = {};
		deluge::gui::shell_host::installEngineHost();
	}
};

/// @brief A UI that is no view: what a menu or a browser is to the root under it.
class OverUI final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override {}
	UIType getUIType() override { return UIType::NONE; }
};

OverUI g_over;

/// @brief The song's eight clips, `kCurrent` the current one.
Clip* use_current_clip() {
	Clip* clip = currentSong->live.clips.session_clips[kCurrent];
	currentSong->setCurrentClip(clip);
	return clip;
}

/// @brief What lies over the root when the song is saved.
enum class Over : uint8_t { Nothing, AnotherUI, SaveBrowser };

/// @brief A root view the user can save from, and what its file says.
struct Root {
	std::string_view name;
	std::function<void()> open;
	bool arrangement;
	bool clip_view;
};

void open_automation(deluge::ui::scenes::bind::AutomationEntry::From from) {
	deluge::ui::scenes::bind::AutomationEntry entry{};
	entry.from = from;
	automation_set_entry(entry);
}

const std::vector<Root>& roots() {
	using From = deluge::ui::scenes::bind::AutomationEntry::From;
	static const std::vector<Root> all{
	    {"session view", [] { setRootUILowLevel(&sessionView); }, false, false},
	    {"arranger", [] { setRootUILowLevel(&arrangerView); }, true, false},
	    {"instrument clip view", [] { setRootUILowLevel(&instrumentClipRootView()); }, false, true},
	    {"audio clip view", [] { setRootUILowLevel(&audioClipView); }, false, true},
	    {"keyboard", [] { setRootUILowLevel(&keyboardScreen); }, false, true},
	    {"automation over a clip", [] { open_automation(From::CLIP); }, false, true},
	    {"automation over the arranger", [] { open_automation(From::ARRANGEMENT); }, false, false},
	    {"performance view", [] { setRootUILowLevel(&performanceView); }, false, false},
	};
	return all;
}

void lay_over(Over over) {
	if (over == Over::AnotherUI) {
		(void)openUI(&g_over);
	}
	else if (over == Over::SaveBrowser) {
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Save);
	}
}

} // namespace

// clang-format off
describe saved_view_port("the song's saved view comes from the source the UI installs", $ {
	it("writes the arrangement view, the current clip as being edited, and the source's preview", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		const Picture pic = picture(1);
		g_reported = {.in_arrangement_view = true, .clip_view_root = true, .preview = pic};
		save::set_saved_view_source(&reported);
		const Recorded saved = recorded();
		expect(yes(saved.arrangement)).to_equal(1);
		expect(saved.being_edited).to_equal(std::vector<std::size_t>{kCurrent});
		expect(saved.selected).to_equal(std::vector<std::size_t>{});
		expect(saved.preview).to_equal(hex_of(pic));
	});

	it("writes the current clip as selected where the root is no clip view, and no arrangement view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		g_reported = {.in_arrangement_view = false, .clip_view_root = false, .preview = picture(2)};
		save::set_saved_view_source(&reported);
		const Recorded saved = recorded();
		expect(yes(saved.arrangement)).to_equal(0);
		expect(saved.being_edited).to_equal(std::vector<std::size_t>{});
		expect(saved.selected).to_equal(std::vector<std::size_t>{kCurrent});
	});

	it("writes the view the song was loaded in where the source reports no root view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		save::set_saved_view_source(&reported);
		currentSong->runtimeView.inClipMinderViewOnLoad = true;
		expect(recorded().being_edited).to_equal(std::vector<std::size_t>{kCurrent});
		currentSong->runtimeView.inClipMinderViewOnLoad = false;
		expect(recorded().selected).to_equal(std::vector<std::size_t>{kCurrent});
	});

	it("writes no arrangement view, a blank preview and the loaded view with no source installed", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		save::set_saved_view_source(nullptr);
		put_image_store(picture(3));
		currentSong->runtimeView.inClipMinderViewOnLoad = true;
		const Recorded saved = recorded();
		expect(yes(saved.arrangement)).to_equal(0);
		expect(saved.being_edited).to_equal(std::vector<std::size_t>{kCurrent});
		expect(saved.preview).to_equal(hex_of(Picture{}));
		currentSong->runtimeView.inClipMinderViewOnLoad = false;
		expect(recorded().selected).to_equal(std::vector<std::size_t>{kCurrent});
	});
});

describe saved_view_ui("the UI reports the view the user is in", $ {
	it("saves each root view with the arrangement and the current clip as it was", _ {
		for (const Root& root : roots()) {
			Guard guard;
			session_rig::Rig r{session_rig::SongKind::EightClips};
			use_current_clip();
			root.open();
			const Recorded saved = recorded();
			expect(yes(saved.arrangement)).to_equal(yes(root.arrangement), std::string{root.name});
			expect(saved.being_edited).to_equal(current_if(root.clip_view), std::string{root.name});
			expect(saved.selected).to_equal(current_if(!root.clip_view), std::string{root.name});
		}
	});

	it("saves the root under a UI, and under the save browser, as it saves the root alone", _ {
		for (const Over over : {Over::AnotherUI, Over::SaveBrowser}) {
			for (const Root& root : roots()) {
				Guard guard;
				session_rig::Rig r{session_rig::SongKind::EightClips};
				use_current_clip();
				root.open();
				lay_over(over);
				const std::string name = std::string{root.name} + (over == Over::AnotherUI ? " under a UI" : " under the browser");
				const Recorded saved = recorded();
				expect(yes(saved.arrangement)).to_equal(yes(root.arrangement), name);
				expect(saved.being_edited).to_equal(current_if(root.clip_view), name);
				expect(saved.selected).to_equal(current_if(!root.clip_view), name);
			}
		}
	});

	it("saves the pads' picture of the song as it stands at the save", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		setRootUILowLevel(&sessionView);
		const Picture pic = picture(4);
		put_image_store(pic);
		expect(recorded().preview).to_equal(hex_of(pic));
	});

	it("saves the picture the pads showed as the save browser opened", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		setRootUILowLevel(&sessionView);
		const Picture shown = picture(5);
		put_image(shown);
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Save);
		put_image(picture(6)); // the browser draws over the pads
		expect(recorded().preview).to_equal(hex_of(shown));
	});

	it("saves no arrangement view and the loaded view with no root view on screen", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		use_current_clip();
		nullifyUIs();
		currentSong->runtimeView.inClipMinderViewOnLoad = true;
		const Recorded saved = recorded();
		expect(yes(saved.arrangement)).to_equal(0);
		expect(saved.being_edited).to_equal(std::vector<std::size_t>{kCurrent});
	});
});
// clang-format on

DELUGE_SPEC(saved_view_spec, saved_view_port, saved_view_ui)
