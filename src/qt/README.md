# SerialCtl V3.0.0 Qt Quick 开发版

对照 [V2.0.32 Win32 运行基线](../../docs/reviews/V2.0.32-christmas-theme/win32-baseline-review.md) 开发。独立 CMake 入口，原 Win32 目标、发布和升级流程保持原样。

- Qt 5.15 使用软件场景图。QRC 内嵌 QML、原工具栏图标、节日装饰及全部 7 张内置宠物图集。默认圣诞主题，依次切换到深色、浅色、圣诞。正常退出后记住主题和侧栏状态。
- 外置包优先使用 SERIALCTL_PET_PACKS_DIR 指定的目录，否则从程序目录起向上共查找七层 local-pet-assets/packs。沿用原版 whale、lulu、hello-kitty、red-scarf-cat 四个子目录及清单名。动作缺失回退到 idle，idle 无效则使用内置图集。只读取包目录内的 PNG，每张最多 1024×1024 且不超过 4 MiB，每个角色最多处理 256 帧，清单上限 1 MiB。更换后重启生效。
- 齿轮菜单或右键宠物打开“宠物设置”。首次在窗口内显示红围巾送花猫，支持切换五个内置角色、动作演示、三档大小、隐藏、开场、桌面悬浮、置顶和自由走动。单击互动，悬浮时拖动定位，双击返回主窗口。退出后保存偏好与位置。启用跟随后响应 AI 连接、思考、回复、完成和停止事件。qt_pet_atlases 检查图集读取、开场时序与 54 个动作的帧索引。
- 左侧连接列表与中间终端支持多个 SSH、Telnet、本地串口、远程共享串口和 CMD 会话。后台进程直接编译原 PlinkConnection（同 Win32 Telnet 入口）、QueuedConnection 和解码器。Qt 通过 QProcess 管道传输数据和网格大小，终端直接使用 TerminalModel。Telnet 明文传输，请在可信测试网络使用。
- 每个会话保留独立的日志、滚动位置、选区与编辑状态。切换会话时停止原会话尚未提交的命令。断开后仍可浏览历史，使用重新连接按钮可在原位置恢复会话。全部断开后再次点击可关闭全部条目。
- 本地 CMD 复用 CmdConnection、CmdConsoleBridge、CmdLineEditor 和 SessionService::CmdBatch。Enter 提交整行，上下方向键浏览历史。多行粘贴在校验完整批次及尾行后提交完整行，未换行的尾部保留为草稿。实际执行环境为启动用户的本地 cmd.exe。
- 鼠标拖选后自动复制，默认右键或 Ctrl+Shift+V 粘贴。Shift+PageUp、Shift+PageDown 翻页，Shift+End 回到底部。右栏收展可中途反向，宽度稳定后再重排终端。
- 命令笔记支持编辑、Ctrl+S 保存、Ctrl+O 导入、拖放单个文件及导出。Windows 使用原 %APPDATA%/SerialCtl/command-notebook.txt，首次读取兼容 commands.txt。文件读写调用原 CommandDocument。测试时在隔离账号下运行，Linux 可指定独立 XDG_DATA_HOME。
- Ctrl+Enter 或运行按钮提交当前行或选区覆盖的完整行。右键运行按钮持续发送，再次点击可停止后续提交。持续发送仅对本次计划有效，切换会话或断线即停止。双击命令正文只运行所在行，双击行尾空白不发送。右上角的更多菜单可关闭双击运行，也可选择四档间隔，默认 500 ms。这两项保存在命令笔记同目录的 qt-notebook.ini。提交只表示写入队列，设备执行情况以终端回显为准。每个辅助进程绑定一个会话，调用原 CommandSelection、CommandMacroController 和 QueuedConnection。Qt 计时器接到下一步请求后才开始计时，断开后清除定时器。沿用 Telnet 默认 UTF-8 和 CR。
- [功能差距及验收清单](MIGRATION.md) 区分已接入功能、待迁移页面和实机验证。
- 本机账号做界面冒烟可用 `serialctl-qt.exe --data-dir <工作区内绝对路径>`。这只重定向 Qt 的应用数据、设置、审计和命令笔记，不隔离注册表、SSH 凭据、主机信任或真实设备。测试时再将 `TEMP` / `TMP` 指向工作区并设置 `QML_DISABLE_DISK_CACHE=1`。涉及真实账号设置或设备状态的测试仍按原有隔离要求执行。`qt_startup_frame` 使用独立数据目录和离屏平台，从 QML 主窗口等到首帧；不代替桌面实拍。

## 终端快捷键

- 从齿轮菜单打开“快捷键设置”。点击键位后按新组合键，退格清除，Esc 取消本次录入。支持查找、保存日志、打开上次保存位置、清屏、时间戳、复制或中断、粘贴、备用粘贴和发送选区到 AI。选区存在时复制，无选区时发送中断。
- 支持 20 项快捷键。命令笔记可配置保存、导入、全选、执行、复制粘贴、剪切、撤销和重做。Ctrl+F6 和 Ctrl+Shift+F6 在可见窗格间循环。终端与笔记共用保存和复制，其他操作在互不重叠的区域可使用相同按键。升级保留已有八项或九项配置，与旧设置冲突的新键位留空。保存立即写入 Qt 数据目录的 qt-ui.ini，恢复默认也需点击保存。
- 本地和远程串口的物理 F2 默认发送 232start 并追加当前换行符，“不追加换行”时仍追加 CR。可切换为原生 F2。按住快捷键不会重复提交。文件传输占用串口时不发送快捷命令。
- qt_terminal_shortcuts 检查默认值、冲突、保留键、解绑、重载和损坏配置回退。共享串口回环测试检查 F2 命令归属。

## 终端文本设置

- 串口连接前可展开“高级设置”。5 数据位支持 1 或 1.5 停止位，6 至 8 数据位支持 1 或 2 停止位。
- 在终端设置中按会话切换 UTF-8、GBK 或 GB2312。系统缺少 20936 代码页时，GB2312 使用 936。CMD 默认跟随控制台代码页。切换只影响后续收发，命令计划执行期间暂停修改。无法无损编码的文本会拒发，命令计划在该行中止。
- 串口和 Telnet 的 Enter 与命令笔记支持 CR、LF、CRLF 或不追加换行。SSH 键盘固定 CR，命令笔记固定 LF。CMD 固定 CRLF。
- 本地回显默认关闭。开启后会显示发送的文本，包括手动输入的密码，导出屏幕内容也可能包含这些文本。CMD 使用原有输入行。会话重连保留设置，新建串口连接时回显恢复关闭。

## 终端查找与日志

- 双击选中并复制同一显示行内的词，保留高亮和滚动位置。字母、数字以及 `_./~:+-%@` 可连续选中，方便复制地址、端口和路径。

