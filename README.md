# PlaDesk

PlaDesk 是一个以 C++、Qt 6 和 FreeRDP 3 构建的极简跨平台远控客户端。它保留 Linux、Windows、macOS 与 Android 上的 RDP 兼容模式，目标远端包括 Windows 与提供 RDP 服务的 Ubuntu 桌面；同时提供需要双端安装的原生 Agent 模式。

`server/` 已加入面向个人自托管的 Agent 远控控制面：两端都安装 PlaDesk，通过账号和设备身份建立连接，不依赖 Windows RDP 服务。应用保留一等的 RDP 直连与已保存档案，并新增账号、当前电脑和已登记设备界面。控制面、身份/信令、X25519/HKDF 会话密钥、短期 TURN 凭据和原生媒体核心均已接入构建；Agent 仍是实验性基础设施，不应称为已完成端到端验收的远控产品。服务端构建、密码重置、一键部署和迁移见 [server/README.md](server/README.md)。

## 选择连接方式

| 连接方式 | 适用场景 | 准备工作 |
| --- | --- | --- |
| RDP 直连 | 连接已提供 RDP 服务的 Windows 或 Ubuntu 桌面 | 在客户端填写主机、端口和账号即可，无需部署 Agent 服务 |
| 自托管 Agent（实验性） | 在自己的设备间发起远程会话 | 按[部署说明](server/README.md)配置服务，两端安装客户端并登记设备 |

客户端命令为 `pladesk`，服务端命令为 `pladesk-server`。升级时保留原有的 Android 应用 ID、系统凭据标识和 Agent 协议，已保存的连接和设备身份可继续使用。

从旧版 Windows 客户端升级时，请先卸载旧程序，再手动运行一次 `PlaDesk-Setup-<版本>.exe`。旧客户端的自动更新只识别旧文件名。自托管管理员需更新服务端的下载路径规则后再发布新版安装包。

## 当前能力

- C++ 连接状态机与 FreeRDP 工作线程
- TLS/NLA 协商、首次证书确认和按“主机 + 端口”固定的证书指纹
- FreeRDP RDPGFX/RemoteFX 图形通道与旧式 GDI 帧缓冲回退
- Qt Quick Scene Graph GPU 纹理渲染；运行时使用平台默认的 OpenGL、Vulkan、Metal 或 Direct3D 后端
- Linux 会探测 Vulkan 硬件设备（排除 llvmpipe/lavapipe）；单屏单 GPU 时优先 Vulkan，多显示器或混合显卡环境默认使用 OpenGL。在多输出 NVIDIA Wayland 会话中，Qt 6.4 原生 Wayland/OpenGL 全屏可能黑屏，因此自动使用 GPU 加速的 XWayland/OpenGL 呈现，并以无边框整屏窗口替代可能卡死 Mutter 副屏舞台的原生 X11 全屏状态；其他 Wayland 环境保持原生后端。可显式设置 `QT_QPA_PLATFORM=wayland` 或 `REMOTE_FORCE_NATIVE_WAYLAND=1` 关闭这一兼容路径，`QSG_RHI_BACKEND` 仍可覆盖渲染后端。图形驱动/合成器级故障仍需真机长时间验收。
- 优先在 RDPGFX `EndFrame` 完整解码合成后提交；不支持 RDPGFX 的服务器按 Surface/AltSec 完整帧标记提交，旧服务器再回退到 dirty EndPaint 更新
- 固定相位 60 Hz 呈现节拍只消费最新待显示帧，抑制高动态场景中的半完成画面、突发上传和追帧抖动
- 键鼠事件转发，包含 `Win/Super`、`Alt+Tab` 等扫描码路径
- 普通悬停、拖动、点击、滚轮均使用同一套远端坐标映射；画面黑边不会误触远端边缘
- 断开或开始新连接会立即清除上一会话画面，避免旧桌面短暂残留及按旧分辨率映射输入
- `Ctrl+Alt+Shift` 释放键盘，点击远端画面重新捕获
- X11/XWayland 使用原生键盘抓取；原生 Wayland 使用合成器快捷键抑制协议，使聚焦远控窗口中的 `Win+D` 优先发往远端。XWayland 下合成器可能保留部分系统快捷键，始终保留“发送 Win+D”按钮作为兜底
- 连接前和会话中可选自适应、720p、900p、1080p、2K/QHD、4K/UHD，并可设置 100%–300% 界面大小；默认使用兼容放大（按比例缩小远端工作区，再由 GPU 铺满视口），不依赖服务器实现已逐步弃用的远端 DPI 属性
- 如需测试服务器原生 DPI 协商，可在启动前设置 `REMOTE_SERVER_DPI_SCALING=1`；这是实验路径，服务器可能忽略请求，因此默认不开启
- 全屏隐藏工具栏，并提供可拖动、贴边、自动淡化收起的悬浮返回按钮；退出全屏只做本地画面缩放，不会为窗口尺寸额外重建远端显示器
- 连接建立阶段可以立即取消；FreeRDP 网络等待会异步中止，不在界面线程同步等待
- 已建立会话发生可恢复网络中断时自动重连：最多 5 次，各次之间按 1/2/4/8 秒退避；界面显示次数并可随时取消
- 根据 FreeRDP 网络自动探测的真实 RTT/带宽结果显示“网络波动/正在自适应画质”，采用进入与恢复滞回避免提示闪烁；断线后显示实际重连进度
- 双向 Unicode 文本、HTML 富文本和图片剪贴板同步；不启用文件剪贴板或磁盘重定向，不记录或落盘剪贴板内容
- 使用 FreeRDP 原生 pointer cache 显示远端光标形状、热点、隐藏和默认状态
- Windows/Ubuntu 连接表单和基础参数校验
- 保存、选择和删除连接档案；IP、端口、用户名和域写入本机配置
- 密码只写入当前操作系统用户的系统凭据库，不写入配置文件，也不回填到界面
- 支持端口映射入口：主机框可输入 `公网IP:公网端口`（例如 `203.0.113.10:8888`），也可将 IP 与端口分别填入两栏
- Android 使用响应式连接页和会话工具栏；单指负责点击/拖动，双指拖动滚动，双指轻点发送右键，并提供软键盘文字、退格、回车和 Ctrl+Alt+Delete 入口

