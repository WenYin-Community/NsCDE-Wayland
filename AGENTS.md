# NsCDE-Wayland 工作区说明

## 项目目标（当前方向）

在 labwc（Wayland 合成器）上**完整兼容原 NsCDE 的 FvwmScript 生态**：原项目
`/home/zemi/MyDev/NsCDE` 的 39 个 FvwmScript 脚本（26,724 行）零改动运行。
关键决策（用户已定）：

- **禁止 Xwayland**，一切 Wayland 原生；
- **不用 Python/PyGTK 面板**（旧 panel.py/stylemgr.py/tray.py 路线已删除）；
- 旧代码尽量不改：bison/flex 语法源（fvwm3 `script.y`/`scanner.l`）与
  脚本本体零改动，重写集中在窗口/渲染后端；
- labwc **不 fork**：0 行改动，兼容层只用公开协议（wlr-foreign-toplevel、
  ext-workspace、layer-shell、SIGHUP）；
- **数据完全独立**（Q3/Q8/Q9）：NsCDE 脚本/配置/工具 vendor 到
  `vendor/nscde/`，运行时不读系统 NsCDE 安装。

核心组件：

- `compat/compatd/`：会话守护，替代 FVWM 本体的服务面——模块孵化（argv
  双管道 fd）、`M_CONFIG_INFO` 配置流合成、FVWM 命令子集解释器、
  InfoStore、定时任务；命令覆盖含 Read/PipeRead/Style/Restart
  （配置期 PipeRead 亦执行），内置 desk/page 变量；
  ext-workspace → `M_NEW_DESK` 事件桥已实现
  （`workspace.c`，更新 `$[desk.n]`/`$[page.*]` 并广播模块）；
  foreign-toplevel 事件桥已实现（`toplevel.c`，向模块推送
  `ToplevelList` 窗口列表）；
- `compat/libfvwmscript/`：`fvwmscript-wl` 前端 + `libfvwmscript-core`
  共享运行时（`fvwm_module_main`、`fvwm_applet_*`）；已接入 vendored
  `script.y` 生成解析器与全部控件，默认走**原生 Bloc/Instr 分派**
  （控制流/Set/Do/SendSignal 参数级执行，属性命令单条 repr 回退；
  `NSCDE_WL_DISPATCH=repr` 与 `NSCDE_WL_PARSER=hand` 可回退）；已实现 Init 与 PeriodicTasks
  （每秒，fvwm3 语义）、LaunchScript/SendToScript/ReceivFromScript
  脚本间 IPC（经 compatd 路由）、gettext catalog（UseGettext）与
  PopupMenu xdg_popup 交互；
- `compat/fvwmbuttons/`：**直接移植的 fvwm3 FvwmButtons 布局引擎**（vendor
  上游 parse/button/misc + 30 余平台 shim + 原样 SetButtonSize），
  `fb-layout-probe` 与 `fb_layout_build()` 树 API；paneld `--fvwmconf`
  用其几何渲染原项目 1015×79 面板（不再自写布局）；
- `compat/panel/`：`nscde-paneld`，FrontPanel 宿主——wlr-layer-shell
  底板（79px exclusive zone）+ 同客户端 `wl_subsurface` 嵌入；链接共享
  运行时，可加载多个真实 applet（MonthDayApplet/CheckMailApplet/
  WSM-4/FpLite，autostart 按原项目 Swallow 列表自动传入）；内置
  **pclock**（Btn1，原 X11 fpclock 的 cairo 移植：Fpclock.xpm 钟面 +
  UpdateClock 指针几何，每秒重绘）；
  读取 `Colorset.fvwmconf` 并注入 NSCDE 环境；`actions.c` 解析
  FrontPanel.actions（24 按钮）与 Subpanels.actions（20 组），渲染
  图标按钮条、点击打开子面板并执行条目命令（Phase 4 P4-2）；子面板
  条目图标（P4-2/FP-11）；面板点击转发到嵌入式 applet（P4-6）；
  `sni.c` 提供 StatusNotifierWatcher+Host 托盘（P4-4）；
- `compat/proto/`：fvwm3 模块协议库（字节级兼容，双向 framing 不同：
  模块→fvwm 为文本帧，fvwm→模块为数据包）；