- 点击齿轮打开“普通设置”“快捷键设置”“MCP 服务设置”。普通设置与终端菜单共用当前会话操作，切换会话时关闭设置。Test 授权跳转至电源页，不会自动授权。切换页签保留快捷键草稿，需在快捷键页保存，关闭窗口会丢弃未保存的快捷键。普通设置中的开关和 MCP 启停即时生效。
- Shift+右键、Shift+F10 或菜单键打开终端菜单。关闭“右键直接粘贴”后，普通右键也会打开菜单。Ctrl+Shift+T 切换毫秒时间戳，Ctrl+Shift+C 清空当前屏幕，保留此前的回滚记录。
- 终端内 Ctrl+F 打开查找，复用 TerminalSearchEngine 和后台搜索线程。Enter 或下箭头跳到下一处，Shift+Enter 或上箭头跳到上一处，Esc 返回终端。切换会话时关闭查找。
- 终端内 Ctrl+S 在选择文件后截取当前屏幕和仍保留的回滚文本，按当前设置决定是否附加时间戳。后台按 UTF-8 分块写入，提交前可在该会话的终端菜单选择“取消日志导出”。取消会保留原文件。切换会话可继续导出，关闭会话会取消尚未提交的导出。已清除或已超出缓冲区的内容无法导出。Ctrl+O 打开上次成功导出的目录。命令笔记内的同名快捷键仍处理笔记。
- Qt 应用数据目录的 qt-ui.ini 记录上次导出目录，并在正常退出时保存主题、时间戳、右键偏好和两侧栏宽度与收起状态。首次使用默认为圣诞主题。
- 齿轮 → 操作审计。每个终端和电源助手在应用数据 qt-operations 下独立写入 JSONL，手动串口发送只记录入队字节数。沿用原记录器每个写入进程 10 份、每份约 4 MiB 的滚动策略，已关闭目录合计保留最近 10 份。导出按目录汇总，跨会话请按 timestamp 分析。清理针对历史和当前实例，不中断会话，其他运行实例的在写记录不参与清理。退出自动清理默认关闭。此设置不影响另存的日志、独立 RX/TX 记录和旧版 Win32 记录。

### RX/TX 诊断记录

- 连接后在终端菜单选择“记录 RX/TX 原始字节…”，选择独立文件。只记录当前会话后续收发，连接列表显示 RX/TX。再次点击停止，断开连接也会停止，重连后需重新开启。诊断记录与普通持续日志不能同时占用同一目标文件。
- 每条记录含本地毫秒时间、RX 或 TX、Base64 和编码数据。RX 取自终端解码前的接收回调，TX 取自提交到发送队列的终端字节，包括笔记命令、键盘输入、粘贴边界和换行符。TX 不代表设备已接收或执行。文件传输的独占数据通道、SSH 登录凭据参数和 SFTP 控制请求不经过此记录入口。
- Base64 可逆。手动输入的密码即使关闭本地回显也可能被记录。仅在需要排查时开启，分享前检查内容。
- qt_telnet_loopback 从文件逐段解码并核对收发字节，覆盖 GBK 分段接收、带控制符的粘贴、无法编码的输入、命令笔记、停止边界和断开收尾。

### 持续保存

- 在已连接的会话中打开齿轮或 Shift+右键菜单，选择“持续保存日志…”。首次写入终端当前屏幕和保留的回滚文本，之后记录 TerminalModel 解析的日志文本，使用 UTF-8 与毫秒时间戳。已滚出缓冲区或在开启前清掉的内容无法补录。终端回显的敏感信息也会被保存，请妥善保管日志。
- 选择已有文件并确认会覆盖原文件。同一次持续保存期间，清屏不清文件，切换会话不影响记录，原会话断开后重连会继续追加。可在断开后停止。关闭会话或退出应用会结束保存，重启不会自行开启。
- 每个开启记录的会话用独立的辅助进程调用原 SessionLogger，日志源分卷位于本次记录的临时目录，正常结束后清理。手动导出和其他会话不能复用已占用的目标。队列积压或磁盘写入失败时，请查看会话状态并核对文件。开始时快照超过 16 MiB 会在打开目标前拒绝。主动停止时异步刷新，退出时每个仍在运行的日志进程最多等候 10 秒，超时可能丢失尾部数据。
- qt_session_list 使用本机回环连接验证双会话隔离、清屏、停止、重连、文件占用、分块与关闭收尾。未验证物理磁盘满、网络共享盘及异常断电。

## SSH 密码登录

- 首次使用 Qt 版需重新输入密码。默认勾选“成功后保存连接”，历史连接可留空密码登录。认证失败后在原会话重输，只有认证成功才更新记录。取消勾选后本次需手输密码，原记录保持不变。垃圾桶按钮可删除所选连接和密码。
- Qt 独立使用 `HKCU\Software\SerialCtl\Qt\SSH\v1`，不读取、迁移或删除旧版密码。主机、端口、用户名作为可枚举的索引，密码由当前 Windows 用户的 DPAPI 加密。密码经管道传递，历史列表仅返回连接索引。
- 主机指纹沿用原有信任记录。首次连接自动信任并记录指纹，首次连接应使用可信网络。指纹变化或需重新核验时，核对新旧指纹再确认，默认拒绝。删除密码不会清除主机指纹。
- Windows 测试 qt_ssh_vault 在进程内将 HKCU 重定向至临时子键，验证密码读写、账号和端口隔离、历史及删除。SSH 命令笔记使用 LF。

## 串口文件传输

- 本地串口和支持 Xfer 的共享串口使用右侧“传输”页。默认 YMODEM 发送，支持 RAW、XMODEM、YMODEM 和 ZMODEM。每个会话拥有独立的 TransferController，切换会话不取消任务。传输期间该会话暂停终端输入和命令笔记发送。
- 发送时选择已有文件，接收时指定新文件名，已有文件不会被覆盖。RAW 和 XMODEM 可设置 0 至 4 GiB 的接收长度。RAW 长度为 0 时手动结束接收，XMODEM 长度为 0 时可能保留填充字节。取消无法撤回已发送的字节，非空接收残片按原引擎规则保存。
- serialctl-telnet.exe 同时提供 --xfer-engine 工作进程，Qt 使用该程序的绝对路径调用原生引擎。无需另行部署 Win32 主程序。
- 在下文的专用共享串口回环环境，同时设置 SERIALCTL_TEST_SHARED=1 和 SERIALCTL_TEST_XFER=1。qt_session_list 将通过两个独立的会话辅助进程互传二进制文件，校验四种协议的接收字节、手动结束 RAW、拒绝覆盖、取消和恢复输入。模拟服务只供隔离测试。

## AI 对话

AI 页通过 serialctl-ai.exe 复用 CodexSession、GatewayAiClient 与 CodexClient。显式连接后才提交配置，Qt 仅保存成功连接的非密钥设置。远程 SSH 的主机指纹由用户确认。本地 CLI 和远程服务使用原账号权限，连接前需核对工作目录。网关支持获取模型列表、流式输出、选择推理强度和停止。Ctrl+Enter 发送，切换到其他页面后会话仍保留。当前对话列表和未发送的草稿只在本次连接内保留。通过“历史”可打开、重命名或移除记录。Qt 独立保存最近 100 项的索引，总计上限 64 KiB。只保存会话编号、名称、项目路径和连接配置摘要，不保存消息正文、图片或终端授权。自动标题由时间和短编号组成。移除仅影响本地索引，再次向该对话发送消息会重新创建记录。

工作区旁边的模型胶囊只读，长名称悬停查看全称。Antigravity 的模型取自当前会话的新建或恢复响应；未返回时显示“模型未获取”，不会沿用其他会话的模型。网关只显示其模型列表已列出的当前名称。Windows 上的 `qt_acp_loopback` 使用本地原生 ACP 夹具验证对话、新建失败后保留原对话、回复、历史重放和模型隔离；未连接真实 Antigravity 客户端或 SSH 服务。

网关重连只能恢复编号，先前上下文已丢失。SSH 与 CLI 按服务、连接配置和工作目录隔离，显示服务返回的历史内容。Codex 的“压缩当前对话”作用于当前打开的对话，服务确认完成前只提示已提交。历史列表按名称和项目路径搜索，不区分大小写，当前项目优先显示。

