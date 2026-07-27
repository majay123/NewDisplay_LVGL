#include "hmi/ports/pc/pointer_input_adapter.hpp"

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                            \
    do {                                                                            \
        if (!(condition)) {                                                         \
            std::cerr << "CHECK failed: " #condition << " at " << __FILE__ << ':' \
                      << __LINE__ << '\n';                                         \
            ++failures;                                                             \
        }                                                                           \
    } while (false)

using hmi::ports::pc::PointerComponentPolicy;
using hmi::ports::pc::PointerGesture;
using hmi::ports::pc::PointerInputAdapter;
using hmi::ports::pc::RawPointerEvent;
using hmi::ports::pc::RawPointerEventType;
using hmi::ports::pc::SoftwareRasterUiRenderAdapter;
using hmi::ui_runtime::UiInputEvent;
using hmi::ui_runtime::UiInputEventType;

hmi::ui_runtime::UiRenderPage input_page() {
    hmi::ui_runtime::UiRenderPage page;
    page.page_id = "home";
    page.display_profile = "test_320x200";
    page.widgets.push_back({"power", "toggle", {0U, 20U, 30U, 60U}});
    page.widgets.push_back({"intensity", "level_selector", {35U, 20U, 30U, 60U}});
    page.widgets.push_back({"motion", "motion_control", {70U, 20U, 30U, 60U}});
    return page;
}

std::vector<PointerComponentPolicy> policies() {
    return {
        {"toggle", PointerGesture::ActivateOnRelease},
        {"level_selector", PointerGesture::ValueChangedOnRelease},
        {"motion_control", PointerGesture::HoldWhilePressed},
    };
}

hmi::core::WidgetRenderState state_for(const std::string& widget_id,
                                       const std::string& component_type,
                                       const bool visible = true,
                                       const bool enabled = true) {
    hmi::core::WidgetRenderState state;
    state.widget_id = widget_id;
    state.component_type = component_type;
    state.visible = visible;
    state.enabled = enabled;
    state.quality = hmi::core::Quality::Valid;
    return state;
}

void activate_page(SoftwareRasterUiRenderAdapter& renderer) {
    std::string error;
    CHECK(renderer.prepare_page(input_page(), error));
    renderer.enter_page("home");
    renderer.update_widget(state_for("power", "toggle"));
    renderer.update_widget(state_for("intensity", "level_selector"));
    renderer.update_widget(state_for("motion", "motion_control"));
    CHECK(renderer.last_error().empty());
}

RawPointerEvent event_at(const RawPointerEventType type,
                         const hmi::ports::pc::RasterWidgetRegion& region,
                         std::optional<hmi::core::Value> value = std::nullopt) {
    return {type,
            static_cast<std::int32_t>(region.x + region.width / 2U),
            static_cast<std::int32_t>(region.y + region.height / 2U),
            std::move(value)};
}

void test_raster_regions_follow_rendered_layout() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);

    CHECK(renderer.widget_regions().size() == 3U);
    const auto* power = renderer.widget_region("power");
    CHECK(power != nullptr);
    if (power != nullptr) {
        CHECK(power->x == 0U);
        CHECK(power->y == 40U);
        CHECK(power->width == 96U);
        CHECK(power->height == 120U);
        CHECK(power->contains(0, 40));
        CHECK(power->contains(95, 159));
        CHECK(!power->contains(96, 159));
        CHECK(!power->contains(-1, 40));
        CHECK(renderer.hit_test(20, 80) == power);
    }
    CHECK(renderer.hit_test(319, 199) == nullptr);
}

void test_click_and_value_events_use_explicit_policies() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter adapter(
        renderer, policies(),
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;

    const auto* power = renderer.widget_region("power");
    const auto* intensity = renderer.widget_region("intensity");
    CHECK(power != nullptr);
    CHECK(intensity != nullptr);
    if (power == nullptr || intensity == nullptr) {
        return;
    }

    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *power), error));
    CHECK(dispatched.empty());
    CHECK(adapter.handle(event_at(RawPointerEventType::Up, *power,
                                  hmi::core::Value{std::string("on")}), error));
    CHECK(dispatched.size() == 1U);
    CHECK(dispatched[0].widget_id == "power");
    CHECK(dispatched[0].type == UiInputEventType::Activate);
    CHECK(dispatched[0].value ==
          std::optional<hmi::core::Value>{hmi::core::Value{std::string("on")}});

    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *intensity), error));
    CHECK(adapter.handle(event_at(RawPointerEventType::Up, *intensity,
                                  hmi::core::Value{std::int64_t{4}}), error));
    CHECK(dispatched.size() == 2U);
    CHECK(dispatched[1].widget_id == "intensity");
    CHECK(dispatched[1].type == UiInputEventType::ValueChanged);
    CHECK(dispatched[1].value ==
          std::optional<hmi::core::Value>{hmi::core::Value{std::int64_t{4}}});
}

