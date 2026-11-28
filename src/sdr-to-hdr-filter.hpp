// SPDX-License-Identifier: GPL-2.0-or-later
// SDR -> HDR inverse tone mapping: source filter that expands an SDR source into HDR highlights when OBS outputs
// Rec. 2100 (PQ or HLG).
#pragma once

namespace aeb {

inline constexpr const char *kSdrToHdrFilterId = "sdr_to_hdr_itm_filter";

// Registers the filter type with libobs. Called once from obs_module_load().
void register_sdr_to_hdr_filter();

} // namespace aeb