连接 AI 后打开“历史 → 导入旧版历史…”，阅读标题隐私提示后点“确认导入”。Windows 助手只读当前用户的 `HKCU\Software\SerialCtl\AI` 下的 Threads 二进制值，复用原版记录解析，支持旧式键值对。网关按规范化地址匹配，SSH 与本机 CLI 按提供方、连接和当前目录匹配。缺少明确目录的旧记录不会导入到指定目录。导入会把编号和标题追加到当前 Qt 索引，标题可能包含原提示词片段。不会复制旧版工作区授权、终端绑定或密码字段，也不会修改原记录。已有编号保留原名。容量不足、数据损坏或检测到索引变化时不执行整批导入。手动移除索引后可重新导入。

Windows 的 qt_ai_legacy_registry 在临时注册表子键中验证格式与隔离。仅在空白测试账号或独立 Wine 前缀中设置 SERIALCTL_TEST_DISPOSABLE_HISTORY=1，额外验证 Qt 发起读取和取消。

SSH Codex 连接后点击“项目目录”，可浏览主目录、上一级和子目录，或填写 Linux 绝对路径。点击“在此目录新建对话”后，项目目录随当前对话切换，原对话和草稿保留。目录列表最多展示 500 项，目录查询超时不会断开 SSH。历史索引同时记录所选项目路径，恢复时以服务返回的有效目录为准。

SSH Codex 项目目录弹窗可选“AI 连接”或与其主机、端口、用户名都匹配的已连接 SSH 会话。选择 SFTP 时从该会话已加载的目录或主目录开始，独立查询最多 500 个普通子目录，排除符号链接。不会改变右栏路径、排序、跟随状态或队列。修改路径后须先浏览成功，再由 AI 连接在该路径新建对话。SFTP 服务和交互 Shell 的目录映射可能不同，请核对目标路径。关闭弹窗或所选连接断开后，旧请求失效。此功能只选择路径，不把会话凭据、终端读写或 SFTP 文件操作交给 AI。

网关模式可点击“加附件”或将本地文件拖入输入区。每条最多 8 个、单个最大 8 MiB、合计最大 16 MiB。支持 PNG、JPEG、GIF、WebP 和 BMP。选中时将原文件内容读入当前对话的内存草稿，点击附件即可移除，发送时连同图片内的元数据一起提交。请预先清除敏感信息。模型是否支持图片取决于实际服务。普通文件由原版助手暂存到本机，只向网关发送文件名和 Windows 暂存路径，路径可能包含本机用户名。无法访问本机的网关不能直接读取文件内容。混合发送时图片仍直接上传。

本地 CLI 模式可点击“加附件”或将普通文件、图片拖入输入区。上限为每条 8 个、单个 8 MiB、合计 16 MiB。发送时通过原 StageLocalAttachments 暂存所选副本，正文仅附文件名与暂存路径，图片另交给 CLI 的图片输入。服务接受后清空附件草稿，正常关闭助手时清理临时目录。异常终止可能留下副本。本机 CLI 可能向其服务商提交文件内容。Windows 下 qt_local_attachments 用独立临时目录中的离线测试程序验证附件和退出清理。

远程 SSH Codex 模式可在“项目目录”旁添加附件，也可拖放到输入区。文件数量与大小上限同本地 CLI。确认发送后，助手沿用原版命令在服务器创建私有临时目录，按 48 KiB 分块上传，逐块核对累计字节数。只有全部文件核对通过才提交消息。每次等待响应限时 15 秒。停止、超时或校验失败会保留本轮草稿，重试时重新创建目录。远端文件按服务器的临时目录策略保留，取消也可能留下部分文件。此功能需要远端支持 command/exec、mktemp、base64 和 wc。未对 Antigravity 开放。

qt_remote_attachments 使用隔离的 AiFakePlink 进程，不执行远端命令。Linux 下可用 SERIALCTL_WINE 和 RemoteAttachmentLoopback.py，依次传入 qt_ai_test、serialctl-ai.exe 和交叉编译的 AiFakePlink 测试程序路径。

实时终端可显示当前选中会话，选中终端文字后用“引用选区”、终端菜单的“发送选中内容到 AI”或 Ctrl+Shift+A 附加选区。只保留最近一次选区的前 16K 字符，可预览来源、检查内容或移除。草稿为空时填入分析提示词。切换对话清除附件，确认发送前不会提交选区。普通发送和 Ctrl+Enter 均不授权终端或工作区。点击“关联发送”后核对目标，再选择只读或读写。只读允许列出该会话、读取输出和 VT 屏幕、等待新输出。读写额外允许直接提交命令、文本和按键。队列接收不能证明设备已执行。授权仅限本轮对话中的 SerialCtl 终端工具，切换会话不会改变目标，断线、停止或结束后失效。此前已发送的内容可能保留在服务端上下文中。CLI 自身的账户权限不受此开关控制。电源恢复和引导操作暂未启用。

“关联发送”可以同时为本轮指定一个本地 Windows 文件夹。选择目录后默认只读，可列目录、检索和读取文件。选“读写文件”还可创建、编辑、移动和删除文件。只有“读写并执行命令”会开放 workspace.exec，命令以当前用户身份运行，工作目录不构成操作系统隔离。AI 可收到授权范围内的文件内容，发送前请检查隐私。该权限仅影响 SerialCtl 本地工作区工具，不改变 SSH 或 CLI 账号权限。

AI 页右栏默认显示“修改”。“本轮”仅显示最近一轮的文件改动，“全部”按对话保留本地工作区和服务端报告的最近 100 条改动。点击记录查看纯文本差异，每条最多显示 49152 个 UTF-16 代码单元。

“Git 状态”和“Git 历史”独立选择可信的本地仓库目录，复用原 LocalWorkspaceService 和 PATH 中的 git.exe。预览不授予 AI 目录权限，也不把补丁发给模型。状态区分已暂存、未暂存与未跟踪。历史展示最近 30 次提交的文件变更，最多 500 条，点击后按变更标识读取补丁。可手动刷新，清除选择不会删除文件。目录只保留在当前程序进程内。qt_git_changes 使用临时仓库，Wine 环境需要另在 WINEPATH 提供 Windows Git，否则该项跳过。

qt_ai_loopback 用本地 HTTP 测试服务和两个 Telnet 回环端点验证流式中文回复、会话隔离、取消、敏感配置排除、默认拒绝、只读拒写、目标隔离、屏幕与增量观察、停止和断线撤权。另在临时目录验证越界读取拒绝、只读拒写、写入回读、命令授权和撤权。

## 板卡测试工位

从“测试”进入工位，使用远程 SSH AI 的同一连接配置。只在 SSH 验证通过后通过私有管道绑定构建服务器，断开即清除。当前支持原版的前三项独立操作，分别为环境检查、检出源码、编译与生成测试项。检出和编译将使用远端资源，运行前请核对地址和版本。可编辑本次分析提示词，查看测试卡片和记录。暂停在安全边界生效，取消等待远程任务收尾。切换页面保留当前运行和选择的串口。

“完整测试”使用原 BoardSmokeTest 的七道工序，涉及上电、固件烧录、重启和下电。仅在有授权的测试板和受控网络中使用。先连接板卡串口，在电源面板解锁本机独立模式电源并保存通道参数，确认输出关闭。停止普通 TFTP 服务和电源共享。选择板卡串口、对应通道与板卡可访问的网卡，复核仓库、版本、电压、电流和接线后确认。当前流程使用只读 TFTP 和 UDP 69。

