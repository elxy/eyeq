<div align="center">

<img src="../scripts/eyeq.png" width="96" alt="EyeQ logo" />

# EyeQ

**面向HDR10、Dolby Vision、HDR Vivid及无损/近无损主观画质评估的多视频对比工具。**

[![Release](https://img.shields.io/github/v/release/elxy/eyeq?include_prereleases)](https://github.com/elxy/eyeq/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/elxy/eyeq/ci.yml?label=CI)](https://github.com/elxy/eyeq/actions/workflows/ci.yml)
[![License: LGPL v2.1+](https://img.shields.io/badge/License-LGPL%20v2.1%2B-blue.svg)](../LICENSE)
[![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey)](#平台支持)

[English](../README.md) · [HDR显示与亮度映射](./HDR_DISPLAY_zh.md) · [源码编译](./INSTALL_zh.md) · [更新日志](../CHANGELOG.md) · [参与贡献](../CONTRIBUTING.md)

</div>

---

EyeQ基于**FFmpeg**、**libplacebo (Vulkan)**与**SDL3**构建，面向视频编解码工程师、画质算法研究员与调色师，提供精确色彩管理下的A/B与多路视频主观对比——不做隐式位深抖动，不做画质后处理，不擅自做黑盒色调映射。

## 快速上手

```sh
# 对比2个视频，默认直接进入左右滑动模式（Slide）
eyeq encode_a.mp4 encode_b.mp4

# 对比3–10个视频，默认进入单窗瞬切模式（Fill，按0–9切换）
eyeq encode_0.mp4 encode_1.mp4 encode_2.mp4

# 带参考源的HDR主观画质评估（按住R键瞬切参考源，映射到1000 nits）
eyeq --ref source.mkv --target-display-nits 1000 encode_a.mp4 encode_b.mp4
```

## 对比模式

EyeQ提供三种同步对比模式，均共享滚轮缩放、中键平移、逐帧步进、单视频帧对齐与统一色彩管理：

| 模式 | 画面布局 | 操作方式 | 适用场景 |
|---|---|---|---|
| **Slide**（2个视频默认） | 单窗口竖线分屏 | 左右移动鼠标拖动分割线对比视频A/B；按住`T`交换左右 | 精细比对两路编码的局部纹理与边缘差异 |
| **Fill**（1个或3+视频默认） | 单窗口全画面 | 按`0`–`9`在最多10个视频之间无闪烁瞬切 | 盲测/多路编码切换，避免视线移动干扰 |
| **Grid**（`--display-mode grid`） | 多宫格同步排布（`--grid-size WxH`） | 同时同屏查看2–10个视频或图片目录 | 快速横向巡检多档码率、参数或图片文件夹 |

```text
         Slide (--display-mode slide)                Fill (--display-mode fill)              Grid (--display-mode grid)
      ┌──────────────┬──────────────┐            ┌────────────────────────────┐          ┌──────────────┬──────────────┐
      │              │              │            │                            │          │   Video 0    │   Video 1    │
      │   Video A    ┃   Video B    │            │      Video N (0–9)         │          ├──────────────┼──────────────┤
      │          ◄── ┃ ──►          │            │       同位置瞬时切换       │          │   Video 2    │   Video 3    │
      └──────────────┴──────────────┘            └────────────────────────────┘          └──────────────┴──────────────┘
```

### 保真度与专业检视能力

除基础对比外，EyeQ针对无损/近无损画质评估提供了专门的检视手段：

- **参考视频瞬切（`--ref` + 按住`R`）**：随时按住`R`查看原始参考视频，松手即恢复；保持当前缩放、平移与Slide分割线位置不变。
- **参考源定时闪烁（`--flicker <secs>`）**：播放时按固定间隔在待测视频与参考视频间交替显示，更容易察觉细微色带、振铃或时域闪烁。
- **像素差异放大（`--amplify <ratio>`）**：按倍率放大（`> 1`）或缩小（`< 1`）与`--ref`的像素残差，让肉眼难以分辨的近无损失真一目了然。
- **单视频帧偏移对齐（`N + A/D/方向键`、`F5`）**：按住数字键`N`单独对第N路视频逐帧步进或seek，实时对齐不同步的编码流；帧偏移在全局seek后持续保留。
- **源帧与渲染帧双轨导出（`Ctrl + S` / `Ctrl + E`）**：既可保存滤镜后的原始解码帧（`PNG`），也可保存经过EyeQ亮度映射后的GPU渲染结果（`DPX`）。
- **DeckLink参考监视器输出**：通过Blackmagic Design设备将同一份色彩管理后的画面同步输出到SDI/HDMI专业监视器（`v210`/`r210`，支持SDR BT.709与HDR PQ BT.2020）。

## 与`video-compare`的对比

| 能力 | EyeQ | [video-compare](https://github.com/pixop/video-compare) |
|---|---|---|
| 渲染后端 | libplacebo (Vulkan) | SDL2软件/GPU |
| 高位深与HDR10 | 原生10/12/16-bit PQ与HLG | 有限/偏SDR场景 |
| Dolby Vision (Profile 5/8) 与HDR Vivid | 内置GPU重塑与动态曲线映射 | 不支持 |
| 显式亮度目标与色调映射 | `--target-display-nits`、`clip`/`clip-rgb`/`spline`/`system` | 不支持 |
| 同屏对比路数 | 1–10个视频 | 2个视频 |
| 显示模式 | Slide（滑动）、Fill（0–9切换）、Grid（网格） | 分屏、堆叠、差分 |
| 参考源评估工作流 | `--ref`按住`R`瞬切、`--flicker`、`--amplify` | 差分模式 |
| 单视频帧偏移对齐 | 运行期实时单路对齐（`N + A/D/方向键`） | 启动时时间偏移 |
| 专业监视器接入 | Blackmagic DeckLink SDI/HDMI（可选） | 不支持 |

## 平台支持

| 平台 | 预编译分发 | 硬件解码 | 桌面HDR输出 | DeckLink监看 |
|---|---|---|---|---|
| **macOS (Apple Silicon, arm64)** | Homebrew与`.tar.gz` | VideoToolbox | 原生EDR/参考模式 | 支持（需源码编译） |
| **macOS (Intel, x86_64)** | 需源码编译 | VideoToolbox | 原生EDR | 暂不支持 |
| **Linux (x86_64)** | Homebrew、AppImage与`.tar.gz` | VAAPI、CUDA | 取决于Vulkan与合成器 | 暂不支持 |
| **Windows (x86_64)** | `.zip` (MSYS2 UCRT64) | D3D12VA、D3D11VA、DXVA2、CUDA | 取决于Vulkan与系统HDR | 暂不支持 |

## 安装

macOS和Linux下推荐通过Homebrew安装；Windows下可直接下载Releases中的预编译`.zip`或通过MSYS2从源码编译。源码编译与DeckLink支持详见[INSTALL_zh.md](./INSTALL_zh.md)。

### Homebrew (macOS / Linux)

```sh
brew tap elxy/eyeq
brew install eyeq
```

> **提示：** macOS下Homebrew安装脚本会在安装时自动重链接并完成ad-hoc签名。如果升级后仍被系统拦截，可手动执行`codesign --force --deep --sign - "$(brew --prefix)/bin/eyeq"`。

### 预编译二进制

macOS、Linux和Windows的预编译包可从[Releases](https://github.com/elxy/eyeq/releases)页面下载，解压即可使用。

macOS下首次运行前需要先移除隔离属性：

```sh
xattr -cr <解压目录>
```

## 使用说明

### 显示模式与主视频

```sh
# 切换对比（Fill模式；按0–9切换最多10个视频）
eyeq --display-mode fill <test_0> <test_1>

# 左右滑动对比（Slide模式；传入2个视频时默认启用）
eyeq --display-mode slide <test_a> <test_b>

# 网格模式同时对比多个视频（Grid模式）
eyeq --display-mode grid <test_0> <test_1> <test_2> <test_3>

# 对比保真度（按住R键切换显示参考视频，松手恢复）
eyeq --display-mode slide --ref <ref> <test_a> <test_b>

# 指定主视频（其他视频的分辨率、色彩空间等均对齐主视频）
eyeq --display-mode slide --ref <ref> <test_a> --main <test_b>
```

### 对比多个文件夹的图片序列

```sh
eyeq --display-mode grid '<test_0>/*.jpg' '<test_1>/*.png' '<test_2>/*.jpg'
```

图片序列由FFmpeg的[image2 demuxer](https://ffmpeg.org/ffmpeg-formats.html#image2-1)处理，在`fill`、`slide`、`grid`模式下均适用：
- `'dir/*.jpg'` — glob模式，匹配目录下所有`.jpg`文件（按文件名排序）。**必须加引号**，否则会被shell展开成多个独立视频参数。
- `dir/%04d.jpg` — 序号模式，匹配`0000.jpg`、`0001.jpg`、`0002.jpg`……

不支持直接传入裸目录路径（如`./images/`）。

> **注意：** EyeQ会探测所链接的FFmpeg实际支持哪种`pattern_type`并自动选择。旧语法`dir/%*.jpg`（属于FFmpeg 8.x已移除的`pattern_type=glob_sequence`）仍可接受，会被自动改写为普通glob并给出警告。若FFmpeg编译时未启用glob支持（`HAVE_GLOB`），EyeQ会明确报告该原因，此时请改用序号模式。

### 滤镜

```sh
# 为所有视频指定默认FFmpeg滤镜（例如补全缺失的色彩空间标签）
eyeq <test_0> <test_1> --filter setparams=color_trc=bt709:color_primaries=bt709

# 用'@'分隔符为单个视频附加独立滤镜（未附加滤镜的视频沿用--filter）
eyeq <test_0>@"setparams=color_trc=bt709" <test_1>@"format=rgb48le"

# 当文件名本身包含'@'时，通过--filter-sep更换分隔符
eyeq --filter-sep '#' user@host.mp4#"filter1" test.mp4#"filter2"
```

### 硬件解码

```sh
# 自动选择可用的硬件解码器（默认）
eyeq --hardware-decoder auto <test_0> <test_1>

# 显式指定macOS VideoToolbox或Linux VAAPI
eyeq --hardware-decoder videotoolbox <test_0> <test_1>
eyeq --hardware-decoder vaapi <test_0> <test_1>
```

支持的硬件解码器：`auto`（默认）、`none`、`videotoolbox`（macOS）、`vaapi`（Linux）、`cuda`（NVIDIA）、`d3d12va`（Windows）、`d3d11va`（Windows）、`dxva2`（Windows）。

### HDR显示与亮度映射

```sh
# 默认：EyeQ不做亮度映射，交给系统，HDR10效果与QuickTime一致
eyeq <test_0> <test_1>

# 主观质量评估：映射到1000 nits。macOS下配合参考预设"HDR Video (P3-ST 2084)"，按绝对亮度显示
eyeq --target-display-nits 1000 <test_0> <test_1>

# 超出目标的部分直接截断，不压缩高光（模拟参考监视器）
eyeq --target-display-nits 1000 --tone-mapping clip <test_0> <test_1>

# 在SDR显示器上，由EyeQ把HDR映射到SDR
eyeq --target-display-nits sdr <test_0> <test_1>

# SDR视频与HDR视频对比，主视频（默认第一个）为SDR时必须指定映射目标
eyeq --target-display-nits sdr <sdr_video> <hdr_video>

# 缺少色彩标签和母版峰值的HDR图片（如DPX、JPEG XL）
eyeq --filter setparams=color_primaries=bt2020:color_trc=smpte2084 --default-mastering-nits 1000 <a.dpx> <b.jxl>

# HDR Vivid：按Vivid曲线映射到目标显示亮度
eyeq --hdrvivid-render --target-display-nits 1000 <test_0> <test_1>
```

需要映射而没有指定映射目标时，EyeQ会直接报错并提示应该加什么参数。映射规则、macOS参考模式与非参考模式、动态元数据和多视频对比的详细说明，见[HDR显示与亮度映射说明](./HDR_DISPLAY_zh.md)。

### DeckLink监视器监看

需要启用`-DEYEQ_ENABLE_DECKLINK=ON`从源码编译（当前支持macOS Apple Silicon，详见[INSTALL_zh.md](./INSTALL_zh.md#decklink支持)）：

```sh
# 只读查看当前DeckLink设备、接口与原生支持模式
eyeq --monitor-status

# 输出到1000 nits PQ参考监视器
eyeq --monitor-device auto --target-display-nits 1000 <test_0> <test_1>
```

## 快捷键与鼠标操作

### 切换与对比

| 按键/操作 | 功能 |
|---|---|
| `0`–`9` | 切换对应视频，序号从0开始（松手时触发） |
| `R`（按住） | 切换显示参考视频（松手恢复） |
| `T`（按住） | 在Slide模式下交换左右视频（松手恢复） |
| 移动鼠标（Slide） | 拖动左右对比分割线 |

### 播放与逐帧控制

| 按键 | 功能 |
|---|---|
| `Space` | 暂停/播放 |
| `A` / `D` | 回退1帧 / 前进1帧 |
| `←` / `→` | 回退1秒 / 前进1秒 |
| `↑` / `↓` | 回退5秒 / 前进5秒 |
| `[`（`Page Up`）/ `]`（`Page Down`） | 回退1分钟 / 前进1分钟 |
| `Shift + [`（`Home`）/ `Shift + ]`（`End`） | 回退10000秒 / 前进10000秒 |
| `Shift + S` | seek到鼠标所处位置的相对时间 |

### 单视频帧偏移对齐

按住数字键`N`作为修饰键，再按操作键（可同时按住多个数字键对多路视频操作；帧偏移在全局seek后保持不变）：

| 按键 | 功能 |
|---|---|
| `N + A` / `N + D` | 视频`N`回退/前进1帧 |
| `N + ←` / `N + →` | 视频`N`回退/前进1秒 |
| `N + ↑` / `N + ↓` | 视频`N`回退/前进5秒 |
| `N + [`（`Page Up`）/ `N + ]`（`Page Down`） | 视频`N`回退/前进1分钟 |
| `N + F5` | 重置视频`N`偏移（恢复与主视频帧对齐） |
| `F5` | 重置所有视频偏移（全部恢复与主视频帧对齐） |

### 视图、窗口与帧导出

| 按键/操作 | 功能 |
|---|---|
| 鼠标滚轮 | 缩放视频（以鼠标位置为中心） |
| 按住鼠标中键拖动 | 平移视频 |
| `Z` | 恢复默认缩放和位置（贴紧窗口） |
| `I` | 显示或隐藏OSD |
| `H` / `?` | 显示或隐藏窗口内快捷键帮助 |
| `F` | 切换全屏 |
| `X` | 强制刷新（窗口缩放后偶发黑屏时多按几次可恢复） |
| `Ctrl + S` | 保存视频当前源帧为`<帧序号>.<视频ID>.<文件名>.png` |
| `Ctrl + E` | 保存渲染后的帧（EyeQ映射后、交给系统前的画面）为`render_<帧序号>.<视频ID>.<文件名>.dpx` |
| `Esc` | 关闭帮助 / 退出全屏 / 退出程序 |
| `Q` | 退出 |

## 启动参数

### 对比与显示

| 参数 | 说明 |
|---|---|
| `<videos>` | 指定1–10个对比视频、图片序列或URL（Homebrew的FFmpeg默认支持网络协议） |
| `--ref` | 指定参考视频（未指定`--main`时默认成为主视频） |
| `--main` | 指定主视频；其他视频的分辨率对齐主视频，未指定`--target-display-nits`时输出色彩空间也随主视频 |
| `--display-mode {fill,slide,grid}` | 显示模式；未指定时2个视频默认`slide`，其他情况默认`fill` |
| `--flicker <secs>` | 播放时按指定秒数间隔交替显示参考视频与对比视频 |
| `--amplify <ratio>` | 缩放与参考视频的像素差别（`> 1`放大，`< 1`缩小） |
| `--window-size <WxH>` | 指定窗口大小，如`1920x1080`（与`--full-screen`互斥） |
| `--full-screen` | 启动后进入无边框全屏（使用桌面分辨率，与`--window-size`互斥） |
| `--grid-size <WxH>` | 指定`grid`模式的网格行列数，如`2x2`（默认自适应） |
| `--high-dpi {auto,yes,no}` | High-DPI模式（默认`auto`） |

### 滤镜与方向

| 参数 | 说明 |
|---|---|
| `--filter <filter>` | 未单独指定滤镜的视频所用的默认[FFmpeg滤镜](https://ffmpeg.org/ffmpeg-filters.html) |
| `--filter-sep <sep>` | 单视频滤镜路径分隔符（默认`@`） |
| `--no-autorotate` | 禁用显示旋转（display matrix）；默认与`ffmpeg`一致，在单视频滤镜前插入`transpose`/`hflip`/`vflip`并将硬解帧下载到内存 |

### HDR与色彩

| 参数 | 说明 |
|---|---|
| `--target-display-nits <nits\|sdr>` | 映射目标：数值表示峰值HDR显示（输出PQ），`sdr`表示SDR显示（输出SDR）。同时作为监看时的监视器峰值和Vivid曲线目标显示亮度。无默认值，不指定时EyeQ不映射、交给系统 |
| `--tone-mapping {system,clip,clip-rgb,spline}` | 超出映射目标时的处理：`system`（未指定`--target-display-nits`时默认）、`clip`（截断并保色调）、`clip-rgb`（RGB各自截断）、`spline`（高光压缩，指定`--target-display-nits`时默认）。不影响`--hdrvivid-render`下的Vivid源 |
| `--reference-white <nits>` | SDR参考白，单位nits（默认`203`，ITU-R BT.2408），用于SDR放入HDR输出及SDR监视器白点 |
| `--default-mastering-nits <nits>` | 为缺少母版峰值的HDR源补上峰值（单位nits）；已有峰值的源不受影响 |
| `--hdrvivid-render` | 按HDR Vivid 1.0动态曲线在GPU上映射（需要`--target-display-nits`） |

### 缩放、解码、播放与导出

| 参数 | 说明 |
|---|---|
| `--scale-method <method>` | 画面放大/缩小方法（在编码域进行）：`nearest`（默认）、`bilinear`、`bicubic`、`lanczos`、`ewa_lanczos`、`ewa_lanczossharp`、`mitchell`、`catmull_rom`、`spline36`、`spline64` |
| `--plane-scale-method <method>` | 色度插值方法（默认`lanczos`） |
| `--hardware-decoder <decoder>` | `auto`（默认）、`none`、`videotoolbox`、`vaapi`、`cuda`、`d3d12va`、`d3d11va`、`dxva2` |
| `--seek-to <secs>` | 播放起始时间（秒） |
| `--seek-to-frame <N>` | 从第N帧开始播放（从0计数） |
| `--save-in-source` | 将`Ctrl + S` / `Ctrl + E`保存的帧输出到源视频所在目录，而非当前工作目录 |
| `--save-format <format>` | 源帧保存格式（默认`png`） |
| `--save-render-format <format>` | 渲染帧保存格式（默认`dpx`） |

### DeckLink监看与日志

| 参数 | 说明 |
|---|---|
| `--monitor-status` | 打印只读的DeckLink设备/mode目录后退出，不开启任何输出 |
| `--monitor-device <auto\|selector>` | 开启DeckLink监看（`auto`、`index:<n>`或`id:<persistent-id>`），需要`--target-display-nits` |
| `--monitor-mode <auto\|WxH@N\|WxH@N/D>` | 原生监看模式，如`3840x2160@50`或`3840x2160@30000/1001`（默认`auto`） |
| `--monitor-connection {auto,sdi,hdmi}` | 输出连接；`auto`（默认）跟随已激活输出并优先SDI |
| `--monitor-pixel-format {v210,r210}` | 输出像素格式（默认`v210`） |
| `--monitor-color {auto,sdr709,pq2020}` | 色彩目标；`auto`（默认）随`--target-display-nits`（数值选`pq2020`，`sdr`选`sdr709`） |
| `--loglevel <level>` | 日志级别：`off`、`critical`、`error`、`warning`、`info`（默认）、`debug`、`trace` |
| `--debug` | 等同于`--loglevel debug` |

### 环境变量

- `EYEQ_FRAME_CACHE`：覆盖自动帧缓存大小。默认情况下，EyeQ根据所有视频的总分辨率自动调整帧缓存：总像素≤8K时为32帧，>8K时为16帧，>16K时为8帧。设置该环境变量为正整数可使用固定缓存大小。

## FAQ

1. **为什么视频在QuickTime和EyeQ中显示效果不同？**

   原因因视频类型而异：
   - 对于HDR10，默认情况下EyeQ和QuickTime一样，把亮度映射和到显示器的色彩转换都交给macOS，实测两者送屏像素相差1%以内。剩下的微小差别推测来自解码实现的不同，例如色度上采样（EyeQ默认用`lanczos`，可用`--plane-scale-method`调整），尚未确认。指定`--target-display-nits`后，EyeQ会先映射一次，母版峰值高于目标的视频会与QuickTime不同。详见[HDR显示与亮度映射说明](./HDR_DISPLAY_zh.md)。
   - 对于BT.709，两者同样由macOS把颜色转换到显示器，颜色一致；差别在传输函数：QuickTime按照EOTF ≈ 1.961 gamma将R'G'B'解码为RGB，而EyeQ按照BT.1886 (≈ 2.4 gamma)解码（实测分别约为1.95和2.38），所以QuickTime的暗部和中间调更亮。
     - QuickTime也可以支持BT.1886，需要修改mov文件的nclc标签，设置为1-2-1，详见[Quicktime Color Management: why so many ISSUES?!](https://www.youtube.com/watch?v=1QlnhlO6Gu8)。

   其他可能的原因包括：画面缩放算法（视频分辨率与窗口像素不一致时）、去块效应、去振铃、位深抖动，部分播放器甚至会做色彩增强。EyeQ相较于[libplacebo的默认渲染设置](https://code.videolan.org/videolan/libplacebo/-/blob/v7.351/src/renderer.c?ref_type=heads#L201)，任何阶段都不做位深抖动，同时允许通过`--scale-method`和`--plane-scale-method`分别调整画面缩放和色度上采样算法。

2. **保存的png视频帧，在Preview和EyeQ中颜色一致吗？**

   EyeQ调用FFmpeg库保存视频帧为png。对于不含ICC profile且非sRGB的帧，会将`color_primaries`和`color_trc`写入`cICP` tag。

   对于HDR10，`cICP` tag中的`color_trc`为BT.2100 (PQ)，macOS会复用HDR的渲染流程，Preview和QuickTime的显示一致。

   对于BT.709，FFmpeg会写入`cICP` tag（BT.709）和`gAMA` tag（1/2.2）。实测：
   - Preview使用`cICP` tag，按BT.1886（2.4 gamma）渲染，与EyeQ相差约2%以内。
   - QuickTime播放BT.709视频时的gamma约为1.96（见第1问），所以比两者都亮。把`gAMA`改为1.961并移除`cICP` tag，Preview与QuickTime一致。
   - 不支持`cICP`的看图软件按`gAMA`或sRGB渲染，比EyeQ亮，暗部尤其明显。

3. **能否同时对比HDR和SDR视频？**

   可以。主视频为HDR时直接对比，SDR视频按参考白（`--reference-white`，默认203 nits）放入HDR输出；主视频为SDR时需要指定`--target-display-nits`（`sdr`或数值），见[HDR显示与亮度映射](#hdr显示与亮度映射)。

4. **不兼容的像素格式（如提示`pl_map_avframe_ex() failed`）**

   部分像素格式不被libplacebo的Vulkan后端支持——可能是格式的分量步长不兼容（如`y210le`），也可能是GPU没有对应的纹理格式（如`bgr8`）。EyeQ会自动追加`format=rgb48le`滤镜，通过FFmpeg进行格式转换。如果已手动指定了`format=`滤镜，EyeQ不会覆盖，此时请尝试`--filter format=rgb48le`。

5. **如何回看`Ctrl + E`保存的DPX渲染帧？**

   FFmpeg读不出DPX头部记录的PQ/HLG和峰值，需要用`setparams`恢复色彩空间，并用`--default-mastering-nits`补上峰值：

   ```sh
   eyeq --default-mastering-nits 1000 \
     'render_0001.0.foo.mkv.dpx@setparams=color_primaries=bt2020:color_trc=smpte2084'
   ```

   峰值填保存该帧时的输出峰值：指定过`--target-display-nits`时为该值，否则为源的母版峰值。HLG用`color_trc=arib-std-b67`。原因见[HDR显示与亮度映射说明](./HDR_DISPLAY_zh.md)第6节。

6. **为什么对RGB视频（如DPX）设置`setparams=range=limited`不生效？**

   FFmpeg只为YCbCr（及亮度）定义`color_range`，在它的模型里RGB始终是full range：swscale忽略RGB输入输出的range，FFmpeg 7.0起libavfilter也会把RGB链路的range重置为full。libplacebo遵循这一约定：`pl_frame_from_avframe()`对所有RGB像素格式强制full range，帧上的标签被丢弃。libplacebo的渲染器本身能解码limited range RGB，只是FFmpeg桥接层从不这样请求。

   广播领域确实存在narrow range RGB（ITU-R BT.2100有定义，SDI的RGB 4:4:4也常用），而DPX文件头不一定能区分它与full range。EyeQ保持FFmpeg/libplacebo的约定，当RGB帧带有`tv`标签时给出警告（`RGB frame is tagged as limited range`）。要正确显示这类内容，请在滤镜中把它展开为full range。16-bit RGB（黑4096、白60160）示例：

   ```sh
   eyeq 'foo.dpx@setparams=color_primaries=bt2020:color_trc=smpte2084,lutrgb=r=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535):g=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535):b=clip(floor((val-4096)*65535/56064+0.5)\,0\,65535)'
   ```

   N-bit内容的常量为：黑=16·2^(N-8)，跨度=219·2^(N-8)，最大值=2^N-1；警告中会按帧的实际位深给出表达式。不要再加`range=limited`：经过`lutrgb`后数据已是full range。

   启动时的`Video #N rendered as:`日志显示渲染器对每个视频的实际解读，包括被忽略或被覆盖的标签，以及补上的默认值。

7. **`Ctrl + S`保存的视频帧与EyeQ的显示一致吗？**

   `Ctrl + S`保存的是经过滤镜（含自动旋转）之后、渲染之前的视频帧，由FFmpeg（swscale）把YCbCr转换为png所需的RGB；屏幕显示则由libplacebo在GPU上完成。EyeQ让两者在以下两点上保持一致，均以libplacebo的规则为准：
   - YCbCr矩阵：使用帧上的矩阵标签。标签缺失或libplacebo不支持时，EyeQ在解码后就按libplacebo的规则（宽≥1280或高>576为BT.709，否则为BT.601）补全，保存与显示都使用该矩阵，而不是swscale默认的BT.601。启动日志`Video #N rendered as:`会注明`matrix guessed from size`。
   - range：YCbCr按帧上的标签，未标注时按limited；RGB始终按full（见上一条）。

   以下情况两者仍有差异：
   - swscale未实现的矩阵（YCgCo、BT.2020-CL、ICtCp等）：显示正确，保存时会给出警告并按BT.601转换。
   - 杜比视界：保存的是未经RPU重塑的基本层。
   - 色度上采样算法不同（保存用spline，显示默认lanczos），色度边缘会有细微差别。
   - 保存不做色调映射和色域转换，primaries/transfer只作为标签写入png（见第2条）。需要与屏幕一致的画面，请使用`Ctrl + E`保存渲染后的帧。

## 许可证

本软件基于GNU宽通用公共许可证 (LGPL) 2.1或更高版本发布。详见[LICENSE](../LICENSE)与[THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)。
