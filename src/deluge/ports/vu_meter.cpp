#include "ports/vu_meter.h"

#include "ports/knob_focus.h"
#include "processing/engines/audio_engine.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/vu_meter.h"

import std.compat;
import deluge.ui.widgets.grid.columns;

namespace deluge::ports {
namespace {

using deluge::ui::scenes::bind::VuLevels;

/// @brief Main's `View::potentiallyRenderVUMeter` and its `renderedVUMeter`, the levels taken once a frame.
class HostVuMeterImpl final : public HostVuMeter {
public:
	[[nodiscard]] bool shows() const override {
		return knob_focus().vu_meter && (knob_mode() == 0 || (knobs_on_clip_context() && drawn_));
	}

	[[nodiscard]] bool takes_pads() const override { return knob_focus().vu_meter && knob_mode() == 0; }

	std::optional<std::pair<int32_t, int32_t>> sample() override {
		drawn_ = shows();
		if (!drawn_) {
			taken_.reset();
			return std::nullopt;
		}
		taken_ = now();
		return std::pair{deluge::ui::widgets::grid::vu_max_row(taken_->left),
		                 deluge::ui::widgets::grid::vu_max_row(taken_->right)};
	}

	[[nodiscard]] std::optional<VuLevels> levels() const override {
		if (!shows()) {
			return std::nullopt;
		}
		return taken_.has_value() ? taken_ : std::optional{now()};
	}

	void reset() override {
		drawn_ = false;
		taken_.reset();
	}

	[[nodiscard]] bool drawn() const override { return drawn_; }

private:
	[[nodiscard]] static VuLevels now() {
		return {.left = AudioEngine::approxRMSLevel.l, .right = AudioEngine::approxRMSLevel.r};
	}

	bool drawn_ = false;
	std::optional<VuLevels> taken_;
};

} // namespace

HostVuMeter& vu_meter() {
	static HostVuMeterImpl meter;
	return meter;
}

} // namespace deluge::ports
