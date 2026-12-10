// Unit tests for the SPSC float ring buffer.

#include "audio/RingBuffer.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace {

int g_failures = 0;

void Check(bool condition, const char* name)
{
    if (condition) {
        std::printf("[ OK ] %s\n", name);
    } else {
        ++g_failures;
        std::printf("[FAIL] %s\n", name);
    }
}

} // namespace

int main()
{
    using micmonitor::FloatRingBuffer;

    FloatRingBuffer ring;
    Check(ring.Init(7, 2), "Init accepts a non power-of-two capacity");
    Check(ring.CapacityFrames() == 8, "capacity is rounded up to a power of two");
    Check(ring.Channels() == 2, "channel count is stored");
    Check(ring.ReadableFrames() == 0 && ring.WritableFrames() == 8,
          "new buffer is empty");

    // Fill and overflow.
    float frames[16]{};
    for (int i = 0; i < 8; ++i) {
        frames[i * 2] = static_cast<float>(i);
        frames[i * 2 + 1] = static_cast<float>(-i);
    }
    Check(ring.Push(frames, 8) == 8, "Push fills the buffer");
    Check(ring.WritableFrames() == 0, "buffer is full");
    Check(ring.Push(frames, 1) == 0, "Push fails when full");

    // Drain half, refill with wraparound data, verify ordering.
    float drained[16]{};
    Check(ring.Pop(drained, 4) == 4, "Pop reads half of the buffer");
    Check(drained[0] == 0.0f && drained[6] == 3.0f && drained[7] == -3.0f,
          "Pop preserves interleaved order");

    float wrap[8]{};
    for (int i = 0; i < 4; ++i) {
        wrap[i * 2] = static_cast<float>(100 + i);
        wrap[i * 2 + 1] = static_cast<float>(-100 - i);
    }
    Check(ring.Push(wrap, 4) == 4, "Push wraps around the end of the storage");

    float all[16]{};
    Check(ring.Pop(all, 8) == 8, "Pop retrieves wrapped data");
    Check(all[0] == 4.0f && all[7] == -7.0f, "wrapped pop keeps old data order");
    Check(all[8] == 100.0f && all[15] == -103.0f, "wrapped pop keeps new data order");

    // Partial operations.
    Check(ring.Push(frames, 6) == 6, "Push partial fill");
    Check(ring.Pop(all, 2) == 2, "Pop partial");
    Check(ring.WritableFrames() == 4, "free count reflects reads");
    ring.Reset();
    Check(ring.ReadableFrames() == 0, "Reset empties the buffer");

    // Realtime pattern: one producer, one consumer, small buffer to force wrap.
    {
        FloatRingBuffer spsc;
        constexpr uint32_t kTotalFrames = 200000;
        Check(spsc.Init(1024, 1), "SPSC buffer init");

        std::atomic<bool> producerDone{false};
        std::atomic<bool> consumerFailed{false};

        std::thread producer([&]() {
            uint32_t value = 0;
            while (value < kTotalFrames && !consumerFailed.load(std::memory_order_relaxed)) {
                if (spsc.WritableFrames() == 0) {
                    std::this_thread::yield();
                    continue;
                }
                const float frame = static_cast<float>(value);
                if (spsc.Push(&frame, 1) == 1) {
                    ++value;
                }
            }
            producerDone.store(true);
        });

        uint32_t expected = 0;
        bool inOrder = true;
        float buffer[256];
        while (expected < kTotalFrames && !consumerFailed.load(std::memory_order_relaxed)) {
            const size_t count = spsc.Pop(buffer, 256);
            if (count == 0) {
                std::this_thread::yield();
                continue;
            }
            for (size_t i = 0; i < count; ++i) {
                if (buffer[i] != static_cast<float>(expected)) {
                    inOrder = false;
                    consumerFailed.store(true, std::memory_order_relaxed);
                    break;
                }
                ++expected;
            }
            if (!inOrder) {
                break;
            }
        }
        producer.join();
        Check(inOrder && expected == kTotalFrames && producerDone.load(),
              "SPSC transfer keeps strict order across threads");
    }

    if (g_failures == 0) {
        std::printf("\nAll ring buffer tests passed.\n");
        return 0;
    }
    std::printf("\n%d ring buffer test(s) failed.\n", g_failures);
    return 1;
}
