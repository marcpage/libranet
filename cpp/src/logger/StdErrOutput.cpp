#include "StdErrOutput.hpp"

#include <cstdio> // IWYU pragma: keep (stderr)

#include "StreamOutput.hpp"

namespace logger {

StdErrOutput::StdErrOutput()
    : StreamOutput(stderr, "stderr", Closing::LeaveOpen) {
}

} // namespace logger
