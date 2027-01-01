#include "Transfer.h"

#include <datapacket/RetrievalPipeline.h>
#include <algorithm>
#include <utility>

namespace ap1 {
namespace {
void discard(Snapshots& files) noexcept {
    for (auto& file : files) std::fill(file.begin(),file.end(),std::uint8_t{0});
    files.clear();
}
D validate(const Order& order, const D& offer, std::uint32_t chunk, const Policy& policy) {
    policy.poll();
    if ((order.policy == scanPolicy) != policy.requiredScan) throw Error("POLICY");
    if (offer == D{}) throw Error("BINDING");
    if (chunk < 4096 || chunk > 16384) throw Error("SIZE");
    return hash(encode(order)); // checks aggregate/per-item sizes and order invariants
}
} // namespace

void transmit(Order order, const D& offer, Snapshots files,
              const std::vector<Origin>& origins, std::uint32_t chunk,
              const Policy& policy, const std::function<void(const Segment&)>& send,
              const std::function<void(const EndSet&)>& end, ScanBatch* scans) {
    const auto manifest = validate(order, offer, chunk, policy);
    if (files.size() != order.items.size() || origins.size() != files.size())
        throw Error("SET_INCOMPLETE");
    if (!send || !end) throw Error("IO");
    for (std::size_t i = 0; i < files.size(); ++i)
        senderGate(order.items[i], files[i], origins[i], policy);
    if (policy.requiredScan != (scans != nullptr)) throw Error("POLICY");
    if (scans) scans->consume(order, files, 0);
    EndSet final{order.binding, manifest, offer};
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        Segment s{order.binding, manifest, offer, order.items[i].id, 0, 0, {}};
        while (s.offset < file.size()) {
            policy.poll();
            if (++final.segmentCount > 264) throw Error("SIZE");
            auto next = std::min(static_cast<std::uint32_t>(file.size()), s.offset + chunk);
            while (next < file.size() && (file[next] & 0xc0) == 0x80) --next;
            s.chunk.assign(file.begin() + s.offset, file.begin() + next);
            send(s);
            policy.poll();
            final.totalBytes += next - s.offset;
            ++s.index;
            s.offset = next;
        }
    }
    policy.poll();
    end(final);
    policy.poll();
}

AdmittedSet::AdmittedSet(const Binding& b, Snapshots&& files)
    : binding_(b), data_(std::move(files)) {}
AdmittedSet::~AdmittedSet() { discard(data_); }
Snapshots AdmittedSet::consume(const Binding& b) {
    if (data_.empty()) throw Error("REPLAY");
    if (b != binding_) {
        discard(data_);
        throw Error("BINDING");
    }
    return std::exchange(data_, {});
}

Receiver::Receiver(const Order& order, const D& offer, std::uint32_t chunk, Policy policy)
    : order_(order), manifest_(validate(order, offer, chunk, policy)), offer_(offer),
      chunk_(chunk), policy_(std::move(policy)), data_(order.items.size()) {
    for (std::size_t i = 0; i < data_.size(); ++i) data_[i].reserve(order_.items[i].maxBytes);
}
Receiver::~Receiver() { abort(); }
void Receiver::abort() noexcept {
    closed_ = true;
    discard(data_);
}

void Receiver::accept(const Segment& s) {
    if (closed_) throw Error("REPLAY");
    try {
        policy_.poll();
        if (s.binding != order_.binding || s.manifest != manifest_ || s.offer != offer_)
            throw Error("BINDING");
        if (current_ == data_.size() || segments_ >= 264) throw Error("SEQUENCE");
        auto& file = data_[current_];
        const auto& item = order_.items[current_];
        if (s.id != item.id || s.index != index_ || s.offset != file.size()) throw Error("SEQUENCE");
        if (s.chunk.empty() || s.chunk.size() > chunk_ || s.chunk.size() > item.maxBytes - file.size())
            throw Error("SIZE");
        if (!salix::datapacket::passive_utf8_text(s.chunk)) throw Error("UTF8");
        // For a short nonfinal segment the next scalar must not have fit.
        // Checking each chunk independently also excludes a split scalar.
        const auto first = s.chunk.front();
        const unsigned width = first < 0x80 ? 1u : first < 0xe0 ? 2u : first < 0xf0 ? 3u : 4u;
        if (spare_ >= width) throw Error("SEQUENCE");
        file.insert(file.end(), s.chunk.begin(), s.chunk.end());
        ++segments_;
        ++index_;
        bytes_ += static_cast<std::uint32_t>(s.chunk.size());
        if (file.size() == item.maxBytes) {
            ++current_;
            index_ = spare_ = 0;
        } else {
            spare_ = chunk_ - static_cast<std::uint32_t>(s.chunk.size());
            if (spare_ > 3) throw Error("SEQUENCE");
        }
        policy_.poll();
    } catch (...) {
        abort();
        throw;
    }
}

AdmittedSet Receiver::finish(const EndSet& end, const std::function<void()>& sealed, ScanBatch* scans) {
    if (closed_) throw Error("REPLAY");
    closed_ = true;
    try {
        policy_.poll();
        if (end.binding != order_.binding || end.manifest != manifest_ || end.offer != offer_)
            throw Error("BINDING");
        if (current_ != data_.size() || end.totalBytes != bytes_ || end.segmentCount != segments_)
            throw Error("SET_INCOMPLETE");
        for (current_ = 0; current_ < data_.size(); ++current_) {
            policy_.poll();
            if (hash(data_[current_]) != *order_.items[current_].expectedHash) throw Error("HASH");
        }
        policy_.poll();
        if (sealed) sealed();
        if (data_.empty()) throw Error("CANCEL");
        if (policy_.requiredScan != (scans != nullptr)) throw Error("POLICY");
        for (current_ = 0; current_ < data_.size(); ++current_) {
            gate(order_.items[current_], data_[current_], policy_);
            if (scans) scans->inspect(order_, current_, data_[current_], policy_);
        }
        if (scans) scans->consume(order_, data_, 1);
        policy_.poll();
        return AdmittedSet(order_.binding, std::move(data_));
    } catch (...) {
        abort();
        throw;
    }
}
} // namespace ap1
