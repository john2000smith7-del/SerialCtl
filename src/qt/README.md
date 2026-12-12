# SerialCtl V3.0.0 Qt Quick 开发版

对照 [V2.0.32 Win32 运行基线](../../docs/reviews/V2.0.32-christmas-theme/win32-baseline-review.md) 开发。独立 CMake 入口，原 Win32 目标、发布和升级流程保持原样。

- Qt 5.15 使用软件场景图。QRC 内嵌 QML、原工具栏图标、节日装饰及红围巾猫图集。默认圣诞主题，依次切换到深色、浅色、圣诞。主题在本次运行内生效。
- 左侧连接列表与中间终端支持多个 Telnet 和本地 CMD 会话。后台进程直接编译原 PlinkConnection（同 Win32 Telnet 入口）、QueuedConnection 和解码器。Qt 通过 QProcess 管道传输数据和网格大小，终端直接使用 TerminalModel。Telnet 明文传输，请在可信测试网络使用。
- 每个会话保留独立的日志、滚动位置、选区与编辑状态。切换会话时停止原会话尚未提交的命令。断开后仍可浏览历史，使用重新连接按钮可在原位置恢复会话。全部断开后再次点击可关闭全部条目。
- 本地 CMD 复用 CmdConnection、CmdConsoleBridge、CmdLineEditor 和 SessionService::CmdBatch。Enter 提交整行，上下方向键浏览历史。多行粘贴在校验完整批次及尾行后提交完整行，未换行的尾部保留为草稿。实际执行环境为启动用户的本地 cmd.exe。
- 鼠标拖选后自动复制，右键或 Ctrl+Shift+V 粘贴。Shift+PageUp、Shift+PageDown 翻页，Shift+End 回到底部。右栏收展可中途反向，宽度稳定后再重排终端。
- 命令笔记支持编辑、Ctrl+S 保存、Ctrl+O 导入、拖放单个文件及导出。Windows 使用原 %APPDATA%/SerialCtl/command-notebook.txt，首次读取兼容 commands.txt。文件读写调用原 CommandDocument。测试时在隔离账号下运行，Linux 可指定独立 XDG_DATA_HOME。
- Ctrl+Enter 或运行按钮提交当前行或选区覆盖的完整行。再次点击可停止后续提交。右上角的更多菜单提供四档间隔，默认 500 ms。提交只表示写入队列，设备执行情况以终端回显为准。每个辅助进程绑定一个会话，调用原 CommandSelection、CommandMacroController 和 QueuedConnection。Qt 计时器接到下一步请求后才开始计时，断开后清除定时器。沿用 Telnet 默认 UTF-8 和 CR。
- 仍待迁移双击执行、持续重复发送、设置持久化、SSH、串口、SFTP 和传输。

## Windows 构建目标

使用含 Qt Widgets、Quick Controls 2、Qt Quick Window 和对应 QML 插件的 Qt 5.15 x64 开发环境。以下命令在仓库根目录执行，Qt 路径按安装位置调整。

```powershell
cmake -S src/qt -B build/qt -DCMAKE_PREFIX_PATH=C:/Qt/5.15.2/msvc2019_64 -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt --config Release
ctest --test-dir build/qt -C Release --output-on-failure
windeployqt --release --qmldir src/qt/qml build/qt/Release/serialctl-qt.exe
```

保留同目录下的 serialctl-telnet.exe 和 plink.exe。测试另需 Qt Network。上述 Windows 构建、Win7 SP1 真机、不同 DPI、完整打包及升级均待验证。

## Linux 与 Wine 联调

需要 Qt 5.15 开发包及上述 QML 模块、CMake 3.20+、Ninja、LLVM-MinGW 和 Wine。将交叉编译器加入 PATH 后在 Bash 中执行。

```bash
cmake -S src/qt -B build/qt -G Ninja -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt
(
  cd src
  x86_64-w64-mingw32-g++ -static -std=c++17 -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
    -Inetwork -I../third_party/json -Iapp -Iconnections -Iplatform -Iterminal -Ixfer \
    qt/TelnetHost.cpp network/SessionService.cpp connections/{CmdConnection,CmdConsoleBridge}.cpp \
    app/{CommandMacroController,CommandDocument}.cpp \
    connections/{PlinkConnection,QueuedConnection,PuttyHostKey,PasswordPipe,ChildProcess}.cpp \
    xfer/TransferProtocol.cpp -lws2_32 -lshell32 -ladvapi32 -lole32 -o ../build/qt/serialctl-telnet.exe
  x86_64-w64-mingw32-g++ -static -std=c++17 -municode -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Iapp -Iplatform \
    qt/WineDocument.cpp app/CommandDocument.cpp -lole32 -o ../build/qt/serialctl-document.exe
  cp ../third_party/putty/prebuilt/x64/plink.exe ../build/qt/
)
export XDG_DATA_HOME="$(mktemp -d)"
export SERIALCTL_WINE="$(command -v wine)"
ctest --test-dir build/qt --output-on-failure
build/qt/serialctl-qt
```

SERIALCTL_WINE 可设为 Wine 启动脚本的绝对路径，脚本须透传全部参数和标准流。Wine 使用默认 Z 盘映射。qt_notebook_io 在临时目录验证文件读写、错误保护和备份。qt_telnet_loopback 监听随机本机端口，验证中文接收、按键、命令选区、去重、停止、行数限制及远端关闭。qt_session_list 同时打开两个回环连接和本地 CMD，执行 echo 验证命令归属、切换停止、草稿历史、批量粘贴、断开和重连。缺少辅助程序时仍可查看界面。

## 界面复测

在 1292 × 726 客户区对比三栏宽度，展开应为 178、718、348，收起应为 178、1018、48。向回环终端持续发送带序号的长行，连续收展并在 200 ms 动画内反向点击，直接键入文字检查服务端收到的字节。上翻一页后选择文本，收展时核对逻辑行号和选区，粘贴后核对回送内容。再断开并重新连接。原 Win32 参照和 Qt 使用不同字体环境，需另在相同 Windows 桌面复核文字排版。
