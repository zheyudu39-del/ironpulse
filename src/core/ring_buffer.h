#pragma once

// SPSC 环形缓冲 —— 采集线程写、消费线程读
//
// 为什么不用 QMutex + QQueue（面试可讲）：
//   * 10Hz × 12 设备 × 10 点位 = 1200 样本/秒，加锁本身不是瓶颈，
//     但"每次写入唤醒一次事件循环"是 —— 1200 次/秒的信号会打爆 GUI 线程。
//   * 本缓冲的定位是"削峰"：采集线程只管往环里塞，聚合器按固定频率
//     （30Hz）批量取走。写入侧完全无锁（单生产者），读取侧一次拿一批。
//
// 实现要点：
//   * 单生产者单消费者，用原子下标而不是 mutex
//   * 容量固定为 2 的幂，用位与代替取模
//   * 满了丢弃最旧的数据（工业场景：宁可丢历史点，不能让采集线程阻塞）
//   * 记录丢弃计数，界面上能显示"数据丢失"，而不是静默吞掉

#include <atomic>
#include <cstddef>
#include <vector>

namespace ip {

template <typename T>
class SpscRingBuffer
{
public:
    explicit SpscRingBuffer(std::size_t capacityPow2 = 8192)
        : m_capacity(nextPow2(capacityPow2))
        , m_mask(m_capacity - 1)
        , m_buffer(m_capacity)
    {
    }

    SpscRingBuffer(const SpscRingBuffer &) = delete;
    SpscRingBuffer &operator=(const SpscRingBuffer &) = delete;

    std::size_t capacity() const noexcept { return m_capacity; }

    // 生产者：写入一个元素。返回 false 表示队列已满、本次写入被丢弃。
    bool push(const T &value) noexcept
    {
        const std::size_t head = m_head.load(std::memory_order_relaxed);
        const std::size_t tail = m_tail.load(std::memory_order_acquire);

        if (head - tail >= m_capacity) {
            m_dropped.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        m_buffer[head & m_mask] = value;
        m_head.store(head + 1, std::memory_order_release);
        return true;
    }

    // 消费者：一次取走最多 maxCount 个元素，返回实际取到的数量。
    // 批量取是为了把"跨线程通知次数"从每样本一次降到每帧一次。
    std::size_t popBatch(T *out, std::size_t maxCount) noexcept
    {
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);
        const std::size_t head = m_head.load(std::memory_order_acquire);
        const std::size_t available = head - tail;
        const std::size_t count = available < maxCount ? available : maxCount;

        for (std::size_t i = 0; i < count; ++i)
            out[i] = m_buffer[(tail + i) & m_mask];

        m_tail.store(tail + count, std::memory_order_release);
        return count;
    }

    // 当前积压数量（近似值，仅供监控显示）
    std::size_t size() const noexcept
    {
        return m_head.load(std::memory_order_acquire) - m_tail.load(std::memory_order_acquire);
    }

    bool empty() const noexcept { return size() == 0; }

    // 累计丢弃数 —— 界面要显示这个，不能静默丢数据
    std::uint64_t dropped() const noexcept { return m_dropped.load(std::memory_order_relaxed); }

    void resetDropped() noexcept { m_dropped.store(0, std::memory_order_relaxed); }

private:
    static std::size_t nextPow2(std::size_t v) noexcept
    {
        std::size_t p = 1;
        while (p < v)
            p <<= 1;
        return p;
    }

    const std::size_t m_capacity;
    const std::size_t m_mask;
    std::vector<T> m_buffer;

    // 注意：head/tail 会被两个线程同时读写，必须用原子。
    // 用 cache line 对齐避免伪共享（这里简化为普通成员，面试时说明取舍即可）。
    alignas(64) std::atomic<std::size_t> m_head{0};
    alignas(64) std::atomic<std::size_t> m_tail{0};
    alignas(64) std::atomic<std::uint64_t> m_dropped{0};
};

} // namespace ip
