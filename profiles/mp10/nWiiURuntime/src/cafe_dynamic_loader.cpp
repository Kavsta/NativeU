#include "runtime/submission_profile.h"
#include "runtime/mp10_execution_profile.h"
#include "runtime/cafe_coreinit.h"

#include "runtime/cafe_runtime.h"
#include "runtime/dynamic_rpl.h"
#include "runtime/env_cache.h"
#include "runtime/machine.h"
#include "runtime/rpl_blocks.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace nwii::runtime {
namespace {
constexpr uint32_t kModuleNotFound = 0xBAD10023;
constexpr uint32_t kExportNotFound = 0xBAD10028;
constexpr uint32_t kModuleHandleBase = 0x52504C00;
constexpr uint32_t kEntryLoad = 1;
constexpr uint32_t kEntryUnload = 2;

std::string read_name(GuestMemory& memory, uint32_t address, uint32_t pc) {
    std::string name;
    if (address == 0) {
        return name;
    }
    for (uint32_t index = 0; index < 512; ++index) {
        const uint64_t current = uint64_t{address} + index;
        if (current > 0xFFFFFFFF) {
            throw GuestFault("module name crosses guest address space", address,
                             index + 1, pc, MemoryAccess::read);
        }
        const auto value = memory.read8(static_cast<uint32_t>(current), pc);
        if (value == 0) {
            return name;
        }
        name.push_back(static_cast<char>(value));
    }
    return {};
}
} // namespace

void CafeCoreinit::prepare_main_rpl_exports() {
    if (!rpl_providers_.empty()) {
        return;
    }
    std::filesystem::path executable;
    for (const auto& file : std::filesystem::directory_iterator(title_code_)) {
        if (file.path().extension() != ".rpx" || !file.is_regular_file()) {
            continue;
        }
        if (!executable.empty()) {
            throw std::runtime_error("title has more than one RPX provider");
        }
        executable = file.path();
    }
    if (executable.empty()) {
        throw std::runtime_error("title has no RPX provider for its RPLs");
    }
    const auto main_image = nwiiu::analyzer::load_rpx(
        executable, nwiiu::analyzer::kAnyTitle);
    if (submission_profile::enabled) {
        for (const auto& s : main_image.sections) {
            if (s.executable())
                mp10_profile::register_code_range(executable.stem().string(),
                                                  s.address, s.decompressed_size);
        }
    }
    auto exports = parse_rpl_exports(main_image);
    RplExports coreinit_data;
    for (const auto& [address, import] : image_.imports) {
        if (import.module == "coreinit" &&
            (import.symbol == "_iob" || import.symbol == "__gh_FOPEN_MAX" ||
             import.symbol == "__cpp_exception_init_ptr" ||
             import.symbol == "__cpp_exception_cleanup_ptr" ||
             import.symbol == "environ")) {
            coreinit_data.data.emplace(import.symbol, address);
        }
    }
    rpl_providers_.emplace(executable.stem().string(), std::move(exports));
    rpl_providers_.emplace("coreinit", std::move(coreinit_data));
}

uint32_t CafeCoreinit::mount_rpl(RplLinkedModule module, CafeRuntime* runtime) {
    // Keep mappings resident after release. Acquire and release only run the
    // guest lifecycle entry point and update the associated reference count.
    for (const auto& segment : module.segments) {
        memory_.map(segment.address, segment.size, segment.permissions,
                    segment.initial_data);
        if (submission_profile::enabled && segment.permissions.executable)
            mp10_profile::register_code_range(module.name, segment.address, segment.size);
    }
    for (const auto& [branch, target] : module.branch_overrides) {
        if (!image_.branch_overrides.emplace(branch, target).second) {
            throw std::runtime_error("overlapping RPL branch override");
        }
    }
    for (const auto& binding : module.imports) {
        if (!binding.function) {
            continue;
        }
        const auto [entry, inserted] = image_.imports.emplace(
            binding.slot_address, ImportTarget{binding.module, binding.symbol,
                                               binding.guest_target.value_or(0)});
        if (!inserted) {
            throw std::runtime_error("overlapping RPL import slot");
        }
        if (runtime != nullptr && !binding.guest_target.has_value()) {
            runtime->bind_import(machine_->executor(), entry->first, entry->second);
        }
    }
    if (runtime && machine_ && !player_rpl_catalog().blocks.empty()) {
        const char* option = NWII_CACHED_GETENV("NWIIU_MP10_RPL");
        const auto count = option && std::string_view(option) == "0"
            ? 0 : install_rpl_blocks(machine_->executor(), image_, module, player_rpl_catalog());
        if (NWII_CACHED_GETENV("NWIIU_SWAP_TIMINGS")) {
            std::fprintf(stderr, "MP10-RPL module=%s base=%08X blocks=%zu\n",
                         module.name.c_str(), rpl_layout_.code_base, count);
        }
    }
    rpl_layout_ = std::move(module.next_layout);
    const uint32_t handle =
        kModuleHandleBase + static_cast<uint32_t>(mounted_rpls_.size());
    rpl_providers_.emplace(module.name, std::move(module.exports));
    rpl_handles_.emplace(module.name, handle);
    if (runtime == nullptr || NWII_CACHED_GETENV("NWIIU_IMPORT_TRACE") != nullptr) {
        std::fprintf(stderr, "RPL_MAPPED %s handle=%08X entry=%08X source=%s\n",
                     module.name.c_str(), handle, module.entry_point,
                     runtime == nullptr ? "CafeLibs" : "title");
    }
    mounted_rpls_.emplace(handle, MountedRpl{std::move(module.name), module.entry_point});
    return handle;
}

