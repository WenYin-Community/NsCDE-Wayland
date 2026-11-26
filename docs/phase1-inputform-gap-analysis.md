# Phase 1 gate 第一步：InputForm 真实脚本兼容差距分析

- **日期**：2026-11-26
- **状态**：差距定位完成（实测取证）
- **目标脚本**：`vendor/nscde/lib/scripts/InputForm`（GPLv3，NsCDE 原样）
- **被测前端**：`compat/libfvwmscript/fvwmscript-wl`（P1-9 状态）
- **宿主**：`compat/compatd` + headless labwc 0.20.2

---

## 1. 实测结果

启动方式（arg 顺序：TaskText / DefaultText / WindowTitle / OpMode /
OkAction / CancelAction）：

```sh
compatd --vendor vendor --module .../fvwmscript-wl \
        --script vendor/nscde/lib/scripts/InputForm \
        --args "Prompt Seed InputDemo stdalone Nop Nop"
```

日志要点：

```
dump: title='' size=320x124 colorset=22 gettext=1 init_lines=34 unknown_lines=2
init: ChangeTitle 1 = 'Prompt'
init: ChangeTitle 2 = 'Seed'
init: unhandled instruction: ChangeValue 2 228
init: ChangeWindowTitle = 'InputDemo'
init: Set $BtnFont = 'xft:DejaVu Serif,…:size=10'
Do -> Schedule 50 SendToModule InputForm SendString 10 1 workaround   ×3
after-init widget 1 title='Prompt' pos=72,6 size=1x1
after-init widget 2 title='Seed'   pos=74,32 size=230x20   ← TextField 不可见
after-init widget 10 hidden=0 title='XXXXXXXX…' size=232x35 ← Hidden 未识别
```

截图（grim）：窗口内出现一个覆盖全体的 `XXXX…` 按钮（Widget 10），
无输入框、无提示行正确尺寸；仅 OK/Dismiss、分隔线、Question 图标正常。

**结论**：InputForm 能加载、Init 大部分执行、按键绑定注册，但
**TextField 控件与配套语义完全缺失**，且 `Hidden` 标志/每控件 Colorset/
`WindowLocaleTitle` 未解析，`ChangeValue`/`GetTitle`/`SendToScript` 未实现，
`Schedule` 定时命令在 compatd 中只记录不执行。

---

## 2. 脚本结构清单（按行号）

### 2.1 头部（7-10 行）

| 语法 | 行 | 现状 |
|---|---|---|
| `UseGettext {…}` | 7 | ✅ |
| **`WindowLocaleTitle {User Input Required}`** | 8 | ❌ 未解析（窗口标题为空） |
| `WindowSize 320 124` | 9 | ✅ |
| `Colorset 22` | 10 | ✅ |

### 2.2 Init 块（12-77 行）

| 语法 | 行 | 现状 |
|---|---|---|
| `Set $var = (GetScriptArgument N)` | 14、24、31、38-42 | ✅（P1-2） |
| `If/Then/Else` + `ChangeTitle`/`ChangeLocaleTitle` | 15-35 | ✅（P1-2） |
| **`ChangeValue 2 228`** | 28 | ❌ 未实现（TextField 默认值/光标） |
| `(GetOutput {getfont …} 1 -1)` | 44 | ✅（P1-2，ksh93 工具可用） |
| `ChangeFont` ×4 | 45-48 | ✅（P1-6 字体映射） |
| `WarpPointer 2` | 50 | ⚠️ no-op（Wayland 无全局 warp，已记录） |
| `Key Escape/Return` | 51-52 | ✅（P1-9） |
| `Do {Schedule N SendToModule InputForm SendString 10 1 workaround}` ×3 | 74-76 | ⚠️ Do 已回发 compatd；**Schedule 只记录未执行**；SendToModule 别名不匹配（compatd 以完整脚本路径作 alias，目标 `InputForm` 不命中） |

