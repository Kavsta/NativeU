// yoshidraw2 NWIIU_SO_GPU (so_batch.h plan_gather / gather_cpu): GPU-resident
// stream-out. Synthetic data only: which attribute reads a gather may serve,
// and that a served gather produces byte for byte the stream the CPU decode
// (drawprep::decode_vertices) makes from guest memory after the batch flush
// wrote the records in job order.
#include "runtime/so_batch.h"
#include "runtime/gx2_draw_prep.h"
#include "runtime/latte_shader.h"
#include "runtime/latte_so_gather.h"
#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
using sobatch::Batch;
using sobatch::Gather;
using sobatch::Job;

Job job_writing(uint32_t address, uint32_t bytes, uint32_t out_dword, uint32_t region = 0) {
    Job j;
    j.vertices = 1;
    j.writes[0] = {address, bytes, out_dword, region == 0 ? bytes : region};
    j.write_count = 1;
    return j;
}

// Guest memory model: big-endian reads like GuestMemory / BulkView.
struct Mem {
    uint32_t base{};
    std::vector<uint8_t> bytes;
    uint8_t read8(uint32_t a, uint32_t) const { return bytes.at(a - base); }
    uint16_t read16(uint32_t a, uint32_t) const {
        return static_cast<uint16_t>((read8(a, 0) << 8) | read8(a + 1, 0));
    }
    uint32_t read32(uint32_t a, uint32_t) const {
        return (uint32_t{read8(a, 0)} << 24) | (uint32_t{read8(a + 1, 0)} << 16) |
               (uint32_t{read8(a + 2, 0)} << 8) | read8(a + 3, 0);
    }
};

void test_parse() {
    test::require(!sobatch::parse_gpu(nullptr) && !sobatch::parse_gpu("") && !sobatch::parse_gpu("0"),
                  "unset / 0 = off");
    test::require(sobatch::parse_gpu("1"), "1 = on");
    test::require(!sobatch::parse_gpu_draws("1") && sobatch::parse_gpu_draws("2") && sobatch::parse_gpu("2"),
                  "2 = chain + draw gathers, 1 = chain only");
}

void test_plan() {
    Batch b;
    b.add(job_writing(0x1000, 0x400, 0));       // job 0: [0x1000, 0x1400)
    b.add(job_writing(0x2000, 0x100, 0x100, 0x80));  // job 1: kernel region only 0x80 bytes
    Gather g;
    // 16 vertices, stride 32, float3 at offset 8, all inside job 0
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 8, 3, 12, 2, 0, 16, 32, g) == sobatch::ServeOk,
                  "covered read is served");
    test::require(g.src_dword == 2 && g.stride_dw == 8 && g.comps == 3 && g.count == 16 && g.valid == 16,
                  "gather source / stride / counts");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 8, 3, 12, 2, 4, 8, 32, g) == sobatch::ServeOk &&
                      g.src_dword == (4 * 32 + 8) / 4,
                  "first vertex moves the source");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 8, 3, 12, 2, 0, 16, 10, g) == sobatch::ServeOk &&
                      g.valid == 10 && g.count == 16,
                  "vertices past `available` stay zero (valid < count)");
    test::require(sobatch::plan_gather(b.jobs(), 0x5000, 32, 0, 3, 12, 2, 0, 16, 32, g) == sobatch::ServeNotPending,
                  "no pending bytes: decode from memory");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 8, 3, 12, 2, 0, 0, 32, g) == sobatch::ServeNotPending,
                  "nothing read");
    test::require(sobatch::plan_gather(b.jobs(), 0x1300, 32, 0, 4, 16, 2, 0, 16, 32, g) == sobatch::ServePartial,
                  "read runs past the record range");
    test::require(sobatch::plan_gather(b.jobs(), 0x0F00, 32, 0, 4, 16, 2, 0, 16, 32, g) == sobatch::ServePartial,
                  "read starts before the record range");
    test::require(sobatch::plan_gather(b.jobs(), 0x2000, 16, 0, 4, 16, 2, 0, 8, 16, g) == sobatch::ServeOk,
                  "inside the kernel's region");
    test::require(sobatch::plan_gather(b.jobs(), 0x2000, 16, 0, 4, 16, 2, 0, 9, 16, g) == sobatch::ServePartial,
                  "past the kernel's computed region (flush copies other bytes)");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 30, 0, 3, 12, 2, 0, 4, 32, g) == sobatch::ServeAlign,
                  "stride not a dword multiple");
    test::require(sobatch::plan_gather(b.jobs(), 0x1002, 32, 0, 3, 12, 2, 0, 4, 32, g) == sobatch::ServeAlign,
                  "element not dword aligned to the records");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 0, 0, 3, 12, 2, 0, 4, 32, g) == sobatch::ServeAlign,
                  "constant (stride 0) attribute");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 16, 0, 0, 8, 2, 0, 4, 32, g) == sobatch::ServeFormat,
                  "narrow format (CPU converts) on pending records");
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 16, 0, 4, 16, 3, 0, 4, 32, g) == sobatch::ServeFormat,
                  "invalid endian mode");
    // a later job partly overwriting the read: the result is mixed -> miss
    b.add(job_writing(0x1100, 0x10, 0x200));
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 0, 4, 16, 2, 0, 16, 32, g) == sobatch::ServePartial,
                  "later partial overlap");
    // a later job covering the whole read wins over the earlier one
    b.add(job_writing(0x1000, 0x400, 0x300));
    test::require(sobatch::plan_gather(b.jobs(), 0x1000, 32, 0, 4, 16, 2, 0, 16, 32, g) == sobatch::ServeOk &&
                      g.src_dword == 0x300,
                  "the last writer is the source");
}

