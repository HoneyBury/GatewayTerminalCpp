# GitHub 发布

Linux x86-64 安装包包含 Gateway、五个后端、C++ SDK 和本地配置示例。构建使用 Ubuntu 22.04，独立验收作业使用 Ubuntu 24.04。

## 验证候选包

在默认分支运行 **Linux release**。修改发布工作流、sanitizer 工作流或根 CMake 配置并推送到 `main` 时，也会触发候选包构建。

工作流安装 CMake 构建产物、生成压缩包和 SHA-256 校验文件。独立作业下载包，核对版本和提交，用独立 CMake 工程链接 SDK，再用解包后的程序跑六进程业务流。工作流也运行 Battle sanitizer 专项。所有作业通过后，运行记录中的 `verified-linux-x86_64-release` artifact 即为该提交的候选包。

## 发布

确认候选包验证成功后，将与根 `CMakeLists.txt` 版本一致的标签推送到同一个提交。例如：

```bash
git tag -a v3.6.8 -m '发布 GatewayTerminalCpp 3.6.8' <已验证的提交>
git push origin refs/tags/v3.6.8
```

标签触发的作业从该提交的成功运行获取候选包。作业创建 Release 草稿并上传资产，重新下载核对文件后发布。运行记录与 `RELEASE-METADATA.txt` 记录构建提交。

下载 `.tar.gz` 和 `SHA256SUMS` 到同一个目录，再执行以下命令。正式部署步骤见单节点交付说明。 [单节点交付说明](SINGLE_NODE.md)

```bash
sha256sum -c SHA256SUMS
tar -xzf GatewayTerminalCpp-3.6.8-linux-x86_64.tar.gz
```
