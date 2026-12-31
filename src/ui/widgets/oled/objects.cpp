module deluge.ui.widgets.oled.objects;
import std.compat;
import deluge.ui.gfx.oled.projection;
import deluge.ui.widgets.oled.frame;

namespace deluge::ui::widgets::oled {

namespace {

using gfx::oled::Camera;
using gfx::oled::Projected;
using gfx::oled::Vec3;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTau = 2.f * kPi;

/// @brief Draws projected segments into a region, keeping one dot phase across a dotted run so it doesn't clump.
class Pen {
public:
	Pen(OledFrame& f, Camera c) : f_(&f), c_(c) {}

	void segment(Projected a, Projected b, bool dotted) {
		if (!dotted) {
			f_->line(a.x, a.y, b.x, b.y);
			return;
		}
		const int32_t n = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
		for (int32_t k = 0; k <= n; k++) {
			if (((dot_++) & 1) == 0) {
				const float u = n > 0 ? static_cast<float>(k) / static_cast<float>(n) : 0.f;
				f_->pixel(a.x + static_cast<int32_t>(std::lround(u * static_cast<float>(b.x - a.x))),
				          a.y + static_cast<int32_t>(std::lround(u * static_cast<float>(b.y - a.y))));
			}
		}
	}
	void segment(Vec3 a, Vec3 b, bool dotted) { segment(at(a), at(b), dotted); }
	[[nodiscard]] Projected at(Vec3 p) const { return gfx::oled::project(c_, p); }
	[[nodiscard]] const Camera& camera() const { return c_; }

private:
	OledFrame* f_;
	Camera c_;
	uint32_t dot_ = 0;
};

/// @brief The camera @p base drew at in the 29-row body, refitted to a @p w × @p h region: scaled with the body's
///        height, but no wider than the region lets an object @p natural_w columns wide at scale 1 be; centred across.
Camera fitted(Camera base, float natural_w, int32_t w, int32_t h) {
	const float fit = std::min(static_cast<float>(h) / 29.f, static_cast<float>(w - 4) / natural_w);
	base.scale *= fit;
	base.cy *= fit;
	base.cx = static_cast<float>(w) / 2.f;
	return base;
}

/// @brief A surface of revolution about y: rings at @p n heights, each ring's near half solid and far half dotted on
///        the first ring and dropped below it (the last ring keeps its far half dotted when @p back_last_ring), the
///        silhouette joined down both sides; only every @p ring_every ring is drawn between the first and last.
template <typename Radius, typename Height, typename Wobble>
void revolve(Pen& pen, Radius radius, Height height, Wobble wobble, int n, bool back_last_ring, int ring_every) {
	constexpr int kSeg = 36;
	Projected left_prev{};
	Projected right_prev{};
	for (int i = 0; i < n; i++) {
		const float v = static_cast<float>(i) / static_cast<float>(n - 1);
		Projected prev{};
		Projected left{.x = std::numeric_limits<int32_t>::max(), .y = 0, .depth = 0.f};
		Projected right{.x = std::numeric_limits<int32_t>::min(), .y = 0, .depth = 0.f};
		const bool ring = i == 0 || i == n - 1 || i % ring_every == 0;
		for (int k = 0; k <= kSeg; k++) {
			const float th = kTau * static_cast<float>(k) / kSeg;
			const float r = radius(v) * wobble(v, th);
			const Projected q = pen.at({.x = r * std::cos(th), .y = height(v), .z = r * std::sin(th)});
			if (k > 0 && ring) {
				const bool front = gfx::oled::faces_camera(pen.camera(), th - (kTau / kSeg / 2));
				if (front || i == 0 || (back_last_ring && i == n - 1)) {
					pen.segment(prev, q, !front && i != 0);
				}
			}
			left = q.x < left.x ? q : left;
			right = q.x > right.x ? q : right;
			prev = q;
		}
		if (i > 0) {
			pen.segment(left_prev, left, false);
			pen.segment(right_prev, right, false);
		}
		left_prev = left;
		right_prev = right;
	}
}

/// @brief A bar: a slab whose underside is undercut by @p shape (a marimba bar's arch), flexing in its first
///        free-free mode by @p deflection, on two cords at its nodes.
void bar(Pen& pen, float shape, float deflection) {
	constexpr float kL = 104.f;
	constexpr float kWidth = 16.f;
	constexpr float kT = 8.f;
	constexpr int kN = 40;
	const float bend = 4.f * deflection;
	const auto mode = [](float u) { return std::cos(kTau * (u - 0.5f)) + 0.163f; };
	const auto arch = [](float u) { return (u > 0.18f && u < 0.82f) ? std::sin(kPi * (u - 0.18f) / 0.64f) : 0.f; };
	const auto top = [&](float u, float z) {
		return Vec3{.x = (u - 0.5f) * kL, .y = (kT / 2) + (bend * mode(u)), .z = z};
	};
	const auto bottom = [&](float u, float z) {
		return Vec3{.x = (u - 0.5f) * kL, .y = (-kT / 2) + (bend * mode(u)) + (arch(u) * shape * 6.f), .z = z};
	};
	constexpr float kNear = kWidth / 2;
	constexpr float kFar = -kWidth / 2;
	for (int k = 1; k <= kN; k++) {
		const float u0 = static_cast<float>(k - 1) / kN;
		const float u1 = static_cast<float>(k) / kN;
		pen.segment(top(u0, kNear), top(u1, kNear), false);
		pen.segment(top(u0, kFar), top(u1, kFar), false);
		pen.segment(bottom(u0, kNear), bottom(u1, kNear), false); // the near bottom edge: the undercut
	}
	for (const float u : {0.f, 1.f}) {
		pen.segment(top(u, kNear), top(u, kFar), false);
		pen.segment(top(u, kNear), bottom(u, kNear), false);
	}
	pen.segment(top(1.f, kFar), bottom(1.f, kFar), false);
	pen.segment(bottom(1.f, kNear), bottom(1.f, kFar), false);
	for (const float u : {0.224f, 0.776f}) { // the cords under the nodes
		pen.segment(Vec3{.x = (u - 0.5f) * kL, .y = (-kT / 2) - 4.f, .z = kNear + 5.f},
		            Vec3{.x = (u - 0.5f) * kL, .y = (-kT / 2) - 4.f, .z = kFar - 5.f}, true);
	}
}

/// @brief A bell: crown, waist and a flared lip, a minor-third bell at @p shape 0 to a major-third one at 1; the lip
///        breathes in its (2,0) mode by @p deflection.
void bell(Pen& pen, float shape, float deflection) {
	const float breathe = 0.14f * deflection;
	const auto radius = [&](float v) {
		const float waist = 0.5f + (0.1f * v) - ((0.07f - (0.05f * shape)) * std::sin(kPi * v));
		return (waist + ((0.32f + (0.18f * shape)) * std::pow(v, 3.5f))) * 18.f;
	};
	const auto height = [](float v) { return -v * 27.f; };
	const auto wobble = [&](float v, float th) { return 1.f + (breathe * std::pow(v, 3.f) * std::cos(2.f * th)); };
	revolve(pen, radius, height, wobble, 13, true, 6);
	pen.segment(Vec3{.x = 0.f, .y = 0.f, .z = 0.f}, Vec3{.x = 0.f, .y = 3.f, .z = 0.f}, false); // the canon
}

/// @brief A drum: the head on top bowing in its fundamental by @p deflection (a ring and two diameters), the shell
///        below from straight (@p shape 0) to a timpani kettle (1).
void drum(Pen& pen, float shape, float deflection) {
	constexpr float kR = 26.f;
	constexpr float kH = 12.f;
	const float bow = 5.f * deflection;
	const auto radius = [&](float v) {
		const float bowl = std::sqrt(std::max(0.f, 1.f - (v * v * 0.92f)));
		return kR * ((shape * bowl) + (1.f - shape));
	};
	const auto height = [](float v) { return -v * kH; };
	revolve(pen, radius, height, [](float, float) { return 1.f; }, 4, false, 1);
	const auto head_y = [&](float r) { return -bow * std::cos(kPi / 2 * r); };
	constexpr float kRing = 0.55f;
	Projected prev{};
	for (int k = 0; k <= 36; k++) {
		const float th = kTau * static_cast<float>(k) / 36.f;
		const Projected q =
		    pen.at({.x = kR * kRing * std::cos(th), .y = head_y(kRing), .z = kR * kRing * std::sin(th)});
		if (k > 0) {
			pen.segment(prev, q, true);
		}
		prev = q;
	}
	for (const float th : {0.4f, 1.97f}) {
		for (int k = 1; k <= 16; k++) {
			const float r0 = -1.f + (2.f * static_cast<float>(k - 1) / 16.f);
			const float r1 = -1.f + (2.f * static_cast<float>(k) / 16.f);
			pen.segment(Vec3{.x = kR * r0 * std::cos(th), .y = head_y(std::fabs(r0)), .z = kR * r0 * std::sin(th)},
			            Vec3{.x = kR * r1 * std::cos(th), .y = head_y(std::fabs(r1)), .z = kR * r1 * std::sin(th)},
			            false);
		}
	}
}

/// @brief A plate: a slab thin (@p shape 0) to thick (1), its top bowing in the (1,1) mode by @p deflection, shown by
///        a 5×3 dotted grid across it.
void plate(Pen& pen, float shape, float deflection) {
	constexpr float kL = 92.f;
	constexpr float kD = 40.f;
	constexpr int kN = 16;
	const float t = 2.f + (5.f * shape);
	const float bow = 5.f * deflection;
	// u across 0..1 (x), w back to front 0..1 (z)
	const auto top = [&](float u, float w) {
		return Vec3{
		    .x = (u - 0.5f) * kL, .y = (t / 2) + (bow * std::sin(kPi * u) * std::sin(kPi * w)), .z = (w - 0.5f) * kD};
	};
	const auto bottom = [&](float u, float w) { return Vec3{.x = (u - 0.5f) * kL, .y = -t / 2, .z = (w - 0.5f) * kD}; };
	// The top's outline, the near face's bottom edge and the near ends' verticals
	pen.segment(top(0.f, 0.f), top(1.f, 0.f), false);
	pen.segment(top(0.f, 1.f), top(1.f, 1.f), false);
	pen.segment(top(0.f, 0.f), top(0.f, 1.f), false);
	pen.segment(top(1.f, 0.f), top(1.f, 1.f), false);
	pen.segment(bottom(0.f, 1.f), bottom(1.f, 1.f), false);
	pen.segment(bottom(1.f, 1.f), bottom(1.f, 0.f), false);
	for (const float u : {0.f, 1.f}) {
		pen.segment(top(u, 1.f), bottom(u, 1.f), false);
	}
	pen.segment(top(1.f, 0.f), bottom(1.f, 0.f), false);
	// The mode grid: five lines across, three along, each following the bow
	const auto grid_line = [&](auto point) {
		for (int k = 1; k <= kN; k++) {
			pen.segment(point(static_cast<float>(k - 1) / kN), point(static_cast<float>(k) / kN), true);
		}
	};
	for (int i = 1; i <= 5; i++) {
		const float u = static_cast<float>(i) / 6.f;
		grid_line([&](float s) { return top(u, s); });
	}
	for (int j = 1; j <= 3; j++) {
		const float w = static_cast<float>(j) / 4.f;
		grid_line([&](float s) { return top(s, w); });
	}
}

} // namespace

void resonator_object(OledFrame& f, gfx::oled::Rect body, ObjectPose pose) {
	const float shape = std::isnan(pose.shape) ? 0.f : std::clamp(pose.shape, 0.f, 1.f);
	const float deflection = std::isnan(pose.deflection) ? 0.f : std::clamp(pose.deflection, -1.f, 1.f);
	f.region(body, [&](OledFrame& g) {
		// Each kind's camera as drawn in the 128 × 29 body under a title; cy is from the body's top
		switch (pose.kind) {
		case ObjectKind::Bar: {
			Pen pen{g, fitted({.yaw = -0.12f, .pitch = 0.5f, .scale = 1.f, .cy = 13.f}, 114.f, body.w, body.h)};
			bar(pen, shape, deflection);
			break;
		}
		case ObjectKind::Bell: {
			Pen pen{g, fitted({.yaw = -0.45f, .pitch = 0.36f, .scale = 0.8f, .cy = 3.f}, 42.f, body.w, body.h)};
			bell(pen, shape, deflection);
			break;
		}
		case ObjectKind::Drum: {
			Pen pen{g, fitted({.yaw = -0.45f, .pitch = 0.36f, .scale = 1.f, .cy = 9.f}, 56.f, body.w, body.h)};
			drum(pen, shape, deflection);
			break;
		}
		case ObjectKind::Plate: {
			Pen pen{g, fitted({.yaw = -0.35f, .pitch = 0.55f, .scale = 1.f, .cy = 13.f}, 104.f, body.w, body.h)};
			plate(pen, shape, deflection);
			break;
		}
		}
	});
}

} // namespace deluge::ui::widgets::oled
