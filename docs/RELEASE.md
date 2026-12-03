# GitHub 发布

Linux x86-64 安装包包含 Gateway、五个后端、C++ SDK 和本地配置示例。构建使用 Ubuntu 22.04，独立验收作业使用 Ubuntu 24.04。

## 验证候选包

在 `main` 上手动运行 **Linux release**。修改发布工作流、sanitizer 工作流或根 `CMakeLists.txt` 并推送到 `main` 时，也会触发候选包构建。 [发布工作流](../.github/workflows/release.yml)

工作流安装 CMake 构建产物，生成压缩包、`SHA256SUMS` 和包内的 `RELEASE-METADATA.txt`。独立作业下载并校验包，核对元数据和安装布局，用独立 CMake 工程链接 SDK，并用解包后的程序分别走开发口令和临时 RS256 令牌的六进程业务流。

独立作业还下载工作流指定的已发布回滚基线。验收使用临时 RS256 密钥，覆盖单节点切换与 Redis 恢复、Room 重启、TCP 和结算队列限额，以及经 Gateway 的 Raft 换主与补交。验收还用解包后的服务运行 15 秒固定用户对局，核对 Redis 已应用结算数，并检查关闭的连接、已完成对局和已交付结算的网关状态已回收。Battle sanitizer 专项在同一工作流运行。分支工作流成功后，运行记录中的 `verified-linux-x86_64-release` artifact 即为该提交的候选包。混合版本 Raft 滚动与长稳演练可按单节点指南运行。 [发布包故障演练](SINGLE_NODE.md#发布包故障演练)

## 发布

从成功的 `main` 候选运行获取完整提交号，从候选包元数据获取版本并核对根 `CMakeLists.txt`。在已获取该提交的仓库中创建并推送标签。

```bash
read -r -p '已验证的版本号（不含 v） ' version
read -r -p '已验证的完整提交号 ' revision
git tag -a "v${version}" -m "发布 GatewayTerminalCpp ${version}" "$revision" &&
  git push origin "refs/tags/v${version}"
```

标签触发的作业下载同一提交已有的候选包并校验版本与提交。作业创建或更新 Release 草稿，重新下载资产并逐字节核对后发布。推送标签前确认候选 artifact 仍可下载。发布说明链接候选运行和该提交的单节点交付说明。

下载 `.tar.gz` 和 `SHA256SUMS` 到同一个目录，再执行以下命令。正式部署步骤见单节点交付说明。 [单节点交付说明](SINGLE_NODE.md)

```bash
read -r -p '已下载的版本号（不含 v） ' version
sha256sum -c SHA256SUMS &&
  tar -xzf "GatewayTerminalCpp-${version}-linux-x86_64.tar.gz"
```
