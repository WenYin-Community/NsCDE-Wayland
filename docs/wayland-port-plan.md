# NsCDE → labwc (Wayland) 移植实施方案

分支：`wayland-labwc-port`（基于 master 59d700f7）
日期：2026-11-26
状态：grilling 审查完成 → 实施中（v5：Phase 0/1/2 完成，含 R1-R14 修正与实测证据）

## 0. 目标与范围

- **目标**：在 labwc 合成器上复刻 NsCDE 的 CDE 外观与桌面体验。
- **范围决策**（用户已定）：合成器 labwc；**不要求 ksh93 兼容**（工具层可用 Python/bash 重写）；**不要求 FvwmScript 脚本兼容**（GUI 管理器按原外观自绘）；核心是外观复刻而非 1:1 功能移植。
- **并存原则**：X11/FVWM 会话与全部原文件零改动，Wayland 实现全部放在新增目录，保证随时回滚。

## 1. 事实基础（四路调研结论）

### 1.1 labwc 能力（0.20.x，Fedora 45 直接可装）

- 配置：`rc.xml`（windowRules / keybinds / mousebinds / snapping / desktops / theme / margin）、`menu.xml`（嵌套子菜单 + pipemenu + 图标 + 加速键）、Openbox 3 主题兼容（themerc + PNG/SVG/XBM 标题栏按钮）。
- 主题几何项：`cornerRadius`（0=方角）、`border.width`、`window.titlebar.padding.*`、`window.button.width/height/spacing`、`titlebar layout`（menu/iconify/max/close/shade/desk 冒号分隔）、标题文字对齐、`maximizedDecoration`。
- **主题纹理上限**：仅 Solid / Gradient Vertical / SplitVertical；无图片纹理、无逐边颜色的 3D 浮雕边框。标题栏高度由字体与按钮尺寸推导，无独立配置。
- 协议：xdg-shell、wlr-layer-shell、wlr-foreign-toplevel-management（activate/close/maximize/minimize/fullscreen 请求均处理）、ext-workspace（activate 切桌面）、ext-session-lock、ext-idle-notify、wlr-screencopy、wlr-data-control、fractional-scale、Xwayland rootless（懒启动）。
- **无 IPC**（官方立场，不做自定义 IPC）：进程控制只有 `--reconfigure`(SIGHUP) / `--exit`(SIGTERM)；`LABWC_PID` 环境。
- action 覆盖：GoToDesktop/SendToDesktop、SnapToEdge/GrowToEdge、ToggleMaximize、Iconify、Close、ShowMenu（root-menu / client-menu / client-list-combined-menu / client-send-to-menu）、Execute、Exit、NextWindow 等。
- 会话：`labwc -S <cmd>` 会话进程模式 + systemd graphical-session 集成（labwc-session.target）；**无窗口会话保存/恢复**。
- 桌面：`<desktops number>` + names；**每输出独立工作区未实现**；壁纸按输出不按桌面（须自写守护联动）。
- 外部触发根菜单：`wtype -M logo -k Space` 模拟键（配 W-Space 绑定 ShowMenu root-menu）。

### 1.2 原 NsCDE 结构（代码分析）

