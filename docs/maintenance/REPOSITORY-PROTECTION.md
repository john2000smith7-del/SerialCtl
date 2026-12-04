# 仓库保护与开发发布流程

## 当前 GitHub 设置

- 仓库公开，默认分支为 `main`。PR 合并后自动删除源分支已开启。
- `main` 使用 GitHub 分支保护，必须通过 PR 合并。保护适用于管理员，禁止直接推送、强推和删除。
- 当前服务端没有要求固定的额外批准人数或特定状态检查。维护者仍按仓库约定审核本地测试证据、远端生产打包和适用的自动更新结果，使用 squash 合并。
- 设置变更后重新读取 GitHub。仓库和主线管理入口见 [General](https://github.com/john2000smith7-del/SerialCtl/settings) 和 [Branches](https://github.com/john2000smith7-del/SerialCtl/settings/branches)。

```bash
gh repo view john2000smith7-del/SerialCtl --json visibility,defaultBranchRef,deleteBranchOnMerge
gh api repos/john2000smith7-del/SerialCtl/branches/main/protection
```

`tools/configure_repository.py` 及 `.github/repository-settings.json` 属于早期私有仓库配置方案，当前公开仓库以以上 GitHub 查询为准。`.github/rulesets/` 中的主线及标签模板需独立审查和授权后启用。工作流继续以各自显式权限运行。

## 日常开发与PR

1. 按 [AGENTS.md](../../AGENTS.md) 阅读规则、获取最新main，检查工作区，使用 feat/topic_vx.y.z_YYYYMMDD_HHMM 临时分支（北京时间）。
2. commit与PR标题为 类型(Vx.y.z): 修改摘要；正文有“修改内容、验证情况、兼容性”三节。PR模板支持Markdown标题。
3. 在任务 worktree 本地完成仓库策略和适用回归，记录测试对应的提交及结果，再推送触发现有 Windows 生产编译打包。云端测试项限于自动更新。
4. 查看全部适用验证及真实截图，保留失败和未执行记录。按 AGENTS.md 的现行性能门槛验收，禁止跳过检查、删除断言或临时改用宽松阈值来制造通过。只读诊断不构成产品修复授权。
5. 合并前确认最新 `main`。主线变化时，在本地复验受影响的组合场景并核对对应提交的生产包。所需检查、审核和授权满足后通过 PR squash 合并。合并后核对远端源分支已删除，再清理可安全删除的本地分支和 worktree。
6. CI 或审查未通过时，保留 PR 和分支供修复。

模板位于 [.github/pull_request_template.md](../../.github/pull_request_template.md) 与 [.github/ISSUE_TEMPLATE](../../.github/ISSUE_TEMPLATE)。发现疑似秘密问题按 [SECURITY.md](../../SECURITY.md) 私下处理，不在反馈中粘贴正文。

## 正式发布门槛

发布仅保留 main 的 workflow_dispatch 入口，拥有者身份明确触发；不再通过 release/** 分支中的请求文件自动发版。触发是一次明确发布操作，不等于购买服务或换钥授权；AI仍须有本次正式发布授权。

1. 正式版本必须高于最新 Release。保持原签名身份、原客户端兼容、Win7 SP1／x64／MT／6.01 和双文件交付。
2. windows-build.yml 的 package 作业须在精确当前 main 成功，保留生产 PE 检查和完整 ZIP 白名单。
3. 桌面交互、性能、CTest 等验证在本地执行。发布候选的原身份旧客户端升级在云端验证。
4. 在仓库外用原私钥签署最终ZIP。verify-release-upgrade.yml自动选择最新正式Release为previous，也允许显式previous_tag但必须与最新一致；较老原身份客户端仍为V2.0.6。测试从实际归档VERSION读取版本，要求older < previous < candidate。
5. 两个真实旧客户端各执行无效签名、损坏ZIP、有效安装／健康重启／配置和用户数据保留，共六种情形。全部通过才生成SerialCtl-release-upgrade-receipt，记录ZIP SHA-256、原始update.json字节SHA-256、来源构建及真实版本。
6. publish-release.yml 使用 upgrade_run_id 恢复签名升级收据，与build_run_id、精确main、ZIP哈希和JSON字节哈希共同核对。任一失败、跳过、过期、缺收据或不匹配都拒绝发布。现有签名工具再验证原公钥与完整ZIP，最后才创建新的Release。
7. 发布后重新下载两个资产，核对签名、文件、版本、标签与构建来源，并向用户说明未运行的Win7实机、现场SSH／AI网关、板卡、电源及长时间测试。客户端更新协议及信任头未作修改。

发布在同一并发组串行执行，保留旧标签和资产。由拥有者在取得本次发布授权后从 `main` 手动触发，工作流核对验收证据。

## 产物保留与历史验证记录

新上传的普通诊断资料保留 14 天，可运行候选 ZIP 与桌面原始资料保留 30 天，正式桌面和升级收据保留 90 天。正式 Release 交付 ZIP 与 `update.json` 两个文件。正式交付的必要证据须另行持久保存。

已有50f5fbb分支run41292894215在native编译／47项CTest／ZIP验证之后，因dark/serial responsive warm P95=109ms超过100ms失败。相关失败及原始样本保留，未声明修复，也未调整门槛。新流程不能把这次构建当作成功正式发版来源。当前实际CI结果必须重新查询，历史失败不是未来代码自动失败的证明，历史通过也不是未来代码验收凭证。

流程PR的30bcdf5构建run41297573105中，47项CTest有46项通过，ssh_lifecycle报告“concurrent resize writer did not run”。原夹具没有先确认并发线程已获得调度，就开始500ms的进度等待，存在把启动延迟算入工作时间的误报路径；原日志没有调用次数，不能据此断言生产SSH故障或认定唯一根因。只补测试启动握手和诊断，原500ms进度、100ms UI及1500ms停止断言保持；增加一次600ms受控启动延迟，与原夹具作前后对照，正常及延迟证据分别保留。CMake仅新增延迟测试注册，生产源码不改；仍需实际Windows回归证明，不把夹具改动当作现场SSH验收。

针对性Windows运行41299521181已通过旧夹具受控误报复现、新夹具普通及600ms启动延迟、队列和绘制回归。600ms设置只用于冷启动握手前，原500/100/1500ms工作断言保留；新CMake共有48项测试，完整结果另查。诊断基准使用main祖先50f5fbb中相同的旧测试blob（d29de8d9aa639dea63ace30fd2e3200c6948fa7e），不依赖squash后被删除的临时分支提交；这保证仅保留main时仍可复现。

6244931的运行41299450693通过48项CTest和完整包验证，但light/serial响应热样本P95为110ms，超过100ms，完整验收失败。后续9f24a61的运行41301090652中build、全部五组截图和ASan通过，耐久测试因“Input/capture was too slow to test reversal within 200 ms animation”失败；不同运行的绿灯不抹去既有失败，也不证明100ms在全部负载下恒定成立。

耐久夹具同时使用独立录像采样和点击循环内的全屏截图，后者会占用本应测试200ms动画反转的输入间隔。受控250ms截图延迟可复现这一误报路径；仅在已有独立录像的耐久调用处取消逐次重复截图，保留真实鼠标、逐次标题／固定位置检查、200ms反转和90%响应门槛，并要求录像实际采样了该阶段。普通桌面检查仍默认逐次截图。三项受控回归还验证丢失点击和按钮移动仍会失败，不把受控时钟当作Windows产品性能证据；新的实际耐久与完整CI结果仍须另查。

历史工作流 `windows-native-diagnostics.yml` 曾使用 `ui_endurance` 针对已验证的历史 ZIP 定位问题，同时记录程序和测试提交。比对基线 `40631971674` 的 portable artifact 当时标记的到期时间为 2026-11-27T04:36:37Z。需要复查时查询档案的实际留存状态。

## 2026-11-02配额清理与重试记录

在最初959项之外继续产生的附件使盘点总数达到999项、98.927GiB。用户先查看按生成任务源码VERSION统计的清单，再明确授权删除V2.0.6之前全部290项Actions附件；已逐项核对ID、大小、创建时间、来源运行和源码SHA并删除，随后完整枚举确认只移除了获准对象。初次复核剩余709项、67.764GiB，全部32个tag、31个Release及62个发布文件不变，现有UI／诊断基线保留。这是一次明确范围的授权，不是以后自动清空附件的许可；删除回执只是元数据，不是原始附件完整备份。

d12d30a的运行41306022258第一次执行中，主构建、48项CTest、PE／ZIP、100ms弹窗验收及ASan通过，耐久实际完成60轮弹窗、198次点击并正常退出。但五组截图副本及耐久资料上传被artifact storage quota阻断，完整工作流失败。清理后已重试失败作业；第二次仍报quota，且耐久出现“Native border drag target 1180x760, actual [0, 0, 1040, 680]”。该失败保留，不以此前通过覆盖，也不继续盲目重跑求绿灯。

原夹具在按下后即移动鼠标，缺少原生捕获／移动缩放状态的观测，现有作业日志又没有完整输入轨迹；附件上传失败使原始录像未能持久保存。仅补只读诊断：在按下／移动／释放边界记录GUI线程状态和命中窗口，记录截图开销，失败时把最后几次操作、输入及尺寸观测输出到日志。没有新增等待或重发输入，500ms尺寸确认预算及目标尺寸／布局断言不改。新的实际Windows结果仍须另查，不能把诊断改动当作应用缩放问题已修复。

GitHub提示配额用量每6–12小时重新计算，当前账号准确上限／预算未由集成取得。删除附件不等于上传已恢复；后续以实际完整成功运行验收，不改公开、不自动付费，也不扩删保留版本来绕过门槛。

V2.0.19主流程改用固定官方Actions缓存传递精确候选、截图和验收收据，详见构建发布文档。缓存有独立容量与自动淘汰策略，不沿用上述artifact保留天数，不替代持久档案。精确来源、文件完整性、完整成功Windows作业、真实桌面和六项旧版升级门槛保留；缺失时失败。历史附件及已发布文件不因此删除。
