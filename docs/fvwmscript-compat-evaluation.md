# NsCDE FvwmScript 生态 → Wayland（labwc）完整移植实施方案评估

- **日期**：2026-11-26
- **状态**：评估 + 两轮 grilling 审核完成，11 项决议收敛（见 §13），待 Phase 0 PoC
- **调研对象**：
  - fvwm3 @ `b7c2ccf5f`（`/home/zemi/MyWork/fvwm3`）
  - labwc @ `4d5f9cb8`（0.20.3 + 18 commits，`/home/zemi/MyWork/labwc`）
  - NsCDE 工作树（`/home/zemi/MyDev/NsCDE`）
- **前置文档**：`docs/wayland-port-plan.md`（旧 Python 移植记录，R1-R23；其协议实测结论仍有效）

---

## 0. 执行摘要

| 判据 | 结论 |
|---|---|
| 总体可行性 | ✅ **可行**。FvwmScript 对宿主的全部运行时依赖仅 6 项，均可用户态合成或协议翻译 |
| labwc 改动量 | **0 行，不需要 fork**（推荐路线下） |
| 旧代码改动量 | 39 个 FvwmScript 脚本（26,724 行）+ bison/flex 语法源（1,051 行）**零改动**；重写集中在窗口/渲染后端，约 5-7k 行 C |
| 推荐架构 | 独立会话守护 `fvwm-compatd` + 双形态库 `libfvwmscript`（对话框独立进程 / applet 进程内 wl_subsurface） |
| 工作量估算 | **11-16 周**（单人，含联调与验收） |
| 最大风险 | FvwmScript 窗口层与 X11 事件模型的耦合深度（重写主体）；Swallow 只能行为级等效 |
| 附带收益 | 旧方案两个「已知限制」（WSM 高亮同步、每桌面壁纸）经源码核实大概率是误判，本方案可恢复 |

---

## 1. 背景与目标

### 1.1 问题定义

NsCDE 本质是基于 FVWM 写好的集成方案：fvwmconf 配置体系 + FvwmButtons 前面板
+ FvwmScript 脚本 GUI（Style Manager、WSM、applet、对话框）+ FVWM 模块通信。
目标不是「复刻样式」，而是**造一个 FVWM 兼容层，让整个 FvwmScript 生态原样
运行在一个 Wayland 合成器（labwc）上**。

### 1.2 硬性约束（用户决策）

1. **禁止 Xwayland**：一切 Wayland 原生，不运行任何 X11 客户端代码；
2. **不改和尽量少改旧代码**：NsCDE 脚本零改动；fvwm3 的语法/指令层尽量原样；
3. **不用 Python/PyGTK**：旧 panel.py/stylemgr.py/tray.py 路线已废弃删除；
4. **labwc 改动大则独立维护 fork**：本评估的核心量化对象；
5. **完全独立（Q3 决议）**：NsCDE 脚本/配置/工具链全部 vendor 进本仓库，
   **运行时不读取系统已安装的 NsCDE 数据**，会话可独立部署。

### 1.3 范围

- **在内**：39 个静态 FvwmScript 脚本 + 3 个生成器（GWM/Splash/Notifier）的
  运行兼容；FrontPanel（FvwmButtons + Swallow）宿主；FVWM 模块协议与命令通道；
  Colorset 主题链；InfoStore。
- **不在内**：fvwm 完整窗口管理器功能（由 labwc 承担）；X11 应用兼容；
  FvwmPager/FvwmIconMan 等独立模块的完整移植（按需提供替代或降级）。

---

## 2. 调研事实基础

### 2.1 fvwm3 FvwmScript 架构

**源码规模**（`modules/FvwmScript/`）：

| 部分 | 行数 | 性质 |
|---|---|---|
| `FvwmScript.c` | 1,480 | 主程序/事件循环/窗口（X11 耦合核心） |
| `Instructions.c` | 1,957 | 28 指令 + 27 函数 + 6 比较器（逻辑层） |
| `script.y` / `scanner.l` | 864 / 187 | bison/flex 源（生成物 script.c 3,421 行、scanner.c 2,930 行） |
| `Widgets/*.c`（15 控件） | 5,564 | PushButton/ItemDraw/CheckBox/RadioButton/TextField/List/Menu/PopupMenu/Rectangle/H·VScrollBar/H·VDipstick/MiniScroll/Swallow |
| 手写合计（不含生成物） | **9,247** | |

**对宿主的 6 项运行时依赖**（完整清单，兼容层的全部工作量边界）：

| # | 依赖 | fvwm3 位置 | 兼容层供给方式 |
|---|---|---|---|
| 1 | 双管道 fd 经 argv[1]/argv[2] 传入（argv[3]=配置路径、argv[4]=window context） | `fvwm/module_list.c:304-342`；模块侧 `libs/Module.c:300-363` | compatd fork 时创建管道并传参，协议原样 |
| 2 | 启动 config dump：`ImagePath`、全部 `Colorset`、`*FvwmScript*` 模块行，以 `M_END_CONFIG_INFO` 结束 | `fvwm/modconf.c:383-417`；解析侧 `FvwmScript.c:245-295` | compatd 解析 NsCDE fvwmconf 合成 `M_CONFIG_INFO` 流 |
| 3 | 窗口列表与事件广播 `M_MAP`/`M_WINDOW_NAME`/`M_RES_NAME`/`M_RES_CLASS` | `FvwmScript.c:1413`；`fvwm/module_interface.c:913` | compatd 用 wlr-foreign-toplevel 翻译 |
| 4 | 模块发来的文本当 FVWM 命令执行（`Do`/`Exec`、`LaunchScript` 均走此通道） | `Instructions.c:983-1019`；`fvwm/module_interface.c:721-773` | compatd 内建 FVWM 命令子集解释器 |
| 5 | `SendToModule` → `M_STRING` 路由（含通配匹配） | `fvwm/module_interface.c:821-873`；接收 `FvwmScript.c:1290-1297` | compatd 内部消息总线 |
| 6 | Swallow：`XReparentWindow` + FVWM 吞并通知 + `M_MAP` 捕获 | `Widgets/Swallow.c:131-219`；`FvwmScript.c:1255-1288` | **唯一撞上 Wayland 协议墙**，见 §5 C 档 |

**协议线格式**（`libs/Module.h:18-120`）：`START_FLAG 0xffffffff` + 4×unsigned long
包头，包体最大 256 ulong；`SendText` 帧 = `[window][len][字符串][ModuleContinue]`
（`libs/Module.c:135-170`）。纯字节流 IPC，无 X11 类型。

**X11 依赖清单**（重写范围）：Xlib 窗口（toplevel + 子窗口树）、override-redirect
弹窗 + `XGrabPointer`（Menu/PopupMenu/下拉）、Xft 字体（经 Flocale，`libs/Fft.c`）、
Xrender、XPM/PNG/SVG 图标（`libs/PictureImageLoader.c:86-92`）、脚本间 X Selection
（`Instructions.c:1752-1800`）、cut buffer 剪贴板（`FvwmScript.c:1112-1135`）。
fvwm3 全仓库无任何 Wayland 代码或后端抽象层。

### 2.2 labwc 能力边界

版本 0.20.3+18（2026-11-23 HEAD）。**提供**：

- windowRules：`identifier`/`title`/`type` 匹配（大小写不敏感 glob，AND），规则内
  嵌套任意 action，`ON_FIRST_MAP` 一次性执行（`docs/labwc-config.5.scd:1474-1543`；
  `src/window-rules.c:48-57`）；定位用 `MoveTo` action；属性有 `skipTaskbar`、
  `serverDecoration`、`fixedPosition`、`ignoreFocusRequest`、`skipWindowSwitcher`；
  pin 用 `ToggleOmnipresent` action。
- ext-workspace-v1：**每个配置的 workspace 一个 handle（带 ACTIVATE），切换时旧
  handle `set_active(false)`、新 handle `set_active(true)`**（亲核
  `src/workspaces.c:403-406,464-465,516`）；该实现自 0.20.0 引入（`647e9b76`）。
- wlr-foreign-toplevel：activate/close/fullscreen（`src/foreign-toplevel/wlr-foreign.c:43-58`）。
- layer-shell v4：exclusive zone 直接收缩 usable_area（`src/layers.c:44-118`）。
- 进程控制：SIGHUP 重载 / SIGTERM 退出 / `--reconfigure` / `--exit` / `--socket`。

**明确没有**：IPC（README:93-95 明示拒绝 dbus/sway 式 IPC）、插件/模块 API、
窗口 swallow/reparent、tray、逐边边框颜色（SSD 边框四边同色，
`src/ssd/ssd-border.c:35-55`）；项目哲学拒绝专有扩展接口
（`docs/labwc-philosophy.7.scd:59-60`）。

### 2.3 NsCDE 依赖图谱

- **脚本总量**：39 静态 + 3 生成器，共 26,724 行；启动包装
  `lib/fvwm-modules/FvwmScript.in`（含 X11 专有 LD_PRELOAD，Wayland 下废弃）。
- **Swallow 仅 5 处**（`data/fvwm/FrontPanel.fvwm3.fvwmconf`）：pclock（C 程序）、
  MonthDayApplet、CheckMailApplet、WSM 变体（运行时 WSM/WSM-2/4/6/8 之一）、
  FpLite。**运行时仅 4 个 FvwmScript applet 被吞**，其余 31 个脚本全是独立对话框。
- **SendToModule 共 203 处**，目标只有：FvwmScript 自身/兄弟实例、FvwmButtons
  （FrontPanel/NsCDE-SubpanelN）、生成的 tmp/GWM。**无 SendReply；不依赖
  nscde_fvwmclnt 的模块消息**（它只在 DefaultApps 的 shell 里被调用）。
- **`Do {…}` 共 817 处**，命令覆盖：`Exec`/`Module`/`ModuleSynchronous`/`KillModule`/
  `Restart`/`Read`/`PipeRead`/`InfoStoreAdd·Remove`/`EnvMatch`/`WindowId`/`Pick`/
  `Current`/`DesktopName`/`GotoDesk`/`Schedule`/`Next`/`Refresh`/`MenuStyle`/
  `ClickTime`/`CursorStyle`/`StickAcross*`/`WarpToWindow` 等。
