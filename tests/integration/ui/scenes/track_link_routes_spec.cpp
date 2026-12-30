// Track Link's edits of a route: under the flag a route's strength is its track's baseline, which every clip plays
// (its own cable over it, or the route it lacks), so a linked edit creates no cable. A route new to the track needs a
// slot in every clip, or changes nothing; a clear needs none, and deletes each cable it leaves without effect, which
// its undo gives back with its polarity. A route the edit creates takes the edited clip's polarity, else the menu's,
// else the baseline's.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "ports/host_ports.h"
#include "ports/session_root.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_output.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"

#include "storage/flash_storage.h"

#include "support/layered_songs.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
using deluge::instruments::classic::patch::CablePolarity;
using deluge::instruments::classic::patch::CableTarget;
using deluge::ui::controls::Resolution;

namespace {

constexpr uint8_t kUnipolar = 0;
constexpr uint8_t kBipolar = 1;
const CableTarget kResonance = CableTarget::param(params::LOCAL_LPF_RESONANCE);

/// Envelope 1 to the filter resonance: a route no clip of the song holds.
deluge::plugin::ParamId route() {
	return deluge::bridge::cable_depth(PatchSource::Envelope1, kResonance);
}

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

project::ParamAddress route_of(const Loaded& loaded, const Clip* clip) {
	return {.owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = route(), .clip_id = clip->id()};
}

bool turn(const project::ParamAddress& address, int32_t value) {
	return deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
}

/// A cable menu's write of @p value to the route in @p clip, offering @p polarity for a cable it creates.
bool menu_write(const Loaded& loaded, const Clip* clip, int32_t value,
                deluge::instruments::classic::Polarity polarity) {
	const bind::Addresses where{.slot = project::SlotAddress{project::SlotAddress::Kind::OUTPUT, *loaded.synth->id()},
	                            .clip = project::ClipAddress{clip->id()}};
	return deluge::ports::host_ports().writes->write({.target = {.kind = bind::Target::Kind::CABLE, .param = route()},
	                                                  .where = where,
	                                                  .param_value = value,
	                                                  .polarity = polarity});
}

project::DocParamManager* set_of(const Loaded& loaded, const Clip* clip) {
	return loaded.song->project.backed_params.writable(
	    loaded.owner, clip->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(loaded.song->project));
}

/// @p clip's own cable of the route, if it holds one.
std::optional<project::DocCable> own_cable(const Loaded& loaded, const Clip* clip) {
	if (const project::DocParamManager* set = set_of(loaded, clip)) {
		for (const project::DocCable& cable : set->cables) {
			if (deluge::bridge::depthOfCableWord(cable.depth) == route()) {
				return cable;
			}
		}
	}
	return std::nullopt;
}

std::size_t cables_in(const Loaded& loaded, const Clip* clip) {
	const project::DocParamManager* set = set_of(loaded, clip);
	return set != nullptr ? set->cables.size() : 0;
}

/// Fill @p clip's set with cables of no route until it holds @p count.
void fill(const Loaded& loaded, const Clip* clip, std::size_t count = project::kMaxRoutesPerSet) {
	project::DocParamManager* set = set_of(loaded, clip);
	for (uint32_t c = 0; set != nullptr && set->cables.size() < count; c++) {
		set->cables.push_back({.depth = deluge::plugin::ParamId{0x7F000000u + c}, .polarity = kBipolar});
	}
}

/// Take @p clip's filler cables out again.
void unfill(const Loaded& loaded, const Clip* clip) {
	if (project::DocParamManager* set = set_of(loaded, clip)) {
		std::erase_if(set->cables, [](const project::DocCable& cable) { return cable.depth.value >= 0x7F000000u; });
	}
}

project::RouteBaseline baseline(const Loaded& loaded) {
	return loaded.song->project.baselines.route(loaded.owner, route());
}

/// Whether @p clip's engine patches the route, once the song's pending structure is followed.
bool plays(const Loaded& loaded, Clip* clip) {
	deluge::modulation::followPendingStructure(*loaded.song).finish();
	PatchCableSet* cables = clip->paramManager.getPatchCableSet();
	return cables != nullptr && cables->getPatchCableIndex(PatchSource::Envelope1, kResonance) != 255;
}

void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

/// @p clip's own cable of the route set to @p polarity in the model, as a menu's polarity edit leaves it.
void set_polarity(const Loaded& loaded, const Clip* clip, uint8_t polarity) {
	if (project::DocParamManager* set = set_of(loaded, clip)) {
		for (project::DocCable& cable : set->cables) {
			if (deluge::bridge::depthOfCableWord(cable.depth) == route()) {
				cable.polarity = polarity;
			}
		}
	}
}

/// The polarity of @p clip's own cable of the route; none where it lacks one.
std::optional<uint8_t> polarity_of(const Loaded& loaded, const Clip* clip) {
	const std::optional<project::DocCable> cable = own_cable(loaded, clip);
	return cable ? std::optional{cable->polarity} : std::nullopt;
}

/// The route's value in @p clip: its own lane's over the baseline, else the baseline's (the route it lacks).
int64_t value_in(const Loaded& loaded, const Clip* clip) {
	const project::DocAutoParam* lane =
	    loaded.song->project.resolve_param(route_of(loaded, clip), deluge::edits::recorder());
	return own_cable(loaded, clip) && lane != nullptr ? project::clip_value(baseline(loaded).amount, *lane)
	                                                  : int64_t{baseline(loaded).amount};
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

constexpr int32_t kStrength = 0x10000000;

/// Three clips of a synth, each its filter at 0x20000000, the synth linked.
Loaded three() {
	Loaded loaded = open({lpf(0x20000000), lpf(0x20000000), lpf(0x20000000)});
	if (loaded.song != nullptr) {
		link(*loaded.song, *loaded.synth);
	}
	return loaded;
}

/// Give @p clip its own cable of the route at @p value (over the baseline as it stands), unlinked.
bool own(Loaded& loaded, Clip* clip, int32_t value, CablePolarity polarity = CablePolarity::Bipolar) {
	link(*loaded.song, *loaded.synth, false);
	const bool made = patch(*loaded.song, loaded.owner, clip, PatchSource::Envelope1, kResonance, value, polarity);
	end_step();
	link(*loaded.song, *loaded.synth);
	return made;
}

/// Route @p depth's address in @p clip.
project::ParamAddress address(const Loaded& loaded, const Clip* clip, deluge::plugin::ParamId depth) {
	return {.owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = depth, .clip_id = clip->id()};
}

int32_t amount(const Loaded& loaded, deluge::plugin::ParamId depth) {
	return loaded.song->project.baselines.route(loaded.owner, depth).amount;
}

/// Whether @p clip's engine patches @p source to @p target, once the song's pending structure is followed.
bool patches(const Loaded& loaded, Clip* clip, PatchSource source, CableTarget target) {
	deluge::modulation::followPendingStructure(*loaded.song).finish();
	PatchCableSet* cables = clip->paramManager.getPatchCableSet();
	return cables != nullptr && cables->getPatchCableIndex(source, target) != 255;
}

} // namespace

// clang-format off
describe track_link_routes("Track Link (routes)", ${
	it("a linked strength edit moves the route in every clip, creating nothing", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		const std::pair before{cables_in(loaded, loaded.clips[0]), cables_in(loaded, loaded.clips[1])};
		expect(turn(route_of(loaded, loaded.clips[0]), 0x20000000)).to_be_true();
		expect(baseline(loaded).amount).to_equal(0x20000000);
		expect(std::pair{cables_in(loaded, loaded.clips[0]), cables_in(loaded, loaded.clips[1])}).to_equal(before);
		expect(std::pair{plays(loaded, loaded.clips[0]), plays(loaded, loaded.clips[1])}).to_equal(std::pair{true, true});
		spec::make_current(nullptr);
	});

	it("refuses a route a full clip has no slot for; a clear needs none", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		fill(loaded, loaded.clips[1]);
		const Action* const newest = actionLogger.firstAction[BEFORE];
		expect(turn(route_of(loaded, loaded.clips[0]), 0x20000000)).to_be_false();
		expect(baseline(loaded).amount).to_equal(0);
		expect(cables_in(loaded, loaded.clips[1])).to_equal(std::size_t{project::kMaxRoutesPerSet});
		expect(actionLogger.firstAction[BEFORE]).to_equal(newest);
		unfill(loaded, loaded.clips[1]);
		expect(turn(route_of(loaded, loaded.clips[0]), 0x20000000)).to_be_true();
		end_step();
		fill(loaded, loaded.clips[1], project::kMaxRoutesPerSet - 1);
		expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
		expect(baseline(loaded).amount).to_equal(0);
		spec::make_current(nullptr);
	});

