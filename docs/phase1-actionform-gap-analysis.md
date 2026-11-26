# Phase 1 第 1 步：ActionForm 真实脚本兼容差距分析

- **日期**：2026-11-26
- **状态**：完成（解析/控件差距已定位并实测取证）
- **目标脚本**：`vendor/nscde/lib/scripts/ActionForm`（GPLv3，NsCDE 原样）
- **被测前端**：`compat/libfvwmscript/fvwmscript-wl`（Phase 0 语言子集 PoC）
- **宿主**：`compat/compatd` + headless labwc 0.20.2（`WLR_BACKENDS=headless`）

---

## 1. 实测结果

启动方式：

```sh
compatd --vendor vendor \
        --module compat/build/libfvwmscript/fvwmscript-wl \
        --script vendor/nscde/lib/scripts/ActionForm
```

模块日志：

```
fvwmscript-wl: script 'Question': 400x134, 6 button(s), 1 command(s)
compatd: SET_MASK ×2 / requests config ('*FvwmScript') / finished startup
```

截图（grim，窗口存活期）：

```
size 1280x720, unique colors: 4
黑底 + (73,146,167) / (173,206,215) / (36,73,83)
```

**解读**：

1. **加载不崩溃、握手与窗口创建成功**：脚本被当作文本读入，WindowTitle/WindowSize/Colorset
   生效（400×134，配色来自 Colorset 22，颜色值与 `Colorset.fvwmconf` 一致）。
2. **解析严重失真**：6 个控件全部被当作 PushButton 绘制（`6 button(s)`）；
   `Init` 块、`If/Then/Else`、`LocaleTitle`、`Icon`、`Flags`、`Case` 标号全部被忽略。
3. **事件模型错误**：只有 1 条命令被收集（脚本实际有 `Do $Action1`、`Do $Action2`
   两条、且按控件与信号号分发）；`1 command(s)` 是「全局扫描第一个 SingleClic 之后的
   首个 Do」的结果，属于错误语义。
4. **呈现偏差**：无文本（Title 为空且 LocaleTitle 未解析）、无图标（`NsCDE/Question.xpm`
   未加载）、无分隔线（Rectangle 未实现）、布局未按 Init 调整（ChangePosition/HideWidget
   未执行）。

结论：**PoC 只能证明协议/窗口/配色链路可达，离真实脚本渲染还差一个完整的
「块结构解析 + 变量求值 + 控件集」层**。这正是 Phase 1 的主体工作。

---

## 2. ActionForm 用到的语言/控件面（按行号）

### 2.1 头部（7-10 行）

| 语法 | 行 | PoC 支持 |
|---|---|---|
| `UseGettext {catalog;domain}` | 7 | ❌ 未解析 |
| `WindowTitle {Question}` | 8 | ✅ |
| `WindowSize 400 134` | 9 | ✅ |
| `Colorset 22` | 10 | ✅（窗口级） |

### 2.2 Init 块（12-75 行）

| 语法 | 出现 | PoC 支持 |
|---|---|---|
| `Init` / `Begin` / `End` 块 | 12-75 | ❌ 无块结构 |
| `Set $var = (func ...)` / `Set $var = {串}` | 14-19、32-33、66 | ❌ 无变量/赋值 |
| `(GetScriptArgument N)` | 14-19 | ❌ 无内建函数 |
| `If ... Then` / `Else` / `Begin ... End` | 21-46、37-45、48-64 | ❌ 无条件求值 |
| `(GetOutput {cmd} line col)` | 34-35、66 | ❌ 无 popen 函数 |
| `ChangeWindowTitle` / `ChangeLocaleTitle` | 23、28、50、59 | ❌ |
| `ChangeTitle` | 36、44、54、63 | ❌ |
| `ChangeFont` | 67-70 | ❌ |
| `ChangePosition` / `HideWidget` | 39-40 | ❌ |
| `WarpPointer 2` | 72 | ❌（Wayland 无全局 warp，需降级） |
| `Key Escape A 5 1 {Quit}` | 73-74 | ❌ 无按键绑定 |

