// Text size stops: 5 stops, the default (100%) exactly in the middle, two below and two above.
#pragma once

namespace textsize {

constexpr int kStops[] = {70, 85, 100, 125, 150};
constexpr int kCount = 5;
constexpr int kDefault = 100;
constexpr int kDefaultIndex = 2;   // the middle stop

// A saved percent as a stop: 175% and 200% (older versions) load as 150%; anything else that is not a stop
// (a damaged file) loads as the default.
inline int Normalize(int percent) {
    for (int i = 0; i < kCount; ++i)
        if (kStops[i] == percent) return percent;
    return percent > kStops[kCount - 1] && percent <= 200 ? kStops[kCount - 1] : kDefault;
}

inline int IndexOf(int percent) {
    for (int i = 0; i < kCount; ++i)
        if (kStops[i] == percent) return i;
    return kDefaultIndex;
}

// The stop nearest to a position along the track, 0 (left end) to 1 (right end).
inline int StopAt(float fraction) {
    const float f = fraction < 0.f ? 0.f : fraction > 1.f ? 1.f : fraction;
    return (int)(f * (kCount - 1) + 0.5f);
}

}  // namespace textsize
