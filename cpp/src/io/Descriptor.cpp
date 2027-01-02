#include "Descriptor.hpp"

#include <cerrno>
#include <string>
#include <system_error>

#include <unistd.h>

using io::Descriptor;
using std::generic_category;
using std::string;
using std::system_error;

namespace io {

Descriptor::Descriptor(int value) noexcept
    : m_value(value) {}

Descriptor::~Descriptor() {
    if (is_open()) {
        (void)::close(m_value);
    }
}

bool Descriptor::is_open() const noexcept {
    return m_value >= 0;
}

int Descriptor::value() const noexcept {
    return m_value;
}

void Descriptor::release() noexcept {
    m_value = -1;
}

void Descriptor::close(const string& path_text) {
    const auto closed = ::close(m_value);

    // Closed even when it fails.
    m_value = -1;

    if (0 != closed && EINTR != errno) {
        throw system_error(errno, generic_category(), "Cannot write " + path_text);
    }
}

} // namespace io
