# Switch WeRead

Nintendo Switch 上的非官方微信读书原生客户端。使用 C++17、libnx 和 SDL2 绘制界面，直接连接微信读书，无需系统浏览器或电脑中转服务。

支持扫码登录、书架搜索与排序、图文阅读、字体与显示设置、日夜主题、本机阅读位置保存和阅读时长上报。目前为技术预览：登录、书架和正文已在真机运行，时长上报曾获服务端确认；不同书籍的排版和接口兼容性仍需持续验证。

## 安装与登录

需要能运行 homebrew 的 Nintendo Switch，以及能够访问微信读书的网络。

1. 从 GitHub 仓库的 **Releases** 页面下载 `switch-weread-v版本.zip`（本地构建为 `switch-weread.zip`），将其中的 `switch/` 文件夹复制到 SD 卡根目录。也可单独把 `switch-weread.nro` 放到 `sd:/switch/switch-weread/`。
2. 在 hbmenu 中打开 **微信读书 / Switch WeRead**。建议按住 R 启动已安装的应用以进入 hbmenu，使用完整应用内存。
3. 用手机微信扫描二维码并确认登录。需要双重认证时，按 A 输入手机收到的四位验证码。
4. 选择书籍和章节开始阅读。再次打开已读书籍时，会恢复本机保存的位置。

正文默认使用随应用内置的思源宋体，设置中可切换回 Switch 系统字体，无需额外安装。请保持系统日期和时间正确，否则 HTTPS 证书校验可能失败。

通过 DBI FTP 复制 `.nro` 时，使用“浏览 SD 卡”模式；“安装游戏”模式用于游戏安装包。

## 操作

| 页面 | 操作 |
| --- | --- |
| 登录 | X 刷新二维码；需要验证码时 A 输入 |
| 书架 | 方向键/左摇杆选择；A 打开；L/R 翻页；X 搜索书名或作者；B 清除搜索；ZL 切换排序；ZR 继续上次阅读；按下右摇杆刷新；- 账号 |
| 目录 | 方向键/左摇杆选择；A 从本章开头阅读；L/R 翻列表；B 返回；- 书架 |
| 正文 | L/R 或左右方向键翻页；A 下一页；B 目录；- 书架；ZL/ZR 调整字号；Y 切换日夜主题 |
| 触屏 | 点击书架或目录条目打开；正文左/右区域翻页，中间区域打开目录 |

点击右上角“设置”或按下左摇杆进入设置，按 B 返回。设置支持正文字体、字号、日夜主题，以及阅读页的进度、当前时间、剩余电量和按键提示开关；修改后自动保存。

所有页面均可按 + 退出。章节末尾继续翻页会加载下一章。

书架每页四列两行，支持最近阅读、书架顺序、书名排序。封面异步加载，选中书籍的完整名称显示在底部；返回书架时保留搜索和选中位置。阅读百分比仅在服务端提供时显示。

## 阅读范围与限制

- 微信读书的内嵌注释显示为正文中的编号，说明内容列在章节末尾，不作为图片下载。
- 支持 EPUB/TXT：保留标题、段落、强调、图注和常用字号、行距、缩进、对齐样式；章节图片按比例缩放并分页。
- 尚不支持 PDF、漫画、听书。复杂 CSS、表格、浮动、多栏、嵌入字体与交互内容不能完整还原网页效果。
- 正文解析不执行脚本，图片资源包仅在内存读取，不按压缩包路径写入 SD 卡。资源包限制为 32 MiB、256 个文件，单文件最多 8 MiB。
- 图片或样式失败时可重新打开章节重试；封面失败不会隐藏书名和作者。
- 使用网页客户端协议，服务端更新可能导致登录或阅读失效。可读范围由账号权限决定。

### 阅读时长

正文在前台显示时计时，每 30 秒后台上报，离开正文时提交剩余整秒。加载、切后台和休眠不计时；两分钟无操作暂停，操作后恢复。

阅读界面不显示计时或上报提示，最终累计以手机端统计为准。失败或超时的时间段不重发，也不离线补报；强制关闭或网络异常可能丢失未确认的时长。

阅读位置保存在本机。时长请求保留刚读取的云端位置，不用本机重排后的偏移覆盖它；目前不向手机同步本机阅读位置。

### 本机数据

数据位于 `sd:/switch/switch-weread/`：

| 文件 | 用途 |
| --- | --- |
| `session.cookies` | 登录凭据；不要分享或提交，包括其 `.bak` / `.tmp` 副本 |
| `progress.json` | 阅读位置、字号、主题和最近阅读记录 |
| `covers/` | 封面缓存 |

保存使用临时文件与备份替换，中断后尝试恢复。退出登录会清除本机登录凭据。反馈问题时请提供版本、操作步骤和错误提示，勿上传账号凭据或完整书籍正文。

版本 tag 推送后会自动编译并上传安装包到对应 Release，发布方法见 [贡献指南](CONTRIBUTING.md#发布版本)。

## 构建

已安装 Docker 和 Make 时：

```sh
make docker
make package
```

SDK 使用 Makefile 中固定摘要的 devkitPro 官方镜像。构建会在项目的 `build/` 和 `dist/` 写入产物：

```text
dist/switch/switch-weread/switch-weread.nro
dist/switch-weread.zip
```

也可安装 devkitPro 的 `switch-dev`、设置 `DEVKITPRO`，并安装以下 portlibs 后运行 `make`：

```sh
dkp-pacman -S --needed switch-sdl2 switch-sdl2_ttf switch-sdl2_image \
  switch-curl switch-jansson switch-libxml2 switch-libarchive switch-mbedtls
make
make package
```

`make package` 需要 `zip`；代码贡献与主机测试见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 协议来源与第三方内容

正文协议参考 [h7ml/weread](https://github.com/h7ml/weread) 和 [wereadapi](https://github.com/ylw1997/wereadapi)；时长协议参考 [weread.koplugin 的接口研究](https://github.com/finlater/weread.koplugin/blob/main/docs/weread-api-reference.md)。这些网页协议不保证长期稳定。

第三方代码、依赖与官方图标的来源及许可说明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。本项目与腾讯、微信读书及任天堂无隶属或授权关系。

项目原创代码以 [MIT](LICENSE) 许可证发布；第三方内容不适用该授权。
