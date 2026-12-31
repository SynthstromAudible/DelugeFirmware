/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "processing/players/active_clip_sets.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/expression_receiver.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h" // IWYU pragma: keep — defines ArpParamSet, whose pointer converts to its base ParamCollection
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/players/binding.h"
#include "processing/players/clip_player.h"
#include "processing/players/lane_engine.h"
#include "processing/players/played_set.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/players/row_player.h"
#include "processing/players/set_kind.h"
#include "processing/players/unplayed_reactions.h"
#include "project/lane_play.h"
#include "project/param_address.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
import std.compat;
import deluge.note_devices.arp.params;

namespace deluge::players {

namespace {
constexpr std::array<int32_t, kNumExpressionDimensions> kKeys = [] {
	std::array<int32_t, kNumExpressionDimensions> keys{};
	for (int32_t d = 0; d < kNumExpressionDimensions; d++) {
		keys[d] = d;
	}
	return keys;
}();

/// The expression set of @p manager, or null.
ParamCollection* expression_of(ParamManagerForTimeline& manager) {
	return manager.getExpressionParamSet();
}

/// Whether @p clip's own expression set is played here: a melodic clip's (a kit's own lanes have no receiver).
bool clipExpressionPlayed(const InstrumentClip& clip) {
	return clip.output != nullptr && clip.output->type != OutputType::KIT;
}
} // namespace

bool rowExpressionPlayed(const InstrumentClip& clip, const NoteRow& row) {
	if (clip.output == nullptr) {
		return false;
	}
	switch (clip.output->type) {
	case OutputType::KIT:
		return row.drum != nullptr; // a sound, MIDI or gate drum's row: the receiver is its drum
	case OutputType::SYNTH:
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		return true;
	default:
		return false;
	}
}

namespace {
/// Call @p visit with each row set of @p clip a clip player plays, the row holding it and its id, and its kind: each
/// row's expression set, and a kit's MIDI or gate drum row's arp set. A list the render does not walk names its rows
/// by id alone (the row null): the render reads it from the clip's row players, each naming its row's set as its clip
/// published it; the interaction tier from the model, so a set made since plays at once.
template <class Visit>
void forEachRowSet(InstrumentClip& clip, Visit visit) {
	if (!clip.noteRows.render_walks()) {
		if (clip.output == nullptr) {
			return;
		}
		const bool kit = clip.output->type == OutputType::KIT;
		if (!memory::onRenderTier()) {
			for (NoteRow& row : clip.noteRows) {
				const std::optional<project::NoteRowId> id = row.heard_row_id();
				if (!id) {
					continue;
				}
				ParamCollection* set = row.params().getExpressionParamSet();
				if (set != nullptr && rowExpressionPlayed(clip, row)) {
					visit(nullptr, id, *set, kRowExpression);
				}
				if (kit && row.drum != nullptr && row.drum->type != DrumType::SOUND) {
					if (ParamCollection* arp = row.params().getArpParamSet()) {
						visit(nullptr, id, *arp, kRowArp);
					}
				}
			}
			return;
		}
		for (const RowPlayer& player : clip.player().row_players()) {
			if (player.record == nullptr || player.pending) {
				continue;
			}
			// A kit row's expression set is played where it has a drum, its receiver
			if (player.expression != nullptr && !player.expression->gone() && (!kit || player.drum != nullptr)) {
				visit(nullptr, std::optional{player.id}, *player.expression, kRowExpression);
			}
			if (kit && player.arp != nullptr && !player.arp->gone()) {
				visit(nullptr, std::optional{player.id}, *player.arp, kRowArp);
			}
		}
		return;
	}
	const bool kit = clip.output != nullptr && clip.output->type == OutputType::KIT;
	for (NoteRow& row : clip.noteRows) {
		if (rowExpressionPlayed(clip, row)) {
			if (ParamCollection* set = row.params().getExpressionParamSet()) {
				visit(&row, row.heard_row_id(), *set, kRowExpression);
			}
		}
		if (kit && row.drum != nullptr && (row.drum->type == DrumType::MIDI || row.drum->type == DrumType::GATE)) {
			if (ParamCollection* set = row.params().getArpParamSet()) {
				visit(&row, row.heard_row_id(), *set, kRowArp);
			}
		}
	}
}
} // namespace

ActiveClipSets::~ActiveClipSets() {
	unbind();
	if (observation_ != nullptr) {
		std::destroy_at(observation_);
		memory::dealloc(observation_);
	}
}

bool ActiveClipSets::reserve_rows(int32_t rows) noexcept {
	const int32_t had = row_capacity();
	if (rows <= had) {
		return false;
	}
	using Observed = base::concurrency::Observation<ClipPlayView>;
	Observed* observation =
	    observation_ == nullptr ? static_cast<Observed*>(memory::alloc_sdram(sizeof(Observed))) : nullptr;
	// Room is made off the render: the render may be stepping the blocks already there, which do not move
	AudioExcludedSection section;
	if (observation != nullptr) {
		observation_ = std::construct_at(observation);
	}
	try {
		rows_.reserve(static_cast<std::size_t>(rows));
		while (row_capacity() < rows) {
			auto block = std::make_unique<RowBlock>();
			block->owner = this;
			block->set().listen(block.get(), SetKind::EXPRESSION);
			rows_.push_back(std::move(block));
		}
	} catch (...) {
		// Out of memory: the room made so far stays, and a bind plays only the rows it has room for
	}
	return row_capacity() > had;
}

void ActiveClipSets::observe(const ClipPlayer& player) noexcept {
	if (observation_ == nullptr || clip_ == nullptr || &player.clip() != clip_) {
		return;
	}
	if (!memory::onRenderTier() && deluge_audio_excluded_depth() == 0 && player.reachable()) {
		return; // the render is the writer
	}
	// Written in place, only the rows there are: a reader reads the first count
	observation_->publish_with([&](ClipPlayView& view) noexcept {
		view.clip = clip_;
		view.rows_ticks_behind = player.rows_ticks_behind();
		view.count = 0;
		for (const RowPlayer& row : player.row_players()) {
			if (view.count == kObservedRows) {
				break;
			}
			view.rows[view.count++] = row.view();
		}
	});
}

std::optional<RowPlayView> ActiveClipSets::observed(const InstrumentClip& clip, project::NoteRowId id) noexcept {
	if (observation_ == nullptr || clip_ != &clip) {
		return std::nullopt;
	}
	const ClipPlayView& view = observation_->latest_ref();
	if (view.clip != &clip) {
		return std::nullopt;
	}
	const auto rows = std::span{view.rows}.first(view.count);
	const auto it = std::ranges::find(rows, id, &RowPlayView::id);
	return it != rows.end() ? std::optional{*it} : std::nullopt;
}

std::optional<int32_t> ActiveClipSets::observed_rows_ticks_behind(const InstrumentClip& clip) noexcept {
	if (observation_ == nullptr || clip_ != &clip) {
		return std::nullopt;
	}
	const ClipPlayView& view = observation_->latest_ref();
	return view.clip == &clip ? std::optional{view.rows_ticks_behind} : std::nullopt;
}

bool ActiveClipSets::walks() const noexcept {
	return clip_ == nullptr || clip_->noteRows.render_walks();
}

Position ActiveClipSets::position_of(NoteRow* row, std::optional<project::NoteRowId> id) const {
	if (row != nullptr || !id || clip_ == nullptr) {
		return positionOf(clip_, row);
	}
	// A row played from its published record: its own position, where it has one, is its player's
	const RowPlayer* player = clip_->player().row_player(*id);
	if (player != nullptr && player->record != nullptr) {
		const project::DocNoteRow& record = *player->record;
		if (record.loop_length_if_independent != 0
		    || record.sequence_direction != project::SequenceDirection::OBEY_PARENT) {
			const int32_t length = record.loop_length_if_independent;
			return {.pos = player->pos(),
			        .length = length != 0 ? length : clip_->loopLength(),
			        .reversed = player->reversed()};
		}
	}
	return positionOf(clip_, nullptr);
}

void ActiveClipSets::bind_block(Block& block, const BlockKind& kind, ParamCollection& collection, NoteRow* row,
                                std::optional<project::NoteRowId> id) {
	std::array<int32_t, kCCSlots> scratch{};
	const std::span<const int32_t> keys = kind.keys(collection, scratch);
	if (Binding* previous = collection.binding(); previous != nullptr && previous != this) {
		previous->sourceGone(collection); // one player per set
	}
	block.owner = this;
	block.kind = &kind;
	if (row != nullptr || !id) {
		block.point(row);
	}
	else {
		block.point_id(*id);
	}
	block.is_row = row != nullptr || id.has_value();
	const Position at = position_of(row, id);
	block.engine.reset(at);
	block.set().listen(&block, kind.kind);
	block.set().bind(PublishedSource{collection}, keys, at, {});
	if (kind.kind == SetKind::CCS) {
		// The interpolating flag a MIDI collection's summary never set: the set's first tick by ticks follows a still
		// flag, as the manager's did
		block.set().mirror_interpolating(false);
	}
	collection.setBinding(this);
}

template <class Fn>
void ActiveClipSets::for_each_bound(Fn fn) {
	if (mono_.set().bound()) {
		fn(mono_);
	}
	if (ccs_.set().bound()) {
		fn(ccs_);
	}
	if (clip_arp_.set().bound()) {
		fn(clip_arp_);
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		if (rows_[i]->set().bound()) {
			fn(*rows_[i]);
		}
	}
}

void ActiveClipSets::bind_clip_block(Block& block, const BlockKind& kind, ParamCollection* set) {
	const auto release = [&] {
		if (!block.set().bound()) {
			return;
		}
		ParamCollection* old = block.set().source().collection();
		old->notePlayedTo(block.engine.at().pos, block.engine.at().length, block.engine.at().reversed);
		if (old->binding() == this) {
			old->setBinding(nullptr);
		}
		block.set().unbind();
	};
	if (set == nullptr) {
		release();
		return;
	}
	if (block.set().source().collection() != set) {
		release();
		bind_block(block, kind, *set, nullptr, std::nullopt);
		return;
	}
	rekey_clip_block(block, kind, *set);
}

void ActiveClipSets::rekey_clip_block(Block& block, const BlockKind& kind, ParamCollection& set) {
	// The same set: re-keyed where its lanes changed (a CC lane made while playing), each kept slot where it stands
	std::array<int32_t, kCCSlots> scratch{};
	const std::span<const int32_t> keys = kind.keys(set, scratch);
	bool same = std::cmp_equal(keys.size(), block.set().count());
	for (std::size_t k = 0; same && k < keys.size(); k++) {
		same = block.set().key(static_cast<int32_t>(k)) == keys[k];
	}
	if (same) {
		return;
	}
	std::array<int32_t, kCCSlots> keptKeys{};
	std::array<project::lane_play::PlayState, kCCSlots> keptStates{};
	const auto keptCount = static_cast<std::size_t>(block.set().count());
	block.set().copy_cursors(keptKeys, keptStates);
	const Position at = block.engine.at();
	block.set().bind(PublishedSource{set}, keys, at, {});
	(void)block.set().keep_from(std::span{keptKeys}.first(keptCount), std::span{keptStates}.first(keptCount));
}

void ActiveClipSets::keys_changed(const ParamCollection& collection) {
	Block* block = block_of(collection);
	if (block == nullptr || block->kind == nullptr) {
		return;
	}
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	bind_clip_block(*block, *block->kind, const_cast<ParamCollection*>(&collection));
}

void ActiveClipSets::bind(InstrumentClip* clip) {
	// A bind is many writes the render must not see half made: on the interaction tier the render is held off
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	if (clip != clip_) {
		unbind();
		clip_ = clip;
	}
	if (clip_ == nullptr) {
		return;
	}
	mono_.owner = this;
	mono_.set().listen(&mono_, SetKind::EXPRESSION);
	if (ParamCollection* set = clipExpressionPlayed(*clip_) ? expression_of(clip_->paramManager) : nullptr) {
		if (mono_.set().source().collection() != set) {
			bind_block(mono_, kMonoExpression, *set, nullptr, std::nullopt);
		}
	}
	else if (mono_.set().bound()) {
		mono_.set().unbind();
	}
	// A MIDI clip's CCs, a MIDI or CV clip's own arp set
	const OutputType type = clip_->output != nullptr ? clip_->output->type : OutputType::NONE;
	bind_clip_block(ccs_, kClipCCs,
	                type == OutputType::MIDI_OUT ? clip_->paramManager.getMIDIParamCollection() : nullptr);
	bind_clip_block(clip_arp_, kClipArp,
	                type == OutputType::MIDI_OUT || type == OutputType::CV ? clip_->paramManager.getArpParamSet()
	                                                                       : nullptr);
	// The same clip again (its rows changed): a row whose set is played already keeps its block and where it stands,
	// pointed at the row where it now is; a block whose set is gone is freed; a new row takes a free block where there
	// is room, and is otherwise left to its manager (never taking a bound row's block)
	for (int32_t i = 0; i < rows_bound_; i++) {
		rows_[i]->seen = false; // unseen until a row holds its set
	}
	forEachRowSet(*clip_, [&](NoteRow* row, std::optional<project::NoteRowId> id, ParamCollection& set,
	                          const BlockKind& /*kind*/) {
		if (Block* block = block_of(set)) {
			block->seen = true;
			if (row != nullptr || !id) {
				block->point(row);
			}
			else {
				block->point_id(*id);
			}
		}
	});
	// Free the unseen: swap each to the end of the bound blocks
	for (int32_t i = 0; i < rows_bound_;) {
		Block& block = *rows_[i];
		if (block.seen) {
			i++;
			continue;
		}
		block.point(nullptr);
		if (block.set().bound()) {
			ParamCollection* old = block.set().source().collection();
			old->notePlayedTo(block.engine.at().pos, block.engine.at().length, block.engine.at().reversed);
			if (old->binding() == this) {
				old->setBinding(nullptr);
			}
			block.set().unbind();
		}
		std::swap(rows_[i], rows_[rows_bound_ - 1]);
		rows_bound_--;
	}
	// New rows into free blocks, while there is room
	forEachRowSet(*clip_,
	              [&](NoteRow* row, std::optional<project::NoteRowId> id, ParamCollection& set, const BlockKind& kind) {
		              if (block_of(set) != nullptr) {
			              return;
		              }
		              // No room: the rest stay on their managers until room is made (counted: the interaction tier
		              // makes room before a row can be bound)
		              if (rows_bound_ >= row_capacity()) {
#ifdef DELUGE_HOST
			              playerRoomMisses++;
#endif
			              return;
		              }
		              bind_block(*rows_[rows_bound_], kind, set, row, id);
		              rows_bound_++;
	              });
	pointed_ = ParamCollection::anySetChanges();
}

void ActiveClipSets::repoint() {
	const uint32_t changes = ParamCollection::anySetChanges();
	if (changes == pointed_ || clip_ == nullptr) {
		return;
	}
	pointed_ = changes;
	if (!walks()) {
		return; // each row block names its row by id, which stays
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		Block& block = *rows_[i];
		block.point(nullptr);
		if (!block.set().bound()) {
			continue;
		}
		for (NoteRow& row : clip_->noteRows) {
			ParamCollection* set = block.set().source().collection();
			if (row.params().getExpressionParamSet() == set
			    || (row.drum != nullptr && row.drum->type != DrumType::SOUND && row.params().getArpParamSet() == set)) {
				block.point(&row);
				break;
			}
		}
	}
}

void ActiveClipSets::unbind() {
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	const auto release = [&](Block& block) {
		if (!block.set().bound()) {
			return;
		}
		ParamCollection* collection = block.set().source().collection();
		collection->notePlayedTo(block.engine.at().pos, block.engine.at().length, block.engine.at().reversed);
		if (collection->binding() == this) {
			collection->setBinding(nullptr);
		}
		block.set().unbind();
		block.point(nullptr);
	};
	release(mono_);
	release(ccs_);
	release(clip_arp_);
	for (int32_t i = 0; i < rows_bound_; i++) {
		release(*rows_[i]);
	}
	rows_bound_ = 0;
	clip_ = nullptr;
}

bool ActiveClipSets::plays(const InstrumentClip& clip) const {
	if (clip_ != &clip) {
		return false;
	}
	ParamCollection* own =
	    clipExpressionPlayed(clip) ? const_cast<InstrumentClip&>(clip).paramManager.getExpressionParamSet() : nullptr;
	if (own != nullptr ? mono_.set().source().collection() != own : mono_.set().bound()) {
		return false;
	}
	auto& manager = const_cast<InstrumentClip&>(clip).paramManager;
	const OutputType type = clip.output != nullptr ? clip.output->type : OutputType::NONE;
	MIDIParamCollection* ccs = type == OutputType::MIDI_OUT ? manager.getMIDIParamCollection() : nullptr;
	if (ccs != nullptr ? (ccs_.set().source().collection() != ccs
	                      || std::cmp_not_equal(std::min(ccs->params.size(), kCCSlots), ccs_.set().count()))
	                   : ccs_.set().bound()) {
		return false; // its CC lanes changed (made or gone) since it bound them
	}
	ParamCollection* arp = type == OutputType::MIDI_OUT || type == OutputType::CV ? manager.getArpParamSet() : nullptr;
	if (arp != nullptr ? clip_arp_.set().source().collection() != arp : clip_arp_.set().bound()) {
		return false;
	}
	int32_t played = 0;
	bool pairs = true;
	forEachRowSet(const_cast<InstrumentClip&>(clip), [&](NoteRow* row, std::optional<project::NoteRowId> id,
	                                                     ParamCollection& set, const BlockKind& /*kind*/) {
		const Block* block = block_of(set);
		if (block == nullptr) {
			pairs = pairs && rows_bound_ >= row_capacity(); // a set with room for it that it does not play
			return;
		}
		pairs = pairs && block->row == row && block->row_id == id;
		played++;
	});
	return pairs && played == rows_bound_;
}

std::optional<int32_t> ActiveClipSets::row_value(const NoteRow& row, int32_t dimension) const {
	const_cast<ActiveClipSets*>(this)->repoint();
	const bool by_id = !walks();
	const std::optional<project::NoteRowId> id = by_id ? row.heard_row_id() : std::nullopt;
	for (int32_t i = 0; i < rows_bound_; i++) {
		const Block& block = *rows_[i];
		if ((by_id ? id && block.row_id == id : block.row == &row) && block.set().bound()) {
			return block.set().value(dimension);
		}
	}
	return std::nullopt;
}

bool ActiveClipSets::steps_by_ticks(const Block& block) const {
	const Drum* drum = nullptr;
	if (block.row != nullptr) {
		drum = block.row->drum;
	}
	else if (block.row_id && clip_ != nullptr) {
		const RowPlayer* player = clip_->player().row_player(*block.row_id);
		drum = player != nullptr ? player->drum : nullptr;
	}
	return drum != nullptr && drum->type != DrumType::SOUND;
}

void ActiveClipSets::tick_samples(int32_t samples) {
	repoint(); // the row each row block is in now, if rows moved since
	for_each_bound([&](Block& block) {
		// A MIDI or gate drum's row steps by ticks (NoteRow::processCurrentPos does not let it interpolate by samples):
		// its slots moved here as well would move twice
		if (block.is_row && steps_by_ticks(block)) {
			return;
		}
		PlayedSetCore* set = &block.set();
		block.engine.tick_samples(samples, std::span<PlayedSetCore* const>{&set, 1});
	});
}

std::optional<note_devices::arp::params::Values> ActiveClipSets::arp_values() const {
	if (!clip_arp_.set().bound()) {
		return std::nullopt;
	}
	note_devices::arp::params::Values values;
	for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; i++) {
		const int32_t slot = clip_arp_.set().slot_of(static_cast<int32_t>(i));
		values.words[i] = slot >= 0 ? clip_arp_.set().value(slot) : 0;
	}
	return values;
}