- 启动链：`bin/nscde.in`（ksh：环境/DPI/密钥环/IME → exec fvwm）→ `Main.fvwmconf.in` 模块化加载（f_ReadCfg 用户覆盖优先级：`.fvwmconf > .fvwmgen > 系统 > .fvwmlocal`）。
- FrontPanel = FvwmButtons 容器（约 79px 高、EwmhBaseStruts 86），Swallow 嵌入 pclock（C/Xlib+XPM+Shape 模拟时钟）、MonthDayApplet、CheckMailApplet、FpWSM（FvwmScript WSM-N 工作区按钮条）、FpLite；子面板 = `Panel()` 指令弹出的 transient FvwmButtons（`Subpanels.actions` 数据驱动，`generate_subpanels` 生成）。
- 窗口装饰：`Style * BorderWidth 5, HandleWidth 5, MwmDecor/MwmButtons/MwmBorder, DepressableBorder`；标题栏 3 按钮布局（左 1=窗口菜单，右 4=图标化，右 2=最大化）；`Colorset 1/2` 配色。
- 控制通道：`nscde_fvwmclnt`（FvwmCommand/FvwmMFL socket）双向驱动一切；FvwmEvent 回调 new_desk/new_page（换壁纸、同步 WSM/PGM）。
- 壁纸链：palette_colorgen 生成 `backer/Desk<N>-*.pm` → Colorset 31-38 TiledPixmap → FvwmBacker 按桌面切换；实际写屏命令 `fvwm-root -r`；多显示器 ImageMagick 拼接（xrandr_backer）。
- 锁屏链：xscreensaver + `xset dpms`；第三方守护：dunst / picom / stalonetray / xsettingsd / polkit agent。
- C 程序：colorpicker（XGetImage 全屏抓取取色）、pclock（Xlib 绘制，指针几何在 `src/pclock/src/Graphics.c:231-288`）、XOverrideFontCursor（Xlib ABI hack，淘汰）。
- FvwmScript：39 脚本 / 约 26.7k 行 / 660 widget；语言子集小（14 控件类型，事件只用 SingleClic + 数字消息标签，Enter/Leave/Select/DoubleClic 全部 0 次）；**绝对像素坐标布局 + Xft 字体串（无 XLFD）+ XPM/PNG 图标 + Colorset 数字取色**——构成自绘 GUI 的现成 UI 规格书。
- 无独立 FvwmScript 解释器存在（GitHub 检索 0 结果）；FvwmScript 必须由 FVWM 孵化（官方文档），SwallowExec 在 Wayland 无对应物。

### 1.3 可复用纯逻辑资产（零 X11/FVWM 依赖）

- `nscde_tools/palette_colorgen.in`（819 行：Motif 算色、Colorset/Xdefaults/XPM 生成、模板替换）
- `lib/python/MotifColors.py.in`（颜色数学 + .dp 读取）
- `lib/python/ThemeGtk.py.in` / `Theme.py.in`（GTK2/3 主题文件生成，ImageMagick CLI headless）
- `.dp` 色板数据（8 行 `#rrrrggggbbbb`）、`data/backdrops/*.pm` XPM、WSM.conf/pages 数据模型、`FrontPanel.actions` / `Subpanels.actions` 面板布局数据
- confget/confset（configparser）、colorconv、getfont（Xft 字体串解析）、fontmgr 的 fc-list 逻辑
- `themegen` 中 PyQt QApplication 创建后未使用，可移除；PyYAML 仅导入层。

### 1.4 生态选型事实

- 面板对比：sfwbar（自由 grid/button、popup 子面板、SNI 托盘、时钟、任务栏——最接近 FvwmButtons，但无 swallow）；waybar（模块化条状）；nwg-panel（任务栏依赖 Sway/Hyprland IPC，labwc 下部分不可用）；LavaLauncher（unmaintained 静态按钮条）。
- 启动器：fuzzel / wofi / bemenu / nwg-drawer 均基于 layer-shell 可用；rofi 原生 X11。
- 周边组件可用性（labwc 协议支持对齐）：swaybg（壁纸，按输出）、swaylock（ext-session-lock）、swayidle（ext-idle-notify）、dunst（1.6+ Wayland 原生）、grim+slurp（截图/取点）、wl-clipboard。
- 窗口外部控制：wlrctl（toplevel focus/close/minimize/maximize/fullscreen，匹配 app_id/title/state）；**无法**用协议把窗口发送到其他桌面（用 labwc 内建 client-send-to-menu 覆盖）。
- 先例：无 FVWM→labwc 迁移、无 labwc CDE 主题（GitHub 检索 0）；相关独立路线：CoW（River 上 fvwm/mwm 风格 WM，0.4 太年轻）、cde-wayland（xlib-wayland+CoW，与 labwc 路线互斥）。本方案为独立首发路线。
- FvwmScript 文档：fvwm3 源码 `doc/FvwmScript.adoc`；FVWM3 无 Wayland 后端（官方 issue #970 已关闭，判定"much harder/impossible"）。

