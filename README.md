# 按摩椅 HMI 低代码 UI 框架 — 阶段 A 骨架

本仓库当前实现的是**无真实 UART 映射的 PC 侧最小闭环**。架构依据：

- `docs/按摩椅HMI低代码UI框架设计.md`
- `docs/contracts/ui_semantic_registry_v1.yaml`
- `docs/contracts/chair_model_profile_evidence_v1.md`

当前阶段在 **macOS** 上实现和验证功能；最终工具面向 **Windows 和 macOS**。两端共用同一份 Python 打包器、C++ 核心、CMake 工程和验证编排逻辑，不维护两套功能实现。

## 已实现

- C++17 平台无关核心：`UiModel`、原子 `UiModelPatch`、状态质量/请求信封、Binding Engine、CommandArbiter；
- Mock `ChairModelProfile`：只编码类型化语义命令，不包含对象号、命令字、状态长度或 UART 字节；
- 模拟主控：接收语义命令并延迟回报语义状态，验证 `reported_value` 不乐观更新；
- PC UI 模拟器：C++ Runtime 直接加载 `.uipkg`，完成两页导航、资源准备、Binding 原子切换、受限条件求值、动作仲裁、Mock 回报和重新渲染；
- `BundleResourceStore`：页面仅按语义资源 ID 访问资源；文案执行大小预算、SHA-256、严格 UTF-8 和 NUL 校验，大资源支持按块读取，不暴露 Bundle offset、Reader 或文件路径；
- `UiNavigator` 页面生命周期：目标页先无副作用 Prepare，成功后才离页；离页统一执行 `release_all_holds(..., "page_leave")`，随后原子替换当前页 Binding；
- 类型化渲染契约：Binding Engine 输出 `WidgetRenderState`，包含 reported/desired、quality、pending、request_state、visible/enabled；渲染端口不解析诊断字符串；
- `UiPageRuntime`：集中协调资源、Binding、CommandArbiter、UiNavigator 和 `IUiRenderAdapter`，并作为平台输入进入语义动作的唯一入口；
- UI IR v4 输入绑定：显式编码参数来源、类型化字面量和 HOLD 配对 RELEASE；Loader 只读兼容 v1/v2/v3/v4，但 v1-v3 不推断输入；
- `SoftwareRasterUiRenderAdapter`：纯 C++、无窗口依赖；消费作者主题、百分比布局、位图字体和 UTF-8 文案，生成确定性 RGB/PPM 帧、FNV-1a 摘要及与实际绘制一致的像素命中区域；
- `PointerInputAdapter`：把 `RawPointerEvent` 的 Down/Move/Up/Cancel 转换为组件级 `UiInputEvent`，组件手势由应用显式注册，不从 Widget/Action/Profile 命名推断；
- HOLD 安全闭环：Down → `Pressed`，Up → `Released`，移出区域/取消/失焦/动态 disabled 或 hidden → `Cancelled`；RELEASE/CANCEL 不被组件后续禁用或隐藏拦截；
- PC 命令行模拟器的 power、强度和 HOLD 场景均走完整的“光栅命中 → 原始指针 → UiInputEvent → UiPageRuntime → CommandArbiter → Mock 主控”链路；
- 可选 SDL2/SDL3 窗口端口：复用同一软件光栅帧和 PointerInputAdapter；默认关闭，不给基础构建增加 SDL 依赖；
- 跨平台截图回归：统一验证入口只用 Python 标准库把 PPM 转为 PNG，校验 PNG CRC/IHDR，并解压 IDAT 与源 RGB 逐字节比较；
- UI IR v3 位图字体契约：v4 继承固定八角色主题、标题、作者布局、组件标签和 `bitmap_font_v1`；
- 确定性字体构建：Python 打包器严格编译 BDF、校验文案字形覆盖并只打包使用到的字形；示例使用项目自造 8×8 ASCII 测试字体，不依赖系统字体或第三方字体授权；
- 跨平台 Python 标准库 DSL/Bundle 工具：读取安全 YAML 子集，校验 exposure、字段、动作、组件、HOLD/RELEASE、条件、主题、标题和布局，生成 `ui_ir_v4` 与开发版未签名 `.uipkg`；
- Bundle v1 双侧校验：Python 工具负责构建/离线验证，C++ Runtime 负责流式读取；覆盖 Header/Payload CRC/SHA-256、Manifest/TOC、每项摘要、ABI/客户/Profile/显示/组件/序号兼容性；
- 负向测试：覆盖协议键和敏感字段泄漏、不安全 YAML、非法条件、损坏包、身份/ABI 不匹配、资源越界、非法 UTF-8、畸形 UI IR/字体、输入绑定错误、导航失败不离页和离页安全 RELEASE。