运行中切换页面或其他会话不会改变目标。独占期间阻止手动输入、命令笔记和普通文件传输。断线会取消任务，重新连接后需重新选择。停止后请等待下电回读。出现“下电未确认”或电源进程异常时，请直接核查设备输出。

Windows 启用测试时 qt_board_loopback 在临时目录用离线 Plink 模拟构建服务器，不访问外部仓库、不操作硬件。配置 CMake 时如已有 SERIALCTL_TEST_PASSWORD 且 Python 提供 websockets.asyncio.server，可再运行 qt_board_flow。该测试使用本机回环端口 7000、模拟电源和模拟共享串口，替代 SFTP 下载和 TFTP 服务，覆盖七道工序、输入隔离、串口释放及断线重连后的下电状态。模拟程序仅供测试，不能随安装包交付。

## IT6332A 电源

工具栏的电源页使用独立 serialctl-power.exe 复用 PowerService 与 RemotePowerClient。每次启动默认锁定。输入原本机 Test 密码并确认后仍需手动连接，支持 RS232 和远程 IPv4 配对。保留当前后端禁用 USB 的行为。关闭 Test 撤销授权并断开通信，不能据此推断实际输出已关闭。退出前应核对设备状态。

选择通道、设置并保存参数后才能上电或循环，修改前先将所有通道下电。单次设定达到 5 V 或升压超过 1 V 需再次确认。无选中通道时下电作用于全部通道。切换模式前会提示三路输出将关闭。底部始终保留停止循环和下电入口。

“一键自检”只用于已连接、停止共享且三路输出都确认关闭的本地 IT6332A。务必先断开负载。确认后会切换到独立模式，以 1 V / 0.1 A 逐路上电，再用 2 V / 0.15 A 对 CH1 做回环上下电。回环服务仅在测试期间绑定 127.0.0.1，使用独立随机令牌和 17400–17431 中的可用端口。成功结束时三路归零，原参数不会恢复。停止或失败会申请三路关闭，须查看最终回读，无法确认时请检查实际输出。自检结果可在模式行查看，详细记录可导出日志。

本地循环可启用关键词联动。先连接终端，在电源页编辑规则，或导入 Win32 的 power-keywords.json 后核对命令及动作。应用后点击开始循环，确认绑定目标。切换页面或选择其他会话不会转移任务。停止、原会话断开或更换编码会取消联动。暂停时使用“继续循环”。命令写入数来自原连接队列的写入结果，设备是否执行需查看实际返回。上电完成标志用于统计，命中与未命中动作各有独立延迟，每条子命令还可指定延迟及间隔。停止并保持供电会保留当前输出。

规则仅保留到本次退出。要复用请显式导出，JSON 包含明文命令。每次启动默认关闭联动。远程电源不开放本地关键词联动。qt_power_rules 覆盖旧版单命令转换、读写及非法文件。提供 SERIALCTL_TEST_PASSWORD 后可运行 qt_power_binding_test，需同目录的 serialctl-power-sim.exe 和 serialctl-telnet.exe。测试使用两个本机 Telnet 会话和模拟电源。

要让其他电脑使用本机电源，先启动串口共享，再在电源页单独确认共享。共享服务的访问策略同时生效，只读模式禁止远程写入。状态查询不显示配对码，读写模式的操作还需本机显示的当前配对码。停止共享或关闭 Test 后撤销电源共享。仅在可信网络使用。远程断开连接不会替代下电操作。

测试构建提供独立 serialctl-power-sim.exe，模拟本地连接。只在隔离环境运行，不能作为生产组件交付。设置测试专用环境变量 SERIALCTL_TEST_PASSWORD 后执行 `python src/qt/PowerHostProbe.py <路径>/serialctl-power-sim.exe`。Windows 启用 SERIALCTL_QT_TESTS 且配置时提供该变量会注册 qt_power_sim。原生产授权门及电源服务测试分别为 power_connection_gate 和 power_service。

## TFTP 只读下载

在右栏打开 TFTP，选择专用目录，填写本机网卡 IPv4 和 UDP 端口，点击“启动只读服务”。默认地址 127.0.0.1 用于本机联调，默认端口为 69。板卡应向所选网卡地址请求目录内的文件。只在可信网络使用，目录内容不需要认证就能下载。内置 Tftpd32 另有管理端口，部署时还要检查主机防火墙对 TCP 2994 的访问限制。

选择目录或输入路径后，辅助进程调用原 ListLocalTftpDirectory 列出普通文件和大小。列表最多预览前 500 项，点击“刷新”可重读。此上限只影响预览，不限制可下载文件。点击 IPv4 旁的下拉按钮可选择本机活动网卡地址。服务运行时每半秒查询原组件的传输状态，显示发送字节数和文件大小。短传输可能在两次采样之间结束。读取失败时显示状态未知。

应用持有独立辅助进程，显式构造只读 TftpServer。启动后锁定目录和地址。切换标签、折叠侧栏及关闭串口会话不会结束服务。手动停止或退出应用会终止下载，重新启动应用后需手动开启。未改变 Win32 普通面板的默认权限。

### 从 Qt 面板验收

在 Linux 隔离 X11 显示器中运行 Qt 5.15 和支持 32 位程序的 Wine。使用默认主题及栏宽，窗口客户区为 1292×726，左上角位于屏幕原点。用空的测试目录创建一个 131101 字节的随机文件 image.bin，保持 new.bin 不存在。确认 TCP 2994 和 UDP 10699 空闲。在 TFTP 页填入测试目录、127.0.0.1 和 10699，保持服务未启动。

运行 `python3 src/qt/TftpPanelProbe.py <测试目录>`。脚本会按默认圣诞主题的颜色定位并点击面板按钮，在收到第 4 块、发送确认前切至命令页，检查标签选中状态及传输端口，校验完整下载。随后独立请求新建和覆盖，要求收到 TFTP ERROR 2（拒绝访问），检查目录与原文件，再次下载并返回面板停止服务。超时不计为拒绝。脚本会操作当前显示器，限在无其他窗口遮挡的专用环境执行。

## SFTP 和传输

每个 SSH 辅助进程复用原 SftpController、SftpClient 和 SftpModel。首次打开 SFTP 页读取目录。双击目录进入，双击文件下载。支持上级、刷新、按名称/大小/修改时间排序、新建目录、重命名、确认删除和文件上传下载。暂不操作符号链接。原会话密码仅供该进程在连接期间建立独立的 PSFTP 连接，取消保存密码也能使用。

点击路径的上级目录名可直接返回该层。右键文件可复制远端路径、批量修改权限。修改权限前核对当前选项，输入 3 或 4 位八进制数。目录已切换或本次列表找不到任一选项时助手拒绝提交。服务器执行多项修改时可能部分成功，需刷新核对。

在 SFTP 文件列表按 Ctrl+L 或点击末段目录名或省略号，输入绝对路径、~ 或 ~/ 路径。手动指定路径会暂停终端目录跟随。Delete 删除选中项前仍需确认。文件列表支持 Ctrl 点选、Shift 连选、Ctrl+A 全选和 Esc 清空。多文件下载选择本地目录，选中目录时不可批量下载。删除前核对目标和数量。可在上传框多选文件，或从文件管理器拖到列表。拖入文件夹行会上传到该子目录，拖到空白处上传到当前目录。拖放使用复制，跳过本地文件夹。未确认覆盖时，服务器已有同名文件会导致该项失败。单次请求超过 1 MiB 时需分批操作。

