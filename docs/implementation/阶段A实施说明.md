# 阶段 A 实施说明

- 日期：2026-07-25
- 状态：第一版工程骨架、Runtime Bundle、资源访问、页面生命周期、类型化渲染契约、UI IR v4 输入绑定、ARTWORK/NAVIGATE/WIDGET_VISUAL、软件光栅命中测试、PC 语义模拟、HMI Studio、ITS U 24 页样稿闭环与 macOS 桌面 .app 宿主已实现
- 当前实现与验证环境：macOS、AppleClang、Python 3
- 最终工具支持环境：Windows 和 macOS 共用同一实现
- 真实椅型：无；仅 `mock_only`
- 真实 UART 映射：无

## 0. 最小可执行实施计划

| 步骤 | 可执行结果 | 当前状态 |
|---|---|---|
| 1 | 建立平台无关 C++17 核心和清晰接口边界 | 完成 |
| 2 | 用 Mock Registry/Profile/Runtime Policy/Mainboard 建立语义闭环 | 完成 |
| 3 | 建立 UI DSL → UI IR → `.uipkg` 构建及 Python/C++ Runtime 校验闭环 | 完成 |
| 4 | 在 macOS 完成功能实现，并保持 Windows/macOS 共用验证入口 | 完成；macOS 已执行，Windows 待后续实机执行 |
| 5 | 运行核心测试、负向测试、包校验和 PC 模拟器 | 已在当前 macOS 主机通过 |
| 6 | 建立 Bundle 语义资源访问、页面导航、Binding 原子替换和离页 RELEASE 闭环 | 已在当前 macOS 主机通过 |
| 7 | 建立平台无关 Render Adapter、集中页面协调器、确定性 PC 状态快照和无依赖软件光栅帧 | 已在当前 macOS 主机通过 |
| 8 | 建立 UI IR v2 主题、标题、百分比布局从 DSL 到 `.uipkg`、Runtime Render Model 和像素帧的闭环 | 已在当前 macOS 主机通过；UI IR v1 只读兼容 |
| 9 | 建立 UI IR v3 字体/标签、BDF 子集化、`bitmap_font_v1` 解码和可读文字像素闭环 | 已在当前 macOS 主机通过；UI IR v1/v2 只读兼容 |
| 10 | 建立 UI IR v4 显式输入绑定、`UiInputEvent` → `UiPageRuntime` → CommandArbiter 闭环 | 已在当前 macOS 主机通过；UI IR v1/v2/v3 只读兼容但不推断输入 |
| 11 | 建立实际像素命中、`RawPointerEvent` → `PointerInputAdapter` → `UiInputEvent` 闭环，并提供默认关闭的 SDL2/SDL3 窗口壳 | 已在当前 macOS 主机通过单元测试；SDL2 编译/链接与 dummy 三帧 smoke 已通过，Windows 待实机 |
| 12 | 将 `UI样稿.pdf` 落地为 Studio 可操作的 24 页客户工程，并建立 ARTWORK/NAVIGATE 打包、Runtime 与 Studio 预览闭环 | 已在当前 macOS 主机完成；24 页、34 资源、268 热点，Studio 导航/校验/打包实测通过 |
| 13 | 用 `pic` 正式底图/切图替换参考整页图，并建立 Widget normal/pressed 资源从 DSL → UI IR → Runtime → Studio Pointer 状态的闭环 | 首页和快速模式页已完成；快速模式 4 组真实暗/亮切图已接入，打包器、Loader、Runtime、Studio 快照测试通过 |
| 14 | 将 Studio 封装为无需外部浏览器的桌面上位机，并建立 macOS `.app` 与 Windows `.exe` 构建入口 | macOS `.app` 已编译、临时签名和无界面自检通过；当前执行环境拒绝 GUI 启动权限，Windows 源码/构建入口已完成但待 Windows 实机编译与可见窗口验收 |

该计划不包含任何真实 UART 映射。真实协议实现的前置条件仍是完成取证模板并获得可验证抓包或硬件资料。

## 1. 本阶段决策

### 1.1 为什么核心使用 C++17

目标 Runtime 最终运行于 HPM6750；`UiModel`、Binding Engine 和 CommandArbiter 需要可直接迁移到嵌入式构建，而不能只做一个与目标 Runtime 分叉的脚本原型。当前核心不依赖 LVGL、HPM SDK、文件系统、线程或动态插件。

### 1.2 为什么工具使用 Python 标准库

