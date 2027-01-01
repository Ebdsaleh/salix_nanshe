#ifndef SALIX_NANSHE_BICP_CXX_LEX_H
#define SALIX_NANSHE_BICP_CXX_LEX_H
// Minimal C++ lexical helpers for segmentation and survey. Not a parser: comments, string,
// character and raw-string literals are recognised so braces inside them are not counted.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::bicp {
// Same length as `bytes`; comment and literal CONTENTS become spaces, newlines are kept.
std::string cxx_blank_literals(std::string_view bytes);
// Brace depth at the start and end of each line, not counting namespace / extern "C" blocks.
void cxx_line_depths(std::string_view bytes, const std::vector<std::uint64_t>& line_starts,
                     std::vector<std::uint32_t>& depth_start, std::vector<std::uint32_t>& depth_end);
} // namespace nanshe::bicp
#endif
