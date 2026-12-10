// V0.2 front-end: device listing plus a console microphone-monitor session.
//
// This is intentionally a throwaway console UI. The audio engine lives in
// micmonitor_core and has no knowledge of how it is presented.

#include "audio/AudioEngine.h"
#include "core/AudioDeviceEnumerator.h"
#include "core/DeviceChangeMonitor.h"
#include "core/DeviceUtils.h"
#include "util/HResult.h"
#include "util/Log.h"
#include "util/Text.h"

#include <windows.h>
#include <conio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace {

using micmonitor::AudioDeviceEnumerator;
using micmonitor::AudioEngine;
using micmonitor::BuildDeviceLabel;
using micmonitor::DescribeMixFormat;
using micmonitor::DeviceChangeEvent;
using micmonitor::DeviceChangeMonitor;
using micmonitor::DeviceInfo;
using micmonitor::EngineConfig;
using micmonitor::EngineStats;
namespace text = micmonitor::text;

std::atomic<bool> g_ctrlStop{false};

BOOL WINAPI ConsoleCtrlHandler(DWORD eventType)
{
    switch (eventType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
        g_ctrlStop.store(true);
        return TRUE;
    default:
        return FALSE;
    }
}

class ComApartment {
public:
    ComApartment() : hr_(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment()
    {
        if (SUCCEEDED(hr_)) {
            ::CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

    HRESULT Result() const noexcept { return hr_; }
    bool Usable() const noexcept { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT hr_;
};

struct Options {
    int inputIndex = -1;
    int outputIndex = -1;
    double seconds = 0.0;
    float volume = 0.8f;
    int periodMs = 0;    // 0 = engine default period (IAudioClient3)
    int prefillMs = 40;
    bool prefillProvided = false;
    bool useLowLatency = true;
    bool exclusiveCapture = false;
    bool exclusiveRender = false;
    bool listOnly = false;
    bool help = false;
};

bool ParseIndex(const std::wstring& value, int& out)
{
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != L'\0' || parsed < 0 ||
        parsed > 100000) {
        return false;
    }
    out = static_cast<int>(parsed);
    return true;
}

bool ParseNumber(const std::wstring& value, double& out)
{
    wchar_t* end = nullptr;
    const double parsed = std::wcstod(value.c_str(), &end);
    if (end == value.c_str() || *end != L'\0' || !std::isfinite(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

bool ParseOptions(int argc, wchar_t** argv, Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--list") {
            options.listOnly = true;
        } else if (arg == L"--help" || arg == L"-h") {
            options.help = true;
        } else if (arg == L"--no-low-latency") {
            options.useLowLatency = false;
        } else if (arg == L"--exclusive") {
            options.exclusiveRender = true;
        } else if (arg == L"--exclusive-capture") {
            options.exclusiveCapture = true;
        } else if (arg == L"--exclusive-render") {
            options.exclusiveRender = true;
        } else if (arg == L"--in" || arg == L"--out" || arg == L"--seconds" ||
                   arg == L"--volume" || arg == L"--period" || arg == L"--prefill") {
            if (i + 1 >= argc) {
                micmonitor::log::Error("参数缺少取值: " + text::ToUtf8(arg));
                return false;
            }
            const std::wstring value = argv[++i];
            if (arg == L"--in") {
                if (!ParseIndex(value, options.inputIndex)) {
                    micmonitor::log::Error("无效的 --in 取值");
                    return false;
                }
            } else if (arg == L"--out") {
                if (!ParseIndex(value, options.outputIndex)) {
                    micmonitor::log::Error("无效的 --out 取值");
                    return false;
                }
            } else if (arg == L"--seconds") {
                if (!ParseNumber(value, options.seconds) || options.seconds < 0.0) {
                    micmonitor::log::Error("无效的 --seconds 取值");
                    return false;
                }
            } else if (arg == L"--period") {
                double period = 0.0;
                if (!ParseNumber(value, period) || period < 0.0 || period > 1000.0) {
                    micmonitor::log::Error("无效的 --period 取值（毫秒，0 表示引擎默认）");
                    return false;
                }
                options.periodMs = static_cast<int>(period + 0.5);
            } else if (arg == L"--prefill") {
                double prefill = 0.0;
                if (!ParseNumber(value, prefill) || prefill < 5.0 || prefill > 1000.0) {
                    micmonitor::log::Error("无效的 --prefill 取值（毫秒，5..1000）");
                    return false;
                }
                options.prefillMs = static_cast<int>(prefill + 0.5);
                options.prefillProvided = true;
            } else { // --volume
                double volume = 0.0;
                if (!ParseNumber(value, volume) || volume < 0.0 || volume > 1.0) {
                    micmonitor::log::Error("无效的 --volume 取值（0..1）");
                    return false;
                }
                options.volume = static_cast<float>(volume);
            }
        } else {
            micmonitor::log::Error("未知参数: " + text::ToUtf8(arg));
            return false;
        }
    }
    return true;
}

void PrintUsage()
{
    std::printf(
        "\n用法:\n"
        "  micmonitor                          列出音频设备\n"
        "  micmonitor --in <n> --out <m>       开启麦克风返听\n"
        "\n选项:\n"
        "  --seconds <s>   返听时长（秒），0 表示直到按键（默认 0）\n"
        "  --volume <v>    返听音量 0..1（默认 0.8）\n"
        "  --period <ms>   请求低延迟引擎周期（0=引擎默认，仅 IAudioClient3）\n"
        "  --prefill <ms>  环形缓冲预填时长（默认 40；独占模式默认 10）\n"
        "  --no-low-latency  禁用 IAudioClient3，强制回退 IAudioClient\n"
        "  --exclusive     独占输出（最低延迟；其他应用将无法用该耳机发声）\n"
        "  --exclusive-capture  实验性：独占采集（部分驱动会自动重采样导致异常）\n"
        "  --list          仅列出设备\n"
        "  --help          显示帮助\n");
}

void PrintDevices(const std::vector<DeviceInfo>& devices, EDataFlow flow,
                  const wchar_t* title)
{
    std::printf("\n=== %s ===\n", text::ToUtf8(title).c_str());

    int shown = 0;
    for (const DeviceInfo& device : devices) {
        if (device.flow != flow) {
            continue;
        }
        const std::string label = text::ToUtf8(BuildDeviceLabel(device));
        const std::string format = text::ToUtf8(DescribeMixFormat(device.mixFormat));
        std::printf("  [%d] %s", shown, label.c_str());
        if (!format.empty()) {
            std::printf("  -  %s", format.c_str());
        }
        std::printf("\n      id: %s\n", text::ToUtf8(device.id).c_str());
        ++shown;
    }
    if (shown == 0) {
        std::printf("  (无)\n");
    }
}

void PrintDefault(const AudioDeviceEnumerator& enumerator, EDataFlow flow, ERole role,
                  const char* title)
{
    const DeviceInfo* device = enumerator.DefaultDevice(flow, role);
    std::printf("%-24s %s\n", title,
                device != nullptr ? text::ToUtf8(BuildDeviceLabel(*device)).c_str() : "(无)");
}

std::string DescribeStreamMode(bool exclusive, bool usingClient3, int periodFrames,
                               int sampleRate, int bufferFrames)
{
    std::string text =
        exclusive ? "独占模式"
                  : (usingClient3 ? "IAudioClient3 低延迟" : "IAudioClient 事件驱动");
    if (periodFrames > 0 && sampleRate > 0) {
        char period[64];
        std::snprintf(period, sizeof(period), "，周期 %d 帧 (%.1f ms)", periodFrames,
                      static_cast<double>(periodFrames) * 1000.0 / sampleRate);
        text += period;
    }
    if (bufferFrames > 0) {
        text += "，设备缓冲 " + std::to_string(bufferFrames) + " 帧";
    }
    return text;
}

void PrintMeter(const EngineStats& stats)
{
    const float peak = stats.peakLevel;
    const float decibels = peak > 1e-7f ? 20.0f * std::log10(peak) : -100.0f;
    const float normalized =
        std::clamp((decibels + 60.0f) / 60.0f, 0.0f, 1.0f);

    std::string bar(30, ' ');
    const int filled = static_cast<int>(normalized * 30.0f + 0.5f);
    for (int i = 0; i < filled; ++i) {
        bar[static_cast<size_t>(i)] = '#';
    }
    const double ringMs = stats.renderSampleRate > 0
                              ? static_cast<double>(stats.ringFrames) * 1000.0 /
                                    stats.renderSampleRate
                              : 0.0;

    std::printf("\r输入电平 [%s] %6.1f dBFS  缓冲 %5.1f ms  欠载 %-8llu 溢出 %-8llu      ",
                bar.c_str(), static_cast<double>(decibels), ringMs,
                static_cast<unsigned long long>(stats.underrunFrames),
                static_cast<unsigned long long>(stats.droppedFrames));
    std::fflush(stdout);
}

int RunMonitor(const std::vector<const DeviceInfo*>& inputs,
               const std::vector<const DeviceInfo*>& outputs, const Options& options)
{
    if (options.inputIndex < 0 || options.outputIndex < 0) {
        std::printf("\n未指定 --in/--out，仅列出设备。\n");
        PrintUsage();
        return 0;
    }
    if (static_cast<size_t>(options.inputIndex) >= inputs.size()) {
        micmonitor::log::Error("输入设备索引超出范围");
        return 1;
    }
    if (static_cast<size_t>(options.outputIndex) >= outputs.size()) {
        micmonitor::log::Error("输出设备索引超出范围");
        return 1;
    }

    const DeviceInfo* input = inputs[static_cast<size_t>(options.inputIndex)];
    const DeviceInfo* output = outputs[static_cast<size_t>(options.outputIndex)];

    EngineConfig config;
    config.inputDeviceId = input->id;
    config.outputDeviceId = output->id;
    config.volume = options.volume;
    config.preferredPeriodMs = options.periodMs;
    const bool anyExclusive =
        options.exclusiveCapture || options.exclusiveRender;
    // Exclusive output: 15 ms prefill was the lowest zero-underrun target in
    // 60 s tests; 10 ms occasionally inserts a few frames of silence.
    config.prefillMs = options.prefillProvided
                           ? options.prefillMs
                           : (anyExclusive ? 15 : options.prefillMs);
    config.useLowLatency = options.useLowLatency;
    config.exclusiveCapture = options.exclusiveCapture;
    config.exclusiveRender = options.exclusiveRender;

    AudioEngine engine;
    std::wstring error;
    const auto startBegin = std::chrono::steady_clock::now();
    if (!engine.Start(config, error)) {
        micmonitor::log::Error("启动返听失败: " + text::ToUtf8(error));
        return 1;
    }
    const auto startEnd = std::chrono::steady_clock::now();

    const EngineStats initial = engine.GetStats();
    std::printf("\n返听已开启\n");
    std::printf("  输入: %s\n", text::ToUtf8(BuildDeviceLabel(*input)).c_str());
    std::printf("        格式: %s\n", text::ToUtf8(initial.inputFormat).c_str());
    std::printf("        流模式: %s\n",
                DescribeStreamMode(initial.captureExclusive,
                                   initial.captureUsingAudioClient3,
                                   initial.capturePeriodFrames,
                                   initial.captureSampleRate,
                                   initial.captureBufferFrames)
                    .c_str());
    std::printf("  输出: %s\n", text::ToUtf8(BuildDeviceLabel(*output)).c_str());
    std::printf("        格式: %s\n", text::ToUtf8(initial.outputFormat).c_str());
    std::printf("        流模式: %s\n",
                DescribeStreamMode(initial.renderExclusive,
                                   initial.renderUsingAudioClient3,
                                   initial.renderPeriodFrames,
                                   initial.renderSampleRate,
                                   initial.renderBufferFrames)
                    .c_str());
    std::printf("  音量: %.0f%%    预填: %d ms\n", options.volume * 100.0f,
                config.prefillMs);
    std::printf("\n请佩戴耳机；使用扬声器开启返听会产生啸叫。\n");
    std::printf("按任意键停止。\n\n");

    ::SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
    g_ctrlStop.store(false);

    DeviceChangeMonitor deviceChanges;
    std::wstring monitorError;
    if (!deviceChanges.Start(monitorError)) {
        micmonitor::log::Warning("设备变化监听不可用: " + text::ToUtf8(monitorError));
    }

    const auto startTime = std::chrono::steady_clock::now();
    EngineStats stats = initial;
    bool deviceLost = false;
    int recoveryAttempts = 0;

    while (true) {
        ::Sleep(100);

        for (const DeviceChangeEvent& event : deviceChanges.ConsumeEvents()) {
            const bool touchesSelection =
                !event.deviceId.empty() &&
                (event.deviceId == input->id || event.deviceId == output->id);
            switch (event.kind) {
            case DeviceChangeEvent::Kind::Removed:
                if (touchesSelection) {
                    std::printf("\n");
                    micmonitor::log::Error("所选音频设备已拔出，返听停止");
                    deviceLost = true;
                }
                break;
            case DeviceChangeEvent::Kind::StateChanged:
                if (touchesSelection && (event.newState & DEVICE_STATE_ACTIVE) == 0) {
                    std::printf("\n");
                    micmonitor::log::Error("所选音频设备已停用或断开，返听停止");
                    deviceLost = true;
                }
                break;
            case DeviceChangeEvent::Kind::DefaultChanged:
                if (event.role == eConsole) {
                    std::printf("\n");
                    micmonitor::log::Info(
                        event.flow == eRender
                            ? "系统默认输出设备已变化（当前选择保持不变）"
                            : "系统默认输入设备已变化（当前选择保持不变）");
                }
                break;
            case DeviceChangeEvent::Kind::Added:
                break;
            }
        }
        if (deviceLost) {
            break;
        }

        stats = engine.GetStats();
        if (stats.fatalHResult != 0) {
            std::printf("\n");
            micmonitor::log::Error(
                "音频流异常: " + text::ToUtf8(text::DescribeHResult(stats.fatalHResult)));
            engine.Stop();
            if (recoveryAttempts >= 1) {
                micmonitor::log::Error("自动恢复已达上限，返听停止");
                break;
            }
            ++recoveryAttempts;
            std::wstring restartError;
            if (engine.Start(config, restartError)) {
                micmonitor::log::Info("音频流已自动恢复");
                stats = engine.GetStats();
            } else {
                micmonitor::log::Error("自动恢复失败: " + text::ToUtf8(restartError));
                break;
            }
        }

        if (_kbhit()) {
            (void)_getch();
            break;
        }
        if (g_ctrlStop.load()) {
            break;
        }
        if (options.seconds > 0.0) {
            const std::chrono::duration<double> elapsed =
                std::chrono::steady_clock::now() - startTime;
            if (elapsed.count() >= options.seconds) {
                break;
            }
        }
        PrintMeter(stats);
    }

    std::printf("\n");
    const auto loopEnd = std::chrono::steady_clock::now();
    deviceChanges.Stop();
    engine.Stop();
    const auto stopEnd = std::chrono::steady_clock::now();
    ::SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);

    stats = engine.GetStats();
    std::printf("\n返听已停止\n");
    std::printf("  采集: %llu 帧    渲染: %llu 帧\n",
                static_cast<unsigned long long>(stats.capturedFrames),
                static_cast<unsigned long long>(stats.renderedFrames));
    std::printf("  欠载: %llu 帧    丢弃: %llu 帧    启动裁剪: %llu 帧\n",
                static_cast<unsigned long long>(stats.underrunFrames),
                static_cast<unsigned long long>(stats.droppedFrames),
                static_cast<unsigned long long>(stats.trimmedFrames));
    std::printf("  采集包: %llu 个    最大包: %d 帧\n",
                static_cast<unsigned long long>(stats.capturePackets),
                stats.maxCapturePacketFrames);
    if (stats.captureLastQpc > stats.captureFirstQpc &&
        stats.captureLastPosition > stats.captureFirstPosition) {
        const double hz =
            static_cast<double>(stats.captureLastPosition -
                                stats.captureFirstPosition) *
            1.0e7 / static_cast<double>(stats.captureLastQpc -
                                        stats.captureFirstQpc);
        std::printf("  采集时钟: %.1f Hz（设备位置/QPC，跨度 %.2f s）\n", hz,
                    static_cast<double>(stats.captureLastQpc -
                                        stats.captureFirstQpc) /
                        1.0e7);
    }
    if (stats.renderSampleRate > 0 && stats.minRingFrames > 0) {
        const double minMs = static_cast<double>(stats.minRingFrames) * 1000.0 /
                             stats.renderSampleRate;
        const double maxMs = static_cast<double>(stats.maxRingFrames) * 1000.0 /
                             stats.renderSampleRate;
        std::printf("  环形水位: %.1f - %.1f ms    时钟校正: %+.0f ppm\n", minMs,
                    maxMs, static_cast<double>(stats.driftCorrectionPpm));
    }
    const auto elapsedMs = [](auto from, auto to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };
    std::printf("  渲染泵: %llu 次    最后 padding: %d 帧    最大可写: %d 帧\n",
                static_cast<unsigned long long>(stats.renderPumpCalls),
                stats.renderLastPadding, stats.renderMaxAvailable);
    std::printf("  启动耗时: %.0f ms    会话: %.0f ms    停止耗时: %.0f ms\n",
                elapsedMs(startBegin, startEnd), elapsedMs(startEnd, loopEnd),
                elapsedMs(loopEnd, stopEnd));
    if (deviceLost) {
        return 1;
    }
    if (stats.fatalHResult != 0) {
        micmonitor::log::Error(
            "运行期错误: " + text::ToUtf8(text::DescribeHResult(stats.fatalHResult)));
        return 1;
    }
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    ::SetConsoleOutputCP(CP_UTF8);
    micmonitor::log::SetMinLevel(micmonitor::log::Level::Info);

    Options options;
    if (!ParseOptions(argc, argv, options)) {
        PrintUsage();
        return 1;
    }
    if (options.help) {
        PrintUsage();
        return 0;
    }

    ComApartment com;
    if (!com.Usable()) {
        micmonitor::log::Error("COM 初始化失败 (" +
                               text::ToUtf8(text::DescribeHResult(com.Result())) + ")");
        return 1;
    }

    AudioDeviceEnumerator enumerator;
    const HRESULT hr = enumerator.Refresh();
    if (FAILED(hr)) {
        micmonitor::log::Error("设备枚举失败 (" + text::ToUtf8(text::DescribeHResult(hr)) + ")");
        micmonitor::log::Error(text::ToUtf8(enumerator.LastError()));
        return 1;
    }

    const std::vector<DeviceInfo>& devices = enumerator.Devices();
    micmonitor::log::Info("共发现 " + std::to_string(devices.size()) + " 个活动音频端点");

    PrintDevices(devices, eRender, L"输出设备 (Render)");
    PrintDevices(devices, eCapture, L"输入设备 (Capture)");

    std::printf("\n=== 默认设备 ===\n");
    PrintDefault(enumerator, eRender, eConsole, "输出 / 控制台:");
    PrintDefault(enumerator, eRender, eCommunications, "输出 / 通信:");
    PrintDefault(enumerator, eCapture, eConsole, "输入 / 控制台:");
    PrintDefault(enumerator, eCapture, eCommunications, "输入 / 通信:");

    std::vector<const DeviceInfo*> inputs;
    std::vector<const DeviceInfo*> outputs;
    for (const DeviceInfo& device : devices) {
        if (device.flow == eCapture) {
            inputs.push_back(&device);
        } else if (device.flow == eRender) {
            outputs.push_back(&device);
        }
    }

    if (options.listOnly || options.inputIndex < 0 || options.outputIndex < 0) {
        PrintUsage();
        std::printf("\n");
        return 0;
    }

    const int result = RunMonitor(inputs, outputs, options);
    std::printf("\n");
    return result;
}
