# 按摩椅 HMI 低代码 UI 框架设计

- 状态：架构已确认，待进入实现
- 日期：2026-07-23
- 目标平台：HPM6750 显示板、LVGL 9、横屏触摸屏
- 支持分辨率：800×480、1024×600、1280×800
- 关联协议：
  - `设备协议规范 V0.4_20220523.md`：UART 帧、地址、数据对象封装
  - `设备协议总纲 V10.0_20250722-1.md`：按摩椅控制与状态对象

---

## 1. 原始目标

客户只提供不同的 UI 样稿，由内部工程师实现。框架必须减少以下重复劳动：

- 反复手写 LVGL 控件创建、坐标、尺寸、样式和事件回调；
- 每个客户项目重复解析串口帧、处理状态同步和命令确认；
- 不同客户 UI 复制一套业务逻辑；
- 图片、字体、主题和页面文件散落且无法可靠升级、回滚。

框架的目标不是让客户直接编写 CSS/XML，也不是实现完整浏览器；目标是让内部工程师将样稿转换为声明式页面、主题和资源，并由稳定 Runtime 在屏端渲染。

### 1.1 成功标准

1. 常规客户页面只修改 UI 描述、主题和资源，不手写页面 LVGL C 代码；
2. 页面不直接处理 UART 帧、不直接控制硬件；
3. 同一功能可呈现为不同视觉形态，但共用状态、动作、确认和故障处理；
4. 客户 UI 可通过 SD 卡离线安装，不必重刷显示板 Runtime；
5. 安装中断、包损坏或新 UI 启动失败时，可自动回退旧 UI；
6. 升级 LVGL 大版本时，改动收敛在 Runtime 的 LVGL Adapter，不修改客户页面工程。

### 1.2 非目标

- 不实现任意 HTML/CSS/JavaScript 浏览器；
- 不开放 UI 包执行任意脚本或原始串口帧；
- 不让 UI 包绕过主控安全策略；
- 不承诺所有未来特殊动画均零 C 代码。新视觉机制首次仍允许实现一个受控 C 组件，但其后的页面应继续声明式使用该组件。

---

## 2. 已确认的核心决策

### D1：固定 Runtime，可替换 UI Bundle

显示板应用固件长期稳定，包含 LVGL、协议适配、状态模型、命令仲裁、组件库和 UI 包加载器。

客户差异以 `UI Bundle`（`.uipkg`）交付，内容包含页面描述、布局、主题、文案、图片、字体、动画、绑定和导航图。绝大多数客户改版只替换 UI Bundle。

### D2：SD 卡只做安装介质，不作为长期运行资源盘

资源最终安装在显示板的板载 Flash（优先外部 QSPI NOR Flash）中。运行时不依赖 SD 卡，SD 卡可在安装后拔出，也可保留而不触发重复安装。

### D3：UI 源不直接生成 LVGL API 调用

UI 编译器生成稳定的抽象描述/二进制 IR，而不是让客户工程直接依赖 `lv_button_create()` 等 LVGL API。Runtime 的 `ui_lvgl_adapter` 是唯一直接调用 LVGL 的层。

### D4：页面只绑定产品语义，不绑定协议字节

页面使用：

```yaml
bind: auxiliary.heating.leg.level
action: auxiliary.heating.leg.set_level
```

页面禁止使用：

```yaml
object_id: 0x0214
byte: 6
bits: 0..3
```

协议对象、字节、位、命令编码、主从方式均由 `ChairModelProfile` 映射。

### D5：客户 UI 与椅型能力分离

- `CustomerUiPackage`：页面布局、视觉、资源、导航；
- `ChairModelProfile`：协议映射、功能能力、参数范围、自动程序目录、安全规则。

同一客户 UI 可适配多个型号；同一型号可换多个客户 UI。

---

## 3. 总体架构

```text
客户样稿 / Figma / 素材
          │
          ▼
UI 工程源（页面 DSL、主题、文案、资源、布局覆盖）
          │
          ▼
PC UI 编译器 ── 校验 / 资源转换 / 预览 / 截图回归
          │
          ▼
HMI_UI_BUNDLE.uipkg
          │
          ▼
SD 卡离线安装 ── 校验 / 写入备用槽 / 回读 / 原子切换
          │
          ▼
显示板 UI Runtime
├── UI Bundle Loader
├── Page Manager / Navigation
├── Binding Engine
├── Command Arbiter
├── UiModel
├── Massage Domain Components
├── Resource Manager
├── Protocol Adapter
└── LVGL Adapter
          │
          ▼
LVGL 9 / 显示 / 触摸
          │
          ▼
UART 产品协议
          │
          ▼
按摩椅主控板
```

---

## 4. 协议适配边界

### 4.1 已知协议事实

帧协议文档定义：

- UART：19200 bps、8N1、无校验；
- 帧边界：`0x7E`；
- 帧结构：`SU + PTU + PDU + CSU + EU`；
- `PTU` 当前取 `0x00`；
- 校验：PTU 到 PDU 的无进位累加和；
- 数据对象：`长度(1B) + 对象ID(2B，小端) + 变长值`；
- 普通帧建议限制在 128 字节以内；
- CDU 支持查询、设置需应答、设置无需应答、状态主动传送；
- 协议中的“配套控制器”地址为 `0x30`，主控地址为 `0x01`。

对象总纲定义：

- 旧 `0x0001`、`0x0010` 正在逐渐被新对象替换；这**不代表** `0x0002~0x00A0` 的领域对象可以忽略；
- `0x0100` 是新的通用按摩椅控制对象，但不是显示板唯一的控制入口；
- `0x0200~0x0215` 是主要汇总状态对象，但不是唯一的状态来源，例如音频、AI、告警等也有独立对象；
- `0x0002`、`0x0012`、`0x0013`、`0x0020~0x0041`、`0x0070`、`0x0090~0x0092`、`0x00A0` 必须作为一等协议对象纳入 Profile Object Catalog；
- 状态对象会按实际情况分时、动态组合发送；
- 不同型号中同一对象 ID 的数据内容和长度可能不同。

### 4.2 适配层职责

`ui_protocol_adapter` 负责：

```text
UART DMA/中断收发
帧边界与转义处理
校验
PDU 与多个数据对象拆包
查询/设置/主动状态/应答处理
主从轮询或对等通信模式
依据 Profile Object Catalog 执行对象方向、长度和 Codec 校验
将对象输出为 UiModelPatch / ExternalIntent / RuntimeConfigPatch / ProtocolDiagnostic
协议异常、超时和统计
```

页面、组件、UI Bundle 不允许出现协议帧和对象字节细节。

### 4.3 通信角色必须由 Profile 指定

协议规范同时出现主控轮询与对等通信描述，不得在 Runtime 中写死。每个椅型 Profile 定义：

```yaml
transport:
  role: polled             # polled / peer
  local_address: 0x30
  mainboard_address: 0x01
  baudrate: 19200
  protocol_type: 0x00
  frame_max_bytes: 128
```

### 4.4 命令确认的两级语义

每一次 UI 动作均需要经过：

```text
传输确认：主控是否接受本帧/本对象；
业务确认：后续状态对象是否实际回显为目标状态。
```

例如 UI 请求腰背热敷 3 档时，不能在点击瞬间把真实状态写成 3。只有主控经协议应答，并由**当前 ChairModelProfile 定义的反馈对象与语义谓词**回显目标值后，才将该值标记为已生效；该反馈在某些椅型中可以来自 `0x0214`，但不得由页面或公共 Runtime 写死。

