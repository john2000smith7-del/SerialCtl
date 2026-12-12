# Win32 运行截图和右栏尺寸

这份资料用于审查 Qt 前端的布局和交互基线。V2.0.32 源码对应 `a3cc142fdda948cab05f08eaa46a90ba6a6dc438`。Qt V3.0.0 开发工作在 `feat/qt_quick_v3.0.0_20261212_1240` 进行。实施方可在本交接分支补充 `win32-baseline-review.md` 后提交审查。

## 运行环境

- Win32 x64 程序使用 LLVM-MinGW 和 Release 配置交叉编译，CMake 配置为 `SERIALCTL_CROSS_SMOKE=ON`。截图来自 Wine 10.0 上实际运行的程序，窗口客户绘制区域截图为 1292 × 726 像素。
- 补拍右栏时，Xvfb 配置为 96 DPI，Windows API 的 `GetDpiForWindow` 和 `GetDeviceCaps(LOGPIXELSX/LOGPIXELSY)` 均返回 96。DPI 探测输出随截图附上。
- 截图中运行的交叉构建 EXE 的 SHA-256 为 `286eda2726f707ebf987d1a256bd6c3707a71baa0a9ee88566d403945c03ce3e`。
- 同提交另有 Windows MSVC CI 的便携候选 ZIP，SHA-256 为 `13be0342d2847423a54eec320225a32006aaa77621579ed4b5a42123515bae62`。这些截图使用上述交叉构建的 EXE。[候选包](https://github.com/john2000smith7-del/SerialCtl/actions/runs/48929476911/artifacts/16596619995)

## 空终端的右栏状态

下表是补拍 PNG 的第 260 行像素扫描结果。坐标从截图左边的 x=0 开始，包含边框和区间两端。使用同一窗口尺寸，点击右上角的右栏箭头两次，应用设置依次为展开、收起、展开。

| 状态 | 左栏 | 中间终端 | 右栏 | 截图 |
| --- | --- | --- | --- | --- |
| 展开 | x=12–189，178 px | x=202–919，718 px | x=932–1279，348 px | [展开](win32-runtime/07-terminal-expanded-recapture.png) |
| 收起 | x=12–189，178 px | x=202–1219，1018 px | x=1232–1279，48 px | [收起](win32-runtime/08-terminal-collapsed.png) |
| 再展开 | x=12–189，178 px | x=202–919，718 px | x=932–1279，348 px | [再展开](win32-runtime/09-terminal-reexpanded.png) |

该行像素测得左、右外边距和两处栏间距均为 12 px。这组宽度对应当前窗口和已保存的分栏状态。其他窗口宽度和 DPI 以实际布局规则为准。

## 其余截图与验证范围

- [送花开场](win32-runtime/01-startup-flowers.png) · [空终端](win32-runtime/02-terminal.png) · [电源页](win32-runtime/03-power.png) · [AI 页](win32-runtime/04-ai.png)
- [终端收到日志](win32-runtime/05-terminal-logs.png) · [滚动回看](win32-runtime/06-terminal-scrolled.png)。本地回环 Telnet 连续发送 120 行日志，滚动时可见日志在固定的水印上方绘制。
- Win7 SP1 原生桌面、终端持续输出时收展的动画流畅度、输入焦点和选区还需实测。现有截图用于第一轮的视觉尺寸和稳定状态验收。
