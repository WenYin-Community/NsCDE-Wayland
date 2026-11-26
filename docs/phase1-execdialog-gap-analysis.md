# Phase 1 gate 第二步：ExecDialog 真实脚本兼容差距分析

- **日期**：2026-11-26
- **状态**：差距定位完成（实测取证）
- **目标脚本**：`vendor/nscde/lib/scripts/ExecDialog`（GPLv3，NsCDE 原样）
- **被测前端**：`compat/libfvwmscript/fvwmscript-wl`（P1-12/P1-13 后）
- **宿主**：`compat/compatd` + headless labwc 0.20.2

---

## 1. 实测结果

启动方式（ExecDialog 无需脚本参数）：

```sh
compatd --vendor vendor --module .../fvwmscript-wl \
        --script vendor/nscde/lib/scripts/ExecDialog
```

日志要点：

```
script 'Execute a command ...': 386x174, 8 widget(s)
  (ItemDraw=1 PushButton=3 Rectangle=1 other=3), 4 event commands, 29 init lines
dump: title='Execute a command ...' size=386x174 colorset=22 unknown_lines=2
init: Set $FontBoldMedium / $FontNormalSmall / $BtnFont / $FontNormalMono   ← 字体链正常
init: Set $posmaxcmd = 'uniq $FVWM_USERDIR/.Exec-History | wc -l'
init: Set $pos = '0'
init: Set $pos = ''            ← (Add $pos 1) 失败
init: Set $posmax = ''
unsupported function: Add
Key Escape/Return(C/S/CS)/F1/Help/Up/Down 绑定注册
workaround 链路：Schedule → SendToModule ExecDialog → M_STRING → ChangeColorset 8 = 20 ×3 ✅
```

截图（grim）：提示行、输入框（colorset 20）、Exec/Dismiss 按钮、分隔线均正常；
**两个 CheckBox（Widget 2/3）完全不可见**（无文字、无勾选框）。

**结论**：ExecDialog 的窗口骨架与 Init 主体可用，workaround 链路正常；差距集中在
**CheckBox 控件、Value 属性、算术函数 Add、ChangeMinValue、单行 If、
命令中的 `$[...]` 展开、多 token Key 文本、GetTitle 的 locale 语义**。

---

## 2. 脚本结构清单（按行号）

### 2.1 头部（7-10 行）

| 语法 | 行 | 现状 |
|---|---|---|
| `UseGettext {…;NsCDE-ExecDialog}` | 7 | ✅ |
| `WindowLocaleTitle {Execute a command ...}` | 8 | ✅（P1-10） |
| `WindowSize 386 174` / `Colorset 22` | 9-10 | ✅ |

### 2.2 Init 块（12-72 行）

| 语法 | 行 | 现状 |
|---|---|---|
| `Set … = (GetOutput {getfont …} 1 -1)` ×4 | 14-25 | ✅ |
| `ChangeFont 1..6` | 15-26 | ✅（P1-6 字体映射） |
| `WarpPointer 2` | 28 | ⚠️ no-op（已知） |
| `Key Escape/Return C/S/CS` 多修饰键 | 29-33 | ✅（P1-9 修饰符匹配） |
| **`Key F1 A 5 1 5 {KeyHelp}`** | 34 | ⚠️ 多 token 动作文本：fvwm3 将剩余参数**无分隔拼接**（`5KeyHelp`）存入 LastString；当前只取第 5 个参数（`5`） |
| `Key Help/Up/Down` | 35-37 | ✅ |
| `ChangeLocaleTitle 2 (GetTitle 2)` / `3` | 41-42 | ⚠️ **GetTitle 语义**：fvwm3 的 title 在解析期被 LocaleTitle 覆盖，`GetTitle` 返回本地化文本；当前返回 `title`（空），会把标签清空 |
| `Set $posmaxcmd = {uniq … | wc -l}` | 44 | ✅（shell 管道） |
| `Set $pos = (GetOutput $posmaxcmd 1 1)` | 45 | ✅ |
| **`Set $pos = (Add $pos 1)`** | 46 | ❌ **`Add` 函数缺失**（`$pos` 变空、`$posmax` 空） |
| workaround 3×`Do {Schedule N SendToModule ExecDialog SendString 4 1 workaround}` | 69-71 | ✅（P1-12/P1-13） |

