// SPDX-License-Identifier: GPL-2.0-or-later
// aeb-preview: renders a picture through Ambient Edge Blur with a real, headless libobs (Direct3D 11, no frontend),
// for tuning looks and making documentation images. Not a test; it reuses the integration test's way of booting the
// installed OBS.
//
// Usage: aeb-preview <plugin.dll> <plugin data dir> <OBS bin/64bit dir> <input image> <output.bmp> [setting=value ...]
//   The input (for example a 2560x1440 game frame) is fitted to the canvas height and centred, as OBS's
//   "Fit to screen" does. Settings: canvas=WxH (default 3440x1440), preset=<id> (applied through the Preset list, as
//   OBS's settings window does), and any Ambient Edge Blur setting, e.g. blur_radius=53 edge_style=1.
//   Run it from the OBS bin directory, where libobs resolves its own data as ../../data/libobs.
#include <windows.h>

#include <obs.h>
#include <obs-module.h>
#include <graphics/image-file.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <util/base.h>

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char *kAmbientId = "ambient_edge_blur_filter";
constexpr const char *kImageId = "aeb_preview_image";

void log_handler(int level, const char *format, va_list args, void *)
{
	if (level > LOG_WARNING)
		return; // errors and warnings only
	char message[4096];
	std::vsnprintf(message, sizeof(message), format, args);
	std::fprintf(stderr, "libobs: %s\n", message);
}

// --- An image source that draws like OBS's own Image source -------------------------------------------------------

// OBS 33 replaced gs_image_file with gs_image_file_ex.
#if LIBOBS_API_MAJOR_VER >= 33
using ImageFile = gs_image_file_ex_t;
void image_file_init(ImageFile *image, const char *file)
{
	gs_image_file_ex_init(image, file, GS_IMAGE_ALPHA_PREMULTIPLY_SRGB);
}
void image_file_init_texture(ImageFile *image)
{
	gs_image_file_ex_init_texture(image);
}
void image_file_free(ImageFile *image)
{
	gs_image_file_ex_free(image);
}
#else
using ImageFile = gs_image_file_t;
void image_file_init(ImageFile *image, const char *file)
{
	gs_image_file_init(image, file);
}
void image_file_init_texture(ImageFile *image)
{
	gs_image_file_init_texture(image);
}
void image_file_free(ImageFile *image)
{
	gs_image_file_free(image);
}
#endif

struct ImageSource {
	ImageFile image = {};
};

const char *image_name(void *)
{
	return "AEB preview image";
}

void *image_create(obs_data_t *settings, obs_source_t *)
{
	auto *const data = new ImageSource;
	image_file_init(&data->image, obs_data_get_string(settings, "file"));
	obs_enter_graphics();
	image_file_init_texture(&data->image);
	obs_leave_graphics();
	return data;
}

void image_destroy(void *data)
{
	auto *const source = static_cast<ImageSource *>(data);
	obs_enter_graphics();
	image_file_free(&source->image);
	obs_leave_graphics();
	delete source;
}

uint32_t image_width(void *data)
{
	return static_cast<ImageSource *>(data)->image.cx;
}

uint32_t image_height(void *data)
{
	return static_cast<ImageSource *>(data)->image.cy;
}

void image_render(void *data, gs_effect_t *effect)
{
	const ImageFile &image = static_cast<ImageSource *>(data)->image;
	if (!image.texture)
		return;
	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), image.texture);
	gs_draw_sprite(image.texture, 0, image.cx, image.cy);
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previous);
}

void register_image_source()
{
	obs_source_info info = {};
	info.id = kImageId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	info.get_name = image_name;
	info.create = image_create;
	info.destroy = image_destroy;
	info.get_width = image_width;
	info.get_height = image_height;
	info.video_render = image_render;
	obs_register_source(&info);
}

// --- Rendering and saving -------------------------------------------------------------------------------------------