- **`GetOutput` 841 处**（popen 取 shell 输出）；脚本间 IPC 走
  `LaunchScript`/`SendToScript`/`ReceivFromScript`。
- **Colorset 引用 34 个编号**；默认窗口 Colorset 22、applet 23、WSM 52；
  动态定义 58-69（ModifyColor/集成对话框/ColorMgr 预览 61-68）。
- **图标**：脚本直接引用 64 个路径，XPM 为主（`data/icons/NsCDE/` 781 文件）。
- **gettext**：639 处 `LocaleTitle`，依赖 FvwmScript 的 gettext 支持与 .mo catalog。
- **FVWM 专有点**：`Restart`（KeyboardMgr/WsPgMgr/SysActionDialog）、
  `Style *` 写文件后重启（WindowMgr）、`EwmhBaseStruts`（FrontPanel）、
  `xset`/`xmodmap`/`xrdb`（Beep/PowerSave/Pointer/KeyboardMgr）、
  `FvwmPager -transient`（WSM 右键）。

---

## 3. 兼容矩阵：三层 + 一个特殊层

| 层 | 兼容对象 | 「不改旧代码」可达程度 |
|---|---|---|
| 1 脚本层 | 39 个 FvwmScript 脚本、生成器产物 | **零改动可承诺**（解释器语义逐一对齐） |
| 2 模块层 | FvwmScript/FvwmButtons C 源码 | 语法/指令/逻辑层原样；**X11 窗口层必须重写**（无 Xwayland ⇒ Xlib 无宿主） |
| 2.5 容器层 | FvwmButtons Swallow | 协议级不存在；**行为级等效**（同客户端 wl_subsurface，见 §5 C1） |
| 3 配置/服务层 | fvwmconf、FrontPanel.actions、Colorset、InfoStore | 数据文件零改动读取；FVWM 命令语义由 compatd 解释器翻译 |

**核心矛盾的定量表述**：「Wayland 原生」与「不改旧代码」仅在第 2 层的窗口/
渲染后端冲突。因此移植策略 = **改动全部集中于窗口后端，接口边界与原 Xlib
调用一一对应**；语言层与脚本保持 fvwm3/NsCDE 原文件不动。

---

## 4. 候选路线对比与裁决

| 路线 | 内容 | labwc 改动 | 评价 |
|---|---|---|---|
| **A** | Fork labwc，合成器进程内建 FVWM 服务（fd 握手/config dump/命令执行） | 大（且需长期 rebase 上游） | 集成度最高但维护成本最高；上游哲学抵触专有扩展，排除 |
| **B（推荐）** | 独立 `fvwm-compatd` 守护 + `libfvwmscript` 移植库，labwc 原样 | **0 行** | 兼容层只消费公开协议；labwc 可随上游升级 |
| C | Fork fvwm3 换 Wayland 后端 | — | fvwm3 官方 issue #970 已判定「much harder/impossible」并关闭；仓库无任何后端抽象层，排除 |

**裁决：路线 B。**「通过一个 Wayland 合成器完整兼容」由「原样 labwc + 会话级
兼容守护」实现，不需要把兼容逻辑塞进合成器进程。

---

## 5. labwc 改动量分档与 fork 判据

| 档 | 内容 | labwc 改动 | 手段 |
|---|---|---|---|
| A | 31 个对话框类脚本 | **0 行** | libfvwmscript 对话框形态：独立进程 + xdg-shell |
| B | FVWM 命令通道翻译 | **0 行** | foreign-toplevel / ext-workspace / rc.xml 重生成 + SIGHUP / wtype |
| C1（推荐） | FrontPanel 宿主 + Swallow | **0 行** | applet 与面板宿主**同进程**，wl_subsurface 嵌入 |
| C2（应急） | 假嵌入 | 0 行 | applet 为无装饰 toplevel，windowRules `MoveTo`+`fixedPosition`+`skipTaskbar` 叠在 layer-shell 保留区；焦点/切换细节有风险 |
| C3 | 真·跨进程窗口嵌入 | **数百~千行（fork）** | wlr_scene 重挂 + 输入路由 + 生命周期管理；抵触上游哲学，不推荐 |

**fork 触发条件**：仅当 C1 实测被否决且 C2 的焦点/切换行为不可接受时。
评估结论是不会触发，依据是 §2.3 的事实：Swallow 对象总共 5 个、其中 4 个是
FvwmScript 实例（可同进程库化），pclock 本来就必须重写（Wayland 原生下无 X11
程序存活空间）。

### C1 嵌入原理（关键设计）

Wayland 禁止**跨客户端**窗口重挂，但 `wl_subsurface` 在**同一客户端内**合法：
面板宿主进程持有一个 layer-shell surface（底部、exclusive zone=79px），
4 个 applet 的 widget 树作为该 surface 的 subsurface 渲染——像素级精确嵌入，
`Swallow` 退化为库内函数调用，脚本零改动。pclock 指针几何已有移植先例
（旧方案 R15 的 Cairo 公式），照搬到 C。

---

## 6. 推荐架构详设

### 6.1 总体结构

```
登录管理器 → nscde-wayland(bash) → labwc -C <conf>（原样）
                                      │
        fvwm-compatd（会话守护）       │ 公开协议/信号
        ├─ 模块孵化：fork + argv 双管道 fd（复刻 module_list.c 握手）
        ├─ 配置供给：解析 vendor 的 fvwmconf → M_CONFIG_INFO 流
        │   （ImagePath/Colorset/*FvwmScriptPath/DefaultFont/
        │   DefaultColorset/DefaultCursor）
        ├─ 命令解释器：FVWM 命令子集（§6.4 映射表）
        ├─ 事件桥：foreign-toplevel → M_MAP/M_WINDOW_NAME/M_RES_*；
        │   ext-workspace → M_NEW_DESK（WSM 高亮同步 + 每桌面壁纸）
        ├─ InfoStore：键值库（启动扫 NsCDE.conf 的 InfoStoreAdd 行）
        └─ 面板宿主：解析 FrontPanel.actions/Subpanels.actions，
            layer-shell 底板 + 4 个 in-process applet（libfvwmscript）
                 │
        libfvwmscript（C，fvwm3 FvwmScript 移植）
        ├─ 保留：script.y/scanner.l/Instructions.c/控件逻辑
        ├─ 重写：窗口层 → wayland-client + xdg-shell；绘制 → cairo；
        │   字体 → Pango；图标 → gdk-pixbuf（原生读 XPM）
        ├─ 对话框形态：独立进程，讲真实模块协议（fd 管道）
        └─ applet 形态：库被面板宿主 dlopen/链接，subsurface 渲染
```

### 6.2 X11 → Wayland 映射表（窗口层重写范围）

| 原机制（fvwm3 位置） | Wayland 对应 |
|---|---|
| toplevel `XCreateWindow` + WM_PROPERTIES（`FvwmScript.c:481-531`） | xdg_toplevel（app_id=脚本名，供 windowRules 匹配） |
| widget 子窗口树（`Widgets/*.c`） | 单 surface 内 cairo 绘制（控件即绘制区域，不再建子窗口） |
| override-redirect 弹窗 + `XGrabPointer`（Menu/PopupMenu） | xdg_popup + grab |
| 脚本间 X Selection（`Instructions.c:1752-1800`） | compatd 内部 IPC（unix socket；同进程时直接路由） |
| cut buffer / XA_PRIMARY 剪贴板 | wlr-data-control |
| Xft 字体（Flocale） | Pango（`xft:` 描述串 → Pango font description 映射） |
| XPM/PNG 图标 + alpha | gdk-pixbuf（XPM 原生支持，零转换） |
| `XReparentWindow`（Swallow） | wl_subsurface（仅 C1 同客户端路径） |
| `GetOutput` popen / `WriteToFile` / `Key` 绑定 | 原样保留（无 X11 依赖） |

### 6.3 模块协议供给细节

- 握手：compatd `fork()` → 建 `fvwm_to_app`/`app_to_fvwm` 管道 → fd 编号作为
  argv[1]/argv[2]，argv[3]=配置路径、argv[4]=window context(hex)、argv[6..]=用户参数；
  模块侧 `ParseModuleArgs` 原样工作。
- 启动序列：模块发 `SET_MASK` → compatd 记录掩码；模块发 `Send_ConfigInfo *FvwmScript`
  → compatd 回 `M_CONFIG_INFO` 流（ImagePath → Colorset 全表 → `*FvwmScript*` 行）→
  `M_END_CONFIG_INFO`；模块发 `Send_WindowList` → 回窗口快照；模块发
  `NOP FINISHED STARTUP` → 就绪。
- 运行时：模块写 `Do{...}` 文本帧 → compatd 解释执行；compatd 按掩码推
  `M_STRING`（SendToModule）、`M_CONFIG_INFO`（ChangeColorset 动态刷新）、
  `M_NEW_DESK`（桌面切换）等。

### 6.4 FVWM 命令解释器映射表（按 NsCDE 实测用法）