最终工具必须同时在 Windows 和 macOS 使用。Python 3 标准库是两端共同、稳定且无需项目外包管理器的交集，因此 `tools/uipkg_tool.py` 是唯一规范实现：

- Windows 和 macOS 执行同一份源代码；
- 不需要 Ruby、PyYAML 或网络安装依赖；
- 内置受限 YAML 子集解析器，只接受当前声明式 DSL 必需语法；
- 明确拒绝 YAML alias、anchor、tag、block scalar 和任意对象构造；
- 只将小写 `true/false` 解释为布尔值，`off/on` 保持字符串；
- Ruby 文件只作为旧入口兼容转发，不维护第二套打包逻辑。

### 1.3 为什么验证编排也必须只有一份

如果 BAT 和 SH 分别实现完整流程，两端很快会出现参数、测试步骤和产物路径不一致。因此完整流程集中在 `scripts/verify_stage_a.py`：

1. 构建 UI IR 和 `.uipkg`；
2. 独立校验 Bundle；
3. 配置并构建 CMake；
4. 运行 CTest；
5. 运行 PC 语义模拟器。

`scripts/verify_stage_a.bat` 和 `scripts/verify_stage_a.sh` 都只是薄启动器。

平台差异只存在于编译器适配处：

- Windows：Visual Studio 2022 x64、`build\windows-vs2022`、MSVC `/W4 /permissive- /utf-8`；
- macOS：CMake 默认生成器、`build/cmake`、AppleClang `-Wall -Wextra -Wpedantic`。

可通过 `HMI_WARNINGS_AS_ERRORS` 控制 `/WX` 或 `-Werror`。

### 1.4 为什么 `.uipkg` 暂时未签名

架构允许开发样机通过独立配置接收未签名包；当前没有生产私钥、公钥 ID 和设备公钥。阶段 A 将 Header 标记为未签名开发包，C++ Runtime 只有在显式 `allow_unsigned_development=true` 时才接收，默认仍拒绝；接收前继续执行 Header/Payload、Manifest、TOC 和每项摘要校验。`IBundleSignatureVerifier` 只定义 Ed25519 验证边界，生产签名不能伪造。

### 1.5 为什么渲染层不能解析字符串

早期模拟器把 Binding 状态格式化为日志字符串。如果 LVGL/SDL Adapter 继续解析该字符串，将产生第二套隐式协议：字段顺序、空格和日志文案变化都可能破坏组件行为。因此 Binding Engine 现在直接输出类型化 `WidgetRenderState`：

```text
widget_id / component_type
reported_value / desired_value
quality / pending / request_state
visible / enabled / error_text
```

`format_widget_render_state()` 仅用于日志和诊断。图形 Adapter 必须消费类型化结构，不能从日志文本恢复语义。

### 1.6 为什么 UI IR v3 只增加确定性位图字体

UI IR v1 没有标题、主题和布局，UI IR v2 先增加了三类无执行能力的最小视觉数据：

- 固定八角色 `#RRGGBB` 主题；
- 页面标题的 `text_utf8` 语义资源 ID；
- 组件整数百分比矩形。

但 v2 没有字体和组件标签，只能把文案绘制为哈希指纹。UI IR v3 因此只再增加：

- 一个全局 `bitmap_font_v1` 语义资源 ID；
- 每个组件的 `text_utf8` 标签资源 ID；
- Runtime 解码后的固定字框、Unicode 码点、advance 和 1-bit 字形掩码。

BDF 是当前 Python 标准库打包器可确定性解析的构建中间源。打包器先校验 Bundle 全部文案的字形覆盖，再只打包实际使用的字形；Runtime 和 Render Adapter 不读取 BDF。示例字体为项目自造的 8×8 ASCII 测试字体，避免把系统字体或授权不明的第三方字体带入工程。

这些数据仍不能携带脚本、文件路径、Bundle offset、Profile 映射、协议字节或图形库对象。v3 Bundle 要求 `runtime_abi_min >= 3`；C++ Loader 对 UI IR v1/v2 保持只读兼容。v2 历史格式保留在 `docs/implementation/ui_ir_v2_minimal_visual_contract.md`，v3 字体格式见 `docs/implementation/ui_ir_v3_bitmap_font_contract.md`。

### 1.7 为什么 UI IR v4 增加显式输入绑定

UI IR v3 虽然携带 Action ID 和参数名，但无法区分参数来自控件值还是页面固定字面量，也无法表达 HOLD 对应的 RELEASE。若由 PC、SDL 或 LVGL 端口根据组件名或 Action 名猜测，会形成第二套动作映射，并让平台输入端接触不属于它的业务权限。

