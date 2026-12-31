# 发布 OKSwitch 更新

1. 修改 `Makefile` 中的 `APP_VERSION`，使用形如 `1.1.10` 的三段数字版本号。NRO 元数据和更新程序共同使用这个值。
2. 先按[测试说明](../tests/README.md)完成回归测试。运行 `make -j4` 构建 `OKSwitch.nro`，再用 `python devtools/verify_nro.py --package` 核对元数据和内置资源。清单使用脚本输出的 NRO 字节数和 SHA-256。ZIP 仅用于手动安装。
3. 在 GitHub 创建 `v<版本号>` Release，上传 `OKSwitch.nro`。先确认 Release 下载地址可访问。
4. 更新根目录 `update.json` 的 `version`、`url`、`size`、`sha256`，再推送到 `main`。务必最后推送清单，避免用户下载到尚未上传的版本。
5. 在真机从上一个版本检查并安装更新，确认重启后版本正确。仅依靠模拟器无法验证 SD 卡上 NRO 的替换行为。

应用仅在清单版本高于当前版本时下载更新。在线更新下载时使用当前 YouTube 代理或直连，清单也走相同代理。更新文件会先保存为 `.update.nro` 并校验，下载中断后可续传。下载完成后由已验证的新 NRO 接续启动，替换旧文件；旧文件在替换时暂存为 `.backup`。从 v1.1.1 升级到 v1.1.2 需要手动替换。