| FVWM 命令 | compatd 处置 | 保真度 |
|---|---|---|
| `Exec exec …` | posix_spawn | 完全 |
| `Module`/`ModuleSynchronous`/`KillModule` | 孵化/终止模块进程（含 FvwmScript 子脚本 LaunchScript） | 完全 |
| `SendToModule <目标> SendString …` | 消息总线路由（目标=脚本实例/FrontPanel/SubpanelN/GWM） | 完全 |
| `InfoStoreAdd/Remove`、`EnvMatch infostore.*`、`$[infostore.*]` 展开 | 内部键值库 | 完全 |
| `Read`/`PipeRead`（含 `f_ReadCfg`） | compatd 自解析 fvwmconf/fvwmgen 子集 | 完全 |
| `GotoDesk`/`DesktopName` | ext-workspace activate / 名称写 rc.xml + SIGHUP | 高（改名粒度粗） |
| `WindowId`/`Pick`/`Current`/`Next (条件)`/`WarpToWindow` | foreign-toplevel 匹配 + activate | 高 |
| `ChangeMenuStyle`/`MenuStyle`/`ClickTime` | compatd 自身行为参数 | 高 |
| `Restart`（含 `Schedule 320 Restart`） | 重生成 rc.xml + SIGHUP；compatd 重读配置 | 中（FVWM 进程重启语义弱化） |
| `Style *`（WindowMgr 写文件后重启） | FVWM Style→labwc windowRules 映射表；无对应项丢弃并告警 | 中 |
| `EwmhBaseStruts` | 面板 layer-shell exclusive zone | 完全 |
| `StickAcrossDesks/Pages` | ToggleOmnipresent / pages 不支持 | 中（pages 降级） |
| `CursorStyle`、`xset`/`xmodmap`/`xrdb`（Beep/PowerSave/Pointer/KeyboardMgr 部分） | no-op + 警告，或映射到 libinput/sway 等价物 | 低（明确降级） |
| `FvwmPager -transient`（WSM 右键） | wofi 窗口列表或 compatd 自绘迷你 pager | 替代 |

### 6.5 Colorset / 主题链

- 数据来源（Q3/Q8/Q9 决议）：`vendor/nscde/` 内的 `Colorset.fvwmconf` 与
  运行时 `Colorset.fvwmgen`；后者由 vendor 的 `nscde_tools`（colormgr →
  palette_colorgen）原样生成，**不调用系统 NsCDE**；
- 34 个被引用编号全部供给；动态 `Do {Colorset N …}` → 更新内部表 → 向掩码匹配的
  模块广播 `M_CONFIG_INFO`（FvwmScript 主循环原生处理并刷新 widget，
  `FvwmScript.c:1202-1246`）；
- `.dp` 为 16 位/通道 `#rrrrggggbbbb`，取色 `[1:3]/[5:7]/[9:11]`（旧方案 R23 的坑，
  C 实现照此）；Motif 算色沿用 vendor 的 palette_colorgen（819 行纯 stdlib
  Python，已核实无 GTK 依赖），不重写。

---

## 7. 旧代码改动核算

| 组件 | 规模 | 处置 |
|---|---|---|
| NsCDE 39 脚本 + 3 生成器 | 26,724 行 | **零改动**，vendor 到 `vendor/nscde/lib/scripts/`（Q3/Q8） |
| `script.y` + `scanner.l` | 1,051 行 | **零改动**（bison/flex 重新生成即可），vendor 到 `compat/vendor/fvwm3/`（Q2） |
| `Instructions.c` | 1,957 行 | 基本零改动（`SendText` 为纯 write；X Selection 段替换为 IPC 调用） |
| `libs/Module.c`（协议） | — | 保留；若头文件沾 X11 类型则少量 shim |
| `Widgets/*.c`（15 控件） | 5,564 行 | 逻辑保留；`X11base` 绘制层换 cairo，约重写一半 |
| `FvwmScript.c`（主循环/窗口） | 1,480 行 | **重写**（X 事件循环 → wl_display + 定时器融合） |
| Flocale/Xft | — | Pango shim |
| 图标 | 781 个 XPM | **零转换**（gdk-pixbuf），vendor `vendor/nscde/data/icons/` |
| NsCDE.conf / *.actions / WSM.conf / .dp | 数据 | **零改动**，vendor 集中管理（现有 palettes/defaults/icons-src/backdrops-src 归并，Q8） |
| nscde_tools + fontsets + po | 工具/数据 | **原样 vendor**（Q9）；ThemeGtk/SpritesGtk2/themegen 不 vendor |

**净新增/重写代码估算**：窗口层 + 控件绘制 ≈ 4-5k 行；compatd ≈ 3-4k 行；
面板宿主 + pclock ≈ 1-1.5k 行。合计约 **8-10k 行 C**（含复用后的净增量）。

---

## 8. 语义降级清单（不改脚本前提下的诚实边界）

1. `Restart` 与动态 `Style`：FVWM 进程级重启 → rc.xml 重生成 + SIGHUP，粒度变粗；
   `FPGrabFocus`/`PositionPlacement` 等少数 Style 项无 labwc 对应，丢弃并告警。
2. **pages 不迁移（Q4 决议）**：labwc 无 page 概念。compatd 在 InfoStore 固定注入
   `pagematrixX/Y=1`——WSM 脚本零改动自动只渲染桌面行，页按钮自然消失；
   桌面数按用户 WSM.conf（默认 4），**不扩 8**；`GotoPage`/`StickAcrossPages`
   等页命令 no-op + 日志。
3. `xset`/`xmodmap`/`xrdb`/`CursorStyle ROOT`：Wayland 无全局等效，no-op + 警告；
   BeepMgr/PowerSaveMgr/PointerMgr/KeyboardMgr 的对应面板项失效但脚本本体可运行。
4. `FvwmPager -transient`：以 wofi 窗口列表或 compatd 迷你 pager 替代。
5. 窗口边框 Motif 逐边 3D 浮雕：labwc SSD 不支持（四边同色），仅面板/FvwmScript
   内部自绘可全保真——与旧方案相同取舍。
6. SNI 托盘（Q6 决议）：纳入 Phase 4，由面板宿主**新增** StatusNotifierWatcher+Host
   （替代组件，非兼容对象；NsCDE 原来的 stalonetray 是 XEmbed，Wayland 无存活空间）；
   被其他托盘占用时降级为无托盘。实现沿用旧调研 R18 教训：D-Bus 方法回调先
   `invocation.return_value()`，再 `GLib.idle_add` 建代理。

---

## 9. 附带收益：两个旧「已知限制」的平反（Phase 0 已实证）

旧 Python 方案 R16 实测「labwc ext-workspace 只暴露 1 个 workspace」。本次亲核
labwc 源码并做 Phase 0 复测，**根因已定位：旧 `rc.xml.in` 把 `<desktops>` 嵌在
`<core>` 内，而 labwc 只在根级解析 `<desktops>`**（解析器节点名
`name.names.desktops`/`number.desktops`，见 0.20.2 `src/config/rcxml.c`）。
配置被静默忽略 → 始终只有默认 1 个 workspace，与协议实现无关。

修正 `wayland/labwc/rc.xml.in`（`<desktops>` 移到根级）后，headless labwc 0.20.2
实测：**4 个 workspace（One..Four），ACTIVATE capability 正常，activate 请求产生
`state` 事件且 active 索引正确切换**（`compat/test/phase0.sh`）。

由此确认：

- **WSM 高亮真实同步可行**：compatd 监听 ext-workspace → `M_NEW_DESK` 广播，
  WSM 脚本自身的桌面事件分支接管（键盘/滚轮切换同样同步）；
- **每桌面壁纸联动可行**：new_desk → swaybg 换 Desk<N> 壁纸（FvwmBacker 行为
  由 compatd 承接）。

---

## 10. 分阶段实施计划

> 工作量为单人估算，含联调与验收。

### Phase 0 — PoC 可行性验证（2-3 天）

- compatd 最小骨架：fork 孵化一个 FvwmScript-Wayland，完成 fd 握手 +
  config dump（ImagePath/Colorset 22/默认字体）；
- 最小脚本跑通：单窗口 + PushButton + `Do {Exec}`；
- **ext-workspace 复测写成 C 客户端**（wayland-scanner 生成正式 v1 绑定），
  验证 workspace 数量与 active 事件（平反 R16）；该代码直接成为 compatd
  事件桥的第一块（Q10）。
- 环境（Q10）：本机 `/home/zemi/MyWork/labwc` 源码构建 + wlroots headless 嵌套。
- **验收**：按钮点击触发 Exec；收到 ≥4 个 workspace handle 与切换事件。
  任一失败则回到路线选择重新评估。

### Phase 1 — compatd 骨架与 vendor 落地（2-3 周）

- **vendor 落地（Q2/Q3/Q8/Q9）**：`compat/vendor/fvwm3/` 最小子集 +
  `vendor/nscde/` 数据集中（现有 palettes/defaults/icons-src/backdrops-src
  git mv 归并）+ 两份 UPSTREAM.md；
- **构建骨架（Q7）**：`compat/meson.build`（bison/flex/wayland-scanner/
  pkg-config），根 Makefile 增加 wrapper 目标；
- 模块孵化/生命周期、消息总线（SendToModule 通配路由）、InfoStore、
  命令解释器核心（Exec/Module/KillModule/Read/PipeRead/InfoStoreAdd）；
- fvwmconf 子集解析器（Colorset/ImagePath/*FvwmScript*/NsCDE.conf）。
- **验收**：NsCDE 的 ActionForm/InputForm/ExecDialog 三个简单脚本真实运行。

### Phase 2 — libfvwmscript 核心（3-4 周）

- wayland-client 窗口层 + cairo 绘制 + Pango 字体 + gdk-pixbuf 图标；
- 优先控件：ItemDraw、PushButton、Rectangle、TextField、CheckBox、RadioButton
  （NsCDE 用量前六：253/178/54/28/57/25 处）；
- 事件循环融合（wl_display + timer + fd）。
- **验收**：StyleMgr 主面板真实渲染、按钮可启动子管理器。

### Phase 3 — 全控件与脚本间 IPC（2-3 周）

- **前置（P3-1，已落地）：FrontPanel 宿主 + C1 进程内 wl_subsurface
  嵌入**——C1 是整体架构的关键风险点，先于其余 IPC 验证；
- 其余控件（List/Menu/PopupMenu/H·VScrollBar/H·VDipstick/MiniScroll）；
- xdg_popup+grab；LaunchScript/SendToScript/ReceivFromScript（socket 替代 X Selection）；
- gettext 链接与 catalog。
- **39 脚本 headless 冒烟矩阵自本阶段建立**（Q10：启动+截图+关键交互，
  后续每阶段回归）。
- **验收**：ColorMgr/FontMgr/BackdropMgr 全链路（含 LaunchScript 子对话框
  FilePicker/InputForm 往返）。

