// SPDX-License-Identifier: GPL-2.0-or-later
// Module entry point: declares the OBS module and registers both filters.
#include <obs-module.h>

#include "ambient-edge-blur-filter.hpp"
#include "plugin-config.hpp"
#include "plugin-support.hpp"
#include "sdr-to-hdr-filter.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(AEB_MODULE_NAME, "en-US")

const char *obs_module_name(void)
{
	return AEB_DISPLAY_NAME;
}

const char *obs_module_description(void)
{
	return obs_module_text("Module.Description");
}

bool obs_module_load(void)
{
	// No runtime version guard is needed: libobs itself refuses modules compiled against a newer libobs
	// (obs_open_module), and every libobs export is bound when the DLL loads.
	AEB_LOG(LOG_INFO, "version %s (compiled against libobs %s, running %s)", AEB_VERSION, AEB_LIBOBS_BUILD_TAG,
		obs_get_version_string());

	return aeb::guarded_value("obs_module_load", false, [] {
		aeb::register_ambient_edge_blur_filter();
		aeb::register_sdr_to_hdr_filter();
		return true;
	});
}