### 4.5 命令仲裁器

通用帧协议的 ASU 默认未定义，不得未经主控协议团队确认就将其用作事务号。第一版必须串行管理同一业务目标的请求：

```text
SET       设置目标值
STEP      增加/减少一档
TRIGGER   一次性触发
HOLD      长按连续动作开始/保持
RELEASE   长按动作停止
```

规则：

1. 同一语义字段同一时刻只允许一个未确认请求；
2. 滑条只保留最后目标值，合并中间值；
3. 靠背、小腿等持续动作必须在松手、离页、通信超时和故障时发送停止；
4. 超时后显示“状态未确认”，下一次主控状态同步覆盖 UI 期待值；
5. 将来如主控正式定义 ASU 为 16 位 `transaction_id`，再升级为可关联的并发事务模型。

### 4.6 重要对象必须进入 Object Catalog

协议对象不能简单按“新对象/旧对象”或“控制/状态”二分后丢弃。每个椅型 Profile 必须声明下列对象是否启用、允许的方向、长度范围、Codec、刷新策略和最终输出；对象标题本身不能替代该配置。

| 对象 | 领域类别 | Runtime 的标准输出 |
|---|---|---|
| `0x0002` | 按摩椅告警信息 | `fault.*`、告警事件、动作抑制条件 |
| `0x0012` | 快捷按键控制 | `ExternalIntent` 或快捷键状态；若允许触发动作，仍经过 CommandArbiter |
| `0x0013` | 主控语音控制 | `voice.*`、`ExternalIntent`、语音会话/执行诊断 |
| `0x0020 / 0x0021` | 按摩机芯控制/配置 | 机芯语义状态、范围、能力或 Runtime 配置增量 |
| `0x0030 / 0x0031` | 小腿控制/配置 | 小腿相关语义状态、范围、能力或 Runtime 配置增量 |
| `0x0040 / 0x0041` | 侧板控制/配置 | 对应椅型定义的语义状态、能力或 Runtime 配置增量 |
| `0x0070` | 机芯按摩头加热控制 | 加热相关语义状态与动作映射 |
| `0x0090 / 0x0091 / 0x0092` | 蓝牙功放控制/状态/特殊信息 | `audio.*`、音频事件和诊断 |
| `0x00A0` | AI 模块信息 | `ai.*`、模块能力、会话或诊断 |
| `0x0100` | 新通用按摩椅控制 | 通用语义动作、传输应答和控制反馈 |
| `0x0200~0x0215` | 汇总状态 | `system.*`、机芯、姿态、气囊、辅助、故障等确认状态 |

`ExternalIntent` 只表示“从快捷键、语音或外部控制来源收到了一个语义意图”，不是绕过安全的直接控制。其方向是主控→显示板、显示板→主控还是双向，必须由 Profile 的 `object_direction` 定义；Runtime 必须避免把收到的意图重新编码回同一对象而造成回环。

---

## 5. 统一按摩椅语义模型

`UiModel` 是屏端唯一的产品状态真相来源。它将分时到达的协议对象合并为稳定的领域状态；LVGL 页面、领域组件、安装器和 UART 解析器都不得各自保存另一份“椅子当前状态”。

```text
UART 原始对象
      ↓ 仅协议适配层可见
Profile Decoder
      ↓ 原子提交字段增量
UiModel
      ↓ 仅语义路径可见
组件 / 页面 / 诊断页
```

模型根目录第一版固定为：

```text
UiModel
├── system                 # 开关机、暂停、倒计时、语言、亮度、程序
├── body_detection         # 人体检测与相关状态
├── health                 # 健康检测结果与流程状态
├── audio                  # 连接、音量、播放等
├── voice                  # 主控语音控制的会话、状态和诊断
├── ai                     # AI 模块能力、状态、会话和诊断
├── anti_pinching          # 防夹状态；只读
├── upper_core             # 上机芯
├── lower_core             # 下机芯
├── posture                # 靠背、腿托、零重力等姿态
├── airbag                 # 气囊
├── auxiliary              # 滚轮、加热、灯光等辅助功能
├── fault                  # 标准化故障与告警
├── capability             # 当前椅型静态能力，启动时由 Profile 投影
├── availability           # 动态可用性，例如安全互锁、模式限制、通信状态
└── defaults               # 已保存默认项的状态
```

语义路径是 Runtime ABI 的一部分。例如 `auxiliary.heating.leg.level` 一旦发布，后续只能弃用、不能改名复用；这样已有客户 UI 包在 Runtime 升级后仍可被判定为兼容或明确拒绝，不能悄悄绑定到错误功能。

### 5.1 单个字段的统一状态契约

每个可绑定字段使用同一类逻辑记录，而不是只有一个裸值：

```text
ModelField<T>
├── reported_value      主控已回报、当前被确认的值
├── quality             UNKNOWN / VALID / STALE / INVALID
├── updated_at_ms       最近一次被有效协议数据更新的时间
├── source_revision     产生该值的 UiModel 递增版本，仅供诊断与订阅去重
├── pending             是否有尚未完成的用户请求
├── desired_value       请求目标；仅在 pending 时有效
├── request_state       NONE / QUEUED / SENT / WAIT_REPORT / CONFIRMED /
│                       REJECTED / TIMEOUT / CANCELLED
└── last_error          失败原因；不能替代 fault 域
```

含义必须严格区分：

```text
reported_value：唯一可以表示“椅子已经处于此状态”的值；
desired_value：用户希望达到但尚未由状态回显确认的目标；
quality：值是否可信，不代表用户是否刚操作；
request_state：本次动作的生命周期，不代表椅子真实状态。
```

因此，点击“腰部加热 3 档”后，组件可以显示“目标 3 档，等待确认”，但不能把 `reported_value` 直接改成 3。主控回报对应状态后，Decoder 更新 `reported_value`，命令仲裁器才把请求置为 `CONFIRMED`。

### 5.2 状态质量、分时上报与增量合并

对象总纲明确状态对象会按实际情况分时、动态组合发送，且同一对象 ID 在不同椅型中可能长度不同。因此 Runtime 必须遵守：

```text
1. 启动时所有协议来源字段均为 UNKNOWN，绝不以 0 伪造“关闭”；
2. Decoder 只更新本次对象中已经验证过的字段，未出现的字段保留原值与原质量；
3. Profile 为每个字段或对象定义 max_age_ms；超时后从 VALID 变为 STALE，不清零；
4. 长度、枚举值、位域或校验不符合 Profile 时，整次对象更新拒绝提交，并记录协议诊断；
5. 同一对象解析出的多个字段先在临时 Patch 中完成校验，再一次性提交 UiModel，页面不得看到半解析状态；
6. INVALID 表示已收到但不可解释的数据；UNKNOWN 表示从未收到；STALE 表示旧值仅可用于展示，不应默认允许危险动作。
```

`availability.*` 是在每次状态更新、故障更新或命令状态变化后，由 Runtime 根据 Profile 安全规则计算的派生状态。例如“某姿态动作当前可否发起”不能只靠页面的 `disabled_if` 判断，页面的禁用只是视觉反馈，真正的动作拦截必须由仲裁器执行。

### 5.3 命令请求与确认模型

页面只能向 `CommandArbiter` 提交类型化语义请求：