### 2.3 控件块（79-227 行）

| 控件 | 类型 | 关键属性 | 现状 |
|---|---|---|---|
| Widget 1 | `ItemDraw` | **`Size 0 0`**、`LocaleTitle {Enter Required Parameter:}`、Font 15px | ⚠️ 解析出 1x1 且不增高——fvwm3 在控件初始化时用 **LocaleTitle 生效后的文本** 自动增高（`BuildGUI` 先于 `ExecBloc(initbloc)`），我们只用 `title`（空） |
| Widget 2 | **`TextField`** | `Size 230 20`、**`Colorset 20`**、Title {} | ❌ 类型已识别但**无渲染/编辑/取值**；每控件 `Colorset` 属性未解析 |
| Widget 3 | `ItemDraw` | Icon `NsCDE/Question.xpm` | ✅（P1-8） |
| Widget 4 | `PushButton` | `LocaleTitle {OK}` | ✅（P1-6 视觉） |
| Widget 5 | `PushButton` | `LocaleTitle {Dismiss}` | ✅ |
| Widget 6 | `Rectangle` | Size 312 0 | ✅（1px 分隔线） |
| **Widget 10** | `PushButton` | **`Flags … Hidden`**、Title 大串 X | ❌ **`Hidden` 未识别**→ 错误绘制并覆盖界面；`ChangeColorset` 未实现（工作区 bug 规避逻辑） |

### 2.4 事件块（87-227 行）

| 语法 | 行 | 现状 |
|---|---|---|
| `SingleClic` → `SendSignal N 1` | 139-140、173-174 | ✅（P1-9） |
| case `1`：`If $OpMode == {stdalone}` | 144、178 | ✅ |
| `Do {InfoStoreAdd inputform.text "} (GetTitle 2) {"}` | 146 | ⚠️ 拼接机制就绪，**`GetTitle` 函数缺失**（返回空） |
| `Do {Schedule 1250 } $OkAction` / `Do {Schedule 3000 InfoStoreRemove …}` | 147-148 | ⚠️ Schedule 未执行（见上） |
| **`SendToScript (GetScriptFather) (GetTitle 2)`** | 152、184 | ❌ 父子脚本 IPC 完全缺失（Phase 3 范围；standalone 模式不走此分支） |
| case `2`：`Quit` | 159、190 | ✅（P1-9） |
| `If (LastString) == {workaround}` → `ChangeColorset 10 20`/`ChangeColorset 2 20` | 221-224 | ❌ `LastString` 函数已有（P1-9），**`ChangeColorset` 未实现**；且入站 `M_STRING` 未解析 |

---

## 3. 差距矩阵（按实现优先级）

| # | 差距 | 影响 | 级别 |
|---|---|---|---|
| IN-1 | `WindowLocaleTitle` 解析（窗口标题，gettext） | 标题栏为空 | 🟡 中 |
| IN-2 | `Hidden` 标志解析 → `hidden=1` | Widget 10 覆盖界面（视觉污染） | 🔴 高 |
| IN-3 | 每控件 `Colorset N` 属性 | TextField 配色错误 | 🟡 中 |
| IN-4 | 自动增高用 LocaleTitle 生效后文本（fvwm3 BuildGUI 顺序） | Widget 1 尺寸 1x1 | 🟡 中 |
| IN-5 | **TextField 控件**：下沉输入框渲染、文本/光标、点击聚焦、键盘输入、`Value` 语义 | 核心输入能力缺失 | 🔴 高 |
| IN-6 | `ChangeValue <widget> <n>` 指令（TextField 初值/光标） | Init 报未处理 | 🔴 高 |
| IN-7 | **`GetTitle`/`GetValue` 函数**（控件文本/数值读取） | OK 动作文本为空 | 🔴 高 |
| IN-8 | `ChangeColorset` 指令 | 工作区规避逻辑失效（仅影响 TextField 前景色） | 🟢 低 |
| IN-9 | `Schedule` 在 compatd 真正执行（当前只记录） | workaround/延迟动作不生效 | 🟡 中 |
| IN-10 | compatd 模块 alias = 脚本基名（`InputForm`），而非完整路径；入站 `M_STRING` 解析为 `widget signal LastString` 分发 | SendToModule 目标不命中 | 🟡 中 |
| IN-11 | `SendToScript`/`ReceivFromScript`/`LaunchScript` 父子脚本 IPC | 非 standalone 模式不可用（Phase 3） | 🟡 中（后置） |
| IN-12 | `GetLastString()` 已有（P1-9），`LastString` 在表达式中的引用（`(LastString)`）语法 | Widget 10 的 workaround 分支 | 🟢 低 |