UI IR v4 因此只增加输入所需的最小信息：

- `value_source=none/control/literal`；
- `literal_type/literal_value`；
- HOLD 的 `release_action_id`；
- 固定 17 列 WIDGET 记录。

平台端只提交 `widget_id + event type + optional Value` 的 `UiInputEvent`。`UiPageRuntime::dispatch_input()` 根据当前页 Binding、visible/enabled、Action kind 和参数来源统一分发，再进入 CommandArbiter。v1-v3 继续只读加载和渲染，但因缺少完整输入信息而明确拒绝输入，不能推断。v4 Bundle 要求 `runtime_abi_min >= 4`，Blob 类型为 `ui_ir_v4`。详细契约见 `docs/implementation/ui_ir_v4_input_binding_contract.md`。

该版本变更不引入任何真实协议数据。Profile 可以在 CommandArbiter 中继续施加比公共注册表更严格的范围、能力、前置条件和安全规则。

### 1.8 为什么 PointerInputAdapter 独立于 Runtime 和 SDL

原始鼠标/触摸事件只有坐标、按下状态和可选控件值；UI Runtime 只应接收组件级 `UiInputEvent`；SDL 只负责窗口和宿主事件。如果把三者合在一起，会让核心 Runtime 依赖窗口库，或让 SDL 层根据 Action/Profile 猜测业务行为。

因此边界固定为：

```text
SDL/后续触摸事件
→ RawPointerEvent
→ SoftwareRaster 实际像素命中区域
→ PointerInputAdapter 显式组件手势策略
→ UiInputEvent
→ UiPageRuntime::dispatch_input()
```

`PointerInputAdapter` 只实现 capture 和手势状态机，不读取 UI IR Action、Profile 映射或协议。普通组件在区域内抬起才激活；HOLD 在按下时启动，在抬起、移出、取消、失焦或动态不可交互时停止。SDL 窗口只是可替换事件源和像素显示壳，默认构建仍不依赖 SDL。

## 2. 分层对应

| 架构层 | 当前实现 |
|---|---|
| UiModel | `runtime/core/include/hmi/core/ui_model.hpp` |
| 条件表达式 | `runtime/core/include/hmi/core/condition.hpp`，平台无关 AST、UI IR 解码、类型校验和只读求值 |
| Binding Engine | `runtime/core/include/hmi/core/binding_engine.hpp` |
| 类型化组件状态 | `WidgetRenderState`，由 Binding Engine 输出，平台渲染层只读消费 |
| CommandArbiter | `runtime/core/include/hmi/core/command_arbiter.hpp` |
| 公共语义 Schema | `MockSemanticRegistry`，与 Profile 分离的注册表子集 |
| ChairModelProfile | `IChairModelProfile` + `MockChairModelProfile` |
| Runtime 可用性派生 Mock | `MockRuntimePolicy`，与 Profile/页面分离 |
| 模拟主控 | `runtime/mock/src/mock_mainboard.cpp` |
| UI DSL/Compiler | `tools/uipkg_tool.py` |
| 跨平台验证编排 | `scripts/verify_stage_a.py` |
| UI IR | 打包器生成 `UIIR\t4`：继承 v3 的 THEME、FONT、标题、布局和标签，并在 17 列 WIDGET 中显式携带参数来源、类型化字面量和配对 RELEASE；Loader 只读兼容 v1/v2/v3/v4 |
| 页面导航 | `UiNavigator` 管理 entry page、目标页准备、离页和入页顺序，不访问协议或硬件 |
| 平台无关输入事件 | `RawPointerEvent` 只含坐标/指针阶段/可选控件值；`UiInputEvent` 只含组件 ID、事件类型和可选类型化值，均不携带 Action/Profile/协议信息 |
| PC 指针适配 | `PointerInputAdapter` 使用软件光栅实际像素区域和应用显式注册的组件手势策略，把原始指针转换为 `UiInputEvent` |
| 页面 Runtime 协调 | `UiPageRuntime` 集中协调资源、Binding、CommandArbiter、UiNavigator 和 Render Adapter，并作为平台输入到语义动作的唯一分发入口 |
| 平台无关渲染契约 | `IUiRenderAdapter` + `UiRenderPage`，只暴露标题/标签语义 ID、已解析文案、已解码字体、主题、归一化布局和类型化状态；不暴露 Bundle offset、Profile 映射或协议 |
| PC 状态渲染端口 | `MemoryUiRenderAdapter`，验证并保存当前页、标题、主题、布局、文案、字体和类型化组件状态，生成确定性文本快照 |
| PC 软件光栅端口 | `SoftwareRasterUiRenderAdapter`，显式注册 Display Profile，消费 v3/v4 作者主题/布局/位图文字并生成确定性 RGB/PPM 帧、FNV-1a 摘要和实际像素命中区域；v1/v2 使用兼容路径 |
| 可选 SDL PC 窗口 | `apps/pc_window_sdl`，SDL3 优先、SDL2 回退；默认关闭，只复用 RGB 帧和 PointerInputAdapter，不访问 Action/Profile/协议 |
| Bundle Loader | 平台无关 C++ `IBundleReader`、`FileBundleReader`、`UiPackageLoader`；PC 模拟器真实读取 `.uipkg`，Ed25519 verifier 仍为接口 |
| Bundle Resource Store | `BundleResourceStore` 只通过语义资源 ID 提供类型、大小、按块读取、摘要复核和受限文案读取 |
| Protocol Adapter | `IProtocolAdapter` 接口占位，无真实 Codec |
| LVGL Adapter | `IUiLvglAdapter` 继承平台无关渲染契约；具体 LVGL 实现仍为空 |