### Phase 4 — 面板宿主与 applet 嵌入（2-3 周）

- FrontPanel.actions/Subpanels.actions 解析、layer-shell 底板 + exclusive zone、
  20 个 Panel() 子面板；
- 4 个 applet 进程内 subsurface 嵌入 + pclock（C cairo 移植）；
- **SNI StatusNotifierWatcher+Host**（Q6，替代 stalonetray）；
- ext-workspace → M_NEW_DESK（WSM 高亮同步）+ 每桌面壁纸。
- **验收**：FrontPanel 完整复刻（时钟/日历/邮件/WSM/FpLite/子面板/托盘），
  键盘切桌面 WSM 高亮同步。

### Phase 5 — 命令全覆盖与集成（2-3 周）

- §6.4 映射表全量、Restart/Style 链、主题切换全链路；
- 集成进 nscde-wayland 会话（autostart 启动 compatd）、nscde-verify 扩展；
- 39 脚本全量回归矩阵。
- **验收**：39 脚本逐一启动/主要交互通过；Broica↔BlueNight 切换；
  注销回 X11 会话不受影响。

**总计：11-16 周。** 里程碑即上述 6 个验收点，任一阶段可独立交付演示。

**发布与 CI（Q11 决议）**：master 主线推进，Phase 0-5 验收点打
`v0.2.0-p0`…`v0.2.0` 系列 tag（首个兼容层可用版 v0.2.0）；GitHub Actions
用 Fedora 容器跑 meson 构建 + headless 冒烟矩阵。

---

## 11. 风险登记册

| 风险 | 等级 | 对策 |
|---|---|---|
| FvwmScript 窗口层与 X11 事件模型耦合超预期（Selection/cut-buffer/grab 散布） | 🟡 高 | Phase 0/2 早验证；逐事件映射表先行；允许控件绘制层重写比例上浮 |
| Swallow 语义只能行为级等效 | 🟡 中 | C1 已限定范围（仅 5 个对象）；保留 C2 应急；文档明示「完整兼容」不含进程拓扑 |
| ext-workspace 复测推翻平反结论 | 🟡 中 | Phase 0 复测；若仍受限则回退乐观状态（不阻塞主线） |
| FVWM 命令长尾（Occupy/GeometryMgr 的窗口级操作） | 🟡 中 | 按 §6.4 表逐项验收；无对应项告警降级 |
| fvwm3 与 NsCDE（GPLv3）许可证组合 | ✅ 已关闭 | 已核实 FvwmScript/Widgets/libs 全部 **GPL-2-or-later**（21/21 控件文件及 Module.c 等），可与 GPLv3 组合，vendor 保留原许可头即可 |
| vendor 数据与 NsCDE 上游漂移 | 🟢 低 | `vendor/nscde/UPSTREAM.md` 记录来源 commit；同步时 `diff -r` 出报告，人工归并 |
| labwc 上游演进导致协议行为变化 | 🟢 低 | 不 fork、只消费公开协议；发布底线 **labwc ≥ 0.20**（Q10），CI 跟踪版本矩阵 |

---

## 12. 与已废弃 Python 方案的对比

| 维度 | Python/PyGTK 自绘（已删） | 本方案（C 兼容层） |
|---|---|---|
| 覆盖范围 | 仅面板 + 简化 Style Manager；**39 个脚本均未覆盖** | 39 脚本 + FrontPanel + 模块生态全覆盖 |
| 旧代码复用 | 仅数据文件；UI 逐个手绘 | 脚本零改动 + 语法/指令层原样 |
| 维护成本 | 每个管理器都要重写一遍（26.7k 行 UI 规格） | 一次解释器移植，长期受益 |
| 依赖 | PyGObject/GTK3/gtk-layer-shell | wayland-client/cairo/Pango/gdk-pixbuf（C） |
| WSM/壁纸限制 | 乐观状态、无每桌面壁纸 | 待 PoC 确认后均可恢复 |

---

## 附录 A：关键源码索引

- 模块孵化/握手：`fvwm3 fvwm/module_list.c:229-442`；`libs/Module.c:135-363`
- config dump：`fvwm3 fvwm/modconf.c:306-442`
- 命令执行通道：`fvwm3 fvwm/module_interface.c:721-908`
- 协议常量：`fvwm3 libs/Module.h:18-120`
- FvwmScript 主循环/事件：`fvwm3 modules/FvwmScript/FvwmScript.c:1142-1315`
- Swallow：`fvwm3 modules/FvwmScript/Widgets/Swallow.c:100-219`
- 脚本语言：`fvwm3 modules/FvwmScript/script.y:400-700`；`Instructions.c:1891-1956`
- labwc workspace：`labwc src/workspaces.c:213-249,391-426,451-521`
- labwc windowRules：`labwc docs/labwc-config.5.scd:1455-1543`；`src/window-rules.c`
- NsCDE Swallow：`NsCDE data/fvwm/FrontPanel.fvwm3.fvwmconf:192-336`
- NsCDE 模块配置：`NsCDE data/fvwm/Script.fvwmconf:16-19`

## 附录 B：立即行动项

1. Phase 0 PoC（fd 协议 + 最小脚本 + ext-workspace C 客户端复测），2-3 天；
2. vendor 落地（Q2/Q8）：`compat/vendor/fvwm3/` 最小子集、`vendor/nscde/`
   数据集中与现有目录归并，各附 UPSTREAM.md；
3. 构建骨架（Q7）：`compat/meson.build` + 根 Makefile wrapper；
4. 若 PoC 通过，按 Phase 1-5 推进，每验收点打 tag（Q11）。

---

## 13. 审核决议（grilling 两轮，2026-11-26）

审核方式：设计树逐轮审问，frontier 清空后收敛；事实由审核方自行核查，
决策均由用户拍板。两轮共 11 问，全部有决议。

### 13.1 事实核查记录

- **许可证**：fvwm3 `modules/FvwmScript/`（含 21/21 控件文件）与相关
  `libs/`（Module.c/Colorset.c/Picture*）均为 **GPL-2-or-later**
  （如 `FvwmScript.c:8-10`），与 NsCDE GPLv3 兼容；`libyywrap.c` 为 flex
  运行时无附加限制。**风险登记册 GPL 项关闭**。
- **工具链依赖**：`palette_colorgen`（819 行）与 `confset`（111 行）为
  **纯 Python stdlib**；colormgr/fontmgr/backdropmgr/ised/
  generate_subpanels/mkpagemenu/fpexec 及 GWM/Splash/Notifier 生成器为
  **ksh93**；GTK 耦合仅存在于 `ThemeGtk.py`/`SpritesGtk2`（themegen 的
  GTK2 主题生成），不在兼容层必需路径，**不 vendor**。整条
  色板/字体/壁纸管理链零 GTK 依赖。

### 13.2 决议表

| # | 议题 | 决议 | 影响章节 |
|---|---|---|---|
| Q1 | 代码归属 | 本仓库 `compat/`：`compatd/`、`libfvwmscript/`、`panel/` | §4、§10、附录 B |
| Q2 | fvwm3 引入 | vendor 最小子集到 `compat/vendor/fvwm3/`，UPSTREAM.md 记录 `b7c2ccf5f` 与本地改动 | §7、§10 |
| Q3 | 数据供给 | **完全独立**：NsCDE 数据全量 vendor，不读系统安装（用户改推荐） | §1.2、§6.5、§7 |
| Q4 | pages 降级 | InfoStore 注入 `pagematrixX/Y=1`，桌面数按 WSM.conf，**不扩 8** | §8.2 |
| Q5 | FvwmButtons | 不移植 C 源码；新写面板宿主解析 .actions 子集（5 Swallow + 20 Panel()） | §5、§6.1 |
| Q6 | SNI 托盘 | 纳入 Phase 4，新增替代组件（非兼容对象） | §8.6、§10 |
| Q7 | 构建系统 | `compat/` 用 meson，根 Makefile 仅 wrapper，现有逻辑不动 | §10、附录 B |
| Q8 | 数据布局 | `vendor/nscde/` 集中并保留上游相对路径；现有 palettes/defaults/icons-src/backdrops-src git mv 归并；UPSTREAM.md 同步机制 | §7、§10 |
| Q9 | 工具链 | 原样 vendor，声明 ksh93 + python3 依赖；不做 C 化/bash 改写 | §6.5、§7 |
| Q10 | 验证环境 | 本机 labwc 源码构建 + headless；ext-workspace 复测写成 C 客户端（事件桥首块代码）；39 脚本冒烟矩阵自 Phase 3；发布底线 labwc ≥ 0.20 | §10、§11 |
| Q11 | 发布与 CI | master 主线 + Phase 验收 tag（v0.2.0 系列）；GitHub Actions Fedora 容器构建+冒烟 | §10 |

### 13.3 审核结论

- **无阻断项**：唯一协议级障碍（Swallow）已由 C1 同客户端 subsurface 消解；
  唯一许可证疑问已核实关闭；唯一数据独立性问题由 Q3/Q8/Q9 落地。
- **残余风险最高项**仍是 FvwmScript 窗口层重写的工作量不确定性，由
  Phase 0/2 的早期验证与 39 脚本冒烟矩阵对冲。
- 方案进入可执行状态，下一步仅 Phase 0，无其他未决前置。

---

## 14. Phase 0 执行结果（2026-11-26，已完成）

**状态：✅ Phase 0 验收通过，Phase 1 可开工。**

### 14.1 已落地代码

