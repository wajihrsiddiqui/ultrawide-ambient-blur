// SPDX-License-Identifier: GPL-2.0-or-later
// SDR -> HDR (inverse tone mapping) source filter.
//
// Applied to an SDR capture source. While OBS outputs HDR (Rec. 2100 PQ or HLG) it expands the source with the curve
// in tonemap-math.hpp and declares its output as GS_CS_709_EXTENDED: linear Rec. 709 primaries where 1.0 equals OBS's
// SDR white level. libobs converts that canvas to Rec. 2020 primaries and encodes PQ/HLG at the output stage
// (libobs/data/format_conversion.effect), so this filter writes linear light, never PQ code values: encoding here
// would encode twice. Colours stay colorimetrically correct inside the wider container; nothing is over-saturated.
//
// The source passes through unchanged when OBS outputs SDR, when the source is already HDR, and when it is being drawn
// into an SDR target. The last case is a libobs limitation: a scene item that is cropped, uses a scale filter or a
// non-default blend mode is drawn through an intermediate texture created in the source's own (SDR) color space, and
// libobs would tone-map HDR output straight back to SDR there. Passing through instead keeps the source unaltered,
// and the properties tell the user how to avoid the intermediate.
//
// Effect contract with data/effects/sdr-to-hdr.effect:
//   technique         Draw
//   image             texture2d  SDR input, linear (sampled through an sRGB view), premultiplied; bound by libobs
//   itm_curve         float4     (knee_pq, white_pq, peak_pq, delta) of tonemap::ItmCurve
//   paper_white_nits  float      luminance of SDR reference white before expansion
//   output_scale      float      1 / OBS SDR white level: nits -> canvas units
#include "sdr-to-hdr-filter.hpp"

#include <obs-module.h>
#include <graphics/vec4.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>

#include "obs-raii.hpp"
#include "plugin-support.hpp"
#include "tonemap-math.hpp"

namespace aeb {
namespace {

constexpr const char *kEffectFile = "effects/sdr-to-hdr.effect";

constexpr const char *kKeyPeak = "peak_brightness_nits";
constexpr const char *kKeyPaperWhite = "paper_white_nits";
constexpr const char *kKeyStatus = "status";
constexpr const char *kKeyWhiteLevel = "white_level_hint";

constexpr double kDefaultPeak = 1000.0;
constexpr double kMinPeak = 100.0;
constexpr double kMaxPeak = 10000.0;
constexpr double kDefaultPaperWhite = 300.0; // OBS's default SDR White Level, so the game matches other SDR sources
constexpr double kMinPaperWhite = 50.0;
constexpr double kMaxPaperWhite = 1000.0;

constexpr gs_color_space kSupportedSpaces[] = {GS_CS_SRGB, GS_CS_SRGB_16F, GS_CS_709_EXTENDED};

enum class State : uint8_t {
	Idle,            // not rendered yet
	Expanding,       // HDR output, SDR input: expanding
	SdrOutput,       // OBS outputs SDR: pass-through
	SdrIntermediate, // drawn into an SDR target (e.g. a cropped scene item): pass-through
	InputHdr,        // source is already HDR: pass-through
	EffectMissing,   // shader failed to load: pass-through
};

[[nodiscard]] bool hdr_capable(gs_color_space space) noexcept
{
	return space == GS_CS_709_EXTENDED || space == GS_CS_709_SCRGB;
}

[[nodiscard]] bool hdr_output_active() noexcept
{
	obs_video_info ovi = {};
	if (!obs_get_video_info(&ovi))
		return false;
	return ovi.colorspace == VIDEO_CS_2100_PQ || ovi.colorspace == VIDEO_CS_2100_HLG;
}

[[nodiscard]] double finite_or(double value, double fallback) noexcept
{
	return std::isfinite(value) ? value : fallback;
}

// libobs has no default SDR white level: it is 0 until the frontend calls obs_set_video_levels() with the user's
// setting (default 300 nits, minimum 80). Fall back to that default rather than emitting raw nits as canvas values.
constexpr float kObsDefaultSdrWhiteNits = 300.0f;

[[nodiscard]] float sdr_white_level_nits() noexcept
{
	const float level = obs_get_video_sdr_white_level();
	return (std::isfinite(level) && level > 0.0f) ? level : kObsDefaultSdrWhiteNits;
}

[[nodiscard]] std::string nits_text(double nits)
{
	char buffer[32];
	std::snprintf(buffer, sizeof(buffer), "%.0f", nits);
	return buffer;
}

struct ItmEffect {
	raii::Effect effect;
	gs_eparam_t *itm_curve = nullptr;
	gs_eparam_t *paper_white_nits = nullptr;
	gs_eparam_t *output_scale = nullptr;

