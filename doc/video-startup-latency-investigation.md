# 视频预览首帧延迟问题调查报告

**日期**：2026-12-12
**项目**：Peek2（Windows 文件预览工具）
**模块**：`Peek.UI.Native` / `MediaPreviewer`（Media Foundation 媒体引擎预览器）
**状态**：根因已确认，无需代码改动
**结论级别**：已验证（实验 + ETW 证据 + 对照实验三重确认）

---

## 1. 执行摘要

### 问题
窗口显示后，带音轨的视频需等待 **2.3 秒**才从 0s 开始播放；无音轨视频仅 **0.15 秒**。

### 根因
**系统没有连接的音频输出设备时，Media Foundation 媒体引擎在设置播放拓扑阶段找不到可用的默认音频端点，进入约 2.2 秒的等待/重试超时，阻塞了视频首帧。** 这不是 Peek2 的代码缺陷，而是 Windows MF 在特定环境状态下的行为。

### 关键证据
| 证据 | 数据 |
|---|---|
| ETW：`Session_Set_Topology` 耗时 | 2174–2227ms（精确对应延迟） |
| ETW：卡点 | `MFAudio_Render_StreamSink` 之后 2.17 秒无 MF 事件 |
| 无音轨对照 | 2250ms → **141–157ms**（降低 93%） |
| 插入音频设备后 | 2281ms → **188–375ms**（降低 91%，未改一行代码） |

### 结论
- Peek2 代码**无需修改**；实测表明只要存在活动音频端点，首帧即恢复正常。
- 无音频设备时的 2.2 秒是 Windows MF 的固有超时，应用层在当前架构下无法可靠消除。
- 若将来必须支持"无设备时快速出帧"，唯一路径是架构级改造（手写 Media Session 拓扑或 Source Reader），代价是自行处理 A/V 同步。

---

## 2. 问题定义

用户报告：预览窗口显示后，视频画面要等 2–3 秒才开始播放。需要定位延迟来源并判断能否缩短。

**环境**：Windows 11，Visual Studio 2022，Release x64 构建。
**基准文件**：`C:\Users\anpho\Desktop\2.mp4`（H.264，648×486，15fps，含 AAC 48kHz 立体声音轨）。
**测量手段**：`PEEK_TRACE=1` 环境变量启用诊断日志；`PEEK_TRACE_TIMING` 记录各阶段耗时（Release 构建中临时放开）。

### 基线时间线

| 阶段 | 耗时 |
|---|---|
| Shell 属性读取 | 31–62ms |
| 引擎 create + SetSource + Load + Play | 16–47ms |
| Shell 封面显示 | ~86ms |
| ShowItems 结束 / 消息循环启动 | 141ms |
| `LOADEDMETADATA` 事件到达 | 2266–2344ms |
| 首帧 `TransferVideoFrame` 成功 | 2281–2328ms |

关键观察：应用代码全部在 **47ms** 内完成，延迟发生在引擎 `Load()` 之后的内部阶段。

---

## 3. 调查方法

采用**分层排除法**：

1. **应用层打点**——定位延迟落在哪个 API/事件之间
2. **单变量对照实验**——每次只改变一个因素（编码、容器、渲染路径、解码方式等）
3. **ETW 内核追踪**——进入 MF 引擎内部观察事件序列
4. **联网调研**——与业界已知案例和官方文档交叉验证
5. **根因对照实验**——隔离可疑变量（音轨、音频设备状态）做最终验证

---

## 4. 实验时间线与结果

### 阶段一：应用层假设（全部证伪）