## 3. 已验证的不变量

1. Patch 任一字段非法时整批拒绝，UiModel revision 与已有字段不改变；
2. UI 请求只更新 `desired_value/pending/request_state`，不改 `reported_value`；
3. 状态回报满足 Profile 语义谓词后才进入 `CONFIRMED`；
4. 同一强度目标只保留最后一个排队值；
5. HOLD 在离页安全清理时自动提交 RELEASE；
6. Binding Engine 二次拒绝非 `customer_ui` 字段/动作；
7. DSL 打包器拒绝 `object_id` 等协议/Profile 键和 `sensitive` 字段；
8. YAML 子集解析器拒绝不安全或不受控语法；
9. C++ Runtime 流式校验 Bundle Header、Payload CRC32/SHA-256、Manifest、TOC 和每项 SHA-256，损坏会被拒绝；
10. Windows BAT 和 macOS SH 均转发到同一个 Python 验证编排器；
11. 条件表达式只支持 `all/any/not`、布尔字段、`field_valid`、枚举相等和整数范围；
12. 条件字段必须已注册、属于 `customer_ui` 且类型匹配，未知操作符在打包期拒绝；
13. `UNKNOWN/STALE/INVALID` 字段不会让布尔、枚举或范围条件误判为真；
14. 条件依赖字段更新后，Binding Engine 会重新渲染相关组件；
15. 页面条件只控制显示/可用性，不绕过 CommandArbiter 的 Profile 前置条件和安全检查；
16. Runtime ABI、客户、Mock Profile 修订、Display Profile、组件掩码和最小 Bundle 序号均在解析 UI 前完成早期拒绝；
17. Manifest 中重复出现的兼容性 ID/范围必须与 Header 一致；
18. 未签名包默认拒绝，只能由独立开发开关放行；声明为签名包但没有 Ed25519 verifier 时拒绝；
19. PC 模拟器的输入已经从独立 `ui.ir` 切换为 `.uipkg`，闭环为 BundleReader → UI IR → UiDocument → Binding → Arbiter → Mock Mainboard。
20. 页面资源引用在 UI IR 中以 `RESOURCE <semantic_resource_id>` 表达，页面不会得到 Bundle offset、文件路径或 Reader；
21. 文案读取必须满足调用方大小预算、资源 SHA-256、严格 UTF-8 且不含 NUL；二进制资源不能通过文案接口读取；
22. 目标页资源与 Binding 必须在无副作用的 Prepare 阶段全部验证成功，失败时不执行 Leave、不释放当前页 HOLD、不切页；
23. 成功离页时先统一释放所有 HOLD，再激活目标页 Binding；目标页 Binding 通过完整校验后原子替换；
24. 同页导航不重复触发生命周期；未知页、未启动导航和重复启动均明确拒绝；
25. 当前两页 PC 模拟闭环已验证 `home` 按住靠背上升后导航到 `status`，离页恰好提交一次 `posture.backrest.release`。
26. Binding Engine 向渲染层输出类型化 `WidgetRenderState`；诊断字符串不再是组件状态接口；
27. Render Adapter 只得到页面 ID、Display Profile、标题/标签语义 ID、标准主题、归一化布局、组件 ID/类型、已解析文案、已解码位图字体和已校验二进制资源语义 ID；
28. `UiPageRuntime` 是资源准备、Binding 切换、离页 RELEASE 和渲染生命周期的唯一协调点，页面不能直接取得 Bundle Store 或 CommandArbiter；
29. PC Adapter 拒绝不支持的组件、重复组件 ID、重复资源 ID、缺失标题/标签文案、非法字体元数据、字体/文案资源 ID 冲突、非法/混用布局和当前页之外的组件更新；
30. 目标页渲染 Prepare 失败时，当前页面、当前 Binding 和当前 HOLD 均保持不变；
31. PC 状态快照按页面声明顺序输出，不依赖指针、Bundle offset 或平台窗口系统。
32. 软件光栅端口只接受应用显式注册的 Display Profile；v2/v3 百分比布局必须映射为非零且不越界的像素矩形，不得从 Profile 名称猜测尺寸。
33. 软件光栅帧由整数绘制和固定 FNV-1a 算法生成；同一 `UiRenderPage` 和类型化组件状态必须产生相同 RGB 字节、PPM 头与帧摘要。
34. 修改主题、作者布局或组件标签必须改变帧摘要；UI IR v1 无视觉数据时继续使用默认 Palette 和诊断网格，v2 无字体时继续使用确定性指纹兼容路径。
35. 当前 PPM 已验证 DSL/BDF 到作者主题、布局和可读位图文字像素的闭环；统一验证入口还会生成 PNG，校验 Chunk CRC、IHDR，并解压 IDAT 与源 RGB 逐字节比较。
36. 打包器严格校验 BDF 字框、行宽、行尾 padding、码点唯一性和全部文案字形覆盖，缺 U+003F 或任一文案字形时拒绝构建。
37. Bundle 内只保存子集化 `bitmap_font_v1`，不保存宿主字体句柄、BDF 文本、TTF/OTF 文件或图形库对象。
38. `UiPageRuntime` 在页面 Prepare 阶段执行字体大小预算、二进制结构、码点升序、保留字段、padding 和标题/标签覆盖校验；失败时不激活目标页、不安装 Binding。
39. Software Raster 使用整数最近邻缩放绘制位图字形，同一字体、文案和页面状态在 Windows/macOS 应产生相同 RGB 字节；Windows 实机验证仍待执行。
40. 当前打包器生成 UI IR v4、`ui_ir_v4` Blob 和最低 Runtime ABI 4；Loader 对 v1/v2/v3/v4 保持只读兼容。
41. DSL 中 `action` 与 `hold_action` 互斥，`value_from` 与 `arguments` 互斥，阶段 A 输入动作最多一个参数且参数名必须与公共注册表精确一致。
42. HOLD 必须声明注册表配对的 RELEASE；固定参数必须通过 bool/int/string、枚举集合和基础数值边界校验，不能由平台输入覆盖。
43. 平台端只能提交 `UiInputEvent`，不能携带 Action ID、Profile 映射、协议字节或直接调用 `CommandArbiter::submit()`。
44. `UiPageRuntime::dispatch_input()` 对新动作拒绝未启动、非当前页、不可见、不可用、事件 kind 不匹配、控件值缺失、字面量被覆盖和 RELEASE 携值。
45. 已启动 HOLD 的 `Released/Cancelled` 不因组件随后 disabled/hidden 而被拦截，确保停止动作仍可提交；组件仍必须属于当前页并声明配对 RELEASE。
46. `Activate/ValueChanged` 只映射 SET/STEP/TRIGGER，`Pressed` 只映射 HOLD，`Released/Cancelled` 只提交声明的 RELEASE。
47. UI IR v1-v3 缺少完整输入绑定时 Runtime 明确拒绝，不根据旧 Action 字段、组件类型或命名规则推断。
48. 软件光栅命中测试严格使用实际绘制像素矩形；边界为半开区间，重叠时命中最后绘制项。
49. 组件手势必须由应用显式注册；缺失或重复策略被拒绝，不从 Widget ID、组件名、Action 或 Profile 推断。
50. 普通点击只在原区域内抬起时激活；HOLD 的 Down/Up/移出/Cancel 分别产生 Pressed/Released/Cancelled，窗口失焦和动态 disabled/hidden 也会取消。
51. 页面切换由 Runtime 先执行 `release_all_holds()`；PointerInputAdapter 只清旧 capture，不向新页面发送旧 Widget ID。
52. PC 模拟器的 power、强度值变更、HOLD Pressed、显式 Released、动态禁用 Cancelled 和离页安全 RELEASE 均经 `RawPointerEvent` → `PointerInputAdapter` → `UiPageRuntime::dispatch_input()` 完成。
53. SDL2/SDL3 目标默认关闭；当前 macOS 已通过 SDL2 编译、链接、Bundle 启动和 dummy 三帧 smoke。Windows 和可见窗口人工视觉验证仍待执行。


