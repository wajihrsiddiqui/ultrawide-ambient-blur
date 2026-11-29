// SPDX-License-Identifier: GPL-2.0-or-later
// Ambient Edge Blur filter.
//
// Why a scene filter: a filter on the capture source can only draw inside that source's bounds and does not know
// where its scene item sits. Applied to the scene (or a group), the filter sees the whole canvas and reads the target
// item's live transform every frame, so the ambient follows any move, resize, rotation, flip or crop immediately.
//
// Per render, on the graphics thread:
//   1. Resolve the target item by source UUID (including items inside groups), derive its visible source window
//      (crop + crop-to-bounds) and its content -> canvas transform.
//   2. Render the target source alone into `content_` at its on-canvas resolution, in the scene's color space. The
//      ambient therefore never picks up overlays, and it sees the output of the target's own filters (for example the
//      SDR -> HDR filter), which is what "expand before blurring" requires.
//   3. Dual Kawase pyramid in canvas space, RGBA16F linear light: level 1 samples the content through the inverse
//      transform and extends it past the edges (Edge Style: mirror addressing, or the Stretch mapping that spreads the
//      band next to each edge across the bar), deeper levels halve, then everything upsamples back.
//   4. libobs renders the scene into the filter texture; the composite draws the scene over the ambient, feathers
//      the scene's coverage toward the ambient inside the target's edges and fades the ambient out with distance.
//
// Effect contract with data/effects/ambient-edge-blur.effect (all textures premultiplied alpha):
//   techniques           ExtendDownsample (Mirror), ExtendDownsampleStretch (Stretch), Downsample, Upsample, Composite
//   image                texture2d  pass input: target content / previous level / (Composite) the scene, bound by libobs
//   ambient              texture2d  Composite: pyramid level 1
//   texel_size           float2     ExtendDownsample, Downsample: 1 / source size; Upsample, Composite: 1 / destination size
//   kawase_offset        float      tap spread in texels
//   canvas_to_content_u  float4     content_u = dot(xyz, float3(canvas_uv, 1)); w unused
//   canvas_to_content_v  float4     content_v = dot(xyz, float3(canvas_uv, 1)); w unused
//   content_axes         float4     canvas-px vectors spanned by content u (xy) and v (zw)
//   content_extent       float2     perpendicular content width / height, canvas px
//   feather_edges        float4     1 = feather the u=0, u=1, v=0, v=1 edge; 0 = that edge lies on the canvas border
//   spread_px            float      distance beyond the content edge over which the ambient fades out
//   feather_px           float      width of the blend band inside the content edge
//   stretch_band         float      ExtendDownsampleStretch: source band width at each edge, content units
//   bar_depth            float4     ExtendDownsampleStretch: canvas reach beyond the u=0, u=1, v=0, v=1 edges, content units
//   seam_blend           float      ExtendDownsampleStretch: share of each bar over which the edge hands over to the band
//   glow_strength        float      Composite: ambient brightness multiplier
#include "ambient-edge-blur-filter.hpp"

#include <obs-module.h>
#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "item-geometry.hpp"
#include "kawase-plan.hpp"
#include "obs-raii.hpp"
#include "plugin-support.hpp"

namespace aeb {
namespace {

constexpr const char *kEffectFile = "effects/ambient-edge-blur.effect";

constexpr const char *kKeyTarget = "target_source";
constexpr const char *kKeyBlurRadius = "blur_radius";
constexpr const char *kKeyBlurSpread = "blur_spread";
constexpr const char *kKeyEdgeFeather = "edge_feathering";
constexpr const char *kKeyEdgeStyle = "edge_style";
constexpr const char *kKeyStretchSource = "stretch_source";
constexpr const char *kKeySeamBlend = "seam_blend";
constexpr const char *kKeyGlowBrightness = "glow_brightness";
constexpr const char *kKeyPreset = "preset";
constexpr const char *kKeyMeasureGpu = "measure_gpu_time";
constexpr const char *kKeyStatus = "status";
constexpr const char *kKeyDiagnostics = "diagnostics";
constexpr const char *kKeyGpuStats = "gpu_stats";
constexpr const char *kKeyRefresh = "refresh";

// The defaults are the ScreenX-style look: a softly blurred continuation of the scene rather than a haze. Tuned by eye
// on real game footage at 3440x1440 (a 2560x1440 picture), with tests/aeb-preview.
constexpr double kDefaultBlurRadius = 53.0;
constexpr double kMaxBlurRadius = 1024.0;
constexpr double kDefaultSpread = 1632.0;
constexpr double kMaxSpread = 8192.0;
constexpr double kDefaultFeather = 87.0;
constexpr double kMaxFeather = 512.0;
constexpr double kDefaultStretchSource = 11.0; // percent of the picture's width / height, per edge
constexpr double kMaxStretchSource = 50.0;
constexpr double kDefaultSeamBlend = 0.0; // percent of each bar
constexpr double kMaxSeamBlend = 100.0;
constexpr double kDefaultGlowBrightness = 100.0; // percent
constexpr double kMaxGlowBrightness = 100.0;

// How the picture continues past its edges. Stored as an integer setting; values are part of the saved format.
enum class EdgeStyle : int {
	Mirror = 0,  // reflection: the most detail, but movement near an edge runs the opposite way in the glow
	Stretch = 1, // ScreenX-style: the band next to each edge is spread across the bar, keeping its orientation
};

// Ready-made looks offered by the Preset list. Choosing one fills in every look setting (not the target).
struct LookPreset {
	const char *id;
	const char *label_key;
	EdgeStyle edge_style;
	double stretch_source, seam_blend, blur_radius, blur_spread, edge_feathering, glow_brightness;
};

constexpr EdgeStyle kDefaultEdgeStyle = EdgeStyle::Stretch;

constexpr LookPreset kLookPresets[] = {
	// The defaults: the strip next to each edge stretched and softly blurred, so the scene seems to continue.
	{"screenx", "AmbientEdgeBlur.Preset.ScreenX", kDefaultEdgeStyle, kDefaultStretchSource, kDefaultSeamBlend,
	 kDefaultBlurRadius, kDefaultSpread, kDefaultFeather, kDefaultGlowBrightness},
	// The defaults with the first half of each bar continuing the picture's edge: no join beside the picture and no
	// doubled objects there, while the stretched strip still carries the scene's movement further out. Tuned against
	// the defaults on the same footage.
	{"seamless", "AmbientEdgeBlur.Preset.Seamless", EdgeStyle::Stretch, kDefaultStretchSource, 50.0, kDefaultBlurRadius,
	 kDefaultSpread, kDefaultFeather, kDefaultGlowBrightness},
	// The same look, dimmer and fading out before the screen edge: less distraction, and less OLED auto-dimming.
	{"subtle", "AmbientEdgeBlur.Preset.Subtle", EdgeStyle::Stretch, kDefaultStretchSource, 0.0, 80.0, 600.0, 64.0, 60.0},
	// A heavily blurred reflection: a soft haze of the edge colours.
	{"ambient", "AmbientEdgeBlur.Preset.Ambient", EdgeStyle::Mirror, kDefaultStretchSource, 0.0, 320.0, 1024.0, 32.0,
	 100.0},
	// The outermost pixels repeated and heavily blurred: smooth bands of colour, like LED strips behind a screen.
	{"bias", "AmbientEdgeBlur.Preset.BiasLighting", EdgeStyle::Stretch, 0.0, 0.0, 384.0, 2048.0, 32.0, 80.0},
};

constexpr uint32_t kMaxTextureExtent = 16384; // D3D11 feature level 11 limit

constexpr gs_color_space kSupportedSpaces[] = {GS_CS_SRGB, GS_CS_SRGB_16F, GS_CS_709_EXTENDED};

static_assert(geometry::kAlignLeft == static_cast<uint32_t>(OBS_ALIGN_LEFT) &&
		      geometry::kAlignRight == static_cast<uint32_t>(OBS_ALIGN_RIGHT) &&
		      geometry::kAlignTop == static_cast<uint32_t>(OBS_ALIGN_TOP) &&
		      geometry::kAlignBottom == static_cast<uint32_t>(OBS_ALIGN_BOTTOM),
	      "item-geometry alignment bits must match libobs");

enum class Status : uint8_t {
	Idle,          // not rendered yet
	NotScene,      // applied to something other than a scene or group
	NoTarget,      // no source selected
	TargetMissing, // selected source is not in this scene
	TargetHidden,  // selected source is hidden
	TargetEmpty,   // selected source has no visible area
	EffectMissing, // shader failed to load
	Active,
};

[[nodiscard]] double finite_or(double value, double fallback) noexcept
{
	return std::isfinite(value) ? value : fallback;
}

[[nodiscard]] obs_scene_t *scene_of(obs_source_t *source) noexcept
{
	if (!source)
		return nullptr;
	obs_scene_t *scene = obs_scene_from_source(source);
	return scene ? scene : obs_group_from_source(source);
}

[[nodiscard]] geometry::Affine2D to_affine(const matrix4 &m) noexcept
{
	return geometry::Affine2D{m.x.x, m.x.y, m.y.x, m.y.y, m.t.x, m.t.y};
}

void set_vec2(gs_eparam_t *param, float x, float y) noexcept
{
	vec2 value;
	vec2_set(&value, x, y);
	gs_effect_set_vec2(param, &value);
}

void set_vec4(gs_eparam_t *param, float x, float y, float z, float w) noexcept
{
	vec4 value;
	vec4_set(&value, x, y, z, w);
	gs_effect_set_vec4(param, &value);
}

// (Re)creates a texrender when it is missing or has the wrong format.
[[nodiscard]] bool ensure_texrender(raii::Texrender &texrender, gs_color_format format) noexcept
{
	if (texrender && gs_texrender_get_format(texrender.get()) == format)
		return true;
	texrender.reset(gs_texrender_create(format, GS_ZS_NONE));
	return texrender != nullptr;
}

// Resolution for the target content texture: the visible source window, but no larger than it appears on the
// canvas (detail beyond that is never displayed and only costs bandwidth).
[[nodiscard]] uint32_t content_extent(uint32_t source_extent, float on_canvas_extent) noexcept
{
	const double displayed = std::ceil(std::max(1.0, static_cast<double>(on_canvas_extent)));
	const double extent = std::min(static_cast<double>(source_extent), displayed);
	return static_cast<uint32_t>(std::clamp(extent, 1.0, static_cast<double>(kMaxTextureExtent)));
}

// ---------------------------------------------------------------------------------------------------------------
// Effect binding
// ---------------------------------------------------------------------------------------------------------------

struct AmbientEffect {
	raii::Effect effect;
	gs_eparam_t *image = nullptr;
	gs_eparam_t *ambient = nullptr;
	gs_eparam_t *texel_size = nullptr;
	gs_eparam_t *kawase_offset = nullptr;
	gs_eparam_t *canvas_to_content_u = nullptr;
	gs_eparam_t *canvas_to_content_v = nullptr;
	gs_eparam_t *content_axes = nullptr;
	gs_eparam_t *content_extent = nullptr;
	gs_eparam_t *feather_edges = nullptr;
	gs_eparam_t *spread_px = nullptr;
	gs_eparam_t *feather_px = nullptr;
	gs_eparam_t *stretch_band = nullptr;
	gs_eparam_t *bar_depth = nullptr;
	gs_eparam_t *seam_blend = nullptr;
	gs_eparam_t *glow_strength = nullptr;
	gs_technique_t *extend_downsample = nullptr;
	gs_technique_t *extend_downsample_stretch = nullptr;
	gs_technique_t *downsample = nullptr;
	gs_technique_t *upsample = nullptr;
	gs_technique_t *composite = nullptr;

