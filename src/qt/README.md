# SerialCtl V3.0.0 Qt Quick 第一轮

对照 [V2.0.32 Win32 运行基线](../../docs/reviews/V2.0.32-christmas-theme/win32-baseline-review.md) 开发。独立 CMake 入口，原 Win32 目标、发布和升级流程保持原样。

- Qt 5.15 使用软件场景图。QRC 内嵌 QML、原工具栏图标、节日装饰及红围巾猫图集。默认圣诞主题，依次切换到深色、浅色、圣诞。主题在本次运行内生效。
- 左侧连接列表与中间终端支持单个 UTF-8 Telnet 会话。后台进程直接编译原 TcpConnection、QueuedConnection 和解码器。Qt 通过 QProcess 管道传输数据和网格大小，终端直接使用 TerminalModel。Telnet 明文传输，请在可信测试网络使用。
- 鼠标拖选后自动复制，右键或 Ctrl+Shift+V 粘贴。Shift+PageUp、Shift+PageDown 翻页，Shift+End 回到底部。右栏收展可中途反向，宽度稳定后再重排终端。
- 命令笔记当前只读，运行、保存、导入导出、SFTP、传输及其他连接入口尚未接入。RunNotebook 依赖原 MainWindow 的调度与状态，如需改动业务逻辑，先提交边界说明供确认。

## Windows 构建目标

使用含 Quick Controls 2、Qt Quick Window 和对应 QML 插件的 Qt 5.15 x64 开发环境。以下命令在仓库根目录执行，Qt 路径按安装位置调整。

```powershell
cmake -S src/qt -B build/qt -DCMAKE_PREFIX_PATH=C:/Qt/5.15.2/msvc2019_64 -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt --config Release
ctest --test-dir build/qt -C Release --output-on-failure
windeployqt --release --qmldir src/qt/qml build/qt/Release/serialctl-qt.exe
```

保留同目录下的 serialctl-telnet.exe。测试另需 Qt Network。上述 Windows 构建、Win7 SP1 真机、不同 DPI、完整打包及升级均待验证。

## Linux 与 Wine 联调

需要 Qt 5.15 开发包及上述 QML 模块、CMake 3.20+、Ninja、LLVM-MinGW 和 Wine。将交叉编译器加入 PATH 后在 Bash 中执行。

```bash
cmake -S src/qt -B build/qt -G Ninja -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt
(
  cd src
  x86_64-w64-mingw32-g++ -static -std=c++17 -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
    -Iconnections -Iplatform -Iterminal -Ixfer qt/TelnetHost.cpp \
    connections/{TcpConnection,QueuedConnection,NetworkConnect,ChildProcess}.cpp \
    xfer/TransferProtocol.cpp -lws2_32 -lshell32 -o ../build/qt/serialctl-telnet.exe
)
export SERIALCTL_WINE="$(command -v wine)"
ctest --test-dir build/qt --output-on-failure
build/qt/serialctl-qt
```

SERIALCTL_WINE 可设为 Wine 启动脚本的绝对路径，脚本须透传全部参数和标准流。测试监听随机本机端口，验证连接、中文接收、键盘发送及远端关闭。缺少辅助程序时仍可查看界面。

## 界面复测

在 1292 × 726 客户区对比三栏宽度，展开应为 178、718、348，收起应为 178、1018、48。向回环终端持续发送带序号的长行，连续收展并在 200 ms 动画内反向点击，直接键入文字检查服务端收到的字节。上翻一页后选择文本，收展时核对逻辑行号和选区，粘贴后核对回送内容。再断开并重新连接。原 Win32 参照和 Qt 使用不同字体环境，需另在相同 Windows 桌面复核文字排版。
