// macdirect NWIIU_MTL_DRAW_DIRECT: the Metal side of runtime/mtl_draw_direct.h.
// Compiled as Objective-C++ on Apple (CMake adds -x objective-c++ -fobjc-arc).
//
// SDL_GPU owns the Metal objects and gives out no handles, so this file sees them the way the visibility /
// GPU-TIME code does: one hook on -[MTLCommandBuffer renderCommandEncoderWithDescriptor:] notes the encoder of the
// pass the calling thread just began, and one hook pair on the encoder's setVertexBuffer:offset:atIndex: /
// setFragmentBuffer:offset:atIndex: drops SDL's own bind of uniform index 0 while the ring owns that index
// (SDL re-binds its uniform buffer after every pipeline bind). Everything is per thread; a thread that never calls
// pass_begin() is not touched. Installed only when the word is set.
#include "runtime/mtl_draw_direct.h"

#include <atomic>
#include <mutex>

#if defined(__APPLE__) && defined(__OBJC__)
#import <Metal/Metal.h>
#include <objc/runtime.h>

namespace {

namespace dd = nwii::runtime::mtldd;

constexpr int kCbSlots = 2;   // retained / unretained command buffer classes
constexpr int kEncSlots = 4;  // encoder classes (plain, debug layer, ...)

using NewEncFn = void* (*)(void*, SEL, void*);
using SetBufFn = void (*)(void*, SEL, void*, NSUInteger, NSUInteger);

NewEncFn o_newenc[kCbSlots]{};
Method g_cb_method[kCbSlots]{};
SetBufFn o_setbuf[kEncSlots][2]{};
Method g_enc_method[kEncSlots][2]{};
std::atomic<int> g_enc_slots{0};
std::mutex g_mutex;
id<MTLDevice> g_device;              // of the first command buffer seen (g_mutex)
std::atomic<bool> g_device_known{false};
NSMutableArray<id<MTLBuffer>>* g_segments;  // never released: the ring keeps every segment (g_mutex)
std::atomic<uint64_t> g_completed{0};
std::atomic<bool> g_installed{false};

thread_local void* t_seen_enc = nullptr;  // encoder created last on this thread
thread_local void* t_seen_cb = nullptr;
thread_local void* t_enc = nullptr;       // the pass in use (between pass_begin and pass_end)
thread_local void* t_cb = nullptr;
thread_local int t_slot = -1;
thread_local dd::BindShadow t_shadow;
thread_local uint64_t t_dropped = 0;

template <int N>
void* hk_newenc(void* self, SEL cmd, void* desc) {
    void* enc = o_newenc[N](self, cmd, desc);
    t_seen_enc = enc;
    t_seen_cb = self;
    if (!g_device_known.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_device == nil) g_device = [(__bridge id<MTLCommandBuffer>)self device];
        g_device_known.store(g_device != nil, std::memory_order_release);
    }
    return enc;
}
constexpr NewEncFn kNewEncHooks[kCbSlots] = {hk_newenc<0>, hk_newenc<1>};

template <int N, int S>
void hk_setbuf(void* self, SEL cmd, void* buffer, NSUInteger offset, NSUInteger index) {
    if (self == t_enc && index == 0) {
        if (t_shadow.drops_foreign(S)) {
            ++t_dropped;
            return;
        }
        t_shadow.foreign(S, buffer, static_cast<uint32_t>(offset));
    }
    o_setbuf[N][S](self, cmd, buffer, offset, index);
}
constexpr SetBufFn kSetBufHooks[kEncSlots][2] = {{hk_setbuf<0, 0>, hk_setbuf<0, 1>},
                                                 {hk_setbuf<1, 0>, hk_setbuf<1, 1>},
                                                 {hk_setbuf<2, 0>, hk_setbuf<2, 1>},
                                                 {hk_setbuf<3, 0>, hk_setbuf<3, 1>}};

int hook_cb_class(Class c, int used) {
    Method m = class_getInstanceMethod(c, @selector(renderCommandEncoderWithDescriptor:));
    if (m == nullptr) return used;
    for (int i = 0; i < used; ++i)
        if (g_cb_method[i] == m) return used;
    if (used >= kCbSlots) return used;
    g_cb_method[used] = m;
    // the original is in place before the hook can run
    o_newenc[used] = reinterpret_cast<NewEncFn>(method_getImplementation(m));
    method_setImplementation(m, reinterpret_cast<IMP>(kNewEncHooks[used]));
    return used + 1;
}

