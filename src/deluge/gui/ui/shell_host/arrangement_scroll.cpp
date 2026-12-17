/// @file
/// @brief The host's `ArrangementScroll`: the song's arrangement navigation and follow mode, written through the same
///        functions by every writer, so each write has one copy.

#include "gui/ui/shell_host/arrangement_scroll.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_follow.h"
#include "gui/views/arranger_root.h"
#include "hid/led/indicator_leds.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include <cstdint>

namespace deluge::gui::shell_host {

namespace {

class HostArrangementScroll final : public ui::scenes::bind::ArrangementScroll {
public:
	void set_navigation(ui::scenes::bind::ArrangementNavigation navigation) override {
		set_arrangement_navigation(navigation.x_scroll, navigation.x_zoom, navigation.y_scroll);
	}

	[[nodiscard]] bool follow_mode() const override {
		return currentSong != nullptr && currentSong->persistentView.arrangerAutoScrollModeActive;
	}

	void set_follow_mode(bool on) override { set_arrangement_follow_mode(on); }
};

} // namespace

void set_arrangement_navigation(int32_t x_scroll, uint32_t x_zoom, int32_t y_scroll) {
	if (currentSong == nullptr) {
		return;
	}
	auto& persistent = currentSong->persistentView;
	persistent.xScroll[NAVIGATION_ARRANGEMENT] = x_scroll;
	persistent.xZoom[NAVIGATION_ARRANGEMENT] = x_zoom;
	persistent.arrangementYScroll = y_scroll;
}

void set_arrangement_follow_mode(bool on) {
	if (currentSong == nullptr) {
		return;
	}
	currentSong->persistentView.arrangerAutoScrollModeActive = on;
	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, on);
	if (on) {
		arrangerReassessFollow();
	}
	else {
		gui::shared_arrangement_follow().stop();
	}
}

ui::scenes::bind::ArrangementScroll& arrangement_scroll() {
	static constinit HostArrangementScroll scroll;
	return scroll;
}

} // namespace deluge::gui::shell_host