void test_nonattr() {
    Batch b;
    b.add(job_writing(0x20000000, 0x1000, 0));
    Gx2State s{};
    s.attribute_buffers[3] = {true, 0x20000800, 0x100, 24};
    test::require(b.reads_pending(s) && !b.reads_pending_nonattr(s), "attribute-only read");
    s.last_draw.indexed = true;
    s.last_draw.indices = 0x20000010;
    s.last_draw.count = 6;
    test::require(b.reads_pending_nonattr(s), "index buffer in the records still flushes");
    s.last_draw.indexed = false;
    s.pixel_uniform_blocks[1] = {true, 0x20000000, 0x10};
    test::require(b.reads_pending_nonattr(s), "uniform block in the records still flushes");
    s.pixel_uniform_blocks[1].valid = false;
    s.vertex_texture_addresses[2] = 0x20000040;
    test::require(b.reads_pending_nonattr(s), "texture in the records still flushes");
}

// Random batches: flush model (records written to memory in job order as the
// words' host bytes, like so_flush) + CPU decode vs plan_gather + gather_cpu.
void test_equivalence() {
    std::mt19937 rng(1234);
    constexpr uint32_t kBase = 0x30000000, kSize = 0x4000;
    const uint32_t formats[] = {13, 14, 29, 30, 47, 48, 34, 35, 26, 32};
    uint64_t served = 0, checked = 0;
    for (int round = 0; round < 400; ++round) {
        Batch b;
        std::vector<uint32_t> out;
        Mem mem{kBase, std::vector<uint8_t>(kSize)};
        for (auto& x : mem.bytes) x = static_cast<uint8_t>(rng());
        const int njobs = 1 + static_cast<int>(rng() % 4);
        for (int j = 0; j < njobs; ++j) {
            const uint32_t vertices = 1 + rng() % 40, stride_dw = 1 + rng() % 8;
            const uint32_t dwords = vertices * stride_dw;
            const uint32_t at = kBase + (rng() % ((kSize - dwords * 4) / 4)) * 4;
            const uint32_t base = b.reserve_out(dwords);
            for (uint32_t i = 0; i < dwords; ++i) out.push_back(static_cast<uint32_t>(rng()));
            // records written: sometimes less than the kernel's region
            const uint32_t bytes = (rng() % 4 == 0) ? dwords * 4 - 4 * (rng() % dwords) : dwords * 4;
            b.add(job_writing(at, bytes, base, dwords * 4));
        }
        // the flush: job order, host bytes of each word
        Mem after = mem;
        for (const auto& job : b.jobs()) {
            const auto& w = job.writes[0];
            std::memcpy(after.bytes.data() + (w.address - kBase), out.data() + w.out_dword, w.bytes);
        }
        for (int d = 0; d < 40; ++d) {
            const auto& pick = b.jobs()[rng() % b.jobs().size()].writes[0];
            const uint32_t df = formats[rng() % std::size(formats)];
            const uint32_t elem = drawprep::element_bytes(df);
            const uint32_t stride = (rng() % 3 == 0) ? 4 * (1 + rng() % 8) : elem + 4 * (rng() % 3);
            const uint32_t offset = 4 * (rng() % 3);
            const uint32_t endian = rng() % 3;
            const uint32_t first = rng() % 4, count = 1 + rng() % 30;
            uint32_t address = pick.address - (rng() % 3 == 0 ? 4 * (rng() % 4) : 0);
            if (address < kBase) address = kBase;
            const uint32_t span = (first + count) * stride + offset + 16;
            if (address + span > kBase + kSize) continue;
            const uint32_t available = (rng() % 4 == 0) ? first + count / 2 : first + count + 8;
            Gather g;
            const auto serve = sobatch::plan_gather(b.jobs(), address, stride, offset,
                                                    drawprep::wide_components(df), elem, endian, first,
                                                    count, available, g);
            if (serve != sobatch::ServeOk) continue;
            ++served;
            const uint32_t pitch = drawprep::stream_pitch(df);
            std::vector<uint8_t> cpu(size_t{count} * pitch, 0);
            const drawprep::InputFmt fmt{df, offset, endian, 1, false, false};
            drawprep::decode_vertices(after, fmt, address, stride, available, first, count, cpu.data());
            std::vector<uint32_t> gpu(size_t{count} * g.comps, 0xDEADBEEFu);
            sobatch::gather_cpu(out, g, gpu.data());
            test::require(pitch == g.comps * 4, "packed pitch");
            test::require(std::memcmp(cpu.data(), gpu.data(), cpu.size()) == 0,
                          "gather == decode of the flushed memory (round " + std::to_string(round) + ")");
            ++checked;
        }
    }
    std::printf("so_gpu equivalence: %llu served reads checked\n", static_cast<unsigned long long>(checked));
    test::require(served > 500, "enough served cases exercised");
}