默认跟随终端。先使用终端报告的 OSC 目录，再用常见 Shell 提示符补充。手动进入目录或返回上级时暂停跟随，点击“手动浏览”可恢复。读取失败会保留原列表，不反复请求失败路径。跟随只影响浏览位置，已排队的任务仍使用提交时的目标路径。

在文件列表右键选择“从当前终端获取目录”，可向当前 SSH 终端发送一次 pwd 查询。选择“启用 Shell 目录通知”可让本次 Bash 或 Zsh 在提示符出现时报告目录，不写入远端配置文件。两项操作都会启用跟随。暂停跟随后，当前 Shell 仍可能报告目录。

右键单个普通目录，选择“在终端进入此目录”会发送带引号的 cd 命令。三项操作均要求先确认终端已回到空闲 Shell 提示符。请勿在编辑器、密码输入或其他程序运行期间确认。确认框默认拒绝，命令笔记正在运行、目录列表已刷新或会话已切换时不发送。

传输页显示当前 SSH 会话的任务，切换会话不改变任务归属。右键任务可取消传输、重试失败或已取消的任务、清理已结束记录。重试涉及覆盖时须再次确认原目标路径，默认拒绝。断开会话会取消其任务并清空本次历史。原生 Windows 与 Wine 均需要匹配架构的 plink.exe、psftp.exe 和新版辅助程序。

联调时在隔离 Windows 账号或 Wine 前缀中安装 Python 3.10+ 和 Paramiko，执行 `python src/qt/SftpLoopback.py build/qt/serialctl-telnet.exe`。测试使用随机回环端口和临时目录，验证目录操作、同名保护、二进制文件往返、取消、重试、目录跟随、失败恢复、批量传输和删除前校验。在命令末尾追加 qt_session_list_test 的可执行文件路径，可单独运行双 SSH 会话的项目浏览与断开测试。会留下该回环端口的信任指纹。Wine 下可能无法获取 Windows 进程 I/O 计数，未收到进度时只显示活动指示。

普通右栏按终端会话记住页签。首次认证成功且随包 psftp 可用的 SSH 会话默认打开 SFTP；非 SSH 默认打开命令。断开时暂时回到命令，重连后恢复原 SFTP 偏好。传输队列不随会话切换，TFTP 服务继续在后台运行。`qt_session_list` 的常规用例覆盖离线默认值、拒绝切到离线 SFTP 和页签隔离；双 SSH 可选用例覆盖已连接与断开态。

## 连接弹窗与串口验证

- 依据 V2.0.32 在 96 DPI 下的实际弹窗布局实现。串口 417 × 404，SSH 417 × 378，Telnet 417 × 187。
- 本地串口复用 EnumerateSerialPorts、SerialConnection、SerialDevice。异步查询，显示设备描述，打开原始 COM 名称。默认 115200、8 位、无校验、1 位停止、无流控。可以重新查找串口。超过 4096 字节的串口粘贴默认取消，确认后再次核对会话。
- 在齿轮菜单中打开“串口共享”。每次启动均关闭共享，默认只读。开启后，同一个 ApiServer 发布当前及随后打开的本地串口。远程串口、CMD 和电源不会发布。关闭共享保留本地连接。共享期间齿轮显示圆点。
- 默认仅监听 127.0.0.1，在 7000 至 7015 中选取可用端口。需要其他电脑连接时，在 Qt 应用数据目录的 settings.ini 中配置 [SerialShare]，将 BindIp 设为本机局域网 IPv4 地址。AllowedClients 接受逗号分隔的客户端 IPv4 地址，空值允许所有来源。AccessToken 为空时无需认证，ReadOnly=1 强制只读。改动后重新开启共享。只在可信网络使用，建议同时设置来源和口令，WebSocket 未加密。
- 共享期间从齿轮菜单选择“保存网络连接诊断…”，按 Win32 的 JSON 格式保存当前实例、端口、只读和认证状态、客户端计数与最近的连接记录。记录含客户端地址等信息，分享前请检查。停止共享会取消尚未返回的请求。qt_network_diagnostics 使用隔离配置和本机回环检查导出、文件写入失败与取消。
- 对外共享验证使用独立 Wine 前缀、两个原始模式 PTY 回显端 COM95 和 COM96、仅本机监听的 7000 端口以及测试专用 AccessToken。设置 WINEPREFIX 和匹配的 SERIALCTL_TEST_SHARE_TOKEN。打开两个串口后在只读模式运行 python src/qt/SerialShareProbe.py ro，停用后切换至读写模式，再运行 python src/qt/SerialShareProbe.py rw。使用 Python websockets 16，勿与 SharedLoopback.py 同时启动。读写测试会发送二进制数据，仅用于隔离的虚拟设备。
- 串口选择“远程”后输入共享主机的 IPv4 或 IPv6 地址。停止输入 400 毫秒后使用原 SharedSerialConnection 自动发现，支持重新查找、单独连接和全部连接。更换地址或关闭窗口会清除查询结果。波特率等参数由远端控制，编码、换行和本地回显在本机按会话设置。
- 远端凭据沿用现有后端的 SERIALCTL_SHARE_TOKEN 或辅助程序目录 settings.ini 的 SerialShare/AccessToken。连接和重连沿用发现的实例标识，实例变化请重新发现。共享串口单次输入上限为 65536 字节。
- 专用本机回环测试需要 Python websockets 14 或更新版本。在独立测试环境运行 python src/qt/SharedLoopback.py，看到 READY 后设置 SERIALCTL_TEST_SHARED=1 并执行 qt_session_list。仅在本机无其他串口共享服务时启用。覆盖地址失效、实例变化、单连、批量连接、历史缺失恢复、超限拒发和跨会话隔离。结束后关闭模拟服务。
- qt_session_list 常规运行只枚举端口。只有显式指定 SERIALCTL_TEST_LOOP_PORT 时才会打开对应显示名称的端口并发送测试数据。仅在专用回环设备上启用。默认发送 16 字节，设置 SERIALCTL_TEST_LOOP_BYTES=16384 后发送带零字节填充、GBK 中文和 CRLF 的独立大包用例。两项分别报告。
- Wine 联调可显式指定与启动脚本相同的 WINEPREFIX。Linux 端在原生枚举结果外补充该前缀 dosdevices 下指向有效设备的 com 数字链接。当前 Wine 与伪终端组合下，16 字节写入能到达对端，短回显 10 秒内未交给终端。累计 16384 字节时能收到回显。尚待 Windows 物理回环验证。

## Windows 构建目标

使用 Python 3.8 以上版本，以及含 Qt Widgets、Quick Controls 2、Qt Quick Window 和对应 QML 插件的 Qt 5.15 x64 开发环境。以下命令在仓库根目录执行，Qt 路径按安装位置调整。

```powershell
cmake -S src/qt -B build/qt -DCMAKE_PREFIX_PATH=C:/Qt/5.15.2/msvc2019_64 -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt --config Release
ctest --test-dir build/qt -C Release --output-on-failure
cmake --build build/qt --config Release --target qt_candidate
```

qt_candidate 在空目录收集 serialctl-qt.exe、serialctl-telnet.exe、serialctl-power.exe、serialctl-ai.exe 和同架构 plink.exe、psftp.exe，校验 PuTTY 及随包许可文件。调用所选 Qt 套件的 windeployqt 部署运行库和 QML 模块。测试助手与本地用户数据不从构建目录复制。内置图集随主程序编译，用户另行安装的外置动画包不在候选包内。

