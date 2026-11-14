# 参与开发

## 环境与检查

使用 C++17，主程序依赖 libnx / SDL2。Switch 构建与安装步骤见 [README.md](README.md)。

主机测试使用 C++ 编译器、Make、pkg-config、mbedTLS **2.x**、libxml2、Jansson、libcurl、libarchive、SDL2、SDL2_image 和 SDL2_ttf。Debian 12 可安装：

```sh
sudo apt-get update
sudo apt-get install build-essential pkg-config libmbedtls-dev libxml2-dev \
  libjansson-dev libcurl4-openssl-dev libarchive-dev libsdl2-dev \
  libsdl2-image-dev libsdl2-ttf-dev
make check
```

mbedTLS 3.x 的 API 不兼容当前实现。`make check` 不需要账号或网络；覆盖保存恢复、书架筛选与导航、图文解析分页、资源包边界、登录响应和计时协议，以及下载重启恢复、损坏章节、清理隔离、上报超时/部分计入/节流/令牌失效等回归。全书分页还覆盖字数加权百分比、跨章页码、索引失效与取消、图片计数和实际分页一致性，以及状态栏文字的视觉右对齐。

```sh
make smoke
```

`make smoke` 联网访问 `weread.qq.com` 与 `wfqqreader-1252317822.image.myqcloud.com`，检查公开封面的下载解码、拒绝未受信任图片地址、获取登录二维码标识及拒绝未登录的书架请求。默认不登录个人账号，也不提交阅读时长；网络或服务端故障会导致失败。

可选设置 `WEREAD_TEST_COOKIES=/安全路径/session.cookies make smoke`，只读验证《飞鸟·奈良时代》的序言资源包鉴权、腾讯云跳转和图片解码。该检查需要自己的有效会话及书籍访问权限，切勿把凭据复制进项目或提交。

| 命令 | 用途 |
| --- | --- |
| `make` | 本机 devkitPro 编译 Switch 应用 |
| `make docker` | 固定 SDK 镜像编译 Switch 应用 |
| `make check` | 主机离线测试 |
| `make preview` | 使用实际 SDL 阅读/下载渲染器生成 1280×720 预览（原创示例文字，不访问账号） |
| `make smoke` | 公开接口联网检查 |
| `make package` | 打包现有 `.nro`、文档及许可 |
| `make clean` | 删除 `build/` 与 `dist/` |

编译使用 `-Wall -Wextra -Werror`。主机测试和交叉编译不能代替真机验证；涉及字体、手柄、触屏、休眠和内存的修改，请明确记录真机是否验证。

`make preview` 输出 `build/preview/reader.png`（百分比）、`reader-pages.png`（全书页码）、`reader-dark.png` 和 `downloads.png`。它是主机软件渲染预览，不是真机截图；与应用共用排版、阅读头部与下载列表绘制函数。

## 代码导航

- `src/settings.cpp`：显示偏好的默认值、输入校验与保存。
- `src/main.cpp`：libnx 生命周期、界面状态、输入、异步加载和本机设置。
- `src/client.cpp`：登录、书架、章节、图片请求和时长请求。
- `src/login.cpp`、`src/protocol.cpp`、`src/reading.cpp`：响应校验、协议编码与计时。
- `src/sync.cpp`：账号独立的持久时长队列、上报节流、云端回读确认与重试。
- `src/downloads.cpp`：章节、样式、图片的校验保存、恢复及清理。
- `src/preview.cpp`：离线界面预览入口。
- `src/pagination.cpp`：全书加权百分比、跨章页码和可取消的下载书籍页数索引。
- `src/document.cpp`、`src/view.cpp`：图文解析、资源包读取、分页与 SDL 渲染。
- `src/shelf.cpp`、`src/reader.cpp`：书架操作、标题换行与文件保存恢复。
- `src/__tests__/`：与源文件一一对应的主机回归测试。

保持改动集中，优先复用现有逻辑。为行为修复补上能复现问题的测试，不写仅重复实现常量的断言。网络与文件输入必须校验；不要关闭 TLS 校验、执行章节脚本或在测试中使用真实登录凭据。

提交问题或改动时说明触发步骤、改后行为与验证结果。请勿附带 `session.cookies`、私人阅读记录或整章受版权保护的内容。

## 发布版本

推送 `v*` tag 会触发 `.github/workflows/release.yml`，依次运行离线测试、固定 SDK 镜像编译、打包和 GitHub Release 发布。联网检查需要外部服务，不作为发布门槛。

1. 更新 `switch.mk` 的 `APP_VERSION`，并同步 `src/client.cpp` 的 User-Agent 版本。
2. 提交源码和工作流，推送到 GitHub 仓库。
3. 创建与应用版本一致的 tag 并推送，例如：

```sh
git tag -a v0.6.0 -m "Switch WeRead v0.6.0"
git push origin v0.6.0
```

只有推送到 GitHub 才会触发流程，本地打 tag 不会。Tag 支持 `v0.4.0-rc.1` 等预发布格式，并自动标记为 prerelease；版本不匹配时会在编译前失败。

Release 自动生成发布说明，附带：

- `switch-weread-v版本.zip`：安装包、文档和许可证。
- `switch-weread-v版本.nro`：单独应用文件，已内置字体。
- `SHA256SUMS`：上述文件的 SHA-256 校验值。

工作流使用 GitHub 自带的 `GITHUB_TOKEN`，不需要额外配置个人 token。仓库需允许 Actions 运行并授予工作流 `contents: write`。

新 Release 先建为草稿，附件全部上传成功后再公开。重跑会复用同名 Release、替换同名附件并保留已有发布说明；已启用 immutable releases 的仓库无法替换已公开附件，应通过新版本发布修正。请勿移动已经发布的 tag。
