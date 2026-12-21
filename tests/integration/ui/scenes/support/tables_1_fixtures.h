#pragma once

/// @file
/// @brief The fixtures and port-side predicates of the first menu tables: a synth clip, the seventeen subtree roots,
///        and the synth whose first source carries a chosen number of note ranges.

#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/node.h"

#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"

#include "support/menu_context.h"
#include "support/song_fixture.h"
#include "support/tables_2_fixtures.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::spec::tables1 {

namespace nodes = deluge::ui::scenes::menu::nodes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;

/// The song and clip install every root's comparison starts from, and the text helpers around it, are
/// the sound root's.
using tables2::install;
using tables2::shown;
using tables2::text_of;

/// @brief The synth clip every shape and value example runs against.
struct Fixture {
	spec::SongFixture song = spec::make_synth_song();
	MenuContext ctx{};

	Fixture() {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                   /*kit_global_fx=*/false);
	}
};

/// @brief The shared fixture, installed: an example that left another song current gets this one back.
inline Fixture& fixture() {
	static Fixture f;
	install(f.ctx, f.song.song);
	return f;
}

/// @brief A synth fixture whose source 0 carries @p n note ranges, installed.
///
/// Its own fixture rather than the shared one: inserting ranges changes what every other example reads off source 0
/// (`transpose_range`, `sample_start`, ...), and the shared one is a function-local static every group uses.
struct RangeFixture {
	spec::SongFixture song = spec::make_synth_song();
	MenuContext ctx{};

	explicit RangeFixture(int32_t n) {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		auto* sound = static_cast<SoundInstrument*>(song.instrument);
		for (int32_t i = 0; i < n; i++) {
			(void)sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		if (n > 0) {
			deluge::edits::recordRanges(*sound, 0); // recorded, as a gesture records them
		}
		ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                   /*kit_global_fx=*/false);
		install(ctx, song.song);
	}
	~RangeFixture() {
		// Put the shared fixture back: every other group reads the same fixture.
		(void)fixture();
	}
	RangeFixture(const RangeFixture&) = delete;
	RangeFixture& operator=(const RangeFixture&) = delete;

	/// @brief The four-range layout the picker examples share, or another: source 0's ranges end at @p tops.
	void set_tops(std::span<const int16_t> tops) {
		auto* sound = static_cast<SoundInstrument*>(song.instrument);
		for (size_t i = 0; i < tops.size(); i++) {
			sound->sourceResources[0].ranges.getElement(static_cast<int32_t>(i))->topNote = tops[i];
		}
		deluge::edits::recordRanges(*sound, 0);
	}
};

} // namespace deluge::ui::scenes::spec::tables1
