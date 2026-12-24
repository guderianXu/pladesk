# Agent 原生被控端升级方案

## 目标

Agent 模式需要提供三项当前实现不具备的系统能力：

1. 远程会话分辨率独立于被控电脑的物理显示器；
2. 用户桌面锁定、切换或重新登录后，被控端仍能恢复服务并给出准确状态；
3. Windows 画面尽量留在 GPU，媒体使用面向实时视频的传输，而不是把完整帧拆到
   SCTP DataChannel。

编码分辨率缩放不等于虚拟桌面分辨率。产品和协议必须分别表达
`physical-mirror`、`virtual-display` 和 `stream-scale`，不得把三者混为一个选项。

## Windows 组件边界

### PlaDesk Host Service

- 以 Windows 服务运行，负责开机启动、WTS 会话变化、更新协调和 Session Host 生命周期。
- 不直接在 Session 0 抓屏或调用普通 `SendInput`。
- 为当前活动的交互会话启动一个 Session Host，并在用户注销、快速用户切换和恢复后重建。
- 服务与 Session Host 仅通过具有严格 ACL、版本和对端身份校验的本机命名管道通信。
- 不接收来自网络的裸输入；网络会话仍必须先通过现有账户、设备身份和端到端握手。

### PlaDesk Session Host

- 在目标用户的交互会话中运行，拥有该会话的 D3D11 捕获、编码和普通桌面输入权限。
- 输出明确状态：`interactive`、`locked`、`secure-desktop`、`disconnected`。
- 桌面切换或 DXGI access lost 时重建捕获对象，不重复发送缓存黑帧。
- 普通桌面继续使用会话内输入注入；安全桌面输入必须走单独的受信任服务能力，不能把
  `SendInput` 失败伪装成成功。

### Indirect Display Driver

- 使用 Windows IDD/UMDF 体系创建虚拟显示器，并声明受支持的分辨率、刷新率和 DPI 模式。
- `virtual-display` 会话连接时启用虚拟显示器，断开后按策略保留或移除；不得修改所有
  物理显示器的模式。
- 控制端请求的逻辑尺寸作用于虚拟显示器；`stream-scale` 只控制码流尺寸和带宽。
- 驱动必须经过适合目标 Windows 环境的签名和安装流程。开发期测试签名不能作为普通
  用户发布方案。

应用侧现已定义 `RMVD` v1 固定宽度协议，并通过唯一设备接口 GUID 使用
SetupAPI + 有界 IOCTL 查询/切换能力。所有宽高、刷新率、DPI、数量和协议版本均在
使用前校验；没有实际签名设备响应时能力保持关闭。该契约不等于驱动本体，也不会让
PlaDesk 在驱动缺失时显示虚拟屏选项。驱动交付还必须补齐 IddCx swap-chain 处理、
虚拟输出与 DXGI 捕获目标的稳定绑定、WDK 构建和 Microsoft 接受的签名。

## 协议边界

在现有认证完成后增加版本化能力协商：

```text
HostCapabilities {
  displayModes: [physical-mirror, virtual-display]
  resolutions: [{width, height, refreshHz, dpiScale}]
  codecs: [h264, hevc]
  maxFps
  secureDesktopCapability
}

SessionConfigure {
  displayMode
  physicalOutputId?       // physical-mirror only
  width
  height
  dpiScale
  maxFps
  preferredCodecs
}

SessionState {
  desktopState
  actualWidth
  actualHeight
  actualDpiScale
  activeCodec
  captureBackend
}
```

控制端只有收到 `SessionState` 确认后才显示“已应用”。不支持 IDD 的主机必须明确返回
`virtual-display-unavailable`，不能静默退化成拉伸物理屏幕。

## 低延迟媒体路径

当前路径：

```text
DXGI texture -> staging map -> QImage -> swscale -> hardware encoder
             -> fragmented SCTP DataChannel
             -> software decode -> QImage -> new QSG texture
```

目标路径：

```text
D3D11 texture -> hardware encoder surface -> H.264/HEVC RTP
              -> hardware decoder texture -> persistent GPU presentation texture
```

实施要求：

- 重新构建 libdatachannel，启用 media/SRTP；当前 Windows 包明确是
  `RTC_ENABLE_MEDIA=0`。
- H.264 RTP 支持 NACK、PLI/FIR、周期 IDR、时间戳连续性和会话重建。
- 输入继续走独立控制通道，不能被视频拥塞阻塞。
- 编码队列、网络发送和解码展示各只保留有界的最新工作，统计 capture/encode/queue/
  decode/present 延迟。
- 优先实现 D3D11 -> Media Foundation/NVENC/QSV/AMF 的纹理输入；不再用 RGBA `QImage`
  作为 Windows 生产编码入口。
- 控制端使用硬件解码并复用 GPU 纹理；软件解码只作为明确标注的兼容回退。

## 锁屏和安全桌面

- 当前候选实现让账户会话 Host 在锁屏期间继续维持认证媒体连接，并由独立的最小化
  LocalSystem Winlogon 助手采集登录界面。最新 BGRA 画面通过一次性命名、仅授权 SYSTEM
  与当前 WTS 用户的共享内存传给账户会话 Host，避免让网络栈进入高权限进程。
- 登录界面的键盘、Unicode 文本、鼠标与滚轮输入通过有界环形队列反向传递；助手会再次
  核验自身位于 `Winlogon` 桌面。解锁后服务销毁该桥并恢复普通会话 DXGI/输入路径。
- 服务会枚举 WTS 会话并在事件指向的活动会话、活动 RDP 会话和控制台会话之间重建 Host。
- Ctrl+Alt+Delete、安全注意序列和一般 UAC 同意界面仍不在本阶段的能力声明内。
- 不在服务器保存 Windows 登录密码，不以自动输入明文密码绕过锁屏。
- 该能力在物理 Windows 的锁定、解锁、RDP 切换、重启和升级测试完成前仍是候选实现，
  不能仅凭交叉编译结果作为发布声明。

## 分阶段验收

### A. 实时媒体

- P2P/局域网 1080p60 场景下没有持续排队；控制端显示真实 RTP 丢包、RTT、抖动和
  capture-to-present 延迟。
- 丢包时能通过 PLI/IDR 恢复，不产生永久黑屏或长时间花屏。
- Windows 编码和解码路径均能证明使用 GPU surface；回退路径在 UI 中可见。

### B. 服务与会话恢复

- 开机后无需用户手动启动 GUI，被控端设备状态可达。
- 锁定、解锁、快速用户切换、注销和重新登录后状态准确且能自动恢复。
- 更新时服务和 Session Host 均由更新器协调停止、替换和重启。

### C. 虚拟显示器

- 720p、1080p、2K、4K 请求改变虚拟桌面的实际逻辑尺寸，不改变物理显示器模式。
- 鼠标坐标、DPI、全屏/窗口切换与多显示器拓扑一致。
- 驱动缺失、签名失败或模式不支持时给出可操作错误，不静默回退。
