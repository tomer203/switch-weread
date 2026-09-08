# Switch WeRead

Nintendo Switch 上的非官方微信读书原生客户端。使用 C++17、libnx 和 SDL2 绘制界面，直接连接微信读书，无需系统浏览器或电脑中转服务。

支持扫码登录、书架搜索与排序、图文阅读、字体与显示设置、日夜主题、本机阅读位置保存和阅读时长上报。目前为技术预览：登录、书架和正文已在真机运行，时长上报曾获服务端确认；不同书籍的排版和接口兼容性仍需持续验证。

## 安装与登录

需要能运行 homebrew 的 Nintendo Switch，以及能够访问微信读书的网络。

1. 从 GitHub 仓库的 **Releases** 页面下载 `switch-weread-v版本.zip`（本地构建为 `switch-weread.zip`），将其中的 `switch/` 文件夹复制到 SD 卡根目录。也可单独把 `switch-weread.nro` 放到 `sd:/switch/switch-weread/`。
2. 在 hbmenu 中打开 **微信读书 / Switch WeRead**。建议按住 R 启动已安装的应用以进入 hbmenu，使用完整应用内存。
3. 用手机微信扫描二维码并确认登录。需要双重认证时，按 A 输入手机收到的四位验证码。
4. 选择书籍和章节开始阅读。再次打开已读书籍时，会恢复本机保存的位置。

登录凭据过期时会自动尝试续期，并将更新后的会话保存到 SD 卡。若会话已被服务端撤销或续期凭据也已过期，仍需重新扫码登录。

正文默认使用随应用内置的思源黑体，设置中可切换思源宋体或 Switch 系统字体，无需额外安装。标题使用思源黑体 Medium。请保持系统日期和时间正确，否则 HTTPS 证书校验可能失败。

通过 DBI FTP 复制 `.nro` 时，使用“浏览 SD 卡”模式；“安装游戏”模式用于游戏安装包。

## 操作

| 页面 | 操作 |
| --- | --- |
| 登录 | X 刷新二维码；需要验证码时 A 输入 |
| 书架 | 方向键/左摇杆选择；A 打开；L/R 翻页；X 搜索书名或作者；B 清除搜索；ZL 切换排序；ZR 继续上次阅读；按下右摇杆刷新；- 账号 |
| 目录 | 方向键/左摇杆选择；A 从本章开头阅读；L/R 翻列表；B 回书架；Y 继续阅读 |
| 正文 | L/R 或左右方向键翻页；A 下一页；B 目录；- 书架；ZL/ZR 调整字号；Y 切换日夜主题；↑ 听书/暂停；↓ 停止听书 |
| 触屏 | 点击书架或目录条目打开；正文左/右区域翻页，中间区域打开目录 |

点击右上角“设置”或按下左摇杆进入设置，按 B 返回。设置支持正文字体、字号、日夜主题，纸白、素白、浅绿、雾蓝四种日间背景，以及阅读页的进度、当前时间、剩余电量和按键提示开关；修改后自动保存。

所有页面均可按 + 退出。阅读时会在后台预加载下一章，章节末尾继续翻页即可切换。最近三个完整章节保留在内存中（正文与图片合计上限 48 MiB），往返阅读时优先复用；退出应用后清空。预加载未完成或失败时，切章仍需等待网络加载。

字号为全局设置，后续章节和缓存章节均按当前字号重新排版，重新打开应用后也会保留。标题与图注保留相对字号。

书架每页四列两行，支持最近阅读、书架顺序、书名排序。封面异步加载，选中书籍的完整名称显示在底部；返回书架时保留搜索和选中位置。阅读百分比仅在服务端提供时显示。

## 划线

阅读时按 X 进入选字：左右移动光标，L/R 快移十个字，Y 设置起点，ZL/ZR 切换金色、蓝色、粉色，A 保存，B 取消。一次选择当前页内的文字。

按下右摇杆打开“我的划线”，可查看本机划线与微信读书已有划线；A 跳到对应章节，X 重新同步云端划线，Y 删除选中的本机划线。本机新增划线暂不上传到微信读书。云端划线按原文匹配显示；原文出现多次或无法匹配时只保留列表，避免标错位置。

## 阅读范围与限制

- 微信读书的内嵌注释显示为正文中的编号，说明内容列在章节末尾，不作为图片下载。
- 支持 EPUB/TXT：保留标题、段落、强调、图注和常用字号、行距、缩进、对齐样式；章节图片按比例缩放并分页。
- 尚不支持 PDF、漫画及微信读书官方听书流。复杂 CSS、表格、浮动、多栏、嵌入字体与交互内容不能完整还原网页效果。
- 正文解析不执行脚本，图片资源包仅在内存读取，不按压缩包路径写入 SD 卡。资源包限制为 32 MiB、256 个文件，单文件最多 8 MiB。
- 图片或样式失败时可重新打开章节重试；封面失败不会隐藏书名和作者。
- 使用网页客户端协议，服务端更新可能导致登录或阅读失效。可读范围由账号权限决定。

