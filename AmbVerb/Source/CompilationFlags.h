#pragma once

inline constexpr int MinAmbisonicsOrder = 1;
inline constexpr int MaxAmbisonicsOrder = 7; // JUCE's highest named ACN layout
inline constexpr int ReferenceOrder = 3;

constexpr int channelCountForOrder(int order) noexcept
{
    return (order + 1) * (order + 1);
}

#ifndef AMBVERB_DSP_WORKERS
 #define AMBVERB_DSP_WORKERS 0
#endif

inline constexpr int MaxAmbisonicsChannels = channelCountForOrder(MaxAmbisonicsOrder);

#if defined(AMBVERB_STEREO_COMPATIBILITY) || !defined(AMBVERB_DEFAULT_ORDER)
inline constexpr int DefaultAmbisonicsOrder = ReferenceOrder;
#else
inline constexpr int DefaultAmbisonicsOrder = AMBVERB_DEFAULT_ORDER;
#endif
static_assert(DefaultAmbisonicsOrder >= MinAmbisonicsOrder
              && DefaultAmbisonicsOrder <= MaxAmbisonicsOrder);

constexpr int delayLineCount(int channels) noexcept
{
    return channels <= 16 ? 16 : channels <= 32 ? 32 : 64;
}

inline constexpr int Qmin = 200;
inline constexpr int Qmax = 400;
inline constexpr int MinRoomsize = 1000;
inline constexpr int MaxRoomsize = 2000;
inline constexpr float WindowStartsAt_xRoomsize = 2.5f;
inline constexpr float WindowEndsAt_xRoomsize = 0.3f;
inline constexpr float Qx = 1.9f;
inline constexpr float Qy = 1.3f;
inline constexpr int Trunc = 8;

inline int reflectionSpacing(float roomSize) noexcept
{
    return static_cast<int>(Qmin + (roomSize - MinRoomsize)
        / static_cast<float>(MaxRoomsize - MinRoomsize) * (Qmax - Qmin));
}

inline int reflectionLength(int q) noexcept
{
    return static_cast<int>(static_cast<float>(q) * (1.0f + Qx + Qy) * Trunc);
}

inline int wetOnset(float roomSize) noexcept
{
    return static_cast<int>(WindowStartsAt_xRoomsize * roomSize);
}

inline constexpr int DirectLead = 100;

// The last sample of the raised-cosine fade has full gain. On the
// reference layout the historical correction stops after 129 blocks.
struct ReturnWindow
{
    int start, end, length;
    int fullLevel() const noexcept { return length < end ? length : end - 1; }
};

inline ReturnWindow returnWindow(float roomSize, int lines) noexcept
{
    const int start = wetOnset(roomSize);
    const int end = static_cast<int>(static_cast<float>(start)
        + static_cast<float>(reflectionLength(reflectionSpacing(roomSize))) * WindowEndsAt_xRoomsize);
    return { start, end, lines == 16 && end > 129 * 64 ? 129 * 64 : end };
}

// Pick the larger FFT once at least 80% of a second frame fits inside
// the shortest pre-delay at this Q. The room parameter is quantised to
// samples and spacing Q first occurs at room size 5*Q.
constexpr int earlyPartitionSize(int q) noexcept { return q >= 300 ? 2048 : 1024; }
constexpr int earlyWorkWindow(int q) noexcept
{
    const int frame = earlyPartitionSize(q);
    const int available = 25 * q / 2 - frame;
    return available < frame ? available : frame;
}

// The earliest possible return is the shortest delay, bounded below
// by roomSize * rate / 44100. Leave two frames before that return.
inline int correctionPartitionSize(double rate, float roomSize) noexcept
{
    const int first = static_cast<int>(roomSize * rate / 44100.0);
    int period = 64;
    while (period < 1024 && 4 * period <= first)
        period *= 2;
    return period;
}
inline constexpr int MaxChunkSize = 1024;
inline constexpr int DelayBufferSize = 8192;
static_assert(DelayBufferSize >= MaxChunkSize + MaxRoomsize * WindowStartsAt_xRoomsize);
static_assert(2 * earlyPartitionSize(Qmin) <= MinRoomsize * WindowStartsAt_xRoomsize);
static_assert(earlyPartitionSize(300) + earlyWorkWindow(300) <= 1500 * WindowStartsAt_xRoomsize);