## 原生 Agent 媒体核心（实验性）

Agent 控制面只负责认证、设备和会话信令；建立已认证的 libdatachannel 会话后，媒体在
`remote.video.v1` 不可靠无序 DataChannel 上发送。当前媒体核心契约如下：

- JPEG 编码器始终可用，捕获、编码和解码均使用有界队列；发送端最多按 30 fps 采样，并以 latest-frame 语义替换过期批次，不追赶旧画面。Linux 在检测到 FFmpeg 后会运行时探测 VAAPI H.264/HEVC；探测或执行失败即回退 JPEG。Windows、Android（以及当前其他非 Linux 路径）仍使用 JPEG 回退。
- 每个帧使用固定版本/字节序的有界头和分片，单片不超过 48 KiB，单个 JPEG 编码帧不超过 16 MiB；接收端只有在片段完整、元数据一致且总字节数精确时才解码为 `QImage`。
- 应用层数据包继续使用认证会话派生的 AES-256-GCM；视频片段的重放窗口为固定 1024 包，认证失败不会推进窗口。
- Linux X11、Windows 和 macOS 保留各自的桌面抓屏路径；Ubuntu Wayland 被控端使用一个组合的 RemoteDesktop/ScreenCast Portal 会话和 PipeWire 最新帧采集。权限只会在认证后的远控请求到达时出现，设备注册或后台待机不会弹窗。
- Agent 输入协议、账号/设备界面和会话运行时已接入。Linux X11 使用 XTest、Windows 使用 SendInput；Ubuntu Wayland 的鼠标、滚轮和物理键走持久 EIS，输入法提交文本走同一授权 Portal 会话的 Unicode keysym，不会偷偷回退到 XWayland。当前 Wayland 范围仍是已登录且未锁定的用户桌面，GDM/锁屏属于后续系统级组件；完整跨平台端到端互操作仍需继续验证。

## 自托管 Agent 配置

公开仓库的 `assets/example/` 使用保留域名 `remote.example` 和测试公钥，无法连接真实服务。使用 RDP 直连可以跳过此步骤。

