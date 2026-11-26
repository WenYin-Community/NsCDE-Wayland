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
  ext-workspace、layer-shell、SIGHUP）。

规划中的核心组件（尚未落地）：

- `fvwm-compatd`：会话守护，替代 FVWM 本体的服务面——模块孵化（argv 双
  管道 fd，见 fvwm3 `fvwm/module_list.c`）、`M_CONFIG_INFO` 配置流合成、
  FVWM 命令子集解释器、窗口事件桥、InfoStore、FrontPanel 宿主；
- `libfvwmscript`：fvwm3 FvwmScript 移植库，双形态——对话框走独立进程 +
  xdg-shell；applet 在面板宿主进程内以 wl_subsurface 嵌入（Swallow 的
  唯一可行等价物）。

参考源码树：`/home/zemi/MyWork/fvwm3`（模块协议）、`/home/zemi/MyWork/labwc`
（能力边界）、`/home/zemi/MyDev/NsCDE`（脚本与数据）。

## 目录

- `wayland/bin/`：会话启动器及辅助命令（nscde-app-menu/exit/colorpicker/verify）。
- `wayland/labwc/`：`rc.xml`、`menu.xml`、`autostart`、`environment` 源模板。
- `wayland/theme/`：labwc/Openbox 主题（Broica 静态默认）。
- `wayland/icons/`、`wayland/backdrops/`：运行时资源；`icons-src/`、
  `backdrops-src/` 为原始 XPM 资源（gdk-pixbuf 可直接读 XPM，无需转换）。
- `palettes/`：82 个 `.dp` 色板；`defaults/`：FrontPanel/Subpanels/WSM 数据
  （沿用 X11 会话格式，compatd 将直接解析）。
- `build/`：Makefile 重建产物，勿手改勿提交。

## 构建与验证

```sh
make                                      # 模板替换 → build/
make clean
make install DESTDIR=/tmp/nscde-stage     # 分阶段安装
```

无自动化测试/lint/typecheck。聚焦检查：

```sh
bash -n wayland/bin/nscde-wayland.in
sh -n wayland/labwc/autostart.in wayland/bin/nscde-verify
sh -n wayland/bin/nscde-exit wayland/bin/nscde-colorpicker
python3 -m py_compile wayland/bin/nscde-app-menu
xmllint --noout wayland/labwc/rc.xml.in wayland/labwc/menu.xml.in
```

安装后跑 `nscde-verify`（依赖/文件/XML 检查）。新增安装文件必须同步
根 `Makefile` 的 build/install/uninstall 三个目标。

## 修改约定

- 只改源文件和 `.in` 模板；`@PREFIX@`/`@DATADIR@`/`@BINDIR@`/`@VERSION@`
  由 Makefile 替换（`@LIBDIR@` 已随 Python 库删除）。
- 现存 Python 仅 `nscde-app-menu`（pipemenu XML 过滤，stdlib-only，无 GTK）。
  新功能按新方向用 C（wayland-client/cairo）实现，勿再引入 PyGTK。
- 用户 labwc 配置在 `${XDG_CONFIG_HOME:-~/.config}/nscde-wayland/labwc`，
  存在可读 `rc.xml` 时整目录优先于系统配置。

## labwc/Wayland 关键事实（改兼容层前必读）

- labwc 0.20+ 用 `-C <目录>` 加载配置目录；`-c` 是单文件。
- 无 IPC：重载走 SIGHUP/`--reconfigure`，退出 `--exit`；进程控制仅信号
  与 Wayland 协议（README 明示拒绝 dbus/IPC/插件）。
- ext-workspace-v1 实现正确（每 workspace 一 handle、ACTIVATE、切换
  set_active，`src/workspaces.c`）；旧「单 workspace」实测（R16）疑为
  pywayland 旧 draft XML 误判——写兼容层时用正式版协议 XML 复测。
- windowRules：identifier/title 匹配 + 嵌套 action（`ON_FIRST_MAP` 一次性）；
  定位用 `MoveTo`；有 `skipTaskbar`/`serverDecoration`/`fixedPosition`。
- 跨客户端窗口嵌入（swallow/reparent）在 Wayland 协议层不存在；唯一
  路线是同客户端 wl_subsurface（libfvwmscript 进程内方案的基础）。
- 标题栏布局保持 `menu:iconify,max`（CDE 无关闭按钮是有意设计）。
- 模块协议线格式见 fvwm3 `libs/Module.h`：`START_FLAG` + 4×ulong 包头，
  256 ulong 包体；`M_CONFIG_INFO` 流须含 ImagePath/Colorset/*FvwmScript*
  行，以 `M_END_CONFIG_INFO` 结束。

## 文档可信度

- 根 `README.md` 与根 `Makefile`：当前仓库事实。
- `wayland/README.md`：旧 Python 方案验收清单，仅历史参考。
- `docs/wayland-port-plan.md`：旧移植实施记录（R1-R23），其中协议实测
  结论（R6-R8、R16）仍有价值，但 Python 路线（R15/R17-R23）已被废弃。
