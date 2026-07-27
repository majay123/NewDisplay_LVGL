#include "hmi/bundle/bundle_resource_store.hpp"
#include "hmi/bundle/uipkg_reader.hpp"
#include "hmi/core/binding_engine.hpp"
#include "hmi/core/command_arbiter.hpp"
#include "hmi/mock/mock_mainboard.hpp"
#include "hmi/mock/mock_profile.hpp"
#include "hmi/mock/mock_runtime_policy.hpp"
#include "hmi/mock/mock_semantic_registry.hpp"
#include "hmi/ports/pc/pointer_input_adapter.hpp"
#include "hmi/ports/pc/software_raster_ui_render_adapter.hpp"
#include "hmi/ui_ir/ui_ir_loader.hpp"
#include "hmi/ui_runtime/ui_page_runtime.hpp"

#if HMI_PC_SDL_MAJOR == 3
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#endif

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::uint32_t kDisplayWidth = 1024U;
constexpr std::uint32_t kDisplayHeight = 600U;

bool initialize_sdl() {
#if HMI_PC_SDL_MAJOR == 3
    return SDL_Init(SDL_INIT_VIDEO);
#else
    return SDL_Init(SDL_INIT_VIDEO) == 0;
#endif
}

SDL_Window* create_window() {
#if HMI_PC_SDL_MAJOR == 3
    return SDL_CreateWindow("Massage Chair HMI Stage A - Mock",
                            static_cast<int>(kDisplayWidth),
                            static_cast<int>(kDisplayHeight), 0);
#else
    return SDL_CreateWindow("Massage Chair HMI Stage A - Mock",
                            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                            static_cast<int>(kDisplayWidth),
                            static_cast<int>(kDisplayHeight), SDL_WINDOW_SHOWN);
#endif
}

SDL_Renderer* create_renderer(SDL_Window* window) {
#if HMI_PC_SDL_MAJOR == 3
    return SDL_CreateRenderer(window, nullptr);
#else
    auto* renderer = SDL_CreateRenderer(
        window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    return renderer != nullptr
               ? renderer
               : SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
#endif
}

bool is_quit_event(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_QUIT;
#else
    return event.type == SDL_QUIT;
#endif
}

bool is_pointer_cancel_event(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE ||
           event.type == SDL_EVENT_WINDOW_FOCUS_LOST;
#else
    return event.type == SDL_WINDOWEVENT &&
           (event.window.event == SDL_WINDOWEVENT_LEAVE ||
            event.window.event == SDL_WINDOWEVENT_FOCUS_LOST);
#endif
}

bool is_left_button_down(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
           event.button.button == SDL_BUTTON_LEFT;
#else
    return event.type == SDL_MOUSEBUTTONDOWN &&
           event.button.button == SDL_BUTTON_LEFT;
#endif
}

bool is_left_button_up(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
           event.button.button == SDL_BUTTON_LEFT;
#else
    return event.type == SDL_MOUSEBUTTONUP &&
           event.button.button == SDL_BUTTON_LEFT;
#endif
}

bool is_pointer_move(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_MOUSE_MOTION;
#else
    return event.type == SDL_MOUSEMOTION;
#endif
}

std::int32_t event_x(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_MOUSE_MOTION
               ? static_cast<std::int32_t>(event.motion.x)
               : static_cast<std::int32_t>(event.button.x);
#else
    return event.type == SDL_MOUSEMOTION ? event.motion.x : event.button.x;
#endif
}

std::int32_t event_y(const SDL_Event& event) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_MOUSE_MOTION
               ? static_cast<std::int32_t>(event.motion.y)
               : static_cast<std::int32_t>(event.button.y);
#else
    return event.type == SDL_MOUSEMOTION ? event.motion.y : event.button.y;
#endif
}

bool key_pressed(const SDL_Event& event, const SDL_Keycode key) {
#if HMI_PC_SDL_MAJOR == 3
    return event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
           event.key.key == key;
#else
    return event.type == SDL_KEYDOWN && event.key.repeat == 0 &&
           event.key.keysym.sym == key;
#endif
}

bool update_texture(SDL_Texture* texture,
                    const std::vector<std::uint8_t>& pixels,
                    const std::uint32_t width) {
#if HMI_PC_SDL_MAJOR == 3
    return SDL_UpdateTexture(texture, nullptr, pixels.data(),
                             static_cast<int>(width * 3U));
#else
    return SDL_UpdateTexture(texture, nullptr, pixels.data(),
                             static_cast<int>(width * 3U)) == 0;
#endif
}

void render_texture(SDL_Renderer* renderer, SDL_Texture* texture) {
    SDL_RenderClear(renderer);
#if HMI_PC_SDL_MAJOR == 3
    SDL_RenderTexture(renderer, texture, nullptr, nullptr);
#else
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
#endif
    SDL_RenderPresent(renderer);
}

