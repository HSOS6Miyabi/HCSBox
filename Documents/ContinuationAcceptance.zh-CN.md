# HCSBox 续作验收清单

基线：`e6af99166534c5c334c8904e83a09fa32a5faf96`，分支 `codex/complete-vm-management`。本文描述尚未发布的补丁。[维护交接](MaintainerHandoff.zh-CN.md)中的历史验收仍只对应原构建。

下一批功能及完成条件见[原生功能完成清单](NativeCompletionPlan.zh-CN.md)。

本轮只针对原生 HCS、HCN 与 Guest Tool。Hyper-V 管理器及 VMMS 兼容性不在范围内，不以 `New-VM` 或 VMMS 的结果评判原生 HCS 后端。原仓库已有的 VMMS 路径保留不变。

## 用户直接看得到的变化

1. 在运行中的 VM 打开 **Guest Tool · 安装和更新**，确认客体系统和架构，点 **一键安装或更新**。宿主先查询实际运行实例。能维护的代理直接接收升级；已有任务时只提示等待。首次连接被拒绝或代理缺少维护能力时，宿主尝试挂载校验过的安装盘。超时、实例变化和损坏的回复不触发自动重试。若挂盘回执丢失，先核实并由运行实例弹出，避免删除仍在用的镜像。
2. Windows 客体中双击对应架构的 `HCSBoxGuestToolSetup.exe`，确认 UAC 和安装提示。首次安装会启动核心及网络服务；符合条件的默认安装可就地更新并保留服务设置和启停状态。Windows ARM64 请从宿主的专用入口挂载原生安装盘，不运行 x64 启动器。已提权的客体可使用 `--quiet` 完成同样的默认安装或更新，无需 PowerShell 7；自定义布局或选项仍用原命令行安装方式。Windows VSOCK 在线维护仍需原有依赖，ARM64 专用介质不启用在线维护。详见[命令行与验收说明](WindowsGuestSetupAcceptance.md)。
3. 支持光盘启动项的 Linux 桌面可打开 **Install HCSBox Guest Tool** 并在本机确认授权；受限桌面或无界面客体可在挂载目录用 `sudo sh install.sh`。没有 sudo 时由管理员以 root 执行。SSH 仍需显式指定并确认受信任的目标，不会自动探测或保存密码。便携 systemd 包用独立维护单元替代对 systemd-run 的依赖。查询返回不能维护的原因；无参数重复安装保留原选项，升级失败会尝试恢复旧文件和原启动状态。
4. 托管 VM 的 COM1/COM2 转发由 worker 持有。关连接窗口不结束转发；worker 被替换后客户端仍需重新连接。桌面访问按[授权说明](ManagedSerialConsole.md)启用，未默认授权所有交互登录用户。前台 VM 仍使用窗口内转发。
5. 管理器区分发现、缓存和操作失败，显示时间、服务与错误码。在托管状态不明时避免从原配置或副本再次启动。**宿主首次打开管理器仍会请求提权**；不要通过关闭 UAC、缓存密码或常驻管理员终端解决。若要让日常管理免重复提示，应把仅管理已注册 VM 的普通权限界面与特权操作隔开，逐账号、逐 VM、逐操作授权，绑定实时身份并支持撤销。不能把现有通用服务入口直接开放给普通账号。

## 构建与回归证据

