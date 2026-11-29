// SPDX-License-Identifier: GPL-2.0-or-later
// Headless libobs integration test.
//
// Boots a real libobs (Direct3D 11, no frontend) from the installed OBS Studio, discovers the freshly built plugin the
// way the OBS frontend does, and drives both filters while the graphics thread renders: properties, settings, live
// transforms, crop / crop-to-bounds, hidden and removed targets, SDR and Rec. 2100 PQ output. The scene is rendered
// the way OBS renders its canvas and read back, and pixel values are checked against analytically known results:
//   * red | blue split pattern: each side's ambient carries that side's colour (mirroring, side, tracking)
//   * white edge stripe on black: Edge Feathering dissolves the sharp edge into the blur
//   * white | 18 % grey: SDR -> HDR maps SDR white to Peak and mid-tones to Paper White, in canvas units, and the
//     ambient keeps HDR values above SDR white
// It also measures the filter's GPU time with the plugin's own timestamp queries and requires < 1 ms, and fails on
// unexpected errors in the log and on libobs allocations still outstanding after shutdown.
//
// Usage: aeb-obs-host-test <plugin.dll> <plugin data dir> <OBS bin/64bit dir>   (working directory: the OBS bin dir,
// where libobs resolves its own data as ../../data/libobs)
#include <windows.h>

#include <obs.h>
#include <obs-module.h> // obs_get_module_version() and friends (host-side module queries)
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <util/base.h>
#include <util/bmem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t kCanvasWidth = 3440;
constexpr uint32_t kCanvasHeight = 1440;
constexpr uint32_t kSourceWidth = 2560;
constexpr uint32_t kSourceHeight = 1440;

constexpr const char *kAmbientId = "ambient_edge_blur_filter";
constexpr const char *kItmId = "sdr_to_hdr_itm_filter";

int g_failures = 0;
std::mutex g_log_mutex;
std::vector<std::string> g_errors;
std::vector<std::string> g_gpu_reports;

void check(bool ok, const std::string &what)
{
	std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", what.c_str());
	if (!ok)
		++g_failures;
}

void log_handler(int level, const char *format, va_list args, void *)
{
	char message[8192];
	std::vsnprintf(message, sizeof(message), format, args);
	const char *const tag = level == LOG_ERROR ? "error" : level == LOG_WARNING ? "warning" : "info";
	std::printf("  libobs %s: %s\n", tag, message);
	std::lock_guard<std::mutex> lock(g_log_mutex);
	if (level == LOG_ERROR)
		g_errors.emplace_back(message);
	if (std::strstr(message, "GPU time"))
		g_gpu_reports.emplace_back(message);
}

void wait_ms(int milliseconds)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

// Settings updates of OBS_SOURCE_VIDEO filters are applied by the graphics thread on its next tick; let them land
// before inspecting output.
void settle()
{
	wait_ms(100);
}

std::string fmt(const char *format, double a, double b = 0.0, double c = 0.0, double d = 0.0)
{
	char buffer[256];
	std::snprintf(buffer, sizeof(buffer), format, a, b, c, d);
	return buffer;
}

// --- Test pattern source (a stand-in for a 2560x1440 game capture) ---------------------------------------------

enum Pattern : int {
	kSplit = 0,      // left half red, right half blue
	kEdgeStripe = 1, // black with a 16 px white stripe along the left edge
	kWhiteGrey = 2,  // left half white, right half 18 % grey (linear)
	kShowcase = 3,   // grid of coloured cells, for visual inspection of the dumped frames
	kBands = 4,      // green outermost 100 px on the left, red from 100 to 400 px, black elsewhere (edge styles)
};

constexpr float kGreySrgb = 0.46135613f; // sRGB encoding of linear 0.18

struct PatternSource {
	std::atomic<int> pattern{kSplit};
};

float srgb_to_linear(float v)
{
	return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

const char *pattern_name(void *)
{
	return "AEB test pattern";
}

void *pattern_create(obs_data_t *settings, obs_source_t *)
{
	auto *data = new PatternSource;
	data->pattern = static_cast<int>(obs_data_get_int(settings, "pattern"));
	return data;
}

void pattern_destroy(void *data)
{
	delete static_cast<PatternSource *>(data);
}

void pattern_update(void *data, obs_data_t *settings)
{
	static_cast<PatternSource *>(data)->pattern = static_cast<int>(obs_data_get_int(settings, "pattern"));
}

uint32_t pattern_width(void *)
{
	return kSourceWidth;
}

uint32_t pattern_height(void *)
{
	return kSourceHeight;
}

// sRGB-aware like OBS's own colour source: in linear-sRGB rendering the colour is converted to linear and the
// framebuffer encodes it back.
void fill(uint32_t x, uint32_t width, float r, float g, float b, bool linear, uint32_t y = 0,
	  uint32_t height = kSourceHeight)
{
	gs_effect_t *const solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	vec4 color;
	if (linear)
		vec4_set(&color, srgb_to_linear(r), srgb_to_linear(g), srgb_to_linear(b), 1.0f);
	else
		vec4_set(&color, r, g, b, 1.0f);
	gs_matrix_push();
	gs_matrix_translate3f(static_cast<float>(x), static_cast<float>(y), 0.0f);
	gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &color);
	while (gs_effect_loop(solid, "Solid"))
		gs_draw_sprite(nullptr, 0, width, height);
	gs_matrix_pop();
}

void showcase(bool linear)
{
	constexpr float kColors[][3] = {{0.95f, 0.25f, 0.20f}, {0.98f, 0.70f, 0.15f}, {0.30f, 0.80f, 0.35f},
					{0.15f, 0.55f, 0.95f}, {0.60f, 0.30f, 0.90f}, {0.95f, 0.95f, 0.95f},
					{0.08f, 0.08f, 0.10f}, {0.20f, 0.85f, 0.85f}};
	constexpr uint32_t kCols = 8, kRows = 4;
	for (uint32_t row = 0; row < kRows; ++row)
		for (uint32_t col = 0; col < kCols; ++col) {
			const float *const c = kColors[(row * 3 + col) % 8];
			fill(col * (kSourceWidth / kCols), kSourceWidth / kCols, c[0], c[1], c[2], linear,
			     row * (kSourceHeight / kRows), kSourceHeight / kRows);
		}
}

