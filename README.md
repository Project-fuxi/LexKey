<div align="center">
  <img src="assets/icon.png" alt="语钥 LexKey" width="86">
  <h1>语钥 · LexKey</h1>
  <p><strong>常用文字，随手即用。</strong></p>
  <p>Windows 本地短语库与独立加密密码箱 · L 系列</p>
  <p>
    <a href="https://project-fuxi.github.io/LexKey/">产品官网</a> ·
    <a href="https://project-fuxi.github.io/LexKey/#demo">在线体验</a> ·
    <a href="#下载与安装">下载与安装</a> ·
    <a href="docs/FAQ.md">使用帮助</a> ·
    <a href="https://github.com/Project-fuxi/LexKey/issues">问题反馈</a>
  </p>
  <p><img src="assets/manager.webp" width="860" alt="语钥短语管理界面：分组、搜索、正文、备注与快捷键"></p>
  <sub>已公开的历史候选版实机截图，使用示例短语；最终发行版本的界面以发行页为准。</sub>
</div>

语钥把散落在文档、聊天窗口与备忘录中的常用文字整理成可随时调用的短语库。选择一条短语，将内容送回正在编辑的窗口；需要保存凭据时，则使用与普通短语分开的密码箱。

> [下载语钥 1.0.0.8 / Windows x64](https://github.com/Project-fuxi/LexKey/releases/tag/v1.0.0.8) · 安装版和便携版均未签名，请核对 SHA-256。

## 下载与安装

| 渠道 | 用途 | 状态 |
| --- | --- | --- |
| [GitHub Releases](https://github.com/Project-fuxi/LexKey/releases) | 正式及历史发行文件、更新说明、校验清单 | 已发布 |
| [产品官网](https://project-fuxi.github.io/LexKey/#download) | 下载指引和安装注意事项 | 已上线 |
| [AI Agent / 脚本安装指南](docs/DOWNLOAD.md) | 查询正式发行、验证下载及启动安装器 | 未签名安装器不支持自动安装 |

目标平台为 Windows x64。安装版计划包含 Qt 运行库，不要求用户自行安装开发环境。单独的便携版、具体支持版本及其他平台，以实际发行说明为准。

## 核心功能

| 短语库 | 快速调用 | 独立密码箱 |
| --- | --- | --- |
| <img src="assets/main.webp" width="250" alt="短语库主界面"> | <img src="assets/quick.webp" width="300" alt="短语快捷调用"> | <img src="assets/vault.webp" width="210" alt="密码箱创建界面"> |
| 分组、收藏、备注、拼音/别名检索、批量编辑、导入导出 | 全局快捷键、跨窗口输入、贴边悬浮球、快速选择常用内容 | 本地加密保存、加密备份恢复；与短语库分开管理 |

## 三步上手

1. 在短语管理窗口添加短语，按需填写备注、搜索别名或设置快捷键。
2. 在目标应用的编辑区定位光标；使用快捷调用面板搜索并选择短语。
3. 管理日常文字与密码箱时分开备份；迁移、覆盖升级前保留用户数据。

还未安装？可先试试[官网交互演示](https://project-fuxi.github.io/LexKey/#demo)。演示只在网页内部运行，不会将内容发送到其他应用，也不需要真实密码。

## 使用帮助与反馈

- [常见问题与数据迁移](docs/FAQ.md)
- [发行与文件校验](docs/DOWNLOAD.md)
- [安全说明与漏洞报告](SECURITY.md)
- [更新记录及状态](CHANGELOG.md)
- [项目与质量说明](https://project-fuxi.github.io/LexKey/quality.html)
- [提交问题](https://github.com/Project-fuxi/LexKey/issues/new/choose)

请先用无敏感内容的示例重现问题，附上版本、Windows 版本、重现步骤与预期结果。公开 Issue 不应包含主密码、密码箱文件、私人短语库、令牌或未脱敏日志。

## 许可与项目边界

语钥基于 MIT 许可的 [QuickSay](https://github.com/DarkKandaoMaster/QuickSay) 维护和扩展，保留[原始许可](LICENSE.txt)及[第三方声明](THIRD_PARTY_NOTICES.md)。

本仓库的 main 分支用于产品网站、发行与公开反馈；另有[历史 RC6 源码快照](https://github.com/Project-fuxi/LexKey/tree/eabb1e85ae60dc139abcb6a6f5ac298f9be388f6)，不等同于当前开发版。具体正式发行文件、源码对应关系和第三方分发义务，以发行页及附带许可材料为准。

普通短语不是加密凭据存储；密码箱也不承诺抵御同一 Windows 用户权限下的恶意程序。详见[安全说明](SECURITY.md)。
