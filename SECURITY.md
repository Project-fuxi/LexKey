# 安全策略

## 产品使用边界

- 普通短语、导出的普通文本及相应数据不是密码库。凭据应保存在独立的加密密码箱中。
- 项目曾使用 Windows CNG、AES-GCM、PBKDF2，以及 DPAPI 保护本地自动登录材料；这些说明是工程实现边界，不是独立安全审计或认证。
- 当前 Windows 用户权限下运行的恶意程序可能读取进程、输入、剪贴板等信息。密码箱不承诺抵御这种攻击。
- 在覆盖升级、改变数据目录、卸载前，保存自己的安全备份，并使用无敏感信息的副本验证恢复。
- 只从官方 [GitHub Releases](https://github.com/Project-fuxi/LexKey/releases) 下载，参见[下载与文件校验](docs/DOWNLOAD.md)。1.0.0.8 未签名，请核对 SHA-256。

## 漏洞报告

请优先检查 [GitHub Security](https://github.com/Project-fuxi/LexKey/security) 页面是否提供“Report a vulnerability / 报告漏洞”私密入口。若可用，通过该入口提交最少必要信息。

若暂未启用私密报告，可以在 [Issues](https://github.com/Project-fuxi/LexKey/issues/new) 只提出不含漏洞细节的安全问题联络请求，待维护者提供合适的私密渠道后再交换技术细节。不要在公开页面直接披露未修复的可利用漏洞。

任何报告都不要包含真实主密码、用户密码箱、私人短语数据、账户令牌或恢复密钥。请用合成材料重现问题，说明版本、正常行为、异常行为与使用环境。若疑似已泄露真实凭据，应立即采取凭据更换、账户检查等应急措施。

目前没有承诺固定的安全支持期限或响应时限。
