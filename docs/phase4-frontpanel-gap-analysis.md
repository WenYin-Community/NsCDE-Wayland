# Phase 4 差距分析：FrontPanel.actions 与 20 个子面板

- **日期**：2026-11-26
- **状态**：差距分析 + P4-2 实现
- **前置**：P4-1 ext-workspace 事件桥（commit dec8db3）

---

## 1. 真实语法（源码实测）

FrontPanel 不是 FvwmScript，而是 **FvwmButtons**：

| 文件 | 行数 | 作用 |
|---|---|---|
| `vendor/nscde/data/defaults/FrontPanel.actions` | 103 | 24 个按钮定义（Btn1..Btn20 + FpExit/FpLock/FpLite/FpPGM） |
| `vendor/nscde/data/defaults/Subpanels.actions` | 159 | 20 个子面板（S1..S20）：NAME/WIDTH/ENABLED/ENTRY |
| `vendor/nscde/data/fvwm/FrontPanel.fvwm3.fvwmconf` | 561 | FvwmButtons 容器/几何/Action（引用 actions 生成的按钮） |
| `vendor/nscde/data/fvwm/Subpanels.fvwmconf` | 32 | 选择器：`generate_subpanels` 生成 `~/.NsCDE/Subpanels.fvwm3.fvwmgen` |
| `vendor/nscde/nscde_tools/generate_subpanels` | — | 把 Subpanels.actions 展开为 20 个 `NsCDE-SubpanelN` FvwmButtons 配置 |

### 1.1 FrontPanel.actions

```
按钮名,图标,鼠标键,类型/命令类,命令
Btn9,NsCDE/Multimedia.l.pm,M1,FVWM,SendToModule FrontPanel PressButton NsCDE-Subpanel9
Btn1,__APPLET__,M1,"Swallow (Respawn) \"pclock\" ...",Exec exec $[infostore.browser]
```

- 图标：`NsCDE/*.pm|.xpm`、`__APPLET__`（Swallow applet）、`__ICON8__`（占位）；
- 类型：`FVWM`、`NOCHK`、`true`、`$[infostore.*]`、`__SPECIAL8__`；
- 命令：FVWM 函数（`f_*`）、`Exec exec ...`、`SendToModule ...`、裸命令。

### 1.2 Subpanels.actions

```
S9,NAME,$[gt.Multimedia]
S9,WIDTH,200
S9,ENABLED,1
S9,ENTRY,<标题>,<检查类型>,<图标>,<命令>
```

20 组（S1..S20），每组 WIDTH 默认 194、ENABLED 0/1；ENTRY 行 = 子面板菜单项。

---

## 2. 当前实现差距

| # | 差距 | 影响 | 本步处理 |
|---|---|---|---|
| FP-1 | 无 FrontPanel.actions 解析器 | 面板按钮全部缺失 | **实现**（`actions.c`，24 按钮） |
| FP-2 | 无 Subpanels.actions 解析器 | 20 个子面板缺失 | **实现**（NAME/WIDTH/ENABLED/ENTRY） |
| FP-3 | paneld 无按钮布局/绘制 | 面板只有背景与 applet | **实现**（48px 图标按钮条） |
| FP-4 | paneld 无输入（seat/pointer） | 按钮/条目不可点击 | **实现**（真实点击 + 测试钩子） |
| FP-5 | 无子面板浮层 | 点按钮无响应 | **实现**（subsurface 浮层，标题+条目） |
| FP-6 | 无命令执行 | 条目点击无动作 | **完成**：`Exec`/裸命令 `sh -c`；FVWM 函数/`SendToModule`/`$[...]` 记录降级（paneld 无模块连接） |
| FP-7 | 图标加载 | 按钮空白 | **实现**：gdk-pixbuf 按 ImagePath 加载 PNG/XPM，失败画占位块 |
| FP-8 | FvwmButtons 几何（fvwm3.fvwmconf 561 行 PipeRead/容器） | 布局不完全等价 | **设计决策（已关闭）**：采用固定等距按钮条；容器几何依赖运行时 f_ 函数（未在兼容层执行），属视觉细节，不影响 actions/子面板/命令功能 |
| FP-9 | `__APPLET__` Swallow 按钮 | pclock/MonthDay/CheckMail 位置 | 位置保留（applet 由 paneld 的 subsurface 另行嵌入）；按钮占位 |
| FP-10 | `__ICON8__`/`__SPECIAL8__` 用户占位 | 第 8 按钮 | 显示占位图标，点击按空命令处理 |
| FP-11 | 子面板图标（ENTRY 第 3 字段） | 条目只有文字 | **完成**：18×18 图标，ImagePath 多路径（vendor `NsCDE/` + 系统图标主题） |
| FP-12 | 子面板 ENABLED=0 | 真实 Fvwm 仍可打开（按钮存在） | 全部 20 组可打开 |

---

## 3. 实现清单（P4-2）

1. `compat/panel/actions.[ch]`：解析两个 actions 文件（逗号字段、引号命令、注释）；统计与查找 API。
2. `paneld`：
   - `--frontpanel PATH` / `--subpanels PATH`（显式启用，避免影响既有测试）；
   - 面板按钮条：48px 步进、32×32 图标（gdk-pixbuf + 占位回退）；
   - wl_seat/wl_pointer：真实点击按钮/子面板条目；
   - 子面板 subsurface：宽=WIDTH、高=标题+条目×24，浮于面板上方；
   - 命令执行：剥 `Exec ` 前缀后 `fork/exec /bin/sh -c`；`FVWM`/`f_*`/`SendToModule` 记录；
   - 测试钩子 `NSCDE_PANEL_AUTOCLICK_MS/_BTN/_ENTRY`。
3. 验收 `compat/test/p4-2-frontpanel.sh`：
   - 真实文件：`frontpanel: 24 button(s), 20 subpanel(s)`；
   - 自动点击 Btn9 → 打开 S9（条目数断言）；
   - 截图：按钮图标区域非背景像素；子面板条目文本像素；
   - 临时 actions：按钮 → S1 条目 `touch marker` → marker 存在（命令执行链路）。

## 4. 验收标准

- 24 按钮 / 20 子面板全部解析（统计与真实文件一致）；
- 点击（测试钩子模拟）能打开任意子面板并渲染条目；
- 条目命令可执行（marker 证据）；
- `make test-compat` 27 项全绿。
