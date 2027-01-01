#include "runtime/cafe_coreinit.h"

#include "runtime/machine.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace nwii::runtime {
namespace {
constexpr uint32_t kHandleBase = 0x52504C00;
constexpr uint32_t kModuleNotFound = 0xBAD10023;
constexpr uint32_t kExportNotFound = 0xBAD10028;
constexpr uint32_t kLoad = 1;
constexpr uint32_t kUnload = 2;

std::string read_name(const GuestMemory& memory, uint32_t address, uint32_t pc) {
    std::string name;
    if (address == 0) return name;
    for (uint32_t index = 0; index < 256; ++index) {
        if (address > UINT32_MAX - index) {
            throw GuestFault("CafeLibs name wraps guest memory", address,
                             index + 1, pc, MemoryAccess::read);
        }
        const char byte = static_cast<char>(memory.read8(address + index, pc));
        if (byte == '\0') return name;
        name.push_back(byte);
    }
    return {};
}
}

RplProviderMap system_data_providers(const ExecutionImage& image) {
    RplProviderMap providers;
    for (const auto& [key, address] : image.data_imports) {
        providers[key.first].data.emplace(key.second, address);
    }
    return providers;
}

std::filesystem::path resolve_cafe_libs(const std::filesystem::path& value,
                                        const std::filesystem::path& content_root) {
    // A relative path that exists from the working directory keeps its old meaning;
    // otherwise it names a folder of the title (asa: "code").
    std::error_code ec;
    if (value.is_absolute() || std::filesystem::is_directory(value, ec)) return value;
    return content_root.parent_path() / value;
}

std::vector<RplLinkedModule> link_cafe_libs(const std::filesystem::path& directory,
                                            const ExecutionImage& image) {
    std::vector<std::string> names;
    for (const auto& file : std::filesystem::directory_iterator(directory)) {
        if (file.is_regular_file() && file.path().extension() == ".rpl") {
            names.push_back(file.path().stem().string());
        }
    }
    std::sort(names.begin(), names.end());
    RplLoadLayout layout{
        .code_base = 0x04000000, .code_limit = 0x08000000,
        .data_base = 0x08000000, .data_limit = 0x0C000000,
        .loader_base = 0x0C000000, .loader_limit = 0x10000000,
        .occupied_ranges = {},
    };
    // asa: system data variables an RPL imports (coreinit _iob, MEMAllocFromDefaultHeapEx, ...) are the
    // RPX's own data-import slots, so a guest allocator installed through one module is seen by all.
    RplProviderMap providers = system_data_providers(image);
    // A module that is really here exports its own data; only system modules use the RPX slots.
    for (const auto& name : names) providers.erase(name);
    std::vector<RplLinkedModule> modules;
    modules.reserve(names.size());
    for (const auto& name : names) {
        auto module = load_rpl_module({directory, name, layout}, providers);
        layout = module.next_layout;
        providers.emplace(name, module.exports);
        modules.push_back(std::move(module));
    }
    return modules;
}

std::map<uint32_t, uint32_t> CafeCoreinit::mount_cafe_libs(
    const std::filesystem::path& directory) {
    std::map<uint32_t, uint32_t> guest_imports;
    // Mount before the guest starts so import and branch tables stay
    // immutable during dispatch. The link itself is link_cafe_libs: the same
    // call the companion generator makes, so both see one layout.
    for (auto& module : link_cafe_libs(directory, image_)) {
        const std::string& name = module.name;
        for (const auto& segment : module.segments) {
            memory_.map(segment.address, segment.size, segment.permissions,
                        segment.initial_data);
        }
        for (const auto& [branch, target] : module.branch_overrides) {
            if (!image_.branch_overrides.emplace(branch, target).second) {
                throw std::runtime_error("CafeLibs branch overlaps another module");
            }
        }
        for (const auto& binding : module.imports) {
            if (!binding.function) continue;
            const ImportTarget import{binding.module, binding.symbol};
            if (binding.guest_target) {
                guest_imports.emplace(binding.slot_address, *binding.guest_target);
            }
            if (!image_.imports.emplace(binding.slot_address, import).second) {
                throw std::runtime_error("CafeLibs import overlaps another module");
            }
        }
        const uint32_t handle = kHandleBase + static_cast<uint32_t>(cafe_libraries_.size());
        cafe_libraries_.emplace(handle,
            CafeLibrary{name, module.entry_point, std::move(module.exports)});
        std::fprintf(stderr, "CAFE_LIBS_MAPPED %s entry=%08X\n",
                     name.c_str(), module.entry_point);
    }
    return guest_imports;
}