```text
UiActionRequest
├── request_id           Runtime 本地递增 ID；不映射为协议 ASU
├── action_id            例如 auxiliary.heating.leg.set_level
├── kind                 SET / STEP / TRIGGER / HOLD / RELEASE
├── arguments            经 Action Schema 校验后的类型化参数
├── target_key           同一业务目标的串行仲裁键
├── origin               触摸页面 / 快捷键 / 主控语音 / 维护入口，仅用于审计
├── created_at_ms
└── deadline_ms
```

请求状态机：

```text
QUEUED
  ↓ 安全、能力、参数和通信前置条件通过
SENT
  ↓ 如协议存在应答
TRANSPORT_ACCEPTED
  ↓ 如要求状态回显
WAIT_REPORT
  ├── 状态谓词满足 → CONFIRMED
  ├── 主控明确拒绝 → REJECTED
  └── 超时 → TIMEOUT

任意时刻：安全条件失效、离页、松手或通信保护触发 → CANCELLED / RELEASE
```

每个 Action 在 Profile 中明确 `confirmation_policy`：

| 策略 | 适用情形 | 成功条件 |
|---|---|---|
| `state_match` | 可由状态对象回显的设置类动作 | 指定语义字段满足目标谓词 |
| `transport_ack_only` | 协议定义只有执行应答、无状态回显的非关键触发 | 收到成功应答 |
| `edge_event` | 一次性动作需要等待独立完成事件 | 收到指定事件或状态边沿 |

默认策略是 `state_match`。任何影响姿态、机芯、气囊或安全边界的动作不得因为“帧发送成功”就显示成功。

来自 `0x0012` 快捷按键或 `0x0013` 主控语音控制的语义意图，若当前 Profile 将其定义为入站动作，也必须转换为同一个 `UiActionRequest` 并走相同的能力、参数、仲裁和安全检查；它们只是在 `origin` 上不同，不能成为绕过动作约束的旁路。

对 `HOLD` 类动作，Profile 必须同时提供对应 `RELEASE` 动作与最大保持时长。Runtime 无条件在以下时机发送 Release：

```text
手指抬起 / 触摸被取消 / 页面离开 / 弹窗遮挡 / 通信超时 /
安全互锁出现 / 看门狗恢复前的安全清理
```

### 5.4 公共语义注册表：先冻结 UI 与协议之间的 ABI

正式注册表位于：`docs/contracts/ui_semantic_registry_v1.yaml`。它是 Runtime、Profile、UI DSL、打包器和模拟器共同遵守的**语义 ABI**，不是协议字段表。

注册表中的每个字段、动作和事件都定义：

```text
稳定语义路径 / 值类型 / 单位 / 访问方式 / Exposure 权限 /
可兼容组件 / 可用性策略 / 生命周期与兼容性规则
```

协议对象号、方向、长度、字节偏移、位域、命令字和椅型差异**不得**写入该注册表；它们只能由 `ChairModelProfile` 映射到已注册语义。这样客户更换一套视觉页面时，既不接触串口协议，也不会把不同椅型的底层差异复制进页面。

| 类别 | 典型语义路径 | 目的 |
|---|---|---|
| 业务确认状态 | `system.power.state`、`upper_core.intensity`、`posture.backrest.motion_state` | 页面只展示主控确认值与标准 pending 状态 |
| 高层控制 | `upper_core.set_intensity`、`posture.backrest.move` | 页面提交受类型约束的语义请求，统一进入仲裁器 |
| 能力与范围 | `capability.*`、`ranges.*` | Profile 定义“是否有”和“可设范围”，页面不写型号判断 |
| 安全可用性 | `availability.*`、`anti_pinching.*`、`fault.*` | Runtime 计算并拦截动作，页面只显示结果 |
| 维护/工厂与敏感数据 | `side_panel.*`、`audio.bluetooth.pin`、`ai.user_id` | 明确隔离，不能被客户 UI 误用或泄露 |

#### 5.4.1 Exposure 权限模型

| Exposure | 可被谁引用 | 目的 |
|---|---|---|
| `customer_ui` | 已签名的客户 UI Bundle | 正常产品页面可绑定/触发 |
| `service_only` | 内部维护 UI | 维护诊断、受控调试入口 |
| `factory_only` | 工厂/标定流程 | 严禁进入客户 UI Bundle |
| `sensitive` | 默认任何 Bundle 均不可引用 | PIN、蓝牙地址、用户 ID 等；也必须从默认日志、截图和诊断导出中删除 |

这一层不是“页面隐藏”约定，而是打包器、Bundle 安装校验和 Runtime 绑定引擎都必须强制执行的权限边界。`0x0021`、`0x0031`、`0x0041` 一类配置对象中大量电机计数、闭环和硬件端口字段，即使可被协议读到，也不能因此自动成为客户 UI 字段。

#### 5.4.2 注册表的边界

1. `reported_value` 是唯一确认状态；`desired_value/pending/request_state` 属于统一状态信封，不由页面手写逻辑；
2. Decoder 必须先完成单位转换和类型校验，例如将底层温度 ADC 转换为 `temperature_c`，页面不得猜测单位；
3. Profile 可以声明功能不支持、范围、故障目录、程序目录和受限的 Runtime 配置；不能发明任意未注册路径；
4. 新功能先扩展注册表和 Runtime 组件，再允许 UI 工程使用；不得为单一客户临时将对象字节暴露给页面；
5. 同一大版本只允许新增和弃用，不允许删除或改变既有路径的类型/含义。

### 5.5 UI 的语义绑定示例

```yaml
- type: level_selector
  id: heating_leg
  bind:
    field: auxiliary.heating.leg.level
    display: confirmed_with_pending_target
  action:
    id: auxiliary.heating.leg.set_level
    value_from: control.value
  visible_if: capability.auxiliary.heating.leg
  enabled_if: availability.auxiliary.heating.leg
  range_from: ranges.auxiliary.heating.leg.level
```

这里不存在对象号、字节偏移、位域、命令字或串口帧；这些信息全部在 ChairModelProfile 的协议映射中。

---

## 6. ChairModelProfile

ChairModelProfile 是“同一套语义模型在某一椅型上如何成立”的受控定义，不属于客户视觉 UI，也不属于 `.uipkg`。它回答：该椅型具备什么、数值范围是什么、状态对象如何解析、语义动作如何编码、哪些安全规则必须拦截。

**第一版部署原则：Profile 源文件由工程师维护，编译为固定 Runtime 中的只读表。** 客户 UI 包只能声明“我要求哪个 `chair_profile_id/revision`”，不能随 SD 卡一起修改协议映射、能力边界或安全规则。若某椅型需要新 Profile，应交付经过完整验证的新 Runtime 固件，而不是让 UI 包改变控制逻辑。

```text
Profile YAML / Schema
        ↓ 构建期校验与代码生成
固定 Runtime 的 const 表
        ↓ 启动时由产品身份选择
UiModel / Protocol Adapter / Command Arbiter
        ↓
UI Bundle 仅做兼容性校验
```

### 6.1 Profile 的组成与唯一职责

```text
chair_profiles/
└── model_xxx/
    ├── identity.yaml             # profile_id、revision、产品身份匹配规则
    ├── transport.yaml            # 通信角色、地址、帧限制、协议版本
    ├── capabilities.yaml         # 静态能力、可见功能、组件集合
    ├── ranges.yaml               # 范围、步进、单位、默认值
    ├── object_catalog.yaml       # 所有启用对象的方向、长度、刷新和输出类型
    ├── state_mapping.yaml        # 对象长度约束、Decoder 与字段映射
    ├── action_mapping.yaml       # Encoder、确认谓词、仲裁键、超时
    ├── program_catalog.yaml      # 自动程序与可展示元数据
    ├── fault_catalog.yaml        # 故障标准化与严重级别
    ├── safety_rules.yaml         # 安全互锁、动作组、Release 规则
    └── freshness.yaml            # 对象/字段失效时间
```

