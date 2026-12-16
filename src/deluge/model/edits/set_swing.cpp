#include "model/edits/set_swing.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/song.h"
#include <expected>

namespace deluge::edits {

std::expected<Inverse, Error> SetSwing::apply(Context& ctx) {
	Inverse inverse = make_inverse<SetSwing>(ctx.model.groove.swing_amount);
	ctx.model.groove.swing_amount = swing_;
	return inverse;
}

} // namespace deluge::edits