- `compat/tools/wsprobe.c`：ext-workspace-v1 C 客户端（事件桥首块代码）；
- `compat/tools/wlwindow.c`：最小 xdg-shell 测试窗口（窗口列表验收用）；
- `compat/tools/sniitem.c`：最小 StatusNotifierItem（托盘验收用）；
- `compat/tools/wallpaper.c`：每桌面壁纸客户端（layer-shell 背景 +
  ext-workspace 切换，`--map N:PATH`/`--dir`）；
- `compat/test/phase0.sh`：headless labwc 端到端验收；
  `compat/test/scripts-smoke.sh` 启动冒烟、
  `compat/test/scripts-interact.sh` 39 脚本交互矩阵（自动点击首个带
  case 控件/派发首个 case signal 并断言 dispatch；当前 39/39 启动、
  39 派发、0 失败）。

参考源码树：`/home/zemi/MyWork/fvwm3`（模块协议）、`/home/zemi/MyWork/labwc`
（能力边界）、`/home/zemi/MyDev/NsCDE`（脚本与数据）。

## 目录

- `compat/`：兼容层（C，meson）。`compat/build/` 为构建产物（忽略）。
- `compat/panel/`：`nscde-paneld` 源与演示 applet（`applet-demo.script`）、
  layer-shell 协议 XML。
- `compat/vendor/fvwm3/`：FvwmScript 源码 + FvwmButtons 上游源码 + 协议库
  子集（UPSTREAM.md）。
- `vendor/nscde/`：NsCDE 数据/工具全量（UPSTREAM.md）：
  `lib/scripts/`（39 脚本）、`nscde_tools/`、`data/{fvwm,defaults,palettes,
  icons,backdrops,fontsets}/`、`po/`。
- `wayland/bin/`：会话启动器及辅助命令（nscde-app-menu/exit/colorpicker/verify）。
- `wayland/labwc/`：`rc.xml`、`menu.xml`、`autostart`、`environment` 源模板。
- `wayland/theme/`：labwc/Openbox 主题（Broica 静态默认）。
- `wayland/icons/`、`wayland/backdrops/`：运行时 PNG 资源。
- `build/`：根 Makefile 产物，勿手改勿提交。

## 构建与验证

```sh
make                                      # 模板替换 → build/
make compat                               # 兼容层：meson + ninja
make test-compat                          # 全量验收（33 个验收脚本，headless labwc）
make install DESTDIR=/tmp/nscde-stage     # 分阶段安装（含 compat 二进制 + vendor/nscde）
```

兼容层聚焦检查：

```sh
ninja -C compat/build
bash -n wayland/bin/nscde-wayland.in
sh -n wayland/labwc/autostart.in wayland/bin/nscde-verify
sh -n wayland/bin/nscde-exit wayland/bin/nscde-colorpicker
python3 -m py_compile wayland/bin/nscde-app-menu
xmllint --noout wayland/labwc/rc.xml.in wayland/labwc/menu.xml.in
```

安装后跑 `nscde-verify`。新增安装文件必须同步根 `Makefile` 的
build/install/uninstall 三个目标。

## 修改约定

- 只改源文件和 `.in` 模板；`@PREFIX@`/`@DATADIR@`/`@BINDIR@`/`@VERSION@`
  由 Makefile 替换（`@LIBDIR@` 已随 Python 库删除）。
- vendored 文件（`compat/vendor/fvwm3/`、`vendor/nscde/`）保持上游原样；
  本地改动必须记录到对应 UPSTREAM.md。
- 现存 Python 仅 `nscde-app-menu`（pipemenu XML 过滤，stdlib-only，无 GTK）。
  新功能用 C（wayland-client/cairo），勿再引入 PyGTK。
- 用户 labwc 配置在 `${XDG_CONFIG_HOME:-~/.config}/nscde-wayland/labwc`，
  存在可读 `rc.xml` 时整目录优先于系统配置。
- 会话集成：autostart 启动常驻 compatd（无初始脚本）、nscde-paneld
  （FrontPanel + SNI）与条件启动的 nscde-wallpaper；`make install`
  安装四个 compat 二进制与 `<DATADIR>/vendor/nscde` 全量数据。

## labwc/Wayland 关键事实（改兼容层前必读）

