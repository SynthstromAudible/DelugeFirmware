#pragma once
/// @file
/// @brief The instrument clip view's differential rig: the clip note rig's songs plus a kit of sixteen rows, the
///        clip view's own state in each frame's model, and the notes a case recorded.
///
/// A frame's model is the clip note rig's (`clip_note::LiveSide`: the song, the views' press and audition state, the
/// repaint digest, the LEDs), then the clip view's state (`view_digest`: scroll, scale mode, root and scale, each row's
/// colour offset and kit row), then the notes the case has added to the clip so far (`note_log`), exact to the tick.

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <tuple>
#include <vector>

namespace deluge::ui::test::instrument_clip {

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace spec = deluge::ui::scenes::spec;

/// @brief Which song a case plays on: the clip note rig's synth, kit, kit under AFFECT ENTIRE, MIDI and CV clips; its
///        scale-mode clip with an accidental row (`SCALE_ACCIDENTALS`); and a kit of sixteen rows, for scrolls and
///        drags past the screen (`KIT_SIXTEEN_ROWS`).
enum class SongKind : uint8_t { SYNTH, KIT, KIT_AFFECT_ENTIRE, MIDI, CV, SCALE_ACCIDENTALS, KIT_SIXTEEN_ROWS };

/// @brief How many drums `KIT_SIXTEEN_ROWS` has.
inline constexpr int32_t kSixteenRows = 16;

/// @brief The clip note rig's kind @p k is made from.
[[nodiscard]] constexpr cn::SongKind clip_note_kind(SongKind k) {
	switch (k) {
	case SongKind::KIT:
	case SongKind::KIT_SIXTEEN_ROWS:
		return cn::SongKind::KIT;
	case SongKind::KIT_AFFECT_ENTIRE:
		return cn::SongKind::KIT_AFFECT_ENTIRE;
	case SongKind::MIDI:
		return cn::SongKind::MIDI;
	case SongKind::CV:
		return cn::SongKind::CV;
	case SongKind::SCALE_ACCIDENTALS:
		return cn::SongKind::SCALE_SYNTH;
	case SongKind::SYNTH:
		return cn::SongKind::SYNTH;
	}
	return cn::SongKind::SYNTH;
}

/// @brief The sixteen-row kit: the rig's three drums and thirteen more, each with a note at square @c (row % 4) so
///        the rows off screen hold notes too.
inline void prepare_kit_sixteen_rows() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	spec::SongFixture f{.song = currentSong, .clip = clip, .instrument = static_cast<Instrument*>(clip->output)};
	Drum* const first_selected = static_cast<Kit*>(clip->output)->selected_drum();
	const int32_t square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	for (int32_t i = std::ssize(clip->noteRows); i < kSixteenRows; ++i) {
		Drum* const drum = spec::add_drum<SoundDrum>(f);
		int32_t index = 0;
		NoteRow* const row = clip->getNoteRowForDrum(drum, &index);
		if (const auto at = row->notes.insertSorted((i % 4) * square); at.has_value()) {
			row->notes[*at].setLength(square);
			row->notes[*at].setVelocity(static_cast<uint8_t>(40 + i));
		}
	}
	static_cast<Kit*>(clip->output)->select_drum(first_selected);
	actionLogger.deleteAllLogs();
}

/// @brief What @p k runs on the fresh song before a case begins, if anything.
[[nodiscard]] constexpr cn::Preparation preparation(SongKind k) {
	return k == SongKind::KIT_SIXTEEN_ROWS ? prepare_kit_sixteen_rows : cn::kind_preparation(clip_note_kind(k));
}

/// @brief Set @p rig up for a run on @p k: its song, the clip view first, the quantize feature on (main's default).
inline void configure(ne::Rig& rig, SongKind k, bool playing) {
	rig.kind = cn::base_kind(clip_note_kind(k));
	rig.start = ne::Start::CLIP;
	rig.opens_in = ne::ClipOpensIn::INSTRUMENT_CLIP;
	rig.prepare = preparation(k);
	rig.playing = playing;
	rig.record_store = false;
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
	                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
}

