#include "hmi/core/command_arbiter.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace hmi::core {

namespace {

Value desired_value_for(const ActionSpec& spec, const UiActionRequest& request) {
    if (!std::holds_alternative<std::monostate>(spec.confirmation_fixed_value)) {
        return spec.confirmation_fixed_value;
    }
    if (!spec.confirmation_argument.empty()) {
        const auto it = request.arguments.find(spec.confirmation_argument);
        if (it != request.arguments.end()) {
            if (!spec.confirmation_value_map.empty() && std::holds_alternative<std::string>(it->second)) {
                const auto mapped = spec.confirmation_value_map.find(std::get<std::string>(it->second));
                if (mapped != spec.confirmation_value_map.end()) {
                    return mapped->second;
                }
            }
            return it->second;
        }
    }
    if (request.arguments.size() == 1U) {
        return request.arguments.begin()->second;
    }
    return Value{};
}

}  // namespace

CommandArbiter::CommandArbiter(UiModel& model,
                               const IChairModelProfile& profile,
                               TransportSend send)
    : model_(model), profile_(profile), send_(std::move(send)) {}

bool CommandArbiter::submit(const std::string& action_id,
                            std::map<std::string, Value> arguments,
                            std::string origin,
                            std::uint64_t now_ms,
                            std::string& error) {
    const auto* spec = profile_.action(action_id);
    if (spec == nullptr) {
        error = "unsupported semantic action: " + action_id;
        return false;
    }
    if (!validate_request(*spec, arguments, error)) {
        return false;
    }

    UiActionRequest request;
    request.request_id = next_request_id_++;
    request.action_id = action_id;
    request.kind = spec->kind;
    request.arguments = std::move(arguments);
    request.target_key = spec->target_key;
    request.origin = std::move(origin);
    request.created_at_ms = now_ms;
    request.deadline_ms = now_ms + spec->timeout_ms;

    const auto active_it = active_.find(spec->target_key);
    if (active_it != active_.end()) {
        if (spec->kind == ActionKind::Release && active_it->second.spec.kind == ActionKind::Hold) {
            finish(spec->target_key, RequestState::Cancelled, "hold released", now_ms);
            const bool sent = dispatch(std::move(request), *spec, error);
            if (sent) {
                active_holds_.erase(spec->target_key);
            }
            return sent;
        }
        if (spec->coalesce_keep_last) {
            deferred_[spec->target_key] = std::move(request);
            const auto desired = desired_value_for(*spec, deferred_.at(spec->target_key));
            if (!spec->confirmation_field.empty() && model_.has_field(spec->confirmation_field)) {
                std::string model_error;
                if (!model_.set_request_state(spec->confirmation_field, true, desired,
                                              RequestState::Queued, {}, model_error)) {
                    error = model_error;
                    return false;
                }
            }
            return true;
        }
        error = "target already has an unconfirmed request: " + spec->target_key;
        return false;
    }

    const bool sent = dispatch(std::move(request), *spec, error);
    if (sent && spec->kind == ActionKind::Release) {
        active_holds_.erase(spec->target_key);
    }
    return sent;
}

void CommandArbiter::on_model_updated(std::uint64_t now_ms) {
    std::vector<std::string> confirmed;
    for (const auto& [target_key, active] : active_) {
        if (active.spec.confirmation_policy == ConfirmationPolicy::StateMatch &&
            confirmation_matches(active)) {
            confirmed.push_back(target_key);
        }
    }
    for (const auto& target_key : confirmed) {
        finish(target_key, RequestState::Confirmed, {}, now_ms);
    }
}

void CommandArbiter::tick(std::uint64_t now_ms) {
    model_.mark_stale(now_ms);
    std::vector<std::string> timed_out;
    for (const auto& [target_key, active] : active_) {
        if (now_ms >= active.request.deadline_ms) {
            timed_out.push_back(target_key);
        }
    }
    for (const auto& target_key : timed_out) {
        const auto active = active_.at(target_key);
        if (active.spec.kind == ActionKind::Hold && !active.spec.paired_release_action.empty()) {
            std::string ignored;
            submit(active.spec.paired_release_action, {}, "runtime_timeout_release", now_ms, ignored);
        } else {
            finish(target_key, RequestState::Timeout, "business confirmation timeout", now_ms);
        }
    }

    std::vector<std::string> expired_holds;
    for (const auto& [target_key, hold] : active_holds_) {
        if (now_ms >= hold.deadline_ms) {
            expired_holds.push_back(target_key);
        }
    }
    for (const auto& target_key : expired_holds) {
        const auto it = active_holds_.find(target_key);
        if (it == active_holds_.end()) {
            continue;
        }
        const auto release_action = it->second.release_action;
        std::string ignored;
        submit(release_action, {}, "runtime_hold_deadline_release", now_ms, ignored);
    }
}

void CommandArbiter::release_all_holds(std::uint64_t now_ms, const std::string& reason) {
    const auto releases = active_holds_;
    for (const auto& [target_key, hold] : releases) {
        if (active_.count(target_key) != 0U) {
            finish(target_key, RequestState::Cancelled, reason, now_ms);
        }
        std::string ignored;
        submit(hold.release_action, {}, "runtime_safe_release", now_ms, ignored);
    }
}

bool CommandArbiter::customer_action_allowed(const std::string& action_id) const {
    const auto* spec = action_spec(action_id);
    return spec != nullptr && spec->exposure == Exposure::CustomerUi;
}

