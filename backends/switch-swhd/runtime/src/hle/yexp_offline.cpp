// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) the online and toy libraries Yoshi's Woolly World imports, answered as a console without a connection
// and without an amiibo on the GamePad does: Miiverse (nn_olv) is unavailable, SpotPass (nn_boss) registers its tasks
// locally and never downloads, amiibo (nn_nfp) detection starts and never finds a tag. Constructors return `this` and
// leave the object to the game; a failing nn::Result has bit 31 set.
#include <cstring>
#include <mutex>
#include <unordered_set>

#include "../runtime.h"

namespace {
constexpr uint32_t kOk = 0;
constexpr uint32_t kOlvOffline = 0xA1101180;  // a failure of module olv (the value is ours; only bit 31 matters)
constexpr uint32_t kNfpNoTag = 0xA1B10400;    // a failure of module nfp: no tag
}  // namespace

// ---- nn_ac / nn_act extras
HLE(nn_ac, GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status) { if (arg(c, 0)) st32(arg(c, 0), 0); ret(c, kOk); }  // not connected
// (u64* id, u32 unique id, u8 slot): an id of the account for this title, the same in every session
HLE(nn_act, GetTransferableIdEx__Q2_2nn3actFPULUiUc) {
    if (arg(c, 0)) { st32(arg(c, 0), 0x5945584Bu); st32(arg(c, 0) + 4, 0x00010000u | (arg(c, 1) & 0xFFFF)); }
    ret(c, kOk);
}

// ---- nn_olv (Miiverse): Initialize fails, so the game treats Miiverse as unavailable
HLE(nn_olv, __ct__Q3_2nn3olv15InitializeParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, SetWork__Q3_2nn3olv15InitializeParamFPUcUi) { ret(c, kOk); }
HLE(nn_olv, Initialize__Q2_2nn3olvFPCQ3_2nn3olv15InitializeParam) { ret(c, kOlvOffline); }
HLE(nn_olv, Finalize__Q2_2nn3olvFv) { ret(c, kOk); }
HLE(nn_olv, Cancel__Q2_2nn3olvFv) { ret(c, kOk); }
HLE(nn_olv, GetErrorCode__Q2_2nn3olvFRCQ2_2nn6Result) { ret(c, 1159999); }  // 115-9999: Miiverse, unknown
HLE(nn_olv, __ct__Q3_2nn3olv25DownloadPostDataListParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, SetFlags__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c, kOk); }
HLE(nn_olv, SetPostDataMaxNum__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c, kOk); }
HLE(nn_olv, SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw) { ret(c, kOk); }
HLE(nn_olv, __ct__Q3_2nn3olv19DownloadedTopicDataFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __ct__Q3_2nn3olv18DownloadedPostDataFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __dt__Q3_2nn3olv18DownloadedDataBaseFv) { ret(c, arg(c, 0)); }
// (topic, posts, u32* count, max, param): nothing downloaded
HLE(nn_olv,
    DownloadPostDataList__Q2_2nn3olvFPQ3_2nn3olv19DownloadedTopicDataPQ3_2nn3olv18DownloadedPostDataPUiUiPCQ3_2nn3olv25DownloadPostDataListParam) {
    if (arg(c, 2)) st32(arg(c, 2), 0);
    ret(c, kOlvOffline);
}
HLE(nn_olv, TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi) { ret(c, 0); }
HLE(nn_olv, GetBodyMemo__Q3_2nn3olv18DownloadedDataBaseCFPUcPUiUi) { if (arg(c, 2)) st32(arg(c, 2), 0); ret(c, kOlvOffline); }
HLE(nn_olv, GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData) { ret(c, kOlvOffline); }
HLE(nn_olv, __ct__Q3_2nn3olv28UploadPostDataByPostAppParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, SetFlags__Q3_2nn3olv28UploadPostDataByPostAppParamFUi) { ret(c, kOk); }
HLE(nn_olv, SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi) { ret(c, kOk); }
HLE(nn_olv, SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc) { ret(c, kOk); }
HLE(nn_olv, SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw) { ret(c, kOk); }
HLE(nn_olv, AddCommonData__Q3_2nn3olv15UploadParamBaseFUiPCUcT1) { ret(c, kOk); }
HLE(nn_olv, GetDataTypeNum__Q3_2nn3olv15UploadParamBaseCFUi) { ret(c, 0); }
HLE(nn_olv, UploadPostDataByPostApp__Q2_2nn3olvFPCQ3_2nn3olv28UploadPostDataByPostAppParam) { ret(c, kOlvOffline); }