namespace {
/// @return The arp values @p block's set plays.
note_devices::arp::params::Values arp_values_of(const PlayedSetCore& set) {
	note_devices::arp::params::Values values;
	for (std::size_t p = 0; p < note_devices::arp::params::kParamCount; p++) {
		const int32_t slot = set.slot_of(static_cast<int32_t>(p));
		values.words[p] = slot >= 0 ? set.value(slot) : 0;
	}
	return values;
}
} // namespace

std::optional<note_devices::arp::params::Values> ActiveClipSets::row_arp_values(const NoteRow& row) const {
	const_cast<ActiveClipSets*>(this)->repoint();
	for (int32_t i = 0; i < rows_bound_; i++) {
		const Block& block = *rows_[i];
		if (block.kind == &kRowArp && block.row == &row && block.set().bound()) {
			return arp_values_of(block.set());
		}
	}
	// A list the render does not walk names its rows' blocks by id
	const std::optional<project::NoteRowId> id = row.heard_row_id();
	return id ? row_arp_values(*id) : std::nullopt;
}

std::optional<note_devices::arp::params::Values> ActiveClipSets::row_arp_values(project::NoteRowId id) const {
	for (int32_t i = 0; i < rows_bound_; i++) {
		const Block& block = *rows_[i];
		if (block.kind == &kRowArp && block.row == nullptr && block.row_id == id && block.set().bound()) {
			return arp_values_of(block.set());
		}
	}
	return std::nullopt;
}

