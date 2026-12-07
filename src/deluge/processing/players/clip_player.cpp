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

#include "processing/players/clip_player.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/expression_receiver.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include <array>
#include <optional>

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
		return row.drum != nullptr && row.drum->type == DrumType::SOUND;
	case OutputType::SYNTH:
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		return true;
	default:
		return false;
	}
}

ClipPlayer::~ClipPlayer() {
	unbind();
}

bool ClipPlayer::reserve_rows(int32_t rows) {
	if (rows <= row_capacity()) {
		return false;
	}
	// Room is made off the render: the render may be stepping the blocks already there, which do not move
	AudioExcludedSection section;
	rows_.reserve(static_cast<std::size_t>(rows));
	while (row_capacity() < rows) {
		auto block = std::make_unique<RowBlock>();
		block->owner = this;
		block->set().listen(block.get(), SetKind::EXPRESSION);
		rows_.push_back(std::move(block));
	}
	return true;
}

void ClipPlayer::bind_block(Block& block, const BlockKind& kind, ParamCollection& collection, NoteRow* row) {
	if (Binding* previous = collection.binding(); previous != nullptr && previous != this) {
		previous->sourceGone(collection); // one player per set
	}
	block.owner = this;
	block.kind = &kind;
	block.row = row;
	block.is_row = row != nullptr;
	const Position at = positionOf(clip_, row);
	block.engine.reset(at);
	block.set().listen(&block, kind.kind);
	block.set().bind(PublishedSource{collection}, kind.keys(collection), at, {});
	collection.setBinding(this);
}

template <class Fn>
void ClipPlayer::for_each_bound(Fn fn) {
	if (mono_.set().bound()) {
		fn(mono_);
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		if (rows_[i]->set().bound()) {
			fn(*rows_[i]);
		}
	}
}

void ClipPlayer::bind(InstrumentClip* clip) {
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
			bind_block(mono_, kMonoExpression, *set, nullptr);
		}
	}
	else if (mono_.set().bound()) {
		mono_.set().unbind();
	}
	// The same clip again (its rows changed): a row whose set is played already keeps its block and where it stands,
	// pointed at the row where it now is; a block whose set is gone is freed; a new row takes a free block where there
	// is room, and is otherwise left to its manager (never taking a bound row's block)
	for (int32_t i = 0; i < rows_bound_; i++) {
		rows_[i]->row = nullptr; // unseen until a row holds its set
	}
	for (NoteRow& row : clip_->noteRows) {
		ParamCollection* set = rowExpressionPlayed(*clip_, row) ? expression_of(row.paramManager) : nullptr;
		if (set == nullptr) {
			continue;
		}
		if (Block* block = block_of(*set)) {
			block->row = &row;
		}
	}
	// Free the unseen: swap each to the end of the bound blocks
	for (int32_t i = 0; i < rows_bound_;) {
		Block& block = *rows_[i];
		if (block.row != nullptr) {
			i++;
			continue;
		}
		if (block.set().bound()) {
			ParamCollection* old = block.set().source().collection();
			old->notePlayedTo(block.engine.at().pos, block.engine.at().length);
			if (old->binding() == this) {
				old->setBinding(nullptr);
			}
			block.set().unbind();
		}
		std::swap(rows_[i], rows_[rows_bound_ - 1]);
		rows_bound_--;
	}
	// New rows into free blocks, while there is room
	for (NoteRow& row : clip_->noteRows) {
		ParamCollection* set = rowExpressionPlayed(*clip_, row) ? expression_of(row.paramManager) : nullptr;
		if (set == nullptr || block_of(*set) != nullptr) {
			continue;
		}
		if (rows_bound_ >= row_capacity()) {
			break; // no room: the rest stay on their managers until room is made (reserveExpressionRoom announces it)
		}
		bind_block(*rows_[rows_bound_], kRowExpression, *set, &row);
		rows_bound_++;
	}
	pointed_ = ParamCollection::anySetChanges();
}

void ClipPlayer::repoint() {
	const uint32_t changes = ParamCollection::anySetChanges();
	if (changes == pointed_ || clip_ == nullptr) {
		return;
	}
	pointed_ = changes;
	for (int32_t i = 0; i < rows_bound_; i++) {
		Block& block = *rows_[i];
		block.row = nullptr;
		if (!block.set().bound()) {
			continue;
		}
		for (NoteRow& row : clip_->noteRows) {
			if (row.paramManager.getExpressionParamSet() == block.set().source().collection()) {
				block.row = &row;
				break;
			}
		}
	}
}