1. 按[服务端说明](server/README.md)部署服务。将 `assets/example/remote-server.json` 复制到 `assets/config/remote-server.json`，按需创建目录。
2. 将 `origin` 改为自己的 HTTPS 地址，将 `updateSigningPublicKey` 改为自己的 Ed25519 更新签名公钥（64 位十六进制）。
3. 经可信渠道将服务端的 CA 公共证书保存为 `assets/certs/personal-server-ca.pem`，然后重新运行 CMake 配置和构建。不要复制私钥。

Git 会忽略上述两个本地文件。构建时会将它们放入客户端安装包，分发前请核对目标服务器和证书。

## 构建

项目使用 CMake 作为构建系统，并提供两条依赖路径：

- Linux 日常开发默认使用发行版系统包，安装快，也便于使用桌面环境提供的 Vulkan、X11 和 Secret Service。
- Windows 与 macOS 使用 vcpkg manifest。`vcpkg-configuration.json` 固定 registry baseline，`vcpkg.json` 固定所需组件和 features。

不要同时向同一个 build 目录混用 system 与 vcpkg；切换 preset 会使用各自独立的目录。

### Linux：系统依赖

Ubuntu 24.04：

```bash
sudo apt install cmake ninja-build qt6-base-dev qt6-declarative-dev \
  qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-dialogs \
  qml6-module-qtquick-layouts \
  qml6-module-qtquick-templates qml6-module-qtquick-window qml6-module-qtqml \
  qml6-module-qtqml-workerscript libsecret-1-dev freerdp3-dev \
  libx11-xcb-dev libxcb1-dev libxtst-dev libvulkan-dev \
  libwayland-dev wayland-protocols qt6-base-private-dev
cmake --preset linux-system
cmake --build --preset linux-system
ctest --preset linux-system
./build-linux-system/pladesk
```

原生 Agent 模式还需要项目固定的 libdatachannel。它不覆盖系统库，使用同一套
vcpkg baseline 安装到 `.deps`，CMake 会自动发现：

```bash
./scripts/build-agent-transport-deps.sh
cmake --preset linux-system
cmake --build --preset linux-system
ctest --preset linux-system
```

缺少这项依赖时 RDP 模式仍可构建和运行，但原生 Agent 传输会明确标记为不可用。

原有的 `cmake -S . -B build -G Ninja` 仍然可用；preset 只是把团队约定的选项和目录固定下来。

Linux 的全屏、GPU 画面恢复和窗口点击测试默认在独立的无界面 Wayland 合成器中运行，
使用 Vulkan 和双屏 150%/100% 混合缩放，不会在当前桌面打开测试窗口或修改桌面设置。
需要 `gnome-shell`、`dbus-run-session`、`gdbus`、`gsettings`、`bash` 和 `timeout`；
缺少工具时这些原生呈现测试会明确标记为禁用，而非视为画面验证通过。
日志及截图保留在输出中显示的 `/tmp/remote-wayland-test.*` 目录。
隔离测试通过不能替代实际 RDP 会话验证。只有明确希望在当前桌面测试时，
才设置 `-DREMOTE_TEST_ON_USER_DESKTOP=ON`。
隔离脚本会移除测试进程继承的 Anaconda GLVND 厂商覆盖，防止它隐藏系统 NVIDIA
驱动；不会修改真实桌面环境。故障注入测试使用合成的激活和呈现事件，只验证
恢复逻辑与重试上限，不代表实际合成器回调丢失或物理输入已验证。

要让 Ubuntu 应用菜单、Dock 和任务切换器使用项目图标，可安装到当前用户目录后从桌面启动器打开：

```bash
cmake --install build-linux-system --prefix "$HOME/.local"
gtk-launch io.remote.rdp.desktop
```

安装会写入 `~/.local/share/applications/io.remote.rdp.desktop` 和对应的 hicolor SVG 图标；直接运行构建目录中的 `pladesk` 也会使用内嵌生成的同款窗口图标。

发布给其他 Ubuntu 电脑时可生成带版本号的 `.deb`，它会携带应用、桌面入口、图标和外部服务器信任配置，并声明 Qt Quick/QML 运行时依赖：

```bash
cpack --config build-linux-system/CPackConfig.cmake -G DEB
sudo apt install ./dist/pladesk-rdp_0.8.15_amd64.deb
```

### Windows：vcpkg

先安装 Visual Studio 2022 的“使用 C++ 的桌面开发”、Git、CMake 和 Ninja，然后在 PowerShell 中执行：