动态候选生成前，在干净的部署搜索路径下用 `windows` 平台启动可见窗口并等待首帧；需要有可用桌面，不以隐藏窗口或离屏插件替代。预检数据写在归档暂存目录旁边，不进入 ZIP。解压后可用 `python src/qt/QtPackage.py --check-deployed-startup <解压目录> --scratch <工作区测试目录>` 单独复验。此检查不证明干净 Windows 或 Win7 兼容。

Windows MSVC 构建的三个原生助手使用 /MT、PE 子系统 6.01 和与 Win32 主程序相同的固定 YY-Thunks 包。打包前 `qt_check_native_hosts` 使用仓库原有检查器核对 x64、PE 头、精确 DLL 导入和禁止项。该检查不覆盖 Qt GUI 和 Qt DLL，更不等同于 Win7 实机或升级验收。

### Windows 静态 Qt 实验

`-DSERIALCTL_QT_STATIC_EXPERIMENT=ON` 仅接受 Windows MSVC 静态 Qt SDK。SDK 应使用匹配工具集以 `-static -static-runtime` 构建 Release 版，提供 QtBase、QtDeclarative 和 Qt Quick Controls 2。实验为主程序启用 /MT、YY-Thunks 和 GUI 子系统 6.01，扫描并链接当前 QML 的静态插件。静态 SDK 与动态候选使用不同构建目录；实验模式不生成 `qt_candidate`，也不替换原版更新入口。编译选项不是兼容性证据：最终程序仍须检查完整 PE 导入、实际加载 QML、运行 Win7 SP1，并解决依赖许可和旧版签名迁移，再进入交付流程。

对静态主程序可执行 `cmake --build <静态构建目录> --config Release --target qt_check_static_gui`。它使用现有仓库检查器核对 GUI 和助手的精确 DLL 导入、动态 CRT、API-set 和 PE 头。静态构建禁用自动导入的硬件场景图插件，否则即使应用使用 CPU 渲染，也可能直接导入 D3D12。验证失败不能作为 Win7 兼容证据。

静态 Windows 实验包含原有离线语音录制和固定 Whisper 模型。录制期间在所属会话的输入框顶部显示转写预览，不修改草稿；结束录制时清除预览，最终转写插入当前可编辑草稿，不会发送给 AI。切换会话、离开页面、提交草稿或转写时再次点击麦克风可取消。动态构建不包含这个模型。合成的 16 kHz 单声道 WAV 已验证静态工作者实际转写；尚未运行物理麦克风或 Win7 语音验收。Whisper 和模型许可须随正式部署审查。

`qt_check_static_layout` 先运行上述 PE 门槛，再在构建目录内建立独立临时目录，只复制四个运行 EXE，添加测试专用 `qt.conf` 和资源清单，隔离 SDK 搜索路径并核验资源、QML 首帧。静态主程序通过私有管道启动自身的 AI 和电源工作者模式，保持独立进程和原授权，不再部署单独的 `serialctl-ai.exe` 或 `serialctl-power.exe`；动态版和独立测试仍使用原助手。回归覆盖无外置 AI 助手时的附件、项目经验、Git 状态及工作区权限，以及无外置电源助手时的默认锁定、拒绝连接和 localhost 解析。Windows 本机桌面此前已使用离线 ACP 夹具验证连接。此检查不生成发行包，不等同于干净 Windows 或 Win7 实测。静态普通传输面板此前在本机账号和隔离数据目录验证了 65539 字节回环下载、切页不中断、拒绝上传和覆盖，真实板卡未运行。

`python src/qt/QtPackage.py --check-legacy-runtime <Release目录>` 读取实际静态运行文件，并复用正式 feed 工具的允许列表和大小限制。它只输出布局报告，不创建签名、feed 或升级包。当前六个运行程序合计约 48 MiB，单文件和总大小均未超限；即使把主程序名和 VERSION 投影为旧客户端要求的布局，三个 Qt 助手仍不在允许列表内。旧版实际升级及健康重启仍须另测；此命令仅用来提前识别格式障碍。

实验记录：Qt 官方 5.15.2 子模块源码归档的 SHA-256 如下。先在独立工作区使用 MSVC v143 配置并安装 QtBase，再用该安装的 `qmake` 依次构建和安装 QtDeclarative、Qt Quick Controls 2。QtBase 实验另外禁用 OpenGL、ANGLE、OpenSSL 和 ICU，不构建示例及测试。Windows 解包时可省略不参与实验的测试和示例树，避免测试文件长路径。

| 源码归档 | SHA-256 |
| --- | --- |
| `qtbase-everywhere-src-5.15.2.tar.xz` | `909fad2591ee367993a75d7e2ea50ad4db332f05e1c38dd7a5a274e156a4e0f8` |
| `qtdeclarative-everywhere-src-5.15.2.tar.xz` | `c600d09716940f75d684f61c5bdaced797f623a86db1627da599027f6c635651` |
| `qtquickcontrols2-everywhere-src-5.15.2.tar.xz` | `671b6ce5f4b8ecc94db622d5d5fb29ef4ff92819be08e5ea55bfcab579de8919` |

在 MSVC 14.44 x64 开发环境运行 `python src/qt/BuildStaticSdk.py --archives <输入目录> --work <工作区内尚不存在的构建目录>`。使用 Python 3.12+；输入目录提供上表三个归档及 Qt 官方 jom 1.1.4 的 ZIP，文件名为 `jom.zip`。脚本在解包前核对固定 SHA-256，保留 Qt CMake 配置生成所需的测试资料，并将临时目录、构建日志和 SDK 放在指定工作目录。`--prepare-only` 可先跑输入验收，不调用编译器。该实验构建不产生候选 ZIP，不代替许可、Win7 和升级验收。

复跑记录：以 `05ec700` 的脚本在新 E 盘工作目录从源码依次编译并安装三个模块，再以新的 `install` 前缀配置另一空目录构建 SerialCtl。完整 Windows x64 Release CTest 23/23，四个产品 EXE 的精确 PE 检查和独立目录启动通过；主程序 SHA-256 `b8e5d99b1bdea1a0fd7e29251932881c6bca2ad8fc6a131acf2ade166936dded`。在 120 DPI 的本机账号以独立数据目录开启并检查 MCP 设置页。常规动态 Qt Windows 另跑 23/23；解压包的隐藏首帧探针未通过，正常桌面启动和退出通过，两者不合并计分。未运行 Win7、干净机或旧版真实升级。

打包时使用隔离的 Qt 搜索路径启动候选程序，按 embedded.json 检查内嵌源文件的 SHA-256、解码图片、编译主 QML 组件。该检查不会创建业务窗口。生成 build/qt/candidates 下的 unsigned.zip 后逐项回读核对 sha256.json。解压后可执行 `./serialctl-qt.exe --verify-qt-resources ./embedded.json`，返回 0 表示资源核验通过。哈希清单用于检查内容一致性，不能验证发布者身份。

这是内部测试候选包。Windows 实际部署、Qt 许可随附材料、干净机器运行库、Win7 SP1、不同 DPI、正式签名与升级仍需单独验证。

## Linux 与 Wine 联调

需要 Qt 5.15 开发包及上述 QML 模块、CMake 3.20+、Ninja、LLVM-MinGW 和 Wine。将交叉编译器加入 PATH 后在 Bash 中执行。

