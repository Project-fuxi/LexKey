<div align="center">
  <img src="./LexKey/icons/lexkey.ico" alt="LexKey app icon" width="96">
  <h1>语钥 LexKey</h1>
  <p><strong>短语与密码，一处管理。</strong></p>
  <p>Windows 桌面快捷短语库与独立加密密码箱</p>
</div>

## 产品功能

- **短语库**：分组、搜索、收藏、常用短语及快捷键调用；点击短语即可输入到当前光标位置。
- **密码箱**：独立加密存储敏感凭据，支持加密备份与恢复。
- **统一界面**：短语库与密码箱使用同一主窗口和分页导航。
- **桌面集成**：系统托盘、全局快捷键、跨窗口文本输入。
- **轻量运行**：基于 Qt Widgets，运行时依赖随程序目录提供。

## 使用

- 默认呼出短语快搜：Ctrl+Alt+Space（可在设置中修改）
- 呼出密码箱：Ctrl+Alt+K
- 点击短语卡片即可向当前光标位置输入文本。
- 密码箱使用独立主密码；主密码无法通过开发者或本地配置找回，请妥善保管。
- 请定期在密码箱内创建加密备份，并将备份保存到安全位置。

## 安装目录

将完整便携包解压到具有写入权限的目录，运行 LexKey.exe。默认便携数据保存在程序目录的 data 子目录中（若存在 data-location.txt，则使用显式指定的外置目录）；升级前请退出语钥并备份、保留该目录。

## 构建

使用 Qt 6.12.1 MinGW 64-bit 与 MinGW 15.1.0：

1. 使用 Qt Creator 打开 LexKey/LexKey.pro，或用 qmake 生成 Makefile。
2. 默认 Release 构建目标为 LexKey.exe，不包含研发测试命令入口。
   独立测试构建：在另一空构建目录执行 qmake LexKey.pro CONFIG+=release CONFIG+=lexkey_fixtures，目标 LexKey-fixture.exe；不得纳入发行包。
3. 回归测试工程位于 LexKey/tests/tests.pro，测试目标为 lexkey_tests.exe。

## 开源来源与许可

语钥在 MIT 许可的开源短语工具基础上进行独立整合和维护，保留原项目许可证及作者署名。详见 THIRD_PARTY_NOTICES.md 与 LICENSE。

## 稳定版维护约束

当前为功能冻结后的稳定版候选，发行门禁见本地 FINAL-QUALITY-CONTRACT.md。仅修复缺陷、安全与兼容性问题；不改变备份格式版本。源码上游兼容版本 2.2.0、整合产品版本 1.0.0 与内部候选批次分开记录，候选批次并非正式稳定版版本号。

密码箱记忆登录使用当前 Windows 用户的 DPAPI，不防御同一用户权限下的恶意进程。敏感资料建议使用独立主密码、保持自动锁定并避免不需要的记忆登录。短语和普通备份是明文数据，不应存储密码。