void ClipPlayer::unbind() {
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	const auto release = [&](Block& block) {
		if (!block.set().bound()) {
			return;
		}
		ParamCollection* collection = block.set().source().collection();
		collection->notePlayedTo(block.engine.at().pos, block.engine.at().length);
		if (collection->binding() == this) {
			collection->setBinding(nullptr);
		}
		block.set().unbind();
		block.row = nullptr;
	};
	release(mono_);
	for (int32_t i = 0; i < rows_bound_; i++) {
		release(*rows_[i]);
	}
	rows_bound_ = 0;
	clip_ = nullptr;
}

bool ClipPlayer::plays(const InstrumentClip& clip) const {
	if (clip_ != &clip) {
		return false;
	}
	ParamCollection* own =
	    clipExpressionPlayed(clip) ? const_cast<InstrumentClip&>(clip).paramManager.getExpressionParamSet() : nullptr;
	if (own != nullptr ? mono_.set().source().collection() != own : mono_.set().bound()) {
		return false;
	}
	int32_t played = 0;
	for (const NoteRow& row : clip.noteRows) {
		ParamCollection* set =
		    rowExpressionPlayed(clip, row) ? const_cast<NoteRow&>(row).paramManager.getExpressionParamSet() : nullptr;
		if (set == nullptr) {
			continue;
		}
		const Block* block = block_of(*set);
		if (block == nullptr) {
			if (rows_bound_ < row_capacity()) {
				return false; // a row with room for it that it does not play
			}
			continue; // no room: what fits is played
		}
		if (block->row != &row) {
			return false;
		}
		played++;
	}
	return played == rows_bound_;
}

std::optional<int32_t> ClipPlayer::row_value(const NoteRow& row, int32_t dimension) const {
	const_cast<ClipPlayer*>(this)->repoint();
	for (int32_t i = 0; i < rows_bound_; i++) {
		if (rows_[i]->row == &row && rows_[i]->set().bound()) {
			return rows_[i]->set().value(dimension);
		}
	}
	return std::nullopt;
}

void ClipPlayer::tick_samples(int32_t samples) {
	for_each_bound([&](Block& block) {
		PlayedSetCore* set = &block.set();
		block.engine.tick_samples(samples, std::span<PlayedSetCore* const>{&set, 1});
	});
}

const NoteRow* ClipPlayer::row_of(const ParamCollection& collection) const {
	const_cast<ClipPlayer*>(this)->repoint();
	const Block* block = block_of(collection);
	return block != nullptr ? block->row : nullptr;
}

bool ClipPlayer::current(const ParamCollection& collection) const {
	const Block* block = block_of(collection);
	return block != nullptr && block->set().current();
}

void ClipPlayer::follow() {
	repoint();
	for_each_bound([&](Block& block) { block.set().follow(positionOf(clip_, block.row)); });
}

void ClipPlayer::poison() const {
#ifdef DELUGE_HOST
	const_cast<ClipPlayer*>(this)->for_each_bound([](Block& block) { block.set().poison_cursors(); });
#endif
}

ClipPlayer::Block* ClipPlayer::block_of(const ParamCollection& collection) {
	if (mono_.set().bound() && mono_.set().source().collection() == &collection) {
		return &mono_;
	}
	for (int32_t i = 0; i < rows_bound_; i++) {
		if (rows_[i]->set().bound() && rows_[i]->set().source().collection() == &collection) {
			return rows_[i].get();
		}
	}
	return nullptr;
}

const ClipPlayer::Block* ClipPlayer::block_of(const ParamCollection& collection) const {
	return const_cast<ClipPlayer*>(this)->block_of(collection);
}

void ClipPlayer::sourceGone(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().unbind();
		block->row = nullptr;
	}
}

std::optional<int32_t> ClipPlayer::advance(const Advance& /*advance*/) {
	return std::nullopt; // each set keeps its own schedule: advance_set steps it
}

