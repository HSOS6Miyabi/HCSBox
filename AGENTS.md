# HCSBox 维护速查

- 先读 [当前交接与易错点](Documents/Handoff-20261230.zh-CN.md)，再看 [长期维护路线](Documents/MaintainerHandoff.zh-CN.md)、[实施台账](Documents/ImplementationStatus.md) 和 [续作验收](Documents/ContinuationAcceptance.zh-CN.md)。旧记录的日期、提交、范围不可抹掉；CI 通过不等于真实 VM 验收。
- 工作分支：HSOS6Miyabi/HCSBox 的 codex/complete-vm-management。公共产品叫 HCSBox，EXE/命名空间/配置兼容名称仍为 NanaBox。先查 git status、工作树、远端与精确提交；保留用户改动，不强推，不清理没有确认归属的工作树/证据。
- [配置契约](Documents/ConfigurationReference.md)、[运行时](Documents/RuntimeManagement.md)；QuickStartPage、VirtualMachineSettingsPage、WorkspaceRefreshPolicy 及 en/zh-Hans RESW 联动维护。禁止把过期状态或卡片缓存当作运行权限；拒绝歧义路径，不重复启动。
- [Guest Tool](Documents/GuestToolMaintenance.md)、[客体文件系统](Documents/GuestFilesystem.md)、[托管串口](Documents/ManagedSerialConsole.md)；原生 C++ 核心与独立 Go 9P 服务区分。保留包格式、旧配置、只读/显式授权契约，不启用无校验模式或默认无约束写挂载。
- [功能矩阵](Documents/HyperVFeatureCoverage.md)、[原生验收预检](Documents/NativeAcceptancePreflight.md)、[结果核查](Documents/NativeAcceptanceResult.md)、[完整性检查](Documents/NativeAcceptanceReadiness.md)。HCS、HCN、VMMS 属不同后端；不拿另一后端或普通编译来冒充原生实机。
- [CLI 帮助](Documents/CommandLineHelp.md)、[配置检查](Documents/ConfigurationCheck.md)、[便携 CI](Documents/PortableCiArchive.md)、[安装](Documents/HostInstaller.md)。普通入口先验证小而精的夹具；完整发行仍保留正式 Release/x64+ARM64/CI 门槛。受控普通测试不要求 UAC。
- 真实 VM、客体、磁盘、设备、网络、特权及安装验收需独立隔离环境、明确授权、版本/身份/读回/清理证据，不重放未知结果，不把测试 ZIP 当正式发布。
- **持续维护**：每次修改代码/契约、接收用户纠正、发现踩坑、获得新验收或变更优先级，同次更新详细交接、相关专题文档和实施台账；若入口、重要规则或文档路径变化，同步更新本 AGENTS.md。列真实版本、原始证据、通过范围及未验收项；不填猜测状态。本索引应保持短小，详细历史留在 Documents。