| # | 实验 | 分支 / 方法 | 结果 | 结论 |
|---|---|---|---|---|
| 1 | 事件到达时间追踪 | `perf/video-preroll-wait` (7cd4e32) | `LOADEDMETADATA`/`CANPLAY` 本身在 2266ms 才到达 | 等事件无意义——事件本身迟到 |
| 2 | 强制硬件解码 | `perf/video-direct-render` (71a2dc5) | 设置 `MFPROCESSINGMODE=HARDWARE` 无变化 | 属性设错——那是 Source Reader 的属性，对 Media Engine 无效 |
| 3 | moov 索引前置 | ffmpeg `-movflags +faststart` | 2266–2375ms，无变化 | 本地文件不受 moov 位置影响 |
| 4 | 正确设置 DXGI 设备管理器 | `perf/video-dxgi-manager` (398c038) | D3D11 创建 47–63ms、属性 hr=0，首帧 2312–2375ms | **硬解也不是原因** |
| 5 | 同进程切换文件 | CLI 双文件 + VK_RIGHT | 第一个 2313ms，第二个 2344ms | 与进程冷启动、MF 初始化、引擎创建无关；是每次 `Load()` 的 per-source 成本 |
| 6 | 编码/容器/路径穷尽 | H.264/MPEG-4/AVI/Temp 目录 | 全部 2563–2625ms | 与内容编码、大小、容器、磁盘路径、杀软扫描无关 |

**阶段性结论**：所有应用层可控因素均已排除。当时误判为"IMFMediaEngine 内部固有延迟"。

### 阶段二：渲染路径实验

**DXGI texture 渲染路径**（`perf/video-dxgi-texture`，33535ca）：按调研把帧目标从 WIC bitmap 改为 `ID3D11Texture2D`，配套重写绘制（render texture 接收 + staging texture 读回 + StretchDIBits）。

- 视频正常播放，无回归
- 首帧 **2.48–2.81s**，比基线**更慢**（多了 93–187ms D3D 设备创建）

**结论**：WIC vs DXGI texture 的差异不是原因，渲染路径改动只增加开销。

> **回归事件记录**：实验 4（DXGI manager）曾导致视频完全无画面——`TransferVideoFrame` 到 WIC bitmap 返回 `0x80004002`（E_NOINTERFACE），硬解纹理无法传给软件位图。已立即回滚并验证恢复。教训：启用硬解必须同时把绘制目标改为 DXGI texture，二者不可拆开。

### 阶段三：ETW 深度诊断（突破）

编写 `tools/benchmark/capture-mf-etw.ps1` 采集 MF 性能事件。脚本排错本身经历三轮：
1. keyword `0xffffffffffffffff` 被 logman 拒绝（"找不到元素"）→ 改用各 provider 有效 keyword `0x8000000000000000`
2. `-p` 参数格式因 Windows build 而异 → 自动尝试 5 种格式取第一个成功
3. xperf 摘要 action 从 `-a events` 修正为 `-a dumper`

用户以管理员身份采集成功（ETL 163KB），解析出决定性证据：

```
Session_Set_Topology 耗时 2174–2227ms   ← 精确对应 2.3s 延迟
Topo_Loader_Load     耗时 16–37ms       ← 拓扑加载本身很快

第一次拓扑设置窗口内的事件序列：
  4171217  Session_Set_Topology/Start
  4171292    Session_Bitpump_Start_Async_Call/Start
  4171676      New_Stream
  4171711      MFAudio_Render_StreamSink   ← 音频渲染 sink 初始化
  4172080      Audio_Low_Latency
  ........ 2.17 秒空白，无任何 MF 事件 ........
  6345399  Session_Set_Topology/Stop
```

**结论**：媒体会话在等音频渲染 sink 初始化完成，才允许视频出帧。延迟与视频解码无关。

### 阶段四：根因验证

**无音轨对照实验**（决定性）：

| 视频 | 首帧延迟 |
|---|---|
| 无音轨 mp4（`ffmpeg -an`，视频流相同） | 141–157ms |
| 有音轨 mp4（AAC） | 2250–2281ms |
| MP3 音轨 mp4 | 2250ms |
| 1920×1080 大文件 | 2297ms |

**结论**：音频是唯一变量；此前所有实验都测带音轨视频，音频变量从未被隔离，故延迟恒定 2.3s。

**系统端点诊断**（`perf/audio-endpoint-diag`）：

- 所有 3 个渲染端点均来自蓝牙设备"耳机 (ZY02G)"，状态 `Unknown`
- 注册表 `DeviceState = 0x22000004`，低位 `0x4` = `DEVICE_STATE_NOTPRESENT`
- **系统当时没有实际连接的音频输出设备**

**最终验证**——用户插入 Realtek 扬声器后，用未改动的基线分支重测：

