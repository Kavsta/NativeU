// SPDX-License-Identifier: MPL-2.0
// (swhd-base pmcsmovie) the frame/stall recorder (yexp/title_pmcs/lab_frames.cpp, upstream NativeU switch-pmcs) is
// called from shared runtime code (deko present, threads, audio, fs, exit), so every title links it (CMakeLists.txt).
// Its exit report also asks the Color Splash archive/asset reports: empty for the other titles.
#ifndef YEXP_TITLE_PMCS
void pmcs_lz_report() {}
void pmcs_asset_report() {}
#endif