std::optional<HleAction> CafeCoreinit::acquire_cafe_library(CPUContext& cpu) {
    if (cafe_libraries_.empty()) return std::nullopt;
    auto name = read_name(memory_, cpu.gpr[3], cpu.pc);
    if (name.ends_with(".rpl")) name.resize(name.size() - 4);
    const auto entry = std::find_if(cafe_libraries_.begin(), cafe_libraries_.end(),
        [&name](const auto& library) { return library.second.name == name; });
    if (entry == cafe_libraries_.end()) return std::nullopt;

    const uint32_t handle = entry->first;
    auto& library = entry->second;
    const uint32_t output = cpu.gpr[4];
    if (library.calling_entry || machine_ == nullptr) {
        memory_.write32(output, 0, cpu.pc);
        cpu.gpr[3] = kModuleNotFound;
        return HleAction::return_to_lr;
    }
    if (library.references != 0 || library.entry == 0) {
        ++library.references;
        memory_.write32(output, handle, cpu.pc);
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    }

    library.calling_entry = true;
    machine_->call_module_entry(cpu, library.entry, handle, kLoad,
        [this, handle, output](CPUContext& caller, uint32_t result) {
            auto& library = cafe_libraries_.at(handle);
            library.calling_entry = false;
            library.references = result == 0 ? 1 : 0;
            memory_.write32(output, result == 0 ? handle : 0, caller.pc);
            caller.gpr[3] = result == 0 ? 0 : kModuleNotFound;
            std::fprintf(stderr, "CAFE_LIBS_ENTRY %s result=%08X\n",
                         library.name.c_str(), result);
        });
    return HleAction::reschedule;
}

std::optional<HleAction> CafeCoreinit::find_cafe_library_export(CPUContext& cpu) {
    const auto entry = cafe_libraries_.find(cpu.gpr[3]);
    if (entry == cafe_libraries_.end()) return std::nullopt;
    const auto& library = entry->second;
    uint32_t address = 0;
    if (library.references != 0) {
        const auto name = read_name(memory_, cpu.gpr[5], cpu.pc);
        const auto& symbols = cpu.gpr[4] != 0 ? library.exports.data :
                                               library.exports.functions;
        if (const auto symbol = symbols.find(name); symbol != symbols.end()) {
            address = symbol->second;
        }
    }
    memory_.write32(cpu.gpr[6], address, cpu.pc);
    cpu.gpr[3] = address == 0 ? kExportNotFound : 0;
    return HleAction::return_to_lr;
}

HleAction CafeCoreinit::release_cafe_library(CPUContext& cpu) {
    const auto entry = cafe_libraries_.find(cpu.gpr[3]);
    if (entry == cafe_libraries_.end()) return HleAction::return_to_lr;
    auto& library = entry->second;
    if (library.references == 0 || --library.references != 0 ||
        library.entry == 0 || machine_ == nullptr) {
        return HleAction::return_to_lr;
    }
    const uint32_t handle = entry->first;
    library.calling_entry = true;
    machine_->call_module_entry(cpu, library.entry, handle, kUnload,
        [this, handle](CPUContext&, uint32_t) {
            cafe_libraries_.at(handle).calling_entry = false;
        });
    return HleAction::reschedule;
}
} // namespace nwii::runtime
