# OKSwitch

[项目主页](https://luffyzhu.github.io/OKSwitch/) · [隐私政策](https://luffyzhu.github.io/OKSwitch/privacy.html)

OKSwitch 是基于TVBox开发的 Nintendo Switch 版本，须在大气层系统中运行，起因是我的 switch 一直连着显示屏，有时候想看点视频还得切换HDMI设备，有点麻烦，干脆让switch也拥有电视盒子的功能吧。
用过TVBox的应该都知道，它提供了海量的影视来源搜索（需自行配置订阅源）、然后我自己平时也喜欢看看体育直播，所以加入了咪咕及 CCTV 直播。最后是 YouTube 页面，为了它我也在软件中加入了梯子功能，目前支持的机场如下：
Trojan：普通 TCP/TLS
VLESS：TCP + TLS
SS：AES-128-GCM、AES-256-GCM、ChaCha20-IETF-Poly1305
SSR：`origin + plain`，配合 AES-128-CFB 或 AES-256-CFB
VMess：AEAD TCP，可选 TLS
AnyTLS：Clash YAML 中的内联节点。
挂上梯子还有一个好处是可以在线更新，毕竟服务器还是太贵啦。

## 安装

从 [Releases](https://github.com/LuffyZhu/OKSwitch/releases) 下载 `OKSwitch.nro`，放入 SD 卡的 `/switch/OKSwitch.nro`。如使用指向这个路径的桌面转发器，更新 NRO 后无需重新安装转发器。

首次运行后按 **−** 打开设置，在「视频源配置地址」输入自己的配置链接。仓库和安装包不预置订阅地址。YouTube 账号、代理和机场订阅也在设置页配置。YouTube、在线更新和已开启的黄果短剧共用所选代理。其他影视和直播按各自网络设置访问。

配置文件中的 `lives` 直播频道表会在后台载入「足球直播 → 电视频道」。列表可上下滚动，按 **X** 收藏频道并置顶；播放时按 **A** 打开不暂停画面的分类与频道菜单，按 **X** 收藏、**A** 换台、**B** 返回。内置 CCTV-5、CCTV-5+ 线路保留在列表前部，五星体育不再列出。第三方频道能否播放取决于源站、网络和地区限制。

黄果短剧源提供成人向内容，默认隐藏。在设置中开启「显示黄果短剧」后，「热播剧集」后面会出现「热播短剧」页。按 **X** 切换该源的分类，打开卡片可选集播放；关闭开关会同时隐藏该来源的搜索结果。播放器按需获取当前剧集地址，不保存站点账号信息。

## 浏览和续播

- 电影、剧集和短剧目录按 **+** 可手动刷新。切回最近浏览过的目录时先显示缓存，过期后在后台刷新。刷新失败会保留原有列表。
- [YouTube](docs/youtube.md) 首页每屏 6 张封面。按 **ZR** 刷新。切换代理或账号会重新加载列表，只查看设置会保留当前位置。
- 普通点播和 YouTube 播放时，每隔约 45 秒在显示新画面后保存一次本机进度，正常退出也会保存。黄果短剧不写入观看历史。登录信息、订阅、历史及备份均位于 SD 卡的 `/switch/OKSwitch/` 目录，请勿分享。
- 设置和历史先写入临时文件，从第一次保存起就保留 `.bak` 备份。删除本机播放记录、取消收藏、隐藏短剧或更换及清除地址时也会更新对应备份。主文件损坏且备份可用时，原文件另存为 `.damaged`，恢复后会重新生成备份。两份都无法读取时会保留文件，避免以空数据覆盖。
- 缺少中文系统字体时，应用会使用安装包内的[中文字体子集](docs/third-party/OKSwitchCJK.md)。界面用字已覆盖，外部片名中的生僻字仍可能缺字。

## 在线更新

进入「− 设置 → 在线更新」，OKSwitch 会读取本仓库的 [`update.json`](update.json)，通过当前 YouTube 代理下载 Release 安装包。下载中断后可续传；文件大小与 SHA-256 校验通过后，按 A 退出，由更新程序替换 SD 卡上的 NRO 并重新启动。直连网络下，更新请求也直连。当前支持 `/switch/OKSwitch.nro` 与 `/switch/OKSwitch/OKSwitch.nro` 两种位置。自动安装需要启动器支持 NRO 接续加载。

从 v1.1.1 升级到 v1.1.2 需要手动替换一次 NRO；v1.1.1 的更新入口会在替换正在运行的文件时失败。之后可在应用内更新。发布者的步骤见 [发布说明](docs/RELEASING.md)。

## 构建

需要 devkitPro、libnx、Switch 移植库及 `Makefile` 中列出的依赖。在 MSYS2 devkitPro 环境运行 `make -j4`，生成 `OKSwitch.nro`。构建所需的本机依赖目录 `.deps/` 不随仓库发布。

运行 `python devtools/verify_nro.py --package` 可检查版本、图标和内置资源，生成仅包含 `switch/OKSwitch.nro` 的压缩包。播放器、缓存和设置的本机回归测试见[测试说明](tests/README.md)。

本项目不包含用户 Cookie、账号凭据、代理订阅或抓包文件。第三方素材的说明见 `docs/third-party/`。

## 赞赏 ☕

如果 OKSwitch 对你有帮助，欢迎自愿赞赏；不影响任何功能的使用。

| 微信赞赏 | 支付宝赞赏 |
| :---: | :---: |
| <img src="https://raw.githubusercontent.com/LuffyZhu/MusicBox/main/docs/images/wechat.png" alt="微信赞赏二维码" width="220" /> | <img src="https://raw.githubusercontent.com/LuffyZhu/MusicBox/main/docs/images/alipay.jpg" alt="支付宝赞赏二维码" width="220" /> |
