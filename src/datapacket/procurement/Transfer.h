#pragma once
#include "ScanAdmission.h"

namespace ap1 {
// Validate the entire frozen set before transmitting any cargo. The caller
// owns the authenticated transport, grant lifecycle and journal callbacks.
void transmit(Order, const D& offer, Snapshots, const std::vector<Origin>&,
              std::uint32_t chunk, const Policy&,
              const std::function<void(const Segment&)>& send,
              const std::function<void(const EndSet&)>& end, ScanBatch* scans = nullptr);

class AdmittedSet {
    friend class Receiver;
    Binding binding_;
    Snapshots data_;
    explicit AdmittedSet(const Binding&, Snapshots&&);
public:
    AdmittedSet(const AdmittedSet&) = delete;
    AdmittedSet& operator=(const AdmittedSet&) = delete;
    ~AdmittedSet();
    Snapshots consume(const Binding&);
};

// Failure, completion and abort are all terminal. The receiver never offers a
// partial read, path or parser interface. Destruction drops unconsumed bytes.
class Receiver {
    Order order_;
    D manifest_, offer_;
    std::uint32_t chunk_, index_ = 0, segments_ = 0, bytes_ = 0, spare_ = 0;
    Policy policy_;
    Snapshots data_;
    std::size_t current_ = 0;
    bool closed_ = false;
public:
    Receiver(const Order&, const D& offer, std::uint32_t chunk, Policy);
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    ~Receiver();
    void accept(const Segment&);
    std::size_t current() const noexcept { return current_; }
    AdmittedSet finish(const EndSet&, const std::function<void()>& sealed = {},
                       ScanBatch* scans = nullptr);
    void abort() noexcept;
};
} // namespace ap1
