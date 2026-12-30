# HCSBox 维护交接 · 2026-12-15

> **最新增补（2026-12-30）：** 先读[当前交接与踩坑手册](Handoff-20261230.zh-CN.md)，其中记录 54356ab 普通权限验收、用户关键纠正及剩余真实主客体/设备范围；下文保持原 12-15 基线和历史证据。持续维护本手册、专题及根 AGENTS.md。

> **基线后的源码变更，尚未发布。** 下表记录的是交接时的现象。续作已修改管理器状态、托管串口、Guest Tool 安装与维护、检查点恢复和 DHCP。先看[续作验收清单](ContinuationAcceptance.zh-CN.md)，再用下表安排未完成的实机验证。原有预览版不包含这些改动。本轮不要求 Hyper-V 管理器或 VMMS 兼容性，下文有关 VMMS 的任务仅供追溯，不纳入原生 HCS 验收。

本页按用户需求整理截至交接日的状态。遇到旧文档中的 “current”“pending” 或不同版本号，先看本页基线，再按构建编号追溯[原始台账](ImplementationStatus.md)。历史证据只覆盖当时测试的路径。以下优先级是建议，未承诺发版时间。

## 从哪里开始

- 使用 [HSOS6Miyabi/HCSBox](https://github.com/HSOS6Miyabi/HCSBox) 的 `codex/complete-vm-management`。目录、命名空间、服务名及可执行文件仍沿用 NanaBox。该分支与上游差异很大，按本仓库代码和测试维护。
- [Native277 预览](https://github.com/HSOS6Miyabi/HCSBox/releases/tag/v2.0.1701.0-preview.20261212.2) 对应 `1d9de878`，Guest Tool 改动在 `e7a443b`，宿主管理和串口在 `c4c69d2`，图库在 `46dbda6`。交接源码基线为 `7801744`，比图库多 7 个提交，修正 DHCP 重配置、中文消息、测试和按配置并行打包。[Build Binaries 49238334064](https://github.com/HSOS6Miyabi/HCSBox/actions/runs/49238334064) 已通过。这些后续改动尚未包含在 Native277。多个包使用 2.0.1701.0，定位问题请记录 tag、提交和文件 SHA-256。窗口内的 build identity 可能沿用旧值。
- 先读 [功能矩阵](HyperVFeatureCoverage.md)、[配置](ConfigurationReference.md)、[运行时](RuntimeManagement.md)。原生 VM 由 HCS worker 持有，VMMS 管理已注册的 Hyper-V VM，HCN 管理网络资源。某项在 VMMS 可用，不能据此推断 HCS 也有该接口。不要同时把同一组可写磁盘交给两个后端。
- UI 从 `NanaBox/QuickStartPage.cpp`、`MainWindow.cpp`、`MainWindowControl.xaml`、`VirtualMachineSettingsPage.cpp` 进入。管理链路跟进 `RuntimeService.cpp`、`RuntimeControl.cpp`、`VirtualMachineRuntime.cpp`。客体入口是 `GuestTool/GuestTool.cpp`。改选项要同时检查版本化读写、旧配置默认值、创建或热更新、读回、两套 RESW 和 SettingsText.h。重载不支持的项明确提示下次冷启动生效。
- **实测**指有特定场景的运行证据。**实现**指源代码路径已存在，可能只有编译、模拟或局部验证。**待做**需要开发。**暂缓**为明确排除、优先级降低或缺少硬件的项目。

## 优先接手的故障和缺口

| 顺序 | 现场现象与当前处理 | 后续实现和验收 |
|---|---|---|
| P0 管理器状态 | 有过网页正常、卡片却显示状态暂不可用，连接和电源均灰的报告。管理员方式启动是现场处理。服务操作入口检查管理员身份，发现路径单独调用 DiscoverRuntimeServiceMachines。缺少原失败请求的错误码，根因待复现。 | 在 QuickStartPage 的发现、缓存回退和动作请求分别保留 HRESULT、服务名和时间。区分权限不足、服务停止、worker 初始化和超时。提供提权重试并保留选中项。用普通用户及管理员分别验证启动、双击连接、断开重连和失败后按钮恢复，不能重复启动。 |
| P0 串口常驻 | 两个端口的转发器归连接窗口，打开终端才启动。地址稳定不代表常驻，关闭窗口会断开。旧工具独占 UART 会令终端一直 waiting。 | 由持有该 VM 的 worker 管理唯一上游，按 VM 身份及 COM 号提供发现接口，兼容现有路径。明确授权桌面用户，保留中完整性访问、拒绝远程客户端。报告忙、缺失、拒绝和电源状态。验收无窗口启动、关窗、服务重启、改名、重连、双端口并发和离线输入丢弃。现有日志工具也必须只接转发端。 |
| P0 客体维护 | Linux 已使用单独安装的 systemd 维护模板，不再依赖 systemd-run；Query 区分依赖缺失和模板尚未生效。旧代理仍须先引导一次。 | 见 [GuestPackageLinux.h](../GuestTool/GuestPackageLinux.h) 和 [GuestPackageProtocol.h](../GuestTool/GuestPackageProtocol.h)。只读预检不启动维护，也不能证明升级或卸载成功。仍需在精简 Linux 客体验证断流、重启、升级保留选项、失败回滚，以及卸载后实际文件和服务状态。 |
| 回归记录 | Guest Tool 测试和双架构 Linux 包通过。Windows 工作流曾因 DHCP 静态检查、家用文件权限预期和资源表失败。资源表已补 13 项并通过本地校验。 | 查 [Build Binaries](https://github.com/HSOS6Miyabi/HCSBox/actions/runs/48925900590) 和 [Guest filesystem](https://github.com/HSOS6Miyabi/HCSBox/actions/runs/48925900617)。后续 eeb2912、99101eb 等已修改 RuntimeStorageTrust、DHCP 和其他测试。保留家用合法文件正例和链接等负例。另核对独立 Guest filesystem 作业及租约重配置后的发包、持久化、停止与恢复。 |
| P1 数据一致性 | 在线生产检查点、写入文件接口的部分故障恢复尚缺完整证据。 | 按下文一次性虚拟机矩阵验收。先解决未决事务，再扩展适用硬件。 |
| P1 GPU | Intel 可枚举但 D3D12 创建设备失败。 | 独立比较探针、驱动和客体库，先验证创建设备，再提交真实工作并校验结果。 |
| P2 平台覆盖 | HCS/HCN 全接口覆盖未完成。 | 按本文末尾的方法逐个核对主机版本、接口与资源所有权。旧主机不具备的能力登记为跳过。 |

## 管理器和连接窗口

| 需求 | 已有能力与证据 | 接手动作 |
|---|---|---|
| 欢迎页 | 实现历史、工作区、搜索、已注册及运行中发现、运行优先、独立高亮连接、电源切换、双击连接和窗口复用。打开 VM 保留管理器。 | 以源配置和运行时身份去重，回归服务副本、同名不同路径、启动中排序、快速关开同一 VM、失效历史和多工作区切换。见 [发现机制](WorkspaceRuntimeDiscovery.md)。 |
| UI 整理 | 已有设备分层、分组设置、兼容策略选择、主操作高亮、精简工具栏、移除赞助及欢迎页关于入口的工作。独立 About 对话框仍有测试入口。图库为较早的隔离样例。 | 逐页核查剩余传统对话框、按钮分组、未译诊断、图标和边距。确认窗口优先用 XAML ContentDialog，短操作用定位弹层。补拍动态内存、Guest Tool 维护、真实串口会话。使用虚构配置和无个人信息的桌面。 |
| 显示 | 经典视频有手动缩放、等比例适应和分辨率调整相关路径。滑条、重置弹层裁切修复获用户确认。低分辨率、无动态视频驱动时曾出现首帧可见后黑屏。 | 复核能力判断和每 VM 记忆。固定帧缓冲仅做本地等比缩放，禁用不支持的分辨率请求。检查高 DPI、窗口缩放、输入坐标和重连首帧。增强会话维持独立策略。 |
| 电源及窗口寿命 | 实现正常与强制关机、重启、暂停、网络菜单、检查点入口和断开后的控制台处理。曾有关闭检查点窗口闪退和快速重开超时。 | 检查拥有者窗口、XAML 退出、异步回调解绑及旧代连接完成事件。连续关开子窗口和控制台，验证父窗口存活、无残留进程、重启后重新连接。正常关机覆盖服务停止、客体退出到 HCS 消失，区分超时和已关机。 |
| 安装与便携 | 有 ZIP、InstallHCSBox.ps1、服务升级和自动启停策略。快捷方式直接指向安装目录 EXE。家用存储已放宽文件所有者限制。 | 补齐安装升级时快捷方式维护、服务版本识别和可回滚的旧目录整理。保留活跃 worker、注册配置、检查点、备份和未合入代码。清理先预览再送回收站。验证系统启动延迟、恢复上次运行、关机保存或正常关闭、SCM 超时。 |

## 串口、Guest Tool 和文件

- **实测** [COM1/COM2](GuestToolMaintenance.md) 有数字图标、Windows Terminal、空地址冷启动分配、自定义路径保留。普通用户两个客户端连接提权转发器、暂停恢复不重放和单独状态通知通过隔离验证。实际旧日志桥改接 API 后恢复输出。客户端共享输入，调试前先确认当前前台程序。不要自动向正在交互的会话发送测试命令。更多传统 COM 口已暂缓，[VirtioSerial](VirtioSerial.md) 是另一种设备。
- **部分实测** 初装支持 ISO 和 Linux SSH。Windows 仍需在客体运行安装器。新版通过 Hyper-V Socket/VSOCK 传输分块和校验值，支持升级、卸载请求和结果查询。Linux 旧版经串口安装匹配包，配置逐字节一致，正常重启后查询成功。还需 Windows、Linux 双端真机 VSOCK 自升级和卸载闭环。保留基于能力的旧版本引导提示。Go 工具链用于独立文件服务组件，核心宿主和客体维护代码为 C++，不要将所有组件混作一个依赖。
- **部分实测** [WinFsp 文件访问](GuestFilesystem.md) 有运行实例发现、按 VM 审批、桌面连接、只读浏览和可写路径。普通用户 Linux 根目录读取、隔离写挂载、截断和空目录删除有分项证据。按 [命名空间](GuestFilesystemNamespace.md) 的提供程序配置核对 `\\vm$\`、运行 VM 列表、Linux 根和 Windows 盘符。补测安装后 COM 激活、多用户/RDP、重连、撤销、占用句柄、外部并发重命名与删除、崩溃后恢复。写入独立授权，卸载与删除用户数据分开。额外安全擦除已排除。
- **待做** 全链路零拷贝未实现。先测复制次数、吞吐、CPU 和延迟，再比较缓冲池、批量与异步 I/O。共享内存方案另审页所有权、边界和断连回收，不能将 VSOCK 本身当成零拷贝证明。

## 存储、检查点和平台设置

| 需求 | 现状 | 下一步和通过条件 |
|---|---|---|
| SCSI、磁盘、光驱、QoS | 已有控制器和设备位置配置、磁盘工具、VMMS IOPS 操作。 | 验证多控制器、显式和自动槽位、冲突拒绝、移除后的地址稳定性、空 DVD、热插拔与启动顺序。对照 Hyper-V 界面逐项核实最小/最大 IOPS、策略 ID 查询与清除。策略冲突要解释，避免只保存字段。 |
| 处理器和内存 | VMMS 有调度、兼容性、动态内存和 NUMA 读写路径。原生 HCS 有计算、内存和 MMIO 创建参数。 | 核实每节点 CPU/内存、每插槽节点、每核线程数、硬件拓扑重置及智能分页路径。写后读回，运行时禁止的修改注明生效时机。不能把 VMMS 参数直接拼进 HCS。 |
| 集成服务 | VMMS 提供服务管理，HCS 2.5 有心跳、关机、时间和 KVP 声明。 | 分别检查关机、时钟、数据交换、心跳、VSS 和客体服务。区分配置、已安装和正在响应。HCS 未声明不代表主动禁用。 |
| 整盘和 DDA | 已有 [物理设备准入](PhysicalDeviceAdmission.md)、[VirtualPCI](VirtualPCI.md) 和 [在线变更](VirtualPCILive.md) 路径。原设备缺少 DDA 条件及空闲硬盘，按要求跳过实机。 | 在备用硬件核对稳定身份、离线状态、分配、客体读写、归还和失败恢复。禁用不支持的入口并保留原因。 |
| 检查点管理 | 原生树、创建、还原、删除、子树处理、自动创建、位置设置和合并有不同程度实现。VMMS 另有重命名、导出及系统管理的合并。 | 验证工具栏入口、锚定确认框、选中分支影响说明、空树、关闭再开、取消、并发版本冲突。按 [状态](NativeCheckpointState.md)、[合并](NativeCheckpointConsolidation.md)、[子树删除](NativeCheckpointTreeRemoval.md)、[回收](CheckpointArtifactReclamation.md) 验证同级分支数据保留。 |

### 在线检查点不能按一个开关验收

1. 标准模式对支持的运行实例保存执行状态。生产模式要求客体一致性，不保存内存。仅在策略允许且标准路径自身可用时回退。生产专用失败必须明确报错。关机检查点成功只覆盖离线路径。
2. [在线磁盘切换](NativeOnlineProductionCheckpoints.md) 已有准备差分盘、冻结租约、原地址切换、确认和目录发布。每块子盘随父盘所在卷，目录位置独立。单盘合成验证不能代表多卷同时成功。另有 [临时保存再继续](NativeProductionContinuation.md) 路径，按其非 GPU 和持久状态条件选择。
3. 建立一次性 Linux 和 Windows 客体，分别启用冻结助手或 VSS。依次测单盘、同卷多盘、跨卷多盘，再加 GPU-PV。每盘写入同一事务号，持续写入期间捕获，确认解冻、切换后继续写入，恢复到独立副本核对事务号、文件系统、VSS writer、固件与 VMGS 行为。磁盘一致性测试不宣称保留 GPU 执行状态。
4. 注入空间不足、第二盘失败、租约到期、宿主重启和回包丢失。保留日志、原父链和待处理状态。按 [未决保存恢复](PendingProductionSaveRecovery.md) 核实实际挂载和代次，未知切换先做权威读回，禁止猜测合并。验证恢复幂等、外部分支不变及正常启动解锁。

## 网络

- **实现** 宿主交换机管理与设备分层覆盖外部、内部、专用交换机，多宿主 vNIC 与多物理上联是两种操作。按 GUID 区分同名硬件。SET、真实网卡重绑和管理网络回滚仍需备用链路。先记录管理口 IP、DNS、网关、IPv4/IPv6 绑定和交换机成员，预置本地恢复动作，再验证成功和失败后宿主均可达。
- **逐项对照** [网卡当前值](VmmsNicCurrentState.md) 和 [功能矩阵](HyperVFeatureCoverage.md)。网卡重命名、选择交换机、连接/断开、动态或静态 MAC、MAC 欺骗、VLAN、最小/最大带宽、DHCP 保护、路由通告保护、受保护网络、端口镜像、NIC 组合、设备命名、VMQ、IPsec SA 数量均需按后端核对。允许客体发 DHCP 应检查 DHCP Guard 的反向语义。对每项验证旧值、设置、读回、重启保留、过期选择拒绝。硬件卸载还要看实际流量。
- **实测与限制** [断开保留](DisconnectedAdapters.md) 在旧版主机保留四张设备及 MAC，私有闲置端点仍可能显示链路已连接。新版 HCS 2.4 在线替换、策略先于放通需另验。Default Switch 的 ICS 曾拒绝 MAC 欺骗，DHCP 也曾返回 0x80070057。用户已暂缓该线路，未查明为微软缺陷。不要自动重置 HNS、ICS 或重建宿主管理交换机。
- **实测** [WinNAT 与自带 DHCP](HostNatDhcpManagement.md) 在交换机级设置前缀、地址池、DNS、租期、排除、映射及 MAC 保留，单网卡只配置保留地址。已有 WinNAT 枚举，Native272 实测 DORA 固定租约，Native274 复核升级后已有作用域恢复。新增接口迁移、冲突、多作用域、续租和持久化故障仍需验证。方案不依赖 RRAS。Guest Tool 查询已实测，Linux 设置为运行期静态 IPv4，持久设置与 Windows 写入需按客体网络管理器实现并可回滚。
- **多网卡排障** 本机通而公网端口映射不通时，查客体入站接口、源地址策略和实际返回路由，再区分 DNS、IPv4/IPv6、TLS 和端口映射。已有案例通过源地址策略恢复。持久化应由客体管理员管理，更新后复核，避免将私有路由硬编码到项目。
- **待做** Mirrored 已有发现、同步、端口保留和可选用户态绑定协调。它与 GPU Mirror、交换机端口镜像均不同。静态程序、直接系统调用和安全执行路径无法靠 libc 包装完整覆盖。先定义双栈、回环、冲突、端口释放和异常退出语义。再评估可选 Linux eBPF 钩子与内核支持，保留用户态降级，避免声称已实现 WSL 网络等价或零拷贝。

## GPU、内存和 Linux 客体

- **实测** 旧 Windows 的 VMMS 无法用本次尝试的方式指定双卡。原生 HCS Mirror 能枚举两家适配器。按 [部署](GpuGuestDeployment.md) 与 [WSL 挂载记录](WslGpuMountReference.md) 优先使用只读 9P 共享和库叠加，明确不支持时回退到兼容绑定。保留包复制模式，后续再补中断续传、驱动切换和 Windows 客体验收。不要把枚举、路径存在、库加载和真实执行合并成一个结果。
- **实测** Linux 客体只读共享和合并库已验证，NVIDIA CUDA PTX 计算得到 41 → 42。Intel DXCore 可枚举，D3D12 在 11_0 与 1_0_CORE 曾返回 0x887A0004。驱动升级后 WSL2 枚举仍不证明执行。用同一编译型探针对比两个客体，记录适配器身份、库来源和版本，验证设备、队列、提交、读回、销毁。保留 WSL 实例和数据，资源释放与删除发行版分开。另测 WSL 与其他 VM 并用时的配额，不能从 NumVirtualFunctions=1 推断独占。
- **实测** Native247 的 Linux GPU Mirror 加 CPU 内存压力测试看到 512 → 384 → 640 → 384 MiB，暂停和策略切换已验证。原生按需求调整与 VMMS 动态内存及 AllowMemoryOvercommit 分开。补测 GPU 实际负载、Windows 客体、长期压力和内存块边界。Linux DropCache 已有独立授权和隔离 RPC 测试，默认关闭，升级不自动开启。Windows 未支持。
- **独立需求** 设备暴露不证明照片索引、人脸识别或转码软件已启用 GPU。应逐个测应用后端、性能和回退，再决定是否撤回 CPU 补丁。自定义引导、厂商补丁及发行镜像属于单独部署项目。


## 更低层的 HCS / HCN 工作

已有大量底层接口，尚无“全部功能完成”的证据。先对照下列文档的限制，再按目标 Windows SDK 和实际导出建立增量清单。每行记录 API、最低版本、类型/字段、调用者、读回、失败清理、测试 ID 和跳过原因。把创建时声明、运行时修改、查询、事件订阅与恢复分别验收。专家 JSON 不计为结构化编辑器覆盖。

| 领域 | 源码已有工作与文档 | 未完成或需独立验证 |
|---|---|---|
| HCN | [所有权](HcnNetworkOwnership.md)、[资源修改](HcnResourceModification.md)、[远程端点](HcnRemoteEndpoints.md)、[负载均衡](HcnLoadBalancerModification.md)、[命名空间](HcnNamespaceContainers.md) | 覆盖网络、端点、命名空间、路由和负载均衡的事件刷新、外部删除和陈旧选择。区分原位修改与删除重建，验证失败时保留原资源，系统资源只读。 |
| HCS 迁移与克隆 | [克隆](HcsClones.md)、[迁移](NativeHcsMigration.md)、[对端](NativeHcsMigrationPeer.md)、[存储契约](NativeHcsMigrationStorageContract.md) | 用独立双机验证身份、磁盘交接、断网、源端恢复和目标端提交，避免双写。冷克隆证据不外推到在线迁移。 |
| 容器与存储层 | [容器](HcsContainers.md)、[Base OS](BaseOSLayers-Handoff.md)、[存储层](HcsStorageLayers.md)、[OCI](WindowsOCILayerImport.md)、[CCG](ContainerCredentialGuard.md) | 已有类型、宿主和托管容器、实用 VM、映射和租约相关代码。用匹配镜像验证真实启动、父子退出顺序、挂载清理、恢复和 CCG。独立核验覆盖层、旧可写层、过滤器及镜像租约。 |
| 设备及诊断 | [PMem](VirtualPMem.md)、[CPU 组](HostCpuGroupsAndNetworkObservations.md)、[客体进程](HcsGuestProcesses.md)、[诊断](HcsWerReports.md) | 文件型 PMem 与物理后备、在线修改分开。补测真实资源绑定、进程重接、诊断产物归属和清理。未支持版本要能只读显示和解释。 |

历史上游路线图的 VMCX 导入、RDP 文件及 MsRdpEx 没有列为本轮交付。一次性 VMDK 迁移也不等于内置转换器。若产品化，先识别描述符、快照链及扇区布局，再按有效区块并发写入动态 VHDX，保持逻辑容量，空间不足暂停续传，核验后才切换。跳过零块不保证覆盖所有文件系统空闲空间。不要默认缩小客体文件系统或 LVM。

## 构建、发布与人事交接

1. 在干净 Windows 工作区记录 `git rev-parse HEAD` 和 `git status --short`，检查 .github/workflows/BuildBinaries.yml 的编译器、SDK、依赖恢复及配置目录。解决方案为 NanaBox.slnx。开发时复用同一架构和配置的中间目录。打包时按配置核对产物，避免混用 Debug、Release 或旧 worker。
2. 快速修改先运行对应测试。设置资源用 `powershell.exe -NoProfile -File Tests/ValidateSettingsResources.ps1`。宿主包看 GuestTool/BuildGuestFilesystemHost.ps1，Windows 客体看 GuestTool/BuildWindowsGuestTool.ps1，Linux 双架构看 LinuxGuestPackage.yml。另查 GuestFilesystem.yml 与客体测试，不把单项 CI 通过写成整套实机通过。
3. 交接时工作区有未跟踪的 Tests 文件，涉及 GuestFilesystemNamespaceRaces/Recovery、HostNetworkAdmissionIncrementMocks、NativeCheckpointCurrentLeafConsolidation、RpcChildStartupDiagnostics、VmmsNicCurrentState、WinFspPlan9GuestRenameStaleCleanupRepro，另有 Validation 和 externalValidation。本地存在不代表克隆时可得。先按用途评审和去除本机数据，独立提交可复用测试。切勿批量暂存。
4. 对照 [发布记录](ReleaseNotes.md) 的 6 件产物，核查 ZIP 内清单、Linux 内部校验、架构和可追溯提交。检查二进制内嵌的开发机路径和截图隐私。新建草稿，核对远端大小和 SHA-256 后发布。维护下载器选择最近公开发布，包括预览，必须带全同名客体包。保留旧标签。正式环境单独审批和备份，发布不会自动升级运行服务。
5. 每次实测在台账记录日期、提交、主机版本、架构、后端、客体、动作、读回、清理和未覆盖范围。敏感部署路径、凭据、串口日志、MAC、路由、硬盘及私有引导文件留在运维环境，仓库只放通用示例。
