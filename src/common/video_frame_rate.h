#ifndef MINIRTC_VIDEO_FRAME_RATE_H_
#define MINIRTC_VIDEO_FRAME_RATE_H_

namespace minirtc {

// Live video frame rates accepted on the public API and over the wire.
// 30/60 are the legacy values; 90/120/144 serve high-refresh hosts.
inline constexpr int kSupportedVideoFrameRates[] = {30, 60, 90, 120, 144};
inline constexpr int kMaxVideoFrameRate = 144;

inline constexpr bool IsSupportedVideoFrameRate(int frame_rate) {
  for (int supported : kSupportedVideoFrameRates) {
    if (supported == frame_rate) return true;
  }
  return false;
}

// Maps any requested rate to a supported one. Legacy behaviour is preserved:
// 30 stays 30 and every other value up to 60 becomes 60. Higher requests snap
// down to the nearest supported rate, capped at kMaxVideoFrameRate.
inline constexpr int NormalizeVideoFrameRate(int frame_rate) {
  if (frame_rate == 30) return 30;
  if (frame_rate <= 60) return 60;
  int normalized = 60;
  for (int supported : kSupportedVideoFrameRates) {
    if (supported <= frame_rate) normalized = supported;
  }
  return normalized;
}

}  // namespace minirtc

#endif  // MINIRTC_VIDEO_FRAME_RATE_H_
