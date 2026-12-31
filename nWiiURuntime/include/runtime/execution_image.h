#pragma once

#include "nwiiu/analyzer/rpx.h"
#include "runtime/cafe_abi.h"
#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>

namespace nwii::runtime {
struct ImportTarget {
    std::string module;
    std::string symbol;
};

struct ExecutionImage {
    GuestMemory memory;
    uint32_t entry_point{};
    uint32_t stack_base{};
    uint32_t stack_top{};
    uint32_t sda_base{};
    uint32_t sda2_base{};
    std::map<uint32_t, uint32_t> branch_overrides;
    std::map<uint32_t, ImportTarget> imports;
    uint32_t preinit_user{};
    // Thread-local storage template of the RPX (.thrdata/.thrbss sections, kShfRplTls):
    // guest range copied into each thread's block by __tls_get_addr. Size 0 = no TLS.
    // Data imports of the RPX by (module, symbol): the slot address is the variable
    // itself (CafeCoreinit fills _iob, environ, ...). Dynamic RPLs that import the
    // same system variable are bound to this address, so every module shares it.
    std::map<std::pair<std::string, std::string>, uint32_t> data_imports;
    uint32_t tls_start{};
    uint32_t tls_size{};
    uint32_t mem2_heap_base{abi::kMem2Heap};
    uint32_t mem2_heap_start() const {
        return mem2_heap_base + abi::kMem2HeapHeaderSize;
    }
};

// The loader's TLS module number of the RPX (Cemu numbers loaded modules from 1).
inline constexpr uint32_t kRpxTlsModule = 1;

ExecutionImage make_execution_image(const nwiiu::analyzer::RpxImage& rpx);
void initialize_cpu(const ExecutionImage& image, CPUContext& cpu);
} // namespace nwii::runtime