## 跨平台依赖

默认闭环共同要求：

1. Python 3.9 或更高版本；
2. CMake 3.20 或更高版本；
3. 支持 C++17 的编译器。

Windows 推荐 Visual Studio 2022，并安装 **Desktop development with C++**；macOS 使用 Xcode Command Line Tools/AppleClang。默认工具链不依赖 Ruby、PyYAML、Ninja、SDL 或网络下载。

SDL2/SDL3 仅是可选 PC 窗口依赖。只有显式配置 `-DHMI_ENABLE_SDL_PC_PORT=ON` 时 CMake 才查找 SDL3，找不到再查 SDL2。

## 低代码 HMI Studio（桌面上位机）

当前用户入口是可双击运行的独立桌面应用，不要求手动启动本地服务或打开外部浏览器。桌面层复用现有 Studio 编辑、Mock、校验和打包核心，不重新实现一套缩水编辑器。

macOS 当前已生成：

~~~text
build/desktop/macos/MassageChairHMIStudio.app
build/desktop/macos/MassageChairHMIStudio-macos-arm64.zip
~~~

构建和启动：

~~~sh
./scripts/build_hmi_studio_desktop_macos.sh
./scripts/run_hmi_studio_desktop_macos.sh
~~~

Windows 上位机源码和 .exe 构建入口：

~~~powershell
.\scripts\build_hmi_studio_desktop_windows.bat win-x64
.\scripts\run_hmi_studio_desktop_windows.bat
~~~

Windows 产物路径为 build\desktop\windows\win-x64\MassageChairHMIStudio.exe。Windows 端使用 WinForms + WebView2；截至 2026-07-25 尚待 Windows + .NET 8 实机编译和可见窗口验收，不伪造跨平台验证结果。

桌面程序内部启动仅绑定 127.0.0.1 随机端口的 Python Studio 核心，并在 WKWebView/WebView2 中显示。WebView 只允许访问该本机 origin；窗口关闭时终止子进程。页面仍不能访问 UART、对象字节、Profile 映射或硬件控制。

默认桌面工程首次从 examples/itsu_ui 复制到用户应用数据目录，默认输出也位于用户应用数据目录。可用 --project、--output、--template 和 --python 覆盖。当前开发包依赖 Python 3.9+；详细说明见 apps/hmi_studio_desktop/README.md。

原 scripts/run_hmi_studio.sh 和 scripts/run_hmi_studio.bat 继续作为开发调试入口，会使用外部浏览器，不再是面向用户的主要交付入口。

UI样稿.pdf 已转换为可操作的 ITS U 示例工程 examples/itsu_ui：24 个 1024×600 页面、34 个资源和 268 个交互热点。主页与快速模式页使用 pic 中的正式底图/切图；快速模式的 4 个按钮使用 8 张独立 normal/pressed PNG，按下时立即换图，抬起或取消时恢复。桌面 Studio 可直接体验启动流程、主页入口、自动/手动/气压/SONIC 模式、设置页和 Mock 程序启动。实现说明见 docs/implementation/itsu_ui_sample_design.md。

重新扫描 `pic` 并生成资源清单/正式 PNG 时运行：

```sh
python3 -B tools/import_itsu_pic_assets.py
```

Windows 可使用 `py -3 tools\import_itsu_pic_assets.py`。只有重新导入 BMP/切图时需要 Pillow；仓库中已经保存生成后的 PNG，因此 Windows/macOS 日常启动 Studio、编辑、校验和打包不依赖 Pillow。

Widget 可声明平台无关视觉状态：

```yaml
visual:
  normal: asset.button.normal
  pressed: asset.button.pressed
  selected: asset.button.selected
  disabled: asset.button.disabled
```

这些值只能引用 `binary_asset`，只进入 UI IR/Render Adapter，不进入 Binding、Profile、UART 或硬件控制。

Studio 只暴露公共语义注册表中的 `customer_ui` 字段和动作；保存、校验和打包都拒绝 UART、对象号、命令字、地址、字节/位和原始帧等协议/Profile 键。

## 统一验证入口

真正的验证逻辑只有一份：`scripts/verify_stage_a.py`。

- Windows：Visual Studio 2022 x64，构建目录 `build\windows-vs2022`；
- macOS/Linux：当前 CMake 默认生成器，构建目录 `build/cmake`。

### Windows PowerShell

```powershell
.\scripts\verify_stage_a.bat
# 或
py -3 scripts\verify_stage_a.py
```

### macOS Terminal