	[[nodiscard]] explicit operator bool() const noexcept { return effect != nullptr; }

	// Compiles the effect and binds every parameter and technique; any mismatch disables the filter (pass-through)
	// instead of rendering with a partially bound shader.
	void load() noexcept
	{
		effect = load_module_effect(kEffectFile);
		if (!effect)
			return;

		gs_effect_t *const e = effect.get();
		bool complete = true;
		const auto param = [&](gs_eparam_t *&slot, const char *name) {
			slot = gs_effect_get_param_by_name(e, name);
			if (!slot) {
				AEB_LOG(LOG_ERROR, "%s: missing parameter '%s'", kEffectFile, name);
				complete = false;
			}
		};
		const auto technique = [&](gs_technique_t *&slot, const char *name) {
			slot = gs_effect_get_technique(e, name);
			if (!slot) {
				AEB_LOG(LOG_ERROR, "%s: missing technique '%s'", kEffectFile, name);
				complete = false;
			}
		};

		param(image, "image");
		param(ambient, "ambient");
		param(texel_size, "texel_size");
		param(kawase_offset, "kawase_offset");
		param(canvas_to_content_u, "canvas_to_content_u");
		param(canvas_to_content_v, "canvas_to_content_v");
		param(content_axes, "content_axes");
		param(content_extent, "content_extent");
		param(feather_edges, "feather_edges");
		param(spread_px, "spread_px");
		param(feather_px, "feather_px");
		param(stretch_band, "stretch_band");
		param(bar_depth, "bar_depth");
		param(seam_blend, "seam_blend");
		param(glow_strength, "glow_strength");
		technique(extend_downsample, "ExtendDownsample");
		technique(extend_downsample_stretch, "ExtendDownsampleStretch");
		technique(downsample, "Downsample");
		technique(upsample, "Upsample");
		technique(composite, "Composite");

		if (!complete)
			*this = AmbientEffect{};
	}
};

// ---------------------------------------------------------------------------------------------------------------
// GPU timing
//
// libobs' D3D11 gs_timer_get_data() and gs_timer_range_get_data() spin until the GPU has produced the result, so
// reading a query in the frame that issued it would stall the render thread. Queries go into a ring kDepth frames deep
// and are read only when their slot comes around again; at most one render per output frame is timed (a scene can
// render several times per frame, e.g. in a multiview). On device loss the pending queries are discarded: the
// recreated queries were never issued and must not be read.
// ---------------------------------------------------------------------------------------------------------------

struct GpuStats {
	float avg_ms = -1.0f;
	float max_ms = -1.0f;
	uint32_t frames = 0;
};

class GpuTiming {
public:
	static constexpr size_t kDepth = 6;
	static constexpr uint64_t kWindowNs = 10'000'000'000ull; // statistics window (and log interval)

	struct Slot {
		raii::GpuTimerRange range;
		raii::GpuTimer passes;
		raii::GpuTimer composite;
		bool pending = false;
		bool passes_issued = false;
		bool composite_issued = false;
	};

