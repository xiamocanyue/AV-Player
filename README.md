# AV-Player (MiniPlayer)

基于 **C++17 + Qt 6 + FFmpeg + OpenGL 3.3 Core + InspireFace** 构建的轻量级桌面多媒体播放器，集成了视频/图片/PDF 混合播放列表、精准音画同步、OpenGL 实时滤镜管线、人脸关键点贴纸、NVIDIA GPU 硬件编解码以及边播边录 MP4 导出功能。

---

## 效果演示

- 演示视频（含播放、进度条 Seek、实时滤镜与人脸贴纸、录制效果）：[屏幕录制 2026-11-30 102222.mp4](resource/%E5%B1%8F%E5%B9%95%E5%BD%95%E5%88%B6%202026-11-30%20102222.mp4)

---

## 核心特性

- **多类型媒体混合播放与播放列表管理**
  - 支持视频、图片、PDF（自动逐页渲染）混排顺序与循环播放。
  - 支持添加单个/多个文件、导入整个文件夹、上下排序与移除条目，播放列表自动持久化到本地 `playlist.xml`。
- **精准音画同步（Audio Master Clock）**
  - 以 `QAudioSink::processedUSecs()` 硬件已播放微秒数为音频主时钟（首帧写入锚定 + 10ms 快照刷新 + 限幅 `steady_clock` 插值），支持 `Play / Pause / Resume / Seek / Flush` 完整联动。
  - 视频按固定 **~16ms（60Hz）节拍**比对 `framePts - masterClock`，支持早到等待、准点送显、落后真正丢帧追赶（带连续丢帧上限保护），并在无音轨或音频结束时自动降级为单调系统时钟。
- **OpenGL 3.3 Core 离屏滤镜管线与零阻塞跨上下文同步**
  - 多线程共享 OpenGL 上下文架构（`Qt::AA_ShareOpenGLContexts`），支持离屏 FBO + 乒乓纹理（Ping-Pong）实时叠加多个滤镜：
    - 垂直翻转滤镜（`FlipVerticalFilter`）
    - 黑白灰度滤镜（`GrayFilter`）
    - 反色滤镜（`InvertFilter`）
    - **人脸关键点追踪贴纸滤镜**（`StickerFilter`，基于 InspireFace 检测人脸关键点与 3D 欧拉角 `roll / yaw / pitch`，实时计算额头位置与姿态矩阵叠加 PNG 贴纸）
  - 使用 **`GLTexturePool` 纹理复用池** 配合 **`glTexSubImage2D`** 消除每帧 `glGenTextures / glDeleteTextures` 开销。
  - 使用 **双向 `GLsync`（`glFenceSync` + `glFlush` / `glWaitSync`）** 替代 `glFinish()` 硬同步，实现 Producer（`VideoPipeline`）与 Consumer（`VideoDisplay` / `VideoEncoder`）之间的纯 GPU 侧同步，消除 CPU 阻塞与 Write-After-Read 画面撕裂。
- **实时边播边录（MP4 导出）**
  - 支持在播放过程中将经过滤镜处理后的视频画面与音频实时编码复用为 MP4 文件（支持 `libx264` / `h264_nvenc` + AAC + `faststart`）。
- **可选 GPU 硬件编解码与 CUDA-GL 零拷贝**
  - 支持勾选 **GPU 编解码** 开关启用 `h264_cuvid` 硬解与 `h264_nvenc` 硬编；在具备 CUDA Toolkit 的 Windows + NVIDIA 环境下可通过 `CudaFrameRender` 实现 NV12 → RGBA 的 CUDA-GL 显存零拷贝渲染，不可用时自动回退至 CPU 路径。

---

## 系统架构