Profile 不应出现页面坐标、颜色、图标、客户文案或 LVGL 控件类型；这些属于 UI Bundle。反过来，UI Bundle 不应出现对象 ID、字节偏移、位号或具体命令值。

### 6.2 选择与版本规则

Profile 由固定 Runtime 根据**内部 Flash 中的产品身份配置**选择；未来若主控提供稳定、可信的型号/能力握手，也可作为二次校验，但不能让 UI Bundle 决定使用哪个 Profile。

```text
产品身份配置 → 选择 profile_id + profile_revision
                     ↓
启动 Profile 自检 → 投影 capability.* → 接收/发送协议对象
                     ↓
安装 .uipkg 时检查 Header 的 profile_id/revision 范围
```

若 Runtime 选中的 Profile 与 UI Bundle 不兼容，必须拒绝加载该包并进入已确认旧包或内部恢复界面；不能为了“先显示出来”忽略 Profile 差异。

### 6.3 Object Catalog 与 Decoder：隔离对象长度、方向和字节差异

Profile Object Catalog 是 Runtime 识别协议对象的总入口。它必须覆盖本产品实际启用的 `0x0002`、`0x0012`、`0x0013`、`0x0020~0x0041`、`0x0070`、`0x0090~0x0092`、`0x00A0`、`0x0100` 和 `0x0200~0x0215`，而不是只登记 UI 当前页面马上用到的对象。

每一个对象条目至少声明：

```yaml
object_catalog:
  - object_id: 0x0214
    object_direction: rx_state       # rx_state / rx_event / tx_command / bidirectional
    accepted_value_length: { min: profile_defined, max: profile_defined }
    update_policy: periodic          # periodic / on_change / event / query_response
    codec: auxiliary_status_v10_model_xxx
    output: ui_model_patch           # ui_model_patch / external_intent /
                                    # runtime_config_patch / diagnostic_event
```

其中 `object_direction` 必须来自当前椅型的真实通信角色，不得从对象名称猜测。`0x0012`、`0x0013` 这类对象在某个产品上可以作为入站事件，在另一个产品上也可能具有不同方向；Profile 是唯一裁决处。

`0x0200~0x0215` 是主要汇总状态对象，但音频、AI、告警、机芯控制/配置等对象同样可以输出状态或配置。无论对象来源如何，Decoder 只允许输出以下四种受控结果：

```text
UiModelPatch        更新已注册语义字段；
ExternalIntent      快捷键/语音等外部语义意图，转入同一仲裁器；
RuntimeConfigPatch  仅更新 Profile 已允许的配置/能力/范围，不修改协议映射本身；
ProtocolDiagnostic  未知、长度错误、Codec 错误和原始统计。
```

`profile_defined` 不是运行时猜测：在真实椅型联调时由协议工程师填写精确长度和 Codec。收到同对象 ID 但长度不匹配的数据时，Decoder 必须拒绝，而不能按“可能兼容”读取越界字节。

Decoder 输出的是一次性 `UiModelPatch`，例如：

```text
Patch
├── field changes：路径 + 已转换的语义值 + 来源对象 + 时间戳
├── source health：对象收到时间、解析是否成功
└── optional command feedback：当前控制命令、成功/失败信息
```

只有完整 Patch 通过类型、范围和安全一致性校验后才提交 UiModel。

### 6.4 Action Encoder：隔离多类控制对象与确认规则

`0x0100` 是新的通用按摩椅控制对象，其值中包含控制命令键值及变长附带数据；但它不是唯一可承载动作的对象。按当前协议总纲，`0x0012`、`0x0013`、`0x0020`、`0x0030`、`0x0040`、`0x0070`、`0x0090` 等领域对象也必须由 Profile 判断是否用于该动作、该方向和该椅型。

页面只提交 Action ID；Profile 负责选择实际对象、命令、参数编码和反馈谓词：

```yaml
actions:
  auxiliary.heating.leg.set_level:
    kind: SET
    argument_schema:
      level: { type: uint8, range_from: ranges.auxiliary.heating.leg.level }
    preconditions:
      - capability.auxiliary.heating.leg
      - availability.auxiliary.heating.leg
    arbitration_key: auxiliary.heating.leg.level
    timeout_ms: 1500
    wire:
      object_id: profile_defined
      codec: profile_defined
      command_id: profile_defined
      arguments: { level: '$request.level' }
    confirmation:
      policy: state_match
      field: auxiliary.heating.leg.level
      equals: '$request.level'
```

具体 `object_id`、`command_id`、字节布局和应答解释都不能由 UI 框架猜测；必须由该椅型的协议维护者填写。Codec 才允许了解具体对象中的命令键值、附带数据以及应答结果所在位置；其余 Runtime 层只处理类型化 Action 和语义确认。

每个 Action 还必须声明：

```text
输入 Schema、可接受范围、步进规则
前置条件与安全动作组
仲裁键与超时
传输应答解释方式
业务确认策略及状态谓词
失败时是否允许重试
HOLD 时的配对 RELEASE 动作和最大持续时间
```

### 6.5 能力、范围、故障和安全规则

Profile 的能力不只是“页面是否显示”。应分为：

```text
capability.*    椅型静态存在的功能；启动后保持稳定；
availability.*  当前是否允许操作；受模式、通信、故障、防夹、人体检测等动态影响；
ranges.*        当前椅型允许的数值范围与步进；
fault.*         标准化故障、严重级别、是否锁存、是否禁止动作组。
```

安全规则以语义动作组描述，例如：

```yaml
safety_rules:
  - when: anti_pinching.active
    inhibit_groups: [posture_motion, leg_motion]
    on_enter: release_active_holds

  - when: fault.motion_inhibit
    inhibit_groups: [posture_motion, core_motion, airbag_motion]
    on_enter: release_active_holds
```

这些只是规则结构示例；实际条件、动作组和故障定义以真实椅型联调结论为准。关键原则是：安全规则在 CommandArbiter 执行，不能仅由页面按钮的禁用状态承担。

### 6.6 Profile 构建期验收

构建 Profile 时必须自动检查：

```text
本椅型启用的每个协议对象都已登记在 Object Catalog，且方向、长度、Codec、刷新策略和输出类型完整；
Object Catalog 的每一个输出字段、动作或事件均已在 `ui_semantic_registry_v1.yaml` 注册；
每个绑定到 UI 的语义字段都有类型和来源，或被明确标记为该椅型不支持；
任何 `customer_ui` Bundle 均不得引用 `service_only`、`factory_only` 或 `sensitive` 的字段、动作和事件；
敏感字段必须从默认日志、截图回归输入和导出诊断中剔除；
每个可写 Action 都有输入范围、Encoder、超时和确认策略，且动作参数、Profile Range 与组件类型三者一致；
每个 HOLD 都有 RELEASE；
每个危险动作都属于至少一个安全动作组；
每个对象的最小/最大长度不会与其 Codec 访问范围冲突；
Fault / Capability / Range 引用的语义路径均在公共注册表中存在；
同一 Action 的 arbitration_key 不会错误覆盖无关功能。
```

### 6.7 第一个真实 Profile 的取证门槛

创建首个 `model_xxx` Profile 前，必须先填写并评审 `docs/contracts/chair_model_profile_evidence_v1.md`。该清单要求每一个启用对象具有真实抓包、精确长度、方向、Codec、状态新鲜度和动作确认依据。

