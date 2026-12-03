# 单节点预生产验收记录

## 2026-12-02 本地隔离演练

| 项目 | 记录 |
| --- | --- |
| 上一正式版 | `v3.6.11`，提交 `c548916fbdb43ffe8f30aa7a530ef5bba346cbd2400e36a6b4ba369ca92c71a0`，GitHub Release 的 Linux x86-64 安装包 |
| 候选提交 | `8145eca8d77851d68d418434bb5e49b02c32e520677200f26e2b10801177fa06`，GitHub Actions 的 `linux-x86_64-candidate` |
| 环境 | Ubuntu 22.04.5 x86-64 主机，Docker 29.9.3，Ubuntu 24.04 服务容器，Redis 7.4.12 |
| 配置 | 以安装包内 production 样例为基础，后端的 `config_version` 为 `single-node-rehearsal-v1-<服务>`。单节点 Redis 使用独立的 `lb:preproduction`，开启 AOF，每次写入同步。Login 使用演练签发方 `preproduction-local-issuer`，受众为 `gateway-sdk` |
| 数据与网络 | 服务共享隔离网络命名空间，通过回环端口通信。配置、Redis 和 Gateway 结算文件分别放在版本目录之外。容器未向主机发布服务端口 |

两个 Linux x86-64 安装包都通过了 `SHA256SUMS` 校验。上一正式版压缩包 SHA-256 为 `b78f11fbcef0fdd476a3f38a56f0b5cdfd3a1d4305fd89daf3f4877ae6538b45`，GitHub 候选版为 `b97ed6327cc3c72d0add002f69cfe10dbd1df604050aa3f6e4cc9c8eba0a4b24`。候选 artifact 的 ZIP SHA-256 与 GitHub 工作流公布的摘要一致，包内版本元数据与 Git 提交一致。 [正式包](https://github.com/HoneyBury/GatewayTerminalCpp/releases/tag/v3.6.11) · [GitHub 候选工作流](https://github.com/HoneyBury/GatewayTerminalCpp/actions/runs/46873584792)

本次六份配置文件的校验清单 SHA-256 为 `788a147426c8cdbed32b6b54c6c7864f4034a63c305bdf7138261b8bffd32785`。重新签发测试密钥后应重新记录配置摘要。

| 阶段 | 演练结果 | 实测耗时 |
| --- | --- | ---: |
| 上一正式版启动 | `/health` 和 `/ready` 均通过。SDK 使用有效 RS256 令牌登录，开发口令和过期令牌均被拒绝。写入并读回 420 分 | 1.52 秒 |
| 升级候选版 | 原子切换 `current` 后启动六个服务，健康检查通过。SDK 读回 420 分，再写入并读回 840 分 | 3.31 秒 |
| Gateway 异常退出 | Docker 按 `on-failure:3` 启动新进程。重启计数增加一次，`/ready` 恢复后 SDK 读回 840 分 | 0.41 秒 |
| 带积压回滚 | 停止 Leaderboard 后，`/ready` 返回 `ready: false`。一场对局成功结束并留下一个批次。停止 Gateway 并备份结算目录，回滚后批次清空，SDK 查到 840 分及两名参赛玩家 | 3.22 秒 |
| 从备份恢复 | 停止 Redis 后备份 AOF 目录。把 Redis 和结算备份分别恢复到新目录，再启动候选版。SDK 查到三名玩家，四条成绩事件保持不变，待补交批次清空 | 3.71 秒 |

耗时从对应操作开始记录到 SDK 查验完成。带积压回滚从开始停止服务算起。恢复耗时包含备份、复制、启动和重放。本机结果用于对照同类演练。

## 复跑方式

1. 核对两个安装包的 `SHA256SUMS` 和 `RELEASE-METADATA.txt`，分别解压到独立目录。在隔离网络中为六个服务配置进程托管，并检查 Gateway 的重启计数。
2. 按单节点指南部署 production 配置和 AOF Redis。核对 `/health`、`/ready` 和结算积压指标。在隔离环境先用临时 RS256 签发方验证，再在目标环境用两个测试账号和目标身份服务签发的令牌跑完整业务流。另检查过期令牌和开发口令均被拒绝。 [单节点交付](SINGLE_NODE.md#启动与验收) · [全流程客户端命令](../sdk/README.md#使用外部令牌运行全流程)
3. 在上一正式版写入已知分数，切换候选后再写入一笔。停止 Leaderboard，完成一局并确认落盘。停止 Gateway 后备份结算目录，回滚到上一正式版并核对补交结果。
4. 停止 Redis，复制完整 AOF 数据目录。把 Redis 与 Gateway 结算备份恢复到独立目录，启动候选版。通过 SDK 校验三名玩家，通过 Redis 核对事件数和重复投递结果。 [备份恢复](SINGLE_NODE.md#升级回滚与恢复)

已有 C++ 验收用例可复跑 RS256 登录、安装包切换、带积压回滚及双目录恢复，并输出各阶段耗时。执行命令见单节点指南。 [CTest 命令](SINGLE_NODE.md#本机演练)

目标环境验收归档候选提交、包摘要、六个服务的配置版本或摘要、身份服务签发方和受众、每项验证结果及恢复耗时。记录预期日对局量、用户复用情况及 Redis 重放窗口，按容量基线复测存储预算。 [Redis 结算存储对照](SINGLE_NODE.md#redis-结算存储对照)

同提交的本地 Release 构建通过全量回归，共 1,113 项通过、64 项按构建环境跳过、1 项禁用。GitHub 候选包通过独立 CMake SDK 消费者、六进程 SDK 全流程及新版双目录恢复用例。

实际预生产目标主机和目标身份服务仍待接入。完成该环境的验收后，再按发布指南决定是否创建正式版本标签。 [发布指南](RELEASE.md#发布)

## 2026-12-03 安装版回归

在 Ubuntu 22.04 x86-64 本机，用 GCC 11 构建结算整理后的 Release，安装到独立目录，以校验过的 GitHub `v3.6.11` 安装包为回滚基线。安装后的 SDK 消费者、六进程业务流、临时 RS256 登录、带积压回滚、Redis 与结算目录恢复，以及 Gateway 经 Raft 换主补交均通过。另以校验过的 `v3.6.10` 安装包验证 Raft 混合版本滚动升级。

版本切换校验耗时 2.631 秒，回滚和积压清空耗时 0.620 秒，双目录恢复和重放耗时 2.832 秒。安装版固定用户复测 60 秒，完成 140 场对局，核对 280 条 Redis 已应用结算。三次积压在 660、661 和 661 毫秒清空，Gateway RSS 起始和峰值分别为 7,832 和 8,612 KiB，队列最大等待 19.192 毫秒。运行条件和历史容量基线见单节点指南。 [安装版故障演练](SINGLE_NODE.md#发布包故障演练)