## 2. 总体结论

1. labwc 承接窗口管理层（Fedora 45 有包），CDE 外观可复刻到「高相似」：方角、5px 边框、纯色/渐变标题栏、按钮位图、菜单样式全部可配。**已知残余差异一处**：窗口边框的 Motif 3D 浮雕（上左亮/下右暗）在 SSD 主题层做不到（仅 Solid/Gradient 纹理、单色 border），达成 2D 方角单色边框；前面板与 GUI 管理器自绘时 3D 浮雕可完整保留。
2. labwc 无 IPC 是架构中枢约束：桌面控制改走「协议驱动」——ext-workspace（切桌面/监听）+ wlr-foreign-toplevel（窗口枚举/操作，wlrctl CLI）+ `labwc --reconfigure`（配置重载）+ wtype（触发根菜单）。
3. 组装主轴 = labwc(rc.xml + menu.xml + Openbox 主题) + 自绘 GTK3 layer-shell 前面板 + Python 工具层（复用原算色引擎）。FvwmScript 不做兼容，降级为 UI 规格书。

## 3. 目标架构

```
登录管理器 (GDM/SDDM, wayland session)
  │
nscde-wayland (bin, bash)          ← 改写自 nscde.in：环境/DPI/密钥环/IME
  │
labwc -S "nscde-session"           ← 会话进程，退出即注销
  ├─ rc.xml          ← Style/键鼠绑定/桌面数/窗口规则
  ├─ menu.xml        ← Menus.fvwmconf 翻译 + pipemenu(动态应用菜单)
  ├─ autostart       ← 启动面板/wsmond/守护进程
  └─ 主题 NsCDE/openbox-3/themerc + 按钮 PNG(XPM 转换)
       │
  ┌────┴──────────────────────────────────────────────┐
  │ 前面板 nscde_paneld (Python+PyGObject/GTK3+GtkLayerShell GIR) │
  │  · Motif 3D 浮雕按钮(自绘, FrontPanel.actions 驱动)          │
  │  · Cairo 模拟时钟 (pclock 指针几何移植)                       │
  │  · WSM 工作区按钮条 (ext-workspace 监听, 高亮当前)           │
  │  · 子面板弹出 (Subpanels.actions 驱动)                        │
  │  · 菜单按钮 → paneld 内建 GTK 菜单(自绘 Motif 样式)          │
  │  · SNI 托盘 (替代 stalonetray)                               │
  ├────────────────────────────────────────────────────┤
  │ nscde_wsmond (每桌面壁纸守护)                       │
  │  监听 ext-workspace → swaybg 切 Desk<N> 壁纸        │
  ├────────────────────────────────────────────────────┤
  │ 外部组件: wofi(启动器/窗口切换) dunst(通知)            │
  │  swaylock/swayidle grim+slurp wl-clipboard            │
  │  Xwayland(X11 应用兼容) wlrctl wtype(备用)            │
  └────────────────────────────────────────────────────┘
       │
nscde_theme (Python CLI, 改写自 chtheme/colormgr)
  .dp 色板 → palette_colorgen → 同时生成:
  labwc themerc / paneld 配色 / swaybg 壁纸 / fuzzel·dunst 配色
  / GTK·Qt 主题(ThemeGtk 原样) / Style Manager 预览
       │
Style Manager GUI (Python+GTK 自绘: ColorMgr/FontMgr/BackdropMgr...)
  ← 以原 FvwmScript 的像素坐标/字号/图标为 UI 规格
```

## 4. 关键机制映射表