const NoteRow* ActiveClipSets::row_of(const ParamCollection& collection) const {
	const_cast<ActiveClipSets*>(this)->repoint();
	const Block* block = block_of(collection);
	if (block == nullptr || block->row != nullptr || !block->row_id || clip_ == nullptr) {
		return block != nullptr ? block->row : nullptr;
	}
	// A row named by its id alone (a list the render does not walk): the model's row holding that id
	for (const NoteRow& row : clip_->noteRows) {
		if (row.heard_row_id() == block->row_id) {
			return &row;
		}
	}
	return nullptr;
}

bool ActiveClipSets::current(const ParamCollection& collection) const {
	const Block* block = block_of(collection);
	return block != nullptr && block->set().current();
}

void ActiveClipSets::follow() {
	repoint();
	for_each_bound([&](Block& block) { block.set().follow(position_of(block.row, block.row_id)); });
}

ActiveClipSets::Block* ActiveClipSets::block_of(const ParamCollection& collection) {
	for (Block* block : {static_cast<Block*>(&mono_), static_cast<Block*>(&ccs_), static_cast<Block*>(&clip_arp_)}) {
		if (block->set().bound() && block->set().source().collection() == &collection) {
			return block;
		}
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		if (rows_[i]->set().bound() && rows_[i]->set().source().collection() == &collection) {
			return rows_[i].get();
		}
	}
	return nullptr;
}

