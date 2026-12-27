#pragma once

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "Request.hpp"
#include "Response.hpp"
#include "ResponseCode.hpp"
#include "types/Json.hpp"

namespace http {

// Problem details (RFC 9457), the body of every error answer (HttpApi §17).
// One with no type is about:blank (RFC 9457 §4.2.1).
// cppcheck-suppress noConstructor
class Problem {
public:
    // The problem types HttpApi §17.2 defines.
    enum class Type : std::uint8_t {
        InvalidContentAddress,
        InvalidSearchPrefix,
        ContentUnavailable,
        ContentTooLarge,
        SignatureRequired,
        InvalidSignature,
        InvalidList,
        CredentialRequired,
        InvalidRequest,
        UnusableBundle,
        BundleAuthenticationRequired,
        SessionRequired,
        InvalidBundleSignature,
        WrongKey,
    };

    static constexpr std::string_view content_type = "application/problem+json";

    // Each throws std::invalid_argument for a status that is not an error, or
    // a type that names none.
    Problem(ResponseCode::Status status, std::string detail);
    Problem(Type type, ResponseCode::Status status, std::string detail);

    [[nodiscard]] std::optional<Type> type() const noexcept;
    [[nodiscard]] std::string type_uri() const;
    [[nodiscard]] std::string_view title() const;
    [[nodiscard]] ResponseCode::Status status() const noexcept;
    [[nodiscard]] const std::string& detail() const noexcept;

    [[nodiscard]] types::Json to_json() const;
    void answer(Response& response) const;

    // With 404, for a path no resource is at.
    static void answer_not_found(Response& response);
    // With 405, naming in Allow the methods the path does take (HttpApi
    // §4, RFC 9110 §15.5.6).
    static void answer_method_not_allowed(const Request& request,
                                          std::initializer_list<std::string_view> allowed,
                                          Response& response);
    // With 503, for content the node lacks and looks for, telling the client
    // to ask again after retry_after_ms, rounded up to the second (HttpApi
    // §5.2).
    static void answer_unavailable(std::string detail, std::chrono::milliseconds retry_after_ms,
                                   Response& response);

private:
    // What HttpApi §17.2 says of a problem type.
    struct Definition {
        std::string_view name; // The last segment of its URI
        std::string_view title;
    };

    static constexpr std::string_view about_blank = "about:blank";
    static constexpr std::string_view type_base = "https://libranet.org/problems/";

    std::optional<Type> m_type;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    ResponseCode::Status m_status;
    std::string m_detail;

    [[nodiscard]] static ResponseCode::Status _checked(ResponseCode::Status status);
    [[nodiscard]] static Type _checked(Type type);
    [[nodiscard]] static Definition _definition(Type type);
};

} // namespace http