## 4. 受限条件表达式闭环

阶段 A 将冻结设计中的条件能力收敛为以下 DSL：

```yaml
enabled_if:
  all:
    - availability.upper_core.control
    - field_valid: upper_core.intensity
    - equals:
        field: system.power.state
        value: on
    - range:
        field: upper_core.intensity
        min: 0
        max: 5
```

打包器把条件编译成无函数、无跳转的后缀 UI IR。Runtime 解码为 `ConditionExpr`，Binding Engine 只读取 `UiModel.reported_value/quality`。页面不能通过条件访问协议对象、Profile 映射或硬件；动作提交后仍由 CommandArbiter 独立执行权限、前置条件、仲裁和安全检查。

当前范围比较仅面向公共注册表中的整数型语义字段，并采用闭区间 `[min, max]`。这不是协议字节范围，也不允许引用 `range_uint` 对象内部布局。


## 5. Runtime Bundle 闭环

C++ Runtime 不一次性读取整个 Bundle。`UiPackageLoader` 先按固定 256 B Header 解码，再以 16 KiB 块流式计算 Payload CRC32/SHA-256，随后读取 TOC，并对每个 Blob 独立计算 SHA-256。当前严格接受的 Blob 类型只有：

```text
manifest_json
ui_ir_v1
ui_ir_v2
ui_ir_v3
ui_ir_v4
text_utf8
binary_asset
bitmap_font_v1
```