### 2.3 控件块（77-182 行）

| 控件 | 类型 | 关键属性 | PoC 支持 |
|---|---|---|---|
| Widget 1-2 | `ItemDraw` | `Size 380 20`、`Flags NoReliefString NoFocus Left`、`Font "xft:::pixelsize=15"` | ❌ 类型未识别（被当按钮）；无文本控件、无 Flags/Font |
| Widget 3 | `ItemDraw` | `Icon NsCDE/Question.xpm` | ❌ 无图标加载（XPM） |
| Widget 4-5 | `PushButton` | `Size 96 0`（h=0）、`LocaleTitle`、`Flags NoReliefString Center` | ⚠️ 类型识别但 LocaleTitle/Flags 忽略；h=0 语义未处理 |
| Widget 6 | `Rectangle` | `Size 392 0` | ❌ 未实现 |

属性解析现状：`Widget` / `Position` / `Size` / `Title` 识别；`Property` 行被忽略；
`Type`、`Flags`、`LocaleTitle`、`Icon`、`Font` 全部未进入数据结构。

### 2.4 事件块

| 语法 | 行 | PoC 支持 |
|---|---|---|
| `Main` / `Case message of` | 85-86 等 | ❌ 未按块解析 |
| 标签 `SingleClic :` / `1 :` | 87、137 等 | ❌ 不区分标签 |
| `SendSignal 4 1` | 134、154 | ❌ 无消息模型 |
| `Quit` | 135、155、162 | ❌ 未实现（窗口只能关闭表面） |
| `Do $Action1` / `Do $Action2` | 139、166 | ❌ 变量未展开；Do 归属错误 |
| `If $Action2 == {Nop} Then ... Else` | 160-167 | ❌ 无条件求值 |

---

## 3. 差距矩阵（分类）

| 类别 | PoC 现状 | ActionForm 所需 | 缺失级别 |
|---|---|---|---|
| 词法/语法 | 逐行关键字匹配；无块栈 | `Begin/End` 嵌套、`Init`、`Widget`、`Case message of`、标签、`If/Then/Else` | 🔴 高 |
| 变量与求值 | 无 | `$var` 定义/引用、`{}`/`""` 字面量、`(函数 ...)` 求值、`== <> <= >= < >` 比较 | 🔴 高 |
| 内建函数 | 无 | `GetScriptArgument`、`GetOutput`（`popen` 按行/字取） | 🔴 高 |
| 控件类型 | 全部当 PushButton | `ItemDraw`（文本/图标）、`Rectangle`、`PushButton` 真实语义 | 🔴 高 |
| 控件属性 | Position/Size/Title | `Type`、`Flags`（NoReliefString/NoFocus/Left/Center）、`LocaleTitle`、`Icon`、`Font` | 🟡 中 |
| 尺寸语义 | 直接使用声明值 | `w==0→1`、`h==0→1` 后按控件自动增高：PushButton `font+12`、ItemDraw `minHeight=font+2`、带图标 `icon_h(+10)`（`Widgets/PushButton.c:84-94`、`Widgets/ItemDraw.c:77-90`） | 🟡 中 |
| 字体 | 硬编码 `sans 11` | Xft 串（`xft:::pixelsize=15`、`xft:DejaVu Sans:Medium:Book:size=11`）→ Pango 描述 | 🟡 中 |
| 图标 | 无 | XPM 经 gdk-pixbuf 加载 + `ImagePath` 搜索（nscde/data/icons） | 🟡 中 |
| 事件模型 | 全局扫描第一个 SingleClic | 每控件独立 `Case`；`SingleClic` 与数字信号号分发；`SendSignal` 投递 | 🔴 高 |
| 命令集 | 仅 `Exec` 等宿主命令 | `ChangeTitle`/`ChangeLocaleTitle`/`ChangeWindowTitle`/`ChangeFont`/`ChangePosition`/`HideWidget`/`ShowWidget`/`SendSignal`/`Quit`/`WarpPointer`/`Key` | 🔴 高 |
| 国际化 | 无 | `UseGettext` + `LocaleTitle` 走 catalog（po/ 已 vendor） | 🟢 低（可后置） |
| 参数传递 | 只传脚本名 | compatd 需支持 `--args`（user argv → `TabArg`，`GetScriptArgument N` 取用） | 🟡 中 |