### 2.3 控件块（74-270 行）

| 控件 | 类型 | 关键属性 | 现状 |
|---|---|---|---|
| Widget 1 | `ItemDraw` | LocaleTitle 提示、5 个 case | ✅ 渲染；事件逻辑见 2.4 |
| **Widget 2/3** | **`CheckBox`** | `Value 0`、`Flags NoReliefString`、LocaleTitle（带前导空格）、Size 300x20 | ❌ **类型已识别但无渲染**；**`Value` 属性未解析**（unknown_lines=2）；无点击切换 |
| Widget 4 | `TextField` | Colorset 20、case 1 workaround | ✅（P1-11） |
| Widget 5/6 | `PushButton` | LocaleTitle Exec/Dismiss | ✅ |
| Widget 7 | `Rectangle` | Size 380x1 | ✅ |
| Widget 8 | `PushButton` | `Flags … Hidden`、Title WWW… | ✅ 已隐藏（P1-10） |

### 2.4 事件块（81-174 行，Widget 1 的 5 个 case）

| 语法 | 行 | 现状 |
|---|---|---|
| `Set $keystr = (LastString)` + 连续 `If $keystr == {…}` | 85-124 | ✅（P1-9） |
| **单行 `If (GetValue 2) == 0 Then ChangeValue 2 1` / `Else ChangeValue 2 0`（无 Begin/End）** | 99-123、131-144 | ❌ 解释器只支持 `If … Then` + `Begin` 块；单行体被跳过 |
| case 2：`Do {Exec exec /usr/sbin/ksh93 -c '} (GetTitle 4) { & disown'}` | 133 | ⚠️ 拼接/回发正常；`Exec` 语义待核（shell 执行） |
| case 2：**`Do {Exec exec $[infostore.terminal] -e '} …`** | 137 | ❌ **命令中 `$[...]` 未展开**（`$[infostore.terminal]`、`$[gt.*]`）——fvwm 在命令执行前展开 |
| case 2：`Do {Exec echo '} (GetTitle 4) {' >> $FVWM_USERDIR/.Exec-History}` | 139 | ✅（shell env 由 compatd 注入） |
| case 3/4：历史上下翻（`GetOutput {uniq …} $pos -1`、`ChangeTitle`、**`ChangeMinValue 4 9999`**） | 147-168 | ❌ **`ChangeMinValue` 未实现**；其余 ✅ |
| case 5：`Do {f_DisplayURL "$[gt.Exec Dialog]" html/…}` | 172 | ❌ fvwm 用户函数（帮助），无等价物——记录为降级 |

---

## 3. 差距矩阵（按优先级）

| # | 差距 | 影响 | 级别 |
|---|---|---|---|
| ED-1 | **CheckBox 控件**：勾选框渲染（选中/未选中）、点击切换、`Value` 语义（0/1）、标签文本 | 两个选项完全不可见/不可用 | 🔴 高 |
| ED-2 | **Widget `Value` 属性**（`Value 0`） | CheckBox 初始状态缺失（unknown_lines=2） | 🔴 高 |
| ED-3 | **`Add` 函数**（及 `Mult`/`Div`/`RemainderOfDiv` 等算术函数） | `$pos`/`$posmax` 为空，历史导航失效 | 🔴 高 |
| ED-4 | **单行 If/Then/Else**（无 Begin/End） | TerminalMode/LeaveOpen 切换逻辑不执行 | 🔴 高 |
| ED-5 | 命令中的 **`$[...]` 展开**（`$[infostore.*]`、`$[gt.*]`、`$[ENV]`）由 compatd 在执行前完成 | `terminal` 命令、帮助文本错误 | 🟡 中 |
| ED-6 | **`ChangeMinValue` / `ChangeMaxValue`** 指令 | 历史导航后滚动位置 | 🟡 中 |
| ED-7 | **GetTitle 返回 locale-effective 文本** | `ChangeLocaleTitle 2 (GetTitle 2)` 清空标签（当前 title 为空） | 🟡 中 |
| ED-8 | Key 多 token 动作文本拼接（fvwm3 无分隔拼接） | F1 的 LastString 行为 | 🟢 低 |
| ED-9 | `f_DisplayURL` 等 fvwm 用户函数 | 帮助按钮无效（降级） | 🟢 低 |
| ED-10 | `Exec exec` 的完整语义（引号/后台/`disown`） | 命令执行边界情况 | 🟢 低 |

