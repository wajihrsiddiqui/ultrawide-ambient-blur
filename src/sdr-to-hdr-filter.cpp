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

#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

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
constexpr const char *kKeyDisplay = "display_preset";

// Display presets fill in Peak Brightness only: Paper White depends on the room and on OBS's SDR White Level, not on
// the display. List values are "nits:<peak>", so detected displays and generic types share one format.
constexpr const char *kNitsPrefix = "nits:";

struct DisplayPreset {
	const char *label_key;
	int peak_nits;
};

constexpr DisplayPreset kDisplayPresets[] = {
	{"SdrToHdr.Display.Oled400", 450},  {"SdrToHdr.Display.Oled1000", 1000}, {"SdrToHdr.Display.Lcd400", 400},
	{"SdrToHdr.Display.Lcd600", 600},   {"SdrToHdr.Display.Lcd1000", 1000},
};

struct DetectedDisplay {
	std::string name;
	double peak_nits = 0.0;
};

[[nodiscard]] std::string narrow(const wchar_t *wide)
{
	const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
	if (bytes <= 1)
		return {};
	std::string out(static_cast<size_t>(bytes - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), bytes, nullptr, nullptr);
	return out;
}

// Monitor names as Windows shows them, keyed by GDI device name (\\.\DISPLAYn).
[[nodiscard]] std::map<std::wstring, std::wstring> monitor_names()
{
	std::map<std::wstring, std::wstring> names;
	UINT32 path_count = 0, mode_count = 0;
	if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
		return names;
	std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
	std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
	    ERROR_SUCCESS)
		return names;
	paths.resize(path_count);
	for (const DISPLAYCONFIG_PATH_INFO &path : paths) {
		DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
		source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
		source.header.size = sizeof(source);
		source.header.adapterId = path.sourceInfo.adapterId;
		source.header.id = path.sourceInfo.id;
		DISPLAYCONFIG_TARGET_DEVICE_NAME target = {};
		target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
		target.header.size = sizeof(target);
		target.header.adapterId = path.targetInfo.adapterId;
		target.header.id = path.targetInfo.id;
		if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS &&
		    DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS && target.monitorFriendlyDeviceName[0])
			names[source.viewGdiDeviceName] = target.monitorFriendlyDeviceName;
	}
	return names;
}

// Displays that currently run in HDR, with the peak brightness Windows reports for them (the EDID value, or the one
// set with the Windows HDR Calibration app). UI thread only; cheap enough to run whenever the properties open.
[[nodiscard]] std::vector<DetectedDisplay> hdr_displays()
{
	using Microsoft::WRL::ComPtr;
	std::vector<DetectedDisplay> displays;
	ComPtr<IDXGIFactory1> factory;
	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
		return displays;
	const std::map<std::wstring, std::wstring> names = monitor_names();
	std::set<std::wstring> seen; // an output can be listed under more than one adapter
	ComPtr<IDXGIAdapter1> adapter;
	for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
		ComPtr<IDXGIOutput> output;
		for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
			ComPtr<IDXGIOutput6> output6;
			DXGI_OUTPUT_DESC1 desc = {};
			if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)))
				continue;
			if (desc.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 || !(desc.MaxLuminance > 0.0f) ||
			    !seen.insert(desc.DeviceName).second)
				continue;
			const auto name = names.find(desc.DeviceName);
			displays.push_back({narrow(name != names.end() ? name->second.c_str() : desc.DeviceName),
					    static_cast<double>(desc.MaxLuminance)});
		}
	}
	return displays;
}

[[nodiscard]] std::string nits_value(double nits)
{
	return kNitsPrefix + std::to_string(static_cast<long long>(std::lround(nits)));
}

// UI thread: the Display list is an action, not a state. Choosing an entry fills in Peak Brightness and resets the
// list, so later slider changes never disagree with what the list shows.
bool display_chosen(obs_properties_t *, obs_property_t *, obs_data_t *settings) noexcept
{
	return guarded_value("display_chosen", false, [&] {
		const char *const value = obs_data_get_string(settings, kKeyDisplay);
		if (!value || std::strncmp(value, kNitsPrefix, std::strlen(kNitsPrefix)) != 0)
			return false;
		const double nits = std::strtod(value + std::strlen(kNitsPrefix), nullptr);
		if (std::isfinite(nits) && nits > 0.0)
			obs_data_set_double(settings, kKeyPeak, std::clamp(std::round(nits), 100.0, 10000.0));
		obs_data_set_string(settings, kKeyDisplay, "");
		return true; // refresh the view so the slider shows the new value
	});
}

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
		obs_data_set_default_string(settings, kKeyDisplay, "");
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

		obs_property_t *const display = obs_properties_add_list(root, kKeyDisplay, text("SdrToHdr.Display"),
									OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_set_long_description(display, text("SdrToHdr.Display.Tooltip"));
		obs_property_list_add_string(display, text("SdrToHdr.Display.Choose"), "");
		for (const DetectedDisplay &detected : hdr_displays()) {
			const std::string label = format_text(text("SdrToHdr.Display.Detected"),
							      {detected.name, nits_text(detected.peak_nits)});
			obs_property_list_add_string(display, label.c_str(), nits_value(detected.peak_nits).c_str());
		}
		for (const DisplayPreset &preset : kDisplayPresets)
			obs_property_list_add_string(display, text(preset.label_key), nits_value(preset.peak_nits).c_str());
		obs_property_set_modified_callback(display, &display_chosen);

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
