#pragma once
#include "Resources.h"
#include <memory>

namespace interop {
// One model child owns one non-inheritable kernel lock. Access passes from
// loader to inference worker to connection owner through existing joins.
class Reservation {
    struct State;
    std::unique_ptr<State> state;

  public:
    Reservation();
    ~Reservation();
    Reservation(const Reservation &) = delete;
    Reservation &operator=(const Reservation &) = delete;
    Limit sample(const ModelPolicy &, const HostUse &, const Ledger &);
    bool valid() noexcept;
    static std::string snapshot();
};
} // namespace interop