* Windows 安装器预检：在 Windows 上用 MSVC 生成 x64 和 ARM64 启动器，检查内嵌的 #1 清单为 `requireAdministrator` 且 `uiAccess=false`。测试实际生成的 WindowsGuestSetup-x64.zip（2,546,931 字节）与 WindowsGuestTool-x64.zip（787,748 字节）通过解包和成员校验。大小只用于区分这次预检构建，重新编译后应重新计算 SHA-256。尚不能据此认定 UAC、服务回滚、重启或 VSOCK 在真实客体中成功。
* 新的 Windows 安装包用于制盘；已有维护包严格保持七项文件和 package.json，不能相互替换。下载器只读取公开 release，不读取 CI 构建产物。旧发布少安装包时保留脚本后备路径，存在但校验失败时停止。[Windows 验收与发布检查](WindowsGuestSetupAcceptance.md)。
* 隔离测试：`Tests/GuestSetupPlan.Tests.cpp` 18 项，`Tests/NativeCheckpointRecoveryPolicy.Tests.cpp` 40 项，`python3 -B Tests/TestLinuxGuestMaintenance.py -v` 7 项，`python3 -B Tests/GuestSetupMedia.Tests.py` 8 个合成案例。实际 Windows 包可用后一脚本的 `--packages` 参数另验。协议回归覆盖 DHCP 重复发现保护已绑定租约、拒绝无依据或重复的 DECLINE，文件访问测试覆盖提供程序提前退出和过期发布。
* 原生检查点恢复核对日志基线、已提交修订、配置与操作预期。遇到旧日志或配置回退时保留待决事务，禁止仅凭操作 ID 擅自清理。此策略测试不能证明在线切换、崩溃恢复或客体解冻成功。

### Windows x64 实机记录 · 2026-12-15

* **构建**：从上述基线加本轮代码构建 x64 Release 宿主，退出码 0。本次跳过 OCI 辅助程序，不代表完整打包作业通过。宿主 EXE SHA-256：`bbaf8975438762ee11fa8e36eb39c8b10f48471fbbc05faed8bfada86dc0ae0c`。
* **原生 HCS**：独立 worker 创建无磁盘、无网卡的一次性 VM，在同一运行实例上读回 `Running → Paused → Running`。COM1 和 COM2 的独立状态通道都观察到连接、暂停及重新连接。执行 `ForcePowerOff` 后 worker 正常退出，退出码 0。此次验证不使用 VMMS；强制断电不等于客体正常关机。
* **安装介质**：在保留生产访问控制的情况下，实际调用 IMAPI 生成并检查 Windows 安装器伴随包、旧版 Windows 维护包和 Linux 合成样例的三种 ISO，目录布局和关键文件内容符合预期。未把 ISO 挂入 VM。
* **未覆盖**：没有引导真实客体操作系统，也未验证客体内的交互安装、升级回滚、卸载、重启或 VSOCK 数据传输。未在生产环境部署。

## 实机验收顺序及未完成范围

只用新建、身份可核对的一次性 VM 和专用空目录。回归无磁盘、无网卡的原生 HCS 场景时，核对运行进程、实例 ID 和代次，验证状态、暂停、恢复、双串口和退出清理。引导测试另用获准的独立客体镜像；不得接入原 VM、可写磁盘、私有部署配置或现有日志工具。创建失败不算运行通过。每步保留版本、动作、读回、清理结果和跳过原因。

| 范围 | 仍需完成的验证或开发 |
|---|---|
| P0 | 宿主管理器真实普通用户和管理员入口、状态不可用现场、快速重开和选择恢复；托管服务重启后的串口接管、客户端重连、权限、忙与离线输入；Windows/Linux 从首次安装到真实更新、断流回滚、重启和卸载后文件服务读回。任务受理不等于完成。 |
| P1 | 检查点全链路故障注入、确认跨进程恢复边界；WinFsp 实际激活、授权撤销、并发重命名与崩溃恢复；真实 DHCP 发包和租约重启；Intel GPU 设备创建及负载校验。 |
| 平台与交互 | 显示与 DPI、窗口生命周期、安装升级、资源与本地化；SCSI/QoS、CPU/NUMA、动态内存及 Linux 客体的实际读回；原生网络策略的宿主版本差异。 |
| P2 | HCS/HCN 逐版本覆盖、迁移双机及存储交接、容器和层、物理设备与诊断。未覆盖的硬件和接口按[功能矩阵](HyperVFeatureCoverage.md)逐项登记，不从其他后端推断支持。 |

完整验收前不发布、不升级已部署环境。操作细节见 [Guest Tool 维护](GuestToolMaintenance.md) 和 [原始任务矩阵](MaintainerHandoff.zh-CN.md)。
