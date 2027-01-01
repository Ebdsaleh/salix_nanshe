#pragma once
#include "Resources.h"
#include <memory>

namespace interop {
// Only verified PCI coordinates may separate GPU charges. Unknown shares every bucket.
std::uint32_t pciKey(const char *id) noexcept;
struct DeviceSample {
    Id available = 0, total = 0;
    std::uint32_t key = 0;
};
// One model child owns one non-inheritable kernel lock. Access passes from
// loader to inference worker to connection owner through existing joins.
class Reservation {
    struct State;
    std::unique_ptr<State> state;
    bool retired = false;
    Id acknowledged = 0;
    Id receiptOwner = 0, receiptTurn = 0, receiptExpiry = 0;

  public:
    Reservation();
    ~Reservation();
    Reservation(const Reservation &) = delete;
    Reservation &operator=(const Reservation &) = delete;
    // No allocation of model weights until the combined RAM/device grant.
    void acquire(const ModelPolicy &, const Startup &, Ledger &, const std::function<DeviceSample()> &);
    Limit sample(const ModelPolicy &, const HostUse &, Ledger &);
    // Local governor veto: record observed debt without renewing a grant.
    void withdraw(const HostUse &, const Buffers &) noexcept;
    bool valid() noexcept;
    bool acknowledge(Id ticket) noexcept;
    // Release model capacity after join without extending the receipt deadline.
    Id retireForReceipt(Id turn) noexcept;
    bool consumeReceipt(Id turn) noexcept;
    // Connection owner only, after joining the worker and unloading the model.
    void retire() noexcept;
    static std::string snapshot();
    static bool waiting();
    static std::string contention();
};
} // namespace interop
