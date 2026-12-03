/// @file
/// @brief The host's `ArrangementScroll`: the song's arrangement navigation and follow mode written as the arranger's
///        own scroll and CROSS_SCREEN arms write them, which call the same functions, so each write has one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_follow.h"
#include "gui/views/arranger_view.h"
#include "hid/led/indicator_leds.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"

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
	const bool rows_move = currentSong->persistentView.arrangementYScroll != y_scroll;
	set_arrangement_navigation_keeping_rows(x_scroll, x_zoom, y_scroll);
	if (rows_move) {
		arrangerView.repopulateOutputsOnScreen(false); // the arranger's rows follow; its caller repaints
	}
}

void set_arrangement_navigation_keeping_rows(int32_t x_scroll, uint32_t x_zoom, int32_t y_scroll) {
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
		arrangerView.reassessWhetherDoingAutoScroll();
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
