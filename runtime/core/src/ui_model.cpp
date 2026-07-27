#include "hmi/core/ui_model.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace hmi::core {

std::string to_string(const Value& value) {
    if (std::holds_alternative<std::monostate>(value)) {
        return "<unset>";
    }
    if (const auto* boolean = std::get_if<bool>(&value)) {
        return *boolean ? "true" : "false";
    }
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*integer);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    const auto& range = std::get<RangeUInt>(value);
    return "{" + std::to_string(range.min) + ".." + std::to_string(range.max) +
           ", step=" + std::to_string(range.step) + "}";
}

std::string to_string(Quality quality) {
    switch (quality) {
        case Quality::Unknown: return "UNKNOWN";
        case Quality::Valid: return "VALID";
        case Quality::Stale: return "STALE";
        case Quality::Invalid: return "INVALID";
    }
    return "INVALID_ENUM";
}

std::string to_string(RequestState state) {
    switch (state) {
        case RequestState::None: return "NONE";
        case RequestState::Queued: return "QUEUED";
        case RequestState::Sent: return "SENT";
        case RequestState::TransportAccepted: return "TRANSPORT_ACCEPTED";
        case RequestState::WaitReport: return "WAIT_REPORT";
        case RequestState::Confirmed: return "CONFIRMED";
        case RequestState::Rejected: return "REJECTED";
        case RequestState::Timeout: return "TIMEOUT";
        case RequestState::Cancelled: return "CANCELLED";
    }
    return "INVALID_ENUM";
}

namespace {

bool integer_in_range(std::int64_t value, const std::optional<RangeUInt>& range) {
    if (!range.has_value()) {
        return true;
    }
    if (value < range->min || value > range->max || range->step <= 0) {
        return false;
    }
    return ((value - range->min) % range->step) == 0;
}

bool enum_is_valid(const std::string& value, const std::vector<std::string>& allowed) {
    return allowed.empty() || std::find(allowed.begin(), allowed.end(), value) != allowed.end();
}

}  // namespace

bool value_matches_type(const Value& value, const FieldSpec& spec) {
    switch (spec.type) {
        case ValueType::Boolean:
            return std::holds_alternative<bool>(value);
        case ValueType::Integer:
            return std::holds_alternative<std::int64_t>(value) &&
                   integer_in_range(std::get<std::int64_t>(value), spec.numeric_range);
        case ValueType::String:
            return std::holds_alternative<std::string>(value);
        case ValueType::Enum:
            return std::holds_alternative<std::string>(value) &&
                   enum_is_valid(std::get<std::string>(value), spec.enum_values);
        case ValueType::RangeUInt:
            return std::holds_alternative<RangeUInt>(value);
    }
    return false;
}

bool value_matches_argument(const Value& value, const ActionArgumentSpec& spec) {
    FieldSpec field_spec;
    field_spec.type = spec.type;
    field_spec.enum_values = spec.enum_values;
    field_spec.numeric_range = spec.numeric_range;
    return value_matches_type(value, field_spec);
}

bool UiModel::define_field(std::string path, FieldSpec spec, std::string& error) {
    if (path.empty()) {
        error = "semantic field path must not be empty";
        return false;
    }
    if (specs_.count(path) != 0U) {
        error = "semantic field already defined: " + path;
        return false;
    }
    fields_.emplace(path, ModelField{});
    specs_.emplace(std::move(path), std::move(spec));
    return true;
}

bool UiModel::set_max_age(const std::string& path,
                          std::uint64_t max_age_ms,
                          std::string& error) {
    const auto it = specs_.find(path);
    if (it == specs_.end()) {
        error = "freshness policy references unknown field: " + path;
        return false;
    }
    it->second.max_age_ms = max_age_ms;
    return true;
}

bool UiModel::apply_patch(const UiModelPatch& patch, std::string& error) {
    if (patch.changes.empty()) {
        error = "UiModelPatch must contain at least one field change";
        return false;
    }

    std::vector<std::string> changed_paths;
    changed_paths.reserve(patch.changes.size());
    for (const auto& change : patch.changes) {
        const auto spec_it = specs_.find(change.path);
        if (spec_it == specs_.end()) {
            error = "patch references unregistered field: " + change.path;
            return false;
        }
        if (!value_matches_type(change.value, spec_it->second)) {
            error = "patch value violates semantic type/range: " + change.path;
            return false;
        }
        if (std::find(changed_paths.begin(), changed_paths.end(), change.path) != changed_paths.end()) {
            error = "patch contains duplicate field: " + change.path;
            return false;
        }
        changed_paths.push_back(change.path);
    }

    ++revision_;
    for (const auto& change : patch.changes) {
        auto& field = fields_.at(change.path);
        field.reported_value = change.value;
        field.quality = change.quality;
        field.updated_at_ms = change.updated_at_ms;
        field.source_revision = revision_;
    }
    notify(changed_paths);
    return true;
}

bool UiModel::mark_stale(std::uint64_t now_ms) {
    std::vector<std::string> changed_paths;
    for (auto& [path, field] : fields_) {
        const auto& field_spec = specs_.at(path);
        if (field.quality == Quality::Valid && field_spec.max_age_ms > 0 &&
            now_ms > field.updated_at_ms && now_ms - field.updated_at_ms > field_spec.max_age_ms) {
            field.quality = Quality::Stale;
            changed_paths.push_back(path);
        }
    }
    if (changed_paths.empty()) {
        return false;
    }
    ++revision_;
    for (const auto& path : changed_paths) {
        fields_.at(path).source_revision = revision_;
    }
    notify(changed_paths);
    return true;
}

const ModelField* UiModel::find(const std::string& path) const {
    const auto it = fields_.find(path);
    return it == fields_.end() ? nullptr : &it->second;
}

const FieldSpec* UiModel::spec(const std::string& path) const {
    const auto it = specs_.find(path);
    return it == specs_.end() ? nullptr : &it->second;
}

bool UiModel::has_field(const std::string& path) const {
    return specs_.count(path) != 0U;
}

bool UiModel::set_request_state(const std::string& path,
                                bool pending,
                                const Value& desired_value,
                                RequestState state,
                                std::string error_text,
                                std::string& error) {
    auto it = fields_.find(path);
    if (it == fields_.end()) {
        error = "request envelope references unknown field: " + path;
        return false;
    }
    if (pending && !std::holds_alternative<std::monostate>(desired_value) &&
        !value_matches_type(desired_value, specs_.at(path))) {
        error = "desired value violates field schema: " + path;
        return false;
    }

    ++revision_;
    it->second.pending = pending;
    it->second.desired_value = pending ? desired_value : Value{};
    it->second.request_state = state;
    it->second.last_error = std::move(error_text);
    it->second.source_revision = revision_;
    notify({path});
    return true;
}

void UiModel::subscribe(Observer observer) {
    observers_.push_back(std::move(observer));
}

void UiModel::notify(const std::vector<std::string>& paths) {
    for (const auto& observer : observers_) {
        observer(paths, revision_);
    }
}

}  // namespace hmi::core