这是框架从“正确的抽象设计”进入“可控制实机”的分界线：协议总纲只能提供候选对象范围，不能替代特定椅型的实测映射。取证不足时，Profile 必须把功能标记为不支持，不能用总纲示例或其他椅型数据补猜。

---

## 7. UI DSL 与组件模型

### 7.1 页面描述的定位

UI DSL 是内部工程源，不是运行时任意脚本语言。它可采用 YAML 作为可读源格式，编译为稳定的 UI IR；设备只加载 IR，不解释 YAML，更不执行客户脚本。

页面 DSL 可以表达：

```text
页面与导航
容器和布局
组件实例
样式与资源引用
公共语义字段绑定
公共语义动作绑定
受限的显示/可用条件
有限状态切换
```

页面 DSL 不可表达：

```text
任意 C 调用
任意串口帧、对象号、字节偏移或位域
任意文件读写、网络访问、循环或脚本
自定义协议编码
绕过 CommandArbiter 的安全动作
动态创建未注册组件
```

### 7.2 DSL 绑定与动作契约

每个 `bind.field`、`action.id`、条件引用和组件属性，都必须在构建期经过公共语义注册表和组件 Schema 校验。页面对状态只有读取权，对动作只有请求权：

```text
页面 → UiActionRequest → CommandArbiter → Profile Encoder → UART
UART → Profile Decoder → UiModel → 页面刷新
```

页面不能写入 `reported_value`，也不能读取协议原始字节。带动作的标准组件自动获取字段的 `quality`、`pending`、`desired_value` 和 `request_state`，以统一方式展示“已生效 / 等待确认 / 被拒绝 / 超时”，而不是让每个页面自行拼逻辑。

条件表达式只支持受限、无副作用的操作：

```yaml
visible_if: capability.auxiliary.heating.leg
enabled_if:
  all:
    - availability.auxiliary.heating.leg
    - field_valid: auxiliary.heating.leg.level
```

允许的表达式仅包括 `all`、`any`、`not`、布尔路径、`field_valid`、枚举相等和范围比较；不得调用函数、访问原始协议值或修改任何状态。即使 DSL 写了 `enabled_if`，CommandArbiter 仍必须再次执行 Profile 的前置条件和安全规则。

页面可声明显式依赖，供打包器生成兼容性报告：

```yaml
requires:
  fields:
    - upper_core.intensity
    - availability.posture.motion
  actions:
    - upper_core.set_intensity
    - posture.backrest.move
    - posture.backrest.release
  components:
    - level_selector
    - hold_control
```

### 7.3 页面示例

```yaml
page:
  id: manual_massage
  display_profile: lcd_1024x600_landscape
  background: theme.color.background

  requires:
    fields:
      - upper_core.intensity
      - upper_core.area
      - availability.posture.motion
    actions:
      - upper_core.set_intensity
      - upper_core.set_area
      - posture.backrest.move
      - posture.backrest.release

  children:
    - type: title_bar
      title: text.manual_massage

    - type: level_selector
      id: core_intensity
      variant: dial
      bind:
        field: upper_core.intensity
        display: confirmed_with_pending_target
      action:
        id: upper_core.set_intensity
        value_from: control.value
      range_from: ranges.upper_core.intensity

    - type: body_map
      id: massage_area
      variant: portrait
      bind:
        field: upper_core.area
      action:
        id: upper_core.set_area
        value_from: control.selection

    - type: hold_control
      id: backrest_up
      icon: asset.icon.backrest_up
      enabled_if: availability.posture.motion
      hold_action:
        id: posture.backrest.move
        arguments: { direction: up }
      release_action: posture.backrest.release
```

`hold_control` 的手指抬起、触摸取消、离页和异常清理由 Runtime 自动触发 `release_action`；页面不能遗漏这条安全路径。`anti_pinching.active` 可以用于显示提示，但不能替代 Runtime 的安全拦截。

### 7.4 组件层级


```text
基础组件
├── container / row / column / grid / overlay / scroll
├── label / image / button / switch / slider / arc / list / dialog
└── page transition / timer / loading / error state

按摩椅领域组件
├── program_card
├── massage_status_panel
├── level_selector
├── body_map
├── technique_selector
├── airbag_selector
├── posture_controller
├── hold_control
├── heating_controller
├── roller_controller
├── health_result_panel
├── countdown_panel
└── fault_dialog
```

每个领域组件必须统一复用：

```text
状态订阅
动作请求
等待确认
失败回滚
禁用条件
通信异常处理
无障碍/触摸热区规则
```

每个客户可选择不同视觉 `variant`：`bar`、`dial`、`stepper`、`icons`、`card` 等。

---

## 8. 多分辨率策略

物理尺寸不是布局依据；分辨率、纵横比、像素密度和触摸热区才是。

### 8.1 Display Profile

```yaml
id: lcd_1024x600_landscape
width: 1024
height: 600
orientation: landscape
color_format: rgb565
touch_min_size: 56
```

### 8.2 复用规则

```text
页面语义：共用
组件行为：共用
主题令牌：通常共用
文案：共用
资源：允许按分辨率替换
布局：允许按 Display Profile 覆盖
```

禁止简单把 800×480 的像素坐标按比例放大到 1280×800。布局应有明确 Profile 覆盖。

```text
pages/home.ui.yaml
layouts/lcd_800x480/home.layout.yaml
layouts/lcd_1024x600/home.layout.yaml
layouts/lcd_1280x800/home.layout.yaml
```

最终 Bundle 必须带目标 `display_profile_id`，显示板拒绝加载不匹配的包。

---

## 9. 资源与字体策略

### 9.1 三段资源链

```text
设计源：PNG / SVG / TTF / OTF / 动画源文件
      ↓
PC 资源编译：缩放、格式转换、压缩、字体子集化
      ↓
UI Bundle：资源块 + 索引表
      ↓
外部 Flash：UI Slot A / UI Slot B
      ↓
Runtime：按页按需读取、有限缓存、交给 LVGL
```

### 9.2 图片

原始 PNG/JPG/SVG 不应直接作为 MCU 运行时文件。构建工具根据目标分辨率、色彩格式和透明需求，生成可由 Runtime 读取的资源块。

页面仅引用语义资源 ID：

```yaml
source: asset.body_map.normal
```

### 9.3 字体

TTF/OTF 不应整包放入设备。资源工具按：

```text
语言集合
实际页面文案
字号与字重
数字/单位专用字形
```

提取所需字符并生成字体资源。

数字大字库应独立，例如仅包含：

```text
0~9 : % ℃ min h
```

这用于倒计时、温度、档位和数值面板，避免加载完整中文字库。

### 9.4 RAM 原则

不得在启动时将所有图片和字体装入 RAM。Runtime 只缓存：

```text
当前页资源
可预测的下一页资源
有限数量的图片/字形块
```

---

## 10. UI Bundle 格式

文件扩展名：`.uipkg`

```text
+-------------------------------+
| Header                        |
+-------------------------------+
| Manifest                      |
+-------------------------------+
| Page / Layout IR              |
+-------------------------------+
| Theme / Style Tables          |
+-------------------------------+
| Binding / Action Tables       |
+-------------------------------+
| String Catalog                |
+-------------------------------+
| Asset Index                   |
+-------------------------------+
| Asset Blocks                  |
+-------------------------------+
| Integrity / Signature         |
+-------------------------------+
```

### 10.1 Header/Manifest 的职责边界