// The scene composited into an 8-bit sRGB canvas cleared to transparent black, written as a 24-bit BMP.
bool render_to_bmp(obs_source_t *scene_source, uint32_t width, uint32_t height, const std::filesystem::path &path)
{
	std::vector<uint8_t> rgba;
	uint32_t linesize = 0;
	obs_enter_graphics();
	gs_texrender_t *const texrender = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_stagesurf_t *const stage = gs_stagesurface_create(width, height, GS_RGBA);
	if (texrender && stage && gs_texrender_begin_with_color_space(texrender, width, height, GS_CS_SRGB)) {
		vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 1.0f, 0);
		gs_ortho(0.0f, static_cast<float>(width), 0.0f, static_cast<float>(height), -100.0f, 100.0f);
		gs_blend_state_push();
		gs_reset_blend_state();
		obs_source_video_render(scene_source);
		gs_blend_state_pop();
		gs_texrender_end(texrender);
		gs_stage_texture(stage, gs_texrender_get_texture(texrender));
		uint8_t *data = nullptr;
		if (gs_stagesurface_map(stage, &data, &linesize)) {
			rgba.assign(data, data + static_cast<size_t>(linesize) * height);
			gs_stagesurface_unmap(stage);
		}
	}
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(texrender);
	obs_leave_graphics();
	if (rgba.empty())
		return false;

	const uint32_t row_bytes = (width * 3 + 3) & ~3u;
	std::vector<uint8_t> pixels(static_cast<size_t>(row_bytes) * height);
	for (uint32_t y = 0; y < height; ++y) {
		const uint8_t *const src = rgba.data() + static_cast<size_t>(y) * linesize;
		uint8_t *const dst = pixels.data() + static_cast<size_t>(height - 1 - y) * row_bytes;
		for (uint32_t x = 0; x < width; ++x) { // premultiplied, so already "over black"
			dst[x * 3 + 0] = src[x * 4 + 2];
			dst[x * 3 + 1] = src[x * 4 + 1];
			dst[x * 3 + 2] = src[x * 4 + 0];
		}
	}
	BITMAPFILEHEADER file = {};
	BITMAPINFOHEADER info = {};
	info.biSize = sizeof(info);
	info.biWidth = static_cast<LONG>(width);
	info.biHeight = static_cast<LONG>(height);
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
	return static_cast<bool>(out);
}

// Picks a Preset list entry the way OBS's properties view does: store it, run the modified callback, update.
void choose_preset(obs_source_t *filter, const char *id)
{
	obs_properties_t *const props = obs_source_properties(filter);
	obs_data_t *const settings = obs_source_get_settings(filter);
	obs_data_set_string(settings, "preset", id);
	if (obs_property_t *const preset = obs_properties_get(props, "preset"))
		obs_property_modified(preset, settings);
	obs_source_update(filter, nullptr);
	obs_data_release(settings);
	obs_properties_destroy(props);
}

