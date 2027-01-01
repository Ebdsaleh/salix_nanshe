#pragma once
#include "Records.h"
#include <memory>

namespace ap1 {
// One actor/order, exclusive creation. No continuation of an interrupted attempt.
class Journal {
public:
    Journal(const std::string& privateDirectory, const Binding& binding, const D& manifest,
            std::uint8_t actor);
    ~Journal();
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;

    D add(const std::string& event, const std::string& reason = "OK",
          std::optional<U> item = {}, std::optional<std::uint64_t> bytes = {},
          std::optional<D> digest = {}, std::optional<D> detail = {});
    D head() const;
    bool matches(const Binding&, const D& manifest, std::uint8_t actor) const;
    static void maintain(const std::string& privateDirectory);
    void seal(const Bytes& terminalReport);

    // Private scan metadata only, never cargo. The next append must be a
    // Scan event with this item and the returned digest in its detail field.
    D recordScan(const U& item, const Bytes& evidence);
    // Verified terminal readback is historical evidence only, not a grant.
    static std::optional<Bytes> scanRecord(const std::string& privateDirectory,
                                            const Binding&, const D& manifest,
                                            std::uint8_t actor, const U& item);

    // Reconciliation preserves original bytes and isolates torn suffixes.
    // Only an exact durable terminal projection may be
    // returned. Missing or unsettled orders give nullopt; never repeat inference.
    static std::optional<Report> recover(const std::string& privateDirectory,
                                         const Binding&, const D&, std::uint8_t actor);
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace ap1