Header 用于**不解析整包即可完成的早期拒绝**；Manifest 用于人可读的名称、页面入口、语言、资源集和诊断信息。二者不得重复承担不一致的业务含义。

Header 必填项：

```text
magic
bundle_format_version
runtime_abi_version 范围
bundle_id / bundle_sequence
customer_id
chair_profile_id / revision 范围
supported_display_profile_id
required_component_set
payload_size / CRC32 / SHA-256
signature 信息
```

Manifest 必填项：

```text
客户、项目、构建版本等可读名称
页面入口与导航图
语言目录与字符串表
资源目录、资源格式和资源校验信息
Display Profile 的布局覆盖项
Bundle 构建工具版本
```

`customer_id`、`chair_profile_id`、`display_profile_id` 都是由工程仓库统一分配的稳定 `uint32` 标识；Manifest 中保留对应字符串，仅用于显示和诊断。页面 DSL 禁止直接使用这些数值。

### 10.2 兼容性与安全校验

安装器必须拒绝：

```text
目标分辨率不匹配
Runtime ABI 不匹配
椅型 Profile 不匹配或 Profile 修订版本不在允许范围
缺少所需组件
资源格式不支持
版本降级但未取得受控维护授权
Header / Payload 校验失败或签名失败
```

`.uipkg` 是**声明式数据包**，只能包含 UI IR、主题、字符串、资源及其索引；禁止携带可执行 C/C++ 代码、脚本或可动态加载的二进制模块。这样客户 UI 的变化不会扩大显示板的执行权限。

生产设备上，现场可接触的 SD 卡视为不可信介质：只接受由内置公钥验证通过的签名包。开发样机若允许未签名包，必须由独立的编译期选项显式开启，量产配置中禁止开启。

### 10.3 固定二进制 Header（Bundle Format v1）

第一版规定 Header 固定为 **256 字节**。所有整数均为**小端序**；Runtime 必须按字节解码，禁止把磁盘数据直接强制转换为 C `struct`，从而避免编译器对齐、ABI 和 LVGL 版本变化影响包格式。

```text
.uipkg
├── Header：256 B
├── Payload：Manifest、TOC、IR、样式、字符串、资源索引和资源块
└── Signature：位于文件尾部，不属于 Payload
```

| 偏移 | 长度 | 字段 | 规则 |
|---|---:|---|---|
| `0x00` | 4 | `magic` | 固定 ASCII：`UIPK` |
| `0x04` | 2 | `format_major` | 主版本不兼容时拒绝 |
| `0x06` | 2 | `format_minor` | 同主版本下按兼容规则处理 |
| `0x08` | 2 | `header_size` | v1 必须为 `256` |
| `0x0A` | 2 | `header_flags` | bit0：带签名；其余保留且必须为 0 |
| `0x0C` | 4 | `total_size` | Header + Payload + Signature 的总字节数 |
| `0x10` | 4 | `payload_offset` | v1 必须为 `256` |
| `0x14` | 4 | `payload_size` | 不包含 Header、Signature |
| `0x18` | 4 | `manifest_offset` | 相对 Bundle 起始地址 |
| `0x1C` | 4 | `manifest_size` | 必须完整落在 Payload 中 |
| `0x20` | 4 | `toc_offset` | 相对 Bundle 起始地址 |
| `0x24` | 4 | `toc_size` | 必须完整落在 Payload 中 |
| `0x28` | 4 | `runtime_abi_min` | 支持此包的最小 Runtime ABI |
| `0x2C` | 4 | `runtime_abi_max` | 支持此包的最大 Runtime ABI |
| `0x30` | 4 | `customer_id` | 稳定 ID |
| `0x34` | 4 | `chair_profile_id` | 稳定 ID |
| `0x38` | 4 | `chair_profile_revision_min` | 包允许的最小 Profile 修订版本 |
| `0x3C` | 4 | `chair_profile_revision_max` | 包允许的最大 Profile 修订版本 |
| `0x40` | 4 | `display_profile_id` | 例如 800×480、1024×600、1280×800 的逻辑 Profile |
| `0x44` | 4 | `reserved0` | 必须为 0 |
| `0x48` | 8 | `required_component_mask` | Runtime 必须具备的领域组件位图 |
| `0x50` | 8 | `bundle_sequence` | 单调递增的发布序号；不使用字符串版本号参与比较 |
| `0x58` | 16 | `bundle_uuid` | 每次构建唯一，用于追踪 |
| `0x68` | 4 | `payload_crc32` | 快速传输/读回校验 |
| `0x6C` | 4 | `header_crc32` | Header 校验，见下方规则 |
| `0x70` | 32 | `payload_sha256` | Payload 完整性校验 |
| `0x90` | 2 | `signature_algorithm` | 生产 v1 固定为 Ed25519 |
| `0x92` | 2 | `public_key_id` | 选择 Runtime 内置公钥 |
| `0x94` | 4 | `signature_offset` | 相对 Bundle 起始地址，必须位于 Payload 后 |
| `0x98` | 4 | `signature_size` | Ed25519 v1 必须为 64 |
| `0x9C` | 100 | `reserved1` | 必须为 0，供格式演进 |

校验规则：

```text
1. header_crc32 = CRC32(Header[0x00..0xFF]，其中 0x6C..0x6F 计算时置 0)；
2. payload_crc32 和 payload_sha256 均覆盖 [payload_offset, payload_offset + payload_size)；
3. 签名输入 = 完整 256 B Header + payload_sha256；签名内容本身不参与签名；
4. 所有 offset + size 必须无整数溢出、位于 total_size 内，且 Manifest、TOC 必须位于 Payload 内；
5. total_size 必须小于等于当前 Slot 的 `UI_BUNDLE_MAX`，而非仅小于物理 Slot 大小。
```

### 10.4 安装前的验证顺序

验证必须以流式读取实现，禁止因大包一次性申请整包 RAM：

```text
1. Header magic、长度、边界、Header CRC；
2. Runtime ABI、客户、椅型 Profile、Display Profile、组件能力和发布序号；
3. 流式计算 Payload CRC32 / SHA-256；
4. 使用内置公钥验证 Ed25519 签名；
5. 解析 Manifest 和 TOC，检查内部 offset、资源格式、资源 ID 唯一性；
6. 编译期已经完成的字体、绑定、动作、布局规则，在打包器侧再次留存校验报告。
```

---

## 11. Flash 分区与 SD 安装

### 11.1 外部 Flash 选型原则：成本、可替代性优先

UI 资源存储优先选择 **3.3 V、Quad-SPI（x4）Serial NOR Flash**。第一版不以 Octal NOR 的高带宽为前提：图片、字体和页面描述可按需从 x4 NOR 读取，成本、封装、驱动成熟度和多厂替代优先于峰值读速。

硬件和软件必须同时满足以下要求：

```text
1. 接口基线：SPI / Dual-SPI / Quad-SPI，3.3 V；
2. 兼容性基线：JEDEC ID + SFDP 识别，不能把某一家厂商的 QE 位、4 字节地址模式、Reset、擦除命令写死；
3. 容量基线：UI Flash 容量 >= 2 × 最大 UI Bundle 对齐后大小 + Metadata + 预留；
4. 封装基线：在 PCB 上使用可获得至少两家供应商支持的标准封装与引脚定义；
5. 物料策略：建立 AVL（Approved Vendor List），量产前对每个候选料做读写、擦除、掉电、A/B 安装和低温/高温测试；
6. 驱动策略：优先走 SFDP 通用路径；无法从 SFDP 得到的差异进入受控 quirk 表，禁止散落在业务代码；
7. 擦除能力：候选料必须支持不大于 64 KiB 的擦除粒度，且 Metadata 分区边界与其擦除块对齐。
```

