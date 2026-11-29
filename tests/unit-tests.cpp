// SPDX-License-Identifier: GPL-2.0-or-later
// Unit tests for the plugin's pure math: blur schedule, inverse tone mapping curve and scene-item geometry.
// No libobs dependency; exits non-zero on failure.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "item-geometry.hpp"
#include "kawase-plan.hpp"
#include "tonemap-math.hpp"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *expression, const char *file, int line)
{
	++g_checks;
	if (!ok) {
		++g_failures;
		std::fprintf(stderr, "%s(%d): check failed: %s\n", file, line, expression);
	}
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance)                                                                 \
	check(std::fabs(static_cast<double>(actual) - static_cast<double>(expected)) <= static_cast<double>(tolerance), \
	      #actual " ~= " #expected, __FILE__, __LINE__)

void test_kawase_plan()
{
	using namespace aeb::kawase;

	CHECK(max_levels(3440, 1440) == 9);
	CHECK(max_levels(1920, 1080) == 9);
	CHECK(max_levels(5120, 2160) == 10);
	CHECK(max_levels(3, 3) == 1);
	CHECK(level_extent(3440, 1) == 1720);
	CHECK(level_extent(1440, 9) == 3); // 720 360 180 90 45 23 12 6 3

	// The achieved blur tracks the radius exactly (sigma = radius / 2), grows monotonically and keeps the offset in
	// the dense band until the canvas runs out of pyramid depth.
	double previous_sigma = 0.0;
	for (int radius = 0; radius <= 1024; ++radius) {
		const Plan plan = make_plan(radius, 3440, 1440);
		CHECK(plan.levels >= 1 && plan.levels <= max_levels(3440, 1440));
		CHECK(plan.offset >= 0.0f);
		CHECK(plan.offset <= (plan.levels == max_levels(3440, 1440) ? kSaturationOffset : kMaxOffset) + 1e-6);
		CHECK(plan.sigma_px + 1e-4 >= previous_sigma);
		if (radius >= 2)
			CHECK_NEAR(plan.sigma_px, radius * 0.5, radius * 1e-4 + 1e-3);
		previous_sigma = plan.sigma_px;
	}

	// The Ambient glow preset's radius (320 px) on a 3440x1440 canvas.
	const Plan standard = make_plan(320.0, 3440, 1440);
	CHECK(standard.levels == 7);
	CHECK(standard.offset > 2.0f && standard.offset <= kMaxOffset);

	// Requests beyond what the pyramid can reach saturate instead of misbehaving; bad input degrades to no blur.
	const Plan saturated = make_plan(1.0e6, 3440, 1440);
	CHECK(saturated.levels == 9);
	CHECK_NEAR(saturated.offset, kSaturationOffset, 1e-6);
	CHECK(make_plan(std::nan(""), 3440, 1440).offset == 0.0f);
	CHECK(make_plan(-5.0, 3440, 1440).levels == 1);
}

void test_pq()
{
	using namespace aeb::tonemap;

	// Reference values from SMPTE ST 2084.
	CHECK_NEAR(pq_encode(100.0), 0.5081, 5e-4);
	CHECK_NEAR(pq_encode(1000.0), 0.7518, 5e-4);
	CHECK_NEAR(pq_encode(10000.0), 1.0, 1e-12);
	CHECK_NEAR(pq_encode(0.0), 0.0, 1e-6);
	for (const double nits : {0.005, 0.1, 1.0, 48.0, 100.0, 203.0, 1000.0, 4000.0, 10000.0})
		CHECK_NEAR(pq_decode(pq_encode(nits)), nits, nits * 1e-9 + 1e-9);
	CHECK(pq_encode(20000.0) == pq_encode(10000.0)); // clamped to the PQ range
}

void test_itm_curve()
{
	using namespace aeb::tonemap;

	const ItmCurve curve = make_itm_curve(200.0, 1000.0);
	CHECK(curve.expands);
	CHECK(curve.knee_pq < curve.white_pq && curve.white_pq < curve.peak_pq);
	CHECK(curve.knee_pq >= pq_encode(kMiddleGrey * 200.0));

	// SDR reference white lands exactly on the peak; mid-tones stay at paper-white scale.
	CHECK_NEAR(itm_luminance_nits(curve, 1.0), 1000.0, 1e-6);
	CHECK_NEAR(itm_luminance_nits(curve, 0.18), 0.18 * 200.0, 1e-9);
	CHECK_NEAR(itm_luminance_nits(curve, 0.0), 0.0, 1e-6);

	// Strictly increasing over the SDR range (and slightly past it, for filter overshoot).
	double previous = -1.0;
	bool increasing = true;
	for (int i = 0; i <= 2100; ++i) {
		const double value = itm_luminance_nits(curve, i / 2000.0);
		increasing = increasing && value > previous;
		previous = value;
	}
	CHECK(increasing);

	// C1 at the knee (slope 1 on both sides) and at SDR white (slope delta on both sides).
	const double h = 1e-7;
	CHECK_NEAR((itm_apply_pq(curve, curve.knee_pq + h) - itm_apply_pq(curve, curve.knee_pq)) / h, 1.0, 1e-4);
	CHECK_NEAR((itm_apply_pq(curve, curve.knee_pq) - itm_apply_pq(curve, curve.knee_pq - h)) / h, 1.0, 1e-4);
	CHECK_NEAR((itm_apply_pq(curve, curve.white_pq) - itm_apply_pq(curve, curve.white_pq - h)) / h, curve.delta,
		   1e-4 * curve.delta);
	CHECK_NEAR((itm_apply_pq(curve, curve.white_pq + h) - itm_apply_pq(curve, curve.white_pq)) / h, curve.delta,
		   1e-4 * curve.delta);

	// Peak not above paper white: SDR is placed at paper white, no expansion.
	const ItmCurve flat = make_itm_curve(300.0, 200.0);
	CHECK(!flat.expands);
	CHECK_NEAR(itm_luminance_nits(flat, 1.0), 300.0, 1e-6);
	CHECK_NEAR(itm_luminance_nits(flat, 0.5), 150.0, 1e-6);

	// The knee never drops below middle grey, even for extreme expansions, and the peak is always hit exactly.
	const ItmCurve extreme = make_itm_curve(80.0, 10000.0);
	CHECK(extreme.knee_pq >= pq_encode(kMiddleGrey * 80.0) - 1e-12);
	CHECK_NEAR(itm_luminance_nits(extreme, 1.0), 10000.0, 1e-3);
	for (const double paper_white : {50.0, 80.0, 100.0, 200.0, 300.0, 480.0})
		for (const double peak : {400.0, 600.0, 1000.0, 1500.0, 4000.0}) {
			if (peak <= paper_white)
				continue;
			CHECK_NEAR(itm_luminance_nits(make_itm_curve(paper_white, peak), 1.0), peak, peak * 1e-9);
		}

	// Non-finite settings fall back to the defaults instead of poisoning the shader constants.
	const ItmCurve sanitized = make_itm_curve(std::nan(""), std::nan(""));
	CHECK_NEAR(sanitized.paper_white_nits, 200.0, 0.0);
	CHECK_NEAR(sanitized.peak_nits, 1000.0, 0.0);
}

// Builds a libobs-style draw transform: scale, then rotate (degrees, clockwise on screen), then translate.
aeb::geometry::Affine2D item_transform(double sx, double sy, double degrees, double tx, double ty)
{
	const double r = degrees * 3.14159265358979323846 / 180.0;
	return aeb::geometry::Affine2D{sx * std::cos(r), sx * std::sin(r), -sy * std::sin(r), sy * std::cos(r), tx, ty};
}

double apply_row(const std::array<float, 3> &row, double a, double b)
{
	return row[0] * a + row[1] * b + row[2];
}

void test_geometry()
{
	using namespace aeb::geometry;
	constexpr uint32_t W = 3440, H = 1440;

	// 2560x1440 content centered on a 3440x1440 canvas.
	ItemContent centered;
	centered.src_w = 2560;
	centered.src_h = 1440;
	centered.content_to_canvas = Affine2D{1, 0, 0, 1, 440, 0};
	const auto m = make_shader_mapping(centered, W, H);
	CHECK(m.has_value());
	if (m) {
		CHECK_NEAR(apply_row(m->canvas_to_content_u, 440.0 / W, 0.5), 0.0, 1e-6);
		CHECK_NEAR(apply_row(m->canvas_to_content_u, 3000.0 / W, 0.5), 1.0, 1e-6);
		CHECK_NEAR(apply_row(m->canvas_to_content_u, 0.0, 0.5), -440.0 / 2560.0, 1e-6);
		CHECK_NEAR(apply_row(m->canvas_to_content_v, 0.25, 0.0), 0.0, 1e-6);
		CHECK_NEAR(apply_row(m->canvas_to_content_v, 0.25, 1.0), 1.0, 1e-6);
		CHECK_NEAR(m->extent[0], 2560.0, 1e-3);
		CHECK_NEAR(m->extent[1], 1440.0, 1e-3);
		CHECK_NEAR(m->axis_length[0], 2560.0, 1e-3);
	}

	// Round trip content -> canvas -> content under scale, rotation, flips and an arbitrary position.
	const Affine2D transforms[] = {item_transform(0.75, 0.75, 0.0, 100, 50), item_transform(1.3, 0.6, 33.0, 1700, -80),
				       item_transform(-1.0, 1.0, 0.0, 3000, 0), item_transform(0.5, -0.5, 90.0, 900, 200),
				       item_transform(2.0, 2.0, -147.5, 2500, 1300)};
	for (const Affine2D &t : transforms) {
		ItemContent c;
		c.src_w = 1920;
		c.src_h = 1080;
		c.content_to_canvas = t;
		const auto mapping = make_shader_mapping(c, W, H);
		CHECK(mapping.has_value());
		if (!mapping)
			continue;
		for (const double u : {-0.5, 0.0, 0.25, 1.0, 1.7})
			for (const double v : {-0.2, 0.0, 0.5, 1.0, 2.0}) {
				const double x = u * c.src_w, y = v * c.src_h;
				const double px = x * t.xx + y * t.yx + t.tx;
				const double py = x * t.xy + y * t.yy + t.ty;
				CHECK_NEAR(apply_row(mapping->canvas_to_content_u, px / W, py / H), u, 1e-4);
				CHECK_NEAR(apply_row(mapping->canvas_to_content_v, px / W, py / H), v, 1e-4);
			}
		// For rectangles (no shear) the edge distances equal the on-canvas side lengths.
		CHECK_NEAR(mapping->extent[0], mapping->axis_length[0], 1e-2);
		CHECK_NEAR(mapping->extent[1], mapping->axis_length[1], 1e-2);
	}

	// Feathering only applies to edges with visible ambient beyond them.
	if (m) {
		// Full-height 16:9 on 21:9: sides feathered, top/bottom (on the canvas border) not.
		CHECK(m->feather_edges[0] == 1.0f && m->feather_edges[1] == 1.0f);
		CHECK(m->feather_edges[2] == 0.0f && m->feather_edges[3] == 0.0f);
	}
	{
		ItemContent inside = centered;
		inside.content_to_canvas = Affine2D{0.5, 0, 0, 0.5, 600, 300}; // fully inside the canvas
		const auto mi = make_shader_mapping(inside, W, H);
		CHECK(mi && mi->feather_edges == (std::array<float, 4>{1, 1, 1, 1}));
		ItemContent flush_left = centered;
		flush_left.content_to_canvas = Affine2D{1, 0, 0, 1, 0, 0}; // left edge on the canvas border
		const auto ml = make_shader_mapping(flush_left, W, H);
		CHECK(ml && ml->feather_edges == (std::array<float, 4>{0, 1, 0, 0}));
		ItemContent overflow = centered;
		overflow.content_to_canvas = Affine2D{1.2, 0, 0, 1.2, -100, -200}; // overflows left/top/bottom, not right
		const auto mo = make_shader_mapping(overflow, W, H);
		CHECK(mo && mo->feather_edges == (std::array<float, 4>{0, 1, 0, 0}));
		ItemContent rotated = centered;
		rotated.content_to_canvas = item_transform(0.5, 0.5, 90.0, 2000, 100); // rotated, fully inside
		const auto mr = make_shader_mapping(rotated, W, H);
		CHECK(mr && mr->feather_edges == (std::array<float, 4>{1, 1, 1, 1}));
	}

	// Bar depth (Stretch edge style): how far the canvas reaches past each edge, in content units.
	if (m) {
		CHECK_NEAR(m->bar_depth[0], 440.0 / 2560.0, 1e-6);
		CHECK_NEAR(m->bar_depth[1], 440.0 / 2560.0, 1e-6);
		CHECK_NEAR(m->bar_depth[2], 0.0, 1e-6);
		CHECK_NEAR(m->bar_depth[3], 0.0, 1e-6);
	}
	{
		ItemContent flush_left = centered;
		flush_left.content_to_canvas = Affine2D{1, 0, 0, 1, 0, 0};
		const auto ml = make_shader_mapping(flush_left, W, H);
		CHECK(ml.has_value());
		if (ml) {
			CHECK_NEAR(ml->bar_depth[0], 0.0, 1e-6);
			CHECK_NEAR(ml->bar_depth[1], 880.0 / 2560.0, 1e-6);
		}
		ItemContent pillarboxed = centered; // a 4:3 picture cropped out of the 16:9 frame, centred at full height
		pillarboxed.src_x = 320;
		pillarboxed.src_w = 1920;
		pillarboxed.content_to_canvas = Affine2D{1, 0, 0, 1, 760, 0};
		const auto mp = make_shader_mapping(pillarboxed, W, H);
		CHECK(mp.has_value());
		if (mp) {
			CHECK_NEAR(mp->bar_depth[0], 760.0 / 1920.0, 1e-6);
			CHECK_NEAR(mp->bar_depth[1], 760.0 / 1920.0, 1e-6);
		}
		ItemContent scaled = centered; // 0.75 scale at (620, 140): bars on every side
		scaled.content_to_canvas = Affine2D{0.75, 0, 0, 0.75, 620, 140};
		const auto ms = make_shader_mapping(scaled, W, H);
		CHECK(ms.has_value());
		if (ms) {
			CHECK_NEAR(ms->bar_depth[0], 620.0 / 1920.0, 1e-6);
			CHECK_NEAR(ms->bar_depth[1], 900.0 / 1920.0, 1e-6);
			CHECK_NEAR(ms->bar_depth[2], 140.0 / 1080.0, 1e-6);
			CHECK_NEAR(ms->bar_depth[3], 220.0 / 1080.0, 1e-6);
		}
		ItemContent flipped = centered; // horizontal flip: the u = 0 edge is now on the right
		flipped.content_to_canvas = Affine2D{-1, 0, 0, 1, 3000, 0};
		const auto mf = make_shader_mapping(flipped, W, H);
		CHECK(mf.has_value());
		if (mf) {
			CHECK_NEAR(mf->bar_depth[0], 440.0 / 2560.0, 1e-6);
			CHECK_NEAR(mf->bar_depth[1], 440.0 / 2560.0, 1e-6);
		}
		ItemContent covering = centered; // larger than the canvas: no bars anywhere
		covering.content_to_canvas = Affine2D{1.5, 0, 0, 1.5, -200, -100};
		const auto mc = make_shader_mapping(covering, W, H);
		CHECK(mc && mc->bar_depth == (std::array<float, 4>{0, 0, 0, 0}));
	}

	// Degenerate placements are rejected.
	ItemContent zero = centered;
	zero.content_to_canvas = Affine2D{0, 0, 0, 1, 0, 0};
	CHECK(!make_shader_mapping(zero, W, H));
	ItemContent empty = centered;
	empty.src_w = 0;
	CHECK(!make_shader_mapping(empty, W, H));
	CHECK(!make_shader_mapping(centered, 0, H));

	// Composition order: first x second (item inside a group).
	const Affine2D group_child = compose(Affine2D{1, 0, 0, 1, 10, 20}, Affine2D{2, 0, 0, 3, 5, 7});
	CHECK_NEAR(group_child.xx, 2.0, 1e-12);
	CHECK_NEAR(group_child.yy, 3.0, 1e-12);
	CHECK_NEAR(group_child.tx, 10.0 * 2.0 + 5.0, 1e-12);
	CHECK_NEAR(group_child.ty, 20.0 * 3.0 + 7.0, 1e-12);

	// calc_cx(): libobs substitutes 2 px when the crop exceeds the source.
	CHECK(cropped_extent(1920, 100, 20) == 1800);
	CHECK(cropped_extent(100, 60, 60) == 2);

	// Crop to Bounding Box, mirroring libobs: 1920x1080 at scale 1 in a 1080x1080 box overflows by 840 px.
	const Crop center = bounds_crop(1920, 1080, 1.0f, 1.0f, 1080.0f, 1080.0f, 0);
	CHECK(center.left == 420 && center.right == 420 && center.top == 0 && center.bottom == 0);
	const Crop left = bounds_crop(1920, 1080, 1.0f, 1.0f, 1080.0f, 1080.0f, kAlignLeft);
	CHECK(left.left == 0 && left.right == 840);
	const Crop right = bounds_crop(1920, 1080, 1.0f, 1.0f, 1080.0f, 1080.0f, kAlignRight);
	CHECK(right.left == 840 && right.right == 0);
	const Crop flipped = bounds_crop(1920, 1080, -1.0f, 1.0f, 1080.0f, 1080.0f, kAlignLeft);
	CHECK(flipped.left == 840 && flipped.right == 0); // crops swap sides on a flipped axis
	const Crop scaled = bounds_crop(3840, 2160, 0.5f, 0.5f, 1080.0f, 1080.0f, 0);
	CHECK(scaled.left == 840 && scaled.right == 840); // overdraw is measured in source pixels
	const Crop vertical = bounds_crop(1080, 1920, 1.0f, 1.0f, 1080.0f, 1080.0f, kAlignBottom);
	CHECK(vertical.top == 840 && vertical.bottom == 0 && vertical.left == 0);
	const Crop fits = bounds_crop(1920, 1080, 0.5f, 0.5f, 1080.0f, 1080.0f, 0);
	CHECK(fits.left == 0 && fits.right == 0 && fits.top == 0 && fits.bottom == 0);
}

} // namespace

int main()
{
	test_kawase_plan();
	test_pq();
	test_itm_curve();
	test_geometry();
	std::printf("%d checks, %d failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
