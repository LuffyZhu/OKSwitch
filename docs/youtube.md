# YouTube in OKSwitch

用 L/R 切换到 YouTube。游客可以搜索和播放公开内容。按 Y 搜索，按 X 打开订阅频道，按 ZR 刷新首页。账号推荐和账号历史的可用性取决于登录方式与服务端返回结果。

网络能直接访问时，无需配置节点。需要代理时按 −，选择 **YouTube 网络代理**，输入 Switch 可访问的 HTTP 或 SOCKS5 代理地址，例如 `http://192.168.1.10:7890`。选定的节点或代理用于 YouTube、在线更新和已开启的黄果短剧。

机场订阅也可以在 Switch 内使用：按 − 进入设置，选择 **YouTube 机场订阅**。按 A 用 Switch 键盘输入完整 HTTPS 订阅地址，或按 Y 显示局域网二维码；让手机连接同一网络，扫码后在手机浏览器粘贴地址并发送。二维码页面只在 Switch 等待输入时开放，按 B 取消。OKSwitch 会读取节点列表；选中节点按 A 启用。软件在 Switch 内启动仅监听本机的 SOCKS5 转接，YouTube 搜索、登录、订阅和视频都使用该节点，不需要电脑常驻代理。优先选标为「校验证书」的节点；标为「不校验证书」的节点会按订阅提供的配置连接。再次进入该设置可以刷新订阅或换节点；在该行按 X 清除。下次启动时会自动重新读取订阅并启用所选节点。

不想在 Switch 上输入长地址时，可以把仅含订阅 URL 一行的 UTF-8 文本文件复制到 SD 卡 `/switch/OKSwitch/youtube-subscription.txt`。首次启动时会读取这个文件，并优先启用可校验证书的节点。之后在设置页选定节点会保存选择；在设置页按 X 清除订阅后，这个文件不会被自动再次导入。

在设置页输入或选择后的订阅地址保存在 SD 卡的 `/switch/OKSwitch/settings.json` 中，内含私人令牌；上述导入文件同样私密。不要分享这些文件。订阅令牌不会编入 NRO。当前支持普通 TCP/TLS Trojan、VLESS TCP+TLS、SS 的 aes-128-gcm / aes-256-gcm / chacha20-ietf-poly1305、SSR 的 origin+plain+aes-128-cfb / aes-256-cfb、VMess AEAD TCP（可选 TLS），以及 Clash YAML 中的 AnyTLS 节点。不支持的传输或加密参数会跳过该节点，例如 WebSocket、gRPC、Reality、SS 插件及大部分 SSR 混淆组合。AnyTLS 已用用户订阅中的节点在电脑上验证握手和 HTTP 响应，并通过 Switch 构建；Switch 真机尚未验证。网盘、咪咕和系统里的其他应用不受此设置影响。

读取 Clash YAML 只是使用该订阅的配置格式，不需要安装或运行 Clash。AnyTLS 会在同一 TLS 会话内顺序复用流，空闲会话最多保留 30 秒；服务器下发的填充策略经校验后用于后续新建会话。电脑端已验证同一会话连续打开两条流，并验证更新策略不再被服务器重复下发。Switch 真机的连接和播放速度仍需实测，不能据此保证与饿饭加速器专用客户端相同。

如果订阅服务对普通客户端返回空内容，OKSwitch 会用另一种常见客户端标识重试一次，并接受整份订阅使用 URL 安全 Base64 编码。若服务只返回套餐状态文字或没有节点，会显示具体提示；HTTP 200 本身不表示订阅有可连接节点。

## 登录方式

普通设备码登录使用自己的 Google 电视和受限输入设备客户端。先在项目中启用 YouTube Data API v3，配置 OAuth 权限请求页面。测试状态下，将登录账号加入测试用户。下载客户端 JSON 后，在设置的「YouTube 账号」行按 **Y** 扫码导入，也可将下载的 JSON 放入 SD 卡的 `/switch/OKSwitch/youtube-oauth.json`。支持 `installed` 包装及以下简化结构。