std::optional<hmi::core::Value> mock_control_value(
    const hmi::ports::pc::SoftwareRasterUiRenderAdapter& renderer,
    const std::string& widget_id,
    const std::int32_t pointer_x) {
    const auto* region = renderer.widget_region(widget_id);
    const auto* state = renderer.state_store().widget_state(widget_id);
    if (region == nullptr || state == nullptr) {
        return std::nullopt;
    }

    // 这里是阶段 A Mock 窗口的显式控件策略，不是 ChairModelProfile/UART 映射。
    if (region->component_type == "toggle") {
        const auto* current = state->reported_value.has_value()
                                  ? std::get_if<std::string>(&*state->reported_value)
                                  : nullptr;
        return hmi::core::Value{
            current != nullptr && *current == "on" ? std::string("off")
                                                    : std::string("on")};
    }
    if (region->component_type == "level_selector") {
        constexpr std::int64_t minimum = 1;
        constexpr std::int64_t maximum = 5;
        const auto clamped_x = pointer_x <= static_cast<std::int32_t>(region->x)
                                   ? 0U
                                   : static_cast<std::uint32_t>(pointer_x) - region->x;
        const auto offset = region->width <= 1U
                                ? 0U
                                : std::min(clamped_x, region->width - 1U);
        const auto value = minimum +
            static_cast<std::int64_t>(offset) * (maximum - minimum) /
                static_cast<std::int64_t>(region->width <= 1U ? 1U
                                                              : region->width - 1U);
        return hmi::core::Value{value};
    }
    return std::nullopt;
}

}  // namespace