| 状态 | 首帧延迟 |
|---|---|
| 插入前 | 2281–2328ms |
| **插入后** | **188–375ms** |

**降低 91%，未改任何代码。根因 100% 确认。**

### 阶段五：无音频端点时能否提速

用户追问：无端点时能否在代码层加速？

**联网调研**发现官方 API `IMFMediaEngineEx::SetStreamSelection` / `ApplyStreamSelections` 可取消选择流。补全项目自定义接口的 vtable 到 index 59，实现 `PEEK_SKIP_AUDIO=1` 取消音轨（`perf/skip-audio-stream`，974047e）。

无端点环境（用户拔掉耳机，活动端点 = 0）A/B 实测：

| 场景 | 首帧延迟 |
|---|---|
| A：不跳过音频 | 2250ms、2281ms |
| B：取消音轨 | 2250ms、2297ms、2297ms |

**无改善**。技术细节：
- 流信息在 `Load()` 后轮询 31–47ms 才可用
- 成功识别流 1 为音频，`SetStreamSelection(FALSE)` 返回 S_OK
- 但 `ApplyStreamSelections()` 返回 `0xC00D36B2`（MF_E_INVALIDREQUEST）——流可选时拓扑已在设置中，状态不允许 apply
- 不调用 Apply 则设置不生效

另试**预热音频栈**（`perf/audio-prewarm`，fc60ee1）：无端点时 `GetDefaultAudioEndpoint` 全 role 返回 `ERROR_NOT_FOUND`，`IAudioClient` 无法创建，同样无效。

**结论**：在 `IMFMediaEngine` 架构下，无法在代码层可靠跳过音频以加速。

---

## 5. 联网调研佐证

调研 Media Foundation 音频初始化延迟，确认这是**广泛复现的工程现象，但非微软官方 bug**：

| 来源 | 现象 | 数值 |
|---|---|---|
| Microsoft Q&A（Realtek + Intel SST，Win10 19045） | `IAudioClient::Initialize` 卡在 RPC 调用 | ~500ms |
| JUCE 论坛 | WASAPI 创建音频设备延迟 | 2–3 秒 |
| MF_BasicPlayback 样例（SourceForge，2018） | `SetTopology`→`OnTopologyReady` 第二个文件 | 120ms → 5000ms |
| 火山引擎技术分析 | 带音效增强设备的音频栈冷启动 | 峰值 1 秒 |

**根因链**：拓扑解析阶段串行激活 audio sink → SAR 内部走 Core Audio/WASAPI → `IAudioClient::Initialize` 端点协商 → 时间取决于设备状态与驱动。

**架构限制**：`IMFMediaEngineEx` 只暴露 endpoint role，不暴露任意 endpoint ID；要指定具体端点或自定义音频渲染器必须改用 Media Session 手写管线。

---

## 6. 根因分析

### 完整因果链

```
窗口显示（~141ms 应用代码全部就绪）
    ↓
MediaPreviewer::StartEngine() → Load() 返回成功（异步启动）
    ↓
MF 引擎开始设置播放拓扑（Session_Set_Topology）
    ↓
拓扑包含音频分支 → 激活 MFAudio_Render_StreamSink
    ↓
查询默认音频端点 → 系统中无活动端点（蓝牙耳机未连接）
    ↓
等待 / 重试端点协商 → 约 2.2 秒后超时
    ↓
拓扑设置完成 → 视频首帧才被允许呈现（2.3s）
```

### 为何此前难以定位

1. **延迟与内容无关**：H.264/MPEG-4、648p/1080p、140KB/12MB 全部 2.3s——排除了所有视频侧变量
2. **应用代码很快**：全部 API 调用 47ms 内完成——瓶颈在引擎内部黑箱
3. **音频变量的隐蔽性**：只有"无音轨"对照和"插入设备"两个实验才隔离出音频因素
4. **"2.2 秒"是超时特征**：高度恒定，容易被误认为固定初始化成本

---

## 7. 修复方案评估

