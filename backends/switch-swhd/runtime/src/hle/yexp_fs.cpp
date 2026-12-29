// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) the asynchronous FS and SAVE commands: each is its synchronous twin (fs.cpp) with an FSAsyncData* after
// the error mask. The work is done at once on the calling thread (the host file system call gives up its core, as the
// synchronous one does); then the result is delivered as Cafe OS does it:
//   - FSAsyncData.ioMsgQueue set: the FSAsyncResult's message goes to that queue (OSSendMessage), the game receives it;
//   - else FSAsyncData.callback(client, block, status, param) runs later on the "AppIo" service thread, in order,
//     never inside the call that started the command.
// The FSAsyncResult (0x28 bytes: FSAsyncData, OSMessage{result, 0, 0, FS_IOMSG 8}, client, block, status) lives in
// the command block at kResult; the game finds it through the message (FSGetAsyncResult is message.message).
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>

#include "../runtime.h"
#include "../platform/host.h"

extern "C" {
void imp_coreinit_OSSendMessage(Cpu* c);
void imp_coreinit_FSReadFile(Cpu* c);
void imp_coreinit_FSReadFileWithPos(Cpu* c);
void imp_coreinit_FSWriteFile(Cpu* c);
void imp_coreinit_FSWriteFileWithPos(Cpu* c);
void imp_coreinit_FSCloseFile(Cpu* c);
void imp_coreinit_FSCloseDir(Cpu* c);
void imp_coreinit_FSGetStatFile(Cpu* c);
void imp_coreinit_FSSetPosFile(Cpu* c);
void imp_coreinit_FSOpenFile(Cpu* c);
void imp_coreinit_FSGetStat(Cpu* c);
void imp_coreinit_FSOpenDir(Cpu* c);
void imp_coreinit_FSReadDir(Cpu* c);
void imp_nn_save_SAVEOpenFile(Cpu* c);
void imp_nn_save_SAVEGetStat(Cpu* c);
void imp_nn_save_SAVEOpenDir(Cpu* c);
void imp_nn_save_SAVEMakeDir(Cpu* c);
void imp_nn_save_SAVERemove(Cpu* c);
void imp_nn_save_SAVEFlushQuota(Cpu* c);
void imp_nn_save_SAVERollbackQuota(Cpu* c);
}

namespace {

constexpr uint32_t kResult = 0x900;  // FSAsyncResult inside the FSCmdBlock (0xA80 bytes, opaque to the game)
constexpr uint32_t kIoMsgType = 8;   // FS_IOMSG / OS_MESSAGE_TYPE_FS

struct Pending {
    uint32_t core, callback, client, block, status, param;
};
std::mutex g_io_m;
std::condition_variable g_io_cv;
std::deque<Pending> g_io_q;
bool g_io_started = false;

void appio_thread() {
    Cpu* c = threads::make_service_cpu("AppIo", 0x10000);
    host::set_thread_name("AppIo");
    std::unique_lock<std::mutex> lk(g_io_m);
    for (;;) {
        if (g_io_q.empty()) { g_io_cv.wait(lk); continue; }
        Pending p = g_io_q.front();
        g_io_q.pop_front();
        lk.unlock();
        threads::service_begin();
        threads::set_service_core(p.core);
        const bool took = threads::ensure_core();
        guest_call(c, p.callback, {p.client, p.block, p.status, p.param});
        if (took) threads::release_core();
        threads::service_end();
        lk.lock();
    }
}

// the command is done with `status`: fill the block's FSAsyncResult and deliver it
void complete(Cpu* c, uint32_t client, uint32_t block, uint32_t async, uint32_t status) {
    if (!async) {
        LOG("[fs] async command without FSAsyncData (lr %08X)", c->lr);
        return;
    }
    const uint32_t cb = ld32(async), param = ld32(async + 4), queue = ld32(async + 8);
    const uint32_t r = block + kResult;
    st32(r + 0x00, cb);
    st32(r + 0x04, param);
    st32(r + 0x08, queue);
    st32(r + 0x0C, r);  // OSMessage: message = the FSAsyncResult
    st32(r + 0x10, 0);
    st32(r + 0x14, 0);
    st32(r + 0x18, kIoMsgType);
    st32(r + 0x1C, client);
    st32(r + 0x20, block);
    st32(r + 0x24, status);
    if (queue) {
        uint32_t s3 = c->r[3], s4 = c->r[4], s5 = c->r[5];
        c->r[3] = queue;
        c->r[4] = r + 0x0C;
        c->r[5] = 0;  // no block: a full queue drops it, as the kernel's send does
        imp_coreinit_OSSendMessage(c);
        if (!c->r[3]) LOG("[fs] async result queue %08X full: result dropped", queue);
        c->r[3] = s3, c->r[4] = s4, c->r[5] = s5;
        return;
    }
    if (!cb) return;
    std::lock_guard<std::mutex> lk(g_io_m);
    if (!g_io_started) {
        g_io_started = true;
        host::start_thread(appio_thread, 1 << 20);
    }
    const int core = threads::current_core();
    g_io_q.push_back({core < 0 ? 1u : (uint32_t)core, cb, client, block, status, param});
    g_io_cv.notify_one();
}

// runs the synchronous twin on the same registers (the extra FSAsyncData argument is past its arguments)
void run_async(Cpu* c, PpcFunc twin, uint32_t async) {
    const uint32_t client = arg(c, 0), block = arg(c, 1);
    twin(c);
    complete(c, client, block, async, c->r[3]);
    ret(c, 0);  // FS_STATUS_OK: the command was queued
}
// the FSAsyncData* in argument register r (r3..r10) or in the caller's stack parameter area (sp+8, sp+0xC)
uint32_t in_reg(Cpu* c, int r) { return c->r[r]; }
uint32_t on_stack(Cpu* c, int n) { return ld32(c->r[1] + 8 + 4 * n); }

}  // namespace