## 4. 来自 fvwm3 源码的语义确认

- `GetScriptArgument N`：读取 `x11base->TabArg[val1]`（`Instructions.c:656-682`）；
  TabArg 在 `main()` 中由模块 user argv 组装（argv[6..]，首元素为模块名）。
- `Size` 高度 0：`FvwmScript.c:617-620` 先把 0 置 1，随后各控件 `Init*` 阶段
  按字体/图标自动增高（PushButton `font->height+12`，带图标再比较 `icon_h+10`；
  ItemDraw `font->height+2` / `icon_h`）。
- `LocaleTitle`：走 gettext（`UseGettext` 指定 catalog）；
  `ChangeLocaleTitle` 是运行时版本。
- `Flags` 语义：`NoReliefString`（不绘制浮雕文字的按钮外观）、`NoFocus`、
  `Left/Center/Right` 对齐。

---

## 5. Phase 1 第一批实现清单（按依赖顺序）

| # | 工作项 | 验收点 |
|---|---|---|
| P1-1 | 词法/块解析器：`Begin/End` 栈、`Init`、`Widget N`+`Property`、`Case message of`、标签 | 能把 ActionForm 解析成 6 控件 + 2 命令 + Init 语句树，日志数量与脚本一致 |
| P1-2 | 表达式/变量求值：`$var`、`{}`/`""`、`(func ...)`、比较运算符 | `Set`/`If` 可执行；`GetScriptArgument` 返回真实参数 |
| P1-3 | 内建函数：`GetScriptArgument`、`GetOutput`（popen，line/col 语义） | `$DefFont` 等由 `getfont` 输出填充 |
| P1-4 | 命令集：`ChangeTitle`/`ChangeLocaleTitle`/`ChangeWindowTitle`/`ChangeFont`/`ChangePosition`/`Hide/ShowWidget`/`SendSignal`/`Quit` | Init 后控件标题/位置/可见性正确 |
| P1-5 | 控件：`ItemDraw`（文本/图标、对齐）、`Rectangle`；PushButton 补 `LocaleTitle`/`Flags` | 截图出现图标 + 两行文本 + 分隔线 + OK/Cancel |
| P1-6 | 尺寸语义：h=0 自动增高（字体/图标规则） | Widget 4/5 高度与 X11 视觉一致 |
| P1-7 | 字体：Xft 串 → Pango 描述转换 | `xft:::pixelsize=15` 正常渲染 |
| P1-8 | 图标：XPM via gdk-pixbuf + ImagePath 搜索 | Question.xpm 显示 |
| P1-9 | 事件模型：每控件 Case 分发 + `SendSignal` + `Key` | 点 OK 执行 Action1、Cancel 走 `Nop` 分支并 Quit |
| P1-10 | compatd `--args` 与 `GetScriptArgument` 贯通 | 带 6 个参数启动 ActionForm 得到正确标题/动作 |

## 6. Phase 1 验收 gate（ActionForm）

```sh
compatd --vendor vendor --module .../fvwmscript-wl \
        --script vendor/nscde/lib/scripts/ActionForm \
        --args '{"Task":"Test question","Ok":"OK","Cancel":"Cancel","Title":"Demo","Nop":"Nop","Nop2":"Nop"}'
```

期望：

