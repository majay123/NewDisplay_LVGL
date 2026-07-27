#include "hmi/core/binding_engine.hpp"
#include "hmi/core/command_arbiter.hpp"
#include "hmi/bundle/bundle_resource_store.hpp"
#include "hmi/bundle/uipkg_reader.hpp"
#include "hmi/mock/mock_mainboard.hpp"
#include "hmi/mock/mock_profile.hpp"
#include "hmi/mock/mock_semantic_registry.hpp"
#include "hmi/mock/mock_runtime_policy.hpp"
#include "hmi/ports/pc/pointer_input_adapter.hpp"
#include "hmi/ports/pc/software_raster_ui_render_adapter.hpp"
#include "hmi/ui_ir/ui_ir_loader.hpp"
#include "hmi/ui_runtime/ui_page_runtime.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::cerr << "usage: hmi_pc_sim <HMI_UI_BUNDLE.uipkg> [diagnostic_frame.ppm]\n";
        return 2;
    }

    hmi::core::UiModel model;
    hmi::mock::MockSemanticRegistry semantic_registry;
    hmi::mock::MockChairModelProfile profile;
    hmi::mock::MockRuntimePolicy runtime_policy;
    hmi::mock::MockMainboard mainboard;
    std::uint64_t now_ms = 0;
    std::string error;

    if (!semantic_registry.install(model, error) ||
        !profile.configure_freshness(model, error) ||
        !profile.project_capabilities_and_ranges(model, now_ms, error) ||
        !runtime_policy.project_availability(model, now_ms, error) ||
        !model.apply_patch(mainboard.initial_state(now_ms), error)) {
        std::cerr << "initialization failed: " << error << '\n';
        return 1;
    }

    std::vector<std::string> sent_actions;
    hmi::core::CommandArbiter arbiter(
        model, profile,
        [&](const hmi::core::SemanticCommand& command, std::string& send_error) {
            std::cout << "[mock-tx] semantic action=" << command.action_id
                      << " request_id=" << command.request_id << '\n';
            sent_actions.push_back(command.action_id);
            return mainboard.accept(command, now_ms, send_error);
        });

    hmi::bundle::RuntimeCompatibility compatibility;
    compatibility.runtime_abi = 4;
    compatibility.customer_id = 1145394737U;
    compatibility.chair_profile_id = 1297040203U;
    compatibility.chair_profile_revision = 1;
    compatibility.display_profile_id = 1024600U;
    compatibility.component_mask = std::numeric_limits<std::uint64_t>::max();
    compatibility.ui_bundle_max = 4U * 1024U * 1024U;
    compatibility.allow_unsigned_development = true;

    hmi::bundle::FileBundleReader bundle_reader(argv[1]);
    if (!bundle_reader.is_open()) {
        std::cerr << "Bundle open failed: " << bundle_reader.open_error() << '\n';
        return 1;
    }
    hmi::bundle::UiPackageLoader package_loader;
    hmi::bundle::LoadedBundle package;
    if (!package_loader.load(bundle_reader, compatibility, package, error)) {
        std::cerr << "Bundle load failed: " << error << '\n';
        return 1;
    }

    hmi::ui_ir::UiIrLoader ir_loader;
    hmi::ui_ir::UiDocument document;
    if (!ir_loader.load(package.ui_ir, document, error)) {
        std::cerr << "UI IR load failed: " << error << '\n';
        return 1;
    }
    std::cout << "[bundle] sequence=" << package.summary.sequence
              << " payload=" << package.summary.payload_size
              << " development_unsigned="
              << (package.summary.development_unsigned ? "true" : "false") << '\n';

    hmi::bundle::BundleResourceStore resource_store(bundle_reader, package.resources);
    std::cout << "[resources] indexed=" << resource_store.resource_count() << '\n';

    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"lcd_1024x600_landscape", 1024U, 600U}},
        {"toggle", "level_selector", "motion_control"});
    hmi::core::BindingEngine bindings(
        model,
        [&](const std::string& action_id) { return arbiter.customer_action_allowed(action_id); },
        [&](const hmi::core::WidgetRenderState& state) {
            renderer.update_widget(state);
            std::cout << "[render] " << state.widget_id << " => "
                      << hmi::core::format_widget_render_state(state) << '\n';
        });

    hmi::ui_runtime::UiPageRuntime page_runtime(
        document, resource_store, bindings, arbiter, renderer,
        [&]() { return now_ms; });

    hmi::ports::pc::PointerInputAdapter pointer_input(
        renderer,
        {{"toggle", hmi::ports::pc::PointerGesture::ActivateOnRelease},
         {"level_selector", hmi::ports::pc::PointerGesture::ValueChangedOnRelease},
         {"motion_control", hmi::ports::pc::PointerGesture::HoldWhilePressed}},
        [&](const hmi::ui_runtime::UiInputEvent& input, std::string& input_error) {
            return page_runtime.dispatch_input(input, input_error);
        });
    if (!pointer_input.configuration_error().empty()) {
        std::cerr << "pointer input configuration failed: "
                  << pointer_input.configuration_error() << '\n';
        return 1;
    }

    if (!page_runtime.start(error)) {
        std::cerr << "UI navigation start failed: " << error << '\n';
        return 1;
    }
    auto pointer_event = [&](const std::string& widget_id,
                             hmi::ports::pc::RawPointerEventType type,
                             std::optional<hmi::core::Value> value = std::nullopt) {
        const auto* region = renderer.widget_region(widget_id);
        if (region == nullptr) {
            error = "PC pointer event has no rendered region for widget: " + widget_id;
            return false;
        }
        return pointer_input.handle(
            {type,
             static_cast<std::int32_t>(region->x + region->width / 2U),
             static_cast<std::int32_t>(region->y + region->height / 2U),
             std::move(value)},
            error);
    };
    std::cout << "[nav] enter " << page_runtime.current_page()->id << '\n';
    if (const auto* active_page = renderer.state_store().active_page(); active_page != nullptr) {
        for (const auto& text_resource : active_page->texts) {
            std::cout << "[text] " << text_resource.resource_id << " => "
                      << text_resource.text;
            if (text_resource.text.empty() || text_resource.text.back() != '\n') {
                std::cout << '\n';
            }
        }
    }

    auto advance_to = [&](std::uint64_t target_ms) {
        now_ms = target_ms;
        for (auto& patch : mainboard.tick(now_ms)) {
            std::string patch_error;
            if (!model.apply_patch(patch, patch_error)) {
                std::cerr << "mock patch rejected: " << patch_error << '\n';
                return false;
            }
            arbiter.on_model_updated(now_ms);
        }
        arbiter.tick(now_ms);
        return true;
    };

    std::cout << "[sim] initial semantic UI from entry page="
              << page_runtime.current_page()->id << '\n';

    const auto* power_widget = bindings.find_widget("power_switch");
    const auto* intensity_widget = bindings.find_widget("core_intensity");
    const auto* backrest_widget = bindings.find_widget("backrest_up");
    if (power_widget == nullptr || intensity_widget == nullptr || backrest_widget == nullptr) {
        std::cerr << "IR is missing required demo widgets\n";
        return 1;
    }

    if (!bindings.is_visible("backrest_up") || bindings.is_enabled("core_intensity")) {
        std::cerr << "initial condition evaluation failed\n";
        return 1;
    }
    std::cout << "[sim] conditions: backrest visible; intensity disabled while power is off\n";

    std::cout << "[sim] user toggles power on; reported_value must remain off until Mock feedback\n";
    now_ms = 10;
    if (!pointer_event("power_switch", hmi::ports::pc::RawPointerEventType::Down) ||
        !pointer_event("power_switch", hmi::ports::pc::RawPointerEventType::Up,
                       hmi::core::Value{std::string("on")})) {
        std::cerr << error << '\n';
        return 1;
    }
    if (!advance_to(70)) {
        return 1;
    }
    if (!bindings.is_enabled("core_intensity")) {
        std::cerr << "condition did not react to confirmed power state\n";
        return 1;
    }
    std::cout << "[sim] conditions: confirmed power state enables intensity control\n";

    std::cout << "[sim] slider emits 3 then 5; keep-last arbitration retains final target\n";
    now_ms = 100;
    if (!pointer_event("core_intensity", hmi::ports::pc::RawPointerEventType::Down) ||
        !pointer_event("core_intensity", hmi::ports::pc::RawPointerEventType::Up,
                       hmi::core::Value{std::int64_t{3}})) {
        std::cerr << error << '\n';
        return 1;
    }
    now_ms = 101;
    if (!pointer_event("core_intensity", hmi::ports::pc::RawPointerEventType::Down) ||
        !pointer_event("core_intensity", hmi::ports::pc::RawPointerEventType::Up,
                       hmi::core::Value{std::int64_t{5}})) {
        std::cerr << error << '\n';
        return 1;
    }
    if (!advance_to(160) || !advance_to(230)) {
        return 1;
    }

    std::cout << "[sim] hold/release uses the platform-neutral input bridge\n";
    now_ms = 300;
    if (!pointer_event("backrest_up", hmi::ports::pc::RawPointerEventType::Down) ||
        !advance_to(360)) {
        std::cerr << error << '\n';
        return 1;
    }
    now_ms = 370;
    if (!pointer_event("backrest_up", hmi::ports::pc::RawPointerEventType::Up) ||
        !advance_to(430)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "[sim] explicit release event reached the paired semantic release\n";

    now_ms = 440;
    if (!pointer_event("backrest_up", hmi::ports::pc::RawPointerEventType::Down) ||
        !advance_to(500)) {
        std::cerr << error << '\n';
        return 1;
    }
    const auto releases_before_navigation =
        static_cast<std::size_t>(std::count(sent_actions.begin(), sent_actions.end(),
                                           "posture.backrest.release"));
    now_ms = 510;
    std::cout << "[nav] leave home -> status; release active holds\n";
    if (!page_runtime.navigate("status", error)) {
        std::cerr << "navigation failed: " << error << '\n';
        return 1;
    }
    if (!pointer_input.synchronize(error)) {
        std::cerr << "pointer synchronization after navigation failed: " << error << '\n';
        return 1;
    }
    std::cout << "[nav] enter status\n";
    if (const auto* active_page = renderer.state_store().active_page(); active_page != nullptr) {
        for (const auto& text_resource : active_page->texts) {
            std::cout << "[text] " << text_resource.resource_id << " => "
                      << text_resource.text;
            if (text_resource.text.empty() || text_resource.text.back() != '\n') {
                std::cout << '\n';
            }
        }
    }
    const auto releases_after_navigation =
        static_cast<std::size_t>(std::count(sent_actions.begin(), sent_actions.end(),
                                           "posture.backrest.release"));
    if (releases_after_navigation != releases_before_navigation + 1U ||
        page_runtime.current_page() == nullptr ||
        page_runtime.current_page()->id != "status" ||
        bindings.find_widget("backrest_up") != nullptr ||
        bindings.find_widget("status_power_switch") == nullptr ||
        renderer.state_store().widget_state("backrest_up") != nullptr ||
        renderer.state_store().widget_state("status_power_switch") == nullptr ||
        !renderer.last_error().empty()) {
        std::cerr << "page lifecycle did not release HOLD or activate target bindings\n";
        return 1;
    }
    if (!advance_to(570)) {
        return 1;
    }
    std::cout << "[sim] navigation: target resources prepared; page leave forced RELEASE; "
                 "status page activated\n";
    std::cout << "[frame] diagnostic_raster=" << renderer.width() << 'x'
              << renderer.height() << " fnv1a=" << renderer.frame_hash_hex() << '\n';
    if (argc == 3 && !renderer.write_ppm(argv[2], error)) {
        std::cerr << "diagnostic frame write failed: " << error << '\n';
        return 1;
    }
    if (argc == 3) {
        std::cout << "[frame] wrote diagnostic PPM=" << argv[2] << '\n';
    }

    std::cout << "[sim] PASS: .uipkg -> BundleReader/ResourceStore -> UI IR -> UiPageRuntime/UiNavigator -> Binding -> typed RenderAdapter -> diagnostic Raster -> raw Pointer -> UiInputEvent -> UiPageRuntime -> Action -> Arbiter -> Mock Mainboard -> UiModel -> Binding\n";
    return 0;
}