容量不得凭经验固定。以 `MaxBundle` 表示该产品系列中最大的实际 UI 包，最小容量按下式计算：

```text
RequiredUiFlash = 2 × AlignErase(MaxBundle) + Metadata + UpgradeReserve
```

当前硬件基线为 **64 MiB（512 Mbit，`0x04000000` 字节）QSPI NOR Flash**。BOM 中应同时写明 `512 Mbit / 64 MiB`，避免“64 MB”在采购中产生十进制/二进制容量歧义。

```text
第一版默认：64 MiB QSPI NOR Flash；
后续降容：仅在实际项目的 MaxBundle 资源预算、A/B 双槽容量和供货成本均满足时，才允许降为 32 MiB；
后续扩容：若目标客户资源预算超过 64 MiB 的双槽可用空间，可升至更大容量；
不建议：为追求“看起来便宜”直接采用 8 MiB 或 16 MiB，再在后期取消 A/B 回滚或压缩客户资源。
```

容量不能由 UI Runtime 写死。Flash 驱动、分区计算和 `.uipkg` 安装器必须从实际 Flash 容量与擦除粒度生成 Slot A/B 边界。更换为更大容量不应修改业务代码；更换为更小容量必须重新执行资源预算、A/B 安装及回滚验证。

### 11.2 64 MiB 第一版固定逻辑分区

下表是第一版的**逻辑地址契约**。地址单位为字节，且均以 `64 KiB` 对齐；未来更大容量时，Metadata 仍放在 Flash 尾部，新增空间优先按相同算法扩展两个 Slot，而不改变包格式。

| 分区 | 起始地址 | 长度 | 结束地址（含） | 用途 |
|---|---:|---:|---:|---|
| `UI_SLOT_A` | `0x00000000` | `0x01FE0000`（31.875 MiB） | `0x01FDFFFF` | 已确认包或待试运行包 |
| `UI_SLOT_B` | `0x01FE0000` | `0x01FE0000`（31.875 MiB） | `0x03FBFFFF` | 与 A 对等，永不覆盖当前已确认包 |
| `META_JOURNAL_0` | `0x03FC0000` | `0x00020000`（128 KiB） | `0x03FDFFFF` | 追加式 Metadata 日志区 0 |
| `META_JOURNAL_1` | `0x03FE0000` | `0x00020000`（128 KiB） | `0x03FFFFFF` | 追加式 Metadata 日志区 1 |

每个 Slot 的物理容量为 31.875 MiB，但第一版将交付约束固定为：

```text
UI_BUNDLE_MAX = 0x01E00000 = 30 MiB
```

也就是说，每个 Slot 保留 1.875 MiB 的尾部余量，用于资源增长、擦除对齐和格式演进；打包器和安装器都必须以 `UI_BUNDLE_MAX` 拒绝超限包。不得因为 Slot 物理上还能写入而绕过该限制。

内部 Flash 不存放客户 UI 包，只存放：

```text
Boot / 固定 Runtime 应用 / 公钥与兼容配置 / 最小恢复界面
```

当两个 UI Slot 均不可用时，Runtime 必须启动内部 Flash 的最小恢复界面；恢复界面只提供版本、错误码和 SD 卡重新安装入口，不能依赖外部 UI 资源。

### 11.3 双 Metadata Journal 与原子提交

Metadata 不采用“原地改一个结构体”的方式，因为 NOR Flash 只能从 1 写为 0，且掉电可能发生在任意写入中。`META_JOURNAL_0/1` 都是追加式日志；启动时扫描两区，选择**提交有效且 `record_sequence` 最大**的一条记录作为当前状态。

v1 的 Metadata Record 固定为 192 B：

| 偏移 | 长度 | 字段 | 说明 |
|---|---:|---|---|
| `0x00` | 4 | `magic` | ASCII：`UIMD` |
| `0x04` | 2 | `metadata_format_version` | v1 为 1 |
| `0x06` | 2 | `record_size` | v1 为 192 |
| `0x08` | 8 | `record_sequence` | 全局单调递增 |
| `0x10` | 4 | `flash_layout_id` | 对应当前分区算法版本 |
| `0x14` | 4 | `flash_capacity_bytes` | 本次运行识别到的实际容量 |
| `0x18` | 1 | `state` | `EMPTY` / `STABLE` / `TRIAL` |
| `0x19` | 1 | `confirmed_slot` | `A` / `B` / `NONE` |
| `0x1A` | 1 | `candidate_slot` | `A` / `B` / `NONE` |
| `0x1B` | 1 | `trial_boot_count` | 启动候选包前递增 |
| `0x1C` | 4 | `last_error` | 最近一次安装或试运行错误码 |
| `0x20` | 16 | `confirmed_bundle_uuid` | 已确认包身份 |
| `0x30` | 8 | `confirmed_bundle_sequence` | 已确认包发布序号 |
| `0x38` | 32 | `confirmed_payload_sha256` | 已确认包 Payload 摘要 |
| `0x58` | 16 | `candidate_bundle_uuid` | 待试运行包身份；无候选时置 0 |
| `0x68` | 8 | `candidate_bundle_sequence` | 待试运行包发布序号 |
| `0x70` | 32 | `candidate_payload_sha256` | 待试运行包 Payload 摘要 |
| `0x90` | 8 | `written_at` | 仅用于诊断，不参与版本比较 |
| `0x98` | 4 | `record_crc32` | 覆盖 `0x00..0x97` |
| `0x9C` | 4 | `commit_marker` | 固定 ASCII：`CMIT`，必须最后写入 |
| `0xA0` | 32 | `reserved` | 写入 0，供后续扩展 |

一条记录的写入顺序必须是：

```text
1. 写入 0x00..0x9B 与保留字段；
2. 回读并校验 record_crc32；
3. 最后单独写入 0x9C..0x9F 的 CMIT；
4. 再次读取，确认 magic、CRC 和 CMIT 全部正确。
```

掉电时若 `CMIT` 未出现，或 CRC 不正确，该记录一律视为无效。每次状态变化只追加一条新记录，绝不改写历史记录。

Journal 轮换规则：

```text
两个 Journal 交替追加，保证任一 Journal 损坏时仍有上一份已提交状态；
当一个 Journal 即将写满时，先在另一个 Journal 追加当前最新状态并验证；
确认另一个 Journal 已有有效新记录后，才擦除写满的 Journal；
禁止先擦除唯一包含有效状态的 Journal。
```

### 11.4 SD 卡安装状态机

第一版只扫描固定路径：

```text
SD:/HMI/update.uipkg
```

这样量产、售后和客户项目只有一个交付入口，避免因扫描多个文件而误装旧包或错误包。安装器使用固定大小缓冲区流式处理，禁止把 `.uipkg` 整体加载进 RAM。

```text
IDLE
  ↓ 发现 update.uipkg
CHECK_HEADER
  ↓ Header 边界、CRC、大小
CHECK_COMPATIBILITY
  ↓ ABI / 客户 / 椅型 / Display Profile / 组件 / 版本策略
VERIFY_SOURCE
  ↓ 流式 CRC32 + SHA-256 + Ed25519
ERASE_INACTIVE_SLOT
  ↓ 仅擦除未被 confirmed_slot 使用的 Slot
WRITE_INACTIVE_SLOT
  ↓ 分块写入；记录写入进度仅供诊断，不改变启动槽
READBACK_VERIFY
  ↓ 从 QSPI Flash 再次流式计算 CRC32 + SHA-256
COMMIT_TRIAL_METADATA
  ↓ 追加一条 state=TRIAL 的 Metadata Record
CONTROLLED_REBOOT
  ↓ 下次启动进入候选 Slot 的试运行
```

