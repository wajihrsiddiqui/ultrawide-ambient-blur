// SPDX-License-Identifier: GPL-2.0-or-later
// SDR -> HDR inverse tone mapping (ITM), reference implementation.
//
// The curve operates on luminance in the SMPTE ST 2084 (PQ) perceptual domain:
//   * SDR linear luminance Y (1.0 = SDR reference white) is first placed at paper-white scale: L = Y * paper_white.
//   * Below a knee the PQ value passes through unchanged, so shadows and mid-tones keep exactly the brightness the
//     Paper White setting gives them.
//   * Above the knee a cubic Hermite segment expands highlights so that SDR reference white lands exactly on the
//     requested peak. The segment starts with slope 1 (C1 with the identity part), ends with slope delta (the mean
//     slope of the expansion) and is strictly increasing, so gradients stay smooth and ordered.
//   * The knee follows the ITU-R BT.2390 knee-start rule (KS = 1.5 * maxLum - 0.5), mirrored for expansion, but never
//     drops below SDR middle grey: small expansions only touch highlights, large ones roll in more gradually.
// Colour is then scaled by L_out / L_in (hue- and chromaticity-preserving in linear Rec. 709).
//
// data/effects/sdr-to-hdr.effect evaluates the same curve per pixel; this header computes its parameters and is
// the reference the unit tests check. Pure header (no libobs dependency).
#pragma once

#include <algorithm>
#include <cmath>

namespace aeb::tonemap {

// SMPTE ST 2084 constants.
inline constexpr double kPqM1 = 2610.0 / 16384.0;
inline constexpr double kPqM2 = 2523.0 / 4096.0 * 128.0;
inline constexpr double kPqC1 = 3424.0 / 4096.0;
inline constexpr double kPqC2 = 2413.0 / 4096.0 * 32.0;
inline constexpr double kPqC3 = 2392.0 / 4096.0 * 32.0;
inline constexpr double kPqPeakNits = 10000.0;

// Rec. 709 / sRGB luminance coefficients for linear RGB.
inline constexpr double kLumaR = 0.2126;
inline constexpr double kLumaG = 0.7152;
inline constexpr double kLumaB = 0.0722;

inline constexpr double kMiddleGrey = 0.18;

// Absolute luminance (nits) -> PQ signal in [0, 1].
[[nodiscard]] inline double pq_encode(double nits) noexcept
{
	const double y = std::clamp(nits / kPqPeakNits, 0.0, 1.0);
	const double p = std::pow(y, kPqM1);
	return std::pow((kPqC1 + kPqC2 * p) / (1.0 + kPqC3 * p), kPqM2);
}

// PQ signal in [0, 1] -> absolute luminance (nits).
[[nodiscard]] inline double pq_decode(double signal) noexcept
{
	const double p = std::pow(std::clamp(signal, 0.0, 1.0), 1.0 / kPqM2);
	const double numerator = std::max(p - kPqC1, 0.0);
	const double denominator = kPqC2 - kPqC3 * p;
	return kPqPeakNits * std::pow(numerator / denominator, 1.0 / kPqM1);
}

struct ItmCurve {
	double paper_white_nits = 200.0;
	double peak_nits = 1000.0;
	double knee_pq = 0.0;  // a: start of the expansion
	double white_pq = 0.0; // s: PQ(paper white), where SDR reference white sits before expansion
	double peak_pq = 0.0;  // p: PQ(peak), where SDR reference white lands after expansion
	double delta = 1.0;    // (p - a) / (s - a): mean slope of the expansion segment
	bool expands = false;  // false when peak <= paper white: SDR is placed at paper white without expansion
};

[[nodiscard]] inline ItmCurve make_itm_curve(double paper_white_nits, double peak_nits) noexcept
{
	ItmCurve curve;
	curve.paper_white_nits = std::clamp(std::isfinite(paper_white_nits) ? paper_white_nits : 200.0, 1.0, kPqPeakNits);
	curve.peak_nits = std::clamp(std::isfinite(peak_nits) ? peak_nits : 1000.0, curve.paper_white_nits, kPqPeakNits);
	curve.white_pq = pq_encode(curve.paper_white_nits);
	curve.peak_pq = pq_encode(curve.peak_nits);

	if (curve.peak_pq - curve.white_pq < 1e-6) {
		curve.knee_pq = curve.white_pq;
		curve.delta = 1.0;
		curve.expands = false;
		return curve;
	}

	const double bt2390_knee = 1.5 * curve.white_pq - 0.5 * curve.peak_pq;
	const double grey_floor = pq_encode(kMiddleGrey * curve.paper_white_nits);
	curve.knee_pq = std::max(bt2390_knee, grey_floor);
	curve.delta = (curve.peak_pq - curve.knee_pq) / (curve.white_pq - curve.knee_pq);
	curve.expands = true;
	return curve;
}

// Expansion in the PQ domain. Inputs above SDR white (filter overshoot) continue on the tangent line and are clamped
// to the PQ range.
[[nodiscard]] inline double itm_apply_pq(const ItmCurve &curve, double x) noexcept
{
	if (!curve.expands || x <= curve.knee_pq)
		return x;
	const double width = curve.white_pq - curve.knee_pq;
	const double t = (x - curve.knee_pq) / width;
	if (t >= 1.0)
		return std::min(curve.peak_pq + (x - curve.white_pq) * curve.delta, 1.0);
	// Hermite segment with h(0) = 0, h'(0) = 1, h(1) = delta, h'(1) = delta.
	return curve.knee_pq + width * (t + (curve.delta - 1.0) * t * t * (2.0 - t));
}

// SDR relative luminance (1.0 = SDR reference white) -> output luminance in nits.
[[nodiscard]] inline double itm_luminance_nits(const ItmCurve &curve, double sdr_luminance) noexcept
{
	const double x = pq_encode(std::max(sdr_luminance, 0.0) * curve.paper_white_nits);
	return pq_decode(itm_apply_pq(curve, x));
}

} // namespace aeb::tonemap