/// @brief The clip view's own state: the current instrument clip's yScroll, scale mode, the song's root and scale, and
///        for each row its pitch (or kit row id) and colour offset, in row order.
[[nodiscard]] inline std::string view_digest() {
	Clip* const current = currentSong->getCurrentClip();
	if (current == nullptr || current->type != ClipType::INSTRUMENT) {
		return "view -";
	}
	auto* clip = static_cast<InstrumentClip*>(current);
	const auto& key = currentSong->project.scale.key;
	std::string out = std::format("view yscroll={} scale={} root={} mode={:#x} rows=", clip->yScroll,
	                              clip->inScaleMode ? 1 : 0, key.rootNote, key.modeNotes.toBits());
	for (NoteRow& row : clip->noteRows) {
		const std::string id =
		    row.drum != nullptr && row.drum->id() ? std::format("k{}", *row.drum->id()) : std::format("y{}", row.y());
		out += std::format("{}:{} ", id, row.getColourOffset(clip));
	}
	return out;
}

/// @brief One note of the current clip: its row (pitch or kit row id), position, length and velocity.
using NoteKey = std::tuple<int32_t, int32_t, int32_t, int32_t>;

/// @brief Every note of the current instrument clip, sorted.
[[nodiscard]] inline std::vector<NoteKey> clip_notes() {
	std::vector<NoteKey> out;
	Clip* const current = currentSong->getCurrentClip();
	if (current == nullptr || current->type != ClipType::INSTRUMENT) {
		return out;
	}
	for (NoteRow& row : static_cast<InstrumentClip*>(current)->noteRows) {
		const int32_t id =
		    row.drum != nullptr && row.drum->id() ? 10000 + static_cast<int32_t>(*row.drum->id()) : row.y();
		for (Note& note : row.notes) {
			out.emplace_back(id, note.pos, note.getLength(), note.getVelocity());
		}
	}
	std::ranges::sort(out);
	return out;
}

/// @brief The notes in @p now that @p start did not hold, one `row pos length velocity` a line (a kit row as
///        10000 plus its id).
[[nodiscard]] inline std::string note_log(const std::vector<NoteKey>& start, const std::vector<NoteKey>& now) {
	std::vector<NoteKey> added;
	std::ranges::set_difference(now, start, std::back_inserter(added));
	std::string out = "notes added:";
	for (const auto& [row, pos, length, velocity] : added) {
		out += std::format("\n{} {} {} {}", row, pos, length, velocity);
	}
	return out;
}

/// @brief The live legacy instrument clip view (`clip_note::LiveSide`), each frame's model carrying the clip view's
///        state and the notes the case added.
class LegacySide final : public diff::Side {
public:
	explicit LegacySide(ne::Rig& rig) : inner_(rig) {}

	void enter() override {
		inner_.enter();
		start_ = clip_notes();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override { inner_.feed(s, at_ms); }

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		diff::Frame out = inner_.frame(at_ms);
		out.model += " | " + view_digest() + "\n" + note_log(start_, clip_notes());
		return out;
	}

private:
	cn::LiveSide inner_;
	std::vector<NoteKey> start_;
};

/// @brief Play @p c into @p side alone, as `differential::run` plays its legacy side, and answer whether every
///        frame was read: each holds a model.
[[nodiscard]] inline bool plays_into(diff::Side& side, const diff::Case& c) {
	side.enter();
	uint32_t at = diff::kFirstFrameMs;
	bool read = !side.frame(at).model.empty();
	for (const diff::Step& step : c.steps) {
		at += 1;
		side.feed(step, at);
		at += step.wait_ms;
		read = !side.frame(at).model.empty() && read;
	}
	return read;
}

} // namespace deluge::ui::test::instrument_clip
