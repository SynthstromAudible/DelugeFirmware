// Track Link's edits of a param: under the flag a control's turn moves its track's baseline, and every clip of the
// track follows, keeping its offset and its curve. A turn recording into a clip, the stutter rate under a quantized
// stutter, and the song's own params edit the clip as they do unlinked. A sweep is one undo step; undoing it after a
// preset save moved the baseline moves every clip back by what the turn did.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_effect.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "playback/playback_handler.h"
#include "ports/host_ports.h"
#include "ports/knob_focus.h"
#include "ports/session_root.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_output.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "support/held_gestures.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"

#include "support/layered_songs.h"
#include "support/played_automation.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.serialization.value;
import deluge.ui.shell.gesture;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
namespace chains = deluge::host::chains;
using deluge::ui::controls::Resolution;

namespace {

/// Clip 2's filter frequency: 0x01000000 over the track's 0x20000000, ramping to 0x30000000 over the clip.
constexpr const char* kAutomated = R"(lpfFrequency="0x2100000021000000000000003000000080000300")";

/// @p clips loaded as layered::load() loads them, on the session view: undo opens steps only on a root view.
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

project::ParamAddress lpf_of(const project::OwnerId& owner, const Clip* clip) {
	return {.owner = owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
}

/// A gold knob's turn of @p address to @p value, through the app's sink.
bool turn(const project::ParamAddress& address, int32_t value) {
	return deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
}

/// The value @p address holds: its lane's clip value over its owner's baseline, unclamped; none without a lane.
std::optional<int64_t> held(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr ? std::optional{project::clip_value(project::baseline_for(song.project, address), *lane)}
	                       : std::nullopt;
}

int64_t offset_of(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr ? lane->clip_offset : -1;
}

/// Each node's offset in @p address's lane.
std::vector<int64_t> nodes_of(Song& song, const project::ParamAddress& address) {
	std::vector<int64_t> out;
	if (const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder())) {
		for (const project::RelativeParamNode& node : lane->nodes()) {
			out.push_back(node.offset());
		}
	}
	return out;
}

/// Ends the step a turn opened, as the knob's idle does, so the next turn is a step of its own.
void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

/// Saves and restores the transport and UI state a case changes.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	RecordingMode recording = playbackHandler.recording;
	const deluge::ui::shell::Gestures ui_mode = deluge::ui::scenes::spec::staged();
	~Transport() {
		playbackHandler.playbackState = state;
		playbackHandler.recording = recording;
		deluge::ui::scenes::spec::stage(ui_mode);
	}
};

