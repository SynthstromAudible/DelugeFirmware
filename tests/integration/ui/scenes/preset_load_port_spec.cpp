/// @file
/// @brief The host's preset loader through its port: where a visit lands, a scroll-load landing and a failing one, a
///        commit, a clone under its next name, the type rule and the change to CV, as the load browser drives them.
///        On `tests/fixtures/card-preset-load.card`, with real loads.

#include "base/notify/outcome.h"
#include "support/outcome_capture.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_host/lister.h"
#include "gui/ui/shell_host/preset_load_port.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "storage/load/instrument_load.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "definitions_cxx.hpp"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;

/// @brief Run the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
		deluge::storage::load::instrumentLoad.routine();
	}
}

/// @brief A synth song on SYNTHS/SYNT000, the loader bound to it and SYNTHS listed; current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	/// SYNTHS, as the browser would hold it; the port reads it through `show_listing`.
	inline static bind::FolderListing listing;
	bind::PresetLoad& port = deluge::gui::shell_host::preset_load();
	Scope() {
		fx::write_load_presets();
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		song.instrument->mightExistOnCard = true;
		fx::activate(song);
		fx::make_current(song.song);
		setRootUILowLevel(&instrumentClipRootView()); // the browser is opened over the clip's view
		deluge::gui::shell_host::bind_preset_load_instrument(OutputType::SYNTH, song.instrument, song.clip);
		port.begin();
		bind::Lister& lister = deluge::gui::shell_host::lister();
		lister.request(bind::ListingSpec{.path = "SYNTHS", .song_instruments = bind::SongInstruments::SYNTH});
		listing = lister.poll() == bind::ListerPoll::Landed ? lister.take() : bind::FolderListing{};
		port.show_listing(&listing);
	}
	~Scope() {
		run_out();
		port.show_listing(nullptr);
		nullifyUIs();
		fx::make_current(saved);
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	/// @return The target of the listed entry @p name (without its extension).
	[[nodiscard]] static bind::LoadTarget at(std::string_view name) {
		bind::LoadTarget target{.name = std::string{name}, .dir = "SYNTHS"};
		for (std::size_t i = 0; i < listing.size(); ++i) {
			const bind::ListingEntry e = *listing.at(i);
			if (e.name == name || e.name == std::string{name} + ".XML") {
				target.entry = bind::LoadEntry{.name = std::string{e.name},
				                               .folder = e.folder,
				                               .maybe_on_card = e.maybe_on_card,
				                               .instrument = e.instrument};
			}
		}
		return target;
	}
};

} // namespace

