export module deluge.ui.widgets.oled.objects;
import std.compat;
export import deluge.ui.widgets.oled.frame;
import deluge.ui.gfx.oled.geometry;

/// @file
/// @brief The objects family: a resonator's SHAPE drawn as the object it models, in pseudo-3D (the OP-1's way: a
///        fixed camera, line drawings, near edges solid and hidden ones dotted or dropped, no fills). Pure layout: the
///        pose comes from an engine's drawing function.

export namespace deluge::ui::widgets::oled {

/// @brief Which object a modal resonator's STRUCTURE models.
enum class ObjectKind : uint8_t { Bar, Bell, Drum, Plate };

/// @brief An object's shape and where it is in its main mode now.
struct ObjectPose {
	ObjectKind kind;
	/// 0..1 (clamped). Bar: a free bar to a marimba bar's undercut. Bell: a minor-third bell to a major-third one.
	/// Drum: a straight shell to a timpani kettle. Plate: thin to thick.
	float shape;
	/// -1..1 (clamped): the object's main mode. Bar: its first free-free mode. Bell: the lip's (2,0) oval. Drum: the
	/// head's fundamental. Plate: its (1,1) mode.
	float deflection;
};

/// @brief The object, seen through a fixed camera for its kind fitted to @p body; nothing is drawn outside @p body.
/// @param f    the frame to draw into
/// @param body the area, frame-local
/// @param pose which object, its shape and its deflection
void resonator_object(OledFrame& f, gfx::oled::Rect body, ObjectPose pose);

} // namespace deluge::ui::widgets::oled