template <class T>
T* first_output(Song& song, OutputType type) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == type) {
			return static_cast<T*>(output);
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe track_link_params("Track Link (params)", ${
	it("a linked turn moves the baseline and every clip, keeping offsets and curves", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		const project::ParamAddress second = lpf_of(loaded.owner, loaded.clips[1]);
		const std::vector<int64_t> curve = nodes_of(song, second);
		expect(curve.size()).to_equal(std::size_t{2});
		expect(turn(first, 0x30000000)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x30000000);
		expect(held(song, first)).to_equal(std::optional<int64_t>{0x30000000});
		expect(held(song, second)).to_equal(std::optional<int64_t>{0x31000000});
		expect(nodes_of(song, second)).to_equal(curve);
		expect(nodes_of(song, first)).to_equal(std::vector<int64_t>{});
		spec::make_current(nullptr);
	});

	// #5425's linked write notifies the param changed, which redraws the knobs' rings: a baseline move changes what every
	// clip of the track plays, so the knobs on any of them redraw (v10 'turned')
	it("a linked turn redraws the knobs on each of the track's clips", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		const auto armed_by = [&](Clip* knobs_on, int32_t value) {
			deluge::ports::focus_knobs_on(knobs_on, false);
			spec::forget_played_automation();
			expect(turn(first, value)).to_be_true();
			return spec::played_automation_arms_show();
		};
		expect(armed_by(loaded.clips[0], 0x30000000)).to_equal(true);
		expect(armed_by(loaded.clips[1], 0x34000000)).to_equal(true);
		deluge::ports::release_knobs();
		spec::make_current(nullptr);
	});

	it("unlinked, the same turn edits the clip", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		expect(turn(first, 0x30000000)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x20000000);
		expect(offset_of(song, first)).to_equal(int64_t{0x10000000});
		expect(held(song, lpf_of(loaded.owner, loaded.clips[1]))).to_equal(std::optional<int64_t>{0x21000000});
		spec::make_current(nullptr);
	});

	it("a sweep is one undo step and undo restores the baseline", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		end_step();
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		const project::ParamAddress second = lpf_of(loaded.owner, loaded.clips[1]);
		for (const int32_t value : {0x24000000, 0x28000000, 0x30000000}) {
			expect(turn(first, value)).to_be_true();
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x20000000);
		expect(std::pair{held(song, first), held(song, second)})
		    .to_equal(std::pair{std::optional<int64_t>{0x20000000}, std::optional<int64_t>{0x21000000}});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x30000000);
		expect(std::pair{held(song, first), held(song, second)})
		    .to_equal(std::pair{std::optional<int64_t>{0x30000000}, std::optional<int64_t>{0x31000000}});
		spec::make_current(nullptr);
	});

	it("records automation into a recording clip, not the baseline", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		Clip& clip = *loaded.clips[0];
		const Transport saved;
		clip.armedForRecording = true;
		clip.activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
		const project::ParamAddress first = lpf_of(loaded.owner, &clip);
		(void)turn(first, 0x30000000);
		deluge::modulation::commitRecording(song); // the take's values land in the clip's lane
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x20000000);
		expect(nodes_of(song, first).empty()).to_equal(false);
		clip.armedForRecording = false;
		spec::make_current(nullptr);
	});

	it("while another clip records, a linked turn moves the baseline", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		Clip& recording = *loaded.clips[1];
		Clip& turned = *loaded.clips[0];
		const Transport saved;
		recording.armedForRecording = true;
		turned.armedForRecording = false; // a clip is armed until told otherwise
		recording.activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		(void)turn(first, 0x30000000);
		deluge::modulation::commitRecording(song);
		expect(std::pair{song.project.baselines.param(loaded.owner, ip::kLpfFrequency), nodes_of(song, first).empty()})
		    .to_equal(std::pair{0x30000000, true});
		recording.armedForRecording = false;
		turned.armedForRecording = true;
		spec::make_current(nullptr);
	});

	it("the quantized stutter's rate edits the clip; a free stutter's the baseline", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const project::ParamAddress rate{.owner = loaded.owner,
		                                 .space = project::ParamSpace::ENGINE,
		                                 .id = ip::kStutterRate,
		                                 .clip_id = loaded.clips[0]->id()};
		const int32_t baseline = song.project.baselines.param(loaded.owner, ip::kStutterRate);
		const Transport saved;
		const auto owner = deluge::model::owner_of(*loaded.synth);
		using deluge::serialization::Value;
		deluge::edits::changeEffect(song, owner, "stutter/useSongStutter", Value::make_integer(0));
		deluge::edits::changeEffect(song, owner, "stutter/quantized", Value::make_integer(1));
		deluge::ui::scenes::spec::stage({});
		expect(deluge::bridge::stutterAt(song, rate, true)).to_be_true();
		const int64_t before = offset_of(song, rate);
		expect(turn(rate, 0x10000000)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kStutterRate)).to_equal(baseline);
		expect(offset_of(song, rate)).not_().to_equal(before);
		expect(deluge::bridge::stutterAt(song, rate, false)).to_be_true();
		deluge::edits::changeEffect(song, owner, "stutter/quantized", Value::make_integer(0));
		end_step();
		expect(turn(rate, 0x08000000)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kStutterRate)).not_().to_equal(baseline);
		spec::make_current(nullptr);
	});

	it("the song's params are never linked", _ {
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
			link(song, *output);
		}
		const project::ParamAddress volume{
		    .owner = project::OwnerId::song(), .space = project::ParamSpace::ENGINE, .id = chains::param::kVolume};
		const int32_t baseline = project::baseline_for(song.project, volume);
		expect(turn(volume, 0x10000000)).to_be_true();
		expect(project::baseline_for(song.project, volume)).to_equal(baseline);
		expect(held(song, volume)).to_equal(std::optional<int64_t>{0x10000000});
		spec::make_current(nullptr);
	});

	it("an audio clip's turn moves its track's baseline", _ {
		Song* song = spec::load_song(fixture("AUDIO_LAYERED.XML"));
		expect(song).not_().to_be_null();
		if (song == nullptr) {
			return;
		}
		spec::make_current(song);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		auto* audio = first_output<Output>(*song, OutputType::AUDIO);
		Clip* clip = nullptr;
		for (Clip* c : clips_of(*song, audio)) {
			clip = c;
		}
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		link(*song, *audio);
		const project::ParamAddress volume{.owner = project::OwnerId::clip(clip->id()),
		                                   .space = project::ParamSpace::ENGINE,
		                                   .id = chains::param::kVolume};
		const project::OwnerId track = project::OwnerId::instrument(*audio->id());
		const int64_t offset = offset_of(*song, volume);
		expect(turn(volume, 0x10000000)).to_be_true();
		expect(offset_of(*song, volume)).to_equal(offset);
		expect(song->project.baselines.param(track, chains::param::kVolume)).to_equal(0x10000000);
		expect(held(*song, volume)).to_equal(std::optional<int64_t>{int64_t{0x10000000} + offset});
		spec::make_current(nullptr);
	});

	context("on a kit", _ {
		/// The doubled kit fixture, current; its kit and its two clips.
		struct KitSong {
			Song* song = nullptr;
			Kit* kit = nullptr;
			std::vector<Clip*> clips;
		};
		const auto load_kit = [] {
			KitSong out;
			out.song = spec::load_song(doubled_kit_song());
			if (out.song == nullptr) {
				return out;
			}
			spec::make_current(out.song);
			deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
			out.kit = first_output<Kit>(*out.song, OutputType::KIT);
			out.clips = clips_of(*out.song, out.kit);
			return out;
		};

		it("a kit row turn moves that drum in every kit clip", _ {
			KitSong k = load_kit();
			expect(k.clips.size()).to_equal(std::size_t{2});
			if (k.kit == nullptr) {
				return;
			}
			Drum* drum = nullptr;
			for (Drum* each : k.kit->drums()) {
				drum = drum != nullptr ? drum : each;
			}
			if (k.clips.size() != 2 || drum == nullptr || !drum->id()) {
				return;
			}
			Song& song = *k.song;
			link(song, *k.kit);
			const project::OwnerId owner = project::OwnerId::drum(*drum->id());
			const project::ParamAddress a = lpf_of(owner, k.clips[0]);
			const project::ParamAddress b = lpf_of(owner, k.clips[1]);
			const std::pair offsets{offset_of(song, a), offset_of(song, b)};
			expect(turn(a, 0x30000000)).to_be_true();
			expect(std::pair{offset_of(song, a), offset_of(song, b)}).to_equal(offsets);
			expect(song.project.baselines.param(owner, ip::kLpfFrequency)).to_equal(0x30000000);
			expect(std::pair{held(song, a), held(song, b)})
			    .to_equal(std::pair{std::optional<int64_t>{int64_t{0x30000000} + offsets.first},
			                        std::optional<int64_t>{int64_t{0x30000000} + offsets.second}});
			spec::make_current(nullptr);
		});

		it("Affect Entire moves each drum's own baseline", _ {
			KitSong k = load_kit();
			if (k.clips.size() != 2 || k.kit == nullptr) {
				return;
			}
			Song& song = *k.song;
			link(song, *k.kit);
			std::vector<Drum*> drums;
			for (Drum* drum : k.kit->drums()) {
				if (drum->type == DrumType::SOUND && drum->id()) {
					drums.push_back(drum);
				}
			}
			expect(drums.size()).to_equal(std::size_t{2});
			if (drums.size() != 2) {
				return;
			}
			std::vector<std::pair<int64_t, int64_t>> offsets;
			for (Drum* drum : drums) {
				const project::OwnerId owner = project::OwnerId::drum(*drum->id());
				offsets.emplace_back(offset_of(song, lpf_of(owner, k.clips[0])), offset_of(song, lpf_of(owner, k.clips[1])));
			}
			const bind::Addresses where{
			    .slot = project::SlotAddress{project::SlotAddress::Kind::DRUM, *drums[0]->id()},
			    .kit_output = *k.kit->id(),
			    .affect_entire = true,
			    .clip = project::ClipAddress{k.clips[0]->id()}};
			constexpr bind::Target kLpf{.kind = bind::Target::Kind::PARAM, .param = ip::kLpfFrequency};
			expect(deluge::ports::host_ports().writes->write(
			           {.target = kLpf, .where = where, .param_value = 0x30000000}))
			    .to_be_true();
			for (std::size_t i = 0; i < drums.size(); i++) {
				const project::OwnerId owner = project::OwnerId::drum(*drums[i]->id());
				expect(std::pair{offset_of(song, lpf_of(owner, k.clips[0])), offset_of(song, lpf_of(owner, k.clips[1]))})
				    .to_equal(offsets[i]);
				expect(song.project.baselines.param(owner, ip::kLpfFrequency)).to_equal(0x30000000);
			}
			end_step();
			spec::make_current(nullptr);
		});

		it("a kit FX turn moves the kit's", _ {
			KitSong k = load_kit();
			if (k.clips.size() != 2 || k.kit == nullptr) {
				return;
			}
			Song& song = *k.song;
			link(song, *k.kit);
			const project::OwnerId owner = project::OwnerId::instrument(*k.kit->id());
			const auto at = [&](const Clip* clip) {
				return project::ParamAddress{.owner = owner,
				                             .space = project::ParamSpace::ENGINE,
				                             .id = chains::param::kLpfFrequency,
				                             .clip_id = clip->id()};
			};
			const std::pair offsets{offset_of(song, at(k.clips[0])), offset_of(song, at(k.clips[1]))};
			expect(turn(at(k.clips[0]), 0x30000000)).to_be_true();
			expect(std::pair{offset_of(song, at(k.clips[0])), offset_of(song, at(k.clips[1]))}).to_equal(offsets);
			expect(song.project.baselines.param(owner, chains::param::kLpfFrequency)).to_equal(0x30000000);
			spec::make_current(nullptr);
		});
	});

	it("undoing a linked edit after a preset save moves values by what it did", _ {
		// Clip 2 at 0x7FFF0000 is saved: the baseline becomes its value
		Loaded loaded = open({lpf(0x20000000), lpf(0x7FFF0000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{3});
		if (loaded.clips.size() != 3) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const project::ParamAddress first = lpf_of(loaded.owner, loaded.clips[0]);
		const project::ParamAddress third = lpf_of(loaded.owner, loaded.clips[2]);
		expect(turn(first, 0x10000000)).to_be_true();
		end_step();
		// Clip 3 is past the range: its offset alone holds what it can't play
		project::DocAutoParam* far = song.project.resolve_param(third, deluge::edits::recorder());
		expect(far).not_().to_be_null();
		if (far == nullptr) {
			return;
		}
		far->clip_offset = 0x7FFFFFFF;
		expect(turn(first, 0x20000000)).to_be_true();
		end_step();
		expect(held(song, lpf_of(loaded.owner, loaded.clips[1]))).to_equal(std::optional<int64_t>{0x7FFF0000});
		(void)save_preset(*loaded.synth, *loaded.clips[1], OutputType::SYNTH);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x7FFF0000);
		const std::optional<int64_t> first_saved = held(song, first);
		const std::optional<int64_t> third_saved = held(song, third);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(held(song, first)).to_equal(std::optional<int64_t>{*first_saved - 0x10000000});
		expect(held(song, lpf_of(loaded.owner, loaded.clips[1]))).to_equal(std::optional<int64_t>{0x6FFF0000});
		expect(held(song, third)).to_equal(std::optional<int64_t>{*third_saved - 0x10000000});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(held(song, first)).to_equal(first_saved);
		expect(held(song, third)).to_equal(third_saved);
		spec::make_current(nullptr);
	});
});

// clang-format on

CPPSPEC_SPEC(track_link_params)
