# UI IR v4 输入绑定契约

- 状态：阶段 A 已实现
- 日期：2026-07-24
- UI IR：v4
- Bundle Blob：`ui_ir_v4`
- 最低 Runtime ABI：4
- 兼容边界：C++ Loader 只读兼容 UI IR v1/v2/v3/v4；只有 v4 具备无歧义输入绑定

## 1. 为什么 v3 不够

UI IR v3 已经能表达主题、标题、百分比布局、位图字体、组件标签、字段绑定、动作 ID 和动作参数名，但它不能无歧义回答三个输入问题：

1. 动作参数来自控件当前值，还是页面声明的固定字面量；
2. HOLD 动作按下时应提交什么固定参数；
3. `Released`/`Cancelled` 应提交哪个配对 RELEASE 动作。

如果由 PC、SDL 或 LVGL 端口根据组件名、Action 名或控件类型猜测这些信息，就会在平台层形成第二套动作映射，并绕过 DSL、公共语义注册表和 Runtime 权限边界。因此 v4 把输入绑定编译为显式 IR；平台端只报告“哪个组件发生了什么输入”，不解释业务动作。

UI IR v3 的字体和渲染能力没有被删除。v4 在 v3 视觉契约上只增加输入绑定字段。

## 2. DSL 契约

### 2.1 控件值作为动作参数

推荐写法：

```yaml
action:
  id: upper_core.set_intensity
  value_from: control.value
```

也兼容显式参数名写法：

```yaml
action:
  id: upper_core.set_intensity
  arguments:
    level: control.value
```

打包器从公共语义注册表取得唯一参数名。阶段 A 每个输入动作最多支持一个参数；`value_from` 与 `arguments` 互斥。`control.value` 和 `control.selection` 都编译为 `value_source=control`。

### 2.2 HOLD 固定参数与配对 RELEASE

```yaml
hold_action:
  id: posture.backrest.move
  arguments:
    direction: up
release_action: posture.backrest.release
```

约束：

- `action` 与 `hold_action` 互斥；
- `hold_action.id` 必须在公共语义注册表中声明为 `hold`；
- `release_action` 必须存在且声明为 `release`；
- `release_action` 必须精确等于 HOLD 注册项的 `paired_release_action`；
- 字面量必须符合注册表参数类型、枚举集合和基础数值边界；
- 阶段 A 不允许多参数或模糊参数映射。

这些检查不等于真实椅型安全规则。激活 Profile 可以在 CommandArbiter 中继续施加更严格的能力、前置条件、范围、仲裁和安全限制。

### 2.3 无参数动作

注册表声明无参数的 SET/STEP/TRIGGER 动作不应声明 `value_from` 或非空 `arguments`，编译为 `value_source=none`。

### 2.4 Widget 视觉状态资源

```yaml
visual:
  normal: asset.button.normal
  pressed: asset.button.pressed
  selected: asset.button.selected
  disabled: asset.button.disabled
```

约束：

- 状态键只允许 `normal`、`pressed`、`selected`、`disabled`；
- 每个状态值必须是已声明的 `binary_asset` 资源 ID；
- `pressed` 存在时必须同时声明 `normal`；
- 状态资源自动加入当前页 `requires.resources`；
- 视觉状态不属于字段 Binding，不产生 Action，也不得承载 Profile/UART/硬件映射。

## 3. UI IR v4 文本格式

文件头：

```text
UIIR\t4
```

v4 保留 v3 的 `THEME`、`FONT`、`PAGE`、`RESOURCE` 记录。每条 `WIDGET` 固定为 17 列：

```text
WIDGET
widget_id
component_type
field_path
action_id
argument_name
value_source
literal_type
literal_value
release_action_id
visible_condition
enabled_condition
x
y
w
h
label_resource_id
```

实际文件以 TAB 分隔，以上换行仅用于展示列顺序。

### 3.1 输入字段

| 字段 | 允许值 | 规则 |
|---|---|---|
| `action_id` | 公共语义 Action ID 或空 | 非空时必须形成完整输入绑定 |
| `argument_name` | 注册表中的唯一参数名或空 | `none` 时必须为空；`control/literal` 时必须非空 |
| `value_source` | `none` / `control` / `literal` | 无主动作时为空；有主动作时必须显式给出 |
| `literal_type` | `bool` / `int` / `string` 或空 | 仅 `literal` 使用 |
| `literal_value` | 类型化文本或空 | bool 为 `true/false`；int 为十进制；string 为受限 IR atom |
| `release_action_id` | 配对 RELEASE Action ID 或空 | 仅 HOLD 绑定使用 |

`control` 不在 IR 中保存控件值；值只在运行时由 `UiInputEvent.value` 提供。`literal` 的值由页面包声明，平台事件不得覆盖。

### 3.2 `WIDGET_VISUAL` 记录

每个已声明状态生成一条记录：

```text
WIDGET_VISUAL	widget_id	normal	asset.button.normal
WIDGET_VISUAL	widget_id	pressed	asset.button.pressed
```

生成顺序固定为 `normal → pressed → selected → disabled`。Loader 拒绝未知 Widget、当前页未声明资源、未知状态和同一 Widget 的重复状态。Runtime 只把已验证的二进制资源 ID 放入 `UiRenderWidgetDefinition.visual`；图片解码和按压态显示属于 Render Adapter/Studio。

