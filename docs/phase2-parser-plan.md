# Phase 2 第一步：script.y / scanner.l 构建接入方案

- **日期**：2026-11-26
- **状态**：评估完成（含可编译原型验证）
- **目标**：把 fvwm3 `modules/FvwmScript/script.y` / `scanner.l` 的解析器
  正式接入 `compat/`，替换 fvwmScript-Wayland 现有手写子集解析器
- **前置**：Phase 0/1 完成（`make test-compat` 十四项全绿，commit c271c54）

---

## 1. 结论摘要

**可行，且成本低于预期**：解析器对 fvwm/X11 的**运行期**依赖只有
**10 个外部符号**；用「上游全头文件 + stub config.h + 小 shim」即可在
无 FVWM 进程、无 X 服务器的环境下编译并解析真实 NsCDE 脚本。已在
`/tmp` 原型验证：ActionForm 解析结果 `title=Question size=400x134
objects=6`。

**推荐方案**：vendor 解析器源码与所需头文件 → meson 直接编译**上游预生成**
的 `script.c`/`scanner.c`（保留 bison/flex 重新生成的可选项）→ compat
提供 `config.h` 与 9 个符号的 shim 库 → 分阶段把执行引擎从「行数组」
迁移到 fvwm3 的 `Bloc/Instr` 表。

---

## 2. 源码与生成物规模

| 文件 | 行数 | 角色 |
|---|---|---|
| `script.y` | 864 | bison 语法源（含 `Init*`/`AddCom` 等构建函数） |
| `scanner.l` | 187 | flex 词法源 |
| `script.c` | 3,421 | 上游预生成（bison 2.3）；**建议直接编译** |
| `script.h` | 272 | 预生成 token/接口头 |
| `scanner.c` | 2,930 | 上游预生成（flex） |
| `libyywrap.c` | 6 | `yywrap` 桩 |

`script.y` 自身定义了解析期构建逻辑（`InitVarGlob`/`InitVar`/`AddCom`/
`InitCase`/`SetVar` 等），**不依赖 Instructions.c**；指令执行表
（`TabCom`/`TabFunc`）属于运行期，后续迁移时再接入。

---

## 3. 头文件依赖与裁剪（实测）

### 3.1 直接 include

- `script.y`：`config.h`、`types.h`、`libs/FGettext.h`、`libs/log.h`
- `scanner.l`：`config.h`、`script.h`、`types.h`、`libs/Parse.h`
- `types.h` → 9 个 fvwm 头：`fvwmlib.h`、`Module.h`、`Picture.h`、
  `PictureUtils.h`、`PictureGraphics.h`、`Colorset.h`、`Flocale.h`、
  `Rectangles.h`、`fsm.h`、`ftime.h`，以及 **X11 核心头**
  （Xlib/Xutil/Xproto/Xatom/keysym、cursorfont）。

### 3.2 实测结论

- 系统已具备 `x11`、`xft`、`freetype2`、`fontconfig` 开发头
  （pkg-config 可用）；**`Xcursor` 开发头缺失**（本机未装
  libXcursor-devel），通过不定义 `HAVE_XCURSOR` 规避（解析器不使用）；
- 复制上游 `libs/*.h`（75 个）后，生成物在 `-fsyntax-only` 下**零错误**；
- 运行期不调用任何 Xlib/Picture/Flocale 函数（仅结构体定义与声明被
  引用），因此无需链接完整 libfvwm3。

### 3.3 stub `config.h`（原型实测可用）

```c
#ifndef COMPAT_CONFIG_H
#define COMPAT_CONFIG_H
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define HAVE_XFT 1
#define HAVE_XRENDER 1
#define HAVE_XRANDR 1
#define HAVE_XPM 1
#define HAVE_SHAPE 1
#define LOCALEDIR "/usr/share/locale"
#endif
```

（不定义 `HAVE_XCURSOR`；`HAVE_XRANDR` 需要系统 libXrandr 头，本机具备。）

---

## 4. 外部符号清单（`nm -u` 实测，去除 libc）