	[[nodiscard]] explicit operator bool() const noexcept { return effect != nullptr; }

	void load() noexcept
	{
		effect = load_module_effect(kEffectFile);
		if (!effect)
			return;

		bool complete = gs_effect_get_technique(effect.get(), "Draw") != nullptr;
		if (!complete)
			AEB_LOG(LOG_ERROR, "%s: missing technique 'Draw'", kEffectFile);
		const auto param = [&](gs_eparam_t *&slot, const char *name) {
			slot = gs_effect_get_param_by_name(effect.get(), name);
			if (!slot) {
				AEB_LOG(LOG_ERROR, "%s: missing parameter '%s'", kEffectFile, name);
				complete = false;
			}
		};
		param(itm_curve, "itm_curve");
		param(paper_white_nits, "paper_white_nits");
		param(output_scale, "output_scale");
		if (!gs_effect_get_param_by_name(effect.get(), "image")) {
			AEB_LOG(LOG_ERROR, "%s: missing parameter 'image'", kEffectFile);
			complete = false;
		}

		if (!complete)
			*this = ItmEffect{};
	}
};

class SdrToHdrFilter {
public:
	SdrToHdrFilter(obs_data_t *settings, obs_source_t *context) : context_(context)
	{
		effect_.load();
		update(settings);
	}

	~SdrToHdrFilter()
	{
		raii::GraphicsContext graphics;
		effect_ = ItmEffect{};
	}

	SdrToHdrFilter(const SdrToHdrFilter &) = delete;
	SdrToHdrFilter &operator=(const SdrToHdrFilter &) = delete;

	static void defaults(obs_data_t *settings) noexcept
	{
		obs_data_set_default_double(settings, kKeyPeak, kDefaultPeak);
		obs_data_set_default_double(settings, kKeyPaperWhite, kDefaultPaperWhite);
	}

	// Deferred to the graphics thread by libobs (OBS_SOURCE_VIDEO), so it never races render().
	void update(obs_data_t *settings) noexcept
	{
		const double paper_white = std::clamp(
			finite_or(obs_data_get_double(settings, kKeyPaperWhite), kDefaultPaperWhite), kMinPaperWhite,
			kMaxPaperWhite);
		const double peak =
			std::clamp(finite_or(obs_data_get_double(settings, kKeyPeak), kDefaultPeak), kMinPeak, kMaxPeak);
		curve_ = tonemap::make_itm_curve(paper_white, peak);
	}

	// `preferred` lists the spaces the caller can consume: libobs passes the current render target's space when it is
	// about to draw this filter, and downstream filters pass every space they can process.
	[[nodiscard]] gs_color_space color_space(size_t count, const gs_color_space *preferred) const noexcept
	{
		bool consumer_hdr = count == 0;
		for (size_t i = 0; i < count && !consumer_hdr; ++i)
			consumer_hdr = hdr_capable(preferred[i]);
		const Decision decision = decide(consumer_hdr);
		return decision.expand ? GS_CS_709_EXTENDED : decision.input;
	}