## 4. 平台无关输入事件

鼠标或后续触摸端口先产生不含业务动作的原始指针事件：

```cpp
struct RawPointerEvent {
    RawPointerEventType type;  // Down / Move / Up / Cancel
    int32_t x;
    int32_t y;
    std::optional<core::Value> control_value;
};
```

`SoftwareRasterUiRenderAdapter` 用实际绘制像素矩形执行命中测试；`PointerInputAdapter` 再根据应用显式注册的组件手势策略产生：

```cpp
struct UiInputEvent {
    std::string widget_id;
    UiInputEventType type;
    std::optional<core::Value> value;
};
```

事件类型：

```text
Activate
ValueChanged
Pressed
Released
Cancelled
```

允许的通用手势策略为 `ActivateOnRelease`、`ValueChangedOnRelease` 和 `HoldWhilePressed`。策略必须由应用按组件类型显式注册；适配器不得根据 Widget ID、组件命名、Action 名、Profile 或协议映射推断输入行为。

HOLD 状态机固定为：Down 产生 `Pressed`；Up 产生 `Released`；移出原区域、Cancel、窗口离开、窗口失焦或组件动态 disabled/hidden 产生 `Cancelled`。页面切换仍由 `UiPageRuntime` 离页流程先执行 `release_all_holds()`，输入适配器随后只清除旧 capture，不向新页面发送旧 Widget ID。

原始事件和 `UiInputEvent` 均不得携带 Action ID、参数名、ChairModelProfile、对象 ID、命令字、UART 字节、硬件句柄或 `CommandArbiter` 引用。当前 SDL 示例应用生成的 Mock `off/on` 和 `1..5` 只属于示例控件取值策略，不属于本契约的通用映射，更不是真实椅型规则。

## 5. Runtime 分发矩阵

`UiPageRuntime::dispatch_input()` 是平台输入到语义动作的唯一入口：

| 输入事件 | 允许动作 kind | 值规则 | Runtime 行为 |
|---|---|---|---|
| `Activate` | SET / STEP / TRIGGER | 按 `none/control/literal` 校验 | 解析 v4 Binding 后提交主动作 |
| `ValueChanged` | SET / STEP / TRIGGER | `control` 必须携值；`literal/none` 不得被事件覆盖 | 解析 v4 Binding 后提交主动作 |
| `Pressed` | HOLD | `control/literal/none` 按绑定校验 | 提交 HOLD 主动作 |
| `Released` | RELEASE | 事件不得携值 | 提交组件声明的 `release_action_id` |
| `Cancelled` | RELEASE | 事件不得携值 | 与 Released 相同，用于输入取消或手势中断 |

分发前还必须满足：

1. `UiPageRuntime` 已启动；
2. `widget_id` 属于当前页；
3. 对新的 `Activate`、`ValueChanged`、`Pressed`，组件当前可见且可用；
4. 对已启动 HOLD 的 `Released`、`Cancelled`，组件即使随后 disabled/hidden，仍必须允许提交当前页声明的配对 RELEASE，以确保停止动作；
5. 激活 Profile 支持目标 Action；
6. 事件类型与 Action kind 匹配；
7. 参数来源完整且平台没有覆盖字面量。

Runtime 生成的 origin 为：

```text
ui:<page_id>:<widget_id>:<event_type>
```

通过上述检查后，Runtime 才统一调用 `CommandArbiter::submit()`。最终参数类型、Profile 范围、前置条件、仲裁、确认和安全策略仍由 CommandArbiter/Profile 层负责。

## 6. 版本兼容边界

- UI IR v1/v2/v3 继续允许加载和渲染；
- v1-v3 没有 `input_action` 和 `release_action_id`，Runtime 必须拒绝输入，不能根据旧 `action_id`、组件类型或命名规则推断；
- UI IR v4 Bundle 必须声明 `runtime_abi_min >= 4`，Blob 类型必须为 `ui_ir_v4`；
- Runtime ABI 1/2/3 不得加载 v4 Bundle；
- v4 不改变 v3 的字体、标签、主题和布局语义；`WIDGET_VISUAL` 是可选记录，不影响没有视觉状态的旧 v4 页面。

## 7. 权限与协议边界

固定调用方向：

```text
PC/SDL/LVGL 输入源
→ RawPointerEvent / 其他平台原始事件
→ PointerInputAdapter / 对等平台适配器
→ UiInputEvent
→ UiPageRuntime::dispatch_input()
→ UI IR v4 Binding
→ CommandArbiter
→ ChairModelProfile 接口
→ Mock 或未来已取证的 Protocol Adapter
```

禁止方向：

```text
页面或平台输入源 → CommandArbiter::submit()
页面或平台输入源 → ChairModelProfile 映射
页面或平台输入源 → Protocol Adapter/UART 字节
```

阶段 A 只有 Mock ChairModelProfile 和模拟主控。本文不定义、暗示或推测任何真实椅型的对象字节、命令字、状态长度、波特率、ACK 语义或安全规则；真实映射必须以取证模板、可验证抓包和硬件资料为前置条件。
