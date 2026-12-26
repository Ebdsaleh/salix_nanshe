// Windows-only NSH1 delivery helper for the model-pipe adapter.
// Keeps the existing NSH1 v1 wire, Error text mapping and cancellation semantics.
// Does not add a Stop command, NSH2 endpoint, or portable-core change.
#ifndef SALIX_NANSHE_NSH1_DELIVERY_V1_H
#define SALIX_NANSHE_NSH1_DELIVERY_V1_H

#ifndef _WIN32
#error NansheNsh1DeliveryV1 is Windows-only.
#endif

#include <core/GenerationTurn.h>
#include <core/InferenceWorker.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>

namespace nanshe::platform::windows::nsh1_v1 {

inline constexpr std::size_t kStoreBytes = 16384;
inline constexpr std::size_t kMarkerReserveBytes = 192;
inline constexpr std::uint64_t kPipeTurnDeadlineMs = 240000;

// Reserve footer and incomplete-marker room without wrapping size_t.
inline std::size_t reserved_body_cap(std::size_t store_bytes,
                                     std::size_t footer_bytes,
                                     std::size_t marker_reserve_bytes) noexcept {
    if (footer_bytes >= store_bytes) return 0;
    const std::size_t after_footer = store_bytes - footer_bytes;
    if (marker_reserve_bytes >= after_footer) return 0;
    return after_footer - marker_reserve_bytes;
}

inline bool delivers_payload(const nanshe::core::InferenceWorker::Result& result) noexcept {
    return result.code == nanshe::core::InferenceWorker::ResultCode::Completed;
}

// Wait until the accepted ticket settles or the absolute pipe deadline.
// On deadline, cooperatively cancel that ticket only, then take the truthful
// terminal result. A turn that completed before the cancel is observed stays
// Completed. This is not an NSH1 Stop command.
inline nanshe::core::InferenceWorker::Result wait_bound(
    nanshe::core::InferenceWorker& worker,
    nanshe::core::InferenceWorker::Ticket& ticket,
    std::uint64_t deadline_ms) {
    const auto ready_now = [&]() {
        return ticket.result.wait_for(std::chrono::milliseconds(0)) ==
               std::future_status::ready;
    };
    if (!ready_now()) {
        const std::uint64_t now = nanshe::core::SteadyMonoClock().now_ms();
        if (deadline_ms > now) {
            const auto remain = deadline_ms - now;
            const auto slice = remain > 0x7fffffffULL ? 0x7fffffffULL : remain;
            (void)ticket.result.wait_for(std::chrono::milliseconds(slice));
        }
        if (!ready_now()) {
            (void)worker.cancel(ticket.instance, ticket.id);
        }
    }
    return ticket.result.get();
}

} // namespace nanshe::platform::windows::nsh1_v1

#endif