---

## 4. fvwm3 语义确认（实现依据）

1. **CheckBox**（`Widgets/CheckBox.c`）：2px 勾选框（未选中空框/选中“×”），
   点击切换 `value` 0/1，`GetValue` 读取、`ChangeValue` 设置；
   `Value` 属性来自 `init VALUE NUMBER`（`script.y`）。
2. **单行 If**：语法 `If <cond> Then <instr>` / `Else <instr>` 无需 Begin；
   `script.y` 的 instr 分支支持单条指令。
3. **Key 动作文本**：`Key <key> <mods> <widget> <sig> <tokens…>` 把 `<tokens…>`
   **逐个拼接（无分隔）** 作为 LastString（`Instructions.c` Key：`strcat`）。
4. **`$[...]` 展开**：FvwmScript 把 `Do/Exec` 命令原文发给 FVWM，由 FVWM 的
   命令解析器展开 `$[infostore.x]`、`$[gt.key]`、`$[var]`；Wayland 下由
   compatd 承担同一职责。
5. **GetTitle**（`Instructions.c`）：返回控件 title；而 LocaleTitle 在解析期
   已覆盖 title（`script.y:541`）→ 返回本地化文本。

---

## 5. 实现清单

| # | 工作项 | 验收点 |
|---|---|---|
| P1-15 | ED-1/ED-2/ED-7：CheckBox 控件（渲染/点击切换/Value 属性）+ GetTitle locale 语义 | ExecDialog 显示两个复选框与标签；点击切换；`GetValue 2/3` 反映状态 |
| P1-16 | ED-3/ED-4：算术函数（Add 等）+ 单行 If/Then/Else | `$pos/$posmax` 正确；TerminalMode/LeaveOpen 分支可执行 |
| P1-17 | ED-5/ED-6/ED-8：compatd `$[...]` 展开、ChangeMinValue/MaxValue、Key 多 token 拼接 | `$[infostore.terminal]` 展开；历史导航链路完整 |
| P1-18 | ED-9/ED-10：fvwm 用户函数降级日志、Exec 语义固化 | 帮助按钮降级不崩溃 |

## 6. ExecDialog gate 验收标准

```sh
compatd --script vendor/nscde/lib/scripts/ExecDialog
# 交互（测试钩子）：
#   AUTOFOCUS=4 AUTOTEXT=/bin/echo hi AUTOCLICK_ID=5   （Exec 按钮）
#   AUTOKEY=Return / Escape / Up / Down
```

期望：

1. 渲染：提示行、输入框、两个复选框（未选中空框+标签）、Exec/Dismiss、分隔线；
2. 点击复选框 → 勾选状态切换（再次点击取消）；
3. 输入命令 + Exec → 执行（终端模式/留开对话框分支按 Value 工作）；
4. Up/Down 历史导航（无历史文件时安全）；Escape → Quit；
5. workaround 链路 `ChangeColorset 8 = 20`（已通过）。

达成后 Phase 1 的三个 gate 脚本（ActionForm/InputForm/ExecDialog）全部运行，
即可进入 Phase 2（正式接入 bison/flex 解析器与全控件移植）。

