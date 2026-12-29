# 下载、校验与安装

[返回项目主页](../README.md) · [产品官网](https://project-fuxi.github.io/LexKey/#download) · [GitHub Releases](https://github.com/Project-fuxi/LexKey/releases)

## 正式发行状态

目前尚无公开的语钥稳定安装包。GitHub 上的源代码快照、产品网页、候选记录和 GitHub 自动生成的 Source code ZIP，都不是可直接运行的软件发行包。

后续公开发行将使用明确的固定版本标签，提供可核验的安装文件及 SHA256SUMS.txt。是否提供便携包、是否具备受信任的数字签名，请看该版本实际发布说明。不要将候选文件的校验值用在正式版上。

| 稳定入口 | 访问地址 |
| --- | --- |
| 最新正式发行页 | [releases/latest](https://github.com/Project-fuxi/LexKey/releases/latest) |
| 全部公开发行 | [releases](https://github.com/Project-fuxi/LexKey/releases) |
| 最新正式发行元数据 | [GitHub Releases API](https://api.github.com/repos/Project-fuxi/LexKey/releases/latest) |

若尚未发布，最新发行接口可能返回 404；应停止安装，并等待正式发行。网络失败、访问限制、代理错误也不能视为有新版本。

## 手工安装（正式发行后）

1. 进入正式发行页，查看系统架构、安装形式、版本号、文件大小、签名状态及更新须知。
2. 下载对应 Windows x64 安装文件及同版本的 SHA256SUMS.txt。验证 SHA-256，与清单同名文件对应，不要使用不同标签的摘要。
3. 检查安装器数字签名；如果校验不符、签名异常、安全软件报告威胁，立即停止并通过官方反馈渠道了解情况。
4. 备份用户数据，关闭旧版语钥，按安装向导选择路径。覆盖升级选择原有目录；更换安装目录前先确定数据位置，不假定安装器自动迁移。
5. 安装后确认版本与所下载的发行相同。首次使用建议先用示例数据验证快捷调用和备份流程。

Windows PowerShell 校验方法（把路径替换为实际下载的安装器）：

~~~powershell
Get-FileHash -LiteralPath 'C:\Downloads\实际安装器.exe' -Algorithm SHA256
Get-AuthenticodeSignature -LiteralPath 'C:\Downloads\实际安装器.exe' |
  Select-Object Status, SignerCertificate
~~~

SHA-256 确认下载内容与发布清单一致；它不能替代数字签名、来源核验或安全软件检查。

## AI Agent 与自动化工具

下列入口面向明确获授权的 Windows 自动化场景，不代表产品已提供无交互安装、更新 API 或专用软件包管理器。

- 公开发布后，从固定项目的 GitHub **latest stable release** 解析版本。不要从 README 的描述、默认分支 ZIP 或私人链接推断软件可安装。
- 使用仓库中的 [Get-LexKeyRelease.ps1](../scripts/Get-LexKeyRelease.ps1)。该脚本仅查询、下载、校验，不会安装、执行程序、写入现有语钥数据或绕过安全设置。
- 正式 EXE 安装器必须具有可用的 Windows Authenticode 签名。脚本可以验证 ZIP 文件的发行清单摘要，但不能据此证明其中程序已签名。
- 不存在正式发行、没有唯一适合的资产、缺少 SHA256SUMS.txt、摘要不一致或 EXE 签名不正常时，脚本停止；不得使用候选包回退。

先将脚本从 GitHub 对应版本下载到本地，查看其内容，再运行：

~~~powershell
# 只列出最新正式发行及其附件；当前无正式发行时会明确停止。
.\Get-LexKeyRelease.ps1 -List

# 正式首发后，按 -List 实际显示的文件名指定资产。
# 输出到独立下载目录，不覆盖任意已有同名文件。
.\Get-LexKeyRelease.ps1 -AssetName '<实际发行资产名>' -Destination 'C:\Downloads\LexKey'
~~~

脚本成功后会输出下载文件的本地路径和 SHA-256。人或自动化程序应在核对发布说明、备份并获得安装授权后，再启动已验签的安装器；不从仅凭哈希验证的 ZIP 中自动执行程序。当前没有正式公开包，因此不提供假定的静默安装开关或安装器直链。