加载顺序遵循冻结设计：

```text
Header/边界/CRC
→ Runtime/客户/Profile/显示/组件/序号兼容性
→ Payload CRC32/SHA-256
→ 未签名开发策略或 Ed25519 verifier
→ TOC/Blob 边界、唯一 ID、重叠、类型、每项 SHA-256
→ Manifest 安全声明及 Header 身份交叉校验
→ 建立仅含安全描述符的语义资源索引
→ 提取 ui_ir
→ UiIrLoader 构建 UiDocument
```

页面只得到 `UiDocument` 内的公共字段路径、Action ID 和受限条件表达式。Bundle 层不会向页面暴露 Profile 映射、UART 字节或硬件控制入口。

C++ 破坏性测试覆盖 CRC32/SHA-256 标准向量、Header/Payload/资源损坏、兼容性不匹配、组件缺失、回滚序号、未签名策略、签名 verifier 缺失、Manifest/Header 不一致、未知 Blob 类型、Manifest/Blob UI IR 版本不一致、资源越界、非法 UTF-8、资源类型误用，以及 UI IR 版本、THEME/FONT 顺序、标题/标签资源、布局边界、v4 17 列输入编码、参数来源、字面量、RELEASE、条件栈、重复 ID、字体 magic/尺寸/码点顺序/保留字段/padding/覆盖和预算错误。

## 6. 资源与页面生命周期闭环

`.uipkg` Loader 完成整体与逐项校验后，只向 `BundleResourceStore` 交付安全资源描述符。页面只声明语义资源 ID，例如：

```text
UIIR\t4
THEME\t121820\t283443\t1F262F\tE6EDF3\t2CBE78\t3CAAF5\tEBB039\tDE4D4D
FONT\tfont.ui.primary
PAGE\thome\tlcd_1024x600_landscape\ttext.app.title.en
RESOURCE\tfont.ui.primary
RESOURCE\ttext.app.title.en
RESOURCE\ttext.control.power.en
WIDGET\tpower_switch\t...\ttext.control.power.en
```

页面准备和切换顺序固定为：

```text
查找目标页
→ UiPageRuntime Prepare：验证全部目标 Binding，按语义 ID 校验并读取目标页资源
→ IUiRenderAdapter Prepare：建立不可见候选页并验证组件支持
→ Leave：CommandArbiter.release_all_holds(now_ms, "page_leave")
→ Render Adapter Leave
→ Enter：原子替换当前页 Binding，提交候选渲染页并重绘类型化状态
→ 更新 current_page
```

Prepare 必须无副作用。因此资源缺失、摘要错误、文案超预算或 Binding 非法时，当前页继续运行，当前 HOLD 不会因一次失败的导航请求而提前释放。Prepare 成功后才进入安全离页阶段；即使后续 Enter 失败，HOLD 也已经释放，不会因为页面激活错误让运动命令继续保持。

