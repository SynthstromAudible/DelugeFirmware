/// @file
/// @brief A fixed-camera projection for pseudo-3D line drawings on the OLED: `Vec3`, `Camera`, `Projected`,
/// `project` and `faces_camera`. Not real 3D: a rotation and a scale per point, with no depth buffer; a drawing decides
/// what is hidden by which way a point faces.

export module deluge.ui.gfx.oled.projection;
import std.compat;

export namespace deluge::ui::gfx::oled {

/// @brief A point in the object's own space: x right, y up, z towards the viewer.
struct Vec3 {
	float x, y, z;
};

/// @brief Where the drawing is seen from: turned by @p yaw about y, then tilted by @p pitch about x (positive looks
/// down on the object), scaled, and centred on (@p cx, @p cy) in panel pixels.
struct Camera {
	float yaw = -0.45f;  ///< Radians about the vertical axis.
	float pitch = 0.42f; ///< Radians about the horizontal axis; positive looks down.
	float scale = 1.f;   ///< Pixels per object unit.
	float cx = 64.f;     ///< The object's origin on the panel, x.
	float cy = 28.f;     ///< The object's origin on the panel, y.
};

/// @brief A projected point: its panel pixel and its depth.
struct Projected {
	int32_t x;   ///< Panel column, rounded.
	int32_t y;   ///< Panel row, rounded.
	float depth; ///< Larger is nearer the viewer.
};

/// @brief @p p seen through @p c: rotated by the yaw about y, then the pitch about x; the panel's x is the rotated x
/// times the scale from cx, its y the rotated y times the scale up from cy.
/// @param c The camera.
/// @param p The point.
/// @return Its pixel and depth.
[[nodiscard]] inline Projected project(const Camera& c, Vec3 p) {
	const float cos_yaw = std::cos(c.yaw);
	const float sin_yaw = std::sin(c.yaw);
	const float x1 = (p.x * cos_yaw) + (p.z * sin_yaw);
	const float z1 = (-p.x * sin_yaw) + (p.z * cos_yaw);
	const float cos_pitch = std::cos(c.pitch);
	const float sin_pitch = std::sin(c.pitch);
	// Looking down: a point further towards the viewer (z1) sits lower on the panel
	const float y2 = (p.y * cos_pitch) - (z1 * sin_pitch);
	const float depth = (p.y * sin_pitch) + (z1 * cos_pitch);
	return {.x = static_cast<int32_t>(std::lround(c.cx + (x1 * c.scale))),
	        .y = static_cast<int32_t>(std::lround(c.cy - (y2 * c.scale))),
	        .depth = depth};
}

/// @brief Whether the point at angle @p theta round a surface of revolution about y (x = cos θ, z = sin θ) faces the
/// viewer: its outward direction's depth is above the axis's.
/// @param c     The camera.
/// @param theta Radians round the axis; π/2 points at +z.
/// @return True when that side of the surface is the near one.
[[nodiscard]] inline bool faces_camera(const Camera& c, float theta) {
	return project(c, {.x = std::cos(theta), .y = 0.f, .z = std::sin(theta)}).depth
	       > project(c, {.x = 0.f, .y = 0.f, .z = 0.f}).depth;
}

} // namespace deluge::ui::gfx::oled