```powershell
git clone https://github.com/microsoft/vcpkg.git .deps/vcpkg
.\.deps\vcpkg\bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = (Resolve-Path .deps/vcpkg).Path

cmake --preset windows-vcpkg
cmake --build --preset windows-vcpkg
ctest --preset windows-vcpkg
.\build-windows-vcpkg\pladesk.exe
```

第一次会从固定 baseline 构建 Qt、FreeRDP、FFmpeg 和 QtKeychain，耗时明显长于后续增量构建。vcpkg 的默认 Windows triplet 使用动态库；生成可分发目录时还需要运行部署/打包流程，不能只复制 `pladesk.exe`。

Linux 上也可交叉编译 Windows x64（MinGW 社区 triplet）：安装 `g++-mingw-w64-x86-64-posix`，然后执行 `bash scripts/build-windows-cross.sh`。脚本固定工具搜索路径，并以项目内的 `x64-linux-dynamic-release` 构建宿主 Qt 工具；动态宿主 Qt 与动态 Windows 目标保持工具能力一致（包括 QtDeclarative 的 `qmltime`），同时避免 Debug 工具占用大量空间。可用 `REMOTE_WINDOWS_BUILD_JOBS=8` 控制并行度。下载前会通过 `cache-windows-source-mirrors.sh` 缓存四个受上游访问限制影响的源码包，镜像内容必须与固定 baseline 的 SHA512 完全一致；已有文件不匹配时拒绝覆盖。产物必须连同依赖 DLL、Qt plugins 和 QML 模块一起分发；交叉编译或 Wine 冒烟检查不能替代 Windows 真机远控验收。`cmake/vcpkg-ports` 保留了当前 FreeRDP 的 MinGW 兼容补丁，不改变固定版本。

构建完成后，`cmake -P scripts/package-windows-cross.cmake` 会按当前 CMake 版本生成单文件安装包，例如 `dist/PlaDesk-Setup-0.8.15.exe`。安装包内含客户端、主机服务、会话主机、卸载程序、运行库、Qt 插件/QML、Windows 多尺寸图标和第三方许可证；安装后会创建开始菜单及所有用户桌面的快捷方式。打包前会自动执行递归 PE 依赖闭包检查。运行时目录只是构建暂存，不再向用户分发 ZIP。脚本默认拒绝覆盖已有产物，可以用 `-DINSTALLER_OUTPUT=/absolute/path/to/PlaDesk-Setup-x.y.z.exe` 指定新输出位置。

打包后也可对 `build-windows-cross-0.5.0/package-runtime-x.y.z` 再次运行 `scripts/check-windows-runtime.py`，检查 PE 静态 DLL 依赖是否闭合（仅程序根目录、当前 DLL 目录及显式 Windows 系统库允许列表；不借用本机 PATH 中的其他库）。它不替代动态插件加载、符号兼容性或真实 Windows 运行测试。



### macOS：vcpkg

安装 Xcode Command Line Tools、Git、CMake 和 Ninja 后执行：

```bash
git clone https://github.com/microsoft/vcpkg.git .deps/vcpkg
./.deps/vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT="$PWD/.deps/vcpkg"

cmake --preset macos-vcpkg
cmake --build --preset macos-vcpkg
ctest --preset macos-vcpkg
./build-macos-vcpkg/pladesk
```

preset 不强制 `x64-osx` 或 `arm64-osx`，会使用当前主机的原生 vcpkg triplet。

### Android：Qt for Android + NDK

Android 端复用同一套 C++ FreeRDP、连接状态机、证书、档案、剪贴板和 GPU 画面组件，使用单独的响应式 Qt Quick 壳层。第一支持 ABI 为 `arm64-v8a`，最低 API 为 28。

准备以下环境：

- Android SDK、平台工具和 NDK；
- 与桌面 Qt 主版本一致的 Qt for Android `arm64-v8a`；
- 使用同一 NDK/API/ABI 交叉编译并安装到同一 prefix 的 FreeRDP 3、WinPR 3 和 QtKeychain 0.14+ CMake packages。
- 原生 Agent 模式另需以同一 NDK/ABI 构建的 libdatachannel 0.24.5；不能复用桌面产物。