```mermaid
flowchart LR
    subgraph Reader["解封装与解码 (AVPlayer/src/Reader)"]
        DM["DeMuxerImpl"] --> AD["AudioDecoder"]
        DM --> VD["VideoDecoder<br/>(CPU / h264_cuvid)"]
    end

    subgraph Sync["音画同步 (AVPlayer/src/Engine)"]
        SYNC["AVSynchronizer<br/>(~16ms 固定视频节拍)"]
    end

    subgraph Pipeline["处理与渲染"]
        AP["AudioPipeline"] --> AS["AudioSpeakerImpl<br/>(QAudioSink + processedUSecs 主时钟)"]
        VP["VideoPipelineImpl<br/>(FBO 滤镜链 + GLTexturePool + GLsync)"] --> DISP["VideoDisplayImpl / OpenGLView"]
        VP --> FW["FileWriter<br/>(VideoEncoder + AudioEncoder + MuxerImpl)"]
        AP --> FW
    end

    AD --> SYNC
    VD --> SYNC
    SYNC --> AP
    SYNC --> VP
    AS -.->|"MasterClock"| SYNC
```

---

## 目录结构

```text
.
├── CMakeLists.txt                  # CMake 构建脚本（C++17 / Qt6 / Conan / InspireFace）
├── conanfile.txt                   # Conan 依赖声明（ffmpeg 4.4.4 / stb / glm）
├── qt/                             # Qt 桌面客户端 UI 与媒体调度层
│   ├── Main.cpp                    # 入口：启用共享 OpenGL 上下文与 OpenGL 3.3 Core
│   ├── MainWindow.h/.cpp           # 主窗口、进度条 Seek 控制、布局组装
│   ├── Media/                      # MediaController / MediaPlaylist / MediaItem（含 XML 持久化）
│   └── UI/                         # PlayerWidget / ControllerWidget / PlaylistWidget
├── AVPlayer/                       # 核心音视频播放、渲染与录制引擎
│   ├── include/                    # 对外头文件（Player / VideoFilter / GLContext / Log）
│   ├── qt/                         # OpenGLView（QOpenGLWidget 渲染宿主）
│   └── src/
│       ├── Core/                   # TaskPool（常驻共享 GL 清理线程池）、SyncNotify
│       ├── Define/                 # AVPacketData / AudioSampleData / VideoFrameData 等数据结构
│       ├── Reader/                 # FileReader / DemuxerImpl / AudioDecoder / VideoDecoder
│       ├── Engine/                 # PlayerImpl / AVSynchronizer / AudioSpeakerImpl / VideoPipelineImpl / VideoDisplayImpl / GLContext
│       ├── VideoFilter/            # VideoFilterImpl / FlipVertical / Gray / Invert / FaceStickerFilter
│       ├── Utils/                  # GLTexturePool / GLUtils / CudaFrameRender
│       └── Writer/                 # FileWriter / VideoEncoder / AudioEncoder / MuxerImpl
└── resource/                       # 测试媒体、演示录屏、贴纸图片（sticker/）与模型包（pack/Megatron）
```

---

## 环境依赖

- **操作系统**：Windows 10 / 11（x64）
- **编译器**：Visual Studio 2022 / 2026（MSVC，支持 C++17）
- **CMake**：≥ 3.16
- **Qt 6**：`Widgets`、`OpenGLWidgets`、`Multimedia`、`Pdf`（默认路径配置在 `CMakeLists.txt` 的 `VIDEO_PLAY_QT_DIR`，可按本机修改）
- **第三方 C++ 库（通过 Conan 安装到 `3rdparty/`）**：
  - `ffmpeg/4.4.4`
  - `stb/cci.20240531`
  - `glm/cci.20230113`