| 符号 | 来源 | compat 提供方式 |
|---|---|---|
| `fxcalloc` / `fxmalloc` / `fxrealloc` / `fxstrdup` | `libs/safemalloc.h` | shim（calloc/malloc/realloc/strdup；注意 `fxrealloc(void*, n, size)` 三参语义） |
| `FGettextInit` / `FGettextSetLocalePath` | `libs/FGettext.h` | shim（no-op；后续接 `.mo`） |
| `FGettext` / `FGettextCopy` | 同上 | shim（原样返回/strdup；Phase 3 接 gettext） |
| `fvwm_debug` | `libs/log.h` | shim（vfprintf 到 stderr） |
| `AllocColorset` | `libs/Colorset.h` | shim（no-op；解析器只登记编号，色表由 compat 提供） |
| `GetNextToken` | `libs/Parse.h` | 直接编译 **vendor `libs/Parse.c`**（另需 `CopyString` → 编译 `libs/Strings.c`） |
| `ScriptName` | 全局 | 由 compat 定义（脚本名） |
| `numligne` | scanner 定义 | 无需提供 |
| `yylex`/`yylval`/`yywrap` | parser/scanner 互连 | 链接两个生成物 + `libyywrap.c` 即解决 |

**原型验证命令（/tmp/parser-probe，已成功）**：

```
cc -c script.c scanner.c Parse.c Strings.c shim.c harness.c ...
./probe ActionForm   →   title=Question size=400x134 objects=6
```

---

## 5. 推荐构建接入方案

### 5.1 目录布局（Phase 2 落地时）

```
compat/
  parser/
    include/config.h        # 上述 stub（feature 宏）
    shim.c                  # 9 个符号的实现（后续逐步替换为真实实现）
    parser-entry.c          # parse_script_file(): InitVarGlob + yyin + yyparse
    meson.build
  vendor/fvwm3/
    FvwmScript/             # 已 vendor（含预生成 script.c/scanner.c）
    libs/                   # 已 vendor 子集；补：全部 *.h + Parse.c/Strings.c/safemalloc? 
```

vendor 补充策略：**只补头文件 + `Parse.c`/`Strings.c`**（符号表证明足够），
不引入 `Picture*.c`/`Flocale.c` 等实现。

### 5.2 meson

- **默认编译预生成 `script.c`/`scanner.c`**：保证与上游字节一致、构建无
  bison/flex 版本依赖；
- **可选 `-Dregenerate-grammar=true`**：`custom_target` 调用 bison/flex
  从 vendor `script.y`/`scanner.l` 生成到 build 目录（构建机已有
  bison/flex）；两种产物接口一致；
- 链接：`compat-parser` 静态库（script.o/scanner.o/Parse.o/Strings.o/
  libyywrap.o/shim.o），供 `fvwmscript-wl` 追加依赖；
- 头文件搜索路径：`compat/parser/include`（config.h）+
  `compat/vendor/fvwm3/libs`（fvwm 头）+ `compat/vendor/fvwm3/FvwmScript`。

### 5.3 解析入口

```c
/* compat/parser/parser-entry.h */
int compat_parse_script(const char *path, const char *script_name);
/* 内部：InitVarGlob(); yyin=fopen(path); yyparse(); 校验 scriptprop/nbobj */
```

曝光给 `fvwmscript-wl` 的数据：`scriptprop`（窗口属性）、`tabobj`/`nbobj`
（控件）、`TabIObj`/`TabCObj`（case/指令块）。原型已证明这些全局在解析后
可直接读取。

---

## 6. 执行引擎迁移（Phase 2 后半 → Phase 3）

当前 `fvwmscript-wl` 使用行数组 + 手写解释器（Phase 1 成果，行为已被
十四项测试锁定）。迁移分三步，保证始终可回退：

1. **双解析（2a）**：生成解析器只做**校验与统计**（对象数/case 数/
   指令数），与手写解析结果对比，14 项测试保持绿；
2. **执行切换（2b）**：以 `Bloc/Instr` 表替代行数组；`exec_script_statement`
   改为按 `Bloc->TabInstr[i].Type` 分派（`TabCom` 表由 compat 实现，
   现有命令/函数语义不变）；`Init`/事件块统一走 Bloc；
