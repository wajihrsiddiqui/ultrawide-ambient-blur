// SPDX-License-Identifier: GPL-2.0-or-later
// Scene-item geometry: where an item's visible content lands on the canvas, and the inverse mapping the shaders use.
//
// libobs draws a scene item by applying its draw_transform (row-vector matrix: content pixels -> canvas pixels) to
// the item's cropped content. This header reproduces the two pieces of that pipeline the ambient filter depends on:
//   * the extra crop applied by "Crop to Bounding Box" (libobs computes it internally and does not expose it), and
//   * the inverse affine map canvas UV -> content UV, plus the metrics used for edge distances in the shader.
// It works for any position, scale, rotation and flip, and for items nested in groups (compose the transforms).
//
// Pure header (no libobs dependency) so it is unit-tested directly.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace aeb::geometry {

// Same values as OBS_ALIGN_* in libobs/obs-defs.h (the filter static_asserts this).
inline constexpr uint32_t kAlignLeft = 1u << 0;
inline constexpr uint32_t kAlignRight = 1u << 1;
inline constexpr uint32_t kAlignTop = 1u << 2;
inline constexpr uint32_t kAlignBottom = 1u << 3;

// 2D affine transform in libobs' row-vector convention: p' = (x*xx + y*yx + tx, x*xy + y*yy + ty).
struct Affine2D {
	double xx = 1.0, xy = 0.0; // image of the unit x vector
	double yx = 0.0, yy = 1.0; // image of the unit y vector
	double tx = 0.0, ty = 0.0; // translation
};

// Applies `first`, then `second`: the matrix product first x second (libobs' matrix4_mul(dst, first, second)).
[[nodiscard]] constexpr Affine2D compose(const Affine2D &first, const Affine2D &second) noexcept
{
	return Affine2D{first.xx * second.xx + first.xy * second.yx,
			first.xx * second.xy + first.xy * second.yy,
			first.yx * second.xx + first.yy * second.yx,
			first.yx * second.xy + first.yy * second.yy,
			first.tx * second.xx + first.ty * second.yx + second.tx,
			first.tx * second.xy + first.ty * second.yy + second.ty};
}

[[nodiscard]] inline double x_axis_length(const Affine2D &m) noexcept
{
	return std::hypot(m.xx, m.xy);
}

[[nodiscard]] inline double y_axis_length(const Affine2D &m) noexcept
{
	return std::hypot(m.yx, m.yy);
}

struct Crop {
	int left = 0;
	int top = 0;
	int right = 0;
	int bottom = 0;
};

// calc_cx()/calc_cy() in libobs/obs-scene.c: extent left after cropping. libobs substitutes 2 px when the crop
// exceeds the size; callers treat that case as "nothing visible".
[[nodiscard]] constexpr uint32_t cropped_extent(uint32_t size, int64_t crop_a, int64_t crop_b) noexcept
{
	const int64_t total = crop_a + crop_b;
	return total > static_cast<int64_t>(size) ? 2u : static_cast<uint32_t>(static_cast<int64_t>(size) - total);
}

// Mirrors the "Crop to Bounding Box" branch of calculate_bounds_data() in libobs/obs-scene.c (OBS 30.1 - 32.2),
// including its float arithmetic and rounding, so the visible window matches what libobs renders.
//   cx, cy             content size after the user crop
//   scale_x, scale_y   final signed scale after bounds fitting (draw_transform axis lengths, signed by the item flip)
//   bounds_x, bounds_y absolute bounds-box size (box_transform axis lengths)
[[nodiscard]] inline Crop bounds_crop(uint32_t cx, uint32_t cy, float scale_x, float scale_y, float bounds_x,
				      float bounds_y, uint32_t bounds_align) noexcept
{
	Crop crop;
	const float width = static_cast<float>(cx) * scale_x;
	const float height = static_cast<float>(cy) * scale_y;
	const float width_diff = bounds_x - std::fabs(width);
	const float height_diff = bounds_y - std::fabs(height);
	if (!(width_diff < -0.1f || height_diff < -0.1f))
		return crop;

	const bool crop_width = width_diff < -0.1f;
	const bool flipped = crop_width ? width < 0.0f : height < 0.0f;
	const float diff = crop_width ? width_diff : height_diff;
	const float scale = crop_width ? scale_x : scale_y;
	const uint32_t align = bounds_align & (crop_width ? (kAlignLeft | kAlignRight) : (kAlignTop | kAlignBottom));

	const float overdraw = std::fabs(diff / scale);
	float overdraw_tl;
	if (align & (kAlignTop | kAlignLeft))
		overdraw_tl = 0.0f;
	else if (align & (kAlignBottom | kAlignRight))
		overdraw_tl = overdraw;
	else
		overdraw_tl = overdraw / 2.0f;
	const float overdraw_br = overdraw - overdraw_tl;

	// Crops swap sides when the axis is flipped.
	const int tl = static_cast<int>(std::round(flipped ? overdraw_br : overdraw_tl));
	const int br = static_cast<int>(std::round(flipped ? overdraw_tl : overdraw_br));
	if (crop_width) {
		crop.left = tl;
		crop.right = br;
	} else {
		crop.top = tl;
		crop.bottom = br;
	}
	return crop;
}

// The part of a source that is visible on the canvas, and where it lands.
struct ItemContent {
	uint32_t src_x = 0, src_y = 0; // top-left of the visible window, source pixels
	uint32_t src_w = 0, src_h = 0; // size of the visible window, source pixels
	Affine2D content_to_canvas;    // content pixels [0, src_w] x [0, src_h] -> canvas pixels
};

