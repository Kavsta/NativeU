#include "runtime/cafe_tls.h"

#include "runtime/execution_image.h"

#include <stdexcept>
#include <string>

namespace nwii::runtime {

uint32_t TlsBlocks::block_for(uint32_t thread, GuestMemory& memory,
                              uint32_t tls_start, uint32_t tls_size,
                              uint32_t pc) {
    std::lock_guard lock(mutex_);
    auto it = slots_.find(thread);
    if (it == slots_.end()) {
        const uint32_t stride = (tls_size + 31u) & ~31u;
        if (stride == 0) throw std::runtime_error("TLS area exhausted");
        if (!free_.empty()) {
            it = slots_.emplace(thread, Slot{free_.back(), true}).first;
            free_.pop_back();
        } else {
            if (stride > end_ - next_) throw std::runtime_error("TLS area exhausted");
            it = slots_.emplace(thread, Slot{next_, true}).first;
            next_ += stride;
        }
    }
    Slot& slot = it->second;
    if (slot.fresh) {
        for (uint32_t offset = 0; offset < tls_size; ++offset) {
            memory.write8(slot.address + offset, memory.read8(tls_start + offset, pc), pc);
        }
        slot.fresh = false;
    }
    return slot.address;
}

void TlsBlocks::forget(uint32_t thread) {
    std::lock_guard lock(mutex_);
    if (const auto it = slots_.find(thread); it != slots_.end()) {
        it->second.fresh = true;
    }
}

void TlsBlocks::release(uint32_t thread) {
    std::lock_guard lock(mutex_);
    if (const auto it = slots_.find(thread); it != slots_.end()) {
        free_.push_back(it->second.address);
        slots_.erase(it);
    }
}

size_t TlsBlocks::slots() const {
    std::lock_guard lock(mutex_);
    return slots_.size();
}

uint32_t tls_get_addr(TlsBlocks& blocks, GuestMemory& memory, uint32_t index,
                      uint32_t thread, uint32_t tls_start, uint32_t tls_size,
                      uint32_t pc) {
    const uint32_t module = memory.read16(index + 2, pc);
    const uint32_t offset = memory.read32(index + 4, pc);
    if (module != kRpxTlsModule || tls_size == 0) {
        throw std::runtime_error("__tls_get_addr: unsupported TLS module " +
                                 std::to_string(module));
    }
    if (offset >= tls_size) {
        throw std::runtime_error("__tls_get_addr: offset outside the TLS block");
    }
    return blocks.block_for(thread, memory, tls_start, tls_size, pc) + offset;
}

} // namespace nwii::runtime