1. 窗口渲染 `Question` 图标、两行 44 列折行文本、OK/Cancel 按钮、分隔线；
2. 点击 OK → `Do $Action1`（示例参数 `Nop`）被执行；
3. 点击 Cancel → `If $Action2 == {Nop}` 分支 → `Quit` 退出；
4. 无解析告警（未知语法计数为 0）。

## 7. 对后续脚本的预览（InputForm / ExecDialog）

- InputForm：额外需要 `Input` 控件（TextField）、`GetValue`、`(GetOutput ...)`
  已有路径、`SendToScript` 父子交互（Phase 3）。
- ExecDialog：额外需要 `Exec` 指令的完整语义、`(GetOutput ...)`、
  `Quit` 与焦点行为。

这两项在 P1-1..P1-10 完成后即可按同样方法逐项对齐。

## 8. P1-1 实施结果（2026-11-26，已完成 ✅）

**实现**：`fvwmscript-wl` 的解析器由逐行关键字匹配改为**块状态机**
（`SEC_TOP`/`SEC_INIT`/`SEC_PROPS`/`SEC_MAIN`），包括：

- `Begin/End` 深度栈（Init 块嵌套、事件体嵌套）；
- `Init` 块语句计数（37 条）；
- `Widget N` + `Property` 属性段：`Type`（15 种控件名映射）、`Position`、
  `Size`、`Title`、`LocaleTitle`、`Icon`、`Font`、`Flags`
  （NoReliefString/NoFocus/Left/Center/Right）；
- `Case message of` + 标签解析（`SingleClic`=-1、`DoubleClic`=-2、数字信号号）；
- `Do` 命令归属到「控件 + 信号号」：支持 `Do {…}`、`Do $var` 与跨行花括号；
- 非 Do 指令（`SendSignal`/`Quit`/`If…`）按语句计数保留（执行留 P1-4）；
- 渲染按类型区分：PushButton 浮雕+文字、ItemDraw 文字（对齐）、Rectangle
  下沉分隔线；
- 事件按控件分发：点击 → 该控件 `SingleClic` 的 Do 命令回发 compatd；
- `NSCDE_WLV_DUMP=1` 输出完整解析树（控件/属性/信号/命令）。

**实测证据**（headless labwc 0.20.2）：

```
dump: title='Question' size=400x134 colorset=22 gettext=1 init_statements=37 unknown_lines=0
dump: widgets=6 ItemDraw=3 PushButton=2 Rectangle=1 other=0 event_commands=2
dump: widget 4 type=PushButton pos=16,94 size=96x1 locale='OK' align=2 norelief=1 cases=2
dump:   widget 4 signal=-1 statements=2 do=0
dump:   widget 4 signal=1 statements=0 do=1
dump:     widget 4 signal=1 do: $Action1
dump: widget 5 type=PushButton pos=288,94 size=96x1 locale='Cancel' align=2 cases=2
dump:     widget 5 signal=1 do: $Action2
```

- 6 控件类型全部正确（ItemDraw×3、PushButton×2、Rectangle×1），
  `unknown_lines=0`，`Colorset 22` 正确解析；
- 2 条 Do 命令归属正确：widget 4 / signal 1 → `$Action1`，
  widget 5 / signal 1 → `$Action2`；
- 截图确认：背景/分隔线/OK/Cancel 文字按类型渲染；
- Phase 0 验收回归通过（`make test-compat`：`RESULT: phase 0 all checks passed`）。

**P1-1 后的已知限制**（后续项）：

| 现象 | 归属 |
|---|---|
| 按钮高度 1px（`Size 96 0` 未按字体自动增高） | P1-6 |
| 文本统一 sans 11，未用脚本 Font（`xft:::pixelsize=15`） | P1-7 |
| Widget 3 图标 `NsCDE/Question.xpm` 未绘制 | P1-8 |
| Init 未执行：标题/正文为空、位置未调整 | P1-2/P1-3/P1-4 |
| `SendSignal`/`Quit`/`Key` 未执行，点击 SingleClic 只回发 Do | P1-4/P1-9 |
| `Do $Action1` 变量未展开（当前仅记录 pending） | ~~P1-2~~ 已完成 |
| 脚本参数未传递（`GetScriptArgument`） | ~~P1-10~~ P1-2 已实现（compatd `--args`） |

