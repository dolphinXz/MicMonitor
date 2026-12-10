# MicMonitor

Windows 原生低延迟麦克风耳机返听工具。点击开始后，把所选麦克风的声音实时送到所选耳机，同时其他应用的声音照常播放（WASAPI Shared Mode）。

## 功能（V1.0）

- 输入/输出设备枚举与选择，默认设备标记
- 一键开始/停止返听
- 返听音量调节（带斜坡，避免爆音）
- 麦克风输入电平表（音量前测量）
- 设备热插拔与默认设备变化的安全处理；音频流异常自动恢复一次
- 采集/渲染时钟漂移自适应（环形水位反馈，校正量 ≤ 0.1%）
- 设置持久化（设备、音量、预填、周期）
- 系统托盘（关闭窗口后继续在后台运行）
- `IAudioClient3` 低延迟共享流优先，自动回退 `IAudioClient`
- **独占输出（可选）**：耳机输出缓冲 22 ms → 3.33 ms；开启后其他应用无法再用该耳机发声
- 启动时丢弃多余环形缓冲（启动裁剪），延迟立即落在设定值

> 延迟说明：项目**尚未完成端到端延迟的物理测量**，不对外宣称延迟数值。
> 测量方案见 [docs/latency-measurement.md](docs/latency-measurement.md)。

## 构建

需要 Windows 10/11、CMake ≥ 3.20、C++20 编译器（MinGW-w64 GCC 13 或 MSVC 2022）。

```bash
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=D:/mingw64/bin/g++.exe -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

产物：

- `build/MicMonitor.exe` — Win32 GUI
- `build/micmonitor_cli.exe` — 诊断用控制台程序（设备列表、命令行返听、统计）

## 使用

GUI：运行 `MicMonitor.exe`，选择输入/输出设备与音量，点击「开始返听」。请佩戴耳机，使用扬声器会产生啸叫。

命令行诊断：

```bash
micmonitor_cli                                  # 列出设备
micmonitor_cli --in 0 --out 1 --volume 0.8      # 启动返听，按任意键停止
micmonitor_cli --in 0 --out 1 --seconds 30 --prefill 40 --period 0
micmonitor_cli --in 0 --out 1 --exclusive        # 独占输出（最低延迟）
micmonitor_cli --in 0 --out 1 --no-low-latency   # 强制回退 IAudioClient
wasapi_probe                                     # 诊断：端点周期/格式能力
```

设置文件：`%LOCALAPPDATA%\MicMonitor\settings.ini`

## 测试

```bash
ctest --test-dir build --output-on-failure
```

覆盖环形缓冲（含双线程 SPSC）、格式转换/重采样/声道映射、混音格式解析、漂移控制器与设备工具函数。

## 目录结构

```
src/audio/   WASAPI 引擎、环形缓冲、格式转换、漂移控制
src/core/    设备枚举、设备变化监听
src/ui/      Win32 GUI、设置持久化、资源
src/util/    UTF-8/HRESULT/MMCSS/日志
tests/       单元测试
docs/stages/ 各阶段开发报告
```

## 阶段报告

- [V0.1 设备枚举](docs/stages/V0.1.md)
- [V0.2 返听链路](docs/stages/V0.2.md)
- [V0.3 IAudioClient3](docs/stages/V0.3.md)
- [V0.4 热插拔/恢复/时钟同步](docs/stages/V0.4.md)
- [V1.0 UI/持久化/托盘/打包](docs/stages/V1.0.md)
- [V1.1 最低延迟优化（独占输出/启动裁剪）](docs/stages/V1.1.md)
- [测试报告](docs/test-report.md)
