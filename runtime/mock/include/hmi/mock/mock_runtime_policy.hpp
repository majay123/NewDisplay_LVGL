#pragma once

#include "hmi/core/ui_model.hpp"

#include <cstdint>
#include <string>

namespace hmi::mock {

class MockRuntimePolicy {
public:
    bool project_availability(core::UiModel& model,
                              std::uint64_t now_ms,
                              std::string& error) const;
};

}  // namespace hmi::mock