const ActionSpec* CommandArbiter::action_spec(const std::string& action_id) const {
    return profile_.action(action_id);
}

bool CommandArbiter::validate_request(const ActionSpec& spec,
                                      const std::map<std::string, Value>& arguments,
                                      std::string& error) const {
    if (spec.exposure != Exposure::CustomerUi) {
        error = "action is not exposed to customer UI: " + spec.id;
        return false;
    }
    if (arguments.size() != spec.arguments.size()) {
        error = "action argument count mismatch: " + spec.id;
        return false;
    }
    for (const auto& [name, argument_spec] : spec.arguments) {
        const auto it = arguments.find(name);
        if (it == arguments.end()) {
            error = "missing action argument: " + name;
            return false;
        }
        if (!value_matches_argument(it->second, argument_spec)) {
            error = "action argument violates schema/range: " + name;
            return false;
        }
    }
    for (const auto& precondition : spec.boolean_preconditions) {
        if (precondition == "always") {
            continue;
        }
        const auto* field = model_.find(precondition);
        if (field == nullptr || field->quality != Quality::Valid ||
            !std::holds_alternative<bool>(field->reported_value) ||
            !std::get<bool>(field->reported_value)) {
            error = "action precondition is false or untrusted: " + precondition;
            return false;
        }
    }
    return true;
}

bool CommandArbiter::dispatch(UiActionRequest request, const ActionSpec& spec, std::string& error) {
    SemanticCommand command;
    if (!profile_.encode_mock_command(request, command, error)) {
        return false;
    }

    const Value desired = desired_value_for(spec, request);
    if (!spec.confirmation_field.empty() && model_.has_field(spec.confirmation_field)) {
        if (!model_.set_request_state(spec.confirmation_field, true, desired,
                                      RequestState::Sent, {}, error)) {
            return false;
        }
    }

    if (!send_(command, error)) {
        if (!spec.confirmation_field.empty() && model_.has_field(spec.confirmation_field)) {
            std::string ignored;
            model_.set_request_state(spec.confirmation_field, false, {},
                                     RequestState::Rejected, error, ignored);
        }
        return false;
    }

    if (!spec.confirmation_field.empty() && model_.has_field(spec.confirmation_field)) {
        std::string ignored;
        model_.set_request_state(spec.confirmation_field, true, desired,
                                 RequestState::TransportAccepted, {}, ignored);
    }

    if (spec.confirmation_policy == ConfirmationPolicy::TransportAckOnly) {
        if (!spec.confirmation_field.empty() && model_.has_field(spec.confirmation_field)) {
            std::string ignored;
            model_.set_request_state(spec.confirmation_field, false, {},
                                     RequestState::Confirmed, {}, ignored);
        }
        return true;
    }

    if (spec.kind == ActionKind::Hold && !spec.paired_release_action.empty()) {
        active_holds_[spec.target_key] = ActiveHold{spec.paired_release_action, request.deadline_ms};
    }

    ActiveRequest active;
    active.request = std::move(request);
    active.spec = spec;
    active.pending_field = spec.confirmation_field;
    active_[spec.target_key] = std::move(active);

    if (!spec.confirmation_field.empty() && model_.has_field(spec.confirmation_field)) {
        std::string ignored;
        model_.set_request_state(spec.confirmation_field, true, desired,
                                 RequestState::WaitReport, {}, ignored);
    }
    return true;
}

bool CommandArbiter::confirmation_matches(const ActiveRequest& active) const {
    if (active.spec.confirmation_field.empty()) {
        return false;
    }
    const auto* field = model_.find(active.spec.confirmation_field);
    if (field == nullptr || field->quality != Quality::Valid) {
        return false;
    }
    const Value desired = desired_value_for(active.spec, active.request);
    if (std::holds_alternative<std::monostate>(desired)) {
        return false;
    }
    return field->reported_value == desired;
}

void CommandArbiter::finish(const std::string& target_key,
                            RequestState state,
                            const std::string& error_text,
                            std::uint64_t now_ms) {
    const auto it = active_.find(target_key);
    if (it == active_.end()) {
        return;
    }
    const std::string pending_field = it->second.pending_field;
    const bool has_deferred = deferred_.count(target_key) != 0U;
    active_.erase(it);
    if (!has_deferred && !pending_field.empty() && model_.has_field(pending_field)) {
        std::string ignored;
        model_.set_request_state(pending_field, false, {}, state, error_text, ignored);
    }
    dispatch_deferred(target_key, now_ms);
}

void CommandArbiter::dispatch_deferred(const std::string& target_key, std::uint64_t now_ms) {
    const auto it = deferred_.find(target_key);
    if (it == deferred_.end()) {
        return;
    }
    auto request = std::move(it->second);
    deferred_.erase(it);
    const auto* spec = profile_.action(request.action_id);
    if (spec == nullptr) {
        return;
    }
    request.created_at_ms = now_ms;
    request.deadline_ms = now_ms + spec->timeout_ms;
    std::string dispatch_error;
    if (!dispatch(std::move(request), *spec, dispatch_error) &&
        !spec->confirmation_field.empty() && model_.has_field(spec->confirmation_field)) {
        std::string ignored;
        model_.set_request_state(spec->confirmation_field, false, {},
                                 RequestState::Rejected, dispatch_error, ignored);
    }
}

}  // namespace hmi::core
