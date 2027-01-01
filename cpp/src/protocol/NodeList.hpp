#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "Body.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace protocol {

// A node list (HttpApi §10.6), best first. An endpoint named again keeps its
// first entry.
class NodeList {
public:
    // What it is called in what is thrown and logged.
    static constexpr auto kind = "node list";
    // What holds the nodes, in it and in a list of seeds.
    static constexpr auto nodes_member = "nodes";

    struct Entry {
        std::string endpoint;
        storage::Identifier node_id;

        friend bool operator==(const Entry& left, const Entry& right);
        friend bool operator!=(const Entry& left, const Entry& right);
    };

    using Entries = std::vector<Entry>;

    // JSON, or zlib-compressed JSON of no more than decompressed_limit bytes.
    // An entry that is not valid is left out. Throws std::invalid_argument
    // for a body that is neither, or not an object holding a "nodes" object.
    [[nodiscard]] static NodeList from_body(
        std::string_view body, std::size_t decompressed_limit = types::max_decompressed_list_size);

    // Names own_endpoints first. Throws std::invalid_argument for an endpoint
    // that is not one.
    NodeList(const storage::Identifier& own_id, const std::vector<std::string>& own_endpoints);

    // Unless endpoint is already named. Throws std::invalid_argument for an
    // endpoint that is not one.
    void add(std::string endpoint, storage::Identifier node_id);

    [[nodiscard]] const Entries& entries() const noexcept;
    // Those node_id is named at.
    [[nodiscard]] std::set<std::string> endpoints_of(const storage::Identifier& node_id) const;
    // The entries other does not have, in the order they are in here.
    [[nodiscard]] NodeList without(const NodeList& other) const;

    // The endpoint of entry, in a list received from source_address, as
    // resolved() has it: nothing when it names the sender's machine and
    // source_address is no IP address.
    [[nodiscard]] static std::optional<std::string>
    resolved_endpoint(const Entry& entry, std::string_view source_address);
    // As received from source_address, with each endpoint that names the
    // sender's machine resolved to it (HttpApi §10.2).
    [[nodiscard]] NodeList resolved(std::string_view source_address) const;

    // As JSON, with every entry.
    [[nodiscard]] std::string to_string() const;
    // Less than limit bytes: compressed only when too large, and leaving out
    // the entries at its end that do not fit even then. Throws
    // std::invalid_argument for a limit too small for an empty list.
    [[nodiscard]] Body body(std::size_t limit = Body::max_size) const;

    // By their entries, in order.
    friend bool operator==(const NodeList& left, const NodeList& right);
    friend bool operator!=(const NodeList& left, const NodeList& right);

    NodeList() = default;

private:
    Entries m_entries;
    std::set<std::string> m_endpoints; // Those m_entries name
};

} // namespace protocol
