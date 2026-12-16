#include "model/edits/set_setting.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "project/setting_group.h"
#include "serialization/value.h"
#include <optional>

namespace deluge::edits {

Error SetSetting::apply(Context& ctx) {
	// The value it replaces: a projection whose follow-ups start from the engine's state before the change (a row's
	// play position) reads it there, since an engine that reads the record would already see the new one.
	const std::optional<deluge::serialization::Value> previous =
	    deluge::project::read_setting(ctx.model, address_, path_);
	const bool held = deluge::project::holds_setting(ctx.model, address_, path_);
	const deluge::project::SettingRecordSnapshot before = deluge::project::snapshot_setting_record(ctx.model, address_);
	if (!deluge::project::write_setting(ctx.model, address_, path_, value_)) {
		return Error::UNSPECIFIED;
	}
	const Error projected =
	    deluge::bridge::projectSetting(ctx.song, address_, path_, previous ? &*previous : nullptr, &value_);
	if (projected != Error::NONE) {
		// The engine took nothing (an owner of a kind the setting is not for): the record keeps what it held, and a
		// value it left to the track stays left. A record a write may reshape past its path (an arp's) is put back
		// whole.
		if (deluge::project::restore_setting_record(ctx.model, address_, before)) {}
		else if (!held) {
			deluge::project::forget_setting(ctx.model, address_, path_);
		}
		else if (previous) {
			(void)deluge::project::write_setting(ctx.model, address_, path_, *previous);
		}
	}
	return projected;
}

} // namespace deluge::edits