- labwc 0.20+ 用 `-C <目录>` 加载配置目录；`-c` 是单文件。
- **`<desktops>` 必须放在 `<labwc_config>` 根级，不能嵌在 `<core>` 内**。
  嵌错会被静默忽略、只有 1 个默认 workspace——旧 R16「ext-workspace 单
  workspace」的根因就是这个（Phase 0 实测修正，见评估文档 §9/§14）。
- ext-workspace-v1 行为正确（每 workspace 一 handle、ACTIVATE、切换
  set_active，`src/workspaces.c`）；用正式版协议 XML 绑定。
- 无 IPC：重载走 SIGHUP/`--reconfigure`，退出 `--exit`；进程控制仅信号
  与 Wayland 协议（README 明示拒绝 dbus/IPC/插件）。
- windowRules：identifier/title 匹配 + 嵌套 action（`ON_FIRST_MAP` 一次性）；
  定位用 `MoveTo`；有 `skipTaskbar`/`serverDecoration`/`fixedPosition`。
- 跨客户端窗口嵌入（swallow/reparent）在 Wayland 协议层不存在；唯一
  路线是同客户端 wl_subsurface（libfvwmscript 进程内方案的基础）。
- 标题栏布局保持 `menu:iconify,max`（CDE 无关闭按钮是有意设计）。
- 模块协议线格式见 fvwm3 `libs/Module.h`：`START_FLAG` + 4×ulong 包头，
  256 ulong 包体；`M_CONFIG_INFO` 流须含 ImagePath/Colorset/*FvwmScript*
  行，以 `M_END_CONFIG_INFO` 结束。两套 framing 不可混用。
- `Main.fvwmconf` 的 `$[NSCDE_LIBDIR]` 等变量需 compatd 在解析前注入，
  否则 `*FvwmScriptPath` 展开为空。
- xdg-shell v4 起服务端会发 `configure_bounds`，监听器必须注册，否则
  libwayland 终止客户端。

## 文档可信度

- **`docs/fvwmscript-compat-evaluation.md`：当前主方案**——完整移植评估
  （三路源码调研事实、labwc 改动分档与 fork 判据、compatd/libfvwmscript
  架构、命令映射表、Phase 0-5 实施计划），含两轮 grilling 审核决议
  Q1-Q11（§13）与 **Phase 0 执行结果（§14）**。实施前必读。
- **`docs/phase1-actionform-gap-analysis.md`：Phase 1 第 1 步产出**——
  真实 ActionForm 脚本的兼容差距（解析/变量/控件/事件矩阵、fvwm3 语义
  确认、P1-1..P1-10 实现清单与验收 gate）。开始 Phase 1 编码前必读。
- **`docs/phase1-inputform-gap-analysis.md`：Phase 1 gate 第 1 步产出**——
  真实 InputForm 的差距定位（IN-1..IN-12：TextField/ChangeValue/
  GetTitle/GetValue、WindowLocaleTitle、Hidden、每控件 Colorset、
  Schedule 执行、SendToModule alias/M_STRING、SendToScript 后置）
  与 P1-10..P1-14 实现清单、InputForm 验收标准。
- **`docs/phase1-execdialog-gap-analysis.md`：Phase 1 gate 第 2 步产出**——
  真实 ExecDialog 的差距定位（ED-1..ED-10：CheckBox/Value 属性/Add
  等算术函数/单行 If/`$[...]` 展开/ChangeMinValue/GetTitle locale 语义/
  Key 多 token/用户函数降级）与 P1-15..P1-18 实现清单、ExecDialog 验收标准。
- **`docs/phase4-frontpanel-gap-analysis.md`：Phase 4 P4-2 产出**——
  FrontPanel 真实语法（FvwmButtons：24 按钮/20 子面板）、FP-1..FP-12
  差距与实现清单、验收标准。
- **`docs/phase2-parser-plan.md`：Phase 2 第一步产出**——script.y/scanner.l
  构建接入方案：头文件/Feature 宏裁剪、10 个外部符号清单、stub config.h、
  预生成解析器优先 + 可选 bison/flex 重生成、执行引擎 Bloc 迁移三步法；
  含 /tmp 原型实测结果（ActionForm 解析通过）。
- 根 `README.md` 与根 `Makefile`：当前仓库事实。
- `wayland/README.md`：旧 Python 方案验收清单，仅历史参考。
- `docs/wayland-port-plan.md`：已不存在（用户在会话中删除）；其 R6-R8
  协议结论已并入本文件与评估文档。
