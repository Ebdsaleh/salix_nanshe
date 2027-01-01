#pragma once
#include "Reservations.h"
#include <map>
#include <sstream>

namespace interop {
// Read only the Backend's bounded machine fields. Reject ambiguous evidence.
// No model text, device descriptions or diagnostics cross the protocol here.
inline bool cudaPlacement(const ModelPolicy &p, unsigned bucket, const std::string &text, bool completed) {
    if (!bucket || bucket != p.cudaKey || !p.gpuLayers || p.gpuLayers > 128 || text.size() > 4096)
        return false;
    std::map<std::string, std::string> fields;
    std::istringstream input(text);
    std::string token;
    while (input >> token) {
        auto pos = token.find('=');
        if (pos != token.npos && !fields.emplace(token.substr(0, pos), token.substr(pos + 1)).second)
            return false;
    }
    const auto layers = std::to_string(p.gpuLayers);
    return fields["requested_gpu_layers"] == layers && fields["configured_gpu_layers"] == layers &&
           fields["cpu_fallback_used"] == "no" && fields["cuda_failure"] == "none" &&
           fields["resident"] == "yes" && fields["cuda_placement_rejected"] == "no" &&
           pciKey(fields["cuda_pci"].c_str()) == bucket &&
           (!completed || (fields["actual_gpu_layers"] == layers &&
                           fields["cuda_prefill_layers"] == layers && fields["cuda_decode_layers"] == layers));
}
} // namespace interop