// The hook slot of the encoder's class (hooks it on first sight). -1 = no slot left / selectors missing.
int enc_slot(void* enc) {
    Class c = object_getClass((__bridge id)enc);
    Method mv = class_getInstanceMethod(c, @selector(setVertexBuffer:offset:atIndex:));
    Method mf = class_getInstanceMethod(c, @selector(setFragmentBuffer:offset:atIndex:));
    if (mv == nullptr || mf == nullptr) return -1;
    const int n = g_enc_slots.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_enc_method[i][0] == mv && g_enc_method[i][1] == mf) return i;
    std::lock_guard<std::mutex> lock(g_mutex);
    const int used = g_enc_slots.load(std::memory_order_acquire);
    for (int i = n; i < used; ++i)
        if (g_enc_method[i][0] == mv && g_enc_method[i][1] == mf) return i;
    if (used >= kEncSlots) return -1;
    g_enc_method[used][0] = mv;
    g_enc_method[used][1] = mf;
    o_setbuf[used][0] = reinterpret_cast<SetBufFn>(method_getImplementation(mv));
    o_setbuf[used][1] = reinterpret_cast<SetBufFn>(method_getImplementation(mf));
    method_setImplementation(mv, reinterpret_cast<IMP>(kSetBufHooks[used][0]));
    method_setImplementation(mf, reinterpret_cast<IMP>(kSetBufHooks[used][1]));
    g_enc_slots.store(used + 1, std::memory_order_release);
    std::fprintf(stderr, "mtldd: encoder class %s hooked (slot %d)\n", class_getName(c), used);
    return used;
}

}  // namespace

namespace nwii::runtime::mtldd::metal {

bool install() {
    static std::once_flag once;
    std::call_once(once, [] {
        @autoreleasepool {
            id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
            id<MTLCommandQueue> q = [dev newCommandQueue];
            if (q == nil) return;
            Class a = object_getClass([q commandBuffer]);
            Class b = object_getClass([q commandBufferWithUnretainedReferences]);
            int hooked = hook_cb_class(a, 0);
            hooked = hook_cb_class(b, hooked);
            g_segments = [NSMutableArray new];
            g_installed.store(hooked > 0, std::memory_order_release);
            std::fprintf(stderr, "mtldd: hook=%d class=%s%s%s\n", hooked, class_getName(a), a == b ? "" : ",",
                         a == b ? "" : class_getName(b));
        }
    });
    return g_installed.load(std::memory_order_acquire);
}

bool create_segment(uint32_t bytes, void*& handle, uint8_t*& cpu) {
    if (!g_device_known.load(std::memory_order_acquire)) return false;
    @autoreleasepool {
        std::lock_guard<std::mutex> lock(g_mutex);
        id<MTLBuffer> buffer = [g_device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (buffer == nil) return false;
        buffer.label = @"mtldd uniform ring";
        [g_segments addObject:buffer];
        handle = (__bridge void*)buffer;
        cpu = static_cast<uint8_t*>(buffer.contents);
        return cpu != nullptr;
    }
}

bool pass_begin() {
    t_enc = nullptr;
    t_cb = nullptr;
    void* enc = t_seen_enc;
    t_seen_enc = nullptr;
    if (enc == nullptr) return false;
    const int slot = enc_slot(enc);
    if (slot < 0) return false;
    t_slot = slot;
    t_shadow.reset();
    t_cb = t_seen_cb;
    t_enc = enc;
    return true;
}

void pass_end() {
    t_enc = nullptr;
    t_cb = nullptr;
    t_shadow.reset();
}

BindOp bind(int stage, void* handle, uint32_t offset) {
    if (t_enc == nullptr) return BindOp::None;
    const int s = stage & 1;
    const BindOp op = t_shadow.bind(s, handle, offset);
    if (op == BindOp::Full) {
        // straight to the original: the hook would take it for an SDL bind
        o_setbuf[t_slot][s](t_enc, s == 0 ? @selector(setVertexBuffer:offset:atIndex:)
                                          : @selector(setFragmentBuffer:offset:atIndex:),
                            handle, offset, 0);
    } else if (op == BindOp::Offset) {
        id<MTLRenderCommandEncoder> e = (__bridge id<MTLRenderCommandEncoder>)t_enc;
        if (s == 0)
            [e setVertexBufferOffset:offset atIndex:0];
        else
            [e setFragmentBufferOffset:offset atIndex:0];
    }
    return op;
}

bool release(int stage) { return t_shadow.release(stage & 1); }

bool attach_completion(uint64_t serial) {
    if (t_cb == nullptr) return false;
    [(__bridge id<MTLCommandBuffer>)t_cb addCompletedHandler:^(id<MTLCommandBuffer>) {
        uint64_t seen = g_completed.load(std::memory_order_relaxed);
        while (seen < serial && !g_completed.compare_exchange_weak(seen, serial, std::memory_order_release)) {
        }
    }];
    return true;
}

uint64_t completed_serial() { return g_completed.load(std::memory_order_acquire); }

uint64_t take_dropped() {
    const uint64_t n = t_dropped;
    t_dropped = 0;
    return n;
}

}  // namespace nwii::runtime::mtldd::metal

#else
namespace nwii::runtime::mtldd::metal {
bool install() { return false; }
bool create_segment(uint32_t, void*&, uint8_t*&) { return false; }
bool pass_begin() { return false; }
void pass_end() {}
BindOp bind(int, void*, uint32_t) { return BindOp::None; }
bool release(int) { return false; }
bool attach_completion(uint64_t) { return false; }
uint64_t completed_serial() { return 0; }
uint64_t take_dropped() { return 0; }
}  // namespace nwii::runtime::mtldd::metal
#endif
