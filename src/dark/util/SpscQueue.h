#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <optional>

namespace dark
{

/**
    Fixed-capacity, lock-free single-producer single-consumer queue of small copyable items. push() and pop()
    never allocate or block. (Usable capacity is Capacity - 1.)
*/
template <typename T, int Capacity>
class SpscQueue
{
public:
    /** Producer thread. Returns false when full. */
    bool push(const T& item) noexcept
    {
        const auto scope = fifo.write(1);

        if (scope.blockSize1 > 0)
            items[(size_t) scope.startIndex1] = item;
        else if (scope.blockSize2 > 0)
            items[(size_t) scope.startIndex2] = item;
        else
            return false;

        return true;
    }

    /** Consumer thread. */
    std::optional<T> pop() noexcept
    {
        const auto scope = fifo.read(1);

        if (scope.blockSize1 > 0)
            return items[(size_t) scope.startIndex1];

        if (scope.blockSize2 > 0)
            return items[(size_t) scope.startIndex2];

        return std::nullopt;
    }

    /** Consumer thread: every item waiting, in order. */
    template <typename Fn>
    int popAll(Fn&& fn)
    {
        int n = 0;

        while (auto item = pop())
        {
            fn(*item);
            ++n;
        }

        return n;
    }

    bool isEmpty() const noexcept { return fifo.getNumReady() == 0; }
    int size() const noexcept { return fifo.getNumReady(); }

    /** Only while neither thread is using it. */
    void clear() noexcept { fifo.reset(); }

private:
    juce::AbstractFifo fifo { Capacity };
    std::array<T, (size_t) Capacity> items {};
};

} // namespace dark
