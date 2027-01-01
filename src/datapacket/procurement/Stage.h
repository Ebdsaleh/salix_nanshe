#pragma once
#include "Gate.h"

namespace ap1 {
struct Stage {
    std::string system, text;
    D coverage{};
};

// Production callers must supply the exact set consumed from this binding.
// The sender may independently compose for preflight before transmitting.
Stage compose(const Order&, const Snapshots&, const std::string& question);
D stageDigest(const Stage&);
void checkTemplate(const Stage&, const std::string& formatted);
void verifyProof(const Stage&, const Proof&, const U& call, const D& model,
                 std::uint32_t context, std::uint32_t maximumOutput, bool uncertain);
} // namespace ap1