const ActiveClipSets::Block* ActiveClipSets::block_of(const ParamCollection& collection) const {
	return const_cast<ActiveClipSets*>(this)->block_of(collection);
}

void ActiveClipSets::seek_rows_of(const InstrumentClip& clip) {
	if (clip_ != &clip) {
		return;
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		Block& block = *rows_[i];
		if (!block.set().bound()) {
			continue;
		}
		PlayedSetCore& set = block.set();
		const Position at = position_of(block.row, block.row_id);
		for (int32_t slot = 0; slot < set.count(); slot++) {
			if (set.automated(slot)) {
				seekSlot(set, set.key(slot), play_context(at, set.float_interpolation(slot)));
			}
		}
		set.schedule_now();
		block.engine.schedule_now();
	}
}

void ActiveClipSets::sourceGone(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().unbind();
		block->point(nullptr);
	}
}

template <class Fn>
void ActiveClipSets::for_each_of(const NoteRow* row, Fn fn) {
	if (row == nullptr) {
		for (Block* block :
		     {static_cast<Block*>(&ccs_), static_cast<Block*>(&mono_), static_cast<Block*>(&clip_arp_)}) {
			if (block->set().bound()) {
				fn(*block);
			}
		}
		return;
	}
	repoint(); // the row each row block is in now, if rows moved since
	// How many of the row's sets this player plays (its expression set, a MIDI or gate drum row's arp set): the scan
	// stops once it has them, and a row with none costs nothing
	auto& params = const_cast<NoteRow*>(row)->params();
	int32_t wanted = 0;
	for (const ParamCollection* set : {static_cast<const ParamCollection*>(params.getExpressionParamSet()),
	                                   static_cast<const ParamCollection*>(params.getArpParamSet())}) {
		wanted += set != nullptr && set->binding() == this ? 1 : 0;
	}
	// From the last row's first block: rows tick in order and are bound in order, so the next row's blocks follow
	const int32_t start = rows_bound_ > 0 ? row_hint_.load(std::memory_order_relaxed) % rows_bound_ : 0;
	bool first = true;
	for (int32_t n = 0; n < rows_bound_ && wanted > 0; n++) {
		const int32_t i = (start + n) % rows_bound_;
		Block& block = *rows_[i];
		if (block.is_row && block.row == row && block.set().bound()) {
			if (first) {
				row_hint_.store(i, std::memory_order_relaxed); // the same row asked again starts here
				first = false;
			}
			fn(block);
			wanted--;
		}
	}
}

