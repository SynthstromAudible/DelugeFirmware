#include "processing/players/reaction_counts.h"

namespace deluge::players {

ReactionCounts& reactionCounts() {
	static ReactionCounts counts;
	return counts;
}

} // namespace deluge::players