Ubuntu/Debian 主机先安装 `extra-cmake-modules`，设置工具链路径，然后使用项目脚本构建固定版本的 Android FreeRDP、WinPR、编解码依赖和 QtKeychain：

```bash
export ANDROID_SDK_ROOT="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_SDK_ROOT/ndk/<已安装版本>"
export QT_HOST_PATH="$HOME/Qt/<Qt版本>/gcc_64"
export QT_ANDROID_ROOT="$HOME/Qt/<Qt版本>/android_arm64_v8a"
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64

sudo apt install extra-cmake-modules libtool-bin yasm
./scripts/build-android-deps.sh
ANDROID_NDK_HOME="$ANDROID_NDK_ROOT" \
  REMOTE_AGENT_TRIPLET=arm64-android \
  REMOTE_AGENT_TRANSPORT_ROOT="$PWD/.deps/agent-transport-android" \
  ./scripts/build-agent-transport-deps.sh
export REMOTE_ANDROID_DEPS_ROOT="$PWD/.deps/android-arm64"

cmake --preset android-arm64
cmake --build --preset android-arm64
cmake --build build-android-arm64 --target apk
```

当前公开、无需 Qt 账号即可重复安装并已验证的组合是 Qt 6.6.3、NDK
25.1.8937393、SDK Platform/Build Tools 33 和 JDK 17。Qt 6.6.3 附带的
Android Gradle Plugin 7.4.1 不应使用 JDK 21 打包。

Qt/Gradle 的原始 Debug APK 位于 Android 构建目录的 `android-build` 子目录；统一发布文件复制为 `dist/PlaDesk-Android-<版本>-arm64-debug.apk`，其名称同时写入 `pladesk-release.json`。商店发布时使用 Qt 的 `aab` 目标并配置独立的正式签名，不能把 Debug 签名包当作生产发布物。`REMOTE_ANDROID_DEPS_ROOT` 中的依赖必须是 Android 产物；不能把 Ubuntu 的 `.so` 或 CMake package 混入 Android 构建。

当前 Android 端交互约定：

- 单指轻点映射为左键点击，移动超过小阈值后才进入左键拖动；
- 双指拖动映射为滚轮，静止双指轻点映射为右键；
- 工具栏“键盘”打开系统输入法，提交文字直接发送到远端；
- 应用跟随设备横竖屏，选择“自适应屏幕”时会在方向稳定后请求新的 RDPEDISP 分辨率；分辨率与远端内容缩放可分别选择；
- Android 不尝试抓取系统级快捷键；受保护组合键通过屏幕按钮显式发送。

没有 Android 工具链时，可以在桌面构建中预览并检查移动端 QML（这不等同于真机验收）：

```bash
./build/pladesk --mobile-preview
```

本仓库不会把 SDK、NDK、签名密钥或预编译私有依赖提交到源码目录。Android 的真实验收必须在真机上覆盖触摸、中文输入法、旋转、剪贴板、前后台切换和断线重连。

升级依赖时不要只把 baseline 指向最新提交：先核对 Qt/FreeRDP port 版本和 features，再更新 `vcpkg-configuration.json`，执行 vcpkg dry-run，并跑 system/H.264 两套测试。这样依赖升级是显式变更，而不是开发机上悄悄漂移。

### 可选：H.264/VAAPI 优化构建

Ubuntu 仓库中的 FreeRDP 可能没有启用 GFX H.264。项目提供独立构建脚本，将带 FFmpeg H.264 和可选 VAAPI 解码的 FreeRDP 安装到项目 `.deps`，不会覆盖系统库。默认使用稳定的软件 H.264 解码：

```bash
sudo apt install libavcodec-dev libavutil-dev libavformat-dev \
  libswscale-dev libswresample-dev libva-dev
./scripts/build-freerdp-h264.sh
cmake --preset linux-h264
cmake --build --preset linux-h264
ctest --preset linux-h264
./build-linux-h264/pladesk
```

需要尝试 Intel/AMD VAAPI 硬件 H.264 解码时，使用 `REMOTE_FREERDP_ENABLE_VAAPI=ON ./scripts/build-freerdp-h264.sh`。VAAPI 在 FreeRDP 3.30 中仍标注为实验性；运行日志只有在服务器实际协商 H.264 时才会报告硬解启用。