---

## 4. fvwm3 语义确认（实现依据）

1. **初始化顺序**：`ReadConfig`（解析）→ `BuildGUI`（创建窗口与每个控件，
   调用 `Init*` 定尺寸/自动增高）→ `ExecBloc(scriptprop->initbloc)`
   （执行 `Init` 块）→ `SendFinishedStartupNotification` → `MainLoop`
   （`FvwmScript.c:1471-1477`、`688`）。因此自动增高看到的是
   `LocaleTitle` 已生效的控件标题。
2. **Hidden 标志**：`Flags` 解析含 `HIDDEN`（`script.y` 属性表），
   控件创建后不 `XMapWindow`。
3. **TextField 语义**（`Widgets/TextField.c`）：输入框（下沉 2px 边框）、
   文本光标、点击聚焦、键盘编辑（左右/Home/End/退格/删除、剪贴板）、
   `Value` = 光标位置、`GetTitle` 返回内容、`ChangeValue` 设置光标位置；
   事件 `SingleClic` 用于聚焦/定位。
4. **SendString/M_STRING**：FVWM 把 `SendToModule <alias> SendString <wid> <sig> <text>`
   转成 `M_STRING`，FvwmScript 用 `SendMsgAndString(action,"SendString")`
   解析前两个整数并调用 `SendMsg(目标控件, sig)`，剩余文本进入 `LastString`
   （`FvwmScript.c` 中 `SendMsgAndString`）。
5. **ChangeColorset**：修改控件配色并触发重绘（工作区规避依赖此行为）。

---

## 5. 实现清单（对应差距编号）

| # | 工作项 | 验收点 |
|---|---|---|
| P1-10 | IN-1/IN-2/IN-3/IN-4：头部与属性补齐（WindowLocaleTitle、Hidden、每控件 Colorset、autosize 用 LocaleTitle） | InputForm 不再出现 XXX 覆盖；Widget 1 宽度按提示文本增高 |
| P1-11 | IN-5/IN-6/IN-7：TextField 控件 + ChangeValue + GetTitle/GetValue | 输入框可见，显示 "Seed"；点击可聚焦；键盘输入生效；`GetTitle 2` 返回输入内容 |
| P1-12 | IN-9/IN-10：compatd 真正执行 Schedule；alias 用脚本基名；入站 M_STRING 解析并分发 | 3 条 workaround 定时消息被正确投递并触发 `ChangeColorset` 分支（IN-8） |
| P1-13 | IN-8：ChangeColorset 指令 | workaround 分支执行无报错 |
| P1-14 | IN-11：SendToScript/ReceivFromScript（父子脚本 IPC，Phase 3 前置评估） | 非 standalone 模式可回传输入 |

## 6. Phase 1 gate：InputForm 验收标准

```sh
compatd --script vendor/nscde/lib/scripts/InputForm \
        --args "Prompt Seed InputDemo stdalone Nop Nop"
```

期望：

