#pragma once

/// @file
/// @brief The legacy answers a root scene's facts stand for (`ui/scenes/root_scene.h`): the context type, the knobs'
///        context and AFFECT ENTIRE, which legacy code still asks the root view by its old names.

#include "definitions_cxx.hpp"
#include "model/output.h"
#include "ui/scenes/root_scene.h"

namespace deluge::ports {

/// @brief `getUIContextType()` for a root that answers for @p context.
[[nodiscard]] UIType ui_context_type(deluge::ui::scenes::RootContext context);

/// @brief `getAffectEntire()`: AFFECT ENTIRE as the model holds it for @p from.
[[nodiscard]] bool affect_entire(deluge::ui::scenes::AffectEntireFrom from);

/// @name The root view's answers
/// What legacy code asks of the root view up now, by its old names; the neutral answer with no root view up.
/// @{
/// @brief `getUIType()`: the root view's own type.
[[nodiscard]] UIType root_ui_type();
/// @brief `getUIContextType()`: the type the root answers for (the automation view over a clip answers its own).
[[nodiscard]] UIType root_ui_context_type();
/// @brief `getAffectEntire()` of the root view.
[[nodiscard]] bool root_affect_entire();
/// @brief The rows the root scene does not show @p output on, which a UI over it about that output greys (the audio
///        input's choice).
[[nodiscard]] uint32_t root_rows_not_showing(const Output* output);
/// @}

} // namespace deluge::ports