当前 PC 模拟器只保留已准备/当前页所需文案和解码后的字体子集，不要求把整个 Bundle 资源一次性装入 RAM。`bitmap_font_v1` 与 `binary_asset` 都通过语义资源接口按预算读取；后者仍可通过 `read_chunk()` 分块读取，为后续图片解码保留平台无关入口。

`MemoryUiRenderAdapter` 不创建窗口。它验证标题/标签文案、字体、主题、组件布局的一致性，并用确定性文本快照记录平台无关渲染输入和组件状态。

`SoftwareRasterUiRenderAdapter` 以应用显式提供的 Display Profile 创建纯 C++ RGB 画布。UI IR v3/v4 页面按作者百分比布局绘制，使用标准主题角色表达背景、组件、有效、等待、陈旧和错误状态，并用解码后的 `bitmap_font_v1` 绘制可读标题和组件标签；v2 无字体时使用确定性指纹兼容路径，v1 页面继续使用兼容诊断网格。端口可导出 PPM（P6）和 FNV-1a 摘要；`scripts/verify_stage_a.py` 会要求模拟器导出 1024×600 PPM，校验 P6 头和精确 RGB 字节数，再用 Python 标准库生成 PNG，验证 Chunk CRC、IHDR，并解压 IDAT 与源 RGB 逐字节比较。

当前命令行模拟器不再直接拼装业务输入，而是用软件光栅实际像素区域进行命中测试，再经 `RawPointerEvent` → `PointerInputAdapter` → `UiInputEvent` 验证 power、强度和 HOLD 闭环。组件手势由应用显式注册；平台端不携带 Action ID。`UiPageRuntime` 从 v4 Binding 取得动作和参数来源，对新动作校验 visible/enabled；对已启动 HOLD 的 RELEASE/Cancelled 使用显式 `release_action_id`，即使组件随后 disabled/hidden 也允许停止。

可选 `apps/pc_window_sdl` 已实现 SDL3 优先、SDL2 回退的窗口壳，复用同一 RGB 帧和 PointerInputAdapter。默认 CMake 配置不查找 SDL；显式开启 `HMI_ENABLE_SDL_PC_PORT=ON` 才增加窗口目标。当前 macOS 已验证 SDL2 编译/链接、Bundle 启动和 dummy 三帧 smoke，但尚未声明可见窗口人工视觉验收或 Windows 实机通过。

后续 LVGL/真实触摸 Port 仍必须实现相同权限边界；不能修改页面 DSL、UiModel、Binding Engine 或 CommandArbiter，也不能直接访问 Profile 或协议。

## 7. 跨平台执行入口

Windows PowerShell：

```powershell
.\scripts\verify_stage_a.bat
```

macOS Terminal：

```sh
./scripts/verify_stage_a.sh
```

也可分别直接调用 `py -3 scripts\verify_stage_a.py` 或 `python3 scripts/verify_stage_a.py`。

当前 macOS 主机已验证 Python 工具、C++ 核心、C++ Runtime BundleReader、CMake、CTest、`.uipkg` 模拟闭环，以及可选 SDL2 目标的编译/链接和 dummy smoke。Windows 分支已实现并有静态入口测试，但 Visual Studio/MSVC/BAT/SDL 必须在 Windows 实机执行后才能声明已实机通过。

## 8. 下一步入口

最短下一步不是猜测 UART，而是从有真实输入证据的方向推进：

1. **继续平台无关 UI 能力**：选择并定义 TTF/OTF 到确定性字体资源的输入边界、中文字体授权与子集策略，或增加图片资源格式/预算/解码契约；
2. **进入目标渲染端口**：在不改变 Runtime 权限边界的前提下实现 LVGL Adapter 和真实触摸事件源；
3. **进入真实椅型**：只有在完成 `chair_model_profile_evidence_v1.md` 并取得可验证抓包/硬件资料后，才创建只读 Profile、Object Catalog、Codec 与确认谓词。

当前没有真实抓包，因此应优先选择 1；SDL 可见窗口人工 QA 和 Windows 实机验证可作为并行验收项，但不应阻塞平台无关核心继续演进。


## 9. HMI Studio 上位机作者工具

