/// @file
/// @brief The performance scene's song params, read and written as `PerformanceView`'s `getParameterValue` and
///        `setParameterValue` do.

#include "ui/scenes/bind/ports/performance_params.h"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/setting_names.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/performance_params.h"
#include "gui/ui/ui.h"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/control_write.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_collection.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/plugin_id.h"
#include "processing/players/playing_value.h"
#include "project/param_address.h"
#include "ui/controls/knob_focus.h"

#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "modulation/action/action_type.h"
#include "project/param_address.h"
import std.compat;

namespace deluge::gui::shell_host {
namespace {

/// Are the gold knobs on the song, which the performance view's columns act on?
bool knobs_on_song() {
	return std::holds_alternative<deluge::ui::controls::SongFocus>(deluge::gui::shell_host::knob_focus().owner);
}

/// The song's param @p id's lane; none when the song has none.
std::optional<deluge::bridge::LaneTarget> song_param(deluge::plugin::ParamId id) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(
	    *currentSong,
	    {.owner = deluge::project::OwnerId::song(), .space = deluge::project::ParamSpace::ENGINE, .id = id});
	return lane && lane->auto_param != nullptr ? lane : std::nullopt;
}

class HostPerformanceParams final : public deluge::ui::scenes::bind::PerformanceParams {
public:
	[[nodiscard]] std::optional<int32_t> knob_pos(deluge::plugin::ParamId id) const override {
		const std::optional<deluge::bridge::LaneTarget> param = song_param(id);
		if (!param || !knobs_on_song()) {
			return std::nullopt;
		}
		const int32_t value =
		    deluge::players::valuePossiblyAtPos(*param, deluge::gui::shell_host::mod_pos()); // what plays, or the lane
		return deluge::modulation::params::knob_pos_for(param->kind, param->param_id, value);
	}

	bool set_knob_pos(deluge::plugin::ParamId id, int32_t knob_pos) override {
		const std::optional<deluge::bridge::LaneTarget> param = song_param(id);
		if (!param || !knobs_on_song()) {
			return false;
		}
		const int32_t value = deluge::modulation::params::value_for_knob(param->kind, param->param_id, knob_pos);
		// A pad's write is the live value's: the song's own param, at the view's region
		(void)deluge::model::control_write(
		    *currentSong,
		    {.address = deluge::bridge::addressOf(deluge::project::OwnerId::song(), param->kind, param->param_id),
			 .value = value,
			 .source = deluge::model::ControlSource::Performance},
		    {.region_length = static_cast<int32_t>(deluge::gui::shell_host::mod_length()),
			 .performance = true,
			 .region_pos = static_cast<int32_t>(deluge::gui::shell_host::mod_pos())});
		return true;
	}

	void close_step() override {
		// `PerformanceView::logPerformanceViewPress`'s close: the step a press's param writes joined ends with it.
		if (Action* action = actionLogger.firstAction[BEFORE];
		    action != nullptr && action->type == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE) {
			actionLogger.closeAction(action->type);
		}
	}

	void fold_writes(bool on) override {
		if (on) {
			fold_from_ = actionLogger.firstAction[BEFORE];
			folding_ = true;
			return;
		}
		if (std::exchange(folding_, false)) {
			actionLogger.fold_steps_since(fold_from_);
		}
	}

	void stutter(bool on) override {
		(void)deluge::bridge::stutterAt(*currentSong, {.owner = deluge::project::OwnerId::song()}, on);
	}

	[[nodiscard]] bool stuttering() const override { return isUIModeActive(UI_MODE_STUTTERING); }

	[[nodiscard]] std::string_view name(deluge::plugin::ParamId id) const override {
		if (currentSong == nullptr) {
			return {};
		}
		// The song's own filter modes name its filter params, as `PerformanceView::songParamName` does.
		const deluge::effects::FilterState& filter = currentSong->live.master_channel.binding().effects().filter;
		return deluge::l10n::get(deluge::l10n::param_name(deluge::plugin::kGlobalEffectable, id,
		                                                  {.lpf_mode = filter.lpf_mode, .hpf_mode = filter.hpf_mode}));
	}

	[[nodiscard]] bool quantized_stutter(deluge::plugin::ParamId id) const override {
		return id == deluge::host::chains::param::kStutterRate && knobs_on_song()
		       && currentSong->live.master_channel.binding().effects().stutter.quantized;
	}

	[[nodiscard]] uint32_t undo_generation() const override { return actionLogger.revertGeneration(); }

	[[nodiscard]] int32_t display_value(deluge::plugin::ParamId id, int32_t knob_pos) const override {
		// main's `View::calculateKnobPosForDisplay`: the number the param's flags give its knob position.
		const deluge::plugin::ParamInfo* info = deluge::plugin::find_param(deluge::host::chains::kParams, id);
		return deluge::plugin::knob_display_number(info != nullptr ? info->flags : deluge::plugin::ParamFlags{},
		                                           knob_pos + kKnobPosOffset);
	}

private:
	const Action* fold_from_ = nullptr; ///< The newest step when fold_writes was turned on
	bool folding_ = false;
};

} // namespace

deluge::ui::scenes::bind::PerformanceParams& performance_params() {
	static constinit HostPerformanceParams host;
	return host;
}

} // namespace deluge::gui::shell_host