// (client, cmd, dst, size, count, handle, flag, error mask, async)
HLE(coreinit, FSReadFileAsync) { run_async(c, imp_coreinit_FSReadFile, on_stack(c, 0)); }
HLE(coreinit, FSWriteFileAsync) { run_async(c, imp_coreinit_FSWriteFile, on_stack(c, 0)); }
// (client, cmd, dst, size, count, pos, handle, flag, error mask, async)
HLE(coreinit, FSReadFileWithPosAsync) { run_async(c, imp_coreinit_FSReadFileWithPos, on_stack(c, 1)); }
HLE(coreinit, FSWriteFileWithPosAsync) { run_async(c, imp_coreinit_FSWriteFileWithPos, on_stack(c, 1)); }
// (client, cmd, handle, error mask, async)
HLE(coreinit, FSCloseFileAsync) { run_async(c, imp_coreinit_FSCloseFile, in_reg(c, 7)); }
HLE(coreinit, FSCloseDirAsync) { run_async(c, imp_coreinit_FSCloseDir, in_reg(c, 7)); }
// (client, cmd, handle, FSStat*, error mask, async)
HLE(coreinit, FSGetStatFileAsync) { run_async(c, imp_coreinit_FSGetStatFile, in_reg(c, 8)); }
// (client, cmd, handle, pos, error mask, async)
HLE(coreinit, FSSetPosFileAsync) { run_async(c, imp_coreinit_FSSetPosFile, in_reg(c, 8)); }
// (client, cmd, path, mode, handle*, error mask, async): not imported by Yoshi, cheap to have
HLE(coreinit, FSOpenFileAsync) { run_async(c, imp_coreinit_FSOpenFile, in_reg(c, 9)); }
// (client, cmd, path, FSStat*, error mask, async)
HLE(coreinit, FSGetStatAsync) { run_async(c, imp_coreinit_FSGetStat, in_reg(c, 8)); }
// (client, cmd, path, handle*, error mask, async)
HLE(coreinit, FSOpenDirAsync) { run_async(c, imp_coreinit_FSOpenDir, in_reg(c, 8)); }
// (client, cmd, handle, FSDirEntry*, error mask, async)
HLE(coreinit, FSReadDirAsync) { run_async(c, imp_coreinit_FSReadDir, in_reg(c, 8)); }
// FSGetAsyncResult(OSMessage*) -> the FSAsyncResult the message carries
HLE(coreinit, FSGetAsyncResult) { ret(c, ld32(arg(c, 0))); }

// ---- nn_save: (client, cmd, account slot, ...) as the synchronous twins, then the FSAsyncData*
HLE(nn_save, SAVEOpenFileAsync) { run_async(c, imp_nn_save_SAVEOpenFile, in_reg(c, 10)); }  // path, mode, handle*, mask
HLE(nn_save, SAVEGetStatAsync) { run_async(c, imp_nn_save_SAVEGetStat, in_reg(c, 9)); }     // path, FSStat*, mask
HLE(nn_save, SAVEOpenDirAsync) { run_async(c, imp_nn_save_SAVEOpenDir, in_reg(c, 9)); }     // path, handle*, mask
HLE(nn_save, SAVEMakeDirAsync) { run_async(c, imp_nn_save_SAVEMakeDir, in_reg(c, 8)); }     // path, mask
HLE(nn_save, SAVERemoveAsync) { run_async(c, imp_nn_save_SAVERemove, in_reg(c, 8)); }       // path, mask
HLE(nn_save, SAVEFlushQuotaAsync) { run_async(c, imp_nn_save_SAVEFlushQuota, in_reg(c, 7)); }        // mask
HLE(nn_save, SAVERollbackQuotaAsync) { run_async(c, imp_nn_save_SAVERollbackQuota, in_reg(c, 7)); }  // mask