3. **全控件（2c）**：补齐 List/Menu/PopupMenu/H·VScrollBar/Dipstick/
   MiniScroll/SwallowExec 等控件（Phase 2/3 主体）。

风险控制：每一步保留旧解析器开关（构建选项或环境变量），14 项验收
+ 39 脚本冒烟矩阵（Phase 3 起）作为回归门。

---

## 7. 风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| `types.h` 拖入全套 fvwm/X11 头，平台差异（Xcursor 缺失等） | 🟡 中 | stub config 控制 feature 宏；头文件全 vendor；不链接 X11 实现 |
| 预生成解析器与 bison/flex 版本耦合（上游 bison 2.3） | 🟢 低 | 默认用预生成物；可选重新生成并用测试对比 |
| 与现有解释器的全局符号冲突（`ScriptName`/`nbobj`/`tabobj` 等） | 🟡 中 | 解析器编译为独立静态库并仅经 `compat_parse_script()` 暴露；迁移 2b 时统一到 Bloc |
| `InitVarGlob` 等构建函数与手写结构双份状态 | 🟡 中 | 2a 阶段双解析只读对比，不共享可变状态；2b 移除手写解析 |
| gettext/Colorset shim 语义差异 | 🟢 低 | shim 先按英文回退；Phase 3 接真实 catalog/色表 |
| 脚本语言边缘语法与手写解析器不一致 | 🟡 中 | 39 脚本分别用两套解析器跑解析对比（对象/块计数） |

---

## 8. 下一步（Phase 2 实施项）