```sh
./scripts/verify_stage_a.sh
# 或
python3 scripts/verify_stage_a.py
```

BAT 和 SH 只是薄启动器，完整构建、打包、校验、CTest 和模拟器步骤不会分叉。统一入口还会导出 `1024×600` PPM 与 PNG，并执行确定性像素验证；这不等于最终客户字体、复杂排版或人工视觉验收。

## 单独使用 UI 打包工具

Windows：

```powershell
py -3 tools\uipkg_tool.py build examples\customer_ui build\stage_a_bundle
py -3 tools\uipkg_tool.py validate build\stage_a_bundle\HMI_UI_BUNDLE.uipkg
```

macOS：

```sh
python3 tools/uipkg_tool.py build examples/customer_ui build/stage_a_bundle
python3 tools/uipkg_tool.py validate build/stage_a_bundle/HMI_UI_BUNDLE.uipkg
```

两端调用同一个 `tools/uipkg_tool.py`。构建 C++ 后可直接运行 Bundle 闭环：

```sh
build/cmake/hmi_pc_sim build/stage_a_bundle/HMI_UI_BUNDLE.uipkg
```

未签名开发包只有在 Runtime 显式设置 `allow_unsigned_development=true` 时才会加载；默认拒绝。`IBundleSignatureVerifier` 已定义 Ed25519 验证边界，但阶段 A 没有生产密钥和内置公钥，因此没有伪造“签名成功”实现。

## 可选 SDL 窗口

macOS/Linux 单配置生成器：

```sh
cmake -S . -B build/sdl -DHMI_ENABLE_SDL_PC_PORT=ON
cmake --build build/sdl --config Release
build/sdl/hmi_pc_window_sdl build/stage_a_bundle/HMI_UI_BUNDLE.uipkg
```

Windows Visual Studio：

```powershell
cmake -S . -B build\sdl -DHMI_ENABLE_SDL_PC_PORT=ON
cmake --build build\sdl --config Release
build\sdl\Release\hmi_pc_window_sdl.exe build\stage_a_bundle\HMI_UI_BUNDLE.uipkg
```

窗口中鼠标驱动组件，`1`/`2` 切换示例页，Esc 退出。Mock `toggle` 的 `off/on` 和 `level_selector` 的 `1..5` 只属于示例应用控件策略，不是 Profile/UART 映射。

截至 2026-07-24，当前 macOS 主机已验证 SDL2 编译、动态链接、Bundle 启动和 `SDL_VIDEODRIVER=dummy` 三帧 smoke；Windows/MSVC/SDL 尚未实机验证，可见窗口也尚未做人工视觉验收。

## 工程边界

```text
examples/customer_ui -> tools/uipkg_tool.py -> HMI_UI_BUNDLE.uipkg
                                                   |
                                                   v
apps/pc_sim / apps/pc_window_sdl
        |
        +-> SoftwareRasterUiRenderAdapter -> RGB frame + hit regions
        +-> RawPointerEvent -> PointerInputAdapter -> UiInputEvent
                                                   |
                                                   v
BundleReader/ResourceStore -> UiDocument -> UiPageRuntime
                                                   |
                                                   v
UiNavigator/RenderAdapter <-> Binding Engine <-> UiModel
                                      |
                                      v
                         CommandArbiter -> Mock Profile -> Mock Mainboard

runtime/protocol   真实协议接口占位；当前无 Codec/UART 实现
runtime/ports/pc   无窗口光栅、原始指针适配器及可选 SDL 壳
runtime/ports      LVGL/HPM6750 端口占位；当前无硬件实现
runtime/bundle     平台无关流式 Bundle Reader/Loader/ResourceStore
runtime/ui_runtime 页面资源、导航、安全离页、Binding、输入和渲染的集中协调层
```

页面、SDL 事件源和 PointerInputAdapter 均不能直接访问 Profile 映射、协议字节、硬件控制或 `CommandArbiter::submit()`。

## 明确未实现

- 真实 UART 帧、对象 ID、方向、值长度、Codec、命令字、ACK 解释；
- 任何真实椅型 Profile、安全规则、Fault Catalog、Program Catalog；
- Ed25519 生产签名和设备内置公钥验证；
- LVGL 9、HPM6750、真实触摸、SD、外部 Flash、A/B 安装与回滚；
- 设备端图片转换/解码与 LVGL Image Adapter、TTF/OTF 输入适配器、中文字体授权与资源方案、复杂文本排版；
- 最终量产客户视觉拆件、动画、Windows 实机回归和硬件性能验收。

这些内容必须在真实抓包、硬件参数、字体/资源输入或下一阶段明确需求后实现，不能从协议总纲猜测。
