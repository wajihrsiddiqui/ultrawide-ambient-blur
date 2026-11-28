// SPDX-License-Identifier: GPL-2.0-or-later
// Shared plugin infrastructure: logging, exception barriers for libobs callbacks, translation-safe text formatting,
// effect loading and texture-unit hygiene.
#pragma once

#include <obs-module.h>
#include <util/base.h>

#include <exception>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "obs-raii.hpp"
#include "plugin-config.hpp"

// Every log line carries the module name so the plugin's messages can be found in OBS logs.
#define AEB_LOG(level, format, ...) blog(level, "[" AEB_MODULE_NAME "] " format, ##__VA_ARGS__)

namespace aeb {

// libobs calls plugin callbacks through C frames, which exceptions must never cross.
template <typename Fn> void guarded(const char *where, Fn &&fn) noexcept
{
	try {
		std::forward<Fn>(fn)();
	} catch (const std::exception &e) {
		AEB_LOG(LOG_ERROR, "%s: %s", where, e.what());
	} catch (...) {
		AEB_LOG(LOG_ERROR, "%s: unknown exception", where);
	}
}

template <typename Fn>
std::invoke_result_t<Fn &> guarded_value(const char *where, std::invoke_result_t<Fn &> fallback, Fn &&fn) noexcept
{
	try {
		return fn();
	} catch (const std::exception &e) {
		AEB_LOG(LOG_ERROR, "%s: %s", where, e.what());
	} catch (...) {
		AEB_LOG(LOG_ERROR, "%s: unknown exception", where);
	}
	return fallback;
}

[[nodiscard]] inline const char *text(const char *key) noexcept
{
	return obs_module_text(key);
}

// Fills %1..%9 placeholders. Locale strings are never used as printf formats, so a malformed translation cannot
// crash OBS.
[[nodiscard]] inline std::string format_text(std::string_view pattern, std::initializer_list<std::string_view> args)
{
	std::string out;
	out.reserve(pattern.size() + 32);
	for (size_t i = 0; i < pattern.size(); ++i) {
		const char c = pattern[i];
		if (c == '%' && i + 1 < pattern.size() && pattern[i + 1] >= '1' && pattern[i + 1] <= '9') {
			const auto index = static_cast<size_t>(pattern[i + 1] - '1');
			if (index < args.size())
				out.append(*(args.begin() + index));
			++i;
			continue;
		}
		out.push_back(c);
	}
	return out;
}

// Compiles data/<relative_path> from this module's data directory. Returns null (after logging why) on failure.
[[nodiscard]] inline raii::Effect load_module_effect(const char *relative_path) noexcept
{
	raii::BmemString path(obs_module_file(relative_path));
	if (!path) {
		AEB_LOG(LOG_ERROR, "effect '%s' was not found in the plugin data directory", relative_path);
		return {};
	}

	raii::GraphicsContext graphics;
	char *errors = nullptr;
	gs_effect_t *effect = gs_effect_create_from_file(path.get(), &errors);
	raii::BmemString errors_owner(errors);
	if (!effect)
		AEB_LOG(LOG_ERROR, "failed to compile effect '%s': %s", path.get(), errors ? errors : "(no compiler output)");
	return raii::Effect(effect);
}

// libobs' D3D11 backend caches texture bindings per unit, keyed by texture pointer. When a texture becomes a render
// target, D3D11 force-unbinds it as a shader input without libobs noticing; a later bind of the same texture to the
// same unit is then skipped and the shader samples NULL (black). Clearing every unit before a pass that reads our own
// render targets keeps that cache truthful. Cost: at most GS_MAX_TEXTURES state calls.
inline void unbind_all_textures() noexcept
{
	for (int unit = 0; unit < GS_MAX_TEXTURES; ++unit)
		gs_load_texture(nullptr, unit);
}

} // namespace aeb