```json
{
  "client_id": "YOUR_TV_CLIENT_ID.apps.googleusercontent.com",
  "client_secret": "YOUR_TV_CLIENT_SECRET"
}
```

- **A** 启动普通设备码登录，按屏幕提示在手机上授权。普通授权请求 `youtube.readonly`，登录状态保存到 `youtube-session.json`。未配置客户端时，也可使用本机已有的 `youtube-cookie.txt` 进行网页验证。
- **+** 运行电视端实验，分别检查账号推荐和历史。手机提示连接成功后，还要看 Switch 上两项检查的结果。该通道与普通授权分开。检查成功并且服务端发放刷新令牌时，登录状态保存到 `youtube-tv-session.json`。
- **X** 退出 YouTube 账号。退出会清理本机登录文件和头像地址。本机观看历史、图片缓存及其备份可能仍在 SD 卡上。请勿分享这些文件、订阅链接、配对码或授权信息。

## 首页与节点选择

YouTube 页使用独立的深色左侧导航和三列横向封面，每屏六张卡片。第一列按左进入导航，右键回到内容；标题两行，选中后超长第二行滚动。A 打开，Y 搜索，X 切换订阅，− 设置。

已有订阅时按 A 进入节点列表，按 Y 扫码换地址，按 X 清除。第一行「自动选择」从连接测试中挑选最多 3 个节点，验证能否连到 YouTube，并对每个可用节点下载最多 128 KiB 的匿名页面样本。优先选择可校验证书的节点，样本不足时使用连通延迟。测速不代表视频 CDN 的最高速度。手动选择只做连通性检查。按 B 取消会保留原节点。

程序同时保存节点名称和序号。重启后若订阅排序变化，会查找同名节点。重名且原序号不匹配、或原名称消失时需要重新选择。旧配置仍可按序号读取。

首页优先尝试账号数据。推荐不可用时会根据登录状态显示订阅内容及最多 3 条本机最近观看记录，或给出提示。历史页优先展示账号历史，失败时保留本机记录。账号数据来自非公开接口，服务端变更可能影响读取。

列表每屏 6 张卡片。头像信息与推荐并行获取，当前封面完成且停留约 450 毫秒后才开始预取下一屏，同时最多 2 张。翻页时取消过时请求。播放开始前会暂停图片请求。只查看设置会保留列表和光标。

## 播放与续播

优先选择可用的 H.264/AAC MP4，底座模式最高 1080p，掌机模式最高 720p。实际画质取决于可用媒体地址。Googlevideo 直链采用持续下载，首批数据交给解封装器后继续向前缓存。双轨视频并行读取头部。中途遇到 HTTP 403，先按原画质上限刷新一次地址。若仍失败且有备用流，再尝试一次备用流。续播使用最后显示的画面位置，无法跳转时会提示。

本机历史保存在 `/switch/OKSwitch/youtube-history.json`。观看时每隔约 45 秒保存一次，退出时再次保存。该文件记录本机进度。

### SmartTube 参考核对

仅参考交互和协议流程，未复制其代码或素材。
- UI/设备码展示：https://github.com/yuliskov/SmartTube/blob/master/common/src/main/java/com/liskovsoft/smartyoutubetv2/common/app/presenters/YTSignInPresenter.java
- 授权接口：https://github.com/yuliskov/MediaServiceCore/blob/master/youtubeapi/src/main/java/com/liskovsoft/youtubeapi/auth/V2/AuthApi.java
- 客户端配置：https://github.com/yuliskov/MediaServiceCore/blob/master/youtubeapi/src/main/java/com/liskovsoft/youtubeapi/app/AppServiceCore.java

OKSwitch 的电视端实验仍使用用户自己配置的 OAuth 客户端。各页面能否读取以 Switch 上实际检查结果为准。
