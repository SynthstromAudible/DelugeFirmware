#pragma once

/// @file
/// @brief A write of an effect chain: a kit's or an audio track's chain lives in its output's record, the master's in
///        the song's own record, so writing a chain is a write of that record, through the record's one write path.

#include "project/fx_chain.h"
#include "project/record_store.h"

#include <utility>
#include <variant>

namespace deluge::project {

struct DocOutput;

/// @brief One chain, to write, while its owner's record write lasts. A reference taken through it is good until the
/// write ends.
class ChainWriter {
public:
	ChainWriter(RecordWriter<DocOutput> writer, FxChain& chain) noexcept
	    : writer_{std::in_place_index<0>, std::move(writer)}, chain_{&chain} {}
	ChainWriter(RecordWriter<FxChain> writer, FxChain& chain) noexcept
	    : writer_{std::in_place_index<1>, std::move(writer)}, chain_{&chain} {}
	ChainWriter(ChainWriter&&) noexcept = default;
	ChainWriter(const ChainWriter&) = delete;
	ChainWriter& operator=(const ChainWriter&) = delete;
	ChainWriter& operator=(ChainWriter&&) = delete;
	~ChainWriter() = default;

	/// @return The chain.
	[[nodiscard]] FxChain& chain() const { return *chain_; }

private:
	std::variant<RecordWriter<DocOutput>, RecordWriter<FxChain>> writer_;
	FxChain* chain_;
};

} // namespace deluge::project
