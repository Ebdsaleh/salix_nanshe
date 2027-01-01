#include <engine/llama/GpuOffloadPolicy.h>
#include <string>
#include <string_view>
#include <iostream>
using namespace nanshe::engine::llama;
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view s(argv[1]);
    int value = 234;
    const auto accepts = [&](std::string_view input, int expected) {
        value = 234;
        return parse_gpu_layers(input, value) && value == expected;
    };
    const auto rejects = [&](std::string_view input) {
        value = 234;
        return !parse_gpu_layers(input, value) && value == 234;
    };
    bool ok = false;
    if (s == "cpu_zero") ok = accepts("0",0);
    else if (s == "one_layer") ok = accepts("1",1);
    else if (s == "max_layers") ok = accepts("128",128);
    else if (s == "leading_zero") ok = accepts("007",7);
    else if (s == "over_max") ok = rejects("129");
    else if (s == "four_digits") ok = rejects("0000");
    else if (s == "negative") ok = rejects("-1");
    else if (s == "plus") ok = rejects("+7");
    else if (s == "empty") ok = rejects("");
    else if (s == "spaces") ok = rejects(" 2");
    else if (s == "junk") ok = rejects("12x");
    else if (s == "cpu_policy") ok = valid_gpu_policy({0,false});
    else if (s == "cpu_fallback_reject") ok = !valid_gpu_policy({0,true});
    else if (s == "gpu_strict") ok = valid_gpu_policy({12,false});
    else if (s == "gpu_fallback") ok = valid_gpu_policy({12,true});
    else if (s == "invalid_negative_policy") ok = !valid_gpu_policy({-1,false});
    else if (s == "invalid_oversize_policy") ok = !valid_gpu_policy({129,false});
    else return 2;
    if (!ok) { std::cerr << "FAIL: gpu offload policy " << s << '\n'; return 1; }
    std::cout << "PASS: gpu offload policy " << s << '\n';
    return 0;
}