void ActiveClipSets::Block::point(NoteRow* to) {
	row = to;
	row_id = to != nullptr ? to->heard_row_id() : std::nullopt;
}

void ActiveClipSets::Block::point_id(project::NoteRowId id) {
	row = nullptr;
	row_id = id;
}

ActiveClipSets::Block* ActiveClipSets::block_of_id(project::NoteRowId id) {
	repoint(); // the row each row block is in now, if rows moved since
	// From the last row's first block: rows tick in order and are bound in order, so the next row's block follows
	const int32_t start = rows_bound_ > 0 ? row_hint_.load(std::memory_order_relaxed) % rows_bound_ : 0;
	for (int32_t n = 0; n < rows_bound_; n++) {
		const int32_t i = (start + n) % rows_bound_;
		Block& block = *rows_[i];
		if (block.is_row && block.row_id == id && block.set().bound()) {
			row_hint_.store(i, std::memory_order_relaxed); // the same row asked again starts here
			return &block;
		}
	}
	return nullptr;
}

bool ActiveClipSets::has_automation_of_id(project::NoteRowId id) {
	Block* block = block_of_id(id);
	if (block == nullptr) {
		return false;
	}
	PlayedSetCore* set = &block->set();
	return block->engine.has_automation(std::span<PlayedSetCore* const>{&set, 1});
}