```bash
cmake -S src/qt -B build/qt -G Ninja -DSERIALCTL_QT_TESTS=ON
cmake --build build/qt
(
  cd src
  sed "s|@SERIALCTL_SOURCE_DIR@|$PWD|;s|@SERIALCTL_TFTP32_PATH@|$PWD/../third_party/tftpd32/tftp32.exe|" app/tftp32.rc.in >../build/qt/tftp32.rc
  x86_64-w64-mingw32-windres ../build/qt/tftp32.rc -o ../build/qt/tftp32.o
  x86_64-w64-mingw32-g++ -static -std=c++17 -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
    '-DSERIALCTL_APP_VERSION="V3.0.0"' mcp/{McpDispatcher,McpProtocol,McpHttpServer}.cpp \
    -Iai -Imcp ai/AiDeviceBridge.cpp terminal/TerminalModel.cpp power/PowerService.cpp logging/OperationAuditLogger.cpp \
    -Ipower power/PowerKeywordRun.cpp -Itftp tftp/{TftpFileSource,TftpServer}.cpp ../build/qt/tftp32.o -Ilogging -Isftp -Inetwork -I../third_party/json -Iapp -Iconnections -Iplatform -Iterminal -Ixfer \
    qt/TelnetHost.cpp logging/SessionLogger.cpp sftp/{SftpClient,SftpModel,SftpController}.cpp network/{ApiServer,SessionService,WebSocket,GatewayClient}.cpp connections/{CmdConnection,CmdConsoleBridge}.cpp \
    app/{CommandMacroController,CommandDocument}.cpp \
    connections/{SerialConnection,SerialDevice,SerialPorts,SharedSerialConnection,TestHelperSerial,NetworkConnect}.cpp \
    connections/{PlinkConnection,QueuedConnection,PuttyHostKey,PasswordPipe,ChildProcess}.cpp \
    xfer/{TransferProtocol,TransferController,XferEngine}.cpp -lws2_32 -lshell32 -ladvapi32 -lole32 -lsetupapi -lcrypt32 -o ../build/qt/serialctl-telnet.exe
  x86_64-w64-mingw32-g++ -static -std=c++17 -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
    -Ipower -Ilogging -Inetwork -I../third_party/json -Iapp -Iconnections -Iplatform -Iterminal \
    -Iupdate -Itftp -Isftp app/BoardSmokeTest.cpp update/UpdateManifest.cpp ../build/qt/tftp32.o \
    connections/{QueuedConnection,PasswordPipe,PuttyHostKey}.cpp sftp/{SftpClient,SftpModel}.cpp tftp/{TftpFileSource,TftpServer}.cpp \
    qt/PowerHost.cpp power/{PowerService,RemotePowerClient,PowerKeywordRun}.cpp \
    logging/{SessionLogger,OperationAuditLogger}.cpp network/{WebSocket,GatewayClient,ApiServer}.cpp \
    connections/{NetworkConnect,ChildProcess}.cpp -lws2_32 -lshell32 -ladvapi32 -lole32 -lcrypt32 \
    -o ../build/qt/serialctl-power.exe
  x86_64-w64-mingw32-g++ -static -std=c++17 -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
    -Iai -Imcp -Iplatform -Iconnections -Iapp -I../third_party/json \
    qt/AiHost.cpp ai/{CodexClient,GatewayAiClient,LocalWorkspace,AiAttachment}.cpp -lgdiplus mcp/McpProtocol.cpp \
    connections/{PasswordPipe,PuttyHostKey,ChildProcess}.cpp -lwinhttp -lws2_32 -ladvapi32 -lole32 -lcrypt32 -lshell32 \
    -o ../build/qt/serialctl-ai.exe
  x86_64-w64-mingw32-g++ -static -std=c++17 -municode -D_WIN32_WINNT=0x0601 \
    -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Iapp -Iplatform \
    qt/WineDocument.cpp app/CommandDocument.cpp -lole32 -o ../build/qt/serialctl-document.exe
  cp ../third_party/putty/prebuilt/x64/{plink,psftp}.exe ../build/qt/
)
export XDG_DATA_HOME="$(mktemp -d)"
export SERIALCTL_WINE="$(command -v wine)"
ctest --test-dir build/qt --output-on-failure
build/qt/serialctl-qt
```

SERIALCTL_WINE 可设为 Wine 启动脚本的绝对路径，脚本须透传全部参数和标准流。Wine 使用默认 Z 盘映射。qt_notebook_io 在临时目录验证文件读写、错误保护和备份。qt_telnet_loopback 监听随机本机端口，验证中文接收、按键、命令选区、去重、停止、行数限制及远端关闭。qt_session_list 同时打开两个回环连接和本地 CMD，执行 echo 验证命令归属、切换停止、草稿历史、批量粘贴、断开和重连。缺少辅助程序时仍可查看界面。

## MCP 本机只读服务

从齿轮菜单打开“MCP 服务设置”，默认关闭。默认监听 127.0.0.1、端口 7080，填 0 使用系统分配的端口；也可显式选择一个当前本机的非回环 IPv4 网卡，不支持全网卡监听。关闭对话框继续运行，停止服务或退出程序释放端口。本机模式沿用原版回环免密访问，本机其他程序可以读取会话地址、名称与串口信息。

非回环监听启动前需填写 16 至 128 位访问令牌（字母、数字及 `._~-`）。令牌不写入配置或进程命令行；非回环客户端对 MCP POST 请求须提交 `Authorization: Bearer`，沿用共享监听器的授权规则。健康探针不返回会话内容。HTTP 本身不加密，只能在可信网络使用；改换监听地址须先停止。

成功监听后仅在 Qt 的 `qt-ui.ini` 记住地址和请求端口，`0` 仍表示下次由系统选端口。服务不会因保存设置而自启动，非回环启动每次都要重新输入令牌。原地址不再可用时，设置页回到本机回环，不自动选择其他网卡。

复用原 McpHttpServer 与 McpDispatcher，当前仅开放 app.status、app.health、app.service_status、session.list、session.ports。app.service_status 返回实际的监听地址和端口、只读标志、运行状态与自启动状态。面板会话数包含尚未移除的断开会话。停止时立即禁用复制地址。Qt 只将会话元数据同步到助手。两种监听方式均不提供终端正文、设备控制或工作区访问。qt_mcp_loopback 测试随机端口、工具列表、拒绝未开放操作、Telnet 连接与断开、移除会话和同端口重启；有适用网卡时另验证空令牌无法启动、错误令牌拒绝及有效令牌仍不能访问未授权工具。

沿用共享 HTTP 层的单请求限制：空批次和混合批次均以 HTTP 400 拒绝，不进入工具分发。Qt 只读助手另显式限制允许转发的 RPC 方法。qt_mcp_loopback 覆盖批次拒绝、未知方法及未开放工具。

## 界面复测

在 1292 × 726 客户区对比三栏宽度，展开应为 178、718、348，收起应为 178、1018、48。向回环终端持续发送带序号的长行，连续收展并在 200 ms 动画内反向点击，直接键入文字检查服务端收到的字节。上翻一页后选择文本，收展时核对逻辑行号和选区，粘贴后核对回送内容。再断开并重新连接。原 Win32 参照和 Qt 使用不同字体环境，需另在相同 Windows 桌面复核文字排版。

### 本地项目经验与日志提示

在 AI 页面点“项目经验”，选择本地项目目录即可查看 AGENTS.md 中由 SerialCtl 管理的经验区。无需连接模型。目录不会绑定到对话，也不会自动发送文件内容。写入和撤销都需要确认。撤销只恢复当前窗口最近一次写入前的状态，重新读取、切换目录或关闭窗口会清除撤销记录。

