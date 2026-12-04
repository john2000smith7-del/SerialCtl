# 板卡冒烟测试

## 连接与运行

1. 在 SerialCtl 连接目标板的本地或远程串口。在设置中按现有流程解锁电源 Test，连接本机 IT6332A，设好板卡所需电压及限流，并在独立模式下选中一个通道。开始前，该通道的输出应已确认关闭。
2. 打开「测试」，从下拉框选择已连接的构建服务器、串口、电源通道和板卡可访问的本机 IPv4。构建服务器来自 AI 页已连接的 SSH 会话。测试使用所选网卡的 UDP 69，运行前停止同一端口的常驻 TFTP 服务。
3. 填写 GitLab HTTPS 地址和分支或提交，点击「开始测试」。拖动中间分隔线可调整两栏宽度，双击恢复等宽。

暂停请求在可安全停留的边界生效，例如产物准备后或烧录验证、下电后。暂停期间仍计入整轮超时。取消请求等待当前关键操作收尾，电源急停继续即时生效。右侧保存按钮可导出当前轮次的工序状态、命令、测试结果及工位捕获的串口记录。导出是点击时的快照，受工位日志容量限制。
4. 中栏显示六道工序、当前等待条件和整轮耗时。开始条件不满足时在操作区显示具体原因。右侧「终端」复用主窗口的实时串口视图，「测试项」可在编译期间查看指令、代码依据、预期、实际回显和结果，「命令执行」保留服务器拉取、编译、传输和升级日志。完成或停止后查看逐项结果和电源回读。「下电未确认」表示应从实体电源确认输出状态。

窗口较矮时，流水线区域支持鼠标滚轮，以及聚焦后的上下方向键、PageUp/PageDown、Home/End。进入新工序时滚动到对应工序。切换证据标签保留同一轮的状态。

开始前需在电源页设置并保存所选通道的电压和限流。工位不会绕过参数锁定，也不会自动选择供电参数。

构建机使用同一经过 SSH 主机身份验证的 AI 服务器账号，需有 Git、Python 3.9+、GNU timeout、Docker 及 GitLab 读取权限。私仓使用构建机的 Git 凭据，仓库地址填写普通 HTTPS 链接。需要 AI 选择镜像时，同一账号还需能运行已配置的 Codex CLI。

构建在临时检出和临时容器中执行，构建时容器禁用网络。构建环境应预置工具链及依赖。镜像通过 SFTP 下载至本机临时目录，核对 SHA-256 后短时通过只读 TFTP 提供。服务在收尾关闭，测试产物和临时目录随任务清理。

## 固件仓库配置

在待测固件仓库提交 `.serialctl/smoke.json`。其中 `image` 可指定一个工具链镜像。需要按实际工程选择时，改用 `images` 提供可用镜像列表，程序会把构建文件片段交给同一服务器的 AI，从列表里匹配。也可使用 `.devcontainer/devcontainer.json` 的 `image`。

下面的命令名和回显是示例，请按测试板实际的 U-Boot、写入校验及固件指令替换。构建脚本把编译、告警门槛和静态分析作为同一个退出状态返回。

```json
{
  "schema": 1,
  "image": "registry.example.com/board/arm-toolchain:13.2",
  "build": ["./ci/smoke-build.sh"],
  "artifact": "out/firmware.bin",
  "flash": {
    "interruptWhen": "Hit any key to stop autoboot",
    "interrupt": " stop",
    "ready": "=> ",
    "steps": [
      { "command": "setenv serverip {tftp_ip}", "expect": "=> " },
      { "command": "tftpboot ${loadaddr} {tftp_file}", "expect": "Bytes transferred" },
      { "command": "run verify_and_program", "expect": "FLASH VERIFIED", "timeoutMs": 120000 }
    ]
  },
  "boot": {
    "ready": "SYSTEM READY",
    "fatal": ["panic", "Fatal error"]
  },
  "version": { "command": "version", "expect": "commit={commit}" },
  "buildTime": { "command": "build_time", "expect": "built={build_time}" },
  "checks": [
    { "name": "读取 GPIO", "command": "gpio read 17", "source": "src/cli/gpio.c:42 cmd_gpio_read()", "expect": "GPIO17=1", "timeoutMs": 10000 }
  ]
}
```

- `flash.interruptWhen` 和 `flash.interrupt` 可成对省略。提供时，程序匹配提示后原样发送按键字节，烧录和功能命令则发送命令后加 CR。
- 版本和时间命令须回读本轮构建提供的 `SERIALCTL_COMMIT` 和 `SERIALCTL_BUILD_TIME`。可用占位符还有 `{tftp_ip}`、`{tftp_file}` 和 `{sha256}`。烧录步骤须引用本轮 TFTP 地址和文件，并以目标板的写入校验成功标志结束。
- `checks` 配置需要实测的板端命令与通过条件。使用具有区分度的回显，例如写入后读回实际值。P1 遇到失败立即进入收尾，后续项标为未执行。
- 各测试步骤可携带 `source` 代码依据。旧配置缺少该字段时，页面显示等待服务器提供依据。当前后台仍以仓库的 `.serialctl/smoke.json` 提供构建、部署和判定配置，源码自动分析生成用例以及现场升级入口自动识别留待后续阶段联调。
- 版本、时间和功能检查默认按整行匹配，烧录步骤默认匹配输出片段。个别步骤可通过 `"match": "line"` 或 `"match": "contains"` 指定。整行判定可区分 `GPIO17=1` 与 `GPIO17=10`。