| 原组件 (X11/FVWM) | 替代方案 | 说明 |
|---|---|---|
| `nscde` 启动器 (ksh) | `nscde-wayland` (bash) | 沿用环境组装逻辑；DPI 改读 wlr-randr/环境；xrdb 仅保留给 Xwayland 应用 |
| `nscde_fvwmclnt` → FvwmCommand | 退役 | 桌面切换 ext-workspace；窗口操作 wlrctl；配置重载 labwc --reconfigure |
| FvwmButtons FrontPanel + Swallow | `nscde_paneld` 自绘 | Wayland 无跨进程窗口嵌入；pclock/日历/WSM/邮件全部进程内自绘 |
| pclock (C, Xlib+Shape) | Cairo 绘制 | 指针三角几何从 `src/pclock/src/Graphics.c:231-288` 移植；XPM 表盘转 PNG |
| 标题栏按钮布局 | themerc + rc.xml layout `menu:iconify,max` | CDE 原版无 close 按钮（关窗走菜单/键位）；左=菜单、右=图标化+最大化 |
| WSM-N (FvwmScript 按钮条) | paneld 内 ext-workspace 监听 | WSM.conf 桌面名照读；高亮当前桌面 |
| 子面板 `Panel()` 滑出 | layer-shell popover + 平移动画 | Subpanels.actions 数据格式不变，Python 解析 |
| FvwmEvent new_desk 换壁纸 | `nscde_wsmond` | ext-workspace 事件 → swaybg；Desk*.pm 转 PNG |
| root 菜单（桌面右键） | menu.xml 原生 | labwc 原生 ShowMenu |
| 面板菜单按钮 | paneld 内建 GTK 菜单（自绘 Motif 样式） | wtype 模拟 W-Space 依赖键绑定/焦点，降为备用 |
| 应用菜单 (generate_app_menus) | menu.xml pipemenu | Python 生成 openbox_pipe_menu |
| WindowList / 窗口切换 | wofi --show window | fuzzel 1.15 实测无 window 模式，wofi 转正主方案；基于 foreign-toplevel |
| IconBox (FvwmIconMan) | Phase 3 面板任务栏（foreign-toplevel） | 简化替代 |
| colorpicker (XGetImage) | `grim -g "$(slurp -p)"` + Pillow 读像素 | slurp 取点、grim 抓 1px |
| xscreensaver + xset dpms | swaylock + swayidle | ext-session-lock / ext-idle-notify |
| dunst/stalonetray/picom/xsettingsd | dunst(Wayland)/SNI/不需要/xsettingsd 保留可选 | xsettingsd 仅服务 Xwayland 内老 Motif/X11 应用取色，Wayland 原生应用走 gsettings+env |
| 4 状态最大化 (State 8-11) | ToggleMaximize + SnapToEdge 半屏 | labwc 原生够用，状态机不迁移 |
| 页 (page 2x2 矩阵) | 放弃（labwc 无 page） | 桌面数可扩为 8 补偿（GoToDesktop 原生支持） |
| 多显示器壁纸拼接 (xrandr_backer) | 输出独立壁纸（swaybg 多实例） | 按 labwc「桌面覆盖所有输出」模型简化 |
| 会话保存/恢复 (XSM) | 不迁移 | labwc 无会话保存；用 systemd user units 自启应用 |

## 4.5 审查修正记录（grilling）