1. 窗口标题 `InputDemo`（ChangeWindowTitle）且无 XXX 覆盖；
2. 提示行 `Prompt`、输入框（默认 `Seed`）、Question 图标、OK/Dismiss、分隔线；
3. 点击输入框聚焦，键盘编辑文本；
4. 点击 OK → `InfoStoreAdd inputform.text "<输入内容>"` + `Schedule 1250 Nop`
   （compatd 日志可见）；Dismiss → `Nop`；
5. 三条 workaround `SendString 10 1 workaround` 被投递且 `ChangeColorset` 执行
   （无未处理指令告警）。

达成后 Phase 1 尚余 ExecDialog，随后进入 Phase 2（真正移植 script.y 解析器
与全控件）。

## 7. P1-10 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **WindowLocaleTitle**：头部解析直接写入窗口标题（fvwm3 `script.y:417`
  语义为 `titlewin = FGettext(...)`）；
- **Hidden 标志**：`Flags` 解析支持 `Hidden` → `hidden=1`，渲染跳过；
- **每控件 Colorset**：`Widget` 属性段解析 `Colorset N`，渲染按控件取色
  （`widget_colorset()`：控件 colorset → 窗口 colorset 兜底）；
- **LocaleTitle 参与自动增高**：`apply_widget_autosize()` 使用
  locale-effective 标题（fvwm3 解析期 LocaleTitle 覆盖 title，
  `script.y:541`）；
- dump 增加 `colorset=` 字段便于验收。

**实测证据**（InputForm，args `Prompt Seed`，无 WindowTitle 参数）：

```
dump: title='User Input Required'            ← WindowLocaleTitle
after-init widget 1 hidden=0 title='Prompt' pos=72,6 size=182x25
                                             ← 原 1x1，按提示文本增高
after-init widget 2 hidden=0 ... colorset=20 ← 每控件 Colorset
after-init widget 10 hidden=1 ...            ← Hidden 生效
```

- 截图确认：XXX 覆盖消失，提示行、Question 图标、OK/Dismiss、分隔线正常；
- 七项验收全绿（新增 `p1-10-attrs.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`。

**更新后的剩余**：P1-11（TextField 控件 + ChangeValue + GetTitle/GetValue）、
P1-12/P1-13（Schedule 真正执行、alias/M_STRING 入站、ChangeColorset）、
P1-14（SendToScript，Phase 3 前置），以及 ExecDialog。

## 8. P1-11 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **TextField 控件**：
  - 渲染：下沉输入框（上/左 shadow、下/右 hilite，2px）、内部背景、
    文本裁剪绘制、聚焦时 1px 光标（位置由前缀文本宽度计算）；
  - 自动增高：`h = font_h + 10`、`w >= text_w + 40`（fvwm3 TextField.c
    初始化规则）；
  - 交互：点击聚焦并按点击 x 计算光标字节位置；键盘编辑
    （字符输入/Backspace/Delete/Left/Right/Home/End，UTF-8 边界安全）；
    脚本 `Key` 绑定优先于控件编辑（fvwm3 CheckBinding 语义）；
- **ChangeValue**：设置 TextField 光标位置（越界钳制到文本长度，
  InputForm 的 228 → 4）；
- **GetTitle / GetValue**：控件文本 / 光标位置读取；
- **测试钩子**：`NSCDE_POC_AUTOFOCUS` + `NSCDE_POC_AUTOTEXT`
  （启动后聚焦并注入文本，走同一编辑路径）；
- **compatd**：`InfoStoreAdd` 值裁剪双引号（InputForm 生成的命令带引号）。

**实测证据**（InputForm，args `Prompt Seed InputDemo stdalone Nop Nop`）：

```
ChangeValue 2 = 4
after-init widget 2 ... size=230x33 ... colorset=20 value=4
截图：下沉输入框（colorset 20 背景）+ 白色 Seed（bg=6336 / light=622 像素）
autotext: widget 2 title='SeedTyped' value=9
Do -> InfoStoreAdd inputform.text "SeedTyped"
compatd: InfoStoreAdd inputform.text=SeedTyped
no modules left, exiting            ← OK 分支最终 Quit
合成脚本：InfoStoreAdd p1_11.value=2 / p1_11.title=abc   ← GetValue/GetTitle
```

