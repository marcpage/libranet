#include "StdErrOutput.hpp"

#include <cstdio>

#include "StreamOutput.hpp"

namespace logger {

StdErrOutput::StdErrOutput()
    : StreamOutput(stderr, "stderr", Closing::LeaveOpen) {
}

} // namespace logger
