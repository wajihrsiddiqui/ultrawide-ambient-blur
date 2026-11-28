// SPDX-License-Identifier: GPL-2.0-or-later
// Dual Kawase blur schedule.
//
// The blur is a pyramid: `levels` 5-tap downsamples (each halving the resolution) followed by the same number of
// 8-tap upsamples back to full resolution (the last upsample is fused into the composite pass). One offset scales
// the tap pattern on every level. The schedule picks the shallowest pyramid that reaches the requested radius while
// keeping the offset inside a band where the taps stay dense (no visible lattice), then solves the offset exactly,
// so the effective blur grows continuously and monotonically with the radius.
//
// Pure header (no libobs dependency) so it is unit-tested directly.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace aeb::kawase {

inline constexpr int kMaxLevels = 10;

// Largest offset used while a deeper level is still available, and the hard limit once the pyramid is as deep as the
// canvas allows (beyond that the blur saturates rather than degrading into a sparse lattice).
inline constexpr double kMaxOffset = 2.25;
inline constexpr double kSaturationOffset = 4.0;

// Variance model in level-0 (canvas) px^2. Level k operates on texels 2^(k-1) px wide, so its contribution is scaled
// by 4^(k-1):
//   downsample: 2x2 bilinear footprint (1/4) + four diagonal taps at +-offset source texels, total weight 1/2 (o^2/2)
//   upsample:   bilinear reconstruction tent (2/3) + taps at +-o and +-o/2 destination texels (o^2/3)
inline constexpr double kBaseVariance = 0.25 + 2.0 / 3.0;
inline constexpr double kOffsetVariance = 0.5 + 1.0 / 3.0;

// Sum over k = 1..levels of 4^(k-1).
[[nodiscard]] inline double level_weight(int levels) noexcept
{
	return (std::pow(4.0, levels) - 1.0) / 3.0;
}

// Standard deviation (canvas px) of the Gaussian equivalent to a `levels`-deep pyramid with the given offset.
[[nodiscard]] inline double sigma_px(int levels, double offset) noexcept
{
	return std::sqrt((kBaseVariance + kOffsetVariance * offset * offset) * level_weight(levels));
}

// Deepest pyramid whose smallest level keeps at least 2 px on the canvas's short side.
[[nodiscard]] inline int max_levels(uint32_t width, uint32_t height) noexcept
{
	const uint32_t short_side = std::min(width, height);
	int levels = 1;
	while (levels < kMaxLevels && (short_side >> (levels + 1)) >= 2u)
		++levels;
	return levels;
}

// Extent of pyramid level `level` (0 = canvas). Each level halves the previous one, rounding up.
[[nodiscard]] inline uint32_t level_extent(uint32_t extent, int level) noexcept
{
	for (int k = 0; k < level; ++k)
		extent = std::max<uint32_t>(1u, (extent + 1u) / 2u);
	return extent;
}

struct Plan {
	int levels = 1;
	float offset = 0.0f;
	float sigma_px = 0.0f; // achieved equivalent Gaussian sigma, canvas px
};

// The Blur Radius setting is two standard deviations of the equivalent Gaussian: the visible half-width of the glow.
[[nodiscard]] inline Plan make_plan(double radius_px, uint32_t canvas_width, uint32_t canvas_height) noexcept
{
	const double target = std::isfinite(radius_px) ? std::max(0.0, radius_px) * 0.5 : 0.0;
	const int deepest = max_levels(canvas_width, canvas_height);

	int levels = 1;
	while (levels < deepest && sigma_px(levels, kMaxOffset) < target)
		++levels;

	const double offset_sq = (target * target / level_weight(levels) - kBaseVariance) / kOffsetVariance;
	const double limit = levels == deepest ? kSaturationOffset : kMaxOffset;
	const double offset = std::clamp(std::sqrt(std::max(offset_sq, 0.0)), 0.0, limit);

	return Plan{levels, static_cast<float>(offset), static_cast<float>(sigma_px(levels, offset))};
}

} // namespace aeb::kawase
