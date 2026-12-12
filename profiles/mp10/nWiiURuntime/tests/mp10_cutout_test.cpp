#include "runtime/mp10_cutout.h"
#include "test_support.h"

using namespace nwii::runtime;

int main() {
    const std::string layout = "uvec4 texture_map[8]; };\n";
    const std::string pixels = "void main() {\n  outColor0 = vec4(0.5);\n";
    const auto base = layout + pixels + "}\n";
    const std::string upgraded = "uvec4 texture_map[8]; vec4 alphaRef; };\n";
    for (auto op : {4u, 6u}) {
        const auto generated = mp10_cutout_source(base, op);
        test::require(generated == upgraded + pixels + latte_alpha_discard(op) + "}\n",
                      "predicted and live source must agree");
        test::require(mp10_cutout_source(generated, op).empty(), "no second upgrade");
    }
    test::require(mp10_cutout_source(layout + "void main() {\n}\n", 7) ==
                  upgraded + "void main() {\n}\n", "no comparison without color output");
    test::require(mp10_cutout_source("void main() {}\n", 4).empty() &&
                  mp10_cutout_source(base, 7).empty() &&
                  mp10_cutout_source(base, 2).empty() &&
                  mp10_cutout_source(base.substr(0, base.size() - 3), 4).empty(),
                  "unknown shaders and operations require live translation");
}
