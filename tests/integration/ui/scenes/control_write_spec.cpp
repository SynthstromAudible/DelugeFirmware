// control_write and control_value: one entry for every control's write and read, which resolves the layer the control
// edits (control_layer) and applies that layer's edit — the track's baseline under Track Link, the region a held pad
// or a mod region covers, a take while the clip records, the lane's value otherwise.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/control_layer.h"
#include "model/control_write.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "ports/session_root.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/while_recording.h"

#include "support/layered_songs.h"
#include "support/param_store_digest.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;
using deluge::model::ControlContext;
using deluge::model::ControlSource;
using deluge::model::ControlWrite;

namespace {

Loaded open(const std::vector<std::string>& clips) {
	Loaded loaded = load(clips);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	return loaded;
}

void link(Song& song, const Output& output, bool on = true) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		song.project.output_structure
		    .write(*output.id(), deluge::edits::sink<deluge::project::OutputRecords>(song.project))
		    ->track_link = on;
	}
}

project::ParamAddress lpf_of(const Loaded& loaded, const Clip* clip) {
	return {
	    .owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
}

project::ParamAddress route_of(const Loaded& loaded, const Clip* clip) {
	const auto target = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE);
	return {.owner = loaded.owner,
	        .space = project::ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(PatchSource::Envelope1, target),
	        .clip_id = clip->id()};
}

std::optional<int64_t> held(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr ? std::optional{project::clip_value(project::baseline_for(song.project, address), *lane)}
	                       : std::nullopt;
}

bool automated(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr && !lane->nodes().empty();
}

/// Fill @p clip's set with cables of no route, to a voice's limit.
void fill(Song& song, const Loaded& loaded, const Clip* clip) {
	project::DocParamManager* set = song.project.backed_params.writable(
	    loaded.owner, clip->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(song.project));
	for (uint32_t c = 0; set != nullptr && set->cables.size() < project::kMaxRoutesPerSet; c++) {
		set->cables.push_back({.depth = deluge::plugin::ParamId{0x7F000000u + c}, .polarity = 1});
	}
}

/// Saves and restores the transport a case changes.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	RecordingMode recording = playbackHandler.recording;
	~Transport() {
		playbackHandler.playbackState = state;
		playbackHandler.recording = recording;
	}
};

/// @brief A versioned edit running @p write: its undo is the versions of the records it replaced.
class Run final : public deluge::edits::ReversibleEdit {
public:
	explicit Run(std::function<void(deluge::edits::Context&)> write) : write_{std::move(write)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		write_(ctx);
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::function<void(deluge::edits::Context&)> write_;
};

/// @brief @p edit applied in an undo step of its own.
Error in_new_step(Song& song, deluge::edits::ReversibleEdit& edit) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
}

} // namespace