| 路径 | 内容 |
|---|---|
| `compat/proto/` | fvwm3 模块协议库（数据包/文本帧/命名包，字节级兼容） |
| `compat/compatd/` | 会话守护 PoC：模块孵化（argv 双管道 fd）、config dump 合成（ImagePath/39 Colorsets/`*FvwmScript*` 行，含 `$[infostore.*]`/`$[ENV]` 展开与 `Test (EnvMatch)`）、命令解释器（Exec/SendToModule/InfoStore*/Colorset/Schedule/Test/Module/KillModule/LaunchScript 形态）、InfoStore、定时任务 |
| `compat/libfvwmscript/` | `fvwmscript-wl`：Wayland 原生窗口（xdg-shell + shm + cairo + Pango），最小 FvwmScript 语言子集（WindowTitle/WindowSize/Colorset、Widget 属性、SingleClic→Do{}），点击回发命令，`NSCDE_POC_AUTOCLICK` headless 自触发 |
| `compat/tools/wsprobe.c` | ext-workspace-v1 C 客户端（初始状态 + activate 复测） |
| `compat/test/phase0.sh` | headless labwc 端到端验收（4 workspace + activate + compatd 握手 + Do{} 执行） |
| `compat/vendor/fvwm3/` | FvwmScript 全量源码 + 协议库子集（UPSTREAM.md，GPL-2+） |
| `vendor/nscde/` | NsCDE 数据/工具全量（scripts/tools/fvwm/fontsets/defaults/palettes/icons/backdrops/po，UPSTREAM.md） |

构建：`make compat`（meson + ninja）；验收：`make test-compat`。

### 14.2 验收证据

- ext-workspace：4 个 workspace（One/Two/Three/Four），ACTIVATE caps=1，
  `--activate 1` 后 active_index 0→1；
- compatd：收到 `SET_MASK`×2、`Send_ConfigInfo *FvwmScript`、模块
  `NOP FINISHED STARTUP`；下发 ImagePath + 39 个 Colorset；
- fvwmscript-wl：脚本解析（240x84、1 按钮、1 命令）、窗口创建并完成
  configure、`Do {Exec exec sh -c ...}` 回发后 compatd 执行、marker 文件写出；
- `make test-compat` 输出 `RESULT: phase 0 all checks passed`。

### 14.3 Phase 0 发现

1. **R16 根因**：`<desktops>` 被嵌在 `<core>` 内导致 labwc 静默忽略；已修正为
   根级。旧「ext-workspace 单 workspace」结论作废。
2. 模块协议方向性陷阱：模块→fvwm 是「文本帧」流，fvwm→模块是「数据包」流，
   两套 framing 不可混用（PoC 已纠正）。
3. xdg-shell 需处理 `configure_bounds`（v4）等事件，否则 libwayland 直接终止。
4. `Main.fvwmconf` 依赖 `NSCDE_LIBDIR`/`NSCDE_DATADIR`/`NSCDE_ROOT` 等环境变量，
   compatd 必须在解析前注入（vendor 路径），否则 `$[FVWM_SCRIPTDIR]` 展开为空。

### 14.4 Phase 1 进展

- ✅ **第 1 步（2026-11-26）**：compatd 加载真实脚本
  `vendor/nscde/lib/scripts/ActionForm`，完成解析/控件差距定位——
  见 `docs/phase1-actionform-gap-analysis.md`（结构清单、差距矩阵、
  fvwm3 语义确认、P1-1..P1-10 实现清单与验收 gate）。实测期间修复模块
  主循环缺 `wl_display_flush` 导致窗口不显示的问题（截图取证：4 色均来自
  Colorset 22，但 6 控件全按按钮绘制、Init 未执行）。
- 待办：P1-1 块解析器 → P1-2 变量/求值 → P1-3 内建函数 → P1-4 命令集 →
  P1-5 控件（ItemDraw/Rectangle）→ P1-9 事件模型 → P1-10 `--args`；
  vendor 安装规则收尾；随后 InputForm/ExecDialog。
- ✅ **P1-1（2026-11-26）**：块状态机（Init/Property/Case/标签/Begin-End）
  落地；ActionForm 解析出 6 个正确类型控件（ItemDraw×3/PushButton×2/
  Rectangle×1）与 2 条归属正确的 Do 命令（w4:1→`$Action1`、
  w5:1→`$Action2`），`unknown_lines=0`；`NSCDE_WLV_DUMP=1` 可输出解析树；
  Phase 0 验收回归通过。详见差距文档 §8。
- ✅ **P1-2（2026-11-26）**：Init 解释器落地——变量 `$var`/`Set`、表达式
  求值（`{}`/`""`、`$var`、`(函数 …)`、串接）、`GetScriptArgument`/
  `GetOutput`（popen、行/列语义）、`==/<>/<=/>=/< />` 条件、
  If/Then/Else 嵌套、Change*/Hide/Show 指令子集、compatd `--args`；
  ActionForm Init 带参执行成功（$Txt1 经 fold 管道取得 'Proceed'、
  窗口标题 'Demo'、Widget 2 隐藏、按钮标题更新），`make test-compat`
  三项全绿。详见差距文档 §9。
- ✅ **P1-6（2026-11-26，含 P1-7 映射前置）**：控件初始化自动增高
  （PushButton font+12/icon+10/icon+2*(font+10)、ItemDraw font+2/icon、
  icon+title 规则，照 fvwm3 Init*）；Xft→Pango 字体映射与度量、
  ImagePath 图标尺寸探测（gdk-pixbuf + XPM 头回退）；ActionForm 按钮
  96x1→96x35，合成图标用例 40x0→40x32；绘制同步使用脚本字体。
  `make test-compat` 四项全绿。详见差距文档 §10。
- ✅ **P1-8（2026-11-26）**：图标实际绘制——gdk-pixbuf 加载 + 内置 XPM
  解析器回退 + 路径级缓存；`draw_widget_icon` 按 `DrawIconStr` 规则居中
  （按下偏移 1px，图标+文字时文字位于下 3/4）；ActionForm Widget 3 的
  Question 图标显示（双路径截图各 212 个图标像素）；截图+像素双重验收，
  `make test-compat` 五项全绿。详见差距文档 §11。
- ✅ **P1-9（2026-11-26）**：事件与退出语义——事件体保留完整语句并解释
  执行（Do/SendSignal/Quit/Key/If/Else）；SendSignal 投递到目标控件
  case，Quit 等价 exit(0)，Key 绑定（keysym+mods+widget+signal+LastString）
  含 wl_keyboard + xkbcommon 真实按键路径；ActionForm 四条交互实测
  （OK→Action1+Quit、Cancel→Quit、Escape→Quit、Return→仅 Action1）；
  `make test-compat` 六项全绿。详见差距文档 §12。
- ✅ **Phase 1 gate 第 1 步（2026-11-26）**：compatd 加载真实 InputForm，
  差距定位完成 → `docs/phase1-inputform-gap-analysis.md`（IN-1..IN-12：
  TextField 控件/ChangeValue/GetTitle·GetValue、WindowLocaleTitle、
  Hidden 标志、每控件 Colorset、LocaleTitle 参与自动增高、Schedule 真正
  执行、SendToModule alias/M_STRING 入站解析、SendToScript 后置）。实测
  发现 compatd 定时器仅记录不执行、Widget 10 Hidden 未识别导致视觉覆盖。
- ✅ **P1-10（2026-11-26）**：InputForm 属性补齐——WindowLocaleTitle
  写入窗口标题、Hidden 标志生效、每控件 Colorset、LocaleTitle 参与自动
  增高；Widget 10 不再覆盖界面、Widget 1 由 1x1 → 182x25、Widget 2
  colorset=20；新增 `p1-10-attrs.sh`，`make test-compat` 七项全绿。
- ✅ **P1-11（2026-11-26）**：TextField 控件（下沉框/光标/点击聚焦/键盘
  编辑 UTF-8 安全）与 `ChangeValue`/`GetTitle`/`GetValue`；InputForm
  输入框显示 Seed（colorset 20，截图像素校验 bg=6336/light=622）、
  ChangeValue 228→4、键入 SeedTyped 后 OK → `InfoStoreAdd
  inputform.text=SeedTyped`；新增 `p1-11-textfield.sh`，八项全绿。
- ✅ **P1-12/P1-13（2026-11-26）**：compatd `Schedule` 真正执行（走完整
  命令解释器）、模块 alias=脚本基名、入站 M_STRING
  （`SendString <wid> <sig> <text>`）解析并投递、`ChangeColorset`
  （widget 0=主配色）、`LastString` 函数；InputForm 三条 workaround
  链路实测（timer→SendToModule→M_STRING→ChangeColorset 10/2=20），
  独立 Schedule→InfoStoreAdd 用例通过；新增 `p1-12-schedule.sh`，
  九项全绿。
- ✅ **InputForm gate（2026-11-26）**：`compat/test/inputform-gate.sh`
  合并五段（渲染像素、ChangeValue、workaround 链路、编辑+OK→
  InfoStoreAdd、Dismiss→Quit）；`RESULT: InputForm gate passed
  (render, TextField, OK/Dismiss, workaround chain)`，全量回归十项全绿。
- ✅ **Phase 1 gate 第 2 步（2026-11-26）**：compatd 加载真实 ExecDialog，
  差距定位完成 → `docs/phase1-execdialog-gap-analysis.md`
  （ED-1..ED-10：CheckBox/Value 属性、Add 等算术函数、单行 If、
  命令 `$[...]` 展开、ChangeMinValue、GetTitle locale 语义、Key 多 token、
  f_DisplayURL 降级）。实测：窗口骨架/字体/workaround 链路正常；
  CheckBox 不可见、`$pos` 为空（Add 缺失）、unknown_lines=2（Value 属性）。
- ✅ **P1-15（2026-11-26）**：CheckBox 控件（浮雕方框/白色 ×/点击切换/
  Value 属性）与 GetTitle locale-effective 语义；ExecDialog 两个复选框
  可见并可切换（unknown_lines=0、locale 前导空格保留）、合成用例像素
  校验（checked × 93px / unchecked 0px）、双向切换日志；新增
  `p1-15-checkbox.sh`，十一项全绿。
- ✅ **P1-16（2026-11-26）**：算术函数 Add/Mult/Div/RemainderOfDiv、
  单行 If/Then/Else（块与单指令分流）、修饰符精确优先于 Any、
  ChangeValue 按控件类型钳制；ExecDialog `$pos/$posmax=1`、
  Ctrl+Return→TerminalMode→ChangeValue 2=1→Quit、
  Shift+Return→LeaveOpen→ChangeValue 3=1，合成 Then/Else 分支验证；
  新增 `p1-16-arithmetic.sh`，十二项全绿。
