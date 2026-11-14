# 第三方内容

## 源码

- `vendor/qrcodegen.c`、`vendor/qrcodegen.h`：Nayuki QR Code generator，MIT。完整版权与许可保留在文件头，发布包中另带 `licenses/qrcodegen-MIT.txt`。
- 网页正文协议参考 h7ml/weread 的实现，MIT；完整许可位于 `vendor/weread-reference-LICENSE`，发布包带同名副本。

协议研究来源见 README。书籍内容与用户账号数据不属于本项目源码，也不随发布包分发。

## 正文字体

`romfs/SourceHanSerifCN-Regular.otf` 是 Adobe [思源宋体](https://github.com/adobe-fonts/source-han-serif)的简体中文 Regular 字体（2.003），原样分发，适用 SIL Open Font License 1.1。完整许可保留于 `vendor/source-han-serif-LICENSE`，发布包中带同名副本。

`romfs/SourceHanSansCN-Regular.otf` 与 `romfs/SourceHanSansCN-Medium.otf` 是 Adobe [思源黑体](https://github.com/adobe-fonts/source-han-sans)的简体中文字体，原样分发，适用 SIL Open Font License 1.1。完整许可保留于 `vendor/source-han-sans-LICENSE`，发布包中带同名副本。Regular 用于界面与正文，Medium 用于标题，避免模拟加粗。

`romfs/LXGWWenKaiLite-Regular.ttf` 是 [霞鹜文楷 Lite](https://github.com/lxgw/LxgwWenKai-Lite)，用于原书指定的楷体，原样分发，SIL Open Font License 1.1。完整许可见 `vendor/lxgw-wenkai-lite-LICENSE`；字体 SHA-256 为 `f799a538a3355877e597a0ae04050e897932c9ae7689eb9227c2953c5dd549ea`，发布包随附许可。

## 应用图标

`assets/icon.png` 来自微信读书官网公开的 [Apple Touch Icon](https://rescdn.qqmail.com/node/wr/wrpage/style/images/independent/appleTouchIcon/apple-touch-icon-152x152.png)，`assets/icon.jpg` 是为 NRO 打包转换的 256×256 JPEG。

图标和相关商标归原权利方所有，不适用本项目源码许可证；引用该资源不表示获得商标授权。重新分发或更换图标时，请独立确认相应使用权利。

## 构建依赖

应用链接 devkitPro 提供的 libnx、SDL2、SDL2_ttf、SDL2_image、libcurl、Jansson、libxml2、libarchive、mbedTLS 及其传递依赖。它们分别适用各自的许可证，不因本项目源码许可证而改变。

发布包的 `licenses/devkitpro/` 收录实际构建 SDK 安装的许可文件；可结合 SDK 的 `dkp-pacman -Q` 查询包版本。SDK 镜像摘要见 Makefile。

## Sonic

语音本机变速使用 [Sonic](https://github.com/waywardgeek/sonic)，固定版本 `b93885dcb70aae50c6f76b0fe4e0868f029a077e`。Copyright 2010 Bill Cox，Apache-2.0；源码为 `vendor/sonic.c` 和 `vendor/sonic.h`，许可见 `vendor/sonic-LICENSE`，安装包内随附。