## 9. P1-2 实施结果（2026-11-26，已完成 ✅）

**实现**（`fvwmscript-wl` 新增 Init 解释器，约 900 行）：

- **变量存储**：`$var` 命名空间（最多 64 个，值 1024 字节），`Set $var = expr`；
- **表达式求值** `eval_expr`：`{}`/`""` 字面量、`$var` 引用、`(函数 args…)`
  调用、相邻片段串接（FvwmScript 的 CalcArg 语义）；
- **内建函数**：`GetScriptArgument N`（TabArg 映射）、`GetOutput cmd line col`
  （`popen`，line 1 起；col -1 取整行、否则 1 基单词，与 fvwm3
  `Instructions.c:321-418` 语义一致）；未知函数告警返回空串；
- **条件求值**：`==`/`<>`/`<=`/`>=`/`<`/`>`，双方均为数字时数值比较，
  否则字符串比较（含 `{}` 内运算符不误判）；
- **If/Then/Else 块**：`Begin/End` 配对、嵌套、Else 分支；
- **Init 指令子集**：`ChangeTitle`/`ChangeLocaleTitle`/`ChangeWindowTitle`
  （含 xdg_toplevel 标题）/`ChangePosition`/`ChangeSize`/`HideWidget`/
  `ShowWidget`/`ChangeFont`/`ChangeIcon`；`WarpPointer`/`Key`/`SendSignal`/
  `Quit` 记录为 deferred（P1-4/P1-9）；
- **参数传递**：compatd `--args "…"` → 模块 argv → `TabArg[1..]`；
- **事件命令**：`Do $var` 在点击时求值后回发（未定义变量告警跳过）；
- **渲染**：隐藏控件跳过绘制；标题/位置改动即时生效；
- **诊断**：`NSCDE_WLV_DUMP=1` 追加 `after-init` 段（窗口标题、控件
  隐藏/标题/位置/字体、全部变量）。

**实测证据**（headless labwc 0.20.2，`--args "Proceed OK Cancel Demo Nop Nop"`）：

```
init: Set $TaskText = 'Proceed'
init: Set $OkStr = 'OK' / $CancelStr = 'Cancel' / $NewWindowTitle = 'Demo'
init: Set $Action1 = 'Nop' / $Action2 = 'Nop'
init: ChangeWindowTitle = 'Demo'
init: Set $Txt1Cmd = 'echo 'Proceed' | fold -w 44 -s | sed -n 1p'
init: Set $Txt1 = 'Proceed'        ← GetOutput 管道求值成功
init: Set $Txt2 = ''
init: ChangeTitle 1 = 'Proceed'
init: HideWidget 2
init: ChangeTitle 4 = 'OK' / ChangeTitle 5 = 'Cancel'
init: Set $DefFont = 'xft:DejaVu Serif,…:size=10'   ← getfont 实际执行
init: done, 11 variable(s)
after-init title='Demo'
after-init widget 1 hidden=0 title='Proceed' pos=64,30
after-init widget 2 hidden=1
```

- 截图确认：`Proceed` 文本（左对齐、x=64,y=30）、OK/Cancel 按钮文字、
  分隔线；Widget 2 已隐藏；
- 三项验收全绿：`phase 0`、`p1-1`、`p1-2`（`make test-compat`）；
- 附带修复：vendored `nscde_tools` 执行位（上游安装形态 755，GetOutput
  需要直接执行 getfont）——见 `vendor/nscde/UPSTREAM.md`。

