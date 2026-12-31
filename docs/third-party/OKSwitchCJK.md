# OKSwitch CJK

应用在系统中文字体缺失或无法提供常用汉字时加载 `romfs/fonts/OKSwitchCJK.ttf`。

本字体由 [Google Fonts 发布的 Noto Sans SC](https://github.com/google/fonts/tree/main/ofl/notosanssc) 裁剪而成。修改版命名为 OKSwitch CJK，固定字重为 400。版权声明与 [SIL Open Font License 1.1](https://github.com/google/fonts/blob/main/ofl/notosanssc/OFL.txt) 随字体一同放在 [romfs/fonts/OFL.txt](../../romfs/fonts/OFL.txt)。

## 重新生成

使用 Python 和 fontTools 4.60.1。从上游目录取得原始可变字体及许可证。脚本会检查这两个输入文件的 SHA-256，避免无意中更换字体版本。

```sh
python devtools/build_fallback_font.py "NotoSansSC[wght].ttf" OFL.txt
python devtools/build_fallback_font.py --verify
```

脚本提取界面文字，加入 GB2312 汉字、部分繁体和日文字符等，并保留上游版权和许可信息。4 个站点标识使用[独立图片](NotoEmoji.md)。新增界面文案后运行验证命令，若有缺字再重新生成。构建现有 NRO 无需安装 fontTools。

原始字体的 Git blob 为 `fb0637bafbcd804fe32152370a1225990745b4bc`，许可证的 Git blob 为 `1c9f43281b8f216c5461fe9ac729afbade7724e4`。
