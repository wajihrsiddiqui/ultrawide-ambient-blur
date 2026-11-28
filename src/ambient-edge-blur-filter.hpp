// SPDX-License-Identifier: GPL-2.0-or-later
// Ambient Edge Blur: scene/group filter that fills the canvas around a chosen scene item with a mirrored, heavily
// blurred extension of the item's own pixels, composited behind the scene like an ambient backlight.
#pragma once

namespace aeb {

inline constexpr const char *kAmbientEdgeBlurFilterId = "ambient_edge_blur_filter";

// Registers the filter type with libobs. Called once from obs_module_load().
void register_ambient_edge_blur_filter();

} // namespace aeb
