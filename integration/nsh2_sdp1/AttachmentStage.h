#pragma once
#include "Turn.h"

namespace interop {
ap1::D digestModel(const std::filesystem::path &, Id size, const Startup &);
void verifyFormatting(const ap1::Stage &, const std::string &chatTemplate);
void recordEvaluation(Turn &, const core::GenerationResult &, const core::ResidentBudget &);
} // namespace interop