	it("a linked clear deletes the cables it leaves without effect, and its undo gives them back", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		expect(turn(route_of(loaded, loaded.clips[0]), 0x20000000)).to_be_true();
		end_step();
		// Clip 1's own cable holds the baseline's strength; clip 2's 0x100 over it
		link(song, *loaded.synth, false);
		expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::Envelope1, kResonance, 0x20000000, CablePolarity::Unipolar)).to_be_true();
		expect(patch(song, loaded.owner, loaded.clips[1], PatchSource::Envelope1, kResonance, 0x20000100)).to_be_true();
		end_step();
		link(song, *loaded.synth);
		expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
		end_step();
		expect(own_cable(loaded, loaded.clips[0]).has_value()).to_equal(false);
		expect(own_cable(loaded, loaded.clips[1]).has_value()).to_equal(true);
		expect(undo()).to_be_true();
		expect(baseline(loaded).amount).to_equal(0x20000000);
		const std::optional<project::DocCable> back = own_cable(loaded, loaded.clips[0]);
		expect(back.has_value()).to_equal(true);
		expect(back ? back->polarity : kBipolar).to_equal(kUnipolar);
		spec::make_current(nullptr);
	});

	context("a route the edit creates", _ {
		it("takes the edited clip's polarity", _ {
			Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			Song& song = *loaded.song;
			expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::Envelope1, kResonance, 0x08000000, CablePolarity::Unipolar)).to_be_true();
			end_step();
			link(song, *loaded.synth);
			expect(menu_write(loaded, loaded.clips[0], 0x20000000, deluge::instruments::classic::Polarity::Bipolar)).to_be_true();
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{0x20000000, kUnipolar});
			spec::make_current(nullptr);
		});

		it("takes the menu's where the edited clip lacks it", _ {
			Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			const std::size_t before = cables_in(loaded, loaded.clips[0]);
			expect(menu_write(loaded, loaded.clips[0], 0x20000000, deluge::instruments::classic::Polarity::Unipolar)).to_be_true();
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{0x20000000, kUnipolar});
			expect(cables_in(loaded, loaded.clips[0])).to_equal(before);
			spec::make_current(nullptr);
		});

		it("takes the baseline's from a knob, which offers none, a clear having kept it", _ {
			Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			expect(menu_write(loaded, loaded.clips[0], 0x20000000, deluge::instruments::classic::Polarity::Unipolar)).to_be_true();
			end_step();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			expect(turn(route_of(loaded, loaded.clips[1]), 0x10000000)).to_be_true();
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{0x10000000, kUnipolar});
			spec::make_current(nullptr);
		});
	});

	it("a cable menu edit under link changes the baseline, not the clip", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		expect(patch(song, loaded.owner, loaded.clips[0], PatchSource::Envelope1, kResonance, 0x08000000)).to_be_true();
		end_step();
		const project::DocAutoParam* lane = song.project.resolve_param(route_of(loaded, loaded.clips[0]), deluge::edits::recorder());
		const int64_t offset = lane != nullptr ? lane->clip_offset : -1;
		link(song, *loaded.synth);
		expect(menu_write(loaded, loaded.clips[0], 0x10000000, deluge::instruments::classic::Polarity::Bipolar)).to_be_true();
		expect(baseline(loaded).amount).to_equal(0x10000000);
		lane = song.project.resolve_param(route_of(loaded, loaded.clips[0]), deluge::edits::recorder());
		expect(lane != nullptr ? lane->clip_offset : -1).to_equal(offset);
		spec::make_current(nullptr);
	});

	it("reading a route the clip lacks under link makes no cable", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		const std::size_t before = cables_in(loaded, loaded.clips[1]);
		(void)deluge::ports::host_ports().controls_sink->make_param(route_of(loaded, loaded.clips[1]));
		expect(cables_in(loaded, loaded.clips[1])).to_equal(before);
		link(*loaded.song, *loaded.synth, false);
		expect(deluge::ports::host_ports().controls_sink->make_param(route_of(loaded, loaded.clips[1]))).to_be_true();
		expect(cables_in(loaded, loaded.clips[1])).to_equal(before + 1);
		spec::make_current(nullptr);
	});

	context("#5425's route tests", _ {
		it("LinkedEditCreatesTheRouteInEveryClip", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			for (Clip* clip : loaded.clips) {
				expect(std::pair{plays(loaded, clip), value_in(loaded, clip)}).to_equal(std::pair{true, int64_t{kStrength}});
			}
			expect(undo()).to_be_true();
			expect(baseline(loaded).amount).to_equal(0);
			expect(plays(loaded, loaded.clips[1])).to_equal(false);
			spec::make_current(nullptr);
		});

		it("ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			fill(loaded, loaded.clips[1]);
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength / 2)).to_be_false();
			expect(baseline(loaded).amount).to_equal(kStrength);
			expect(cables_in(loaded, loaded.clips[1])).to_equal(std::size_t{project::kMaxRoutesPerSet});
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			expect(baseline(loaded).amount).to_equal(0);
			spec::make_current(nullptr);
		});

		it("ClearingARouteWithoutABaselineSlotNeedsNone", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			for (Clip* clip : loaded.clips) {
				fill(loaded, clip);
			}
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			spec::make_current(nullptr);
		});

		it("UndoingALinkedClearRestoresTheDeletedPolarities", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[1], kStrength, CablePolarity::Unipolar)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			expect(polarity_of(loaded, loaded.clips[1])).to_equal(std::optional<uint8_t>{});
			expect(undo()).to_be_true();
			expect(baseline(loaded).amount).to_equal(kStrength);
			expect(std::pair{polarity_of(loaded, loaded.clips[1]), baseline(loaded).polarity})
			    .to_equal(std::pair{std::optional<uint8_t>{kUnipolar}, kBipolar});
			spec::make_current(nullptr);
		});

		it("UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[0], kStrength)).to_be_true();
			expect(own(loaded, loaded.clips[2], kStrength)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::array{own_cable(loaded, loaded.clips[0]).has_value(), own_cable(loaded, loaded.clips[1]).has_value(),
			                  own_cable(loaded, loaded.clips[2]).has_value()})
			    .to_equal(std::array{true, false, true});
			expect(redo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, own_cable(loaded, loaded.clips[0]).has_value()})
			    .to_equal(std::pair{0, false});
			spec::make_current(nullptr);
		});

		it("UndoingALinkedClearWithoutASlotForTheRouteIsRefused", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[1], kStrength)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			// Clip 2 fills the slot its deleted cable held
			fill(loaded, loaded.clips[1]);
			expect(undo()).to_be_false();
			expect(std::pair{baseline(loaded).amount, own_cable(loaded, loaded.clips[1]).has_value()})
			    .to_equal(std::pair{0, false});
			unfill(loaded, loaded.clips[1]);
			expect(undo()).to_be_true();
			expect(own_cable(loaded, loaded.clips[1]).has_value()).to_equal(true);
			spec::make_current(nullptr);
		});

		it("UndoingAStrengthChangeThroughZeroRestoresPolarities", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[1], kStrength, CablePolarity::Unipolar)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), -kStrength)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, polarity_of(loaded, loaded.clips[1])})
			    .to_equal(std::pair{kStrength, std::optional<uint8_t>{kUnipolar}});
			spec::make_current(nullptr);
		});

		it("UndoingALinkedClearRebindsARouteWhichKeptItsOffset", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[1], kStrength + kStrength / 2)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			expect(own_cable(loaded, loaded.clips[1]).has_value()).to_equal(true);
			expect(undo()).to_be_true();
			expect(value_in(loaded, loaded.clips[1])).to_equal(int64_t{kStrength + kStrength / 2});
			spec::make_current(nullptr);
		});

		it("TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[0], kStrength)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[1]), 2 * kStrength)).to_be_true();
			expect(std::array{value_in(loaded, loaded.clips[0]), value_in(loaded, loaded.clips[1])})
			    .to_equal(std::array{int64_t{3} * kStrength, int64_t{2} * kStrength});
			spec::make_current(nullptr);
		});

		it("ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[0], kStrength, CablePolarity::Bipolar)).to_be_true();
			expect(menu_write(loaded, loaded.clips[1], kStrength, deluge::instruments::classic::Polarity::Unipolar)).to_be_true();
			expect(std::pair{polarity_of(loaded, loaded.clips[0]), baseline(loaded).polarity})
			    .to_equal(std::pair{std::optional<uint8_t>{kBipolar}, kUnipolar});
			spec::make_current(nullptr);
		});

		it("ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[0], kStrength, CablePolarity::Unipolar)).to_be_true();
			expect(menu_write(loaded, loaded.clips[0], 2 * kStrength, deluge::instruments::classic::Polarity::Bipolar)).to_be_true();
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{2 * kStrength, kUnipolar});
			spec::make_current(nullptr);
		});

		it("UndoingALinkedEditRestoresTheBaselinePolarity", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[0], kStrength, CablePolarity::Unipolar)).to_be_true();
			(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{kStrength, kUnipolar});
			set_polarity(loaded, loaded.clips[0], kBipolar);
			end_step();
			expect(turn(route_of(loaded, loaded.clips[0]), 2 * kStrength)).to_be_true();
			expect(baseline(loaded).polarity).to_equal(kBipolar);
			expect(undo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, baseline(loaded).polarity}).to_equal(std::pair{kStrength, kUnipolar});
			spec::make_current(nullptr);
		});

		it("UndoingAStrengthEditLeavesAPolaritySavedSince", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(menu_write(loaded, loaded.clips[1], kStrength, deluge::instruments::classic::Polarity::Unipolar)).to_be_true();
			end_step();
			expect(turn(route_of(loaded, loaded.clips[1]), 2 * kStrength)).to_be_true();
			end_step();
			expect(baseline(loaded).polarity).to_equal(kUnipolar);
			// Clip 1 holds the route bipolar, and its preset is saved
			expect(own(loaded, loaded.clips[0], 2 * kStrength, CablePolarity::Bipolar)).to_be_true();
			(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
			expect(baseline(loaded).polarity).to_equal(kBipolar);
			// Undo the patch, then the strength edit: the polarity saved since stays
			expect(undo()).to_be_true();
			expect(undo()).to_be_true();
			expect(baseline(loaded).polarity).to_equal(kBipolar);
			spec::make_current(nullptr);
		});

		it("RestoringAPolarityUpdatesTheActiveClip", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			Clip* a = loaded.clips[0];
			loaded.song->setCurrentClip(a);
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, a, kStrength, CablePolarity::Unipolar)).to_be_true();
			expect(turn(route_of(loaded, a), 0)).to_be_true();
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			// The engine of the clip playing, read without following the song's pending structure
			PatchCableSet* cables = a->paramManager.getPatchCableSet();
			const uint8_t c = cables != nullptr ? cables->getPatchCableIndex(PatchSource::Envelope1, kResonance) : 255;
			expect(c != 255 ? std::optional{static_cast<int>(cables->patchCables[c].polarity)} : std::nullopt)
			    .to_equal(std::optional{static_cast<int>(Polarity::Unipolar)});
			spec::make_current(nullptr);
		});

		it("UndoingAnActionWhichSwappedRoutesInAFullClip", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			const CableTarget hpf = CableTarget::param(params::LOCAL_HPF_FREQ);
			const deluge::plugin::ParamId second = deluge::bridge::cable_depth(PatchSource::LfoGlobal1, kResonance);
			const deluge::plugin::ParamId added = deluge::bridge::cable_depth(PatchSource::Envelope1, hpf);
			Clip* a = loaded.clips[0];
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			expect(turn(address(loaded, a, second), kStrength)).to_be_true();
			end_step();
			// Clip 1's own cables and the two routes it lacks fill it
			fill(loaded, a, project::kMaxRoutesPerSet - 2);
			expect(turn(route_of(loaded, a), 0)).to_be_true();
			expect(turn(address(loaded, a, added), kStrength)).to_be_true();
			expect(turn(address(loaded, a, second), 0)).to_be_true();
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::array{amount(loaded, route()), amount(loaded, second), amount(loaded, added)})
			    .to_equal(std::array{kStrength, kStrength, 0});
			expect(std::array{patches(loaded, a, PatchSource::Envelope1, kResonance),
			                  patches(loaded, a, PatchSource::LfoGlobal1, kResonance),
			                  patches(loaded, a, PatchSource::Envelope1, hpf)})
			    .to_equal(std::array{true, true, false});
			expect(redo()).to_be_true();
			expect(std::array{amount(loaded, second), amount(loaded, added)}).to_equal(std::array{0, kStrength});
			expect(std::array{patches(loaded, a, PatchSource::LfoGlobal1, kResonance),
			                  patches(loaded, a, PatchSource::Envelope1, hpf)})
			    .to_equal(std::array{false, true});
			spec::make_current(nullptr);
		});

		it("UndoingARouteSwapWithAFullBaselineTable", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			// #5425's otherRoute: envelopes 2 and 3 to the sound's params in turn, none of them Envelope 1's
			const auto other = [](int32_t i) {
				return deluge::bridge::cable_depth(i % 2 == 0 ? PatchSource::Envelope2 : PatchSource::Envelope3,
				                                   CableTarget::param(params::LOCAL_OSC_A_VOLUME + (i / 2)));
			};
			const deluge::plugin::ParamId added = deluge::bridge::cable_depth(PatchSource::LfoGlobal1, kResonance);
			const deluge::plugin::ParamId cleared = other(0);
			Clip* a = loaded.clips[0];
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			// Nonzero routes fill every clip, each of which lacks all of them
			for (int32_t i = 0; i < 2 * static_cast<int32_t>(project::kMaxRoutesPerSet)
			                    && project::patched_count(loaded.song->project.baselines, loaded.owner, {})
			                           < project::kMaxRoutesPerSet;
			     i++) {
				(void)turn(address(loaded, a, other(i)), kStrength);
			}
			end_step();
			expect(project::patched_count(loaded.song->project.baselines, loaded.owner, {}))
			    .to_equal(std::size_t{project::kMaxRoutesPerSet});
			expect(turn(route_of(loaded, a), 0)).to_be_true();
			expect(turn(address(loaded, a, added), kStrength)).to_be_true();
			expect(turn(address(loaded, a, cleared), 0)).to_be_true();
			expect(turn(route_of(loaded, a), kStrength)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::array{amount(loaded, cleared), amount(loaded, added)}).to_equal(std::array{kStrength, 0});
			expect(std::array{patches(loaded, a, PatchSource::Envelope2, CableTarget::param(params::LOCAL_OSC_A_VOLUME)),
			                  patches(loaded, a, PatchSource::LfoGlobal1, kResonance)})
			    .to_equal(std::array{true, false});
			expect(redo()).to_be_true();
			expect(std::array{amount(loaded, added), amount(loaded, cleared)}).to_equal(std::array{kStrength, 0});
			spec::make_current(nullptr);
		});

		it("ResetRecreatesALinkedMenuRouteWithTheMenusPolarity", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(menu_write(loaded, loaded.clips[0], kStrength, deluge::instruments::classic::Polarity::Unipolar)).to_be_true();
			end_step();
			link(*loaded.song, *loaded.synth, false);
			deluge::edits::Context ctx{*loaded.song, loaded.song->project};
			(void)deluge::edits::reset_param_values(ctx, {.owner = loaded.owner, .clip_id = loaded.clips[1]->id()});
			// Clip 2 plays the route it lacks, at the baseline's polarity
			expect(std::pair{own_cable(loaded, loaded.clips[1]).has_value(), baseline(loaded).polarity})
			    .to_equal(std::pair{false, kUnipolar});
			expect(plays(loaded, loaded.clips[1])).to_equal(true);
			spec::make_current(nullptr);
		});
	});
	context("a linked edit's polarity, refusal and undo", _ {
		it("undoing a sweep through zero gives back the cables its clear took", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(own(loaded, loaded.clips[1], kStrength, CablePolarity::Unipolar)).to_be_true();
			// One step: down through the zero detent, which clears the route and takes clip 2's cable, and on past it
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength / 2)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), -kStrength / 2)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, polarity_of(loaded, loaded.clips[1])})
			    .to_equal(std::pair{kStrength, std::optional<uint8_t>{kUnipolar}});
			spec::make_current(nullptr);
		});

		it("a route a knob creates takes its source's own default polarity", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			const Polarity saved = FlashStorage::defaultPatchCablePolarity;
			FlashStorage::defaultPatchCablePolarity = Polarity::Unipolar;
			// The sidechain's polarity is fixed: bipolar, whatever the default
			const deluge::plugin::ParamId depth = deluge::bridge::cable_depth(PatchSource::Sidechain, kResonance);
			expect(turn(address(loaded, loaded.clips[0], depth), kStrength)).to_be_true();
			expect(loaded.song->project.baselines.route(loaded.owner, depth).polarity)
			    .to_equal(static_cast<uint8_t>(std::to_underlying(PatchCable::getDefaultPolarity(PatchSource::Sidechain))));
			FlashStorage::defaultPatchCablePolarity = saved;
			spec::make_current(nullptr);
		});

		it("a refused linked edit shows too many patch cables", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			fill(loaded, loaded.clips[1]);
			spec::PopupCapture popups;
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_false();
			expect(popups.last(spec::PopupEvent::Kind::ERROR_CODE))
			    .to_equal(std::optional<std::string>{std::to_string(static_cast<int32_t>(Error::TooManyPatchCables))});
			spec::make_current(nullptr);
		});

		it("undoing a route's creation keeps a cable a clip held at no strength", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[1], 0, CablePolarity::Unipolar)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, polarity_of(loaded, loaded.clips[1])})
			    .to_equal(std::pair{0, std::optional<uint8_t>{kUnipolar}});
			spec::make_current(nullptr);
		});

		it("a set loaded over full still takes an edit of a route it holds", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(own(loaded, loaded.clips[1], kStrength)).to_be_true();
			fill(loaded, loaded.clips[1], project::kMaxRoutesPerSet + 1);
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength / 2)).to_be_true();
			expect(baseline(loaded).amount).to_equal(kStrength / 2);
			spec::make_current(nullptr);
		});

		it("undoing a clear is refused where a clip which lacked the route has filled since", _ {
			Loaded loaded = three();
			expect(loaded.clips.size()).to_equal(std::size_t{3});
			if (loaded.clips.size() != 3) {
				return;
			}
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			// Clip 3's cable, at the baseline, goes with the clear: its undo gives it back
			expect(own(loaded, loaded.clips[2], kStrength)).to_be_true();
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			expect(own_cable(loaded, loaded.clips[2]).has_value()).to_equal(false);
			// Clip 2, which played the route it lacked, fills: the route's return would be its 33rd
			fill(loaded, loaded.clips[1]);
			expect(undo()).to_be_false();
			expect(baseline(loaded).amount).to_equal(0);
			unfill(loaded, loaded.clips[1]);
			expect(undo()).to_be_true();
			expect(std::pair{baseline(loaded).amount, own_cable(loaded, loaded.clips[2]).has_value()})
			    .to_equal(std::pair{kStrength, true});
			spec::make_current(nullptr);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(track_link_routes)