- 独立的 serialctl-ai.exe --practices 进程复用原本地文件接口、经验过滤和合并规则。文件上限 64 KiB，经验区上限 8192 字节及 60 条，单条上限 300 个 UTF-8 字节。经验区以外的原文保持不变。
- 文件发生变化时需重新读取。重复标记、未闭合标记、无效文本、疑似凭据及会挤掉已有条目的写入均会被拒绝。敏感词过滤无法识别所有秘密，请在写入前自行核对。
- “日志提示”提供定位报错、梳理启动过程、对比前后变化和生成诊断清单。选择后会在草稿前插入提示词。日志仍需手动引用或通过关联发送授权。
- qt_workspace_practices 使用临时目录和真实文件助手，覆盖首次创建、空文件恢复、并发改写、混合换行、容量及非法输入。Linux 运行需要 SERIALCTL_WINE 和同目录的 Windows 助手。

### SSH 项目经验

通过 SSH Codex 连接并选择绝对路径的项目目录后，在“项目经验”中点“读取 SSH 项目”。查看窗口上方的账号、主机、端口和文件路径后，再确认追加或撤销。只操作当前对话的 AGENTS.md。切换对话、断开连接、重新读取或关闭窗口都会清除原有撤销记录。网络中断时操作可能已经生效，需要重新读取核对。

Qt 助手复用 WorkspaceReadCommand 和 WorkspaceReplaceCommand，按原版规则检查符号链接、并发修改和写入权限。服务器需提供兼容的 POSIX shell、base64、cmp、mktemp 和支持 --reference 的 chmod 等工具。包含原文和新内容的写入脚本超过 126 KiB 时会拒绝提交。该入口不向模型追加文件内容，也不会使用其他终端或 SFTP 账号。

qt_remote_attachments 同时检查 SSH 项目经验的命令、目标目录、敏感词、撤销、并发改写和切换会话后迟到的结果。离线进程只核对请求与响应。文件系统行为由 tests/integration/workspace_transaction_posix.py 在临时目录中单独验证。

### 终端选区与会话导航

- 拖选或双击符合原版规则的数值后，在终端内显示 32 位寄存器卡片。支持带 0x 前缀的一至八位十六进制数、八位无前缀十六进制数和一至八位纯数字。纯数字也按十六进制解析。点位号或数字会翻转预览中的该位，选区、剪贴板和设备均保持原样。窄窗口改为单列，空间不足时隐藏。
- Shift+PageUp 和 Shift+PageDown 翻页时保留一行上下文。备用屏幕仍将组合键交给终端程序。AI 页面关闭实时终端时，输入焦点回到草稿框。
- 用 Ctrl+F6 或 Ctrl+Shift+F6 切到左栏。方向键、Home、End、PageUp 和 PageDown 可切换会话并保留列表焦点，Enter 返回终端。长地址悬停可查看完整信息。后台连接状态变化时显示“新状态”，选中后消除。普通终端输出不会触发提醒。
- qt_terminal_view 在离屏窗口中检查位翻转、卡片定位、剪贴板、选区失效和翻页。qt_session_list 使用两条回环连接核对后台断开、状态提醒和选中清除。

### 连接卡片菜单

右键终端卡片，或在连接列表中按 Shift+F10 或菜单键，用上下键选择操作，Enter 执行。断开会保留卡片和滚动记录，关闭会移除卡片。对后台会话操作时，当前会话保持选中。

- 重命名最多 64 个字符，留空可恢复默认名称。名称保存在 Qt 的 qt-ui.ini 中，按连接类型及地址标识区分。SSH 还区分用户名，远程串口还区分端口、实例和串口名。CMD 和同一身份有多个卡片时禁用重命名。名称仅影响卡片显示。
- 对正在传输的会话执行关闭、断开或全部断开时需要确认。提交中的 SFTP 上传、下载和重试也计入。确认前若连接、排队任务或传输已经变化，重新打开菜单再操作。测试占用的串口不允许通过菜单断开。
- qt_session_list 覆盖重命名、重复身份、后台重连与关闭、前台持续通信及串口传输保护。给 SftpLoopback.py 传入助手路径和 qt_session_list_test 路径，另行验证双 SSH 会话和 4 MiB 文件完整性。

### 电源连接卡片

- 打开电源页后左侧出现 IT6332A 卡片。切到终端、AI 或测试页不会关闭卡片或断开电源。卡片支持键盘导航、右键菜单和独立别名，名称保存在 Qt 的 qt-ui.ini。
- 卡片的“断开”和“关闭”只断开通信、保留本机设备输出，不等同于下电。关闭等待本次断开确认，失败时保留卡片。远程断开也不代表远端设备下电。输出未知时看左下方警示并人工核查。
- 左栏“全部断开”沿用原版的本机下电断开语义，并保留卡片；之后“全部关闭”移除已断开的卡片。连接处理、循环、自检或板卡硬件测试占用期间，不接受电源卡片操作。
- qt_power_card_offline 不启动电源助手，验证卡片生命周期、别名持久化和过期菜单。配置原有 Test 测试凭据后，qt_power_binding 还可用模拟助手验证保留输出、断开后的警示和关闭回执；不代表真实电源行为。

### 第五十四阶段 Windows 开发验证

- Qt 5.15.2 `msvc2019_64`，Visual Studio 18 生成器配合 `-T v143`，x64 Release。该 Qt SDK 的头文件与本机默认 v145 标准库不兼容，不要用默认工具集的单项构建替代完整 Qt 测试。
- `ctest --test-dir build/qt-msvc143 -C Release --output-on-failure` 实际注册并通过 21 项；包含卡片离线用例、Qt 资源负例、终端会话、SSH 凭据隔离和已有回环测试。未提供 Test 测试凭据，带模拟电源授权的测试没有注册，真实电源及板卡也未运行。
- `qt_candidate` 成功生成未签名验证包并重新读取核对资源与归档。当前机器已安装 Visual C++ 运行环境，不能据此证明干净机器或 Win7 SP1 可运行，也未验证签名或自动升级。
- 从该 ZIP 解压运行，使用隔离的 Windows 测试账号与原生鼠标、键盘输入，在 1292 × 726 客户区、测得 120 DPI 下检查电源页、右键菜单、重命名、切回终端和全部关闭。这是未授权的断开态证据；Win32 运行基线为 96 DPI，不能据此认定电源面板已实现等像素布局。
- 同一包从普通 TFTP 面板启动 Windows 回环服务。测试客户端收到第一块数据后，先用鼠标切到“命令”页再回 ACK；共接收 129 块、65539 字节，SHA-256 与原文件一致。新建和覆盖上传均收到 TFTP 错误码 2，并核对未创建新文件、原文件未变。初次隔离启动继承了无访问权限的 TEMP，面板报告无法创建运行目录；改用测试账号可写的临时目录后重试通过。未运行实体板卡或跨机网络。
- 上述二进制对应 `096784c1e718de4dccba612c8f78d86c3ec7231f`；EXE SHA-256 `6003dcae60771ca2707e8904c646b2886a9a8170ba9ec020e3d9919a0c9c3e9c`。本次 `dumpbin` 确认主程序、供电助手和 Qt5Core 导入动态 MSVC/UCRT，部署工具也报告未识别 `VCINSTALLDIR`。此包不满足正式交付门槛。