## 7. P1-15 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **CheckBox 控件**：渲染（`h = font_h + 5`、`w = text_w × 1.5` 的方形
  浮雕勾选框 + 左侧标签；选中时绘制 2px × 叉）、点击切换 `value` 并
  发送 `SingleClic`（fvwm3 `EvtMouseCheckBox` 语义，指针与测试钩子共用
  `handle_widget_click`）；
- **`Value` 属性解析**（`init VALUE NUMBER`）；
- **GetTitle locale-effective 语义**：LocaleTitle 在解析期覆盖 title，
  `GetTitle` 返回 locale 文本（ExecDialog 的
  `ChangeLocaleTitle 2 (GetTitle 2)` 不再清空标签；前导空格保留）；
- dump 追加 `locale=` 便于验收。

**实测证据**（ExecDialog / 合成用例）：

```
ExecDialog: unknown_lines=0
after-init widget 2 ... size=199x28 ... value=0 locale=' Execute in terminal'
after-init widget 3 ... size=232x28 ... value=0 locale=' Leave this dialog open'
截图：两个复选框 + 标签可见（浮雕像素校验通过）
合成：widget 1 value=0 / widget 2 value=1；选中框白色 × 93px、未选中 0px
点击切换：CheckBox 1 value=1（0→1）、CheckBox 2 value=0（1→0）
```

- 十一项验收全绿（新增 `p1-15-checkbox.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`、`p1-11`、`p1-12/p1-13`、`p1-15`、
  `inputform-gate`。

**剩余（ExecDialog 路径）**：ED-3/ED-4（Add 等算术函数、单行 If）、
ED-5/ED-6/ED-8（`$[...]` 展开、ChangeMin/MaxValue、Key 多 token）、
ED-9/ED-10（用户函数降级、Exec 语义）→ P1-16..P1-18 与 ExecDialog gate。

## 8. P1-16 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **算术函数**：`Add`/`Mult`/`Div`/`RemainderOfDiv`（fvwm3 的 `atoi` 语义；
  除零返回 0）；
- **单行 `If/Then/Else`**：块形式（下一行为 `Begin`）与单指令形式分流，
  单指令形式按「下一行为 Then 体、可选 Else 体」执行；
  修正块处理器先前截获单行 If 导致两分支均执行的问题；
- **修饰符优先级**：`dispatch_key` 两遍匹配——精确修饰符优先于
  `Key … A`（Any）；`NSCDE_POC_AUTOKEY_MODS` 测试钩子模拟 C/S/M；
- **ChangeValue 修正**：仅 TextField 按光标钳制，CheckBox 直接赋值
  （此前 CheckBox 被钳到标题长度 0）。

**实测证据**（ExecDialog / 合成用例）：

```
ExecDialog init: Set $pos = '1' / Set $posmax = '1'      ← Add()
Ctrl+Return:  Set $keystr = 'TerminalMode' -> ChangeValue 2 = 1 -> Quit
Shift+Return: Set $keystr = 'LeaveOpen'    -> ChangeValue 3 = 1
合成：Then 分支 ChangeValue 1 = 3（5 钳到文本长 3）、Else 分支 ChangeValue 2 = 0
```

- 十二项验收全绿（新增 `p1-16-arithmetic.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`、`p1-11`、`p1-12/p1-13`、`p1-15`、
  `p1-16`、`inputform-gate`。

**剩余**：ED-5/ED-6/ED-8（`$[...]` 展开、ChangeMinValue/MaxValue、
Key 多 token）→ P1-17；ED-9/ED-10 + ExecDialog gate → P1-18。

## 9. P1-17 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **命令 `$[...]` 展开**（compatd，扮演 FVWM 命令解析器）：
  `$[infostore.*]`（InfoStore）、`$[ENV]`（环境变量）、
  `$[gt.*]`（无 catalog 时回退未翻译文本）；作用于所有模块命令
  （Exec/InfoStoreAdd/…）；模块求值器对 `$[...]` **原样保留**，
  不再吞掉 `$`；