### 阅读时长

正文在前台显示时计时，每 30 秒后台上报，离开正文时提交剩余整秒。加载、切后台和休眠不计时；两分钟无操作暂停，操作后恢复。

阅读界面不显示计时或上报提示，最终累计以手机端统计为准。失败或超时的时间段不重发，也不离线补报；强制关闭或网络异常可能丢失未确认的时长。

阅读位置保存在本机。时长请求保留刚读取的云端位置，不用本机重排后的偏移覆盖它；目前不向手机同步本机阅读位置。

### MiniMax AI 听书与自动翻页

将安装包中的 `credentials.example.json` 复制到 `sd:/switch/switch-weread/credentials.json`，填写自己的 MiniMax `api_key`。默认使用 `https://api.minimax.cn/v1`、`speech-2.8-turbo` 模型和 `audiobook_male_1` 音色，也可修改配置中的 `base_url`、`model`、`voice_id`。此配置使用 MiniMax 原生 `/t2a_v2` 接口，不是 OpenAI `/audio/speech` 接口。密钥只保存在本机，请勿提交或分享。

正文按 ↑ 开始或暂停 AI 朗读，↓ 停止；也可从设置启动。朗读会将当前页文字发送到配置的语音服务，可能产生费用；它是 AI 合成语音，不是微信读书的主播录音。每页合成完成后原生播放，结束后自动翻到下一页并继续，支持跨章节。当前页播放时会预合成下一页，减少翻页等待；跨章节或网络较慢时仍可能等待合成。字幕时间戳驱动当前朗读句子的高亮，屏幕自动折行不会额外插入停顿；手动翻页会取消旧页语音。切后台或休眠后暂停，回来按 ↑ 继续。听书时按 ZL/ZR 减慢或加快语速，也可在设置中调整 0.5–2 倍语速。倍速在本机处理，当前句不会被打断，新速度从下一条尚未排入播放的句子生效，不重新请求合成；无字幕时按短音频片段切换。新的速度自动保存。

设置中的“自动翻页间隔”支持关闭或 5–120 秒。手动操作会重新计时；目录、设置、加载和后台期间暂停，返回正文后重新计时。听书开启时由语音播放完成驱动翻页，间隔计时暂停。听书不计入微信读书阅读时长，也不同步官方听书进度。

接口参数见 [MiniMax 同步语音合成文档](https://platform.minimaxi.com/docs/api-reference/speech-t2a-http)。

设置中的“听书结束”可选择手动停止、15/30/45/60/90/120 分钟后停止，或听完当前章节。分钟数从本次启动听书或修改定时设置起计算，暂停和切后台也计入；听完本章会留在本章末页，不自动开始下一章。

#### 其他语音 provider

`credentials.json` 的 `provider` 支持 `auto`（默认）、`minimax`、`openai`。自动模式按 Base URL 的主机名识别 MiniMax，其他地址使用 OpenAI 兼容的 `/audio/speech`。通过代理调用 MiniMax 时请显式设置 `minimax`。切换服务时同步填写该服务的 `model`、`voice_id` 和 `api_key`，不能沿用另一家服务的模型和密钥。

OpenAI 兼容配置示例：

```json
{
  "provider": "openai",
  "base_url": "https://api.openai.com/v1",
  "api_key": "",
  "model": "tts-1",
  "voice_id": "alloy"
}
```

参考 [OpenAI 语音接口](https://developers.openai.com/api/reference/resources/audio/subresources/speech/methods/create)。兼容接口优先请求 24 kHz、16 位、单声道 PCM；服务明确拒绝 PCM 格式时，在同一地址尝试一次 WAV 并在本机转换。401/403、限流、网络超时或不支持语音接口时直接显示错误，不更换服务商或重复发送失败请求。MiniMax 字幕缺失、无效或下载失败时继续播放音频，关闭同步高亮；没有时间戳时不会推测文字位置。

### AI 功能可行性

MiniMax 提供 [OpenAI 兼容的聊天接口](https://platform.minimaxi.com/docs/api-reference/text-openai-api)，可以继续接入选中文字解释、术语背景和当前章节摘要。首选手动触发，只发送用户选择的内容，并将 AI 回答与原文区分；无需先上传整个书架或建立向量数据库。这些文本 AI 功能尚未实现，当前版本只接入语音合成。

### 本机数据

数据位于 `sd:/switch/switch-weread/`：

| 文件 | 用途 |
| --- | --- |
| `session.cookies` | 登录凭据；不要分享或提交，包括其 `.bak` / `.tmp` 副本 |
| `progress.json` | 阅读位置、显示设置、自动翻页间隔、语速、最近阅读记录与本机划线 |
| `credentials.json` | MiniMax 语音配置与 API key；不要分享或提交 |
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
