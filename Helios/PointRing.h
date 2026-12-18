#pragma once

#include <atomic>
#include <cstddef>
#include <vector>

namespace cerberus
{
    struct LaserPoint
    {
        float x = 0, y = 0;        // -1..1
        float r = 0, g = 0, b = 0; // 0..1
    };

    // Single-producer / single-consumer ring. push() drops the new point when full.
    class PointRing
    {
    public:
        // capacity is rounded up to a power of two
        explicit PointRing (size_t minCapacity)
        {
            size_t n = 2;
            while (n < minCapacity + 1) n <<= 1;
            buffer.resize (n);
            mask = n - 1;
        }

        void push (const LaserPoint& p) noexcept
        {
            const size_t h = head.load (std::memory_order_relaxed);
            const size_t next = (h + 1) & mask;
            if (next == tail.load (std::memory_order_acquire))
                return;
            buffer[h] = p;
            head.store (next, std::memory_order_release);
        }

        int pop (LaserPoint* dst, int maxPoints) noexcept
        {
            size_t t = tail.load (std::memory_order_relaxed);
            const size_t h = head.load (std::memory_order_acquire);
            int n = 0;
            while (t != h && n < maxPoints)
            {
                dst[n++] = buffer[t];
                t = (t + 1) & mask;
            }
            tail.store (t, std::memory_order_release);
            return n;
        }

        int available() const noexcept
        {
            return (int) ((head.load (std::memory_order_acquire) - tail.load (std::memory_order_acquire)) & mask);
        }

    private:
        std::vector<LaserPoint> buffer;
        size_t mask = 0;
        std::atomic<size_t> head { 0 }, tail { 0 };
    };
}
