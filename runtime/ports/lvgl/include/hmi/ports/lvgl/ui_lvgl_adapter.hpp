#pragma once

#include "hmi/ui_runtime/ui_render_adapter.hpp"

namespace hmi::ports::lvgl {

// 具体实现是唯一允许 include LVGL 头文件的 Runtime 层；
// 页面与 Binding Engine 只依赖平台无关 IUiRenderAdapter。
class IUiLvglAdapter : public ui_runtime::IUiRenderAdapter {};

}  // namespace hmi::ports::lvgl