**P1-2 后剩余（按计划）**：字体渲染用脚本 Font（P1-7）、图标（P1-8）、
按钮 h=0 自动增高（P1-6）、SendSignal/Quit/Key（P1-9）、ItemDraw 图标与
文本混排（P1-5）、InputForm/ExecDialog（后续）。

## 10. P1-6 实施结果（2026-11-26，已完成 ✅）

**实现**（控件初始化阶段自动增高，规则照 fvwm3 `InitPushButton()`/
`InitItemDraw()`）：

- `font_description()`：Xft 字体串 → Pango 描述（`xft:Family:Weight:Slant:
  size=N` 与 `xft:::pixelsize=N`；`pixelsize` 用 absolute size，`size` 用
  点大小；weight/slant 映射 Medium/Bold/Italic/Oblique）；
- `font_pixel_height()`：Pango metrics ascent+descent；
- `text_pixel_width()`：Pango 布局测量（用于宽度增长规则）；
- `icon_size()`：`ImagePath` 逐段搜索 + gdk-pixbuf 尺寸探测，XPM loader
  不可用时回退解析 XPM 首行尺寸（`"w h colors chars"`）；
- `apply_widget_autosize()`（在 config dump 之后、窗口创建之前执行）：
  - PushButton 无图标：`h >= font_h+12`，标题非空时 `w >= text_w+16`；
  - PushButton 仅图标：`h >= icon_h+10`，`w >= icon_w+10`；
  - PushButton 图标+标题：`h >= icon_h+2*(font_h+10)`；
  - ItemDraw 仅标题：`h >= font_h+2`、`w >= text_w+2`；
  - ItemDraw 仅图标：`h >= icon_h`、`w >= icon_w`；
  - ItemDraw 图标+标题：`h = icon_h+font_h+2`；
  - Rectangle 等其余类型不参与；
- 绘制同步改用解析后的字体（`draw_text` 接收字体串），使测量与渲染一致
  ——**P1-7 的 Xft→Pango 映射已作为前置一并落地**（剩余仅为 foundry/
  复杂权重等边缘串兼容）。

**实测证据**（headless labwc 0.20.2）：

```
ActionForm:  widget 4 OK     size=96x35   ← 原 96x1（font 15px → 23+12）
             widget 5 Cancel size=96x35
             widget 1 ItemDraw  size=380x20（标题在 autosize 时为空，不增高）
             widget 3 图标       size=32x32（声明 32 ≥ 图标 20x22）
             widget 6 Rectangle  size=392x1（不增高）
合成用例:    PushButton 40x0 + Question.xpm(20x22) → size=40x32（22+10）
```

- 截图确认：OK/Cancel 为正常浮雕高度按钮，文本按 ChangeFont 后的
  `DejaVu Serif 10pt` 渲染；
- 四项验收全绿：`phase 0`、`p1-1`、`p1-2`、`p1-6`（`make test-compat`）。

**剩余（按计划）**：XPM 图标实际绘制（P1-8，尺寸探测已就绪）、
SendSignal/Quit/Key（P1-9）、ItemDraw 图标+文字混排绘制（P1-5）、
InputForm/ExecDialog。

## 11. P1-8 实施结果（2026-11-26，已完成 ✅）

**实现**：

- `find_image_path()`：从 `ImagePath` 逐段解析（含 `NSCDE_DATADIR/icons`
  兜底）；
- 图标加载 `load_icon_surface()`：
  - 首选 **gdk-pixbuf**（`gdk_pixbuf_new_from_file`，XPM/PNG 均可）；
  - 失败时回退**内置 XPM 解析器** `xpm_parse_surface()`：解析首行尺寸、
    颜色表（`None` 透明、`#rrggbb`/`#rrrrggggbbbb`、常用颜色名）、
    像素行，构建预乘 ARGB32 cairo surface；
  - 路径级缓存（16 项），日志记录 `icon: loaded '<name>' WxH`
    （回退路径标注 `(xpm fallback)`）；
