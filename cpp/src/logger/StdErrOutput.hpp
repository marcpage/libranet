#pragma once

#include "StreamOutput.hpp"

namespace logger {

class StdErrOutput : public StreamOutput {
public:
    StdErrOutput();
};

} // namespace logger
