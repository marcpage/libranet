#pragma once

#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace http {

class Query {
public:
    [[nodiscard]] static Query parse(std::string_view query_string);

    [[nodiscard]] std::optional<std::string_view> first(std::string_view key) const;
    void set(std::string_view key, std::string_view value);

    [[nodiscard]] std::vector<std::string_view> all(std::string_view key) const;
    void add(std::string_view key, std::string_view value);
    void remove(std::string_view key);
    void clear() noexcept;
    [[nodiscard]] bool empty() const noexcept;

    [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& items() const noexcept;

    [[nodiscard]] std::string to_string() const;

    std::string& operator[](std::string_view key);

    friend std::istream& operator>>(std::istream& in_stream, Query& query);
    friend std::ostream& operator<<(std::ostream& out_stream, const Query& query);

    Query() = default;

private:
    std::vector<std::pair<std::string, std::string>> m_parameters;
};

} // namespace http
