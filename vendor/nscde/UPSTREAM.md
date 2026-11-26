# UPSTREAM — NsCDE (vendored data & tools)

- **Upstream**: NsCDE（Not so Common Desktop Environment）
- **Source tree**: `/home/zemi/MyDev/NsCDE`（已执行 configure 的工作树）
- **Vendored date**: 2026-11-26
- **原则（审核决议 Q3/Q8/Q9）**：完全独立——运行时不读取系统安装的 NsCDE；
  数据与工具原样 vendor，不改写。

## 内容

| 路径 | 上游来源 | 说明 |
|---|---|---|
| `lib/scripts/` | `lib/scripts/` | 39 个 FvwmScript 脚本（已生成的无占位符版本，非 `.in` 模板） |
| `nscde_tools/` | `nscde_tools/` | ksh93/Python 工具（colormgr、fontmgr、backdropmgr、palette_colorgen、confset、ised、generate_subpanels 等）及 `FvwmScripts/`（GWM/Splash/Notifier 生成器） |
| `data/fvwm/` | `data/fvwm/` | fvwmconf 体系（compatd 读取 Colorset/ImagePath/*FvwmScript*/InfoStore 等） |
| `data/defaults/` | `data/defaults/` | FrontPanel/Subpanels/WSM 数据及其余默认文件 |
| `data/palettes/` | `data/palettes/` | 77 个 `.dp` 色板（原仓库根 `palettes/` 归并） |
| `data/icons/` | `data/icons/` | FvwmScript 图标 XPM/PM 库（原 `icons-src/` 归并 + `cursors/`） |
| `data/backdrops/` | `data/backdrops/` | 168 个 CDE backdrop（原 `backdrops-src/` 归并） |
| `data/fontsets/` | `data/fontsets/` | 字体集定义（DefaultFont 来源） |
| `po/` | `po/` | gettext 翻译源（.po） |

## 未 vendor（有意排除）

- `ThemeGtk.py` / `SpritesGtk2` / themegen：GTK2 主题生成，不在兼容层必需路径
  （审核决议 Q9；核实时已确认色板/字体/壁纸链零 GTK 依赖）。
- `.in` 模板、`Makefile*`、`*_config.h`：构建期产物，vendor 使用生成后的成品。
- `src/`（pclock 等 X11 C 程序）：pclock 按方案由 libfvwmscript 以 C cairo 重写，
  仅几何公式参考，不 vendor 可执行源码。

## 同步方法

```sh
SRC=/home/zemi/MyDev/NsCDE
rsync -a --exclude='*.in' --exclude='Makefile*' "$SRC/lib/scripts/" vendor/nscde/lib/scripts/
rsync -a --exclude='*.in' --exclude='Makefile*' "$SRC/nscde_tools/" vendor/nscde/nscde_tools/
rsync -a --exclude='Makefile*' "$SRC/data/fvwm/" vendor/nscde/data/fvwm/
# 其余目录同理；同步后核对 diff，更新本文件日期
```

## 运行时依赖

- `ksh93`：colormgr/fontmgr/backdropmgr/ised/generate_subpanels/GWM 等
- `python3`（stdlib）：palette_colorgen、confset
- 无 GTK / PyGObject 依赖

## 本地规范化（非内容改动）

- `nscde_tools/` 与 `nscde_tools/FvwmScripts/` 下的脚本人为置为可执行
  （0755）：上游 `tools_SCRIPTS` 安装即为此形态，且 FvwmScript 的
  `GetOutput` 会直接执行 `$NSCDE_TOOLSDIR/getfont` 等工具。文件内容
  未做任何修改。