- 渲染 `draw_widget_icon()`（照 fvwm3 `DrawIconStr`）：
  - 图标居中于控件，按下态偏移 1px；
  - 无图标 → 文字（原逻辑）；
  - 图标+文字 → 图标居中、文字绘制在下 3/4 区域（`icon_h + 3/4 剩余` 基线规则）；
  - ActionForm/PushButton/ItemDraw 共用。

**实测证据**：

```
icon: loaded 'NsCDE/Question.xpm' 20x22            ← gdk-pixbuf
icon: loaded 'NsCDE/Question.xpm' 20x22 (xpm fallback)  ← 强制回退
截图 Widget 3 区域（16,20,32x32）黑色图标像素：212（两条路径一致）
```

- 截图确认 ActionForm 显示 Question 图标；
- 五项验收全绿：`phase 0`、`p1-1`、`p1-2`、`p1-6`、`p1-8`
  （`make test-compat`）。

**剩余（按计划）**：SendSignal/Quit/Key（P1-9）、ItemDraw 图标+文字混排
细节（本步已实现基础布局，P1-5 补对齐/裁剪）、InputForm/ExecDialog。

## 12. P1-9 实施结果（2026-11-26，已完成 ✅）

**实现**（事件与退出语义，照 fvwm3 `Instructions.c`/`FvwmScript.c`）：

- **事件体解释化**：控件的每个 `Case` 现在保留完整语句行（`event_case.lines`），
  点击/信号时由通用解释器 `exec_lines_block` 执行（与 Init 共用），
  不再只回发 Do；
- **Do**：表达式求值后作为 FVWM 命令回发 compatd（保留 `Do $Action1` 语义）；
- **SendSignal**：`SendSignal <widget> <msg>` → `dispatch_signal()` 查找目标
  控件并执行其对应信号号的 case（fvwm3 `SendSign` + `SendMsg`）；
- **Quit**：等价 `exit(0)`（fvwm3 为 `exit(0)`）——置 `running=0`，
  执行器立即停止，主循环退出、模块进程结束；
- **Key**：`Key <keysym> <mods> <widget> <signal> {text}` 注册绑定
  （A=任意、N/C/S/M 组合）；按键命中后设置 `LastString` 并向目标控件投递
  信号（fvwm3 `CheckBinding` + `SendMsgAndString` 语义）；`GetLastString()`
  函数可读该值；
- **键盘输入**：wl_seat 增加 keyboard、xkbcommon 键位映射（服务端 keymap
  优先）、modifiers 状态跟踪；
- **测试钩子**：`NSCDE_POC_AUTOCLICK_ID=<widget>`（点击指定控件）与
  `NSCDE_POC_AUTOKEY=<keysym>`（模拟按键），驱动真实分发路径。

**实测证据**（ActionForm，args `Nop OK Cancel Demo Nop Nop`）：

| 交互 | 日志链 | 结果 |
|---|---|---|
| 点击 OK (widget 4) | `dispatch widget 4 signal -1` → `SendSignal 4 1` → `dispatch widget 4 signal 1` → `Do -> Nop` → `Quit: exiting script` | 模块退出 ✅ |
| 点击 Cancel (widget 5) | `SendSignal 5 1` → `dispatch widget 5 signal 1` → `Quit: exiting script` | 模块退出 ✅ |
| 按 Escape | `autotrigger: key Escape (0xff1b)` → `dispatch widget 5 signal 1` → Quit | 模块退出 ✅ |
| 按 Return | `dispatch widget 4 signal 1` → `Do -> Nop`（无 Quit） | 模块保持运行 ✅ |

- 六项验收全绿：`phase 0`、`p1-1`、`p1-2`、`p1-6`、`p1-8`、`p1-9`
  （`make test-compat`）。

**剩余（按计划）**：ItemDraw 图标+文字对齐/裁剪细节（P1-5）；
Phase 1 gate 的 InputForm / ExecDialog（需 TextField 控件、
`GetValue`/`SendToScript` 等）。

