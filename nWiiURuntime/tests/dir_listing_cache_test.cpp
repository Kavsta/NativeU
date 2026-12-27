// nxboot3: DirListingCache (runtime/dir_listing_cache.h), synthetic listings.
#include "runtime/dir_listing_cache.h"

#include <cstdio>
#include <cstdlib>

using nwii::runtime::DirListingCache;

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    int lists = 0;
    const DirListingCache::Lister lister = [&](const std::string& dir) -> std::optional<std::vector<std::string>> {
        ++lists;
        if (dir == "/c/Model") return std::vector<std::string>{"Body.bfres", "TEX", "body.BFRES"};
        if (dir == "/c/Empty") return std::vector<std::string>{};
        return std::nullopt;
    };
    DirListingCache c(3);
    require(c.find_ci("/c/Model", "tex", lister) == std::string("TEX"), "case-insensitive match");
    require(c.find_ci("/c/Model", "body.BFRES", lister) == std::string("body.BFRES"), "exact case wins");
    require(c.find_ci("/c/Model", "BODY.bfres", lister) == std::string("Body.bfres"), "first listed variant");
    require(!c.find_ci("/c/Model", "nope", lister), "negative answer");
    require(lists == 1, "one listing for four lookups");
    require(c.stats().listings == 1 && c.stats().hits == 3 && c.stats().negative == 1, "stats");
    require(!c.find_ci("/c/Missing", "x", lister) && !c.find_ci("/c/Missing", "y", lister), "unlistable dir");
    require(lists == 2, "unlistable dir remembered");
    require(!c.find_ci("/c/Empty", "x", lister), "empty dir");
    require(c.size() == 3, "three dirs cached");
    c.find_ci("/c/Other", "x", lister);  // over the cap: cleared, then holds one
    require(c.size() == 1, "cap clears");
    c.find_ci("/c/Model", "tex", lister);
    require(lists == 5, "relisted after clear");
    c.clear();
    require(c.size() == 0, "clear");
    std::puts("dir_listing_cache_test OK");
    return 0;
}