std::optional<int32_t> ClipPlayer::advance_set(const ParamCollection& collection, const Advance& advance) {
	Block* block = block_of(collection);
	if (block == nullptr) {
		return std::nullopt;
	}
	PlayedSetCore* set = &block->set();
	return block->engine.advance(advance, std::span<PlayedSetCore* const>{&set, 1});
}

bool ClipPlayer::has_automation() {
	bool any = false;
	for_each_bound([&](Block& block) {
		PlayedSetCore* set = &block.set();
		any = any || block.engine.has_automation(std::span<PlayedSetCore* const>{&set, 1});
	});
	return any;
}

void ClipPlayer::schedule_now(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().schedule_now();
	}
}

void ClipPlayer::pingponged(const ParamCollection& collection) {
	if (Block* block = block_of(collection)) {
		block->set().reverse_interpolations();
	}
}

void ClipPlayer::schedule_all_now() {
	for_each_bound([](Block& block) { block.engine.schedule_now(); });
}

void ClipPlayer::sought(const ParamCollection& collection, int32_t key, const project::lane_play::Context& where) {
	if (Block* block = block_of(collection)) {
		seekSlot(block->set(), key, where);
	}
}

void ClipPlayer::grabbed(const ParamCollection& collection, int32_t key, int32_t pos, int32_t length) {
	if (Block* block = block_of(collection)) {
		grabSlot(block->set(), key, pos, length);
	}
}

std::optional<int32_t> ClipPlayer::played(const ParamCollection& collection, int32_t key) const {
	const Block* block = block_of(collection);
	const int32_t slot = block != nullptr ? block->set().slot_of(key) : -1;
	return slot >= 0 ? std::optional{block->set().value(slot)} : std::nullopt;
}

bool ClipPlayer::overriding(const ParamCollection& collection, int32_t key) const {
	const Block* block = block_of(collection);
	const int32_t slot = block != nullptr ? block->set().slot_of(key) : -1;
	return slot >= 0 && block->set().state(slot).overriding != 0;
}

void ClipPlayer::apply(const PlayerCommand& command) {
	if (Block* block = block_of(*command.collection)) {
		applyCommand(block->set(), command);
	}
}

void ClipPlayer::Block::changed(SetKind /*kind*/, int32_t key, int32_t old_value, int32_t new_value) {
#if ALPHA_OR_BETA_VERSION
	playerReactions++;
#endif
	owner->repoint(); // the row this set is now in, if rows moved since
	InstrumentClip* clip = owner->clip_;
	if (kind == nullptr || clip == nullptr || !clip->isActiveOnOutput() || (is_row && row == nullptr)) {
		return;
	}
	kind->react(*owner, row, key, old_value, new_value);
}

namespace {
std::span<const int32_t> expression_keys(const ParamCollection& /*collection*/) {
	return kKeys;
}

/// The receiver the set's manager told, as ExpressionParamSet::notifyParamModifiedInSomeWay does: the row's drum, or
/// the clip's instrument (a row's per-note event, or the clip's mono event).
void react_expression(ClipPlayer& player, NoteRow* row, int32_t key, int32_t old_value, int32_t new_value) {
	InstrumentClip& clip = *player.clip();
	const model::ExpressionReceiver receiver = model::expressionReceiverOf(clip, row);
	if (receiver.drum != nullptr) {
		if (old_value != new_value) {
			receiver.drum->polyphonicExpressionEventOnChannelOrNote(new_value, key, row->y(), MIDICharacteristic::NOTE);
		}
	}
	else if (receiver.melodic != nullptr && receiver.melodic->expressionChangeMatters(old_value, new_value, key)) {
		if (row != nullptr) {
			receiver.melodic->polyphonicExpressionEventOnChannelOrNote(new_value, key, row->y(),
			                                                           MIDICharacteristic::NOTE);
		}
		else {
			receiver.melodic->monophonicExpressionEvent(new_value, key);
		}
	}
	(row != nullptr ? row->paramManager : clip.paramManager).tellViewPlayedValueChanged();
}
} // namespace

const BlockKind kMonoExpression{
    .kind = SetKind::EXPRESSION, .keys = &expression_keys, .react = &react_expression, .reports_seek = false};
const BlockKind kRowExpression{
    .kind = SetKind::EXPRESSION, .keys = &expression_keys, .react = &react_expression, .reports_seek = false};

} // namespace deluge::players