// clang-format off
describe preset_load_port("the host's preset loader", $ {
	it("is the synth row over a synth, and lands on the instrument's own preset, or the default folder of another type", _ {
		Scope scope;
		expect(static_cast<int>(scope.port.row())).to_equal(static_cast<int>(bind::PresetLoadRow::Synth));
		const bind::PresetOpening own = scope.port.opening(bind::PresetType::Synth);
		expect(own.dir).to_equal(std::string{"SYNTHS"});
		expect(own.search_name).to_equal(std::string{"SYNT000.XML"});
		expect(scope.port.opening(bind::PresetType::Kit).dir).to_equal(std::string{"KITS"});
	});

	it("loads the entry a scroll lands on into the clip, and says so once", _ {
		Scope scope;
		(void)scope.port.scroll_load(Scope::at("SYNT001"));
		run_out();
		const std::optional<bind::PresetLoadOutcome> out = scope.port.take_outcome();
		expect(out.has_value()).to_be_true();
		expect(static_cast<int>(out->end)).to_equal(static_cast<int>(bind::LoadEnd::Loaded));
		expect(out->error.has_value()).to_be_false();
		expect(scope.port.take_outcome().has_value()).to_be_false();
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT001"});
		expect(scope.port.current_error().has_value()).to_be_false();
	});

	it("ends a load of a file that is not a preset with its error, kept for an audition press, the clip unchanged", _ {
		Scope scope;
		(void)scope.port.scroll_load(Scope::at("BROKEN"));
		run_out();
		const std::optional<bind::PresetLoadOutcome> out = scope.port.take_outcome();
		expect(out.has_value()).to_be_true();
		expect(out->error.has_value()).to_be_true();
		expect(scope.port.current_error()).to_equal(out->error);
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT000"});
	});

	it("commits a load, and clones a preset under the next name its folder does not hold", _ {
		Scope scope;
		scope.port.commit(Scope::at("SYNT002"));
		run_out();
		std::optional<bind::PresetLoadOutcome> out = scope.port.take_outcome();
		expect(static_cast<int>(out->end)).to_equal(static_cast<int>(bind::LoadEnd::Committed));
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT002"});
		scope.port.clone(Scope::at("SYNT001"));
		run_out();
		out = scope.port.take_outcome();
		expect(static_cast<int>(out->end)).to_equal(static_cast<int>(bind::LoadEnd::Cloned));
		expect(out->error.has_value()).to_be_false();
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT001 2"});
	});

	it("puts a clip it moved off a shared instrument back on it, though a later load replaced the whole instrument", _ {
		Scope scope;
		InstrumentClip* const other = fx::detail::make_session_clip(scope.song.song);
		ParamManagerForTimeline params;
		(void)params.cloneParamCollectionsFrom(&scope.song.clip->paramManager, false, true);
		other->setAudioInstrument(scope.song.instrument, scope.song.song, true, &params);
		other->activeIfNoSolo = false; // two active session clips may not share an instrument, so a revert onto it waits
		scope.song.song->setCurrentClip(scope.song.clip);
		(void)scope.port.scroll_load(Scope::at("SYNT001")); // the clip alone moves: the instrument is shared
		run_out();
		expect(scope.song.clip->output).not_().to_equal(static_cast<Output*>(scope.song.instrument));
		(void)scope.port.scroll_load(Scope::at("SYNT002")); // the clip's own instrument now, replaced whole
		run_out();
		expect(scope.song.clip->output->name).to_equal(std::string{"SYNT002"});
		scope.port.revert(Scope::at("SYNT002"));
		run_out();
		expect(scope.song.clip->output).to_equal(static_cast<Output*>(scope.song.instrument));
		expect(other->output).to_equal(static_cast<Output*>(scope.song.instrument));
	});

	it("drops nothing when no load is out", _ {
		Scope scope;
		expect(scope.port.cancel(1)).to_be_false();
		expect(scope.port.in_flight()).to_be_false();
		expect(scope.port.commit_in_flight()).to_be_false();
	});

	it("allows a change to another type of an empty clip, not to its own, and changes to CV at once", _ {
		Scope scope;
		expect(scope.port.can_change_type(bind::PresetType::Synth)).to_be_false();
		expect(scope.port.can_change_type(bind::PresetType::Kit)).to_be_true();
		expect(scope.port.change_to_cv()).to_be_true();
		expect(static_cast<int>(scope.song.clip->output->type)).to_equal(static_cast<int>(OutputType::CV));
	});

	it("reports the change to CV as the clip's instrument replaced, with the root view's clip screen", _ {
		Scope scope;
		uitest::OutcomeCapture outcomes;
		expect(scope.port.change_to_cv()).to_be_true();
		using deluge::base::notify::OutcomeKind;
		expect(outcomes.count(OutcomeKind::InstrumentReplaced)).to_equal(size_t{1});
		const auto found = std::ranges::find(outcomes.seen(), OutcomeKind::InstrumentReplaced,
		                                     &deluge::base::notify::Outcome::kind);
		const auto& replaced = std::get<deluge::base::notify::InstrumentOutcome>(found->payload);
		expect(static_cast<int>(replaced.how))
		    .to_equal(static_cast<int>(deluge::base::notify::Replacement::SwitchedToCv));
		expect(replaced.clip).to_equal(scope.song.clip->id());
		expect(replaced.clip_screen).to_equal(deluge::gui::shell_host::root_shows_audition_pads());
		uitest::present_outcomes();
	});
});
// clang-format on

DELUGE_SPEC(preset_load_port_spec, preset_load_port)
