#include "model/edits/set_setting.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/setting_projection.h"
#include "project/setting_group.h"
import std;
import deluge.serialization.value;

namespace deluge::edits {

Error SetSetting::apply(Context& ctx) {
	// The value it replaces: a projection whose follow-ups start from the engine's state before the change (a row's
	// play position) reads it there, since an engine that reads the record would already see the new one.
	const std::optional<deluge::serialization::Value> previous =
	    deluge::project::read_setting(ctx.model, address_, path_);
	const bool held = deluge::project::holds_setting(ctx.model, address_, path_);
	const deluge::project::SettingRecordSnapshot before =
	    deluge::project::snapshot_setting_record(ctx.model, address_, deluge::edits::recorder());
	if (address_.group == deluge::project::SettingGroupId::CLIP_ARP) {
		// A clip's arp record seeded from the arp it plays, in this Edit's frame (the clip's step holds the seed); the
		// snapshot above is from before it, so a refusal puts back a record the clip did not hold
		deluge::bridge::seedArpRecordAt(ctx.song, address_);
	}
	if (!deluge::project::write_setting(ctx.model, address_, path_, value_, deluge::edits::recorder())) {
		(void)deluge::project::restore_setting_record(ctx.model, address_, before, deluge::edits::recorder());
		return Error::UNSPECIFIED;
	}
	const Error projected =
	    deluge::bridge::projectSetting(ctx.song, address_, path_, previous ? &*previous : nullptr, &value_);
	if (projected != Error::NONE) {
		// The engine took nothing (an owner of a kind the setting is not for): the record keeps what it held, and a
		// value it left to the track stays left. A record a write may reshape past its path (an arp's) is put back
		// whole.
		if (deluge::project::restore_setting_record(ctx.model, address_, before, deluge::edits::recorder())) {}
		else if (!held) {
			deluge::project::forget_setting(ctx.model, address_, path_, deluge::edits::recorder());
		}
		else if (previous) {
			(void)deluge::project::write_setting(ctx.model, address_, path_, *previous, deluge::edits::recorder());
		}
	}
	return projected;
}

} // namespace deluge::edits
