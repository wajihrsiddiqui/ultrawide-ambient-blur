// SPDX-License-Identifier: GPL-2.0-or-later
// Owning wrappers for libobs reference-counted objects and graphics resources.
#pragma once

#include <obs.h>
#include <graphics/graphics.h>

#include <memory>

namespace aeb::raii {

// Holds the libobs graphics context for the object's lifetime. libobs reference-counts the context per thread, so
// this is safe to nest inside video_render/video_tick, where the context is already held.
class GraphicsContext {
public:
	GraphicsContext() noexcept { obs_enter_graphics(); }
	~GraphicsContext() { obs_leave_graphics(); }
	GraphicsContext(const GraphicsContext &) = delete;
	GraphicsContext &operator=(const GraphicsContext &) = delete;
};

namespace detail {

struct ReleaseSource {
	void operator()(obs_source_t *source) const noexcept { obs_source_release(source); }
};

struct ReleaseData {
	void operator()(obs_data_t *data) const noexcept { obs_data_release(data); }
};

struct FreeBmem {
	void operator()(void *memory) const noexcept { bfree(memory); }
};

struct DestroyProperties {
	void operator()(obs_properties_t *properties) const noexcept { obs_properties_destroy(properties); }
};

// Graphics objects must be destroyed inside the graphics context. Entering it here makes destruction correct from
// any thread (a filter's destroy callback does not necessarily run on the graphics thread).
struct DestroyTexrender {
	void operator()(gs_texrender_t *texrender) const noexcept
	{
		GraphicsContext graphics;
		gs_texrender_destroy(texrender);
	}
};

struct DestroyEffect {
	void operator()(gs_effect_t *effect) const noexcept
	{
		GraphicsContext graphics;
		gs_effect_destroy(effect);
	}
};

struct DestroyTimer {
	void operator()(gs_timer_t *timer) const noexcept
	{
		GraphicsContext graphics;
		gs_timer_destroy(timer);
	}
};

struct DestroyTimerRange {
	void operator()(gs_timer_range_t *range) const noexcept
	{
		GraphicsContext graphics;
		gs_timer_range_destroy(range);
	}
};

} // namespace detail

using SourceRef = std::unique_ptr<obs_source_t, detail::ReleaseSource>;
using DataRef = std::unique_ptr<obs_data_t, detail::ReleaseData>;
using BmemString = std::unique_ptr<char, detail::FreeBmem>;
using PropertiesRef = std::unique_ptr<obs_properties_t, detail::DestroyProperties>;
using Texrender = std::unique_ptr<gs_texrender_t, detail::DestroyTexrender>;
using Effect = std::unique_ptr<gs_effect_t, detail::DestroyEffect>;
using GpuTimer = std::unique_ptr<gs_timer_t, detail::DestroyTimer>;
using GpuTimerRange = std::unique_ptr<gs_timer_range_t, detail::DestroyTimerRange>;

// Strong reference from a borrowed pointer. Empty if the source is null or already being destroyed.
[[nodiscard]] inline SourceRef acquire(obs_source_t *source) noexcept
{
	return SourceRef(source ? obs_source_get_ref(source) : nullptr);
}

} // namespace aeb::raii
