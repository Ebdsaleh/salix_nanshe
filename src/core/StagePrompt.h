#ifndef SALIX_NANSHE_STAGE_PROMPT_H
#define SALIX_NANSHE_STAGE_PROMPT_H
// Internal BICP stage-descriptor seam (DOT NANSHE-BICP-DOT-DESIGN-M01). A stage turn is a
// separate, stateless model call: a TRUSTED fixed system instruction plus a bounded user
// message that carries literal source data materialised by the BICP coordinator from
// admitted snapshots. It never enters the conversation history and is not reachable from
// NSH1, the pipe or any public prompt path: those keep the 1,024-byte admission unchanged.
// The real limit is still the model context: the engine plans on actual tokens and refuses
// a stage that does not fit. Segmentation does not enlarge the native context window.
#include <cstddef>

namespace nanshe::core {
inline constexpr std::size_t kMaxStageSystemBytes = 512;
inline constexpr std::size_t kMaxStageUserBytes = 4096;
} // namespace nanshe::core
#endif