	void render() noexcept
	{
		const Decision decision = decide(hdr_capable(gs_get_color_space()));
		state_.store(decision.state, std::memory_order_relaxed);
		if (!decision.expand) {
			obs_source_skip_video_filter(context_);
			return;
		}

		const gs_color_format format = gs_get_format_from_space(decision.input);
		if (!obs_source_process_filter_begin_with_color_space(context_, format, decision.input,
								      OBS_NO_DIRECT_RENDERING))
			return;

		vec4 curve;
		vec4_set(&curve, static_cast<float>(curve_.knee_pq), static_cast<float>(curve_.white_pq),
			 static_cast<float>(curve_.peak_pq), static_cast<float>(curve_.delta));
		gs_effect_set_vec4(effect_.itm_curve, &curve);
		gs_effect_set_float(effect_.paper_white_nits, static_cast<float>(curve_.paper_white_nits));
		gs_effect_set_float(effect_.output_scale, 1.0f / sdr_white_level_nits());

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // premultiplied over
		unbind_all_textures();
		obs_source_process_filter_tech_end(context_, effect_.effect.get(), 0, 0, "Draw");
		gs_blend_state_pop();
	}

	// UI thread. `self` is null when libobs asks for the type's properties without an instance.
	static obs_properties_t *properties(const SdrToHdrFilter *self)
	{
		raii::PropertiesRef props(obs_properties_create());
		obs_properties_t *const root = props.get();

		if (self) {
			obs_text_info_type type = OBS_TEXT_INFO_NORMAL;
			const std::string status = self->status_text(type);
			obs_property_t *const p = obs_properties_add_text(root, kKeyStatus, status.c_str(), OBS_TEXT_INFO);
			obs_property_text_set_info_type(p, type);
		}

		obs_property_t *const peak = obs_properties_add_float_slider(root, kKeyPeak, text("SdrToHdr.PeakBrightness"),
									     kMinPeak, kMaxPeak, 10.0);
		obs_property_float_set_suffix(peak, " nits");
		obs_property_set_long_description(peak, text("SdrToHdr.PeakBrightness.Tooltip"));

		obs_property_t *const paper = obs_properties_add_float_slider(root, kKeyPaperWhite, text("SdrToHdr.PaperWhite"),
									      kMinPaperWhite, kMaxPaperWhite, 1.0);
		obs_property_float_set_suffix(paper, " nits");
		obs_property_set_long_description(paper, text("SdrToHdr.PaperWhite.Tooltip"));

		if (self) {
			obs_text_info_type type = OBS_TEXT_INFO_NORMAL;
			const std::string hint = self->white_level_text(type);
			obs_property_t *const p = obs_properties_add_text(root, kKeyWhiteLevel, hint.c_str(), OBS_TEXT_INFO);
			obs_property_text_set_info_type(p, type);
		}
		return props.release();
	}

private:
	struct Decision {
		bool expand = false;
		gs_color_space input = GS_CS_SRGB;
		State state = State::Idle;
	};

	[[nodiscard]] Decision decide(bool consumer_hdr) const noexcept
	{
		obs_source_t *const input = obs_filter_get_target(context_);
		if (!input)
			return {};
		const gs_color_space space =
			obs_source_get_color_space(input, std::size(kSupportedSpaces), kSupportedSpaces);
		if (space != GS_CS_SRGB && space != GS_CS_SRGB_16F)
			return {false, space, State::InputHdr};
		if (!hdr_output_active())
			return {false, space, State::SdrOutput};
		if (!consumer_hdr)
			return {false, space, State::SdrIntermediate};
		if (!effect_)
			return {false, space, State::EffectMissing};
		return {true, space, State::Expanding};
	}

