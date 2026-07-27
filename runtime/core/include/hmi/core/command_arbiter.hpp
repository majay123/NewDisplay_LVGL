#pragma once

#include "hmi/core/ui_model.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace hmi::core {

class IChairModelProfile {
public:
    virtual ~IChairModelProfile() = default;
    virtual const ActionSpec* action(const std::string& action_id) const = 0;
    virtual bool encode_mock_command(const UiActionRequest& request,
                                     SemanticCommand& command,
                                     std::string& error) const = 0;
};

class CommandArbiter {
public:
    using TransportSend = std::function<bool(const SemanticCommand&, std::string&)>;

    CommandArbiter(UiModel& model, const IChairModelProfile& profile, TransportSend send);

    bool submit(const std::string& action_id,
                std::map<std::string, Value> arguments,
                std::string origin,
                std::uint64_t now_ms,
                std::string& error);

    void on_model_updated(std::uint64_t now_ms);
    void tick(std::uint64_t now_ms);
    void release_all_holds(std::uint64_t now_ms, const std::string& reason);

    bool customer_action_allowed(const std::string& action_id) const;
    const ActionSpec* action_spec(const std::string& action_id) const;
    std::size_t active_count() const { return active_.size(); }

private:
    struct ActiveRequest {
        UiActionRequest request;
        ActionSpec spec;
        std::string pending_field;
    };

    struct ActiveHold {
        std::string release_action;
        std::uint64_t deadline_ms{0};
    };

    bool validate_request(const ActionSpec& spec,
                          const std::map<std::string, Value>& arguments,
                          std::string& error) const;
    bool dispatch(UiActionRequest request, const ActionSpec& spec, std::string& error);
    bool confirmation_matches(const ActiveRequest& active) const;
    void finish(const std::string& target_key,
                RequestState state,
                const std::string& error_text,
                std::uint64_t now_ms);
    void dispatch_deferred(const std::string& target_key, std::uint64_t now_ms);

    UiModel& model_;
    const IChairModelProfile& profile_;
    TransportSend send_;
    std::map<std::string, ActiveRequest> active_;
    std::map<std::string, UiActionRequest> deferred_;
    std::map<std::string, ActiveHold> active_holds_;
    std::uint64_t next_request_id_{1};
};

}  // namespace hmi::core