void CafeCoreinit::preload_cafe_libs(const std::filesystem::path& directory) {
    // Publish branch and import maps before the scheduler can start other cores.
    std::map<std::string, nwiiu::analyzer::RpxImage> pending;
    for (const auto& file : std::filesystem::directory_iterator(directory)) {
        if (!file.is_regular_file() || file.path().extension() != ".rpl") {
            continue;
        }
        const auto name = file.path().stem().string();
        const auto path = resolve_rpl_path(directory, name);
        pending.emplace(name, nwiiu::analyzer::load_rpx(path, nwiiu::analyzer::kAnyTitle));
    }
    if (!pending.empty() && !title_code_.empty()) {
        prepare_main_rpl_exports();
    }
    while (!pending.empty()) {
        const auto ready = std::find_if(pending.begin(), pending.end(),
            [&](const auto& module) {
                return std::none_of(module.second.imports.begin(),
                                    module.second.imports.end(),
                    [&](const auto& import) { return pending.contains(import.name); });
            });
        if (ready == pending.end()) {
            throw std::runtime_error("CafeLibs modules have cyclic dependencies");
        }
        const auto& [name, image] = *ready;
        if (rpl_providers_.contains(name)) {
            throw std::runtime_error("CafeLibs module conflicts with title provider: " + name);
        }
        mount_rpl(link_rpl_image(image, name, rpl_providers_, rpl_layout_), nullptr);
        pending.erase(ready);
    }
}

HleAction CafeCoreinit::acquire_title_rpl(CPUContext& cpu, CafeRuntime& runtime) {
    const uint32_t result = cpu.gpr[4];
    auto name = read_name(memory_, cpu.gpr[3], cpu.pc);
    const auto reject = [&] {
        memory_.write32(result, 0, cpu.pc);
        cpu.gpr[3] = kModuleNotFound;
        return HleAction::return_to_lr;
    };
    if (name.ends_with(".rpl")) {
        name.resize(name.size() - 4);
    }
    if (name.empty() || machine_ == nullptr) {
        return reject();
    }

    uint32_t handle;
    if (const auto binding = rpl_handles_.find(name); binding != rpl_handles_.end()) {
        handle = binding->second;
    } else {
        if (title_code_.empty()) {
            return reject();
        }
        try {
            (void)resolve_rpl_path(title_code_, name);
        } catch (const std::runtime_error&) {
            return reject();
        }
        if (machine_->uses_host_threads()) {
            fault("RPL loading requires the cooperative scheduler",
                  cpu.gpr[3], 4, cpu.pc, MemoryAccess::execute);
        }
        try {
            prepare_main_rpl_exports();
            handle = mount_rpl(load_rpl_module({title_code_, name, rpl_layout_},
                                               rpl_providers_), &runtime);
        } catch (const std::exception& error) {
            throw GuestFault("could not load " + name + ": " + error.what(),
                             cpu.gpr[3], 4, cpu.pc, MemoryAccess::read);
        }
    }

    auto& module = mounted_rpls_.at(handle);
    if (module.calling_entry) {
        return reject();
    }
    if (module.references != 0 || module.entry_point == 0) {
        ++module.references;
        memory_.write32(result, handle, cpu.pc);
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    }
    module.calling_entry = true;
    const std::array arguments{handle, kEntryLoad};
    return machine_->invoke_guest_callback(
        cpu, module.entry_point, arguments,
        [this, handle, result](CPUContext& caller, GuestMemory& memory,
                              const CPUContext& returned) {
            const bool initialized = returned.gpr[3] == 0;
            auto& module = mounted_rpls_.at(handle);
            module.calling_entry = false;
            module.references = initialized ? 1 : 0;
            memory.write32(result, initialized ? handle : 0, caller.pc);
            caller.gpr[3] = initialized ? 0 : kModuleNotFound;
            return HleAction::return_to_lr;
        });
}

HleAction CafeCoreinit::find_title_rpl_export(CPUContext& cpu) {
    const uint32_t handle = cpu.gpr[3];
    const auto module = mounted_rpls_.find(handle);
    uint32_t address = 0;
    if (module != mounted_rpls_.end() && module->second.references != 0) {
        const auto& exports = rpl_providers_.at(module->second.name);
        const auto& symbols = cpu.gpr[4] == 0 ? exports.functions : exports.data;
        const auto name = read_name(memory_, cpu.gpr[5], cpu.pc);
        if (const auto found = symbols.find(name); found != symbols.end()) {
            address = found->second;
        }
    }
    memory_.write32(cpu.gpr[6], address, cpu.pc);
    cpu.gpr[3] = address == 0 ? kExportNotFound : 0;
    return HleAction::return_to_lr;
}

HleAction CafeCoreinit::release_title_rpl(CPUContext& cpu) {
    const auto module = mounted_rpls_.find(cpu.gpr[3]);
    if (module == mounted_rpls_.end() || module->second.references == 0 ||
        --module->second.references != 0 || module->second.entry_point == 0) {
        return HleAction::return_to_lr;
    }
    const uint32_t handle = module->first;
    module->second.calling_entry = true;
    const std::array arguments{handle, kEntryUnload};
    return machine_->invoke_guest_callback(
        cpu, module->second.entry_point, arguments,
        [this, handle](CPUContext&, GuestMemory&, const CPUContext&) {
            mounted_rpls_.at(handle).calling_entry = false;
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
