#pragma once

// Cafe thread-local storage (__tls_get_addr) for an RPX with TLS sections
// (kShfRplTls: .thrdata / .thrbss). Matches Cemu's coreinit __tls_get_addr:
// each guest thread gets its own copy of the module's TLS template on first
// use; tls_index = { u16 reserved, u16 module, u32 offset } (DTPMOD32 /
// DTPREL32 relocations fill it). Only the RPX module (kRpxTlsModule) has TLS
// here; a dynamic RPL with TLS sections is refused by its loader.

#include "runtime/memory.h"

#include <cstdint>
#include <map>
#include <vector>
#include <mutex>

namespace nwii::runtime {

// Guest range reserved for per-thread TLS blocks (after the AX frame worker
// stack, below MEM2; mapped by the Machine only when the RPX has TLS).
inline constexpr uint32_t kTlsArea = 0x01050000;
inline constexpr uint32_t kTlsAreaSize = 0x00010000;
// asa: coreinit's system message queue (OSGetSystemMessageQueue), one page after
// the TLS area: the queue object, then its 16-message buffer. Always mapped.
inline constexpr uint32_t kSystemQueuePage = 0x01060000;
inline constexpr uint32_t kSystemQueue = kSystemQueuePage;
inline constexpr uint32_t kSystemQueueBuffer = kSystemQueuePage + 0x40;
inline constexpr uint32_t kSystemQueueCount = 16;

class TlsBlocks {
public:
    TlsBlocks(uint32_t area_start, uint32_t area_size)
        : next_(area_start), end_(area_start + area_size) {}

    // The guest address of `thread`'s copy of the template [tls_start,
    // tls_start + tls_size). The first use (and the first use after
    // forget()) copies the template; later uses return the same block.
    // Throws std::runtime_error when the area is exhausted.
    uint32_t block_for(uint32_t thread, GuestMemory& memory, uint32_t tls_start,
                       uint32_t tls_size, uint32_t pc);
    // The thread object at `thread` is being (re)created: its next use gets a
    // fresh template copy in the same slot.
    void forget(uint32_t thread);
    // The thread at `thread` is retired (joined / detached and ended): its
    // block goes back to a free list for the next new thread.
    void release(uint32_t thread);
    size_t slots() const;

private:
    struct Slot {
        uint32_t address{};
        bool fresh{};
    };
    mutable std::mutex mutex_;
    std::map<uint32_t, Slot> slots_;
    std::vector<uint32_t> free_;
    uint32_t next_;
    uint32_t end_;
};

// __tls_get_addr(tls_index*): the address of the TLS variable, or throws for
// an index that names another module (module TLS of dynamic RPLs is not
// supported).
uint32_t tls_get_addr(TlsBlocks& blocks, GuestMemory& memory, uint32_t index,
                      uint32_t thread, uint32_t tls_start, uint32_t tls_size,
                      uint32_t pc);

} // namespace nwii::runtime
