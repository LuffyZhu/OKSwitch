# 本机回归测试

这些测试运行在电脑上，不连接真实的账号、视频源或订阅。播放器使用 FFmpeg 生成的测试图和静音音轨，通过本机 HTTP 服务模拟限速、断线和地址失效。存档测试在独立临时目录进行。编译结果保存在 `tmp/host-tests/`。

## Windows

用 Visual Studio x64 Developer PowerShell 在项目根目录运行。已验证的环境使用 MSVC、Python 3、SDL 2.32.10、SDL_ttf 2.24.0、Jansson 2.14 和 FFmpeg 7.1.1。将各个开发包按以下结构放到 `tmp/verify-optimizations/`，也可以用 `--deps` 指向其他目录。

```text
SDL2-2.32.10/
    include/   lib/x64/
ttf-host/SDL2_ttf-2.24.0/
    include/   lib/x64/
jansson-host/
    include/   lib/Release/jansson.lib
ffmpeg-7.1.1-full_build-shared/
    include/   lib/   bin/
```

SDL 和 SDL_ttf 目录需要相应 DLL。FFmpeg 的 bin 目录应包含 ffmpeg.exe 和动态库。网络依赖目录需提供 libcurl、mbedcrypto 的 include、lib 和 bin，默认使用当前 Python 环境的 `Library`，可用 `--network` 修改。

```powershell
python tests/run_host.py --latin-font C:/Windows/Fonts/arial.ttf
python tests/run_host.py feed player
```

## 其他电脑环境

提供 C++17、pkg-config、Python 3、支持 libx264 和 AAC 的 ffmpeg，以及 SDL2、SDL2_ttf、Jansson、libcurl、mbedcrypto 和 FFmpeg 开发文件。此路径未在本次 Windows 构建中执行。

```sh
python3 tests/run_host.py
```

## 覆盖范围

| 测试 | 检查内容 |
| --- | --- |
| persistence | 版本比较、首次保存、连续损坏恢复、删除后恢复、单份登录信息、写入失败、进度与短剧排除 |
| catalog | 分类型过期、合并请求、刷新失败保留列表、取消和缓存淘汰 |
| search | 分批排序、隐藏来源、无效筛选、空闲帧复用 |
| node_selector | 候选上限、节点改序、同名节点、延迟和吞吐选择、取消 |
| http_sample | 128 KiB 采样上限、重定向和错误响应、常规请求 |
| feed | 头像与推荐并行、取消、图片缓存与翻页、清晰度恢复 |
| text | 中文字形、长提示分行、纹理复用和容量上限 |
| media_input | 限速首帧、头部和尾部索引、MKV、跳转、断线续传、无效分段 |
| player | 双轨准备、单路拒绝、中途 403、慢速续播、45 秒进度保存 |

播放器测试在 `tests/host/switch.h` 模拟手柄和应用状态，实际调用项目中的 VideoPlayer。完整套件包含约 48 秒实时播放。请勿把此目录加到 Switch 的编译路径。

## 真机验收

1. 在掌机和底座各进入一次 YouTube。确认头像、首屏 6 张封面和右下角时长，连续翻三屏并返回。只打开再关闭设置时，原列表和光标应保留。
2. 先直连，再在订阅页使用自动选择。测速时按 B 应保留原路线。确认选定节点后，可对比同一视频的点击到首帧时间、快进续播和连续播放情况。
3. 普通剧集播放超过 45 秒，退出再进入，检查续播及片头片尾设置。短剧不应写入历史。验证直播中按 A 和 + 的原有操作。
4. 在缺少中文字体的模拟器环境确认菜单、设置和搜索页文字。测试不需要改动真机固件。
5. 在根目录运行 `python devtools/verify_nro.py --package`。手动安装时仅替换 `/switch/OKSwitch.nro`，保留 `/switch/OKSwitch/` 数据目录。
