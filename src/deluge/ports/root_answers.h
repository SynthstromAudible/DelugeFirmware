#pragma once

/// @file
/// @brief The legacy answers a root scene's facts stand for (`ui/scenes/root_scene.h`): the context type, the knobs'
///        context and AFFECT ENTIRE, which legacy code still asks the root view by its old names.

#include "definitions_cxx.hpp"
#include "ui/scenes/root_scene.h"

namespace deluge::ports {

/// @brief `getUIContextType()` for a root that answers for @p context.
[[nodiscard]] UIType ui_context_type(deluge::ui::scenes::RootContext context);

/// @brief `getUIModControllableContext()` for a root whose knobs edit @p knobs.
[[nodiscard]] UIModControllableContext knobs_context(deluge::ui::scenes::KnobsOn knobs);

/// @brief `getAffectEntire()`: AFFECT ENTIRE as the model holds it for @p from.
[[nodiscard]] bool affect_entire(deluge::ui::scenes::AffectEntireFrom from);

} // namespace deluge::ports