int main(int argc, char** argv) {
    if ((argc != 2 && argc != 3) ||
        (argc == 3 && std::string(argv[2]) != "--smoke-test")) {
        std::cerr << "usage: hmi_pc_window_sdl <HMI_UI_BUNDLE.uipkg> [--smoke-test]\n";
        return 2;
    }
    const bool smoke_test = argc == 3;

    hmi::core::UiModel model;
    hmi::mock::MockSemanticRegistry semantic_registry;
    hmi::mock::MockChairModelProfile profile;
    hmi::mock::MockRuntimePolicy runtime_policy;
    hmi::mock::MockMainboard mainboard;
    std::uint64_t now_ms = 0U;
    std::string error;
    if (!semantic_registry.install(model, error) ||
        !profile.configure_freshness(model, error) ||
        !profile.project_capabilities_and_ranges(model, now_ms, error) ||
        !runtime_policy.project_availability(model, now_ms, error) ||
        !model.apply_patch(mainboard.initial_state(now_ms), error)) {
        std::cerr << "initialization failed: " << error << '\n';
        return 1;
    }

    hmi::core::CommandArbiter arbiter(
        model, profile,
        [&](const hmi::core::SemanticCommand& command, std::string& send_error) {
            return mainboard.accept(command, now_ms, send_error);
        });

    hmi::bundle::RuntimeCompatibility compatibility;
    compatibility.runtime_abi = 4;
    compatibility.customer_id = 1145394737U;
    compatibility.chair_profile_id = 1297040203U;
    compatibility.chair_profile_revision = 1U;
    compatibility.display_profile_id = 1024600U;
    compatibility.component_mask = std::numeric_limits<std::uint64_t>::max();
    compatibility.ui_bundle_max = 4U * 1024U * 1024U;
    compatibility.allow_unsigned_development = true;

    hmi::bundle::FileBundleReader bundle_reader(argv[1]);
    if (!bundle_reader.is_open()) {
        std::cerr << "Bundle open failed: " << bundle_reader.open_error() << '\n';
        return 1;
    }
    hmi::bundle::LoadedBundle package;
    hmi::bundle::UiPackageLoader package_loader;
    if (!package_loader.load(bundle_reader, compatibility, package, error)) {
        std::cerr << "Bundle load failed: " << error << '\n';
        return 1;
    }
    hmi::ui_ir::UiDocument document;
    hmi::ui_ir::UiIrLoader ir_loader;
    if (!ir_loader.load(package.ui_ir, document, error)) {
        std::cerr << "UI IR load failed: " << error << '\n';
        return 1;
    }

    hmi::bundle::BundleResourceStore resources(bundle_reader, package.resources);
    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"lcd_1024x600_landscape", kDisplayWidth, kDisplayHeight}},
        {"toggle", "level_selector", "motion_control"});
    hmi::core::BindingEngine bindings(
        model,
        [&](const std::string& action_id) {
            return arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) {
            renderer.update_widget(state);
        });
    hmi::ui_runtime::UiPageRuntime page_runtime(
        document, resources, bindings, arbiter, renderer,
        [&]() { return now_ms; });
    hmi::ports::pc::PointerInputAdapter pointer_input(
        renderer,
        {{"toggle", hmi::ports::pc::PointerGesture::ActivateOnRelease},
         {"level_selector", hmi::ports::pc::PointerGesture::ValueChangedOnRelease},
         {"motion_control", hmi::ports::pc::PointerGesture::HoldWhilePressed}},
        [&](const hmi::ui_runtime::UiInputEvent& input, std::string& input_error) {
            return page_runtime.dispatch_input(input, input_error);
        });
    if (!pointer_input.configuration_error().empty() || !page_runtime.start(error)) {
        std::cerr << "UI start failed: "
                  << (pointer_input.configuration_error().empty()
                          ? error
                          : pointer_input.configuration_error())
                  << '\n';
        return 1;
    }

    if (!initialize_sdl()) {
        std::cerr << "SDL initialization failed: " << SDL_GetError() << '\n';
        return 1;
    }
    SDL_Window* window = create_window();
    SDL_Renderer* sdl_renderer = window == nullptr ? nullptr : create_renderer(window);
    SDL_Texture* texture = sdl_renderer == nullptr
                               ? nullptr
                               : SDL_CreateTexture(
                                     sdl_renderer, SDL_PIXELFORMAT_RGB24,
                                     SDL_TEXTUREACCESS_STREAMING,
                                     static_cast<int>(kDisplayWidth),
                                     static_cast<int>(kDisplayHeight));
    if (window == nullptr || sdl_renderer == nullptr || texture == nullptr) {
        std::cerr << "SDL window creation failed: " << SDL_GetError() << '\n';
        if (texture != nullptr) SDL_DestroyTexture(texture);
        if (sdl_renderer != nullptr) SDL_DestroyRenderer(sdl_renderer);
        if (window != nullptr) SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    std::cout << "[window] mouse/touch: interact with controls; 1=home, 2=status, Esc=quit\n";
    bool running = true;
    std::uint32_t rendered_frames = 0U;
    std::string last_frame_hash;
    while (running) {
        now_ms = static_cast<std::uint64_t>(SDL_GetTicks());
        for (auto& patch : mainboard.tick(now_ms)) {
            if (!model.apply_patch(patch, error)) {
                std::cerr << "Mock feedback failed: " << error << '\n';
                running = false;
                break;
            }
        }
        arbiter.on_model_updated(now_ms);
        arbiter.tick(now_ms);
        if (!pointer_input.synchronize(error)) {
            std::cerr << "pointer synchronization failed: " << error << '\n';
            running = false;
        }

        SDL_Event event;
        while (running && SDL_PollEvent(&event)) {
            if (is_quit_event(event) || key_pressed(event, SDLK_ESCAPE)) {
                if (!pointer_input.cancel(error)) {
                    std::cerr << "pointer cancel failed: " << error << '\n';
                }
                running = false;
                continue;
            }
            if (is_pointer_cancel_event(event)) {
                if (!pointer_input.cancel(error)) {
                    std::cerr << "pointer cancel failed: " << error << '\n';
                    running = false;
                }
                continue;
            }
            if (key_pressed(event, SDLK_1) || key_pressed(event, SDLK_2)) {
                const std::string page_id = key_pressed(event, SDLK_1) ? "home" : "status";
                if (!pointer_input.cancel(error) ||
                    !page_runtime.navigate(page_id, error) ||
                    !pointer_input.synchronize(error)) {
                    std::cerr << "navigation failed: " << error << '\n';
                    running = false;
                }
                continue;
            }
            if (is_left_button_down(event)) {
                if (!pointer_input.handle(
                        {hmi::ports::pc::RawPointerEventType::Down,
                         event_x(event), event_y(event), std::nullopt}, error)) {
                    std::cerr << "pointer down rejected: " << error << '\n';
                }
                continue;
            }
            if (is_pointer_move(event)) {
                if (!pointer_input.handle(
                        {hmi::ports::pc::RawPointerEventType::Move,
                         event_x(event), event_y(event), std::nullopt}, error)) {
                    std::cerr << "pointer move rejected: " << error << '\n';
                }
                continue;
            }
            if (is_left_button_up(event)) {
                std::optional<hmi::core::Value> value;
                if (const auto* widget_id = pointer_input.captured_widget_id();
                    widget_id != nullptr) {
                    value = mock_control_value(renderer, *widget_id, event_x(event));
                }
                if (!pointer_input.handle(
                        {hmi::ports::pc::RawPointerEventType::Up,
                         event_x(event), event_y(event), std::move(value)}, error)) {
                    std::cerr << "pointer up rejected: " << error << '\n';
                }
            }
        }

        const auto frame_hash = renderer.frame_hash_hex();
        if (frame_hash != last_frame_hash) {
            if (!update_texture(texture, renderer.rgb_pixels(), renderer.width())) {
                std::cerr << "texture update failed: " << SDL_GetError() << '\n';
                running = false;
            }
            last_frame_hash = frame_hash;
        }
        render_texture(sdl_renderer, texture);
        ++rendered_frames;
        if (smoke_test && rendered_frames >= 3U) {
            running = false;
        }
        SDL_Delay(8U);
    }

    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(sdl_renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
