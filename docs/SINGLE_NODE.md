# Linux x86-64 单节点交付

## 构建与安装

在与目标机兼容的 Linux x86-64 环境中按 README 准备 Release 依赖。每个提交安装到独立目录。Redis 数据目录和服务配置放在版本目录之外。

```bash
cmake --preset release
cmake --build --preset release --parallel 4
revision=$(git rev-parse --short HEAD)
cmake --install build/release --prefix "/srv/gateway/releases/$revision"
```

目标机只需安装产物。保留上一个版本目录，并记录构建提交和配置版本。首次激活可建立指向版本目录的 `current` 链接。

```bash
ln -s "/srv/gateway/releases/$revision" /srv/gateway/current.next
mv -Tf /srv/gateway/current.next /srv/gateway/current
```

## 启动与验收

在目标机上先启动 Redis，启用 AOF，并使用独立数据目录。为 Leaderboard 设置 `REDIS_HOST`、`REDIS_PORT` 和 `REDIS_LEADERBOARD_KEY`。如配置了 Redis 认证，使用服务管理器提供 `REDIS_PASSWORD`。从 `current/bin` 先启动五个后端，再启动 Gateway。给每个后端传入 `--config /绝对路径/服务配置.json`。 [本地运行示例](../README.md#本地运行) · [后端配置加载](../src/app/application_config.cpp)

Gateway 的 TCP 和管理端口分别由 `--port` 和 `--http-port` 设置。通过命令行指定各后端的主机与端口，例如 Login 使用 `--login-host` 和 `--login-port`，匹配服务使用 `--matchmaking-host` 和 `--matchmaking-port`。设置 `GATEWAY_CONFIG_PATH` 指定 Gateway 配置文件。若同时设置 `CONFIG_PATH`，Gateway 优先读取它。配置文件的 `backends` 段会更新命令行初始化的路由，部署时保持两处地址一致。 [Gateway 启动参数](../examples/v2_gateway_demo/gateway_server_main.cpp) · [Gateway 配置加载](../src/v2/gateway/tcp_gateway_server.cpp)

版本切换时可从安装包的 `share/GatewayTerminalCpp/config/environments/local/` 获取配置示例。`v3.6.8` 的对应目录为 `share/boost_gateway/config/environments/local/`。将部署配置和 Gateway 的结算目录放在版本目录之外。

启用 Gateway 管理端口后，检查 `/health` 和 `/ready` 的 JSON 响应正文，再通过 `current/bin/sdk_full_flow_client` 验证业务链路。全流程客户端会创建测试对局并写入成绩。使用独立验收环境或榜单。升级前记录一个已知榜单分数，升级与回滚后通过 SDK 核对。

使用外部鉴权的环境按 Login 配置部署 RS256 公钥或 JWKS，并核对签发方与受众。用目标身份服务签发的两个测试令牌运行随包的全流程客户端，并验证开发口令被拒绝。 [外部令牌用法](../sdk/README.md#使用外部令牌运行全流程) · [生产 Login 配置样例](../config/environments/production/login-jwks.example.json)

## 升级、回滚与恢复

1. 结束正在进行的对局并停止 Gateway，再停止五个后端。确认所有服务已退出。
2. 将 `current` 切到候选版本，按启动顺序重启并执行验收。保留原 Redis 数据目录。
3. 若验收失败，停止服务，将 `current` 指回上一版本，再启动并检查候选版本期间成功保存的成绩。
4. 独立演练数据恢复。停止 Redis 后复制完整数据目录作为一致性备份。恢复时使用独立目录和端口启动同版本 Redis，先通过 SDK 验证榜单，再决定目标环境切换。Redis 7 启用 AOF 时，备份应包含整个 AOF 子目录和 manifest。
5. 停止 Gateway 后复制完整结算目录。使用原样保留的文件和幂等键恢复到独立目录，再启动 Gateway 补交。若 Redis 的恢复点已包含这些成绩，确认重放后的成绩事件数保持一致。

## 结算目录

Gateway 配置 Leaderboard 后，默认将待投递结算写入工作目录下的 `runtime/gateway/<端口>/settlements`。部署时可用 `GATEWAY_SETTLEMENT_DIR` 指定独立的持久目录，每个 Gateway 进程使用一个目录。版本切换和进程重启时沿用该目录。Gateway 确认记录落盘后返回结算成功，并在后端恢复可用时继续投递。补交由独立线程逐批执行。

| 环境变量 | 默认值 | 生效范围 |
| --- | ---: | --- |
| `GATEWAY_TCP_QUEUE_MAX_PACKETS` | 4096 | Gateway 业务线程待领取的 TCP 业务包数 |
| `GATEWAY_TCP_QUEUE_MAX_BODY_BYTES` | 33554432 | 上述业务包正文的合计字节数 |
| `GATEWAY_SETTLEMENT_MAX_BATCHES` | 4096 | 磁盘待补交批次数 |
| `GATEWAY_SETTLEMENT_MAX_BYTES` | 67108864 | 磁盘待补交记录的序列化字节数 |

四项均接受正整数并在 Gateway 启动时读取。TCP 入队达到上限时返回 `gateway_queue_overloaded`，客户端可在队列回落后重试该请求。心跳、Echo、断连清理和后台完成通知仍按原流程处理。通过 `gateway_runtime_queue_rejected_packets_total` 查看拒绝次数。

待补交已达上限时，Gateway 在发送新的战斗输入或主动结束请求前返回 `leaderboard_settlement_backlog_full`。积压下降后可重试。若单批记录超出剩余空间，写入失败会返回 `battle_settlement_persistence_failed`。已确认记录仍按原键补交，降低配置值时继续恢复和清空既有记录。永久拒绝归档和运维备份单独管理，磁盘需为这些文件留出空间。

单机 Leaderboard 对同一玩家自动结算时，仅在新分数更高时更新榜单和显示名。较低分和同分也会确认结算，因此重复投递时仍按幂等键处理。SDK 主动提交按提交值更新榜单。配置 Redis 后，成绩、幂等标记和成绩事件一起写入。事件索引类型错误时，Gateway 保留自动结算记录并重试。

管理端口的 `/metrics` 提供以下指标。

- `gateway_leaderboard_settlement_pending_batches` 是待投递对局批次，包括正在处理的队首。
- `gateway_leaderboard_settlement_oldest_age_ms` 是队首从入队至今的毫秒数。队列为空时为零。旧记录没有入队时间时，使用文件最后修改时间估算。
- `gateway_leaderboard_settlement_delivery_failures_total` 是本次 Gateway 启动后失败的投递尝试。同一记录重试失败会多次计数。
- `gateway_leaderboard_settlement_rejected_scores_total` 统计本次 Gateway 启动后归档的永久拒绝条目。
- `gateway_leaderboard_settlement_pending_bytes` 统计未清理的待补交记录字节数。
- `gateway_leaderboard_settlement_backlog_refusals_total` 统计因积压已满而被拒绝的战斗请求。

- `gateway_rate_limit_connection_buckets` 随连接关闭回收。短时间用同一用户重连仍消耗已有用户桶的余额。空闲至少 30 秒且令牌可补满的用户和地址桶在维护时回收。通过 `gateway_rate_limit_user_buckets` 观察用户桶数量。
- `gateway_battle_completion_records` 统计尚待持久化重试的桥接对局结果。当前对局成功结束后清理房间中的对局标记，旧局的迟到回包不会再次落盘或修改新局。
- `gateway_leaderboard_settlement_keys` 统计网关为待投递批次保留的去重键。整批投递和磁盘清理完成后释放这些内存条目，Redis 或 Raft 继续按原始幂等键处理重放。

永久拒绝条目以 `.rejected` 文件留在结算目录，记录原始成绩、对局和幂等键、拒绝原因。处理时先备份原文件，再根据原因核对当前榜单和事件。关闭 Gateway 后才移动需要人工处理的文件。

如果启动报告 `.pending` 损坏，按日志中的路径和解析原因检查备份。优先用同一条原始结算记录恢复。需要隔离文件时，保留损坏原件并记录缺失的对局与幂等键，重启后再核对榜单。

已用 `v3.6.11` 与 `v3.6.10` 安装包验证了单节点回滚。演练沿用结算目录和 Redis 数据，`v3.6.10` 可消化队列积压，切回 `v3.6.11` 后可核对榜单及事件，确认重放结果。

## 本机演练

构建安装或解压前后两个版本，并安装 `redis-server`。以下 CTest 用例在回环端口运行六个服务，验证切换期间的成绩、待补交文件的保留、切回后补交，以及从 Redis 和 Gateway 结算目录副本恢复。两个环境变量都应指向对应安装目录下的 `bin/`。
演练使用临时 RSA 密钥，测试客户端用 RS256 签名，Login 只加载公钥。每次切换均验证开发口令拒绝和签名令牌登录。用 `-V` 查看每个阶段的毫秒耗时。 [预生产验收记录](PREPRODUCTION.md)

```bash
cmake --preset release -DBOOST_TEST_REDIS=ON
cmake --build --preset release --target project_v2_multi_process_tests
GATEWAY_TEST_BASELINE_BINARY_DIR=/srv/gateway/releases/previous/bin \
GATEWAY_TEST_CANDIDATE_BINARY_DIR=/srv/gateway/releases/candidate/bin \
ctest --preset release -V -R SingleNodeInstallUpgradeRollbackAndRestore
```

## 战斗重连与 Raft 排行榜

正在运行的 Gateway 可在玩家重新登录后恢复进行中的房间会话。SDK 调用 `battle_state("")` 可读取该会话的恢复快照，再继续提交对局输入。

集群各节点升级到支持结算日志的版本（自 `v3.6.11` 起）后，在每个 Leaderboard 配置中设置
`raft.leaderboard_settlement_enabled` 为 `true`。首次启动前创建各节点自己的 Raft 数据目录，并在重启和升级时保留。
启用后，服务从 Raft 已提交日志恢复排行榜和自动结算幂等键。榜单读取以该日志重放结果为准，
单机 Redis 的成绩和事件属于独立的存储模式。切换前核对已有榜单是否完整记录在 Raft 日志中。
写入新结算日志后，回滚时使用能读取该日志的版本。

在 Gateway 的 `backends.leaderboard.raft_peers` 中列出集群各节点的 `host` 和 `port`，最多九个地址。启动时继续传入 Leaderboard 地址参数。Gateway 遇到拒绝写入的 follower 时会尝试配置中的其他节点。网络中断后，读取与带幂等键的自动结算可以换节点重试。排行榜读取可能命中仍在同步的 follower。

```json
{
  "host": "leaderboard-1",
  "port": 9505,
  "raft_peers": [
    { "host": "leaderboard-1", "port": 9505 },
    { "host": "leaderboard-2", "port": 9506 },
    { "host": "leaderboard-3", "port": 9507 }
  ]
}
```

## 发布包故障演练

按「本机演练」配置 `BOOST_TEST_REDIS` 并构建测试目标。将上一版本和当前版本的安装包分别解压，保留两份安装目录。以下 C++ 用例验证三个 Leaderboard 进程滚动升级、启用结算日志前回滚，以及启用后换主与节点重新加入。

```bash
GATEWAY_TEST_BASELINE_BINARY_DIR=/srv/gateway/releases/3.6.10/bin \
GATEWAY_TEST_CANDIDATE_BINARY_DIR=/srv/gateway/releases/3.6.11/bin \
ctest --preset release -R InstalledRaftRollsVersionsAndResumesSettlements
```

对支持 `raft_peers` 的候选安装包运行经 Gateway 的补交演练。测试会停止旧主与一个 follower，待 Gateway 落盘后恢复多数节点，从 SDK 核对新主写入以及积压成绩。

```bash
GATEWAY_TEST_CANDIDATE_BINARY_DIR=/srv/gateway/releases/candidate/bin \
ctest --preset release -R InstalledGatewayDrainsSettlementsAfterRaftLeadershipChanges
```

用以下命令记录单节点在三次排行榜停服和恢复期间的登录、建房、对局流程延迟、
Gateway 队列等待、积压清空时间和进程 RSS。用例在开始、每分钟、每次停服与恢复以及负载结束时输出 `settlement soak sample`，记录 Gateway RSS、结算积压和 Redis 的 `used_memory`、`aof_current_size` 字节数。每轮停服期间完成五场对局，检查五份结算记录落盘，恢复后核对积压归零。负载结束后重启 Redis，核对榜单人数、成绩事件数和已应用结算键数。汇总的 `redis_restart_ms` 从重新启动计时，到首个榜单查询成功为止。

在待验收主机上构建启用 `BOOST_TEST_REDIS` 的 Release 测试目标，指定候选安装包的 `bin` 目录。测试会启动独立的六个服务和启用 AOF 的 Redis，使用临时数据目录与端口。保留带 `-V` 的输出，连同包内 `RELEASE-METADATA.txt` 和主机配置记录归档。

```bash
GATEWAY_TEST_BINARY_DIR=/srv/gateway/releases/3.6.11/bin \
GATEWAY_TEST_SOAK_SECONDS=3600 \
ctest --test-dir build/release --timeout 3780 -V -R SettlementSoakRecordsLatencyAndRecovery
```

可将负载时间和 CTest 超时改为 300 和 420 秒进行短测。比较机器间的结果时使用相同候选包和负载时长，核对每轮清空耗时，并对照整个时段的 RSS 样本。

在相同安装产物上用 `GATEWAY_TEST_SOAK_WORKLOAD` 选择 `reconnect`（同一用户反复登录、建房和退出）、`reuse`（固定用户持续对局）或默认的 `unique`（每场使用新用户）。对照负载可运行 30 秒，使用 `--timeout 70`。加上 `GATEWAY_TEST_SOAK_VERIFY_RECLAMATION=1` 可断言已关闭连接的桶、完成记录和已交付结算键均已清理。通过 Redis 中已应用的结算键数核对每场对局，固定用户的同分补交只增加结算键。

## 单节点容量基线

使用单独的 Room 配置，将 `battle.max_frames` 设为 6000，覆盖本轮对局和收尾所需时间。本地默认值为 3 帧，适用于功能验证。按「启动与验收」运行五个后端和 Gateway，连接独立 Redis 并启用 Gateway 管理端口。运行下一组前重启服务，使用新的榜单键和结算目录。

```bash
current/bin/v2_gateway_pressure --host 127.0.0.1 --port 9201 --scenario battle \
  --clients 16 --room-group-size 2 --load-model closed-loop --interval 100 \
  --duration 60 --ramp-clients-per-second 100 --ramp-timeout 10 --io-threads 2 \
  --user-prefix capacity --room capacity --output normal.json
```

突发场景启动 Gateway 时设置 `GATEWAY_TCP_QUEUE_MAX_PACKETS=8`，压测参数改为 `--clients 64 --load-model open-loop --interval 10 --duration 12 --ramp-clients-per-second 300 --output burst.json`。各场景均使用一个 Gateway I/O 核和 `V2_RATE_LIMIT_LOGIN=10000`。

退出码 0 对应 `completed` 或 `completed_with_overload`。后者表示已达到压测目标且收到过已知的过载拒绝。退出码 1 对应 `failed` 或 `incomplete`。退出码 2 表示结果文件打开失败。退出码 3 表示超时，具体阶段见 `timeout_reason`。

- `expected_overload_responses` 包括 TCP 业务队列拒绝、限流、Battle 路由饱和和结算积压满时的明确拒绝，统计范围覆盖准备、负载和收尾。准备和结算请求使用新请求 ID 有界重试。
- `business_response_errors` 统计与在途负载请求匹配的错误响应。它包含负载阶段的过载响应。终止会话的其他异常响应计入 `unexpected_error_responses`，终止会话的过载拒绝计入 `rejected_clients`。
- 对照 `/metrics` 的 `gateway_runtime_queue_rejected_packets_total`、`gateway_runtime_queue_peak_depth` 和 `gateway_runtime_queue_max_wait_us`。队列深度包括会话关闭及后台完成通知，8 包限制作用于 TCP 业务包。压测 P99 来自延迟直方图，包含与负载请求匹配的错误响应。

2026-12-02 在同一台 Linux x86-64 主机上运行 Release 服务、Redis 和压测程序，CPU 为 Intel Core i7-14650HX。Gateway RSS 每 250 ms 采样一次。

| 负载 | 结果 | 业务成功响应/秒 | 响应 P99 | Gateway RSS 峰值 | 压测过载响应 | TCP 队列拒绝 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 16 客户端，闭环 60 秒 | `completed` | 156.6 | 5 ms | 8,988 KiB | 0 | 0 |
| 64 客户端，开环 12 秒，TCP 队列限额 8 | `completed_with_overload` | 357.3 | 20 ms | 9,188 KiB | 70,301 | 200 |

同机的 300 秒排行榜恢复演练使用 `753632f` 的 Release 安装产物，完成 673 场对局并核对 Redis 榜单和事件数。积压峰值为 5 批，三次恢复分别在 712、711 和 662 ms 清空。登录、建房和完整对局流程的 P99 分别为 10.151、5.101 和 172.266 ms。Gateway RSS 起始、峰值和结束分别为 7,992、9,484 和 9,484 KiB。

### 一小时结算恢复实测

2026-12-02 在 Ubuntu 22.04.5 x86-64、Intel Core i7-14650HX 主机上运行 `1a84a4c` 的 Release 安装产物。测试使用本机回环、Redis 6.0.16 和 AOF 同步写入，依序创建新用户和房间并完成对局。3600 秒内完成 7,956 场，最终榜单人数与成绩事件数均为 15,912。

| 阶段 | Gateway RSS | 待补交峰值 | 从启动 Leaderboard 到积压清空 |
| --- | ---: | ---: | ---: |
| 启动 | 7,916 KiB | 5 批 / 3,485 B | 661 ms |
| 第 20 分钟 | 11,472 KiB | 5 批 / 3,620 B | 662 ms |
| 第 40 分钟 | 14,344 KiB | 5 批 / 3,620 B | 662 ms |
| 第 60 分钟结束 | 17,264 KiB | 0 批 / 0 B | — |

启动 RSS 在首轮停服前采集，第 20 和 40 分钟的数据在恢复后采集。登录、建房和完整对局流程的 P99 分别为 10.158、5.111 和 147.110 ms，Gateway 队列等待最大值为 105.154 ms。恢复后积压均归零。

Gateway RSS 在负载结束前仍持续增加。第 10 到第 59 分钟的 `smaps_rollup` 样本显示私有脏页从 2,896 KiB 增至 9,992 KiB，共享干净页维持 3,916 KiB。代码排查入口包括限流器保留的会话与用户桶，以及 Gateway 按 ID 保留的已完成对局集合。各容器的内存占比待进一步测量。 [限流桶](../include/v2/gateway/rate_limiter.h) · [对局完成状态](../src/v2/gateway/gateway_runtime.cpp)

实际预生产目标主机的复测待接入。

### 网关状态回收对照

使用只增加指标的 `fdb5df4` 作为基线，与修复后的 `4fbe93c` 在同一主机上分别跑三组 30 秒负载。下表按连接桶、用户桶、对局完成记录、结算键的顺序记录结束时的数量。

| 负载 | 完成量 | 修改前 | 修改后 |
| --- | ---: | --- | --- |
| 同一用户反复重连 | 82 次 | 82 / 1 / 0 / 0 | 0 / 1 / 0 / 0 |
| 固定用户持续对局 | 73 场 | 219 / 3 / 73 / 146 | 0 / 3 / 0 / 0 |
| 新用户持续对局 | 73 场 | 219 / 219 / 73 / 146 | 0 / 219 / 0 / 0 |

两组对局各核对了 146 个已应用的 Redis 结算键。新用户桶保留时间达到一轮维护周期后再开始回收。

`4fbe93c` 的本地 Release 候选包通过包校验、安装版 SDK 消费者、六进程全流程，及同正式版 `v3.6.11` 的切换、带积压回滚与双目录恢复。C++ 验收还覆盖 Gateway 崩溃后的补交和排行榜 Raft 换主。


#### 修复后一小时复测

在同一台主机上，`4fbe93c` 完成 7,961 场新用户对局。Redis 榜单人数、成绩事件数和已应用的结算键数都为 15,922。第 1 至第 60 分钟的 60 次采样中，连接桶和对局完成记录都是 0，用户桶在 201–406 个之间。每轮停服时 5 批结算保留 10 个网关去重键，恢复后两者均归零。

| 指标 | 修复前一小时 | 修复后一小时 |
| --- | ---: | ---: |
| Gateway RSS 起始 / 峰值 / 结束 | 7,916 / 17,264 / 17,264 KiB | 8,000 / 8,708 / 8,708 KiB |
| 登录 P99 | 10.158 ms | 10.158 ms |
| 建房 P99 | 5.111 ms | 5.109 ms |
| 完整对局流程 P99 | 147.110 ms | 146.892 ms |
| Gateway 队列等待最大值 | 105.154 ms | 100.932 ms |
| 三轮积压清空 | 661 / 662 / 662 ms | 660 / 659 / 659 ms |

修复版第 1 至第 60 分钟的 RSS 为 8,692–8,708 KiB。Debug 和 Release 全量 CTest 各通过 1,199 项，6 项按功能或验收条件跳过，1 项禁用。实际预生产主机复测仍待接入。

### Redis 结算存储对照

2026-12-03 在 Ubuntu 22.04.5 x86-64、Intel Core i7-14650HX 主机上，使用 `2ba50a2` 的 Release 安装产物和 Redis 6.0.16。两组各运行 120 秒，分别从空数据目录启动 Redis，启用 AOF 且每次写入同步。按前文命令分别设置 `GATEWAY_TEST_SOAK_WORKLOAD=reuse` 和 `unique`，并开启状态回收断言。

| 负载 | 对局 / 已应用结算键 | 榜单人数 / 成绩事件 | Redis 内存起始 → 结束（B） | 结束 AOF（B） | 三轮积压清空（ms） | Redis 重启至可查询（ms） |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 固定用户 | 273 / 546 | 2 / 2 | 873,280 → 1,058,240 | 110,047 | 660 / 660 / 660 | 100 |
| 每场新用户 | 273 / 546 | 546 / 546 | 873,280 → 1,461,632 | 544,047 | 662 / 661 / 713 | 100 |

首次采样的 AOF 均为 0 字节，结束时约为每场 403 B 和 1,993 B。固定用户负载仍为每场记录两个幂等键。内存采样取 Redis 进程的 `used_memory`，包含连接和缓冲区开销。重启后的榜单人数、事件和幂等键数均与重启前一致，恢复耗时包含就绪探测间隔。

预生产容量估算可按预计日对局量分别乘以两组每场 AOF 字节数，作为两种已测负载的每日写入参考。记录目标 Redis 的 AOF 重写设置、备份保留期和允许重放旧备份的时间范围。用目标负载实测重写前后的占用和带数据重启耗时，并据此制定磁盘和恢复预算。