void ActiveClipSets::pingponged_of_id(project::NoteRowId id) {
	if (Block* block = block_of_id(id)) {
		block->set().reverse_interpolations();
		block->set().schedule_now();
		block->engine.schedule_now();
	}
}

std::optional<int32_t> ActiveClipSets::advance_of_id(project::NoteRowId id, const Advance& advance) {
	Block* block = block_of_id(id);
	if (block == nullptr) {
		return std::nullopt;
	}
	PlayedSetCore* set = &block->set();
	return block->engine.advance(advance, std::span<PlayedSetCore* const>{&set, 1});
}

std::optional<int32_t> ActiveClipSets::row_value_of(project::NoteRowId id, int32_t dimension) {
	const Block* block = block_of_id(id);
	return block != nullptr ? std::optional{block->set().value(dimension)} : std::nullopt;
}

bool ActiveClipSets::has_automation_of(const NoteRow* row) {
	bool any = false;
	for_each_of(row, [&](Block& block) {
		PlayedSetCore* set = &block.set();
		any = any || block.engine.has_automation(std::span<PlayedSetCore* const>{&set, 1});
	});
	return any;
}

void ActiveClipSets::pingponged_of(const NoteRow* row) {
	for_each_of(row, [](Block& block) {
		block.set().reverse_interpolations();
		block.set().schedule_now();
		block.engine.schedule_now();
	});
}