| 方案 | 有效性 | 成本 | 采纳 |
|---|---|---|---|
| 保持至少一个音频输出设备连接 | **已验证有效**（→0.2s） | 零 | ✅ 采用 |
| 方案1：预热音频栈 | 无端点时 `IAudioClient` 无法创建 | 中 | ❌ 无效 |
| 方案3：禁用音效增强 / 换驱动 | 与本案无关（无端点，非驱动慢） | 中 | ❌ 无关 |
| `SetStreamSelection` 跳过音轨 | apply 被拒，无法生效 | 中 | ❌ 无效 |
| `MF_MEDIA_ENGINE_FORCEMUTE` | 只静音，仍创建 sink | 低 | ❌ 无效 |
| 改渲染路径（WIC→DXGI texture） | 无效且更慢 | 高 | ❌ 弃用 |
| 手写 Media Session 拓扑（只建视频分支） | 理论可行 | 高（A/V 同步需自己做） | ⏸ 未实施 |
| 改用 Source Reader 自解码 | 理论可行 | 高 | ⏸ 未实施 |
| 感知优化（放大缩略图掩盖等待） | 改善主观体验，不减少实际延迟 | 低 | ⏸ 可选 |

---

## 8. 结论与建议

### 结论
1. **根因明确**：无连接音频输出设备时，MF 引擎等待音频端点约 2.2 秒超时，阻塞视频首帧。
2. **非代码缺陷**：Peek2 逻辑正确，实测插入设备后未改代码即恢复到 0.2 秒。
3. **应用层不可消除**：在当前 `IMFMediaEngine` 架构下，所有代码层加速尝试均无效（已穷尽属性、渲染路径、流选择、预热四类）。

### 建议
- **用户侧**：保持至少一个音频输出设备连接。无设备时的 2.2 秒是 Windows MF 固有超时，可接受。
- **代码侧**：无需改动。当前 `main` 分支（v0.1.8 发布版）即为最终状态，已重新编译并验证。
- **仅在强需求时**：若产品必须支持"无设备时快速出帧"，再评估架构级改造（手写 Media Session / Source Reader），并接受自行实现 A/V 同步的复杂度。

### 工程经验沉淀
- 定位"黑箱内部延迟"时，**ETW 是唯一能看见内核事件的手段**，应尽早使用而非最后手段。
- 单变量对照要覆盖"看似无关"的因素（本案的音频设备连接状态）；恒定延迟往往是**超时**而非计算耗时。
- 实验性分支改动若涉及架构不兼容（如 DXGI manager + WIC bitmap），必须先做最小冒烟测试，避免引入回归。

---

## 附录 A：实验分支清单（均未推送远程）

| 分支 | 提交 | 内容 | 状态 |
|---|---|---|---|
| `perf/video-startup-baseline` | b17acac | 放开 Release timing，建立测量基线 | 有效 |
| `perf/video-preroll-wait` | 7cd4e32 | 事件到达时间追踪 | 有效（诊断） |
| `perf/video-direct-render` | 71a2dc5 | MFPROCESSINGMODE（属性设错） | 无效 |
| `perf/video-dxgi-manager` | 398c038 | DXGI 设备管理器 + 硬解 | **有回归，已弃用** |
| `perf/video-dxgi-texture` | 33535ca | DXGI texture 渲染路径重写 | 有效但更慢 |
| `perf/audio-prewarm` | fc60ee1 | 音频栈预热 | 无效 |
| `perf/audio-endpoint-diag` | — | 端点状态诊断记录 | 诊断用 |
| `perf/skip-audio-stream` | 974047e | SetStreamSelection 跳过音轨 | 无效 |

## 附录 B：产出文件

| 文件 | 说明 |
|---|---|
| `tools/benchmark/capture-mf-etw.ps1` | MF ETW 采集脚本（需管理员，自动适配 logman 参数格式） |
| `temp/mftrace.etl` | ETW 二进制追踪（163KB） |
| `temp/mfdump.txt` | xperf 解析后的事件文本（153KB） |
| `temp/perf-notes/video-startup-experiment.md` | 原始实验流水记录 |

## 附录 C：最终状态

- 当前分支：`main`（`39268d2`，v0.1.8 发布版内容）
- 工作区：干净
- 二进制：Release x64 重新编译，烟雾测试通过，视频播放正常
- 所有实验分支保留在本地，未推送远程