- **`ChangeMinValue` / `ChangeMaxValue`**：写入控件 `value_min/max`，
  越界时钳制 `value` 并重绘（fvwm3 语义，存 value2/value3）；
- **Key 多 token 动作文本**：`Key <key> <mods> <wid> <sig> <tokens…>`
  将剩余 token **无分隔拼接**为 LastString（fvwm3 `strcat` 语义）。

**实测证据**（合成脚本）：

```
InfoStoreAdd p1_17.copy=hello                 ← $[infostore.*]
InfoStoreAdd p1_17.env=/home/zemi             ← $[ENV]
InfoStoreAdd p1_17.gt=Exec Dialog             ← $[gt.*] 回退
exec: echo 'xterm' > /tmp/nscde-p1-17-exec.txt ← Exec 命令展开
marker 内容：xterm
ChangeMinValue 1 = 5 (value=5) / ChangeMaxValue 1 = 2 (value=2)
Key F1: last='7Hello' → InfoStoreAdd p1_17.last=7Hello
```

- 十三项验收全绿（新增 `p1-17-expansion.sh`）：`phase 0`、`p1-1`、`p1-2`、
  `p1-6`、`p1-8`、`p1-9`、`p1-10`、`p1-11`、`p1-12/p1-13`、`p1-15`、
  `p1-16`、`p1-17`、`inputform-gate`。

**剩余**：ED-9/ED-10（`f_DisplayURL` 等用户函数降级、`Exec` 语义固化）+
ExecDialog gate → P1-18，随后 Phase 1 三脚本 gate 全部达成。

## 10. P1-18 实施结果（2026-11-26，已完成 ✅）

**实现**：

- **`Exec` 语义固化**：`Exec exec …` 走 `execvp` 直执行（自实现
  shlex 分词：单/双引号与反斜杠），`Exec …` 保持 `/bin/sh -c`；
  修复 `argv` 缺 NULL 终止导致 execvp 偶发 `EFAULT`；子进程 exec
  失败写明确日志；`NSCDE_POC_WAIT_EXEC` 测试钩子同步等待；
- **fvwm 用户函数降级**：`f_*` 命令记录
  `fvwm user function unavailable: <name> (ignored)`，不崩溃；
- **退出丢帧修复**（compatd）：模块退出时先排空管道中的剩余命令帧
  再移除实例（此前 `Exec` 后紧跟的 `Quit`/history 帧被丢弃）；
- **ExecDialog gate**：五段综合验收（`compat/test/execdialog-gate.sh`）。

**Gate 结果**：

| 段 | 验证 | 结果 |
|---|---|---|
| 1 渲染 | unknown_lines=0、标题、TextField/两 CheckBox 像素校验 | ✅ |
| 2 勾选 | Widget 2/3 点击 → `CheckBox N value=1` | ✅ |
| 3 Exec | 键入命令 → Exec → `execvp` 执行（marker 文件）、history 追加、Quit | ✅ |
| 4 历史 | 预置 2 条历史 → Up → `ChangeTitle 4 = 'oldcmd2'` + `ChangeMinValue 4 = 9999` | ✅ |
| 5 帮助 | Help → `fvwm user function unavailable: f_DisplayURL`，不退出 | ✅ |

`RESULT: ExecDialog gate passed (render, toggles, exec/history, Up, help fallback)`
——连续 3 次运行稳定；全量回归十四项全绿。

## 11. Phase 1 完成声明

三个 gate 脚本全部达成：

- **ActionForm**：P1-1/P1-2/P1-9 + p1-1/p1-2/p1-9 验收（解析/Init/交互）；
- **InputForm**：`inputform-gate.sh`（渲染/TextField/OK/Dismiss/workaround）；
- **ExecDialog**：`execdialog-gate.sh`（渲染/勾选/Exec/历史/帮助）。

Phase 1 门槛「三脚本真实运行」完成。下一阶段（Phase 2）：正式接入 fvwm3
`script.y`/`scanner.l` 解析器与全控件移植；39 脚本冒烟矩阵自 Phase 3 起
建立。