截至 2026-07-25，阶段 A 已增加 `tools/hmi_studio` 以及 `apps/hmi_studio_desktop`。Python `StudioApp`、静态编辑器和 `UiPackageTool` 仍是两端共用核心；用户入口改为独立桌面上位机，macOS 使用 WKWebView，Windows 使用 WinForms + WebView2，不要求手动打开外部浏览器。桌面默认工程首次从 `examples/itsu_ui` 复制到用户应用数据目录，不直接覆盖基准示例。

Studio 已实现页面与组件树、拖放画布、位置/尺寸编辑、语义字段与动作选择、HOLD/RELEASE、条件 JSON、UTF-8 文案、BDF/二进制资源上传、主题颜色、Mock 字段、延迟确认、真实 `UiPackageTool` 校验、UI IR v4/`.uipkg` 构建以及工程 ZIP 导出。

Widget 视觉状态采用独立资源语义 ID，不复用字段绑定：

```yaml
visual:
  normal: asset.selection.muscle.normal
  pressed: asset.selection.muscle.pressed
  selected: asset.selection.muscle.selected
  disabled: asset.selection.muscle.disabled
```

`normal/pressed/selected/disabled` 均可选，但 `pressed` 存在时必须同时声明 `normal`；所有状态只能引用 `binary_asset`。打包器自动把状态资源加入页面资源依赖，并按固定顺序生成 `WIDGET_VISUAL`。Studio 在 pointer down 立即显示 pressed，pointer up/cancel 恢复；没有 pressed 图片时只使用缩放/亮度作为基础反馈。视觉状态只传给 Render Adapter，不生成动作、不解释 Profile，也不包含协议映射。

`tools/import_itsu_pic_assets.py` 扫描 `pic/26`、`pic/72`、`pic/112`、`pic/126`，当前生成 `build/pic_asset_inventory.json`（933 项）。首页与快速模式页已使用 `pic/26` 的基础底图和静态切图重建；快速模式 4 个交互按钮使用 8 张独立 PNG。重新导入原始 BMP 时需要 Pillow；生成后的 PNG 已纳入工程，因此 Windows/macOS 日常 Studio 使用、校验和打包不需要 Pillow。

桌面入口：

- macOS：scripts/build_hmi_studio_desktop_macos.sh、scripts/run_hmi_studio_desktop_macos.sh；产物 build/desktop/macos/MassageChairHMIStudio.app；
- Windows：scripts/build_hmi_studio_desktop_windows.bat、scripts/run_hmi_studio_desktop_windows.bat；目标产物 build\desktop\windows\win-x64\MassageChairHMIStudio.exe；
- scripts/run_hmi_studio.sh 与 scripts/run_hmi_studio.bat 只保留为外部浏览器开发调试入口。

桌面宿主以 --no-browser、127.0.0.1 和端口 0 启动核心，解析系统分配端口，等待 /api/bootstrap 就绪后才加载页面；WebView 禁止离开该本机 origin，窗口退出时终止子进程。当前 macOS 开发包依赖 Python 3.9+，宿主会检测解释器并给出原生错误。

Studio 后端在保存前递归拒绝协议/Profile 敏感键；前端不提供 UART、对象 ID、命令字、地址、字节、位或 Codec 的输入路径。当前 Mock 行为不代表任何真实椅型映射或安全规则。

## 10. ITS U 交互 UI 样稿

`UI样稿.pdf` 已落地为 `examples/itsu_ui`，不是仅保存静态截图：

- 24 个 `1024×600` 页面视觉资源；
- 268 个显式交互热点；
- 启动、肩位检测、肩位调整、主页、自动/手动/气压/SONIC、设置和防夹状态路由；
- `page.reference_image -> ARTWORK`；
- `widget.navigate_to -> NAVIGATE`；
- 桌面 Studio 的内嵌 WebView 中，编辑模式显示热区，交互预览模式隐藏热区视觉但保留点击；
- 自动与 SONIC 程序只提交公共语义 `system.program.start`，程序编号是隔离 Mock 设计 ID，不是真实 Profile/UART 映射。

Runtime 核心只验证和传递 `artwork_resource_id`，不解析 PNG。Studio 使用受限资源接口显示工程已声明图片；设备端图片转换/解码应由后续 Render Adapter 实现。

2026-07-25 当前 Studio 功能回归已覆盖 24 页视觉稿加载、启动链、主页五入口、自动五类 Tab、SONIC 五频率、设置四页、Mock 程序启动、编辑/预览热区状态、防夹继续、Studio 校验和 `.uipkg` 生成。

完整页面清单、路由、DSL/IR 合约、启动方式和验收记录见：

```text
docs/implementation/itsu_ui_sample_design.md
```