每一步的失败处理：

```text
Header / 兼容性 / 签名失败：不擦除 Slot，不修改 Metadata；
擦除 / 写入 / QSPI 回读失败：候选 Slot 视为无效，不修改 confirmed_slot；
Metadata 提交失败：候选 Slot 可以保留，但不得启动；旧 confirmed_slot 继续运行；
受控重启前掉电：因没有有效 TRIAL Metadata，旧 confirmed_slot 继续运行。
```

`inactive_slot` 的选择规则：已确认槽为 A 则写 B，已确认槽为 B 则写 A；首次出厂、没有已确认槽时写 A。存在未确认的 TRIAL 时，不允许再次安装另一个包，必须先完成确认或回退，避免状态含义混乱。

### 11.5 Trial 启动、确认与自动回滚

Runtime 固定在内部 Flash；它在初始化 LVGL 前选择外部 UI Slot，而不是让外部 Bundle 成为可执行固件。

```text
启动读取最新 Metadata
  ├── state=STABLE：流式校验 confirmed_slot 的 Header、Payload SHA-256 与签名，加载 confirmed_slot
  ├── state=TRIAL 且 trial_boot_count=0：
  │     先追加 trial_boot_count=1 的 TRIAL Record，再流式校验并加载 candidate_slot
  ├── state=TRIAL 且 trial_boot_count>=1：
  │     追加 STABLE Record，清空 candidate，last_error=TRIAL_NOT_CONFIRMED，加载 confirmed_slot
  └── 无有效 confirmed_slot：进入内部恢复界面
```

为防止外部 Flash 在安装完成后发生静默损坏，**每次启动选择任一外部 Slot 前**都必须重新流式计算 Payload SHA-256 并验证签名；校验失败时不得加载该 Slot。该校验会增加启动时间，但它是资源包可恢复性的必要代价，不能只依赖安装时的一次校验。

候选包启动后，不应刚显示第一帧就被确认。只有同时满足以下条件，Runtime 才调用 `ui_boot_confirm()`，追加一条 `STABLE` Metadata Record，将 `candidate_*` 原子转为 `confirmed_*`：

```text
1. Bundle Header、签名、Manifest、首页 IR 和关键资源均已通过校验；
2. 首页面完成一次稳定绘制；
3. LVGL 主循环和看门狗已持续稳定运行至少 10 秒；
4. Runtime 未出现资源加载、IR 解析或关键组件创建失败。
```

UART 未收到主控回复**不是**试运行失败条件：主控板离线、椅子未上电或通信暂时异常时，显示板仍必须保留可诊断 UI，不能因此把一个视觉正确的 UI 包回滚。

候选包在确认前发生复位、看门狗复位、解析失败或关键资源失败时，下一次启动自动回到已确认 Slot；若不存在已确认 Slot，则进入内部恢复界面。所有回退原因写入 `last_error`，供维护页和串口诊断读取。

### 11.6 SD 卡无需强制拔出

Metadata 中的 `confirmed_bundle_uuid`、`confirmed_bundle_sequence` 和 `confirmed_payload_sha256` 是当前已确认包的唯一身份。若下次启动发现 SD 卡中的 `update.uipkg` 与其完全一致：

```text
跳过安装；
直接加载当前 UI；
维护页提示“SD 卡中的包已安装”。
```

只有包身份或 Payload 摘要变化，且完整兼容性/签名校验通过时，才进入安装状态机。SD 卡可以保留在设备内；对量产治具而言，安装完成后是否拔卡仅是工艺要求，不是系统正确性的前提。

---

## 12. LVGL 版本演进策略

```text
customer UI DSL / UI IR
        ↓ 不直接依赖
ui_runtime
        ↓
ui_lvgl_adapter
        ↓
LVGL 9.x / 后续 LVGL 版本
```

只有 `ui_lvgl_adapter` 和少量基础组件直接调用 LVGL API。升级 LVGL 时：

1. 先更新 Adapter 与组件测试；
2. 保持 UI IR ABI 不变，或通过 Bundle ABI 升级工具迁移；
3. 对每个 Display Profile 做截图回归；
4. 通过后才升级 Runtime ABI。

客户页面不应因 LVGL API 变化而需要重写。

---

## 13. 质量与验收

### 13.1 编译期校验

```text
资源 ID 是否存在
字体是否覆盖所有文案字符
绑定字段是否在语义模型中存在
动作是否在 Profile 中允许
组件属性是否符合 schema
布局是否越出屏幕安全区
Display Profile 是否匹配
Bundle 大小是否超过 Slot 容量
```

### 13.2 运行时诊断

```text
UART 收发计数、校验失败、转义失败
每类状态对象最后更新时间
命令队列、等待确认、超时、拒绝原因
UI Bundle 版本、槽位、校验状态
资源加载失败与缓存命中率
当前页面、页面栈、内存水位
```

### 13.3 回归测试

```text
PC 模拟器页面截图对比
多分辨率布局测试
Bundle 安装中断测试
A/B 回滚测试
通信帧异常测试
状态乱序/缺失/延迟测试
长按动作释放与通信超时停止测试
故障和防夹状态覆盖测试
```

---

## 14. 实施顺序

### 阶段 0：先冻结契约

1. 定义语义状态、语义动作、故障分类；
2. 建立第一个真实椅型 `ChairModelProfile`；
3. 明确显示板实际存储和 RAM，计算 Bundle 上限；
4. 确认当前产品使用的帧协议版本、地址、轮询/对等模式。

### 阶段 1：Runtime 最小闭环

1. HPM6750 显示、触摸、SD、外部 Flash、LVGL 9 Port；
2. UART 协议解码与 `UiModel`；
3. 命令仲裁与基本确认；
4. 固定恢复界面；
5. Bundle Header/Manifest 校验与单页加载。

### 阶段 2：可交付的 UI 包

1. `.uipkg` 打包器；
2. 图片、字体转换；
3. A/B Slot 安装和回滚；
4. 页面、主题、文本、资源的运行时加载；
5. 基础组件与首批按摩椅领域组件。

### 阶段 3：低代码开发体验

1. 页面 DSL；
2. Layout/Profile 覆盖；
3. PC 预览器；
4. 截图回归；
5. 组件开发模板与客户 UI 工程模板。

### 阶段 4：扩展能力

1. 新组件 Visual Variant；
2. 多语言；
3. 新椅型 Profile；
4. 正式定义事务号后的并发命令；
5. 必要时增加 USB/Wi-Fi 等 Bundle 交付渠道，但 Bundle 格式和安装状态机保持不变。

---

## 15. 当前待确认的硬件数据

以下数据不影响架构，但决定分区大小、资源格式和缓存预算：

```text
外部 Flash 类型、容量、擦写块大小；
是否有 SDRAM/DDR 及容量；
显示接口和 Framebuffer 方案；
现有 Boot、应用、字体、图片已占用的分区；
SD 卡接口是否仅升级使用；
每种屏幕实际色彩格式和触摸控制器。
```

在上述数据确认前，不填写具体字节数分区表；不得凭经验硬编码 Slot 大小。
