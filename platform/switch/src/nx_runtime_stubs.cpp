// nxm2: the DSU (cemuhook UDP motion) client is left out of the Switch build; the renderer header still
// references it. msl_convert.cpp is built with NWIIU_NO_SPIRV_CROSS (SPIR-V helpers only).
#include "runtime/dsu_controller.h"

#include <cstdlib>
#include <cstring>

namespace nwii::runtime {

DsuController::~DsuController() = default;
void DsuController::initialize(const char*) {}
VpadInput DsuController::read() { return state_; }

}  // namespace nwii::runtime