// Uniforms describing the content's placement, consumed by data/effects/ambient-edge-blur.effect.
struct ShaderMapping {
	std::array<float, 3> canvas_to_content_u{}; // content_u = dot(row, (canvas_uv.x, canvas_uv.y, 1))
	std::array<float, 3> canvas_to_content_v{};
	std::array<float, 2> axis_u{};              // canvas-px vector covered by content u in [0, 1]
	std::array<float, 2> axis_v{};
	std::array<float, 2> axis_length{};         // |axis_u|, |axis_v|: on-canvas content width / height
	std::array<float, 2> extent{};              // distance between the u = 0/1 edges and the v = 0/1 edges, canvas px
	std::array<float, 4> feather_edges{};       // 1 = feather the u=0, u=1, v=0, v=1 edge; 0 = it lies on the canvas border
	std::array<float, 4> bar_depth{};           // how far the canvas reaches beyond the u=0, u=1, v=0, v=1 edges, in
	                                            // content units (0 = no canvas beyond that edge)
};

// An edge lying on or beyond one side of the canvas borders no visible ambient, so it must not be feathered: a
// full-height 16:9 picture on a 21:9 canvas keeps sharp top and bottom rows (HUD) and only blends its sides.
[[nodiscard]] inline bool edge_on_canvas_border(double ax, double ay, double bx, double by, double width,
						double height) noexcept
{
	constexpr double kSlack = 0.5; // px: sub-pixel placement still counts as touching the border
	return (ax <= kSlack && bx <= kSlack) || (ax >= width - kSlack && bx >= width - kSlack) ||
	       (ay <= kSlack && by <= kSlack) || (ay >= height - kSlack && by >= height - kSlack);
}

// Returns nothing when the content covers no area on the canvas (zero scale, empty window, empty canvas).
[[nodiscard]] inline std::optional<ShaderMapping> make_shader_mapping(const ItemContent &content, uint32_t canvas_width,
								     uint32_t canvas_height) noexcept
{
	if (!content.src_w || !content.src_h || !canvas_width || !canvas_height)
		return std::nullopt;

	const Affine2D &m = content.content_to_canvas;
	const double ux = m.xx * content.src_w, uy = m.xy * content.src_w;
	const double vx = m.yx * content.src_h, vy = m.yy * content.src_h;
	const double det = ux * vy - vx * uy;
	const double length_u = std::hypot(ux, uy);
	const double length_v = std::hypot(vx, vy);
	if (!std::isfinite(det) || std::fabs(det) < 1e-6 || length_u < 1e-9 || length_v < 1e-9)
		return std::nullopt;

	// Solve P = O + u*U + v*V for (u, v), with canvas pixel P = canvas_uv * (W, H).
	const double w = canvas_width, h = canvas_height;
	ShaderMapping s;
	s.canvas_to_content_u = {static_cast<float>(vy * w / det), static_cast<float>(-vx * h / det),
				 static_cast<float>((vx * m.ty - vy * m.tx) / det)};
	s.canvas_to_content_v = {static_cast<float>(-uy * w / det), static_cast<float>(ux * h / det),
				 static_cast<float>((uy * m.tx - ux * m.ty) / det)};
	s.axis_u = {static_cast<float>(ux), static_cast<float>(uy)};
	s.axis_v = {static_cast<float>(vx), static_cast<float>(vy)};
	s.axis_length = {static_cast<float>(length_u), static_cast<float>(length_v)};
	s.extent = {static_cast<float>(std::fabs(det) / length_v), static_cast<float>(std::fabs(det) / length_u)};

	// Content corners on the canvas: O, O+U, O+V, O+U+V.
	const double x00 = m.tx, y00 = m.ty, x10 = m.tx + ux, y10 = m.ty + uy;
	const double x01 = m.tx + vx, y01 = m.ty + vy, x11 = x10 + vx, y11 = y10 + vy;
	const auto feather = [&](double ax, double ay, double bx, double by) {
		return edge_on_canvas_border(ax, ay, bx, by, w, h) ? 0.0f : 1.0f;
	};
	s.feather_edges = {feather(x00, y00, x01, y01), feather(x10, y10, x11, y11), feather(x00, y00, x10, y10),
			   feather(x01, y01, x11, y11)};

	// Bar depth per edge: the canvas corners in content coordinates bound how far the empty canvas extends past each
	// edge. Exact for axis-aligned items; for rotated ones it is the deepest point of the bar.
	double min_u = 0.0, max_u = 0.0, min_v = 0.0, max_v = 0.0;
	for (int corner = 0; corner < 4; ++corner) {
		const double cx = (corner & 1) ? w : 0.0, cy = (corner & 2) ? h : 0.0;
		const double u = (vy * cx - vx * cy + (vx * m.ty - vy * m.tx)) / det;
		const double v = (ux * cy - uy * cx + (uy * m.tx - ux * m.ty)) / det;
		min_u = corner ? std::min(min_u, u) : u;
		max_u = corner ? std::max(max_u, u) : u;
		min_v = corner ? std::min(min_v, v) : v;
		max_v = corner ? std::max(max_v, v) : v;
	}
	s.bar_depth = {static_cast<float>(std::max(0.0, -min_u)), static_cast<float>(std::max(0.0, max_u - 1.0)),
		       static_cast<float>(std::max(0.0, -min_v)), static_cast<float>(std::max(0.0, max_v - 1.0))};
	return s;
}

} // namespace aeb::geometry
