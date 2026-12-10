# MicMonitor 测试报告（V1.0）

日期：2026-12-10

## 1. 测试环境

| 项目 | 内容 |
|---|---|
| 操作系统 | Windows 11 Home China 10.0.26200 |
| 编译器 | MinGW-w64 GCC 13.2.0（x86_64-ucrt-posix-seh, r8） |
| 构建工具 | CMake 3.29.2 + Ninja 1.12.0 |
| 音频设备 | Realtek(R) Audio（麦克风、耳机、扬声器、麦克风阵列）、NVIDIA HDMI 输出 |
| 默认格式 | 48000 Hz / 2ch / float32（各端点） |

## 2. 构建与单元测试

| 检查项 | 结果 |
|---|---|
| Debug 全新目录构建（`build-v04`、`build`） | 成功，0 警告 |
| Release 全新目录构建（`build-release`） | 成功，0 警告 |
| CTest | **5/5 通过** |

单元测试覆盖：

- `device_utils`：设备查找、标签生成、混音格式描述、UTF-8 往返
- `ring_buffer`：容量对齐、满/空、环绕、部分读写、双线程 SPSC 顺序性（20 万帧）
- `format_converter`：pcm16/24/32 编解码、削波、恒等位精确、跨块边界、声道映射、
  48k↔24k 重采样、比例因子（1.01→990 帧、0.99→1010 帧）
- `wave_format`：PCM/EXTENSIBLE 解析与拒绝路径
- `drift_controller`：中性点、±0.1% 饱和、回中收敛、极端值有界

## 3. 真机运行记录

### 3.1 返听核心（VA0.2–V0.4 期间，CLI）

| 场景 | 采集 / 渲染帧数 | 欠载 | 丢弃 | 备注 |
|---|---|---|---|---|
| 5 s 默认配置 | 240,480 / 238,656 | 0 | 0 | 预填 40 ms |
| 20 s 默认配置 | 960,960 / 959,136 | 0 | 0 | 缓冲 28–38 ms |
| 60 s 默认配置 | 2,880,448 / 2,879,136 | 0 | 0 | 水位 18.1–40.0 ms，校正 -67 ppm |
| 20 s `--prefill 15` | 960,301 / 960,096 | 100 帧 | 0 | 水位 10–30 ms，低预填有风险 |
| 10 s `--no-low-latency` | 480,609 / 479,616 | 0 | 0 | IAudioClient 回退路径 |

### 3.2 IAudioClient3 协商（V0.3）

| 场景 | 结果 |
|---|---|
| 默认 `--period 0` | 两端点周期 480 帧 / 10.0 ms，设备缓冲 1056 帧 / 22 ms |
| `--period 2 / 3 / 5` | 均被钳制到 480 帧（设备下限），无异常 |
| NVIDIA HDMI 端点 | 同样 480 帧下限 |

结论：本机共享引擎周期下限为 10 ms，IAudioClient3 无法进一步降低周期。

### 3.3 GUI（V1.0）

| 检查项 | 结果 |
|---|---|
| 启动 | 窗口创建、标题「MicMonitor - 麦克风返听」、DPI 125% 下布局完整 |
| 开始返听（驱动 WM_COMMAND） | 状态栏显示 `运行中 | 缓冲 28.0 ms | 欠载 0 | 时钟 -49 ppm | IAudioClient3 周期 10.0 ms` |
| 停止 | 状态恢复「返听已停止」，按钮状态正确 |
| 退出 | 进程正常结束 |
| 设置持久化 | `%LOCALAPPDATA%\MicMonitor\settings.ini` 写入所选设备 ID、音量 80、预填 40、周期 0，重启后回填 |
| 托盘 | 关闭窗口→隐藏且进程存活；模拟托盘双击→窗口恢复；托盘菜单退出→进程结束 |

## 4. 未完成的验证（如实记录）

1. **端到端返听延迟未物理测量**。当前只有 WASAPI 周期/缓冲与环形水位等参数，
   不能据此推算或宣称延迟。测量方案见 `docs/latency-measurement.md`。
2. **物理拔插未实测**：本机无可安全拔插的音频端点，只验证了
   `IMMNotificationClient` 注册与正常运行时无干扰；事件处理逻辑（停止返听、
   提示、重建列表）已实现。
3. **音频服务崩溃未做故障注入**：自动恢复（重启一次）逻辑已实现但未触发验证。
4. **MSVC 构建未实测**：本机无 Visual Studio，CMake 保留 MSVC 分支但未编译。
5. **Inno Setup 安装包未编译**：本机未安装 Inno Setup；提供
   `installer/micmonitor.iss` 脚本与 CPack ZIP 便携包。

## 5. 打包产物

- `MicMonitor-1.0.0-win64.zip`（CPack ZIP）：`MicMonitor.exe`、`micmonitor_cli.exe`、
  README、docs（含各阶段报告）。可执行文件以静态方式链接 C++ 运行库，
  仅依赖 Windows 系统 DLL。