// ---- nn_boss (SpotPass): tasks register and schedule locally; nothing is ever downloaded
static std::mutex g_boss_m;
static std::unordered_set<uint32_t> g_boss_registered;  // Task objects (guest addresses)
HLE(nn_boss, Initialize__Q2_2nn4bossFv) { ret(c, kOk); }
HLE(nn_boss, Finalize__Q2_2nn4bossFv) { ret(c, kOk); }
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss4TaskFv) {
    std::lock_guard<std::mutex> lk(g_boss_m);
    g_boss_registered.erase(arg(c, 0));
    ret(c, arg(c, 0));
}
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFPCc) { ret(c, kOk); }  // (this, task id)
HLE(nn_boss, Register__Q3_2nn4boss4TaskFRQ3_2nn4boss11TaskSetting) {
    std::lock_guard<std::mutex> lk(g_boss_m);
    g_boss_registered.insert(arg(c, 0));
    ret(c, kOk);
}
HLE(nn_boss, Unregister__Q3_2nn4boss4TaskFv) {
    std::lock_guard<std::mutex> lk(g_boss_m);
    g_boss_registered.erase(arg(c, 0));
    ret(c, kOk);
}
HLE(nn_boss, IsRegistered__Q3_2nn4boss4TaskCFv) {
    std::lock_guard<std::mutex> lk(g_boss_m);
    ret(c, g_boss_registered.count(arg(c, 0)) ? 1 : 0);
}
HLE(nn_boss, StartScheduling__Q3_2nn4boss4TaskFb) { ret(c, kOk); }
HLE(nn_boss, __ct__Q3_2nn4boss17PlayReportSettingFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss17PlayReportSettingFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, Initialize__Q3_2nn4boss17PlayReportSettingFPvUi) {}  // (this, buffer, size)
HLE(nn_boss, Set__Q3_2nn4boss17PlayReportSettingFPCcUi) { ret(c, 1); }  // (this, key, value) -> stored

// ---- nn_nfp (amiibo): the reader works, no tag is ever put on it. State: 0 none, 1 initialised, 2 searching.
static uint32_t g_nfp_state = 0;
HLE(nn_nfp, Initialize__Q2_2nn3nfpFv) { g_nfp_state = 1; ret(c, kOk); }
HLE(nn_nfp, Finalize__Q2_2nn3nfpFv) { g_nfp_state = 0; ret(c, kOk); }
HLE(nn_nfp, GetNfpState__Q2_2nn3nfpFv) { ret(c, g_nfp_state); }
HLE(nn_nfp, SetActivateEvent__Q2_2nn3nfpFP7OSEvent) { ret(c, kOk); }    // (never signalled: no tag comes)
HLE(nn_nfp, SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent) { ret(c, kOk); }
HLE(nn_nfp, StartDetection__Q2_2nn3nfpFv) { if (g_nfp_state) g_nfp_state = 2; ret(c, kOk); }
HLE(nn_nfp, StopDetection__Q2_2nn3nfpFv) { if (g_nfp_state) g_nfp_state = 1; ret(c, kOk); }
HLE(nn_nfp, GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result) { ret(c, 1680000); }
HLE(nn_nfp, Mount__Q2_2nn3nfpFv) { ret(c, kNfpNoTag); }
HLE(nn_nfp, MountRom__Q2_2nn3nfpFv) { ret(c, kNfpNoTag); }
HLE(nn_nfp, Flush__Q2_2nn3nfpFv) { ret(c, kNfpNoTag); }
HLE(nn_nfp, Restore__Q2_2nn3nfpFv) { ret(c, kNfpNoTag); }
HLE(nn_nfp, GetTagInfo__Q2_2nn3nfpFPQ3_2nn3nfp7TagInfo) { ret(c, kNfpNoTag); }
HLE(nn_nfp, GetNfpCommonInfo__Q2_2nn3nfpFPQ3_2nn3nfp10CommonInfo) { ret(c, kNfpNoTag); }
HLE(nn_nfp, GetNfpRegisterInfo__Q2_2nn3nfpFPQ3_2nn3nfp12RegisterInfo) { ret(c, kNfpNoTag); }
HLE(nn_nfp, GetNfpRomInfo__Q2_2nn3nfpFPQ3_2nn3nfp7RomInfo) { ret(c, kNfpNoTag); }
HLE(nn_nfp, OpenApplicationArea__Q2_2nn3nfpFUi) { ret(c, kNfpNoTag); }
HLE(nn_nfp, ReadApplicationArea__Q2_2nn3nfpFPvUi) { ret(c, kNfpNoTag); }
HLE(nn_nfp, WriteApplicationArea__Q2_2nn3nfpFPCvUiRCQ3_2nn3nfp5TagId) { ret(c, kNfpNoTag); }
HLE(nn_nfp, CreateApplicationArea__Q2_2nn3nfpFRCQ3_2nn3nfp25ApplicationAreaCreateInfo) { ret(c, kNfpNoTag); }
// ApplicationAreaCreateInfo {u32 access id, void* data, u32 size, u8 reserved[0x30]}: cleared
HLE(nn_nfp, InitializeCreateInfo__Q2_2nn3nfpFPQ3_2nn3nfp25ApplicationAreaCreateInfo) {
    if (arg(c, 0)) memset(mem::ptr(arg(c, 0)), 0, 0x3C);
    ret(c, kOk);
}
HLE(nn_nfp, InitializeAmiiboSettingsArgsIn__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsArgsIn) { ret(c, kOk); }
HLE(nn_nfp, SwitchToAmiiboSettings__Q2_2nn3nfpFRCQ3_2nn3nfp20AmiiboSettingsArgsInPCcUi) { ret(c, kNfpNoTag); }
HLE(nn_nfp, GetAmiiboSettingsResult__Q2_2nn3nfpFPQ3_2nn3nfp20AmiiboSettingsResultRC15SysArgDataBlock) {
    ret(c, kNfpNoTag);
}