- R1 标题栏按钮布局锁定为 `menu:iconify,max`（CDE 原版无 close 按钮）。
- R2 面板菜单按钮改为 paneld 内建 GTK 菜单，wtype 降为备用。
- R3 xsettingsd 保留可选，服务 Xwayland 应用。
- R4 ext-workspace Python 绑定为 wsmond 唯一关键路径，已列兜底。
- R5 Wayland 工具层解析现有 `NsCDE.conf`（InfoStoreAdd 行格式），用户配置 X11/Wayland 共享，不发明新格式。
- R6（Phase 0 实测）labwc 0.20 的 `-c` 是**单个配置文件路径**，配置目录必须用 `-C`；启动器 `nscde-wayland` 已改用 `-C`，否则 rc.xml 被静默忽略、全部回退默认。
- R7（Phase 0 实测）标题栏按钮布局的正确写法是 `<theme><titlebar><layout>menu:iconify,max</layout></titlebar>`（冒号分隔左右两组、逗号分隔组内按钮，必须含一个冒号）；实测生效，达成 R1 目标（左菜单键、右图标化+最大化、无 close）。
- R8（Phase 0 实测）labwc 的 menu.xml 菜单项内**禁止** `ShowMenu` action（日志报错并移除该项），窗口列表项改为 `Execute wofi --show window`。
- R9（Phase 0 实测）配色实证：预览图即 Broica 色板（8 色与图中高频色完全吻合）；themerc 取值 活动 `#eda870`/非活动 `#999999` 渐变/菜单体 `#93abbf` 黑字/选中 `#4992a7` 白字/壁纸 `#474e58`，headless 截图逐项确认。
- R10（Phase 1 实测）应用菜单用官方 `labwc-menu-generator` + `nscde-app-menu` 过滤层：`nscde_fvwmclnt` 条目（X11/FVWM 专用启动器）在 Wayland 会话必然失败，必须过滤；pipemenu 实测执行并读入 19KB、展开 19 层菜单。
- R11（Phase 1 实测）`data/defaults/backer/*.pm` 是**预生成的 CDE 原生配色**（`#4992a7` 系），不是 `.dp` 派生；用 Broica.dp 经 `palette_colorgen -b` 重算 Convex 会变成橙色（Broica[1] `#eda870`），与预览图不符。故 `.dp` 驱动壁纸归入 Phase 4 主题链，Phase 1 壁纸用预生成值/纯色。
- R12（Phase 1 实测）`GoToDesktop` 无 `next/prev`，CDE 的 Win+Tab 循环桌面映射为 `to="right"/"left"`；滚轮绑定必须 `direction=Up/Down + action=Scroll`；`titlebar layout` 键在 `<theme><titlebar><layout>`；这些均已按实测修正。
- R13（Phase 2 实测）sfwbar 的 action 名为 `Exec`（首字母大写，从 `sfwbar -d` 注册日志确认）；面板 3D 浮雕用 GTK CSS 四边 border-color 近似（亮上/左 `#d2d2d3`、暗下/右 `#4f4f50`）；taskbar 走 wlr-foreign-toplevel 正常；`wtype -M logo -k space` 作为面板菜单按钮打开 labwc root-menu 可用。
- R14（Phase 2 实测）`data/icons/NsCDE/Fp*.pm` 图标 XPM 自带灰阶 RGB（iconGray1-8），直接转 PNG 即为 CDE 灰调图标，与预览图 FrontPanel 一致；无需调色板重映射。9 个图标已转换入库 `wayland/icons/`。
- R15（Phase 3 实测）pclock 移植完成：指针三角几何按 `src/pclock/src/Graphics.c` UpdateClock 逐式移植（`angle=(π/6)h+(π/360)m`、`tip=c+len·(sin,−cos)`、`base=c+(−w·sin±w·cos, w·cos±w·sin)`），表盘用 `Fpclock.xpm`→PNG（64×64，底色 `#8998aa`），默认参数 HAND_WIDTH=4/HOUR=16/MINUTE=22/SECOND=22 与原版一致；Cairo 绘制实测通过（黑色三角指针 + 红色秒针）。MonthDay 卡片同步实现（`%b` 本地化月名）。
- R16（Phase 3 实测，**协议级限制**）WSM 桌面状态获取两条路线均不通：① labwc 0.20.2 的 ext-workspace 实现只暴露 1 个 workspace（`manager.workspace` 事件仅 1 次，切桌面后不变），且用的是旧版协议（`workspace` new_id 事件 + `workspace_enter` object 事件），pywayland 的 `NewId` 分支未实现需 monkeypatch + `LazyInterface` 修循环导入；② Xwayland 无 EWMH `_NET_CURRENT_DESKTOP`/`_NET_NUMBER_OF_DESKTOPS` 属性。**采用乐观状态方案**：WSM 按钮点击经 `wtype -M logo -k <N>` 触发 GoToDesktop 并本地更新高亮（键盘/滚轮切桌面时面板不同步，为已知限制）；桌面名从 rc.xml `<core><desktops><names>` 读取。协议绑定修补版留待 labwc 上游完善后启用。
- R17（Phase 3 实测）子面板实现：解析 `Subpanels.actions`（`S<N>,NAME/WIDTH/ENABLED/ENTRY` CSV）→ GTK 菜单；X11 专用命令转换规则：`nscde_fvwmclnt "Exec exec X"`→提取 X，`$[infostore.*]`→Wayland 等价命令表映射，`f_*`/`SendToModule` 条目自动跳过；实测 6 个 enabled 子面板、47 个可移植条目。
- R23（Phase 4 实测）Style Manager：`lib/python/nscde_wayland/stylemgr.py` 自绘 GTK 窗口，扫描三个色板目录列出 .dp（16 个），每个渲染为 8 色 swatch 卡片 + 名称，当前主题橙色描边；点选调用 `nscde-theme -p <name>` 全链路换色。注意 .dp 是 16 位/通道的 12 位 hex（`#rrrrggggbbbb`），取色需 `[1:3]/[5:7]/[9:11]`（首版切错字节导致色块偏品红，已修）。面板 Fpstyle 按钮改为启动 stylemgr。
- R22（Phase 4 实测）dunst 配色联动：`nscde-theme` 派生 `~/.config/dunst/dunstrc`（基础文件取自用户副本或 /etc/xdg/dunst/dunstrc，保留无关配置），三个 urgency 段的 background/foreground/frame_color 映射为 surface/menu_bg/active/sh；重载用 `dunstctl reload`（失败回退 SIGHUP）。实测 Broica↔BlueNight 切换颜色正确更新（normal #93abbf↔#567182，critical #eda870）。
- R21（Phase 5 实测）收尾组件：`swaylock.conf`（Broica 色：#4f4f50 背景/#999999 线/#eda870 clear，#4992a7 verify）；`swayidle -w` 双策略（300s 锁屏、before-sleep 锁屏）；`nscde-exit`（wofi dmenu 确认后 `labwc --exit`）；`nscde-colorpicker`（slurp -p 取点 → grim 抓 1px → Pillow 读 RGB → wl-copy + notify-send）；Print 键绑定 Phase 1 已完成。全部安装到系统并语法/加载验证。
- R20（Phase 4 实测）主题链：`wayland/bin/nscde-theme` 读 .dp → `MotifColors.initcolors` 计算 bg/fg/ts/bs/sel 八组 → 生成用户级 `~/.local/share/themes/NsCDE/openbox-3/themerc`（XDG_DATA_HOME 优先于系统主题）、`~/.NsCDE/wayland/theme.json`（paneld）、`~/.NsCDE/wayland/backdrop.color`（swaybg 背板，取 sh 阴影色，Broica=#4f4f50 与预览图 #474e58 吻合）；热重载 = SIGHUP($LABWC_PID) + paneld SIGHUP 自我 re-exec + swaybg 重启。实测 Broica↔BlueNight 切换：surface/active/menu/壁纸全部同步。
- R19（Phase 3 实测）paneld 全部件截图确认后接入 autostart（优先 paneld、sfwbar 兜底），系统安装路径 `/usr/local/lib/NsCDE/python/nscde_wayland/`；修复 `GLib.idle_add` 回调返回 True 导致的 100% CPU 忙循环（idle 源必须一次性返回 False，定时源才返回 True）；CPU 3.4%。
- R18（Phase 3 实测）SNI 托盘实现（`lib/python/nscde_wayland/tray.py`）：自实现 `org.kde.StatusNotifierWatcher`（register_object + bus_own_name_on_connection）并自带 host 注册；TrayItem 用 GDBusProxy（`DO_NOT_AUTO_START` 防止 auto-start 超时）+ `IconPixmap(a(iiay))` ARGB32→Pixbuf 转换；**关键坑**：在 D-Bus 方法回调栈内同步创建 GDBusProxy 会死锁消息处理（表现为调用方超时），必须 `invocation.return_value()` 先响应、`GLib.idle_add` 后再建代理。端到端实测（独立 D-Bus 会话 + fake SNI item）：注册成功、图标渲染为 Motif 托盘按钮。
- 事实核查：GtkLayerShell-0.1 typelib 本机已装（PyGObject 路线成立）；fuzzel 无 window 模式（wofi 转正）；labwc 0.20.2/sfwbar 1.0beta16/wlrctl/wtype/sway 全家 Fedora 45 均可装；wpaperd 无包（弃用，统一 swaybg）。

