#include <datapacket/RestrictedFetchBudget.h>
#include <iostream>
#include <limits>
#include <string>
using namespace salix::datapacket;
namespace {
bool run(const std::string& name) {
    RestrictedFetchBudget b;
    RestrictedFetchLimits limits;
    if (name == "happy")
        return b.begin(32, limits, 100) && b.connected(200) &&
               b.chunk(5, 201) && b.chunk(4, 202) && b.finish(203) &&
               b.finished() && b.accepted_bytes() == 9 && b.redirects() == 0;
    if (name == "invalid_zero") return !b.begin(0, limits, 100) && b.failed();
    if (name == "invalid_large") return !b.begin(RestrictedMaxItemBytes + 1, limits, 100);
    if (name == "invalid_limits") {
        limits.max_bytes = RestrictedMaxItemBytes + 1;
        return !b.begin(42, limits, 100);
    }
    if (name == "invalid_timeout") {
        limits.connect_timeout_ms = 11000; limits.total_timeout_ms = 10000;
        return !b.begin(42, limits, 100);
    }
    if (name == "invalid_redirect_limit") {
        limits.max_redirects = 5;
        return !b.begin(42, limits, 100);
    }
    if (name == "before_connect")
        return b.begin(42, limits, 100) && !b.chunk(1, 101) && b.failed();
    if (name == "connect_timeout")
        return b.begin(42, limits, 100) && !b.connected(10101) && b.failed();
    if (name == "total_timeout")
        return b.begin(42, limits, 100) && b.connected(101) &&
               !b.chunk(1, 30101) && b.failed();
    if (name == "clock_backwards")
        return b.begin(42, limits, 100) && !b.connected(99) && b.failed();
    if (name == "chunk_over_declared")
        return b.begin(4, limits, 100) && b.connected(101) &&
               b.chunk(3, 102) && !b.chunk(2, 103) &&
               b.accepted_bytes() == 3 && b.failed();
    if (name == "chunk_overflow")
        return b.begin(4, limits, 100) && b.connected(101) &&
               !b.chunk(std::numeric_limits<std::size_t>::max(), 102) && b.failed();
    if (name == "zero_chunk")
        return b.begin(4, limits, 100) && b.connected(101) &&
               !b.chunk(0, 102) && b.failed();
    if (name == "empty_finish")
        return b.begin(4, limits, 100) && b.connected(101) &&
               !b.finish(102) && b.failed();
    if (name == "cancelled")
        return b.begin(4, limits, 100) && b.connected(101) &&
               !b.chunk(1, 102, true) && b.failed();
    if (name == "redirect_limit") {
        if (!b.begin(4, limits, 100) || !b.connected(101)) return false;
        for (unsigned n = 0; n < 4; ++n)
            if (!b.redirect(102 + n * 2) || !b.connected(103 + n * 2)) return false;
        return !b.redirect(111) && b.failed() && b.redirects() == 4;
    }
    if (name == "redirect_unconnected")
        return b.begin(4, limits, 100) && !b.redirect(101) && b.failed();
    if (name == "redirect_with_body")
        return b.begin(4, limits, 100) && b.connected(101) &&
               b.chunk(1, 102) && !b.redirect(103) && b.failed();
    if (name == "redirect_connect_timeout")
        return b.begin(4, limits, 100) && b.connected(101) &&
               b.redirect(102) && !b.connected(10103) && b.failed();
    if (name == "sticky_failure")
        return b.begin(4, limits, 100) && !b.chunk(1, 101) &&
               !b.connected(102) && !b.begin(4, limits, 103) && b.failed();
    if (name == "duplicate_begin")
        return b.begin(4, limits, 100) && !b.begin(4, limits, 100) && b.failed();
    if (name == "post_finish")
        return b.begin(4, limits, 100) && b.connected(101) &&
               b.chunk(1, 102) && b.finish(103) && !b.chunk(1, 104) && b.failed();
    if (name == "configured_cap") {
        limits.max_bytes = 2;
        return b.begin(4, limits, 100) && b.connected(101) &&
               b.chunk(2, 102) && !b.chunk(1, 103) && b.accepted_bytes() == 2;
    }
    if (name == "zero_redirects") {
        limits.max_redirects = 0;
        return b.begin(4, limits, 100) && b.connected(101) &&
               !b.redirect(102) && b.failed();
    }
    return false;
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    if (!run(argv[1])) { std::cerr << "FAIL restricted budget " << argv[1] << '\n'; return 1; }
    std::cout << "PASS restricted budget " << argv[1] << '\n';
    return 0;
}