void pattern_render(void *data, gs_effect_t *)
{
	const bool linear = gs_get_linear_srgb();
	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(linear);
	switch (static_cast<PatternSource *>(data)->pattern.load()) {
	case kSplit:
		fill(0, kSourceWidth / 2, 1.0f, 0.0f, 0.0f, linear);
		fill(kSourceWidth / 2, kSourceWidth / 2, 0.0f, 0.0f, 1.0f, linear);
		break;
	case kEdgeStripe:
		fill(0, kSourceWidth, 0.0f, 0.0f, 0.0f, linear);
		fill(0, 16, 1.0f, 1.0f, 1.0f, linear);
		break;
	case kShowcase:
		showcase(linear);
		break;
	case kBands:
		fill(0, kSourceWidth, 0.0f, 0.0f, 0.0f, linear);
		fill(0, 100, 0.0f, 1.0f, 0.0f, linear);
		fill(100, 300, 1.0f, 0.0f, 0.0f, linear);
		break;
	default:
		fill(0, kSourceWidth / 2, 1.0f, 1.0f, 1.0f, linear);
		fill(kSourceWidth / 2, kSourceWidth / 2, kGreySrgb, kGreySrgb, kGreySrgb, linear);
		break;
	}
	gs_enable_framebuffer_srgb(previous);
}

void register_pattern_source()
{
	obs_source_info info = {};
	info.id = "aeb_test_pattern";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	info.get_name = pattern_name;
	info.create = pattern_create;
	info.destroy = pattern_destroy;
	info.update = pattern_update;
	info.get_width = pattern_width;
	info.get_height = pattern_height;
	info.video_render = pattern_render;
	obs_register_source(&info);
}

obs_video_info make_video_info(bool hdr)
{
	obs_video_info ovi = {};
	ovi.graphics_module = "libobs-d3d11.dll";
	ovi.fps_num = 60;
	ovi.fps_den = 1;
	ovi.base_width = kCanvasWidth;
	ovi.base_height = kCanvasHeight;
	ovi.output_width = kCanvasWidth;
	ovi.output_height = kCanvasHeight;
	ovi.output_format = hdr ? VIDEO_FORMAT_P010 : VIDEO_FORMAT_NV12;
	ovi.colorspace = hdr ? VIDEO_CS_2100_PQ : VIDEO_CS_709;
	ovi.range = VIDEO_RANGE_PARTIAL;
	ovi.adapter = 0;
	ovi.gpu_conversion = true;
	ovi.scale_type = OBS_SCALE_BICUBIC;
	return ovi;
}

// --- Canvas capture --------------------------------------------------------------------------------------------

float half_to_float(uint16_t h)
{
	const uint32_t sign = h >> 15, exponent = (h >> 10) & 0x1Fu, mantissa = h & 0x3FFu;
	float value;
	if (exponent == 0)
		value = std::ldexp(static_cast<float>(mantissa), -24);
	else if (exponent == 31)
		value = mantissa ? NAN : INFINITY;
	else
		value = std::ldexp(static_cast<float>(mantissa | 0x400u), static_cast<int>(exponent) - 25);
	return sign ? -value : value;
}

// The scene as OBS composites it into the canvas (cleared to transparent): 8-bit sRGB in SDR, RGBA16F Rec. 709
// extended in HDR. Pixels are returned as linear-light, premultiplied RGBA.
struct Capture {
	bool hdr = false;
	uint32_t linesize = 0;
	std::vector<uint8_t> bytes;

	[[nodiscard]] bool valid() const { return !bytes.empty(); }

	[[nodiscard]] std::array<float, 4> at(uint32_t x, uint32_t y) const
	{
		const uint8_t *const row = bytes.data() + static_cast<size_t>(y) * linesize;
		if (hdr) {
			const auto *const px = reinterpret_cast<const uint16_t *>(row) + static_cast<size_t>(x) * 4;
			return {half_to_float(px[0]), half_to_float(px[1]), half_to_float(px[2]), half_to_float(px[3])};
		}
		const uint8_t *const px = row + static_cast<size_t>(x) * 4;
		return {srgb_to_linear(px[0] / 255.0f), srgb_to_linear(px[1] / 255.0f), srgb_to_linear(px[2] / 255.0f),
			px[3] / 255.0f};
	}
};

Capture capture(obs_source_t *scene_source, bool hdr)
{
	Capture result;
	result.hdr = hdr;
	const gs_color_format format = hdr ? GS_RGBA16F : GS_RGBA;
	const gs_color_space space = hdr ? GS_CS_709_EXTENDED : GS_CS_SRGB;

	obs_enter_graphics();
	gs_texrender_t *const texrender = gs_texrender_create(format, GS_ZS_NONE);
	gs_stagesurf_t *const stage = gs_stagesurface_create(kCanvasWidth, kCanvasHeight, format);
	if (texrender && stage && gs_texrender_begin_with_color_space(texrender, kCanvasWidth, kCanvasHeight, space)) {
		vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 1.0f, 0);
		gs_ortho(0.0f, static_cast<float>(kCanvasWidth), 0.0f, static_cast<float>(kCanvasHeight), -100.0f, 100.0f);
		gs_blend_state_push();
		gs_reset_blend_state();
		obs_source_video_render(scene_source);
		gs_blend_state_pop();
		gs_texrender_end(texrender);

		gs_stage_texture(stage, gs_texrender_get_texture(texrender));
		uint8_t *data = nullptr;
		uint32_t linesize = 0;
		if (gs_stagesurface_map(stage, &data, &linesize)) {
			result.linesize = linesize;
			result.bytes.assign(data, data + static_cast<size_t>(linesize) * kCanvasHeight);
			gs_stagesurface_unmap(stage);
		}
	}
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(texrender);
	obs_leave_graphics();
	return result;
}