int run(int argc, char **argv)
{
	const std::filesystem::path input = std::filesystem::absolute(argv[4]);
	const std::filesystem::path output = std::filesystem::absolute(argv[5]);
	uint32_t canvas_w = 3440, canvas_h = 1440;
	std::string preset;
	obs_data_t *const settings = obs_data_create();
	for (int i = 6; i < argc; ++i) {
		const std::string arg = argv[i];
		const size_t eq = arg.find('=');
		if (eq == std::string::npos) {
			std::fprintf(stderr, "ignoring '%s' (expected setting=value)\n", arg.c_str());
			continue;
		}
		const std::string key = arg.substr(0, eq), value = arg.substr(eq + 1);
		if (key == "canvas") { // WxH
			char *rest = nullptr;
			canvas_w = static_cast<uint32_t>(std::strtoul(value.c_str(), &rest, 10));
			canvas_h = (rest && *rest == 'x') ? static_cast<uint32_t>(std::strtoul(rest + 1, nullptr, 10)) : 0;
			if (!canvas_w || !canvas_h) {
				std::fprintf(stderr, "bad canvas size '%s'\n", value.c_str());
				obs_data_release(settings);
				return 2;
			}
		} else if (key == "preset")
			preset = value;
		else if (key == "edge_style")
			obs_data_set_int(settings, key.c_str(), std::atoll(value.c_str()));
		else
			obs_data_set_double(settings, key.c_str(), std::atof(value.c_str()));
	}

	obs_video_info ovi = {};
	ovi.graphics_module = "libobs-d3d11.dll";
	ovi.fps_num = 60;
	ovi.fps_den = 1;
	ovi.base_width = ovi.output_width = canvas_w;
	ovi.base_height = ovi.output_height = canvas_h;
	ovi.output_format = VIDEO_FORMAT_NV12;
	ovi.colorspace = VIDEO_CS_709;
	ovi.range = VIDEO_RANGE_PARTIAL;
	ovi.gpu_conversion = true;
	ovi.scale_type = OBS_SCALE_BICUBIC;
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
		std::fprintf(stderr, "obs_reset_video failed\n");
		obs_data_release(settings);
		return 1;
	}
	register_image_source();
	obs_module_t *module = nullptr;
	if (obs_open_module(&module, argv[1], argv[2]) != MODULE_SUCCESS || !obs_init_module(module)) {
		std::fprintf(stderr, "could not load the plugin\n");
		obs_data_release(settings);
		return 1;
	}

	obs_scene_t *const scene = obs_scene_create("AEB preview");
	obs_source_t *const scene_source = obs_scene_get_source(scene);
	obs_data_t *const image_settings = obs_data_create();
	obs_data_set_string(image_settings, "file", input.string().c_str());
	obs_source_t *const image = obs_source_create(kImageId, "Game", image_settings, nullptr);
	obs_data_release(image_settings);
	if (!obs_source_get_width(image)) {
		std::fprintf(stderr, "could not load %s\n", input.string().c_str());
	}
	obs_sceneitem_t *const item = obs_scene_add(scene, image);
	vec2 bounds;
	vec2_set(&bounds, static_cast<float>(canvas_w), static_cast<float>(canvas_h));
	obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_INNER); // what Transform > Fit to screen sets
	obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
	obs_sceneitem_set_bounds(item, &bounds);

	obs_source_t *const ambient = obs_source_create(kAmbientId, "Ambient Edge Blur", settings, nullptr);
	obs_data_release(settings);
	obs_source_filter_add(scene_source, ambient); // picks the image as its target
	if (!preset.empty())
		choose_preset(ambient, preset.c_str());
	obs_set_output_source(0, scene_source);
	std::this_thread::sleep_for(std::chrono::milliseconds(500)); // let the deferred settings update land

	const bool saved = render_to_bmp(scene_source, canvas_w, canvas_h, output);
	std::printf("%s %s\n", saved ? "saved" : "FAILED to save", output.string().c_str());

	obs_set_output_source(0, nullptr);
	obs_source_filter_remove(scene_source, ambient);
	obs_source_release(ambient);
	obs_source_release(image);
	obs_source_remove(scene_source);
	obs_scene_release(scene);
	return saved ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 6) {
		std::fprintf(stderr,
			     "usage: %s <plugin.dll> <plugin data dir> <OBS bin/64bit dir> <input image> <output.bmp> "
			     "[setting=value ...]\n",
			     argv[0]);
		return 2;
	}
	base_set_log_handler(&log_handler, nullptr);
	const std::filesystem::path obs_bin = std::filesystem::absolute(argv[3]);
	if (!AddDllDirectory(obs_bin.c_str()) || !obs_startup("en-US", nullptr, nullptr)) {
		std::fprintf(stderr, "could not start libobs from %s\n", obs_bin.string().c_str());
		return 1;
	}
	obs_set_video_levels(300.0f, 1000.0f);
	const int result = run(argc, argv);
	obs_shutdown();
	return result;
}