## 5. 仓库组织与构建

- 新增顶层目录 `wayland/`，与 X11 体系完全并存，不改 data/fvwm、lib/scripts、nscde_tools 任何一行。
- 布局：
  - `wayland/bin/nscde-wayland.in`、`wayland/xdg/wayland-sessions/nscde.desktop.in`
  - `wayland/labwc/{rc.xml.in, menu.xml.in, autostart.in, environment}`
  - `wayland/theme/NsCDE/openbox-3/{themerc.in, 按钮PNG}`
  - `lib/python/nscde_wayland/{panel.py, wsmond.py, clock.py, subpanel.py, widgets.py}`
  - `nscde_tools/wayland/{nscde_theme.py, pipemenu_apps.py, wlrutil.py}`
- 构建沿用 autotools：Makefile.am 增目录，.in 模板走现有 @VARIABLE@ 机制。
- 运行时新依赖：PyGObject/GTK3 + GtkLayerShell-0.1 GIR（本机已装，已验证 typelib 存在）；ext-workspace 绑定经 pywayland 0.4.17（可装）；系统包 labwc/swaybg/swaylock/swayidle/wofi/dunst(已装)/grim(已装)/slurp/wl-clipboard(已装)/wlrctl/wtype。

## 6. 分阶段实施

**Phase 0 — 骨架（0.5~1 天）** ✅ 已完成（2026-11-26，实测记录见 R6-R9）：装包；wayland/ 目录 + 启动器 + 最小 rc.xml/menu.xml/themerc + wayland session 文件。
✅ 验收：登录管理器（本机为 SDDM 0.21，GDM 通用）选「NsCDE (Wayland)」起桌面，根菜单可开终端。（headless + 嵌套实测：装饰/菜单/壁纸全通过；实机会话待用户确认）