// Chain: a stream-out job's input (vertices x slots vec4, run_stream_out's
// layout: per slot min(pitch,16) decoded bytes, the rest zero) built from
// gathers with dst = slot * 4, dst stride = slots * 4 equals the CPU build
// from the flushed memory.
void test_chain_layout() {
    std::mt19937 rng(77);
    constexpr uint32_t kBase = 0x40000000, kSize = 0x8000;
    const uint32_t formats[] = {13, 14, 29, 30, 47, 48, 34, 35};
    uint64_t checked = 0;
    for (int round = 0; round < 300; ++round) {
        Batch b;
        std::vector<uint32_t> out;
        Mem mem{kBase, std::vector<uint8_t>(kSize)};
        for (auto& x : mem.bytes) x = static_cast<uint8_t>(rng());
        const uint32_t vertices = 1 + rng() % 48, rec_dw = 1 + rng() % 12;
        const uint32_t dwords = vertices * rec_dw;
        const uint32_t at = kBase + 4 * (rng() % 64);
        const uint32_t base = b.reserve_out(dwords);
        for (uint32_t i = 0; i < dwords; ++i) out.push_back(static_cast<uint32_t>(rng()));
        b.add(job_writing(at, dwords * 4, base, dwords * 4));
        Mem after = mem;
        std::memcpy(after.bytes.data() + (at - kBase), out.data() + base, dwords * 4);
        const uint32_t slots = 1 + rng() % 4;
        std::vector<uint8_t> cpu(size_t{vertices} * slots * 16, 0), gpu(cpu.size(), 0);
        bool all = true;
        for (uint32_t slot = 0; slot < slots; ++slot) {
            const uint32_t df = formats[rng() % std::size(formats)];
            const uint32_t elem = drawprep::element_bytes(df);
            if (elem > rec_dw * 4) { all = false; break; }
            const uint32_t offset = 4 * (rng() % (rec_dw - elem / 4 + 1));
            const uint32_t endian = rng() % 3;
            const uint32_t available = vertices;
            const uint32_t pitch = drawprep::stream_pitch(df);
            std::vector<uint8_t> dec(size_t{vertices} * pitch, 0);
            drawprep::decode_vertices(after, drawprep::InputFmt{df, offset, endian, 1, false, false}, at,
                                      rec_dw * 4, available, 0, vertices, dec.data());
            for (uint32_t v = 0; v < vertices; ++v)
                std::memcpy(cpu.data() + (size_t{v} * slots + slot) * 16, dec.data() + size_t{v} * pitch,
                            std::min<uint32_t>(pitch, 16));
            Gather g;
            test::require(sobatch::plan_gather(b.jobs(), at, rec_dw * 4, offset, drawprep::wide_components(df), elem,
                                               endian, 0, vertices, available, g) == sobatch::ServeOk,
                          "chained slot served");
            g.dst_dword = slot * 4;
            g.dst_stride_dw = slots * 4;
            sobatch::gather_cpu(out, g, reinterpret_cast<uint32_t*>(gpu.data()));
        }
        if (!all) continue;
        test::require(std::memcmp(cpu.data(), gpu.data(), cpu.size()) == 0,
                      "chained input == CPU input build (round " + std::to_string(round) + ")");
        ++checked;
    }
    std::printf("so_gpu chain: %llu job inputs checked\n", static_cast<unsigned long long>(checked));
    test::require(checked > 100, "enough chain cases");
}

void test_kernel_text() {
    const std::string glsl = latte_so_gather_glsl();
    test::require(glsl.find("local_size_x=64") != std::string::npos, "group size");
    test::require(glsl.find("g1.z == 0u") != std::string::npos && glsl.find("g1.z == 1u") != std::string::npos,
                  "endian modes 0 and 1 (2 = identity)");
    test::require(glsl.find("v < g0.y") != std::string::npos, "valid vertex limit");
    test::require(glsl.find("g1.w == 0u ? g1.x : g1.w") != std::string::npos, "destination stride (0 = packed)");
    test::require(!latte_so_gather_spirv().empty(), "gather kernel compiles to SPIR-V");
}
}  // namespace

int main() {
    test_parse();
    test_plan();
    test_nonattr();
    test_equivalence();
    test_chain_layout();
    test_kernel_text();
    std::puts("so_gpu_test ok");
    return 0;
}
