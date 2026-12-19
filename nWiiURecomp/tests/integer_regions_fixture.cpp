#include "integer_regions_program.h"
#include "nwiiu/recomp/native_generator.h"

#include <cstdlib>
#include <fstream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ofstream file(argv[1]);
    for (bool enabled : {false, true}) {
        setenv("NWIIU_INTEGER_REGIONS", enabled ? "1" : "0", 1);
        for (bool batch : {false, true}) {
            nwiiu::recomp::NativeBlockOptions options;
            options.batch_accounting = batch;
            std::string name = enabled ? "checked" : "scalar";
            name += batch ? "_batch" : "_plain";
            const auto body = nwiiu::recomp::generate_native_block(
                name, integer_test::text, integer_test::words, {}, options);
            if ((body.find("integer_region::transfer") != std::string::npos) != enabled)
                return 1;
            file << body << '\n';
        }
    }
    file.close();
    return file ? 0 : 1;
}