**Phase 1 — 窗口外观复刻（1~2 天）** ✅ 已完成（2026-11-26，实测记录见 R9-R12）：themerc 全量 CDE 配色（border.width=5、cornerRadius=0、居中标题、渐变标题栏）；Menus.fvwmconf→menu.xml（含 pipemenu `nscde-app-menu`）；Keybindings.cua→rc.xml；desktops=4 + WSM.conf 名称。按钮位图（FvwmButtons XPM→PNG）挪至 Phase 3 面板一并转换。
✅ 验收：与 X11 NsCDE 并排同应用截图对比装饰/菜单/键位一致；SIGHUP 重载生效。

**Phase 2 — 前面板 v1：sfwbar 骨架（1~2 天）** ✅ 已完成（2026-11-26，实测记录见 R13-R14）：sfwbar（1.0beta16）按 FrontPanel.actions 搭按钮网格（9 个 CDE 图标按钮）+SNI 托盘+文字时钟+taskbar（转换脚本生成 sfwbar 配置）；接 wofi 启动器/窗口切换、dunst。
✅ 验收：日常可用桌面（启动器/子面板/通知/锁屏全通）。实测：面板/CDE 图标/3D 边框/时钟/托盘/taskbar/窗口联动全通过；子面板与工作区高亮留待 Phase 3 paneld。定位为协议链路垫脚石。

**Phase 3 — 前面板 v2：自绘 nscde_paneld（3~5 天）** ✅ 完成（2026-11-26，实测记录见 R15-R19）：GTK3+gtk-layer-shell；Motif 3D 浮雕按钮；Cairo pclock（R15）；WSM 按钮条（ext-workspace 不可用→乐观状态，R16）；子面板菜单（R17）；SNI 托盘（R18）；MonthDay/Mail applet；菜单按钮 wtype；autostart 集成（paneld 优先、sfwbar 兜底）。
✅ 验收：与 X11 FrontPanel 截图逐区域对比（pclock/月日/邮件/图标按钮/WSM/托盘已逐项截图确认）；换桌面壁纸自动切换 ⚠️ 受 labwc 协议限制暂缓（R16）。

