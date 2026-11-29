#include "android_video_decoder.h"

#include "dav1d/dav1d_av1_decoder.h"
#include "log.h"
#include "openh264/openh264_decoder.h"

namespace minirtc {

AndroidVideoDecoder::AndroidVideoDecoder(std::shared_ptr<SystemClock> clock,
                                         VideoCodecType type,
                                         bool native_video_output)
    : clock_(std::move(clock)),
      type_(type),
      native_video_output_(native_video_output),
      hardware_(clock_, type_, AndroidMediaCodec::Mode::Decoder,
                native_video_output_) {}

int AndroidVideoDecoder::Init() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (initialized_) return -1;
  if (hardware_.InitDecoder() != 0 && Fallback("no hardware component") != 0)
    return -1;
  initialized_ = true;
  return 0;
}

int AndroidVideoDecoder::Fallback(const char* reason) {
  LOG_WARN("MediaCodec decoder fallback ({}): {}",
           type_ == VideoCodecType::H264 ? "H.264" : "AV1", reason);
  hardware_.Stop();
  if (type_ == VideoCodecType::H264)
    software_ = std::make_unique<OpenH264Decoder>(clock_, native_video_output_);
  else
    software_ = std::make_unique<Dav1dAv1Decoder>(clock_, native_video_output_);
  if (software_->Init() != 0) {
    software_.reset();
    return -1;
  }
  return 0;
}

namespace {
// Re-request a key frame at this interval while waiting for one.
constexpr int64_t kSyncRequestIntervalMs = 300;
// Only a component that produced nothing for this long counts as stalled;
// a hardware decoder that is merely behind must not drop to software.
constexpr int64_t kHardwareStallUs = 2000000;
}  // namespace

int AndroidVideoDecoder::WaitForSyncFrame(const char* reason) {
  if (!waiting_for_sync_)
    LOG_WARN("MediaCodec decoder skipping to the next key frame: {}", reason);
  waiting_for_sync_ = true;
  last_sync_request_ms_ = clock_->CurrentTimeMs();
  return -1;
}

void AndroidVideoDecoder::RecoverAtKeyFrame() {
  std::lock_guard lock(mutex_);
  if (software_) return;
  const int64_t last_output = hardware_.LastOutputUs();
  if (last_output != 0 &&
      clock_->CurrentTimeUs() - last_output < kHardwareStallUs) {
    // Still producing pictures, just behind: catch up at the next key frame.
    WaitForSyncFrame("decoder backlog");
  } else if (Fallback("hardware decoder stopped producing frames") == 0) {
    WaitForSyncFrame("switched to software decoding");
  } else {
    return;
  }
  // This path cannot report -1 itself; let the next delta request the key frame.
  last_sync_request_ms_ = 0;
}

int AndroidVideoDecoder::Decode(
    std::unique_ptr<ReceivedFrame> frame,
    std::function<void(const DecodedFrame*)> callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_ || !frame || !frame->Buffer() || !frame->Size() ||
      frame->Size() > 8 * 1024 * 1024)
    return -1;
  const bool sync = AndroidMediaCodec::IsSyncFrame(
      type_, frame->Buffer(), frame->Size());
  if (waiting_for_sync_) {
    if (!sync) {
      // Keep the last good picture on screen rather than decoding deltas
      // whose reference pictures are gone.
      const int64_t now_ms = clock_->CurrentTimeMs();
      if (now_ms - last_sync_request_ms_ < kSyncRequestIntervalMs) return 0;
      last_sync_request_ms_ = now_ms;
      return -1;
    }
    waiting_for_sync_ = false;
  }
  if (software_)
    return software_->Decode(std::move(frame), std::move(callback));
  const auto result = hardware_.Decode(*frame, callback);
  if (result == AndroidMediaCodec::Result::Ok) return 0;
  if (result == AndroidMediaCodec::Result::Busy)
    return WaitForSyncFrame("input queue full");
  if (result == AndroidMediaCodec::Result::InvalidInput ||
      result == AndroidMediaCodec::Result::NeedKeyFrame)
    return -1;
  if (Fallback(result == AndroidMediaCodec::Result::ConfigureFailed
                   ? "unsupported stream size or configure failure"
                   : "input/output/Surface error or stalled component") != 0)
    return -1;
  // Software cannot reuse the abandoned hardware reference pictures. A sync
  // frame decodes cleanly; otherwise wait for one instead of showing garbage.
  if (sync) return software_->Decode(std::move(frame), std::move(callback));
  return WaitForSyncFrame("switched to software decoding");
}

int AndroidVideoDecoder::GetResolution(int* width, int* height) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!width || !height) return -1;
  return software_ ? software_->GetResolution(width, height)
                   : hardware_.GetResolution(width, height);
}

std::string AndroidVideoDecoder::GetDecoderName() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return software_ ? software_->GetDecoderName() : hardware_.GetName();
}

}  // namespace minirtc