void test_release_outside_click_does_not_activate() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter adapter(
        renderer, policies(),
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;
    const auto* power = renderer.widget_region("power");
    CHECK(power != nullptr);
    if (power == nullptr) {
        return;
    }
    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *power), error));
    CHECK(adapter.handle({RawPointerEventType::Up, 319, 199, std::nullopt}, error));
    CHECK(dispatched.empty());
    CHECK(!adapter.has_capture());
}

void test_hold_press_release_and_pointer_leave_cancel() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter adapter(
        renderer, policies(),
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;
    const auto* motion = renderer.widget_region("motion");
    CHECK(motion != nullptr);
    if (motion == nullptr) {
        return;
    }

    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *motion), error));
    CHECK(dispatched.size() == 1U);
    CHECK(dispatched.back().type == UiInputEventType::Pressed);
    CHECK(adapter.handle(event_at(RawPointerEventType::Up, *motion), error));
    CHECK(dispatched.size() == 2U);
    CHECK(dispatched.back().type == UiInputEventType::Released);

    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *motion), error));
    CHECK(adapter.handle({RawPointerEventType::Move, 0, 0, std::nullopt}, error));
    CHECK(dispatched.size() == 4U);
    CHECK(dispatched[2].type == UiInputEventType::Pressed);
    CHECK(dispatched[3].type == UiInputEventType::Cancelled);
    CHECK(!adapter.has_capture());
}

void test_disabled_controls_ignore_down_and_dynamic_disable_cancels_hold() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter adapter(
        renderer, policies(),
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;

    renderer.update_widget(state_for("power", "toggle", true, false));
    const auto* power = renderer.widget_region("power");
    CHECK(power != nullptr);
    if (power != nullptr) {
        CHECK(adapter.handle(event_at(RawPointerEventType::Down, *power), error));
    }
    CHECK(dispatched.empty());
    CHECK(!adapter.has_capture());

    const auto* motion = renderer.widget_region("motion");
    CHECK(motion != nullptr);
    if (motion == nullptr) {
        return;
    }
    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *motion), error));
    CHECK(adapter.has_capture());
    renderer.update_widget(state_for("motion", "motion_control", true, false));
    CHECK(adapter.synchronize(error));
    CHECK(dispatched.size() == 2U);
    CHECK(dispatched[0].type == UiInputEventType::Pressed);
    CHECK(dispatched[1].type == UiInputEventType::Cancelled);
    CHECK(!adapter.has_capture());
}

void test_page_change_drops_stale_capture_without_cross_page_event() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter adapter(
        renderer, policies(),
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;
    const auto* motion = renderer.widget_region("motion");
    CHECK(motion != nullptr);
    if (motion == nullptr) {
        return;
    }
    CHECK(adapter.handle(event_at(RawPointerEventType::Down, *motion), error));
    CHECK(dispatched.size() == 1U);

    hmi::ui_runtime::UiRenderPage page;
    page.page_id = "status";
    page.display_profile = "test_320x200";
    page.widgets.push_back({"status_power", "toggle", {20U, 20U, 60U, 60U}});
    renderer.leave_page("home", "status");
    CHECK(renderer.prepare_page(page, error));
    renderer.enter_page("status");
    renderer.update_widget(state_for("status_power", "toggle"));
    CHECK(adapter.synchronize(error));
    CHECK(!adapter.has_capture());
    CHECK(dispatched.size() == 1U);
}

void test_missing_and_duplicate_policy_are_rejected() {
    SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x200", 320U, 200U}},
        {"toggle", "level_selector", "motion_control"});
    activate_page(renderer);
    std::vector<UiInputEvent> dispatched;
    PointerInputAdapter missing(
        renderer, {{"motion_control", PointerGesture::HoldWhilePressed}},
        [&](const UiInputEvent& event, std::string&) {
            dispatched.push_back(event);
            return true;
        });
    std::string error;
    const auto* power = renderer.widget_region("power");
    CHECK(power != nullptr);
    if (power != nullptr) {
        CHECK(!missing.handle(event_at(RawPointerEventType::Down, *power), error));
        CHECK(error.find("no pointer policy") != std::string::npos);
    }

    PointerInputAdapter duplicate(
        renderer,
        {{"toggle", PointerGesture::ActivateOnRelease},
         {"toggle", PointerGesture::ValueChangedOnRelease}},
        [&](const UiInputEvent&, std::string&) { return true; });
    CHECK(duplicate.configuration_error().find("duplicate") != std::string::npos);
    error.clear();
    CHECK(!duplicate.synchronize(error));
    CHECK(error.find("duplicate") != std::string::npos);
}

}  // namespace

int main() {
    test_raster_regions_follow_rendered_layout();
    test_click_and_value_events_use_explicit_policies();
    test_release_outside_click_does_not_activate();
    test_hold_press_release_and_pointer_leave_cancel();
    test_disabled_controls_ignore_down_and_dynamic_disable_cancels_hold();
    test_page_change_drops_stale_capture_without_cross_page_event();
    test_missing_and_duplicate_policy_are_rejected();

    if (failures != 0) {
        std::cerr << failures << " PC pointer input test(s) failed\n";
        return 1;
    }
    std::cout << "PC pointer input tests passed\n";
    return 0;
}