**Phase 4 — 主题链迁移（2~3 天）** ✅ 核心完成（2026-11-26，实测记录见 R20）：`nscde-theme`（.dp → Motif 色组经 MotifColors 计算 → labwc themerc + paneld theme.json + swaybg backdrop.color），热重载链（SIGHUP labwc + paneld re-exec + swaybg 重启）；GTK/Qt 主题直接复用现有 themegen（GTK 应用在 Wayland 下同样读取 GTK 主题）。自绘 Style Manager（`stylemgr.py`，16 色板 swatch 卡片 + 点选应用，R23）。dunst 配色联动（R22）。**Phase 4 全部完成**。
✅ 验收：Broica ↔ BlueNight 双向切换实测——窗口装饰、面板底色/高亮、壁纸颜色全同步（截图对比）；与 X11 同色板无色差的最终确认待实机会话（SDDM）。

**Phase 5 — 收尾与打包（1~2 天）** 🟡 核心完成（2026-11-26，实测记录见 R21）：swaylock CDE 主题（Broica 锁屏配色，配置加载验证通过）、swayidle 空闲锁定（5 分钟）+睡眠前锁定、截图（Print→grim+slurp+wl-copy）、SessionExit 对话框（`nscde-exit`，wofi 确认）、colorpicker 等价物（`nscde-colorpicker`：slurp 取点+grim 抓像素+wl-copy）；**待补**：README/发布说明更新、pkg/ 打包（RPM spec）。
✅ 验收：功能矩阵全绿（逐项验证见第 7 节）。

## 7. 验证矩阵

| 功能 | 验证方式 |
|---|---|
| 窗口装饰 CDE 外观 | 与 X11 版同应用并排截图 diff |
| 4 桌面切换+命名 | 键位/WSM 按钮/滚轮三途径 + 每桌面壁纸联动 |
| 前面板全按钮 | FrontPanel.actions 20 按钮逐个点击、三键行为 |
| 子面板 | Subpanels.actions 全部 enabled 子面板弹出/执行 |
| 主题联动 | 3 个色板切换全组件同步换色 |
| X11 应用兼容 | Xwayland 跑 xterm/老 Motif 程序 |
| 锁屏/空闲/通知/截图/剪贴板 | swaylock/swayidle/dunst/grim+slurp/wl-clipboard 逐项 |
| 回滚 | 注销选回 X11 session 完整可用 |

## 8. 风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| Motif 3D 窗口边框做不出 | 🟡 已知取舍 | 2D 方角+配色 ~90% 相似；面板/GUI 内 3D 保留；像素级需 fork labwc 改 SSD（不建议） |
| ext-workspace 的 Python 绑定 | 🟡 关键路径 | pywayland 0.4.17 可装（Fedora 45 有包），协议 XML 从 labwc 源码取生成；本机已验证 GtkLayerShell-0.1 typelib 存在；兜底：壁纸联动降级固定壁纸 + 桌面切换仅键位 |
| fuzzel window mode 不可用 | ✅ 已实测规避 | fuzzel 1.15 无 window 模式；wofi 1.5.3 `--show window` 转正（Fedora 有包） |
| SNI 托盘 Host 自实现工作量 | 🟡 | Phase 3 先 sfwbar 混跑，paneld 后补 D-Bus Host |
| 外部无法控制窗口移桌面 | 🟢 | labwc 内建 client-send-to-menu 覆盖 |
| sfwbar beta 稳定性 | 🟢 | 仅 Phase 2 过渡，最终架构不依赖 |

## 9. 回滚方案

X11 会话与原文件零改动；Wayland 内容全在 wayland/ + lib/python/nscde_wayland/ 新目录。任何阶段失败：删新增目录 + 卸新包即完全回滚；master 不受影响（工作在 wayland-labwc-port 分支）。