	// Brackets one GPU span with a timestamp pair. Inactive (no-op) when constructed without a timer.
	class Scope {
	public:
		Scope() noexcept = default;
		Scope(gs_timer_t *timer, bool *issued) noexcept : timer_(timer), issued_(issued)
		{
			if (timer_)
				gs_timer_begin(timer_);
		}
		~Scope()
		{
			if (timer_) {
				gs_timer_end(timer_);
				*issued_ = true;
			}
		}
		Scope(const Scope &) = delete;
		Scope &operator=(const Scope &) = delete;

	private:
		gs_timer_t *timer_ = nullptr;
		bool *issued_ = nullptr;
	};

	// One timed render: opens the disjoint range on construction and closes it on destruction, so every query that
	// was begun is always ended, whatever path the render takes.
	class Frame {
	public:
		Frame() noexcept = default;
		explicit Frame(Slot *slot) noexcept : slot_(slot)
		{
			slot_->passes_issued = false;
			slot_->composite_issued = false;
			gs_timer_range_begin(slot_->range.get());
		}
		~Frame()
		{
			if (slot_) {
				gs_timer_range_end(slot_->range.get());
				slot_->pending = true;
			}
		}
		Frame(const Frame &) = delete;
		Frame &operator=(const Frame &) = delete;

		[[nodiscard]] Scope passes() noexcept
		{
			if (!slot_)
				return Scope();
			return Scope(slot_->passes.get(), &slot_->passes_issued);
		}
		[[nodiscard]] Scope composite() noexcept
		{
			if (!slot_)
				return Scope();
			return Scope(slot_->composite.get(), &slot_->composite_issued);
		}

	private:
		Slot *slot_ = nullptr;
	};

	explicit GpuTiming(obs_source_t *context) noexcept : context_(context) {}
	~GpuTiming()
	{
		if (loss_registered_) {
			raii::GraphicsContext graphics;
			gs_unregister_loss_callbacks(this);
		}
	}
	GpuTiming(const GpuTiming &) = delete;
	GpuTiming &operator=(const GpuTiming &) = delete;

	// Graphics thread, inside video_render.
	[[nodiscard]] Frame begin_frame(bool enabled, int pyramid_levels) noexcept
	{
		if (!enabled)
			return Frame();
		const uint64_t frame_ns = obs_get_video_frame_time();
		if (frame_ns == last_frame_ns_)
			return Frame();
		last_frame_ns_ = frame_ns;
		levels_ = pyramid_levels;

		Slot &slot = slots_[next_];
		next_ = (next_ + 1) % kDepth;
		if (slot.pending)
			collect(slot, frame_ns);
		if (!ensure(slot))
			return Frame();
		return Frame(&slot);
	}

	// Any thread.
	[[nodiscard]] GpuStats snapshot() const noexcept
	{
		return GpuStats{avg_ms_.load(std::memory_order_relaxed), max_ms_.load(std::memory_order_relaxed),
				frames_.load(std::memory_order_relaxed)};
	}

	// Releases the query objects. Call from the graphics context (or let the destructors enter it).
	void release() noexcept
	{
		for (Slot &slot : slots_)
			slot = Slot{};
	}

private:
	static void on_device_loss(void *data) noexcept
	{
		for (Slot &slot : static_cast<GpuTiming *>(data)->slots_)
			slot.pending = false;
	}
	static void on_device_rebuild(void *, void *) noexcept {}

	[[nodiscard]] bool ensure(Slot &slot) noexcept
	{
		if (!loss_registered_) {
			gs_device_loss callbacks = {};
			callbacks.device_loss_release = &GpuTiming::on_device_loss;
			callbacks.device_loss_rebuild = &GpuTiming::on_device_rebuild;
			callbacks.data = this;
			gs_register_loss_callbacks(&callbacks);
			loss_registered_ = true;
		}
		if (!slot.range)
			slot.range.reset(gs_timer_range_create());
		if (!slot.passes)
			slot.passes.reset(gs_timer_create());
		if (!slot.composite)
			slot.composite.reset(gs_timer_create());
		return slot.range && slot.passes && slot.composite;
	}

	void collect(Slot &slot, uint64_t now_ns) noexcept
	{
		slot.pending = false;
		if (!slot.passes_issued && !slot.composite_issued)
			return;

		bool disjoint = true;
		uint64_t frequency = 0;
		if (!gs_timer_range_get_data(slot.range.get(), &disjoint, &frequency) || disjoint || frequency == 0)
			return;

		uint64_t total_ticks = 0;
		uint64_t ticks = 0;
		if (slot.passes_issued && gs_timer_get_data(slot.passes.get(), &ticks))
			total_ticks += ticks;
		if (slot.composite_issued && gs_timer_get_data(slot.composite.get(), &ticks))
			total_ticks += ticks;

		const double ms = static_cast<double>(total_ticks) * 1000.0 / static_cast<double>(frequency);
		if (window_frames_ == 0)
			window_start_ns_ = now_ns;
		window_sum_ms_ += ms;
		window_max_ms_ = std::max(window_max_ms_, ms);
		++window_frames_;

		if (now_ns - window_start_ns_ >= kWindowNs) {
			const double avg = window_sum_ms_ / window_frames_;
			avg_ms_.store(static_cast<float>(avg), std::memory_order_relaxed);
			max_ms_.store(static_cast<float>(window_max_ms_), std::memory_order_relaxed);
			frames_.store(window_frames_, std::memory_order_relaxed);
			AEB_LOG(LOG_INFO, "'%s': GPU time %.3f ms average, %.3f ms max over %u frames (pyramid depth %d)",
				obs_source_get_name(context_), avg, window_max_ms_, window_frames_, levels_);
			window_frames_ = 0;
			window_sum_ms_ = 0.0;
			window_max_ms_ = 0.0;
		}
	}

	obs_source_t *const context_;
	std::array<Slot, kDepth> slots_{};
	size_t next_ = 0;
	uint64_t last_frame_ns_ = 0;
	bool loss_registered_ = false;
	int levels_ = 0;

	uint64_t window_start_ns_ = 0;
	double window_sum_ms_ = 0.0;
	double window_max_ms_ = 0.0;
	uint32_t window_frames_ = 0;