- 八项验收全绿（新增 `p1-11-textfield.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`、`p1-11`。

**剩余**：P1-12/P1-13（Schedule 真正执行、模块 alias=脚本基名、入站
M_STRING 解析、ChangeColorset）、P1-14（SendToScript，Phase 3 前置）、
ExecDialog。

## 9. P1-12/P1-13 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **compatd Schedule 真正执行**：到期定时器命令走完整命令解释器
  （不再只记录），支持 `Schedule <ms> <fvwm 命令>` 任意组合；
- **模块 alias = 脚本基名**：`spawn_module` 取路径 basename
  （`InputForm`），`SendToModule InputForm …` 与
  `NSCDE-Subpanel*` 等按名路由恢复；
- **入站 M_STRING 解析**（模块侧，fvwm3 `SendMsgAndString` 语义）：
  文本 `SendString <widget> <signal> <rest>` → 设置 `LastString` →
  投递信号到目标控件 → 重绘；
- **ChangeColorset**：`ChangeColorset <widget> <n>` 修改控件配色并重绘；
  `widget 0` 等价主配色切换（`ChangeMainColorset`）；
- **`LastString` 函数**（fvwm3 原名；兼容 `GetLastString`）。

**实测证据**（InputForm 三条 workaround 定时消息）：

```
compatd: spawned module 'InputForm'
compatd: timer due: SendToModule InputForm SendString 10 1 workaround   ×3
compatd: SendToModule -> InputForm: SendString 10 1 workaround          ×3
fvwmscript-wl: SendString widget 10 signal 1 last='workaround'
fvwmscript-wl: dispatch widget 10 signal 1 (7 line(s))
fvwmscript-wl: ChangeColorset 10 = 20
fvwmscript-wl: ChangeColorset 2 = 20
```

独立用例：`Schedule 120 InfoStoreAdd p1_12.value 7` → compatd
`InfoStoreAdd p1_12.value=7`。

- 九项验收全绿（新增 `p1-12-schedule.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`、`p1-11`、`p1-12/p1-13`。

**InputForm standalone 链路现已完整**：渲染（提示/输入框/图标/按钮）→
Init（变量/If/字体/按键）→ 编辑与取回（GetTitle）→ OK/Dismiss 动作
（InfoStoreAdd + Schedule）→ TextField 配色 workaround。剩余仅 P1-14
（SendToScript 父子模式，Phase 3 前置）与 ExecDialog。

## 10. InputForm 综合验收 gate（2026-11-26，✅ 通过）

`compat/test/inputform-gate.sh` 合并五段验证（`make test-compat` 内自动运行）：

| 段 | 验证内容 | 结果 |
|---|---|---|
| 1 | 渲染：窗口定位 + TextField 区域像素（colorset 20 背景 6336px、文本 622px）、`unknown_lines=0` | ✅ |
| 2 | ChangeValue 228→4（TextField value 语义） | ✅ |
| 3 | workaround 链路：Schedule → SendToModule InputForm → M_STRING `SendString 10 1 workaround` → `ChangeColorset 10/2 = 20` | ✅ |
| 4 | 编辑 + OK：键入 `Typed` → `SeedTyped` → GetTitle → `InfoStoreAdd inputform.text=SeedTyped` → case 2 Quit → 模块退出 | ✅ |
| 5 | Dismiss：`Do $CancelAction`（Nop）→ `SendSignal 5 2` → case 2 Quit → 模块退出 | ✅ |

`RESULT: InputForm gate passed (render, TextField, OK/Dismiss, workaround chain)`；
全量回归十项全绿。

**Phase 1 剩余**：ExecDialog（加载与差距评估）、P1-14（SendToScript 父子
IPC，Phase 3 前置）。