- ✅ **P1-17（2026-11-26）**：compatd 命令 `$[...]` 展开
  （infostore/ENV/gt 回退）、`ChangeMinValue/MaxValue`、Key 多 token
  无分隔拼接（LastString `7Hello`）；合成用例 marker 验证 Exec 展开
  （`xterm`）、Min/Max 钳制、多 token 键；新增 `p1-17-expansion.sh`，
  十三项全绿。
- ✅ **P1-18 + Phase 1 完成（2026-11-26）**：`Exec exec` 自实现 shlex +
  execvp 直执行（修复 argv 未 NULL 终止的 EFAULT、失败日志、
  `NSCDE_POC_WAIT_EXEC` 等待钩子）、`f_*` 用户函数降级日志、模块退出
  前排空管道剩余帧（修复 Exec 后 history/Quit 丢帧）；新增
  `execdialog-gate.sh` 五段（渲染/勾选/Exec+历史+Quit/Up 导航/Help
  降级），连续稳定、全量回归 **十四项全绿**。**Phase 1 三脚本
  （ActionForm/InputForm/ExecDialog）门槛达成**。
- ✅ **Phase 2 第一步（2026-11-26）**：解析器构建接入评估完成 →
  `docs/phase2-parser-plan.md`。实测：生成解析器在「上游全头文件 +
  stub config.h + 9 符号 shim」下独立编译并正确解析 ActionForm
  （title=Question/400x134/6 objects）；外部符号仅 10 个；推荐编译上游
  预生成 script.c/scanner.c（bison/flex 重生成可选）+ 分三步把执行引擎
  迁移到 Bloc/Instr 表。
- ✅ **P2-1（2026-11-26）**：vendor 补全 75 个 libs 头文件 + Parse.c/
  Strings.c；`compat/parser/`（config.h/shim/entry/probe/meson）落地，
  `compat-parser` 静态库与 `compat-parse-probe` 构建通过；三 gate 脚本
  解析正确，**39 脚本 38 通过**——`DefaultApps` 被真实语法拒绝（第 22 行
  awk 内嵌花括号违反 gstr，真实 FVWM 同样拒绝，vendor 数据缺陷已记录）；
  新增 `p2-1-parser.sh`。
- ✅ **P2-2（2026-11-26）**：双解析统计对比工具（对象数/控件类型/case 数/
  Do 归属）；39 脚本结果 `matched=20 trunc=18 semantic=0 gen_rejected=1`
  ——18 个差异全部是手写解析器 `MAX_WIDGETS=16` 截断（前 16 控件逐字节
  一致），无语义差异；生成解析器最高支持 56 对象（WindowMgr）；新增
  `p2-2-dual-parse.sh`（--verbose 输出清单）。
- ✅ **P2-3（2026-11-26）**：执行引擎切到 `Bloc/Instr`——`fvwmscript-wl`
  链接 compat-parser，`parse_script_fvwm()` 把生成解析器的
  tabobj/TabIObj 建成运行时模型并逐条翻译为语句行驱动既有解释器
  （参数解码覆盖变量/常量/函数/比较符/信号）；`MAX_WIDGETS 16→128`、
  `MAX_CASES 8→16`，16 控件截断消除；`NSCDE_WL_PARSER=hand` 保留回退。
  十七项功能验收在 fvwm 引擎下全绿；P2-2 复跑
  `matched=37 known=1 trunc=0 semantic=0`（StyleMgr 为 vendor 缺括号
  缺陷）。残余：Loop/While 未桥接、原生 Bloc 分派留 Phase 3。
- ✅ **P2-4 + Phase 2 收尾（2026-11-26）**：剩余控件移植（List/Menu/
  RadioButton/PopupMenu/H·VScrollBar/HDipstick·VDipstick/MiniScroll/
  SwallowExec 占位）+ 值域映射 + 点击交互；`NSCDE_POC_AUTOEXIT_MS`
  钩子；**39 脚本启动冒烟矩阵 39/39 通过**
  （`smoke: total=39 window=39 quit_in_init=0 failed=0`）。Phase 2 门槛
  达成：生成解析器为默认路径（DefaultApps 因 vendor 语法缺陷回退），
  39 脚本全部启动。残余：Loop/While、PopupMenu 弹出交互、TabCom 原生
  分派、两处 vendor 缺陷 → Phase 3 处理。
- ✅ **P3-1（2026-11-26）**：**FrontPanel 宿主与 C1 进程内嵌入跑通**
  （原 Phase 4 内容前置验证，因为它是全局架构风险点）。新增
  `compat/panel/paneld.c`：wlr-layer-shell 底部面板（anchor 左/右/下，
  exclusive zone 79，namespace `nscde-panel`）+ 同客户端
  `wl_subsurface` applet 宿主；applet 经 vendored fvwm3 语法解析
  （`applet: parsed 'Demo Applet' 120x48, 3 widget(s)`），cairo/Pango
  渲染控件文本；合成器侧验证 applet 作为子表面可见
  （`applet: embedded via wl_subsurface at 24,8 size 120x48`）。
  修复两个关键点：**(1)** subsurface 位置是父 surface 双缓冲状态，
  父 surface 必须再 commit 一次才生效（否则 applet 完全不可见）；
  **(2)** `MAX_VARS 64→256`——FontMgr 有 167 个唯一变量、ColorMgr
  214 个，原容量导致 `variable table full` 丢弃 34 个 `$FontName`/
  `$FontStyle` 等，冒烟矩阵偶发超时。验收
  `compat/test/p3-1-panel.sh`：面板 79px 条带 face/highlight/shadow
  像素 + applet 区域深色文本像素（实测 260）；`make test-compat`
  扩至 **20 项全绿**。
- ✅ **P3-2（2026-11-26）**：**共享运行时库 + 真实 applet 的 Init/
  PeriodicTasks 跑通**。`fvwmscript-wl.c` 编为 `libfvwmscript-core`
  静态库（入口改名 `fvwm_module_main`，xdg 协议代码留在可执行文件避免
  与 paneld 重复符号），新增 `fvwmscript-core.h` 的 `fvwm_applet_*` API
  （new/free/init/tick/draw/click + theme 注入）；`fvwmscript-wl` 只剩
  8 行 main。补齐两处真实语义：**(1)** `PeriodicTasks` 解析与执行——
  手写解析器新增 `SEC_PERIODIC`，Bloc 路径用 `scriptprop->periodictasks`
  翻译，执行频率按 fvwm3 为**每秒一次**（模块主循环与 applet 宿主均接入）；
  **(2)** `GetTime` 此前未实现（fallback 空串使
  `RemainderOfDiv(GetTime) 30 == 0` 恒真），现按 fvwm3 返回**脚本启动后
  秒数**。paneld 现支持多 `--applet`（最多 4）、`--applet-args`、
  每 applet 独立 subsurface/缓冲区/每秒 tick 重绘；从 vendor
  `Colorset.fvwmconf` 读取 **21 个 colorset**、注入 `NSCDE_*`/
  `FVWM_USERDIR`/`NSCDE_FONT_DPI` 环境（getfont/getla1 可执行）。
  验收 `compat/test/p3-2-applets.sh`：**MonthDayApplet**（Init 执行
  getfont+date，标题 11月/26，PeriodicTasks 3 次）、**FpLite**（Init +
  PeriodicTasks 3 次，黄色图标像素 60）、**WSM**（`--applet-args
  "4 2 2"`，25 控件，不 Quit，按钮像素 384）三个**未修改的真实脚本**
  进程内嵌入；`make test-compat` 扩至 **21 项全绿**。
- ✅ **P3-3（2026-11-26）**：**Loop/While 桥接完成**。Bloc 类型 15/16
  此前只告警跳过；现按 fvwm3 语义翻译为源级 `Loop <var> <start> <end>
  Do` / `While <lhs> <op> <rhs> Do` 块并递归展开子 Bloc，解释器
  `exec_lines_block` 新增两种块执行：While **每轮重新求值条件**，Loop
  把循环变量从 start 赋到 end（含端点）；两路解析器（生成/手写）
  行为一致。验收 `compat/test/p3-3-loopwhile.sh`：While 计数到 3
  （`WHILE-OK`）、Loop 累加 1+2+3=6（`LOOP-OK`），生成与手写解析器
  路径均通过。同时补 `Gettext` 函数回退（无 catalog 时返回源串，
  与 shim 一致）——WSM Init 的 While 循环真正执行后暴露该缺口。
  `make test-compat` 扩至 **22 项全绿**。
- ✅ **P3-4（2026-11-26）**：**脚本间 IPC 最小闭环**。按 fvwm3 语义
  `LaunchScript` 返回**数字索引**（根 1、子 2..），`GetScriptFather`
  返回 `"0"`，compatd 在路由时把 target 0 解析为发送者的父 id。实现：
  **(1) compatd** 为模块登记 `script_id/father_id`，fork 时注入
  `FVWM_SCRIPT_ID`/`FVWM_SCRIPT_FATHER`；新增 `LaunchScript` 文本命令
  （孵化后回 `M_STRING "LAUNCHED <id>"`）与 `ScriptMessage <target> <msg>`
  路由（目标模块不存在时记录日志）；保留旧 `<module> <script> <atom>
  <args>` 兼容分支。**(2) fvwmscript-wl** 新增
  `LaunchScript`/`GetScriptFather`/`ReceivFromScript` 求值（同步读
  compatd 响应，Launch 5s、Receiv 4s 上限）与 `SendToScript` 语句
  （多参数按 fvwm3 **无分隔拼接**）。验收
  `compat/test/p3-4-ipc.sh`：合成父→子 `LaunchScript` 得 id 2、子向
  father 发 `ready`、父 `ReceivFromScript` 收到（`IPC-OK`）；
  **真实 InputForm**（OpMode≠stdalone）经 headless 自动点击 Widget 4
  走 `SendToScript (GetScriptFather) (GetTitle 2)`，父收到 "Hello"
  （`INPUT-IPC-OK`）。`make test-compat` 扩至 **23 项全绿**。