std::optional<int32_t> ActiveClipSets::advance_of(const NoteRow* row, const Advance& advance) {
	std::optional<int32_t> next;
	for_each_of(row, [&](Block& block) {
		PlayedSetCore* set = &block.set();
		if (const std::optional<int32_t> ticks =
		        block.engine.advance(advance, std::span<PlayedSetCore* const>{&set, 1})) {
			next = std::min(next.value_or(*ticks), *ticks);
		}
	});
	return next;
}

std::optional<int32_t> ActiveClipSets::advance(const Advance& /*advance*/) {
	return std::nullopt; // each set keeps its own schedule: advance_set steps it
}

std::optional<int32_t> ActiveClipSets::advance_set(const ParamCollection& collection, const Advance& advance) {
	Block* block = block_of(collection);
	if (block == nullptr) {
		return std::nullopt;
	}
	PlayedSetCore* set = &block->set();
	return block->engine.advance(advance, std::span<PlayedSetCore* const>{&set, 1});
}

bool ActiveClipSets::has_automation() {
	bool any = false;
	for_each_bound([&](Block& block) {
		PlayedSetCore* set = &block.set();
		any = any || block.engine.has_automation(std::span<PlayedSetCore* const>{&set, 1});
	});
	return any;
}

void ActiveClipSets::schedule_now(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().schedule_now();
	}
}

void ActiveClipSets::pingponged(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().reverse_interpolations();
	}
}

void ActiveClipSets::schedule_all_now() {
	for_each_bound([](Block& block) { block.engine.schedule_now(); });
}

void ActiveClipSets::sought(const ParamCollection& collection, int32_t key, const project::lane_play::Context& where) {
	if (Block* block = block_of(collection)) {
		seekSlot(block->set(), key, where);
	}
}

void ActiveClipSets::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	if (Block* block = block_of(collection)) {
		grabSlot(block->set(), key, pos, length);
	}
}

std::optional<int32_t> ActiveClipSets::played(const ParamCollection& collection, int32_t key) const {
	const Block* block = block_of(collection);
	const int32_t slot = block != nullptr ? block->set().slot_of(key) : -1;
	return slot >= 0 ? std::optional{block->set().value(slot)} : std::nullopt;
}

bool ActiveClipSets::overriding(const ParamCollection& collection, int32_t key) const {
	const Block* block = block_of(collection);
	const int32_t slot = block != nullptr ? block->set().slot_of(key) : -1;
	return slot >= 0 && block->set().state(slot).overriding != 0;
}

void ActiveClipSets::apply(const PlayerCommand& command) {
	if (Block* block = block_of(*command.collection)) {
		applyCommand(block->set(), command);
	}
}

void ActiveClipSets::Block::changed(SetKind /*kind*/, int32_t key, int32_t old_value, int32_t new_value) {
#if ALPHA_OR_BETA_VERSION
	playerReactions++;
#endif
	owner->repoint(); // the row this set is now in, if rows moved since
	InstrumentClip* clip = owner->clip_;
	if (kind == nullptr || clip == nullptr || !clip->isActiveOnOutput()) {
		return;
	}
	std::optional<RowTarget> target;
	if (row != nullptr) {
		target = RowTarget{.drum = row->drum, .y = row->heard_y()};
	}
	else if (is_row) {
		// A row played from its published record reacts as its player names it; a row gone reacts to nothing
		const RowPlayer* player = row_id && !owner->walks() ? clip->player().row_player(*row_id) : nullptr;
		if (player == nullptr || player->record == nullptr) {
			return;
		}
		target = RowTarget{.drum = player->drum, .y = player->record->y};
	}
	kind->react(*owner, target, key, old_value, new_value);
}

