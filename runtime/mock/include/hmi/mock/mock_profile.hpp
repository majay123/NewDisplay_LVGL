#pragma once

#include "hmi/core/command_arbiter.hpp"

#include <map>
#include <string>

namespace hmi::mock {

class MockChairModelProfile final : public core::IChairModelProfile {
public:
    MockChairModelProfile();

    const core::ActionSpec* action(const std::string& action_id) const override;
    bool encode_mock_command(const core::UiActionRequest& request,
                             core::SemanticCommand& command,
                             std::string& error) const override;

    bool configure_freshness(core::UiModel& model, std::string& error) const;
    bool project_capabilities_and_ranges(core::UiModel& model, std::uint64_t now_ms, std::string& error) const;

private:
    std::map<std::string, core::ActionSpec> actions_;
};

}  // namespace hmi::mock