// Optional artefact: with AEB_TEST_DUMP_DIR set, SDR captures are written there as 24-bit BMPs (composited over
// black, as a viewer would see the canvas) for visual inspection.
void dump(const Capture &frame, const char *name)
{
	char directory[MAX_PATH];
	const DWORD length = GetEnvironmentVariableA("AEB_TEST_DUMP_DIR", directory, MAX_PATH);
	if (!length || length >= MAX_PATH || !frame.valid() || frame.hdr)
		return;
	const std::filesystem::path path = std::filesystem::path(directory) / (std::string(name) + ".bmp");
	const uint32_t row_bytes = (kCanvasWidth * 3 + 3) & ~3u;
	std::vector<uint8_t> pixels(static_cast<size_t>(row_bytes) * kCanvasHeight);
	for (uint32_t y = 0; y < kCanvasHeight; ++y) {
		const uint8_t *const src = frame.bytes.data() + static_cast<size_t>(y) * frame.linesize;
		uint8_t *const dst = pixels.data() + static_cast<size_t>(kCanvasHeight - 1 - y) * row_bytes;
		for (uint32_t x = 0; x < kCanvasWidth; ++x) {
			// Stored values are sRGB-encoded premultiplied colour, i.e. already "over black".
			dst[x * 3 + 0] = src[x * 4 + 2];
			dst[x * 3 + 1] = src[x * 4 + 1];
			dst[x * 3 + 2] = src[x * 4 + 0];
		}
	}
	BITMAPFILEHEADER file = {};
	BITMAPINFOHEADER info = {};
	info.biSize = sizeof(info);
	info.biWidth = static_cast<LONG>(kCanvasWidth);
	info.biHeight = static_cast<LONG>(kCanvasHeight);
	info.biPlanes = 1;
	info.biBitCount = 24;
	info.biCompression = BI_RGB;
	info.biSizeImage = static_cast<DWORD>(pixels.size());
	file.bfType = 0x4D42;
	file.bfOffBits = sizeof(file) + sizeof(info);
	file.bfSize = file.bfOffBits + info.biSizeImage;
	std::ofstream out(path, std::ios::binary);
	out.write(reinterpret_cast<const char *>(&file), sizeof(file));
	out.write(reinterpret_cast<const char *>(&info), sizeof(info));
	out.write(reinterpret_cast<const char *>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
	if (out)
		std::printf("dumped %s\n", path.string().c_str());
}

void check_pixel(const Capture &frame, uint32_t x, uint32_t y, std::array<float, 4> expected, float tolerance,
		 const std::string &what)
{
	const std::array<float, 4> v = frame.at(x, y);
	bool ok = frame.valid();
	for (size_t i = 0; i < 4; ++i)
		ok = ok && std::isfinite(expected[i]) && std::isfinite(v[i]) &&
		     std::fabs(v[i] - expected[i]) <= tolerance * std::max(1.0f, std::fabs(expected[i]));
	check(ok, what + fmt(" (%.3f %.3f %.3f", v[0], v[1], v[2]) + fmt(" a=%.3f)", v[3]));
}

// --- Property helpers ------------------------------------------------------------------------------------------

struct PropertySnapshot {
	bool present = false;
	std::string description;
	obs_text_info_type info_type = OBS_TEXT_INFO_NORMAL;
};

PropertySnapshot read_text_property(obs_source_t *source, const char *name)
{
	PropertySnapshot snapshot;
	obs_properties_t *const props = obs_source_properties(source);
	if (obs_property_t *const p = props ? obs_properties_get(props, name) : nullptr) {
		snapshot.present = true;
		const char *const description = obs_property_description(p);
		snapshot.description = description ? description : "";
		snapshot.info_type = obs_property_text_info_type(p);
	}
	obs_properties_destroy(props);
	return snapshot;
}

void check_properties(obs_source_t *source, std::initializer_list<const char *> names, const char *label)
{
	obs_properties_t *const props = obs_source_properties(source);
	check(props != nullptr, std::string(label) + ": properties created");
	for (const char *name : names)
		check(props && obs_properties_get(props, name) != nullptr, std::string(label) + ": property '" + name + "'");
	obs_properties_destroy(props);
}

bool target_listed(obs_source_t *ambient, const char *uuid)
{
	obs_properties_t *const props = obs_source_properties(ambient);
	obs_property_t *const list = props ? obs_properties_get(props, "target_source") : nullptr;
	bool listed = false;
	for (size_t i = 0; list && i < obs_property_list_item_count(list); ++i) {
		const char *const value = obs_property_list_item_string(list, i);
		listed = listed || (value && std::strcmp(value, uuid) == 0);
	}
	obs_properties_destroy(props);
	return listed;
}

void set_double(obs_source_t *source, const char *key, double value)
{
	obs_data_t *const settings = obs_data_create();
	obs_data_set_double(settings, key, value);
	obs_source_update(source, settings);
	obs_data_release(settings);
}

void set_int(obs_source_t *source, const char *key, long long value)
{
	obs_data_t *const settings = obs_data_create();
	obs_data_set_int(settings, key, value);
	obs_source_update(source, settings);
	obs_data_release(settings);
}

// What OBS's properties view does when the user picks an entry in a list: store the value, run the property's
// modified callback, then update the source. Returns whether the callback asked for the view to refresh.
bool choose(obs_source_t *source, const char *key, const char *value)
{
	obs_properties_t *const props = obs_source_properties(source);
	obs_data_t *const settings = obs_source_get_settings(source);
	obs_data_set_string(settings, key, value);
	obs_property_t *const property = obs_properties_get(props, key);
	const bool refresh = property && obs_property_modified(property, settings);
	obs_source_update(source, nullptr);
	obs_data_release(settings);
	obs_properties_destroy(props);
	return refresh;
}

double setting_double(obs_source_t *source, const char *key)
{
	obs_data_t *const settings = obs_source_get_settings(source);
	const double value = obs_data_get_double(settings, key);
	obs_data_release(settings);
	return value;
}

long long setting_int(obs_source_t *source, const char *key)
{
	obs_data_t *const settings = obs_source_get_settings(source);
	const long long value = obs_data_get_int(settings, key);
	obs_data_release(settings);
	return value;
}

std::string setting_string(obs_source_t *source, const char *key)
{
	obs_data_t *const settings = obs_source_get_settings(source);
	std::string value = obs_data_get_string(settings, key);
	obs_data_release(settings);
	return value;
}

void set_pattern(obs_source_t *source, int pattern)
{
	obs_data_t *const settings = obs_data_create();
	obs_data_set_int(settings, "pattern", pattern);
	obs_source_update(source, settings);
	obs_data_release(settings);
}

// A filter's output color space for a consumer offering `consumer_space` (what libobs asks before drawing it).
gs_color_space color_space_on(obs_source_t *source, gs_color_space consumer_space)
{
	return obs_source_get_color_space(source, 1, &consumer_space);
}

void place(obs_sceneitem_t *item, float x, float y, uint32_t alignment, float rotation)
{
	vec2 pos;
	vec2_set(&pos, x, y);
	obs_sceneitem_set_alignment(item, alignment);
	obs_sceneitem_set_pos(item, &pos);
	obs_sceneitem_set_rot(item, rotation);
}

void set_crop(obs_sceneitem_t *item, int left, int top, int right, int bottom)
{
	obs_sceneitem_crop crop = {left, top, right, bottom};
	obs_sceneitem_set_crop(item, &crop);
}

// --- Scenario --------------------------------------------------------------------------------------------------

void run_scenario(bool effects_present)
{
	constexpr uint32_t kTopLeft = OBS_ALIGN_LEFT | OBS_ALIGN_TOP;
	constexpr uint32_t kMid = kCanvasHeight / 2;

	obs_scene_t *const scene = obs_scene_create("AEB test scene");
	obs_source_t *const scene_source = obs_scene_get_source(scene);
	obs_source_t *const game = obs_source_create("aeb_test_pattern", "Game", nullptr, nullptr);
	obs_sceneitem_t *const item = obs_scene_add(scene, game);
	place(item, 440.0f, 0.0f, kTopLeft, 0.0f); // 16:9 centered on the 21:9 canvas
	obs_set_output_source(0, scene_source);

	obs_source_t *const itm = obs_source_create(kItmId, "SDR to HDR", nullptr, nullptr);
	check(itm != nullptr, "SDR->HDR filter created");
	obs_source_filter_add(game, itm);

	obs_source_t *const ambient = obs_source_create(kAmbientId, "Ambient Edge Blur", nullptr, nullptr);
	check(ambient != nullptr, "ambient filter created");
	obs_source_filter_add(scene_source, ambient); // no target configured: filter_add must pick one
	{
		obs_data_t *const settings = obs_source_get_settings(ambient);
		check(std::strcmp(obs_data_get_string(settings, "target_source"), obs_source_get_uuid(game)) == 0,
		      "filter_add auto-selected the only video item as target");
		obs_data_release(settings);
	}
	wait_ms(400);

	// --- Properties and status -------------------------------------------------------------------------------
	check_properties(ambient,
			 {"status", "target_source", "preset", "edge_style", "stretch_source", "seam_blend", "blur_radius",
			  "blur_spread", "edge_feathering", "glow_brightness", "measure_gpu_time", "gpu_stats", "refresh"},
			 "ambient");
	check(target_listed(ambient, obs_source_get_uuid(game)), "ambient: target list contains the game source");
	check_properties(itm, {"status", "display_preset", "peak_brightness_nits", "paper_white_nits", "white_level_hint"},
			 "SDR->HDR");

	// --- Presets: picking a list entry fills in the settings and resets the list ---------------------------------
	check(choose(ambient, "preset", "ambient"), "Preset: choosing a look asks the view to refresh");
	check(setting_int(ambient, "edge_style") == 0 && setting_double(ambient, "blur_radius") == 320.0 &&
		      setting_double(ambient, "blur_spread") == 1024.0 && setting_double(ambient, "edge_feathering") == 32.0 &&
		      setting_double(ambient, "glow_brightness") == 100.0,
	      "Preset: Ambient glow fills in its settings");
	check(setting_string(ambient, "preset").empty(), "Preset: the list resets after use");
	check(setting_string(ambient, "target_source") == obs_source_get_uuid(game), "Preset: the target is kept");
	check(choose(ambient, "preset", "seamless"), "Preset: Seamless applies");
	check(setting_int(ambient, "edge_style") == 1 && setting_double(ambient, "stretch_source") == 11.0 &&
		      setting_double(ambient, "seam_blend") == 50.0 && setting_double(ambient, "blur_radius") == 53.0 &&
		      setting_double(ambient, "blur_spread") == 1632.0 && setting_double(ambient, "edge_feathering") == 87.0 &&
		      setting_double(ambient, "glow_brightness") == 100.0,
	      "Preset: Seamless is the defaults with Seam Blend 50%");
	check(choose(ambient, "preset", "screenx"), "Preset: ScreenX-style applies");
	check(setting_int(ambient, "edge_style") == 1 && setting_double(ambient, "stretch_source") == 11.0 &&
		      setting_double(ambient, "seam_blend") == 0.0 && setting_double(ambient, "blur_radius") == 53.0 &&
		      setting_double(ambient, "blur_spread") == 1632.0 && setting_double(ambient, "edge_feathering") == 87.0 &&
		      setting_double(ambient, "glow_brightness") == 100.0,
	      "Preset: ScreenX-style restores the defaults");
	{
		obs_properties_t *const props = obs_source_properties(itm);
		obs_property_t *const display = obs_properties_get(props, "display_preset");
		const size_t entries = display ? obs_property_list_item_count(display) : 0;
		check(entries >= 6, "Display: the list offers the display types (" + std::to_string(entries) + " entries)");
		for (size_t i = 1; i < entries; ++i)
			std::printf("  display entry: %s -> %s\n", obs_property_list_item_name(display, i),
				    obs_property_list_item_string(display, i));
		obs_properties_destroy(props);
	}
	check(choose(itm, "display_preset", "nits:600"), "Display: choosing a display asks the view to refresh");
	check(setting_double(itm, "peak_brightness_nits") == 600.0 && setting_double(itm, "paper_white_nits") == 300.0,
	      "Display: sets Peak Brightness and leaves Paper White alone");
	check(setting_string(itm, "display_preset").empty(), "Display: the list resets after use");
	check(!choose(itm, "display_preset", "nits:abc") || setting_double(itm, "peak_brightness_nits") == 600.0,
	      "Display: a malformed value changes nothing");
	set_double(itm, "peak_brightness_nits", 1000.0);
	const PropertySnapshot status = read_text_property(ambient, "status");
	std::printf("ambient status: %s\n", status.description.c_str());
	check(status.info_type == (effects_present ? OBS_TEXT_INFO_NORMAL : OBS_TEXT_INFO_ERROR),
	      effects_present ? "ambient: active on the target" : "ambient: reports the missing shader");
	check(color_space_on(itm, GS_CS_SRGB) == GS_CS_SRGB, "SDR output: SDR->HDR filter passes through");

	if (effects_present) {
		// --- SDR pixels: split pattern, default settings (Stretch 11%, radius 53, spread 1632, feather 87) ------
		const float spread_t = 440.0f / 1632.0f;
		const float reach440 = 1.0f - spread_t * spread_t * (3.0f - 2.0f * spread_t); // 1 - smoothstep(0, 1632, 440)
		Capture frame = capture(scene_source, false);
		check(frame.valid(), "SDR canvas captured");
		check_pixel(frame, 1080, kMid, {1, 0, 0, 1}, 0.02f, "sharp content inside the target is untouched");
		check_pixel(frame, 430, kMid, {1, 0, 0, 1}, 0.03f, "left bar carries the left edge's colour (red)");
		check_pixel(frame, 3010, kMid, {0, 0, 1, 1}, 0.03f, "right bar carries the right edge's colour (blue)");
		check_pixel(frame, 0, kMid, {reach440, 0, 0, reach440}, 0.03f, "Blur Spread fades the ambient with distance");
		check_pixel(frame, 0, 0, {reach440, 0, 0, reach440}, 0.03f, "canvas corner follows the same falloff");

		// Tracking: flush left, the right bar widens and still carries blue. (libobs reuses a filter's input
		// texture within a frame, so let a frame render with the new state before capturing.)
		place(item, 0.0f, 0.0f, kTopLeft, 0.0f);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 10, kMid, {1, 0, 0, 1}, 0.02f, "moved target: content follows the move");
		check_pixel(frame, 2600, kMid, {0, 0, 1, 1}, 0.03f, "moved target: ambient follows the new right edge");

		// Rotation by 180 degrees about the centre swaps the sides.
		place(item, kCanvasWidth / 2.0f, kMid, OBS_ALIGN_CENTER, 180.0f);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 430, kMid, {0, 0, 1, 1}, 0.03f, "rotated target: left bar now blue");
		check_pixel(frame, 3010, kMid, {1, 0, 0, 1}, 0.03f, "rotated target: right bar now red");

		// Crop to the blue half: the ambient extends from the cropped edge.
		place(item, kCanvasWidth / 2.0f, kMid, OBS_ALIGN_CENTER, 0.0f);
		set_crop(item, 1280, 0, 0, 0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 1500, kMid, {0, 0, 1, 1}, 0.02f, "cropped target: visible content is the blue half");
		check_pixel(frame, 1000, kMid, {0, 0, 1, 1}, 0.05f, "cropped target: ambient extends the cropped edge");
		set_crop(item, 0, 0, 0, 0);
		place(item, 440.0f, 0.0f, kTopLeft, 0.0f);

		// Blur Spread 0: no ambient outside the target.
		set_double(ambient, "blur_spread", 0.0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 430, kMid, {0, 0, 0, 0}, 0.01f, "Blur Spread 0 leaves the empty canvas transparent");
		set_double(ambient, "blur_spread", 1632.0);

		// Glow Brightness scales the ambient (premultiplied), and only the ambient.
		set_double(ambient, "glow_brightness", 50.0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 430, kMid, {0.5f, 0, 0, 0.5f}, 0.03f, "Glow Brightness 50%: the ambient is half as bright");
		check_pixel(frame, 1080, kMid, {1, 0, 0, 1}, 0.02f, "Glow Brightness leaves the picture untouched");
		set_double(ambient, "glow_brightness", 100.0);

		// --- Edge Style: which part of the picture lands where in the left bar (small blur keeps it legible) ------
		set_pattern(game, kBands);
		set_int(ambient, "edge_style", 0); // Mirror
		set_double(ambient, "blur_radius", 8.0);
		set_double(ambient, "blur_spread", 8192.0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 420, kMid, {0, 1, 0, 1}, 0.05f, "Mirror: beside the edge the bar reflects the outer (green) strip");
		check_pixel(frame, 200, kMid, {1, 0, 0, 1}, 0.05f, "Mirror: further out it reflects the red band");
		set_int(ambient, "edge_style", 1); // Stretch
		set_double(ambient, "stretch_source", 300.0 / 2560.0 * 100.0);
		settle();
		frame = capture(scene_source, false);
		dump(frame, "edge-style-stretch");
		check_pixel(frame, 420, kMid, {1, 0, 0, 1}, 0.05f, "Stretch: beside the edge the bar shows the strip's inner end (red)");
		check_pixel(frame, 30, kMid, {0, 1, 0, 1}, 0.05f, "Stretch: the canvas border shows the outermost pixels (green)");
		check_pixel(frame, 1080, kMid, {0, 0, 0, 1}, 0.02f, "Stretch: the picture itself is untouched");
		set_double(ambient, "seam_blend", 50.0);
		settle();
		frame = capture(scene_source, false);
		dump(frame, "edge-style-seam-blend");
		// Beside the edge the bar continues the mean of the picture's outer 5%: 128 px, 100 of them green, 28 red.
		const float red_share = 28.0f / 128.0f;
		check_pixel(frame, 420, kMid, {red_share, 1.0f - red_share, 0, 1}, 0.04f,
			    "Seam Blend: beside the edge the bar continues the edge's mean colour");
		check_pixel(frame, 220, kMid, {1, 0, 0, 1}, 0.05f, "Seam Blend 50%: halfway out the stretched strip has taken over (red)");
		check_pixel(frame, 30, kMid, {0, 1, 0, 1}, 0.05f, "Seam Blend: the canvas border still shows the outermost pixels");
		check_pixel(frame, 1080, kMid, {0, 0, 0, 1}, 0.02f, "Seam Blend: the picture itself is untouched");
		set_double(ambient, "seam_blend", 0.0);
		set_double(ambient, "stretch_source", 0.0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 200, kMid, {0, 1, 0, 1}, 0.05f, "Stretch 0%: the outermost pixels fill the whole bar");
		set_double(ambient, "stretch_source", 11.0); // back to the defaults (Stretch is the default style)
		set_double(ambient, "blur_radius", 53.0);
		set_double(ambient, "blur_spread", 1632.0);

		// --- Edge Feathering: white stripe along the left edge, mirrored and widely blurred into a faint glow -------
		set_pattern(game, kEdgeStripe);
		set_int(ambient, "edge_style", 0);
		set_double(ambient, "blur_radius", 320.0);
		set_double(ambient, "edge_feathering", 0.0);
		settle();
		frame = capture(scene_source, false);
		check_pixel(frame, 441, kMid, {1, 1, 1, 1}, 0.02f, "feather 0: the sharp edge is untouched");
		set_double(ambient, "edge_feathering", 64.0);
		settle();
		frame = capture(scene_source, false);
		const std::array<float, 4> feathered = frame.at(441, kMid);
		check(feathered[0] > 0.01f && feathered[0] < 0.3f && feathered[3] > 0.99f,
		      "feather 64: the edge pixel dissolves into the blur" + fmt(" (%.3f)", feathered[0]));
		check_pixel(frame, 1720, kMid, {0, 0, 0, 1}, 0.01f, "feather 64: the interior stays sharp");
		set_double(ambient, "edge_feathering", 87.0);
		set_int(ambient, "edge_style", 1);
		set_double(ambient, "blur_radius", 53.0);

		// Full-height layout: the top edge lies on the canvas border, so it is not feathered and the top row of
		// the picture (HUD) stays exactly as sharp as the rest. (Frames are dumped when AEB_TEST_DUMP_DIR is set.)
		set_pattern(game, kShowcase);
		settle();
		frame = capture(scene_source, false);
		dump(frame, "showcase-default");
		check_pixel(frame, 1180, 1, {srgb_to_linear(0.30f), srgb_to_linear(0.80f), srgb_to_linear(0.35f), 1}, 0.02f,
			    "edge on the canvas border is not feathered (top row stays sharp)");
		place(item, 620.0f, 140.0f, kTopLeft, 0.0f);
		vec2 smaller;
		vec2_set(&smaller, 0.75f, 0.75f);
		obs_sceneitem_set_scale(item, &smaller);
		settle();
		dump(capture(scene_source, false), "showcase-moved-scaled");
		vec2 unit_scale;
		vec2_set(&unit_scale, 1.0f, 1.0f);
		obs_sceneitem_set_scale(item, &unit_scale);
		place(item, 440.0f, 0.0f, kTopLeft, 0.0f);
	}

	// --- Lifecycle: extreme values, crop-to-bounds, hidden / removed target, while rendering ------------------
	{
		obs_data_t *const settings = obs_data_create();
		obs_data_set_double(settings, "blur_radius", 1024.0);
		obs_data_set_double(settings, "blur_spread", 8192.0);
		obs_data_set_double(settings, "edge_feathering", 512.0);
		obs_data_set_int(settings, "edge_style", 1); // exercise the Stretch mapping under rotation and flips
		obs_data_set_double(settings, "stretch_source", 50.0);
		obs_data_set_double(settings, "seam_blend", 100.0);
		obs_data_set_double(settings, "glow_brightness", 0.0);
		obs_source_update(ambient, settings);
		obs_data_release(settings);
	}
	for (int step = 0; step < 30; ++step) {
		vec2 scale;
		vec2_set(&scale, 0.5f + 0.02f * static_cast<float>(step), (step % 7 == 0) ? -0.75f : 0.75f);
		place(item, 200.0f + 25.0f * static_cast<float>(step), 30.0f * static_cast<float>(step % 5), kTopLeft,
		      9.0f * static_cast<float>(step));
		obs_sceneitem_set_scale(item, &scale);
		wait_ms(17);
	}
	set_double(ambient, "blur_radius", 0.0);
	place(item, 440.0f, 0.0f, kTopLeft, 0.0f);
	vec2 unit;
	vec2_set(&unit, 1.0f, 1.0f);
	obs_sceneitem_set_scale(item, &unit);
	vec2 bounds;
	vec2_set(&bounds, 1440.0f, 1440.0f);
	obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_OUTER);
	obs_sceneitem_set_bounds(item, &bounds);
	obs_sceneitem_set_bounds_crop(item, true);
	wait_ms(150);
	set_crop(item, 2000, 0, 2000, 0); // nothing visible
	wait_ms(100);
	set_crop(item, 0, 0, 0, 0);
	obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_NONE);
	set_double(ambient, "blur_radius", 53.0); // back to the defaults
	set_double(ambient, "blur_spread", 1632.0);
	set_double(ambient, "edge_feathering", 87.0);
	set_int(ambient, "edge_style", 1);
	set_double(ambient, "stretch_source", 11.0);
	set_double(ambient, "seam_blend", 0.0);
	set_double(ambient, "glow_brightness", 100.0);

	obs_sceneitem_set_visible(item, false);
	wait_ms(100);
	if (effects_present)
		check(read_text_property(ambient, "status").info_type == OBS_TEXT_INFO_WARNING,
		      "ambient: reports the hidden target");
	obs_sceneitem_set_visible(item, true);

	// --- HDR output (Rec. 2100 PQ) -----------------------------------------------------------------------------
	obs_video_info hdr = make_video_info(true);
	check(obs_reset_video(&hdr) == OBS_VIDEO_SUCCESS, "obs_reset_video (Rec. 2100 PQ, P010)");
	set_pattern(game, kWhiteGrey);
	settle();
	check(color_space_on(itm, GS_CS_709_EXTENDED) == (effects_present ? GS_CS_709_EXTENDED : GS_CS_SRGB),
	      "HDR output: SDR->HDR filter outputs Rec. 709 extended to an HDR consumer");
	check(color_space_on(itm, GS_CS_SRGB) == GS_CS_SRGB,
	      "HDR output: SDR->HDR filter passes through to an SDR consumer");

	if (effects_present) {
		const float white_level = obs_get_video_sdr_white_level();
		check(white_level == 300.0f, fmt("OBS SDR white level is the frontend default (%.0f nits)", white_level));

		Capture frame = capture(scene_source, true);
		check(frame.valid(), "HDR canvas captured");
		const float white = 1000.0f / white_level, grey = 0.18f * 300.0f / white_level;
		check_pixel(frame, 1080, kMid, {white, white, white, 1}, 0.02f, "SDR white expands to Peak (1000 nits)");
		check_pixel(frame, 2360, kMid, {grey, grey, grey, 1}, 0.02f, "18 % grey stays at Paper White scale (54 nits)");
		check(read_text_property(itm, "white_level_hint").info_type == OBS_TEXT_INFO_NORMAL,
		      "default Paper White matches OBS's default SDR White Level (no warning)");
		const std::array<float, 4> glow = frame.at(430, kMid);
		check(glow[0] > 2.5f && glow[3] > 0.95f,
		      "ambient keeps HDR highlights (not crushed to SDR)" + fmt(" (%.3f)", glow[0]));

		set_double(itm, "peak_brightness_nits", 4000.0);
		set_double(itm, "paper_white_nits", 80.0);
		settle();
		frame = capture(scene_source, true);
		check_pixel(frame, 1080, kMid, {4000.0f / white_level, 4000.0f / white_level, 4000.0f / white_level, 1},
			    0.02f, "Peak 4000: SDR white expands to 4000 nits");
		check_pixel(frame, 2360, kMid, {0.18f * 80.0f / white_level, 0.18f * 80.0f / white_level,
						0.18f * 80.0f / white_level, 1},
			    0.03f, "Paper White 80: mid-tones follow it");
		set_double(itm, "peak_brightness_nits", 1000.0);
		set_double(itm, "paper_white_nits", 300.0);

		// A cropped item is drawn through an SDR intermediate texture: no expansion, a warning, and an ambient
		// that matches what the scene shows.
		set_crop(item, 0, 0, 1, 0);
		settle();
		frame = capture(scene_source, true);
		check_pixel(frame, 1080, kMid, {1, 1, 1, 1}, 0.02f, "cropped item: SDR white stays at the SDR white level");
		const std::array<float, 4> sdr_glow = frame.at(430, kMid);
		check(sdr_glow[0] > 0.9f && sdr_glow[0] < 1.1f, "cropped item: ambient matches the SDR content");
		check(read_text_property(itm, "status").info_type == OBS_TEXT_INFO_WARNING,
		      "cropped item: SDR->HDR filter warns about the SDR intermediate");
		set_crop(item, 0, 0, 0, 0);

		// --- GPU time on this machine (HDR pipeline, the Seamless preset: the defaults plus the Seam Blend work) ----
		obs_data_t *const measure = obs_data_create();
		obs_data_set_bool(measure, "measure_gpu_time", true);
		obs_data_set_double(measure, "seam_blend", 50.0);
		obs_source_update(ambient, measure);
		obs_data_release(measure);
		std::printf("measuring GPU time for 11 s...\n");
		wait_ms(11000);
		double avg_ms = -1.0, max_ms = -1.0;
		{
			std::lock_guard<std::mutex> lock(g_log_mutex);
			for (const std::string &report : g_gpu_reports) {
				// "...GPU time <avg> ms average, <max> ms max over <n> frames..."
				const char *const at = std::strstr(report.c_str(), "GPU time ");
				const char *const max_at = at ? std::strstr(at, "average, ") : nullptr;
				if (!at || !max_at)
					continue;
				avg_ms = std::strtod(at + std::strlen("GPU time "), nullptr);
				max_ms = std::strtod(max_at + std::strlen("average, "), nullptr);
				break;
			}
		}
		check(avg_ms >= 0.0, "GPU timing reported");
		check(avg_ms >= 0.0 && avg_ms < 1.0,
		      fmt("filter GPU time under 1 ms (average %.3f ms, max %.3f ms)", avg_ms, max_ms));
	}

	// Remove the target while rendering.
	obs_sceneitem_remove(item);
	wait_ms(150);
	if (effects_present)
		check(read_text_property(ambient, "status").info_type == OBS_TEXT_INFO_WARNING,
		      "ambient: reports the removed target");

	obs_video_info sdr = make_video_info(false);
	check(obs_reset_video(&sdr) == OBS_VIDEO_SUCCESS, "obs_reset_video (back to SDR)");
	wait_ms(100);

	// Tear down the way the OBS frontend deletes sources: obs_source_remove() unregisters a scene from its canvas
	// (OBS 31+); releasing the last reference alone leaves that registration allocated.
	obs_set_output_source(0, nullptr);
	obs_source_filter_remove(scene_source, ambient);
	obs_source_release(ambient);
	obs_source_filter_remove(game, itm);
	obs_source_release(itm);
	obs_source_remove(game);
	obs_source_release(game);
	obs_source_remove(scene_source);
	obs_scene_release(scene);
}

} // namespace