- **GLAD 与 InspireFace SDK**（需自行准备并放置到 `3rdparty/`）：
  - `3rdparty/glad/include/` 与 `3rdparty/glad/src/glad.c`（OpenGL 3.3 Core）
  - `3rdparty/InspireFace-x86_64/include/` 与 `3rdparty/InspireFace-x86_64/lib/`（`InspireFace.lib`、`libInspireFace.dll`）
  - 模型包：`resource/pack/Megatron`（可从 [InspireFace v1.x Release](https://github.com/HyperInspire/InspireFace/releases/download/v1.x/Megatron) 下载后放入 `resource/pack/`）

---

## 构建与运行

### 1. 安装 Conan 依赖

```powershell
conan install . --output-folder=3rdparty --build=missing -s build_type=Release
```

### 2. CMake 配置

如 Qt 6 安装路径与默认 `D:/QT6/6.12.0/msvc2022_64` 不同，请通过 `-DVIDEO_PLAY_QT_DIR=...` 指定：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" `
  -DVIDEO_PLAY_QT_DIR="D:/QT6/6.12.0/msvc2022_64" `
  -DCMAKE_TOOLCHAIN_FILE="3rdparty/build/generators/conan_toolchain.cmake"
```

### 3. 编译 Release 目标

> Conan 依赖默认以 `Release` 配置构建，建议使用 `Release` 模式编译：

```powershell
cmake --build build --config Release -- /m
```

构建完成后会在 `build/Release/` 生成 `MiniPlayer.exe`，并自动通过 `POST_BUILD` 拷贝 `libInspireFace.dll` 至输出目录。

### 4. 运行

确保 Qt 6 运行时 DLL（或通过 `windeployqt` / `PATH`）可用后，直接启动：

```powershell
.\build\Release\MiniPlayer.exe
```

---

## HLS 网络点播

在右侧播放列表点 **打开 HLS 点播**，粘贴以 `.m3u8` 结尾的 HTTP 或 HTTPS 视频地址，确认后自动播放。地址可以带查询参数。打开期间可以点 **停止** 或双击其他条目切换。拖动进度条后，播放器会从较早的关键帧开始解码，跳过目标位置之前的画面。

- 支持有时长的视频点播清单。遇到多清晰度主清单时选定一路视频和关联音轨，播放过程中不自动换档。直播和 DRM 授权暂未实现。
- 打开清单和探测媒体信息各有 30 秒，每次读包、跳转及底层网络读写分别限时 10 秒。打开阶段（含探测）和随后的一次播放各最多额外重试 3 次，依次等待 1、2、4 秒。播放中重开清单会沿用剩余次数，并尝试从最近显示的位置恢复。
- 超时、连接中断和 HTTP 5xx 等临时错误会触发重试。HTTP 404、无效清单、正常播完和主动停止不会触发重试。
- 不带查询参数的地址会随列表保存到工作目录的 `playlist.xml`。带查询参数的地址只在当前会话使用。请使用可信来源，避免在地址中嵌入用户名、密码或长期凭据。
- 打开失败时查看进度条下方的提示。网页播放页地址不能直接当作 HLS 清单使用。

## 功能使用说明

1. **播放列表**：在右侧面板添加视频、图片或 PDF 文件/目录，双击或点击播放切换条目；播放列表自动保存至 `playlist.xml`。
2. **播放与进度跳转**：
   - 点击 **播放 / 停止** 控制当前媒体启停；双击窗口切换全屏/还原。
   - 拖动底部进度条，松手后发起跳转。本地视频按关键帧定位，HLS 点播会再向前解码到目标附近。
3. **实时视频滤镜**：支持自由组合叠加 **垂直翻转**、**黑白**、**反色** 与 **人脸贴纸** 滤镜。
   - *提示*：当前人脸贴纸滤镜读取 CPU RGBA 帧进行人脸关键点检测，请在关闭 **GPU 编解码** 开关（CPU 解码模式）下使用。
4. **视频录制**：在视频播放状态下点击 **录制** 选择输出 `.mp4` 路径即可将带滤镜的画面与音频实时导出，再次点击 **停止** 结束录制并写入文件尾（`faststart`）。
5. **GPU 编解码**：勾选 **GPU 编解码** 后，重新打开视频或重新录制将优先尝试使用 NVIDIA `h264_cuvid` / `h264_nvenc`。
