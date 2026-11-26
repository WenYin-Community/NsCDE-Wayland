# UPSTREAM — fvwm3 (vendored for libfvwmscript)

- **Upstream**: https://github.com/fvwmorg/fvwm3
- **Source tree**: `/home/zemi/MyWork/fvwm3`
- **Commit**: `b7c2ccf5f` (工作树 HEAD；CMake/meson 版本见上游 meson.build)
- **Vendored date**: 2026-11-26

## 内容

| 路径 | 来源 | 说明 |
|---|---|---|
| `FvwmScript/` | `modules/FvwmScript/` | 全部源码（含 `script.y`/`scanner.l`/预生成 `script.c`/`scanner.c`/`Widgets/`/`Scripts/`），移除上游 `meson.build` |
| `libs/` | `libs/` | 全部 `*.h`（75 个，供解析器头文件依赖）+ 协议/工具实现：`Module.c`、`Colorset.c`、`Parse.c`、`Strings.c`、`charmap.c`、`fvwmlib.h`、`defaults.h`、`safemalloc.h` 等 |

## 本地改动

**无**。vendored 文件保持上游原样（含版权头与 GPL-2-or-later 声明）。
新代码（Wayland 窗口层、compatd、parser 接入层）位于 `compat/` 的其他目录，
不修改 vendored 文件。解析器接入见 `docs/phase2-parser-plan.md`：
`compat/parser/` 提供 stub `config.h` 与 10 符号 shim，直接编译上游预生成
`script.c`/`scanner.c`。

## 用途与计划

- Phase 0/1：作为模块协议（`libs/Module.[ch]`、`Module.h` 包格式）与
  Colorset 行格式（`libs/Colorset.c`）的权威参考；PoC 阶段协议由
  `compat/compatd` 自行实现（代码量小、格式已实测确认）。
- Phase 2：以 `FvwmScript/` 为基线，新增 Wayland 后端（替换
  `FvwmScript.c` 的 Xlib 窗口层、`Widgets/*` 的 `X11base` 绘制层），
  语言层 `script.y`/`scanner.l`/`Instructions.c` 尽量原样。
- 许可证：GPL-2.0-or-later（与 NsCDE GPLv3 兼容，组合作品按 GPLv3 分发）。

## 同步方法

```sh
rsync -a --delete /home/zemi/MyWork/fvwm3/modules/FvwmScript/ compat/vendor/fvwm3/FvwmScript/
# libs 子集按需手工同步
```

同步后更新本文件的 upstream commit，并检查 diff 是否触及移植改动点。
