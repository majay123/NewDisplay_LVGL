#pragma once

#include "hmi/core/types.hpp"
#include "hmi/core/ui_model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hmi::mock {

class MockMainboard {
public:
    core::UiModelPatch initial_state(std::uint64_t now_ms) const;
    bool accept(const core::SemanticCommand& command, std::uint64_t now_ms, std::string& error);
    std::vector<core::UiModelPatch> tick(std::uint64_t now_ms);
    void set_drop_reports(bool enabled) { drop_reports_ = enabled; }

private:
    struct ScheduledPatch {
        std::uint64_t due_ms{0};
        core::UiModelPatch patch;
    };

    std::vector<ScheduledPatch> scheduled_;
    bool drop_reports_{false};
};

}  // namespace hmi::mock
