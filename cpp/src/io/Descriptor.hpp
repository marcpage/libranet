#pragma once

#include <string>

namespace io {

// An open file or folder, closed when this is destroyed.
class Descriptor {
public:
    // Takes over value, as open() gives it: negative when nothing was opened.
    explicit Descriptor(int value) noexcept;
    ~Descriptor();

    [[nodiscard]] bool is_open() const noexcept;
    [[nodiscard]] int value() const noexcept;
    // Leaves it to the caller to close.
    void release() noexcept;
    // Throws std::system_error, naming what is open as path_text, when the last
    // of it cannot be written, as some filesystems only then say.
    void close(const std::string& path_text);

    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    Descriptor(Descriptor&&) = delete;
    Descriptor& operator=(Descriptor&&) = delete;

private:
    int m_value;
};

} // namespace io