可以用已保存连接做无窗口的可重复帧率基准。它复用生产连接、凭据库、证书固定和动态分辨率路径，但不创建 Qt Quick 窗口，因此测到的是协议解码与应用帧交付速率，不包含最终 GPU 合成耗时：

```bash
./build-h264/pladesk --list-profiles
QT_QPA_PLATFORM=offscreen ./build-h264/pladesk \
  --benchmark-profile <上一步显示的UUID> \
  --benchmark-width 1920 --benchmark-height 1080 \
  --benchmark-seconds 20
```

Linux 的单屏单 GPU 环境默认优先 Vulkan；多屏或混合显卡默认使用 OpenGL。多输出 NVIDIA Wayland 上会自动改由 XWayland/OpenGL 呈现，避免 Qt 6.4 原生 Wayland/OpenGL 全屏黑屏。要显式恢复原生 Wayland，可使用 `QT_QPA_PLATFORM=wayland`；若需显式选择渲染后端：

```bash
QSG_RHI_BACKEND=opengl ./build/pladesk
QSG_RHI_BACKEND=vulkan ./build/pladesk
```

RDP 兼容模式下，远端 Ubuntu 需要启用 GNOME Remote Desktop 的 RDP 服务或安装并配置 xrdp；该模式不会自动在远端安装 Agent。原生 Agent 模式则要求控制端和被控端都安装 PlaDesk，并通过前述控制面完成设备配对。

在 Linux 上，保存密码还要求桌面会话提供 Secret Service（通过 libsecret 访问）。旧版 QtKeychain 条目不会自动迁移；升级前请确认可重新输入密码，并保留原有 Agent 设备身份。若系统凭据库不可用或被锁定，应用会明确提示且不会退化为 QSettings 明文保存。系统凭据库保护的是密码的静态落盘；它不承诺隔离同一操作系统用户上下文中的其他恶意进程。

首次连接自签名或名称不匹配的服务器时，应用会要求核对 SHA-256 指纹。点击“信任并连接”后，仅将“主机/IP + 端口 + 公共证书指纹”写入普通配置；相同端点和指纹后续自动通过，指纹变化时会再次强提示。证书信任记录不包含账号或密码。

自动重连只用于会话已经建立后的网络中断，并复用 FreeRDP 的服务器重连 Cookie。首次连接失败、错误密码、账号被锁定、证书拒绝、服务器主动注销和配置错误不会自动循环；重连时不会把密码重新显示到界面。

## 原生手柄转发

Agent 模式会自动扫描控制端最多四个手柄，并通过独立的加密
`remote.gamepad.v1` DataChannel 发送状态。该通道使用无序、零重传策略，每个槽位只保留
尚未发出的最新状态，因此手柄高频输入不会阻塞键盘、鼠标或画面。断开和重连会释放远端
虚拟设备及本地震动，避免按键或摇杆卡住。Windows 控制端使用 XInput；Linux 控制端使用
evdev，并需要当前用户拥有 `/dev/input/event*` 的读取权限。

Linux 被控端通过内核 `/dev/uinput` 创建 Xbox 360 兼容虚拟手柄，需要加载 `uinput` 模块，
并给运行 PlaDesk 的用户授予 `/dev/uinput` 写权限（Ubuntu 通常通过 `input` 组完成，修改组后
需重新登录）。Windows 被控端直接使用静态链接的 ViGEmClient 创建 Xbox 360 虚拟设备，
不再依赖 VIIPER localhost 服务。Windows 安装包固定携带官方签名的 ViGEmBus 1.22.0，并仅在
系统缺少该共享驱动时安装；首次安装后可能需要重启 Windows。卸载 PlaDesk 不会删除该驱动，
以免破坏其他手柄软件。ViGEmBus 已于 2023 年停止维护，本项目通过固定官方归档和 SHA-512
校验控制供应链风险。远控工具栏会明确显示远端是否已启用原生手柄。

剪贴板支持 Unicode 文本、HTML 富文本和图片。文本与 HTML 各限制为 4 MiB；图片压缩数据限制为 32 MiB，同时限制宽高和解码后的总像素数。Windows 的 `HTML Format`、`CF_DIB` 与 Qt 的 `text/html`、PNG 由 WinPR/Qt 转换。同步仅在已连接会话中启用；断开、重连和切换目标时会清除应用持有的临时副本。Agent 模式另有独立、认证且带取消/哈希/原子落盘的显式文件传输通道；RDP 模式的文件剪贴板与磁盘重定向仍未开启。