	// Settings as stored on the source (UI thread; the graphics-thread copy in curve_ is not read here).
	[[nodiscard]] tonemap::ItmCurve configured_curve() const
	{
		raii::DataRef settings(obs_source_get_settings(context_));
		if (!settings)
			return tonemap::make_itm_curve(kDefaultPaperWhite, kDefaultPeak);
		const double paper_white = obs_data_get_double(settings.get(), kKeyPaperWhite);
		const double peak = obs_data_get_double(settings.get(), kKeyPeak);
		return tonemap::make_itm_curve(std::clamp(finite_or(paper_white, kDefaultPaperWhite), kMinPaperWhite,
							  kMaxPaperWhite),
					       std::clamp(finite_or(peak, kDefaultPeak), kMinPeak, kMaxPeak));
	}

	[[nodiscard]] std::string status_text(obs_text_info_type &type) const
	{
		type = OBS_TEXT_INFO_WARNING;
		switch (state_.load(std::memory_order_relaxed)) {
		case State::Idle:
			type = OBS_TEXT_INFO_NORMAL;
			return text("SdrToHdr.Status.Idle");
		case State::SdrOutput:
			return text("SdrToHdr.Status.SdrOutput");
		case State::SdrIntermediate:
			return text("SdrToHdr.Status.SdrIntermediate");
		case State::InputHdr:
			type = OBS_TEXT_INFO_NORMAL;
			return text("SdrToHdr.Status.InputHdr");
		case State::EffectMissing:
			type = OBS_TEXT_INFO_ERROR;
			return text("SdrToHdr.Status.EffectMissing");
		case State::Expanding: {
			type = OBS_TEXT_INFO_NORMAL;
			const tonemap::ItmCurve curve = configured_curve();
			std::string message = format_text(text("SdrToHdr.Status.Active"),
							  {nits_text(curve.paper_white_nits), nits_text(curve.peak_nits)});
			if (!curve.expands) {
				message += "\n";
				message += text("SdrToHdr.Status.NoExpansion");
			}
			return message;
		}
		}
		return {};
	}

	[[nodiscard]] std::string white_level_text(obs_text_info_type &type) const
	{
		const double obs_white = sdr_white_level_nits();
		const double paper_white = configured_curve().paper_white_nits;
		type = std::fabs(obs_white - paper_white) > 0.5 ? OBS_TEXT_INFO_WARNING : OBS_TEXT_INFO_NORMAL;
		return format_text(text("SdrToHdr.WhiteLevelHint"), {nits_text(obs_white), nits_text(paper_white)});
	}

	obs_source_t *const context_;
	ItmEffect effect_;
	tonemap::ItmCurve curve_;
	std::atomic<State> state_{State::Idle};
};

SdrToHdrFilter *self_of(void *data) noexcept
{
	return static_cast<SdrToHdrFilter *>(data);
}

const char *cb_get_name(void *) noexcept
{
	return text("SdrToHdr");
}

void *cb_create(obs_data_t *settings, obs_source_t *source) noexcept
{
	return guarded_value("create", static_cast<void *>(nullptr),
			     [&]() -> void * { return new SdrToHdrFilter(settings, source); });
}

void cb_destroy(void *data) noexcept
{
	guarded("destroy", [&] { delete self_of(data); });
}

void cb_update(void *data, obs_data_t *settings) noexcept
{
	self_of(data)->update(settings);
}

void cb_get_defaults(obs_data_t *settings) noexcept
{
	SdrToHdrFilter::defaults(settings);
}

obs_properties_t *cb_get_properties(void *data) noexcept
{
	return guarded_value("get_properties", static_cast<obs_properties_t *>(nullptr),
			     [&] { return SdrToHdrFilter::properties(self_of(data)); });
}

void cb_video_render(void *data, gs_effect_t *) noexcept
{
	self_of(data)->render();
}

gs_color_space cb_video_get_color_space(void *data, size_t count, const gs_color_space *preferred) noexcept
{
	return self_of(data)->color_space(count, preferred);
}

} // namespace

void register_sdr_to_hdr_filter()
{
	obs_source_info info = {};
	info.id = kSdrToHdrFilterId;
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
	obs_register_source(&info);
}

} // namespace aeb