// clang-format off
describe control_write("control_write", ${
	it("under Track Link a knob's write edits the baseline, in the parameter-change step", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const ControlWrite write{.address = lpf_of(loaded, loaded.clips[0]), .value = 0x30000000,
		                         .source = ControlSource::Knob};
		expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x30000000);
		expect(held(song, lpf_of(loaded, loaded.clips[1]))).to_equal(std::optional<int64_t>{0x30000000});
		const Action* step = actionLogger.firstAction[BEFORE];
		expect(step != nullptr ? std::optional{step->type} : std::nullopt)
		    .to_equal(std::optional{ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE});
		expect(deluge::model::control_value(song, write.address, {}))
		    .to_equal(std::optional<int32_t>{0x30000000});
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
		spec::make_current(nullptr);
	});

	it("a write with a mod region writes the region", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
		const ControlWrite write{.address = lpf, .value = 0x40000000, .source = ControlSource::Knob};
		expect(deluge::model::control_write(song, write, {.region_length = 96, .region_pos = 0}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		expect(automated(song, lpf)).to_equal(true);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		spec::make_current(nullptr);
	});

	it("while the clip records a write records automation into it", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		Clip& clip = *loaded.clips[0];
		const Transport saved;
		clip.armedForRecording = true;
		clip.activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
		const project::ParamAddress lpf = lpf_of(loaded, &clip);
		expect(deluge::model::control_layer(song, lpf, {})).to_equal(deluge::model::ControlLayer::Live);
		const ControlWrite write{.address = lpf, .value = 0x30000000, .source = ControlSource::Knob};
		expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		deluge::modulation::commitRecording(song);
		expect(automated(song, lpf)).to_equal(true);
		spec::make_current(nullptr);
	});

	it("a recording's commit notes no unheld record edit", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		Clip& clip = *loaded.clips[0];
		const Transport saved;
		clip.armedForRecording = true;
		clip.activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
		const project::ParamAddress lpf = lpf_of(loaded, &clip);
		const ControlWrite write{.address = lpf, .value = 0x30000000, .source = ControlSource::Knob};
		expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		deluge::project::reset_unheld_record_edits();
		deluge::modulation::commitRecording(song);
		expect(deluge::project::unheld_record_edits()).to_equal(uint32_t{0});
		spec::make_current(nullptr);
	});

	it("a take between two versioned steps of its clip's params: three undos bring both stores back, none refused", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		Clip& clip = *loaded.clips[0];
		actionLogger.deleteAllLogs();
		const std::string before = deluge::ui::scenes::spec::param_store_digest(song.project);
		const auto cable = [&](uint8_t polarity) {
			return Run{[&, polarity](deluge::edits::Context& ctx) {
				ctx.model.backed_params.write(loaded.owner, clip.id(), deluge::edits::sink<deluge::project::BackedParamRecords>(ctx.model)).cables.push_back(
				    {.depth = deluge::plugin::ParamId{0x7F000000u}, .polarity = polarity});
			}};
		};
		Run first = cable(1);
		expect(in_new_step(song, first)).to_equal(Error::NONE);
		const std::string cabled = deluge::ui::scenes::spec::param_store_digest(song.project);
		{
			const Transport saved;
			clip.armedForRecording = true;
			clip.activeIfNoSolo = true;
			playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			playbackHandler.recording = RecordingMode::NORMAL;
			const ControlWrite write{.address = lpf_of(loaded, &clip), .value = 0x30000000, .source = ControlSource::Knob};
			expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
			deluge::modulation::commitRecording(song);
		}
		const std::string taken = deluge::ui::scenes::spec::param_store_digest(song.project);
		Run second = cable(0);
		expect(in_new_step(song, second)).to_equal(Error::NONE);
		expect(taken).not_().to_equal(cabled); // the take recorded into the lane
		const bool undone = actionLogger.revert(BEFORE, false, false) && actionLogger.revert(BEFORE, false, false)
		                    && actionLogger.revert(BEFORE, false, false);
		expect(std::pair{undone, deluge::ui::scenes::spec::param_store_digest(song.project)})
		    .to_equal(std::pair{true, before});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("an unlinked write sets the lane's value, and the read leaves it to what plays", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress lpf = lpf_of(loaded, loaded.clips[0]);
		const ControlWrite write{.address = lpf, .value = 0x30000000, .source = ControlSource::Menu};
		expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		expect(std::pair{held(song, lpf), automated(song, lpf)})
		    .to_equal(std::pair{std::optional<int64_t>{0x30000000}, false});
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
		spec::make_current(nullptr);
	});

	it("a refused linked write shows too many patch cables", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		fill(song, loaded, loaded.clips[1]);
		spec::PopupCapture popups;
		const ControlWrite write{.address = route_of(loaded, loaded.clips[0]), .value = 0x10000000,
		                         .source = ControlSource::Knob};
		expect(deluge::model::control_write(song, write, {}, deluge::project::WhileRecording::Record)).to_equal(Error::TooManyPatchCables);
		expect(popups.last(spec::PopupEvent::Kind::ERROR_CODE))
		    .to_equal(std::optional<std::string>{std::to_string(static_cast<int32_t>(Error::TooManyPatchCables))});
		spec::make_current(nullptr);
	});

	it("a performance pad's write is the live value's", _ {
		Loaded loaded = open({lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.size() != 1) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress volume =
		    deluge::bridge::addressOf(project::OwnerId::song(), deluge::plugin::ParamKind::UnpatchedGlobal, params::UNPATCHED_VOLUME);
		const ControlContext pad{.performance = true};
		expect(deluge::model::control_layer(song, volume, pad)).to_equal(deluge::model::ControlLayer::Live);
		const ControlWrite write{.address = volume, .value = 0x10000000, .source = ControlSource::Performance};
		expect(deluge::model::control_write(song, write, pad, deluge::project::WhileRecording::Record)).to_equal(Error::NONE);
		expect(held(song, volume)).to_equal(std::optional<int64_t>{0x10000000});
		spec::make_current(nullptr);
	});
});
// clang-format on

CPPSPEC_SPEC(control_write)