	std::atomic<float> avg_ms_{-1.0f};
	std::atomic<float> max_ms_{-1.0f};
	std::atomic<uint32_t> frames_{0};
};

// ---------------------------------------------------------------------------------------------------------------
// Scene enumeration (callbacks run under the scene's lock: no source creation/destruction and no graphics calls)
// ---------------------------------------------------------------------------------------------------------------

struct TargetSearch {
	const char *uuid = nullptr;
	obs_sceneitem_t *group = nullptr; // group currently being searched (items inside it use group space)
	bool found_any = false;           // the source is in the scene (possibly hidden)
	bool found_visible = false;
	bool done = false;
	bool texture_stage = false;       // libobs draws the item through an intermediate texture (see describe_item)
	geometry::ItemContent content;
	raii::SourceRef source;
};

// Visible source window and content -> canvas transform of a scene item, replicating libobs' render_item().
// `texture_stage` mirrors item_texture_enabled() in libobs/obs-scene.c: such items are drawn through an intermediate
// texture created in the source's own color space.
[[nodiscard]] bool describe_item(obs_sceneitem_t *item, obs_sceneitem_t *group, geometry::ItemContent &out,
				 bool &texture_stage) noexcept
{
	obs_source_t *const source = obs_sceneitem_get_source(item);
	const uint32_t width = obs_source_get_width(source);
	const uint32_t height = obs_source_get_height(source);
	if (!width || !height)
		return false;

	obs_sceneitem_crop crop = {};
	obs_sceneitem_get_crop(item, &crop);
	const int64_t user_left = std::max(crop.left, 0), user_right = std::max(crop.right, 0);
	const int64_t user_top = std::max(crop.top, 0), user_bottom = std::max(crop.bottom, 0);

	matrix4 draw;
	obs_sceneitem_get_draw_transform(item, &draw);
	const geometry::Affine2D item_transform = to_affine(draw);

	geometry::Crop extra;
	if (obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE && obs_sceneitem_get_bounds_crop(item)) {
		matrix4 box;
		obs_sceneitem_get_box_transform(item, &box);
		const geometry::Affine2D box_transform = to_affine(box);
		vec2 item_scale;
		obs_sceneitem_get_scale(item, &item_scale);
		const uint32_t cx = geometry::cropped_extent(width, user_left, user_right);
		const uint32_t cy = geometry::cropped_extent(height, user_top, user_bottom);
		const auto scale_x = static_cast<float>(std::copysign(geometry::x_axis_length(item_transform), item_scale.x));
		const auto scale_y = static_cast<float>(std::copysign(geometry::y_axis_length(item_transform), item_scale.y));
		extra = geometry::bounds_crop(cx, cy, scale_x, scale_y,
					      static_cast<float>(geometry::x_axis_length(box_transform)),
					      static_cast<float>(geometry::y_axis_length(box_transform)),
					      obs_sceneitem_get_bounds_alignment(item));
	}

	const int64_t left = user_left + extra.left, right = user_right + extra.right;
	const int64_t top = user_top + extra.top, bottom = user_bottom + extra.bottom;
	if (left + right >= static_cast<int64_t>(width) || top + bottom >= static_cast<int64_t>(height))
		return false;

	texture_stage = (left | right | top | bottom) != 0 ||
			obs_sceneitem_get_scale_filter(item) != OBS_SCALE_DISABLE ||
			obs_sceneitem_get_blending_method(item) == OBS_BLEND_METHOD_SRGB_OFF ||
			obs_sceneitem_get_blending_mode(item) != OBS_BLEND_NORMAL ||
			(obs_source_get_type(source) == OBS_SOURCE_TYPE_SCENE && !obs_sceneitem_is_group(item));

	out.src_x = static_cast<uint32_t>(left);
	out.src_y = static_cast<uint32_t>(top);
	out.src_w = width - static_cast<uint32_t>(left + right);
	out.src_h = height - static_cast<uint32_t>(top + bottom);
	out.content_to_canvas = item_transform;
	if (group) {
		matrix4 group_draw;
		obs_sceneitem_get_draw_transform(group, &group_draw);
		out.content_to_canvas = geometry::compose(item_transform, to_affine(group_draw));
	}
	return true;
}

bool find_target(obs_scene_t *, obs_sceneitem_t *item, void *param) noexcept
{
	auto &search = *static_cast<TargetSearch *>(param);
	obs_source_t *const source = obs_sceneitem_get_source(item);
	const char *const uuid = source ? obs_source_get_uuid(source) : nullptr;

	if (uuid && std::strcmp(uuid, search.uuid) == 0) {
		search.found_any = true;
		const bool visible = obs_sceneitem_visible(item) && (!search.group || obs_sceneitem_visible(search.group));
		if (visible) {
			search.found_visible = true;
			if (describe_item(item, search.group, search.content, search.texture_stage)) {
				search.source = raii::acquire(source);
				if (search.source) {
					search.done = true;
					return false;
				}
			}
		}
	}

	if (!search.group && obs_sceneitem_is_group(item)) {
		search.group = item;
		obs_sceneitem_group_enum_items(item, &find_target, param);
		search.group = nullptr;
		if (search.done)
			return false;
	}
	return true;
}

struct TargetEntry {
	std::string uuid;
	std::string label;
};

struct TargetListing {
	std::vector<TargetEntry> entries;
	const char *group_name = nullptr;
	bool failed = false;
};

bool list_targets(obs_scene_t *, obs_sceneitem_t *item, void *param) noexcept
{
	auto &listing = *static_cast<TargetListing *>(param);
	try {
		obs_source_t *const source = obs_sceneitem_get_source(item);
		if (!source)
			return true;
		const char *const name = obs_source_get_name(source);
		const char *const uuid = obs_source_get_uuid(source);
		if (name && uuid && (obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO)) {
			std::string label = listing.group_name ? std::string(listing.group_name) + " / " + name : name;
			listing.entries.push_back({uuid, std::move(label)});
		}
		if (!listing.group_name && obs_sceneitem_is_group(item)) {
			listing.group_name = name ? name : "";
			obs_sceneitem_group_enum_items(item, &list_targets, param);
			listing.group_name = nullptr;
		}
		return true;
	} catch (...) {
		listing.failed = true;
		return false;
	}
}

struct DefaultPick {
	std::string uuid;
	int score = 0;
	bool failed = false;
};

// Capture sources are by far the most likely thing to extend; otherwise take the bottom-most visible video item.
[[nodiscard]] int default_target_score(obs_source_t *source) noexcept
{
	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
		return 0;
	const char *const id = obs_source_get_unversioned_id(source);
	if (!id)
		return 1;
	if (std::strcmp(id, "game_capture") == 0)
		return 3;
	if (std::strcmp(id, "window_capture") == 0 || std::strcmp(id, "monitor_capture") == 0)
		return 2;
	return 1;
}

bool pick_default_target(obs_scene_t *, obs_sceneitem_t *item, void *param) noexcept
{
	auto &pick = *static_cast<DefaultPick *>(param);
	try {
		if (!obs_sceneitem_visible(item))
			return true;
		if (obs_sceneitem_is_group(item)) {
			obs_sceneitem_group_enum_items(item, &pick_default_target, param);
			return !pick.failed;
		}
		obs_source_t *const source = obs_sceneitem_get_source(item);
		const char *const uuid = source ? obs_source_get_uuid(source) : nullptr;
		const int score = source ? default_target_score(source) : 0;
		if (uuid && score > pick.score) {
			pick.uuid = uuid;
			pick.score = score;
		}
		return true;
	} catch (...) {
		pick.failed = true;
		return false;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// The filter
// ---------------------------------------------------------------------------------------------------------------

class AmbientEdgeBlurFilter {
public:
	AmbientEdgeBlurFilter(obs_data_t *settings, obs_source_t *context) : context_(context), gpu_timing_(context)
	{
		effect_.load();
		update(settings);
	}

	~AmbientEdgeBlurFilter()
	{
		// Destroy all GPU objects under a single graphics-context entry.
		raii::GraphicsContext graphics;
		gpu_timing_.release();
		for (raii::Texrender &level : levels_)
			level.reset();
		content_.reset();
		effect_ = AmbientEffect{};
	}

	AmbientEdgeBlurFilter(const AmbientEdgeBlurFilter &) = delete;
	AmbientEdgeBlurFilter &operator=(const AmbientEdgeBlurFilter &) = delete;

	static void defaults(obs_data_t *settings) noexcept
	{
		obs_data_set_default_string(settings, kKeyTarget, "");
		obs_data_set_default_double(settings, kKeyBlurRadius, kDefaultBlurRadius);
		obs_data_set_default_double(settings, kKeyBlurSpread, kDefaultSpread);
		obs_data_set_default_double(settings, kKeyEdgeFeather, kDefaultFeather);
		obs_data_set_default_int(settings, kKeyEdgeStyle, static_cast<long long>(kDefaultEdgeStyle));
		obs_data_set_default_double(settings, kKeyStretchSource, kDefaultStretchSource);
		obs_data_set_default_double(settings, kKeySeamBlend, kDefaultSeamBlend);
		obs_data_set_default_double(settings, kKeyGlowBrightness, kDefaultGlowBrightness);
		obs_data_set_default_string(settings, kKeyPreset, "");
		obs_data_set_default_bool(settings, kKeyMeasureGpu, false);
	}

	// For OBS_SOURCE_VIDEO filters libobs defers update() to the graphics thread, so it never races render().
	void update(obs_data_t *settings)
	{
		target_uuid_ = obs_data_get_string(settings, kKeyTarget);
		blur_radius_px_ = std::clamp(finite_or(obs_data_get_double(settings, kKeyBlurRadius), kDefaultBlurRadius), 0.0,
					     kMaxBlurRadius);
		spread_px_ =
			std::clamp(finite_or(obs_data_get_double(settings, kKeyBlurSpread), kDefaultSpread), 0.0, kMaxSpread);
		feather_px_ = std::clamp(finite_or(obs_data_get_double(settings, kKeyEdgeFeather), kDefaultFeather), 0.0,
					 kMaxFeather);
		edge_style_ = obs_data_get_int(settings, kKeyEdgeStyle) == static_cast<long long>(EdgeStyle::Stretch)
				      ? EdgeStyle::Stretch
				      : EdgeStyle::Mirror;
		stretch_band_ = std::clamp(finite_or(obs_data_get_double(settings, kKeyStretchSource), kDefaultStretchSource),
					   0.0, kMaxStretchSource) /
				100.0;
		seam_blend_ =
			std::clamp(finite_or(obs_data_get_double(settings, kKeySeamBlend), kDefaultSeamBlend), 0.0, kMaxSeamBlend) /
			100.0;
		glow_strength_ =
			std::clamp(finite_or(obs_data_get_double(settings, kKeyGlowBrightness), kDefaultGlowBrightness), 0.0,
				   kMaxGlowBrightness) /
			100.0;
		measure_gpu_ = obs_data_get_bool(settings, kKeyMeasureGpu);
	}

	[[nodiscard]] gs_color_space color_space() const noexcept
	{
		obs_source_t *const input = obs_filter_get_target(context_);
		if (!input)
			return GS_CS_SRGB;
		return obs_source_get_color_space(input, std::size(kSupportedSpaces), kSupportedSpaces);
	}

	// UI thread, when the filter is attached. Pre-selects the most likely target so the filter works immediately.
	void filter_added(obs_source_t *parent)
	{
		obs_scene_t *const scene = scene_of(parent);
		if (!scene)
			return;
		raii::DataRef settings(obs_source_get_settings(context_));
		if (!settings)
			return;
		const char *const current = obs_data_get_string(settings.get(), kKeyTarget);
		if (current && *current)
			return;

		DefaultPick pick;
		obs_scene_enum_items(scene, &pick_default_target, &pick);
		if (pick.failed || pick.uuid.empty())
			return;
		obs_data_set_string(settings.get(), kKeyTarget, pick.uuid.c_str());
		obs_source_update(context_, nullptr); // re-applies the settings through the deferred update
	}

	void render()
	{
		obs_source_t *const input = obs_filter_get_target(context_);
		obs_source_t *const parent = obs_filter_get_parent(context_);
		if (!input || !parent) {
			obs_source_skip_video_filter(context_);
			return;
		}
		if (!effect_) {
			set_status(Status::EffectMissing);
			obs_source_skip_video_filter(context_);
			return;
		}

		const uint32_t canvas_w = obs_source_get_base_width(input);
		const uint32_t canvas_h = obs_source_get_base_height(input);
		last_canvas_w_.store(canvas_w, std::memory_order_relaxed);
		last_canvas_h_.store(canvas_h, std::memory_order_relaxed);

		TargetSearch target;
		Status status = resolve_target(parent, target);
		std::optional<geometry::ShaderMapping> mapping;
		if (status == Status::Active) {
			mapping = geometry::make_shader_mapping(target.content, canvas_w, canvas_h);
			if (!mapping)
				status = Status::TargetEmpty;
		}
		set_status(status);
		if (status != Status::Active) {
			obs_source_skip_video_filter(context_);
			return;
		}

		const gs_color_space space = obs_source_get_color_space(input, std::size(kSupportedSpaces), kSupportedSpaces);
		const gs_color_format format = gs_get_format_from_space(space);
		const gs_color_space pyramid_space = space == GS_CS_709_EXTENDED ? GS_CS_709_EXTENDED : GS_CS_SRGB_16F;
		const kawase::Plan plan = kawase::make_plan(blur_radius_px_, canvas_w, canvas_h);

		GpuTiming::Frame timing = gpu_timing_.begin_frame(measure_gpu_, plan.levels);

		// libobs' render_item() draws an item that needs an intermediate texture in its source's own color space; for
		// an SDR source carrying an HDR-producing filter that is SDR. Render the content the same way, so the ambient
		// always matches what the scene actually shows.
		const gs_color_space content_space =
			target.texture_stage ? obs_source_get_color_space(target.source.get(), 1, &space) : space;

		bool pyramid_ready = false;
		{
			GpuTiming::Scope span = timing.passes();
			pyramid_ready =
				render_content(target, *mapping, content_space, gs_get_format_from_space(content_space)) &&
				render_pyramid(plan, *mapping, canvas_w, canvas_h, pyramid_space);
		}
		if (!pyramid_ready) {
			obs_source_skip_video_filter(context_);
			return;
		}

		// Renders the scene itself into the filter texture (libobs' own work; deliberately not timed).
		if (!obs_source_process_filter_begin_with_color_space(context_, format, space, OBS_NO_DIRECT_RENDERING))
			return;

		gs_effect_set_texture(effect_.ambient, gs_texrender_get_texture(levels_[1].get()));
		set_vec2(effect_.texel_size, 1.0f / static_cast<float>(canvas_w), 1.0f / static_cast<float>(canvas_h));
		gs_effect_set_float(effect_.kawase_offset, plan.offset);
		set_mapping_params(*mapping);
		set_vec4(effect_.feather_edges, mapping->feather_edges[0], mapping->feather_edges[1],
			 mapping->feather_edges[2], mapping->feather_edges[3]);
		gs_effect_set_float(effect_.spread_px, static_cast<float>(spread_px_));
		gs_effect_set_float(effect_.feather_px, static_cast<float>(feather_px_));
		gs_effect_set_float(effect_.glow_strength, static_cast<float>(glow_strength_));

		GpuTiming::Scope span = timing.composite();
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // premultiplied over
		unbind_all_textures();
		obs_source_process_filter_tech_end(context_, effect_.effect.get(), 0, 0, "Composite");
		gs_blend_state_pop();
	}

	// UI thread. `self` is null when libobs asks for the type's properties without an instance.
	static obs_properties_t *properties(AmbientEdgeBlurFilter *self)
	{
		raii::PropertiesRef props(obs_properties_create());
		obs_properties_t *const root = props.get();

		if (self) {
			obs_text_info_type type = OBS_TEXT_INFO_NORMAL;
			const std::string status = self->status_text(type);
			obs_property_t *const p = obs_properties_add_text(root, kKeyStatus, status.c_str(), OBS_TEXT_INFO);
			obs_property_text_set_info_type(p, type);
		}

		obs_property_t *const target = obs_properties_add_list(root, kKeyTarget, text("AmbientEdgeBlur.Target"),
								       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_set_long_description(target, text("AmbientEdgeBlur.Target.Tooltip"));
		if (self)
			self->populate_targets(target);
		else
			obs_property_list_add_string(target, text("AmbientEdgeBlur.Target.None"), "");

		obs_property_t *const preset = obs_properties_add_list(root, kKeyPreset, text("AmbientEdgeBlur.Preset"),
								       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_set_long_description(preset, text("AmbientEdgeBlur.Preset.Tooltip"));
		obs_property_list_add_string(preset, text("AmbientEdgeBlur.Preset.Choose"), "");
		for (const LookPreset &look : kLookPresets)
			obs_property_list_add_string(preset, text(look.label_key), look.id);
		obs_property_set_modified_callback(preset, &AmbientEdgeBlurFilter::preset_chosen);

		obs_property_t *const style = obs_properties_add_list(root, kKeyEdgeStyle, text("AmbientEdgeBlur.EdgeStyle"),
								      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
		obs_property_set_long_description(style, text("AmbientEdgeBlur.EdgeStyle.Tooltip"));
		obs_property_list_add_int(style, text("AmbientEdgeBlur.EdgeStyle.Mirror"),
					  static_cast<long long>(EdgeStyle::Mirror));
		obs_property_list_add_int(style, text("AmbientEdgeBlur.EdgeStyle.Stretch"),
					  static_cast<long long>(EdgeStyle::Stretch));
		obs_property_set_modified_callback(style, &AmbientEdgeBlurFilter::edge_style_changed);

		obs_property_t *const stretch = obs_properties_add_float_slider(
			root, kKeyStretchSource, text("AmbientEdgeBlur.StretchSource"), 0.0, kMaxStretchSource, 0.5);
		obs_property_float_set_suffix(stretch, " %");
		obs_property_set_long_description(stretch, text("AmbientEdgeBlur.StretchSource.Tooltip"));

		obs_property_t *const seam = obs_properties_add_float_slider(
			root, kKeySeamBlend, text("AmbientEdgeBlur.SeamBlend"), 0.0, kMaxSeamBlend, 1.0);
		obs_property_float_set_suffix(seam, " %");
		obs_property_set_long_description(seam, text("AmbientEdgeBlur.SeamBlend.Tooltip"));

		if (self) {
			raii::DataRef settings(obs_source_get_settings(self->context_));
			const bool stretch_style = settings && obs_data_get_int(settings.get(), kKeyEdgeStyle) ==
								       static_cast<long long>(EdgeStyle::Stretch);
			obs_property_set_visible(stretch, stretch_style);
			obs_property_set_visible(seam, stretch_style);
		}

		obs_property_t *const radius = obs_properties_add_float_slider(
			root, kKeyBlurRadius, text("AmbientEdgeBlur.BlurRadius"), 0.0, kMaxBlurRadius, 1.0);
		obs_property_float_set_suffix(radius, " px");
		obs_property_set_long_description(radius, text("AmbientEdgeBlur.BlurRadius.Tooltip"));

		obs_property_t *const spread = obs_properties_add_float_slider(
			root, kKeyBlurSpread, text("AmbientEdgeBlur.BlurSpread"), 0.0, kMaxSpread, 1.0);
		obs_property_float_set_suffix(spread, " px");
		obs_property_set_long_description(spread, text("AmbientEdgeBlur.BlurSpread.Tooltip"));

		obs_property_t *const feather = obs_properties_add_float_slider(
			root, kKeyEdgeFeather, text("AmbientEdgeBlur.EdgeFeathering"), 0.0, kMaxFeather, 1.0);
		obs_property_float_set_suffix(feather, " px");
		obs_property_set_long_description(feather, text("AmbientEdgeBlur.EdgeFeathering.Tooltip"));

		obs_property_t *const glow = obs_properties_add_float_slider(
			root, kKeyGlowBrightness, text("AmbientEdgeBlur.GlowBrightness"), 0.0, kMaxGlowBrightness, 1.0);
		obs_property_float_set_suffix(glow, " %");
		obs_property_set_long_description(glow, text("AmbientEdgeBlur.GlowBrightness.Tooltip"));

		raii::PropertiesRef diagnostics(obs_properties_create());
		obs_property_t *const measure =
			obs_properties_add_bool(diagnostics.get(), kKeyMeasureGpu, text("AmbientEdgeBlur.MeasureGpu"));
		obs_property_set_long_description(measure, text("AmbientEdgeBlur.MeasureGpu.Tooltip"));
		if (self) {
			const std::string stats = self->gpu_stats_text();
			obs_properties_add_text(diagnostics.get(), kKeyGpuStats, stats.c_str(), OBS_TEXT_INFO);
			obs_properties_add_button2(diagnostics.get(), kKeyRefresh, text("AmbientEdgeBlur.Refresh"),
						   &AmbientEdgeBlurFilter::refresh_clicked, self);
		}
		obs_properties_add_group(root, kKeyDiagnostics, text("AmbientEdgeBlur.Diagnostics"), OBS_GROUP_NORMAL,
					 diagnostics.release()); // the group takes ownership

		return props.release();
	}

private:
	// UI thread: the Preset list is an action, not a state. Choosing a look fills in its settings and resets the list,
	// so later slider changes never disagree with what the list shows. libobs also calls this whenever the properties
	// are (re)built; with the list reset, those calls do nothing.
	static bool preset_chosen(obs_properties_t *, obs_property_t *, obs_data_t *settings) noexcept
	{
		return guarded_value("preset_chosen", false, [&] {
			const char *const id = obs_data_get_string(settings, kKeyPreset);
			if (!id || !*id)
				return false;
			for (const LookPreset &look : kLookPresets) {
				if (std::strcmp(look.id, id) != 0)
					continue;
				obs_data_set_int(settings, kKeyEdgeStyle, static_cast<long long>(look.edge_style));
				obs_data_set_double(settings, kKeyStretchSource, look.stretch_source);
				obs_data_set_double(settings, kKeySeamBlend, look.seam_blend);
				obs_data_set_double(settings, kKeyBlurRadius, look.blur_radius);
				obs_data_set_double(settings, kKeyBlurSpread, look.blur_spread);
				obs_data_set_double(settings, kKeyEdgeFeather, look.edge_feathering);
				obs_data_set_double(settings, kKeyGlowBrightness, look.glow_brightness);
			}
			obs_data_set_string(settings, kKeyPreset, "");
			return true; // refresh the view so the sliders show the new values
		});
	}

	// UI thread: Stretch Source and Seam Blend only apply to the Stretch edge style.
	static bool edge_style_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings) noexcept
	{
		return guarded_value("edge_style_changed", false, [&] {
			const bool stretch_style =
				obs_data_get_int(settings, kKeyEdgeStyle) == static_cast<long long>(EdgeStyle::Stretch);
			bool changed = false;
			for (const char *key : {kKeyStretchSource, kKeySeamBlend}) {
				if (obs_property_t *const property = obs_properties_get(props, key)) {
					obs_property_set_visible(property, stretch_style);
					changed = true;
				}
			}
			return changed; // refresh the view
		});
	}

	void set_status(Status status) noexcept { status_.store(status, std::memory_order_relaxed); }

	[[nodiscard]] Status resolve_target(obs_source_t *parent, TargetSearch &search) const noexcept
	{
		obs_scene_t *const scene = scene_of(parent);
		if (!scene)
			return Status::NotScene;
		if (target_uuid_.empty())
			return Status::NoTarget;

		search.uuid = target_uuid_.c_str();
		obs_scene_enum_items(scene, &find_target, &search);
		if (search.source)
			return Status::Active;
		if (!search.found_any)
			return Status::TargetMissing;
		return search.found_visible ? Status::TargetEmpty : Status::TargetHidden;
	}

	void set_mapping_params(const geometry::ShaderMapping &m) noexcept
	{
		set_vec4(effect_.canvas_to_content_u, m.canvas_to_content_u[0], m.canvas_to_content_u[1],
			 m.canvas_to_content_u[2], 0.0f);
		set_vec4(effect_.canvas_to_content_v, m.canvas_to_content_v[0], m.canvas_to_content_v[1],
			 m.canvas_to_content_v[2], 0.0f);
		set_vec4(effect_.content_axes, m.axis_u[0], m.axis_u[1], m.axis_v[0], m.axis_v[1]);
		set_vec2(effect_.content_extent, m.extent[0], m.extent[1]);
	}

	// Step 2: the target source alone, cropped to its visible window, in the scene's color space.
	[[nodiscard]] bool render_content(const TargetSearch &target, const geometry::ShaderMapping &m,
					  gs_color_space space, gs_color_format format) noexcept
	{
		const geometry::ItemContent &c = target.content;
		const uint32_t width = content_extent(c.src_w, m.axis_length[0]);
		const uint32_t height = content_extent(c.src_h, m.axis_length[1]);
		if (!ensure_texrender(content_, format))
			return false;

		gs_texrender_reset(content_.get());
		if (!gs_texrender_begin_with_color_space(content_.get(), width, height, space))
			return false;

		vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
		gs_ortho(static_cast<float>(c.src_x), static_cast<float>(c.src_x + c.src_w), static_cast<float>(c.src_y),
			 static_cast<float>(c.src_y + c.src_h), -100.0f, 100.0f);

		// Same blending libobs uses for filter inputs: premultiplied result over a cleared target.
		gs_blend_state_push();
		gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		const bool previous_linear = gs_set_linear_srgb(true);
		obs_source_video_render(target.source.get());
		gs_set_linear_srgb(previous_linear);
		gs_blend_state_pop();

		gs_texrender_end(content_.get());
		return true;
	}

	// Step 3: the Dual Kawase pyramid. Level k is reused for the upsample result of level k.
	[[nodiscard]] bool render_pyramid(const kawase::Plan &plan, const geometry::ShaderMapping &m, uint32_t canvas_w,
					  uint32_t canvas_h, gs_color_space space) noexcept
	{
		gs_texture_t *const content = gs_texrender_get_texture(content_.get());
		if (!content)
			return false;

		const int levels = plan.levels;
		std::array<uint32_t, kawase::kMaxLevels + 1> widths{};
		std::array<uint32_t, kawase::kMaxLevels + 1> heights{};
		widths[0] = canvas_w;
		heights[0] = canvas_h;
		for (int k = 1; k <= levels; ++k) {
			widths[k] = kawase::level_extent(canvas_w, k);
			heights[k] = kawase::level_extent(canvas_h, k);
			if (!ensure_texrender(levels_[k], GS_RGBA16F))
				return false;
		}

		gs_blend_state_push();
		gs_enable_blending(false);
		const bool previous_srgb = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(false);

		// libobs clears every effect parameter when a technique ends (gs_technique_end), so each pass binds all of
		// the parameters it reads.
		const auto bind = [&](gs_texture_t *source, bool srgb, uint32_t texel_w, uint32_t texel_h) {
			if (srgb)
				gs_effect_set_texture_srgb(effect_.image, source);
			else
				gs_effect_set_texture(effect_.image, source);
			set_vec2(effect_.texel_size, 1.0f / static_cast<float>(texel_w), 1.0f / static_cast<float>(texel_h));
			gs_effect_set_float(effect_.kawase_offset, plan.offset);
		};

		// Level 1: the content and its extension past the edges (Edge Style), sampled through the inverse transform.
		bind(content, true, canvas_w, canvas_h);
		set_mapping_params(m);
		gs_technique_t *extend = effect_.extend_downsample;
		if (edge_style_ == EdgeStyle::Stretch) {
			gs_effect_set_float(effect_.stretch_band, static_cast<float>(stretch_band_));
			set_vec4(effect_.bar_depth, m.bar_depth[0], m.bar_depth[1], m.bar_depth[2], m.bar_depth[3]);
			gs_effect_set_float(effect_.seam_blend, static_cast<float>(seam_blend_));
			extend = effect_.extend_downsample_stretch;
		}
		bool ok = draw_pass(levels_[1].get(), widths[1], heights[1], space, extend);

		for (int k = 2; ok && k <= levels; ++k) {
			gs_texture_t *const source = gs_texrender_get_texture(levels_[k - 1].get());
			if (!source) {
				ok = false;
				break;
			}
			bind(source, false, widths[k - 1], heights[k - 1]);
			ok = draw_pass(levels_[k].get(), widths[k], heights[k], space, effect_.downsample);
		}
		for (int k = levels - 1; ok && k >= 1; --k) {
			gs_texture_t *const source = gs_texrender_get_texture(levels_[k + 1].get());
			if (!source) {
				ok = false;
				break;
			}
			bind(source, false, widths[k], heights[k]);
			ok = draw_pass(levels_[k].get(), widths[k], heights[k], space, effect_.upsample);
		}

		gs_enable_framebuffer_srgb(previous_srgb);
		gs_blend_state_pop();
		return ok && gs_texrender_get_texture(levels_[1].get()) != nullptr;
	}

	// One full-target pass of `technique` into `target` (blending already disabled by the caller).
	[[nodiscard]] static bool draw_pass(gs_texrender_t *target, uint32_t width, uint32_t height, gs_color_space space,
					    gs_technique_t *technique) noexcept
	{
		gs_texrender_reset(target);
		if (!gs_texrender_begin_with_color_space(target, width, height, space))
			return false;
		gs_ortho(0.0f, static_cast<float>(width), 0.0f, static_cast<float>(height), -100.0f, 100.0f);
		unbind_all_textures();
		const size_t passes = gs_technique_begin(technique);
		for (size_t i = 0; i < passes; ++i) {
			if (gs_technique_begin_pass(technique, i)) {
				gs_draw_sprite(nullptr, 0, width, height);
				gs_technique_end_pass(technique);
			}
		}
		gs_technique_end(technique);
		gs_texrender_end(target);
		return true;
	}

	// --- UI-thread helpers (only touch atomics, settings objects and thread-safe libobs lookups) ---------------

	[[nodiscard]] std::string configured_target_uuid() const
	{
		raii::DataRef settings(obs_source_get_settings(context_));
		const char *const uuid = settings ? obs_data_get_string(settings.get(), kKeyTarget) : nullptr;
		return uuid ? uuid : "";
	}

	[[nodiscard]] static std::string source_name_for(const std::string &uuid)
	{
		if (uuid.empty())
			return {};
		raii::SourceRef source(obs_get_source_by_uuid(uuid.c_str()));
		const char *const name = source ? obs_source_get_name(source.get()) : nullptr;
		return name ? name : uuid;
	}

	void populate_targets(obs_property_t *list) const
	{
		obs_property_list_clear(list);
		obs_property_list_add_string(list, text("AmbientEdgeBlur.Target.None"), "");

		const std::string configured = configured_target_uuid();
		bool configured_listed = configured.empty();

		if (obs_scene_t *const scene = scene_of(obs_filter_get_parent(context_))) {
			TargetListing listing;
			obs_scene_enum_items(scene, &list_targets, &listing);
			// libobs enumerates bottom to top; list top to bottom like the Sources dock.
			std::vector<std::string> seen;
			for (auto it = listing.entries.rbegin(); it != listing.entries.rend(); ++it) {
				if (std::find(seen.begin(), seen.end(), it->uuid) != seen.end())
					continue;
				seen.push_back(it->uuid);
				obs_property_list_add_string(list, it->label.c_str(), it->uuid.c_str());
				configured_listed = configured_listed || it->uuid == configured;
			}
		}

		// Keep a selection that is not (or no longer) in this scene visible instead of silently dropping it.
		if (!configured_listed) {
			const std::string label = std::string(text("AmbientEdgeBlur.Target.Missing")) + " " +
						  source_name_for(configured);
			obs_property_list_add_string(list, label.c_str(), configured.c_str());
		}
	}

	[[nodiscard]] std::string status_text(obs_text_info_type &type) const
	{
		obs_source_t *const parent = obs_filter_get_parent(context_);
		type = OBS_TEXT_INFO_WARNING;
		if (parent && !scene_of(parent))
			return text("AmbientEdgeBlur.Status.NotScene");

		switch (status_.load(std::memory_order_relaxed)) {
		case Status::Idle:
			type = OBS_TEXT_INFO_NORMAL;
			return text("AmbientEdgeBlur.Status.Idle");
		case Status::NotScene:
			return text("AmbientEdgeBlur.Status.NotScene");
		case Status::NoTarget:
			return text("AmbientEdgeBlur.Status.NoTarget");
		case Status::TargetMissing:
			return text("AmbientEdgeBlur.Status.TargetMissing");
		case Status::TargetHidden:
			return text("AmbientEdgeBlur.Status.TargetHidden");
		case Status::TargetEmpty:
			return text("AmbientEdgeBlur.Status.TargetEmpty");
		case Status::EffectMissing:
			type = OBS_TEXT_INFO_ERROR;
			return text("AmbientEdgeBlur.Status.EffectMissing");
		case Status::Active: {
			type = OBS_TEXT_INFO_NORMAL;
			char canvas[48];
			std::snprintf(canvas, sizeof(canvas), "%ux%u", last_canvas_w_.load(std::memory_order_relaxed),
				      last_canvas_h_.load(std::memory_order_relaxed));
			return format_text(text("AmbientEdgeBlur.Status.Active"),
					   {source_name_for(configured_target_uuid()), canvas});
		}
		}
		return {};
	}

	[[nodiscard]] std::string gpu_stats_text() const
	{
		const GpuStats stats = gpu_timing_.snapshot();
		if (stats.frames == 0)
			return text("AmbientEdgeBlur.GpuStats.None");
		char avg[32], max[32], frames[16];
		std::snprintf(avg, sizeof(avg), "%.3f", static_cast<double>(stats.avg_ms));
		std::snprintf(max, sizeof(max), "%.3f", static_cast<double>(stats.max_ms));
		std::snprintf(frames, sizeof(frames), "%u", stats.frames);
		return format_text(text("AmbientEdgeBlur.GpuStats"), {avg, max, frames});
	}

	static bool refresh_clicked(obs_properties_t *props, obs_property_t *, void *data) noexcept
	{
		return guarded_value("refresh", false, [&] {
			const auto *self = static_cast<const AmbientEdgeBlurFilter *>(data);
			if (obs_property_t *const status = obs_properties_get(props, kKeyStatus)) {
				obs_text_info_type type = OBS_TEXT_INFO_NORMAL;
				const std::string value = self->status_text(type);
				obs_property_set_description(status, value.c_str());
				obs_property_text_set_info_type(status, type);
			}
			if (obs_property_t *const stats = obs_properties_get(props, kKeyGpuStats)) {
				const std::string value = self->gpu_stats_text();
				obs_property_set_description(stats, value.c_str());
			}
			if (obs_property_t *const target = obs_properties_get(props, kKeyTarget))
				self->populate_targets(target);
			return true;
		});
	}

	obs_source_t *const context_;
	AmbientEffect effect_;

	// Settings (graphics thread: written by the deferred update(), read by render()).
	std::string target_uuid_;
	double blur_radius_px_ = kDefaultBlurRadius;
	double spread_px_ = kDefaultSpread;
	double feather_px_ = kDefaultFeather;
	EdgeStyle edge_style_ = kDefaultEdgeStyle;
	double stretch_band_ = kDefaultStretchSource / 100.0; // content units
	double seam_blend_ = kDefaultSeamBlend / 100.0;       // share of each bar
	double glow_strength_ = kDefaultGlowBrightness / 100.0;
	bool measure_gpu_ = false;

	// GPU resources (graphics thread).
	raii::Texrender content_;
	std::array<raii::Texrender, kawase::kMaxLevels + 1> levels_{}; // index 0 is the canvas itself (unused)
	GpuTiming gpu_timing_;

	// Published by render() for the properties UI.
	std::atomic<Status> status_{Status::Idle};
	std::atomic<uint32_t> last_canvas_w_{0};
	std::atomic<uint32_t> last_canvas_h_{0};
};

// ---------------------------------------------------------------------------------------------------------------
// libobs callbacks
// ---------------------------------------------------------------------------------------------------------------

AmbientEdgeBlurFilter *self_of(void *data) noexcept
{
	return static_cast<AmbientEdgeBlurFilter *>(data);
}

const char *cb_get_name(void *) noexcept
{
	return text("AmbientEdgeBlur");
}

void *cb_create(obs_data_t *settings, obs_source_t *source) noexcept
{
	return guarded_value("create", static_cast<void *>(nullptr),
			     [&]() -> void * { return new AmbientEdgeBlurFilter(settings, source); });
}

void cb_destroy(void *data) noexcept
{
	guarded("destroy", [&] { delete self_of(data); });
}

void cb_update(void *data, obs_data_t *settings) noexcept
{
	guarded("update", [&] { self_of(data)->update(settings); });
}

void cb_get_defaults(obs_data_t *settings) noexcept
{
	AmbientEdgeBlurFilter::defaults(settings);
}

obs_properties_t *cb_get_properties(void *data) noexcept
{
	return guarded_value("get_properties", static_cast<obs_properties_t *>(nullptr),
			     [&] { return AmbientEdgeBlurFilter::properties(self_of(data)); });
}

void cb_video_render(void *data, gs_effect_t *) noexcept
{
	guarded("video_render", [&] { self_of(data)->render(); });
}

gs_color_space cb_video_get_color_space(void *data, size_t, const gs_color_space *) noexcept
{
	return self_of(data)->color_space();
}

void cb_filter_add(void *data, obs_source_t *parent) noexcept
{
	guarded("filter_add", [&] { self_of(data)->filter_added(parent); });
}

} // namespace

void register_ambient_edge_blur_filter()
{
	obs_source_info info = {};
	info.id = kAmbientEdgeBlurFilterId;
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	info.get_name = &cb_get_name;
	info.create = &cb_create;
	info.destroy = &cb_destroy;
	info.update = &cb_update;
	info.get_defaults = &cb_get_defaults;
	info.get_properties = &cb_get_properties;
	info.video_render = &cb_video_render;
	info.video_get_color_space = &cb_video_get_color_space;
	info.filter_add = &cb_filter_add;
	obs_register_source(&info);
}

} // namespace aeb