- ✅ **P3-5（2026-11-26）**：**gettext catalog 接入**。parser shim 的
  `FGettext*` 改为 libintl 实现：`UseGettext {<dir>;<domain>}` 解析并
  **展开 `$VAR`**、`setlocale(LC_ALL,"")`、按 domain 绑定目录；使用
  64×1024 轮转缓冲返回副本，既保证 parser 保存的
  `WindowLocaleTitle` 指针不被后续翻译覆盖，也避免长驻 applet 泄漏。
  运行时 `Gettext()` 走同一 catalog。**关键坑**：vendored
  `libs/FGettext.h` 在无 NLS 配置下把 `gettext`/`bindtextdomain`/
  `dgettext` 定义成恒等宏，shim 必须先 `#undef` 才能调用 libc 真实实现
  （否则 bind 返回值看似成功而翻译恒为原文）。验收
  `compat/test/p3-5-gettext.sh`：用 `msgfmt` 编译 vendored
  `NsCDE-BackdropMgr.zh_CN.po`，生成/手写两路解析器均得到
  `样式管理器 - 背景`。`make test-compat` 扩至 **24 项全绿**。
- ✅ **P3-6（2026-11-26）**：**PopupMenu 弹出交互**。新增 `xdg_popup`
  实现：positioner 以控件下沿为 anchor（bottom-left/gravity
  bottom-right，SLIDE_X/SLIDE_Y/FLIP_Y）、真实点击时用 pointer serial
  `xdg_popup_grab`、popup 的 `xdg_surface.configure` 后 ack+attach
  buffer、`popup_done` 关闭；独立 shm 缓冲按控件 colorset 渲染选项
  列表（边框 + 当前 `value` 高亮行），pointer enter/motion 更新 hover，
  点击行写回 `value`、关闭并派发 SingleClic，点击外部仅关闭。测试钩子
  `NSCDE_POC_AUTOPOPUP`/`_ID`/`_ROW` 在 headless 下无 grab 打开并在
  400 ms 后选择。验收 `compat/test/p3-6-popupmenu.sh`：日志
  `opened widget 3 below 20,70 size 200x73` → `configured 200x73` →
  `selected row 1` → `ChangeTitle 2 = '1'`，截图 popup 高亮行
  4427 px。**已知限制**：paneld 中的 applet 无法用 xdg_popup（layer
  surface 不是 xdg_surface），applet 内 PopupMenu 需后续做内联列表。
  `make test-compat` 扩至 **25 项全绿**。
- ✅ **P4-1（2026-11-26）**：**ext-workspace → M_NEW_DESK 事件桥**。
  新增 `compat/compatd/workspace.c`（`workspace_bridge_*`）：compatd 以
  Wayland 客户端连接合成器，绑定 `ext_workspace_manager_v1`，监听
  workspace/group 的 name/state/removed 与 manager.done，等待初始状态
  （≤1s）；按 live workspace 顺序把 `STATE_ACTIVE` 句柄折算为 0-based
  desk 索引。compatd 回调更新配置变量 `desk.n`、`page.nx/ny` 并广播
  `M_NEW_DESK`（body[0]=desk）；主循环 poll 增加 Wayland fd
  （`MAX_MODULES + 1`），连接失败时降级为无桥。验收
  `compat/test/p4-1-workspace.sh`：初始 `workspace: active desk 0 of 4`、
  模块每秒上报 `InfoStoreAdd p4.desk=0`；wsprobe 激活索引 2 后 compatd
  记录 `active desk 2 of 4`、模块收到 `desktop change packet`、下一 tick
  `$[desk.n]` 展开为 2。`make test-compat` 扩至 **26 项全绿**。
- ✅ **P4-2（2026-11-26）**：**FrontPanel.actions + 20 个子面板**。差距
  分析见 `docs/phase4-frontpanel-gap-analysis.md`——FrontPanel 实为
  FvwmButtons（`FrontPanel.actions` 24 按钮、`Subpanels.actions`
  S1..S20），非 FvwmScript。新增 `compat/panel/actions.[ch]` 解析两文件
  （引号感知逗号字段、按钮去重保留左键定义、ENTRY 全字段）；paneld
  新增 `--frontpanel/--subpanels`：48px 图标按钮条（gdk-pixbuf 加载
  19/24 图标，其余占位）、wl_seat/wl_pointer 真实点击、子面板
  subsurface 浮层（标题+条目文字，位于面板上方）、条目命令执行
  （`Exec`/裸命令 `sh -c`；FVWM 函数/`SendToModule`/`$[...]` 记录降级）。
  测试钩子 `NSCDE_PANEL_AUTOCLICK_MS/_BTN/_ENTRY`。验收
  `compat/test/p4-2-frontpanel.sh`：真实文件 **24 按钮/20 子面板/19
  图标**，自动点击 Btn9 打开 S9（12 条目）；截图按钮彩色像素 15421、
  子面板深色文本 992；临时 actions 的条目 `touch marker` 执行成功。
  **FP-11 已补**：子面板 ENTRY 图标按 ImagePath 多路径（vendor
  `NsCDE/` + `/usr/share/icons` 等）加载 18×18 渲染，临时子面板
  截图非背景像素 10080。`make test-compat` 扩至 **27 项全绿**。
  残余（文档 FP-8）：FvwmButtons 容器几何采用固定等距按钮条（设计
  决策，见差距分析）。
- ✅ **P4-3（2026-11-26）**：**foreign-toplevel 事件桥**。新增
  `compat/compatd/toplevel.c`（`toplevel_bridge_*`）：绑定
  `zwlr_foreign_toplevel_manager_v1`，跟踪每个 handle 的 title/app_id/
  state/done/closed，按变化构建 `<count>|<title>|...` 摘要；compatd
  回调广播 `M_STRING "ToplevelList <summary>"`，并在新模块 spawn 后补发
  当前列表；主循环 poll 增加第二个 Wayland fd（`MAX_MODULES + 2`，
  map -1/-2 区分 workspace/toplevel）。fvwmscript-wl 识别
  `ToplevelList ` 写入 `LastString`（脚本可读）并记录日志。为测试新增
  最小 xdg-shell 客户端 `compat/tools/wlwindow.c`。验收
  `compat/test/p4-3-toplevel.sh`：模块窗口 → `1 window(s)`；wlwindow
  出现 → `2 window(s)` 且模块收到两窗口列表；退出后回落 `1 window(s)`、
  模块退出后 `0 window(s)`。`make test-compat` 扩至 **28 项全绿**。
- ✅ **P4-4（2026-11-26）**：**SNI 托盘（StatusNotifierWatcher+Host）**。
  新增 `compat/panel/sni.c`：GDBus 在 session bus 上 own
  `org.kde.StatusNotifierWatcher`，导出 RegisterStatusNotifierItem/Host、
  RegisteredStatusNotifierItems/IsStatusNotifierHostRegistered/
  ProtocolVersion 与注册信号，并自注册为 host；为每个 item 建立 proxy
  读取 Title/IconPixmap（`a(iiay)`，ARGB 大端→cairo 预乘）并监听属性
  变化。**关键坑**：item proxy 必须在主循环创建——在 watcher 方法内同步
  GetAll 会与被注册 item 的同步 Register 调用互锁（已验证超时）。paneld
  `--sni` 在面板右缘渲染 24px 托盘图标（16×16 图标居中），点击调用
  item.Activate，dirty 时重绘面板；测试钩子
  `NSCDE_PANEL_AUTOCLICK_TRAY`。新增 `compat/tools/sniitem.c` 测试 item。
  验收 `compat/test/p4-4-sni.sh`（`dbus-run-session` 私有总线）：
  watcher/host 就绪、item 注册（16x16 图标）、自动点击 Activate 写入
  marker、截图托盘红色像素 256。`make test-compat` 扩至 **29 项全绿**。
  已记录限制：检测到外部 watcher 时仅打日志降级（会话内由我们 own
  name）。
- ✅ **P4-5（2026-11-26）**：**每桌面壁纸**。新增
  `compat/tools/wallpaper.c`（`nscde-wallpaper`）：wlr-layer-shell
  BACKGROUND 层全屏 surface（anchor 四边、exclusive -1），监听
  ext-workspace 的 active workspace，变化时切换图片（`--map N:PATH`
  或 `--dir DIR` 的 `deskN.png`）；PNG 按 cover 比例缩放居中，日志按
  实际切换去重。**踩坑**：ext-workspace group listener 的每个事件回调
  都必须非 NULL，libwayland 对 NULL 回调直接 abort（`LISTENER ... is
  NULL`）。验收 `compat/test/p4-5-wallpaper.sh`：生成红（desk 0）/
  蓝（desk 2）1280×720 图，wsprobe 激活索引 2 后截图中心像素
  `(200,30,30) → (30,30,200)`，日志 `desk 0 -> red` / `desk 2 -> blue`。
  `make test-compat` 扩至 **30 项全绿**。
- ✅ **P5-1（2026-11-26）**：**FVWM 命令覆盖（Phase 5 第一步）**。
  compatd `execute_command` 新增：**Read**（逐行执行配置文件，注释/空行
  跳过、引号路径、递归深度 3）、**PipeRead**（`popen` 执行并把输出逐行
  当命令执行，最多 200 行，深度 3）、**Style**（记录日志；labwc 无运行时
  样式注入）、**Restart**（重新 `config_load` 并广播 39 个 colorset 的
  `M_CONFIG_INFO`）。配置期 `config.c` 也支持 Read/PipeRead——Main.fvwmconf
  的 10 处 PipeRead 现在真正执行（`get_logical_screens` 输出 31 行被逐条
  处理）。默认内置变量补全：`desk.n`/`page.nx`/`page.ny`=0，
  `desk.pagesx`/`desk.pagesy`=1（workspace 桥随后覆盖 `desk.n`）。验收
  `compat/test/p5-1-commands.sh`：脚本发 PipeRead（`p5.pipe=hello`）、
  Read（`p5.read=done`）、Style、$[desk.n]/$[page.*]（0/0x0）、Restart
  （39 colorsets）全部命中；配置期 PipeRead 日志在启动时出现。
  `make test-compat` 扩至 **31 项全绿**。