namespace {
std::span<const int32_t> expression_keys(const ParamCollection& /*collection*/, std::span<int32_t> /*scratch*/) {
	return kKeys;
}

/// A MIDI clip's CC lanes, keyed by their CC numbers (those past the room are left out).
std::span<const int32_t> cc_keys(const ParamCollection& collection, std::span<int32_t> scratch) {
	const auto& ccs = static_cast<const MIDIParamCollection&>(collection);
	const std::size_t count = std::min(ccs.params.size(), scratch.size());
	for (std::size_t i = 0; i < count; i++) {
		scratch[i] = ccs.params[i].cc;
	}
	return scratch.first(count);
}

/// The owner of @p clip's sets (@p row's, given one), as the view knows it: a kit row's drum or a melodic row in the
/// clip, a synth's or kit's clip, a MIDI or CV clip itself. None for one with no id.
std::optional<project::OwnerKey> ownerKeyOf(const InstrumentClip& clip, std::optional<RowTarget> row) {
	const uint32_t clipId = clip.id();
	if (row) {
		if (row->drum == nullptr) {
			return project::OwnerKey{.owner = project::OwnerId::note_row(clipId, row->y)};
		}
		const std::optional<uint32_t> drum = row->drum->id();
		return drum ? std::optional{project::OwnerKey{.owner = project::OwnerId::drum(*drum), .clip_id = clipId}}
		            : std::nullopt;
	}
	if (clip.output != nullptr && (clip.output->type == OutputType::SYNTH || clip.output->type == OutputType::KIT)) {
		const std::optional<uint32_t> output = clip.output->id();
		return output
		           ? std::optional{project::OwnerKey{.owner = project::OwnerId::instrument(*output), .clip_id = clipId}}
				   : std::nullopt;
	}
	return project::OwnerKey{.owner = project::OwnerId::clip(clipId)};
}

/// A CC change is sent as the collection's notify sent it: through its instrument, while its output plays.
void react_cc(ActiveClipSets& player, std::optional<RowTarget> /*row*/, int32_t key, int32_t old_value,
              int32_t new_value) {
	InstrumentClip& clip = *player.clip();
	if (currentSong != nullptr) {
		ccReaction(*currentSong, *static_cast<MIDIInstrument*>(clip.output), key, old_value, new_value);
	}
	modulation::tellViewPlayedValueChanged(ownerKeyOf(clip, std::nullopt));
}

constexpr std::array<int32_t, note_devices::arp::params::kParamCount> kArpKeys = [] {
	std::array<int32_t, note_devices::arp::params::kParamCount> keys{};
	for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; i++) {
		keys[i] = static_cast<int32_t>(i);
	}
	return keys;
}();

std::span<const int32_t> arp_keys(const ParamCollection& collection, std::span<int32_t> /*scratch*/) {
	const auto count =
	    static_cast<std::size_t>(const_cast<ParamSet&>(static_cast<const ParamSet&>(collection)).getNumParams());
	return std::span<const int32_t>{kArpKeys}.first(std::min(count, kArpKeys.size()));
}

/// A clip's arp set is read each block by its arpeggiator: a change raises the view flag alone.
void react_arp(ActiveClipSets& player, std::optional<RowTarget> row, int32_t /*key*/, int32_t /*old_value*/,
               int32_t /*new_value*/) {
	modulation::tellViewPlayedValueChanged(ownerKeyOf(*player.clip(), row));
}

/// The receiver the set's manager told, as ExpressionParamSet::notifyParamModifiedInSomeWay does: the row's drum, or
/// the clip's instrument (a row's per-note event, or the clip's mono event).
void react_expression(ActiveClipSets& player, std::optional<RowTarget> row, int32_t key, int32_t old_value,
                      int32_t new_value) {
	InstrumentClip& clip = *player.clip();
	expressionReaction(clip, row, key, old_value, new_value);
	modulation::tellViewPlayedValueChanged(ownerKeyOf(clip, row));
}
} // namespace

const BlockKind kMonoExpression{.kind = SetKind::EXPRESSION, .keys = &expression_keys, .react = &react_expression};
const BlockKind kRowExpression{.kind = SetKind::EXPRESSION, .keys = &expression_keys, .react = &react_expression};
const BlockKind kClipCCs{.kind = SetKind::CCS, .keys = &cc_keys, .react = &react_cc};
const BlockKind kClipArp{.kind = SetKind::ARP, .keys = &arp_keys, .react = &react_arp};
const BlockKind kRowArp{.kind = SetKind::ARP, .keys = &arp_keys, .react = &react_arp};

} // namespace deluge::players
