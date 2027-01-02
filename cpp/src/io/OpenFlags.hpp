#pragma once

#include <fcntl.h>

namespace io {

// How a folder is opened to walk or write what is beneath it. Only the top one
// may be given through a symlink: elsewhere, one has taken the place of the
// folder that was there.
constexpr int top_folder_flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY;
constexpr int beneath_folder_flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;

} // namespace io