## GPU 路径与延迟

FreeRDP 当前将解码后的 BGRA 桌面帧写入系统内存。客户端使用自动网络类型协商并优先启用 RDPGFX/RemoteFX；只有在原始 GDI `EndFrame` 完成 surface 合成后才把完整画面交给应用。不支持 RDPGFX 的服务器继续使用 Surface/AltSec 完整帧标记，最旧的无标记路径则使用有最大等待上限的脏区合并。`RemoteFrameItem` 在 Qt Quick 渲染线程中将新帧上传为 `QSGTexture`，缩放、合成与呈现由 Qt RHI 的 GPU 后端执行。固定相位 60 Hz 节拍只从 latest-frame mailbox 取最新画面，不会在界面繁忙后补发一串过期帧。连续鼠标移动同样会合并。

Vulkan 加速的是 Qt Quick 的纹理上传、缩放、合成和呈现，不等于 FreeRDP 的视频硬解码或零拷贝。Ubuntu 系统 FreeRDP 构建未带 H.264/FFmpeg/OpenH264 时，常规 `build` 仍使用 RemoteFX/渐进式编解码路径；可选 `build-h264` 则使用项目内、固定版本且启用 FFmpeg H.264 的 FreeRDP。VAAPI 硬件解码仅在显式构建开关和服务器协商 H.264 都成功时启用，失败时仍保留软件 FFmpeg 与系统 FreeRDP 两条回退路径。持久 GPU 纹理和局部脏区上传仍是后续可测量的优化方向。

## Windows 完整运行时更新

Windows 首次直接运行单文件 `PlaDesk-Setup-x.y.z.exe` 并安装主机服务。此后应用启动会通过内置 CA 检查个人服务器上的版本清单；发现新版本时，在“我的设备”页和系统托盘显示非阻塞提示。下载固定在同一 HTTPS 源，拒绝跨站重定向，并同时校验文件大小和 SHA-256。选择“安装并重启”后，应用启动同一个已校验安装包；安装包通过短生命周期的 `runas` 子进程请求 UAC、停止主机服务和旧界面、替换完整运行时、重启服务并以普通用户重新打开界面。

从 v0.7.2 起，应用内更新不再依赖当前启动目录里的旧更新助手，而是直接运行完整安装包。维护阶段会停止占用正式安装目录的服务和界面；安装失败或用户取消 UAC 时会重新打开原有已安装版本。v0.7.1 及更早版本不识别新的安装包清单，需要手动运行一次最新安装包完成迁移。

日常 `pladesk.exe` 始终使用普通用户权限，以免破坏与 Explorer、剪贴板和普通桌面应用之间的交互。只有短生命周期的维护助手需要管理员权限；真正的无人值守能力由已安装的 LocalSystem 主机服务提供。关闭主窗口会隐藏到 Windows 通知区域，托盘菜单可以重新打开、检查/安装更新或仅退出用户界面；退出界面不会停止主机服务。

构建完成后发布版本化安装包：

```bash
./scripts/publish-windows-update.sh \
  --installer dist/PlaDesk-Setup-0.8.15.exe --version 0.8.15 \
  --host <server-ip> --user <ssh-user> --notes "本次更新说明"
```

脚本通过 SSH 交互读取密码，不保存密码；服务器先安装版本化 EXE，最后原子更新清单，并用部署 CA 重新下载核对 SHA-256。新清单和文件通过公网 HTTPS 校验成功后，默认仅保留当前安装包和一个回滚安装包；迁移首版会暂时保留一个旧 ZIP，第二个安装包发布后自动删除。

## 键盘捕获限制

在 X11 上，远程会话连接并捕获键盘后，应用会使用窗口系统级 grab。Wayland 下，PlaDesk 会为当前获得键盘焦点的远控窗口申请 `keyboard-shortcuts-inhibit`，让合成器把 `Win+D` 等原本由桌面处理的组合键交给 PlaDesk；窗口失焦、隐藏或关闭时立即释放。合成器仍可保留紧急恢复组合键。`Ctrl+Alt+Shift` 可主动释放捕获，工具栏的“发送 Win+D”继续作为显式兜底。