int main(int argc, char **argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0); // keep test output and libobs log lines in order
	if (argc != 4) {
		std::fprintf(stderr, "usage: %s <plugin.dll> <plugin data dir> <OBS bin/64bit dir>\n", argv[0]);
		return 2;
	}
	const std::filesystem::path data_dir = argv[2];
	const std::filesystem::path obs_bin = std::filesystem::absolute(argv[3]);
	const bool effects_present = std::filesystem::exists(data_dir / "effects" / "ambient-edge-blur.effect") &&
				     std::filesystem::exists(data_dir / "effects" / "sdr-to-hdr.effect");
	std::printf("effects present: %d\n", static_cast<int>(effects_present));
	base_set_log_handler(&log_handler, nullptr);

	// libobs loads its graphics backend by bare name with LOAD_LIBRARY_SEARCH_DEFAULT_DIRS, which only covers the
	// application directory, System32 and AddDllDirectory() entries. obs64.exe lives in the OBS bin directory; this
	// host does not, so register that directory the same way.
	if (!AddDllDirectory(obs_bin.c_str())) {
		std::fprintf(stderr, "AddDllDirectory(%s) failed: %lu\n", obs_bin.string().c_str(), GetLastError());
		return 1;
	}

	if (!obs_startup("en-US", nullptr, nullptr)) {
		std::fprintf(stderr, "obs_startup failed\n");
		return 1;
	}
	// libobs has no default for these; the OBS frontend always sets them from Settings > Advanced > Video.
	obs_set_video_levels(300.0f, 1000.0f);

	obs_video_info ovi = make_video_info(false);
	const int video = obs_reset_video(&ovi);
	check(video == OBS_VIDEO_SUCCESS, "obs_reset_video (SDR, Direct3D 11)");
	if (video == OBS_VIDEO_SUCCESS) {
		register_pattern_source();

#if LIBOBS_API_MAJOR_VER >= 33
		// Discover the plugin exactly as the OBS 33 frontend does (frontend/plugin-manager/
		// PluginModuleLoader_Windows.cpp): a modern plugin root scanned as "<root>/%module%" with data in
		// "<root>/%module%/data". This proves the build's layout is found, loaded and not treated as legacy.
		const std::filesystem::path root = std::filesystem::path(argv[1]).parent_path().parent_path();
		const std::string binary_pattern = (root / "%module%").generic_string();
		const std::string data_pattern = (root / "%module%" / "data").generic_string();
		obs_runtime_module_info discovery = {};
		discovery.path_info.binary = binary_pattern.c_str();
		discovery.path_info.data = data_pattern.c_str();
		discovery.type = OBS_MODULE_TYPE_PLUGIN;
		discovery.name = nullptr;
		obs_module_failure_info failures = {};
		obs_load_plugins(&discovery, &failures);
		check(failures.count == 0, "OBS 33 plugin discovery reported no failures");
		obs_module_failure_info_free(&failures);

		obs_module_t *const module = obs_get_module("ambient-edge-blur");
		check(module != nullptr, "plugin discovered in the modern plugin layout");
		check(module && !obs_is_legacy_module(module), "plugin classified as modern, not legacy");
		const char *const version = module ? obs_get_module_version(module) : nullptr;
		check(version && std::strcmp(version, AEB_EXPECTED_VERSION) == 0,
		      std::string("manifest.json read by libobs (version ") + (version ? version : "none") + ")");
#else
		obs_module_t *module = nullptr;
		check(obs_open_module(&module, argv[1], argv[2]) == MODULE_SUCCESS, "plugin DLL opened");
		check(module && obs_init_module(module), "obs_module_load succeeded");
#endif
		check(obs_source_get_display_name(kAmbientId) != nullptr, "ambient filter type registered");
		check(obs_source_get_display_name(kItmId) != nullptr, "SDR->HDR filter type registered");

		if (g_failures == 0)
			run_scenario(effects_present);
	}

	obs_shutdown();
	const long outstanding = bnum_allocs();
	check(outstanding == 0, "no libobs allocations outstanding after shutdown (" + std::to_string(outstanding) + ")");

	// Without the shaders, the "effect not found" messages are expected; nothing else may be logged as an error.
	size_t unexpected = 0;
	for (const std::string &message : g_errors) {
		if (!effects_present && message.find("was not found in the plugin data directory") != std::string::npos)
			continue;
		std::printf("unexpected error: %s\n", message.c_str());
		++unexpected;
	}
	check(unexpected == 0, "no unexpected errors logged");

	std::printf("%s (%d failure%s)\n", g_failures == 0 ? "PASSED" : "FAILED", g_failures, g_failures == 1 ? "" : "s");
	return g_failures == 0 ? 0 : 1;
}