- ✅ **P5-2（2026-11-26）**：**nscde-wayland 会话集成**。**(1) compatd
  常驻模式**：`--script` 变为可选，无初始脚本时打印 `standby mode` 且
  `nmodules == 0` 不再退出，等待 Module/LaunchScript（`--module` 仍必需）。
  **(2) autostart** 新增：`compatd --vendor <DATADIR>/vendor --module
  <BINDIR>/fvwmscript-wl`、`nscde-paneld --frontpanel ... --sni`、以及
  条件启动的 `nscde-wallpaper --dir <config>/wallpapers`。
  **(3) 根 Makefile install**：依赖 `compat`，安装 compatd/fvwmscript-wl/
  nscde-paneld/nscde-wallpaper 四个二进制与完整 `vendor/nscde` 树
  （`<DATADIR>/vendor/nscde`），uninstall 同步清理。**(4) nscde-verify**
  增加四个二进制、FrontPanel/Subpanels actions、FVWM 配置与 39 脚本目录
  检查。验收 `compat/test/p5-2-session.sh`：常驻 compatd 存活且无
  `no modules left`；autostart 三处启动命令齐全且无模板残留；
  `make install DESTDIR=stage` 后二进制与 vendor 树存在；stage 上运行
  nscde-verify 关键项全部 OK（可选依赖缺失导致 rc=1，符合预期）。
  `make test-compat` 扩至 **32 项全绿**。
- ✅ **P5-3（2026-11-27）**：**39 脚本交互级回归（最终验收）**。
  `fvwmscript-wl` 的自动触发在未指定控件时改为**选择第一个带事件 case
  的控件**（原为 `widgets[0]`）；若该控件没有 SingleClic case，则直接
  派发其**第一个 case 的 signal**（覆盖 WSM-2/4/6/8 等只有 `1:`/`2:`
  的脚本）。新增 `compat/test/scripts-interact.sh`：单一 headless labwc
  会话、沙箱 HOME，每脚本 `AUTOCLICK=500 / AUTOEXIT=900`，按真实调用
  传参（WSM 系列 `4 2 2`、FpIconMgr/SubpanelMgr `1`、
  SubpanelSettings `NsCDE-Subpanel1`、WaitNotice `A B C 5000`），沙箱
  PATH 提供最小 `xset -q` 替身（bell/Pointer/Standby 行，供
  BeepMgr/PointerMgr/PowerSaveMgr 的 X11 环境探测通过）；统计按
  「window ready + dispatch」优先。实测：
  **`interact: total=39 window=39 quit_in_init=0 dispatched=39
  failed=0`**——39 个脚本全部完成握手、窗口 ready 并成功派发交互信号。
  作为最终门禁加入 `make test-compat`，**33 项全绿**。
- ✅ **P5-4（2026-11-27）**：**TabCom 原生 Bloc 分派**。执行引擎不再
  只依赖「Bloc→源级语句」桥接：新增 `native_bloc`，直接遍历
  `Bloc->TabInstr[]` 按 fvwm3 类型分派——If/Loop/While 用参数级条件
  求值（`native_cond`），Set/Do/SendSignal/Quit 直接用 Instr 参数执行；
  属性类命令（ChangeTitle/ChangeValue/Key 等）回退为单条 repr 行以保持
  语义完全一致。参数求值新增 `native_one/native_seq`：变量 ID 读
  `TabNVar/TabVVar`、常量数值/字符串、函数 marker 递归（函数参数中的
  变量与字符串常量加 `{}` 保护），`$[...]` 内建变量保留原文交 compatd
  展开。`struct script` 记录 `init_bloc/periodic_bloc` 与每控件的
  `case_bloc_array`；Init、事件 case、PeriodicTasks 全部走原生分派；
  `NSCDE_WL_DISPATCH=repr` 可回退旧桥接；嵌入 applet 因多实例共享
  parser 全局而固定使用 repr 行。验证：**33 项全绿**（含 ExecDialog
  历史、`$[...]` 展开、算术/键绑定等回归）+ **交互矩阵 39/39
  dispatched**。
- ✅ **P4-6（2026-11-27）**：**嵌入式 applet 点击转发**。paneld 的
  pointer 命中面板时先判定 applet slot 矩形，转发到
  `fvwm_applet_click()`（控件命中→事件 case 派发），并重绘该 applet 的
  subsurface；测试钩子 `NSCDE_PANEL_AUTOCLICK_APPLET` 在指定 slot 中心
  模拟点击。验收 `compat/test/p4-6-applet-click.sh`：合成 applet 的
  SingleClic case 执行 `ChangeTitle 2 {CLICK-OK}`，日志出现
  `applet autoclick slot 0` 与标题变更。已知限制不变：applet 内
  PopupMenu 仍不能用 xdg_popup（layer surface 非 xdg_surface）。
  `make test-compat` 现为 **32 个验收脚本全绿**。

## 15. 最终验收与发布（2026-11-27）

- **`make test-compat`：32 个验收脚本全绿**（Phase 0-5 功能门禁 +
  39 脚本交互矩阵）；
- **39 脚本矩阵：启动 39/39，交互派发 39/39**
  （`interact: total=39 window=39 quit_in_init=0 dispatched=39
  failed=0`）；
- 交付范围：compatd 服务面（命令覆盖、IPC、ext-workspace/
  foreign-toplevel 事件桥、常驻模式）、libfvwmscript 共享运行时
  （原生 Bloc/Instr 分派、全控件、PopupMenu、gettext、Init/
  PeriodicTasks）、paneld（FrontPanel.actions 24 按钮 + 20 子面板、
  条目图标与命令执行、SNI 托盘、applet 嵌入与点击）、nscde-wallpaper
  每桌面壁纸、会话集成（autostart/install/verify）；
- 发布：推送至 `origin/master`（WenYin-Community/NsCDE-Wayland）。
- ✅ **P6-1/P6-2（2026-11-27）**：**直接移植原项目 FvwmButtons 面板**（不再自写布局）。FrontPanel 在原项目是 **FvwmButtons 模块**而非 FvwmScript，因此：
  **(1) 布局引擎移植**：vendor 上游 `modules/FvwmButtons`（parse/button/misc 等 9 千行原样），以 30 余个平台 shim（`XParseGeometry` 真实几何语义、`GetConfigLine` 从 compatd 收集行供给、Colorset/Picture/FScreen/Module/fvwm_debug 等）+ 原样复制的 `SetButtonSize` 在无 X 窗口下运行；**未重写布局算法**。
  **(2) 配置执行链**：compatd config 引擎补齐续行合并、`Test (EnvMatch …, !EnvMatch …)` 多条件/取反/通配、`*FrontPanel` 行收集与变量展开、`f_FpConfigLaunchers` 等价（FP.Launchers-Enabled）、PipeRead 单/双引号剥离——原 561 行 `FrontPanel.fvwm3.fvwmconf` 被真实执行（Test/PipeRead/InfoStore）。
  **(3) 渲染接入**：新增 `fb_node` 树 API；paneld `--fvwmconf` 用移植引擎输出的几何渲染：**root 1015×79 居中**、左菜单/手柄 21px、左 5 launcher（63px）、WSM 区 343px、右 5 launcher、右手柄；applet 按原槽位嵌入（MonthDay→Btn2、CheckMail→Btn5、pclock→Btn1、WSM→FpWSM、FpLite→FpLite）；点击 BtnN 打开子面板、Fp* 执行 actions 命令。
  **验证**：`fb-layout-probe` 输出与原项目一致（1015×79、容器/按钮几何）；`p6-1-fvwmbuttons.sh` 断言内容区居中（outside-face=0）、按钮图标像素；截图确认面板结构（菜单/手柄 + 左右 launcher + WSM 区）；`make test-compat` **33 个验收脚本全绿**。
  **(4) 完整面板外观修复（同日）**：
  - **autostart 走原布局**：会话 paneld 现传 `--fvwmconf` 与 4 个 applet（MonthDayApplet、CheckMailApplet、`WSM-4 "4 2 2"`、FpLite），与 `Main.fvwmconf` 的 `ModuleSynchronous FvwmButtons FrontPanel` 行为对齐；
  - **空 Swallow 槽黑块**：Swallow 按钮在窗口出现前保持 `b_Hangon`，`buttonBGColorset()` 会选 `PressColorset 24`（Pixmap colorset，无 bg 色）；禁用 Xwayland 后窗口永不到达，槽位因此按黑填充。布局构建完成后清除 `b_Hangon`，空槽改用按钮 Colorset 23（米色），回归断言在 p6-1；
  - **pclock 移植**：Btn1 原为 X11 `fpclock`（必须重写）。按 `pclock Graphics.c UpdateClock` 指针几何（时 `π/6*h+π/360*m`、分 `π/30*m`、秒 `π/30*s`，长 16/22/22、宽 4）在 paneld 内用 cairo 实现，钟面用 vendor `NsCDE/Fpclock.xpm`（gdk-pixbuf 加载），每秒重绘；
  - **子面板文本**：`Subpanels.actions` 的 `$[gt.*]`/`$[infostore.*]` 在加载时用 compatd 配置引擎展开，条目显示真实名称（Office Tools、File Manager…）；
  - **InfoStore 转义**：config 引擎对 `InfoStoreAdd` 值做 `\"`/`\\` 反转义，修复 `FP.Btn1.content` 的 Swallow 命令被引号截断导致的 colorset 丢失。
  **残余**：面板菜单按钮（PanelMenu）的弹出菜单与 Fp* 动作仍走 FrontPanel.actions 的命令执行（无 fvwm 菜单引擎）；WSM applet 保持脚本原始 260×70 尺寸在 343px 槽内居中（未做拉伸）。