| # | 工作项 | 验收 |
|---|---|---|
| P2-1 | vendor 补头文件（libs/*.h 全量）+ `parser/` 骨架（config.h/shim/入口）+ meson `compat-parser` | `compat-parser` 构建通过 |
| P2-2 | 14 项测试下运行双解析对比（39 脚本解析统计工具） | 解析统计与手写一致或差异有清单 |
| P2-3 | 执行引擎切到 Bloc（P2-2 稳后） | 14 项全绿 + 39 脚本启动数提升 |
| P2-4 | 全控件移植（List/Menu/ScrollBar/Dipstick 等） | 控件级验收 + 冒烟矩阵扩展 |

**Phase 2 门槛**：生成解析器成为唯一解析路径；39 脚本全部可解析、
冒烟矩阵 ≥ 20 脚本可启动（全量交互留 Phase 3）。

## 9. P2-1 实施结果（2026-11-26，已完成 ✅）

**落地内容**：

- **vendor 补全**：`compat/vendor/fvwm3/libs/` 现含上游全部 75 个 `.h`
  + `Parse.c`/`Strings.c`（UPSTREAM.md 已更新）；
- **`compat/parser/`**：
  - `include/config.h`：stub（HAVE_XFT/XRENDER/XRANDR/XPM/SHAPE/
    STRINGS_H，不含 XCURSOR）；
  - `shim.c`：fxcalloc/fxmalloc/fxrealloc/fxstrdup、FGettext*、
    fvwm_debug、AllocColorset、`ScriptName`；
  - `parser-entry.[ch]`：`compat_parse_script(path, name, result)` →
    `InitVarGlob` + `yyin` + `yyparse`，返回标题/尺寸/对象数；
  - `probe.c`：`compat-parse-probe` 命令行；
  - `meson.build`：静态库 `compat-parser`（上游预生成 script.c/scanner.c
    + libyywrap + Parse.c + Strings.c + shim + entry），依赖
    freetype2/fontconfig，`-D_GNU_SOURCE`；已挂入 `compat/meson.build`。
- **验收**：`compat/test/p2-1-parser.sh`（已入 `make test-compat`）。

**实测结果**：

```
ActionForm:  ok=1 title='Question' size=400x134 objects=6
InputForm:   ok=1 title='User Input Required' size=320x124 objects=7
ExecDialog:  ok=1 title='Execute a command ...' size=386x174 objects=8
全部 39 脚本：parsed=38, rejected=1
```

**发现（vendor 脚本缺陷）**：`DefaultApps` 在真实语法下于第 22 行报
syntax error——`GetOutput {awk '/…/{print $3; exit}' …}` 的内层 `{`/`}`
违反 fvwm3 的 gstr 规则（`script.y` 词法不允许字符串内嵌花括号），
**真实 FVWM 同样会拒绝该脚本**。该文件作者为 Wenyin Root（非上游原始
脚本），应视为 NsCDE 侧待修数据；本次不改 vendor，记录于验收脚本与
P2-2 差异清单。

**下一步（P2-2）**：用生成解析器与手写解析器对比 39 脚本的
对象/块/指令统计，形成差异清单；随后 P2-3（执行引擎切 Bloc）。

## 10. P2-2 实施结果（2026-11-26，已完成 ✅）

**工具**：`compat/test/p2-2-dual-parse.sh`

- 生成侧：`compat-parse-probe` 输出 `objects=N widgets=id:type:cases:dos,…`
  （stats 走 `compat_format_stats()`，递归统计 If/Loop/While 子块中的
  Exec/Do 指令）；
- 手写侧：`NSCDE_WLV_PARSE_STATS=1` 钩子（fvwmscript-wl 解析后直接输出
  同格式并退出）；
- 对比字段：对象数、每控件 `id:类型:case 数:Do/Exec 数`（含归属）。

**结果**：

```
summary: total=39 matched=20 trunc=18 semantic=0 gen_rejected=1
```

| 类别 | 数量 | 说明 |
|---|---|---|
| 完全一致 | 20 | 全部 ≤16 控件的脚本（含 ActionForm/InputForm/ExecDialog） |
| 截断差异 | 18 | 手写解析器 `MAX_WIDGETS=16` 上限；前 16 控件逐字节一致，无任何语义差异 |
| 语法拒绝 | 1 | `DefaultApps`（第 22 行 awk 内嵌花括号，真实语法拒绝） |
| 语义差异 | **0** | 对比字段上生成解析器与手写解析器一致 |

**截断脚本清单（18）**：BackdropMgr、ColorIntegrationDialog、ColorMgr、
FontMgr、GeometryMgr、GWMOptions、ModifyColor、NProcMgr、PointerMgr、
StyleMgr、SubpanelMgr、SubpanelSettings、Sysinfo、WindowMgr、WSM、
WSM-6、WSM-8、WsPgMgr。

**结论与影响**：

1. 生成解析器覆盖更多控件（最高 WindowMgr 56 个对象），手写解析器
   的 16 控件上限是最大结构性差距——**P2-3 切换后自动消除**；
2. 两套解析器在支持的范围内语义一致（对象/类型/case/Do 归属），
   P2-3 的执行切换风险低；
3. `DefaultApps` 应作为 NsCDE 数据修复项（非解析器问题）。

**下一步（P2-3）**：执行引擎从行数组切到 `Bloc/Instr` 表（保留旧路径
开关），以本工具 + 十四项功能验收为回归门。

## 11. P2-3 实施结果（2026-11-26，已完成 ✅）

**架构（Bloc → 语句桥接）**：

- `fvwmscript-wl` 链接 `compat-parser`；新增 `parse_script_fvwm()`：
  调用生成解析器后，把 `tabobj`/`TabCObj`/`TabIObj` 建成运行时控件模型
  （含全部对象），并把 `Bloc/Instr` 表**逐条翻译为源级语句行**
  （`repr_bloc_to_lines`），交由既有解释器执行——Init、事件 case、
  SendSignal/Key/Do 全部由 Bloc 表驱动；
- 参数解码：变量 ID（`TabNVar/TabVVar`）、常量（`+200000`）、函数
  marker（`-150000+code`，按函数签名消费嵌套参数）、比较符
  （`-250000+id`）、SingleClic/DoubleClic（199999/199998）；字符串常量
  以 `{}` 保护；命令参数以空格分隔，Do/Set 保持无分隔拼接（fvwm 语义）；
- 容量：`MAX_WIDGETS=16 → 128`（全部 39 脚本最大 56 对象）、
  `MAX_CASES=8 → 16`（FontMgr widget 101 有 10 个 case）；
  `struct state` 改为静态存储；
- **回退开关**：`NSCDE_WL_PARSER=hand` 使用旧手写解析器；
  `NSCDE_WLV_PARSE_STATS` 强制手写路径（供 P2-2 对比）。

**验证**：

- 全部 Phase 0/1 功能验收在 fvwm 引擎下通过（十七项，含两个 gate）；
- P2-2 复跑：`matched=37 known=1 trunc=0 semantic=0 gen_rejected=1`
  ——16 控件截断完全消除；唯一已知差异为 `StyleMgr` 第 ~663 行
  `Do {... PlaceAgain` **缺右花括号**（生成语法按 gstr 换行规则接受，
  手写解析器严格导致丢 Widget 35，vendor 数据缺陷，已记录）。

**残余与后续**：

1. `Loop`/`While`（type 15/16）暂未桥接（脚本中少量使用，日志告警）；
2. 桥接层是源级翻译；原生 Bloc 解释器（直接按 `TabCom` 分派）留待
   Phase 3 与指令全覆盖一起做；
3. `DefaultApps`/`StyleMgr` 两处 vendor 脚本缺陷应由 NsCDE 数据侧修复。

**Phase 2 门槛状态**：解析器已由生成实现接管（默认），39 脚本解析
37 匹配 + 1 已知缺陷 + 1 语法拒绝；全控件移植（P2-4）与 39 脚本启动
冒烟矩阵为下一步。

## 12. P2-4 实施结果（2026-11-26，已完成 ✅）

**控件移植**（渲染 + 基础交互）：

| 控件 | 实现 |
|---|---|
| `List` / `Menu` | 选项按 `\|` 分割逐行渲染；选中行高亮；点击按行号更新 `value` |
| `RadioButton` | 圆形单选钮 + 选中实心点；点击置 1 并发 `SingleClic` |
| `PopupMenu` | 按钮 + 下箭头 + 当前选项文本；点击发 `SingleClic`（弹出列表交互留 Phase 3） |
| `HScrollBar` / `VScrollBar` | 轨道 + 按 `value/value_min/value_max` 比例定位的滑块；点击按比例更新 value |
| `HDipstick` / `VDipstick` | 带浮雕刻度的进度条 |
| `MiniScroll` | 复用垂直滚动条渲染/交互 |
| `SwallowExec` | 占位框 + `(swallow)` 文本（跨进程嵌入协议级不可行，按方案 C1 留面板宿主） |

同时：生成解析器模型补齐 `value2/value3 → value_min/value_max` 映射；
新增 `NSCDE_POC_AUTOEXIT_MS` 测试钩子（定时干净退出）。

**39 脚本启动冒烟矩阵**：`compat/test/scripts-smoke.sh`

- 单一 headless labwc 会话、沙箱 HOME、每脚本 `AUTOEXIT=700ms`；
- 判定：模块完成 handshake 且窗口 ready（或 Init 中干净 Quit）；
- 结果：**`smoke: total=39 window=39 quit_in_init=0 failed=0`**
  （DefaultApps 经手写解析器回退后同样正常启动）。

**Phase 2 门槛评估**：

- ✅ 生成解析器为默认解析路径（唯一例外 DefaultApps 因 vendor 语法
  缺陷回退手写解析器，修复脚本后即可移除回退）；
- ✅ 39 脚本全部解析/启动（38 由 fvwm 解析器、1 由回退路径）；
- ✅ 冒烟矩阵 ≥20 脚本启动 → 实际 39/39；
- 残余：`Loop/While` 未桥接、PopupMenu 弹出交互、原生 TabCom 分派、
  两处 vendor 脚本缺陷（DefaultApps/StyleMgr）——均不阻塞进入 Phase 3。

**下一动作（Phase 3）**：FrontPanel 宿主 + applet 进程内 wl_subsurface
嵌入（C1 方案）、命令全覆盖（Restart/Style/Read/PipeRead 等）与
39 脚本交互级回归。
