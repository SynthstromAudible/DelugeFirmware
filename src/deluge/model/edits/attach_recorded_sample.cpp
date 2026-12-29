#include "model/edits/attach_recorded_sample.h"
#include "instruments/classic/state_access.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/set_source_ranges.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/source_bridge.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/source_resources.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"

import std.compat;

import deluge.base.text.number_format;
import deluge.serialization.value;

namespace deluge::edits {

Error AttachRecordedSample::apply(Context& ctx) {
	::Sound* sound = deluge::bridge::soundAt(ctx.song, slot_);
	::Sample* take = deluge::bridge::residentSample(path_);
	if (sound == nullptr || take == nullptr || source_ >= kNumSources
	    || range_ >= sound->sourceResources[source_].ranges.size()) {
		return Error::UNSPECIFIED;
	}
	SetEngineSetting type{slot_, "osc" + deluge::base::text::int_text(source_ + 1) + "/type",
	                      deluge::serialization::Value::make_text("sample")};
	if (const Error error = type.apply(ctx); error != Error::NONE) {
		return error;
	}
	// The record names the take, its zone the whole take with no loop, as a file the user picks with none in it; the
	// engine follows the record and binds the take
	std::vector<deluge::instruments::classic::state::SourceRange> ranges = deluge::instruments::classic::source_ranges(
	    sound->state(), static_cast<deluge::instruments::classic::SourceId>(source_));
	if (range_ >= ranges.size()) {
		return Error::UNSPECIFIED;
	}
	ranges[range_].file_path = take->filePath;
	ranges[range_].zone = {.start = 0, .end = take->lengthInSamples, .loop_start = 0, .loop_end = 0};
	SetSourceRanges set{slot_, source_, std::move(ranges)};
	return set.apply(ctx);
}

} // namespace deluge::edits
