/// @file
/// @brief The helpers `nodes/detail.h` declares out of line.

#include "ui/scenes/menu/nodes/detail.h"

#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

std::string_view node_title(const MenuState& state, deluge::ui::shell::TextScratch& scratch) {
	const Node* node = state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
	return node != nullptr ? deluge_profile().text_or_digits(node->title, scratch) : std::string_view{};
}

} // namespace deluge::ui::scenes::menu::nodes
