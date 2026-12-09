// c++ -std=c++17 -Isrc/api -Isrc/common -Isrc/media/video/encode/openh264 tests/openh264_tuning_and_bitrate_test.cpp -o openh264-tuning-test
#include "bitrate_limits.h"
#include "openh264_tuning.h"

#include <cstdlib>
#include <iostream>

namespace {

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::cerr << "CHECK failed at line " << __LINE__ << ": " #cond << "\n"; \
      std::exit(1);                                                          \
    }                                                                        \
  } while (false)

void TestThreadCounts() {
  CHECK(minirtc::ComputeOpenH264ThreadCount(0) == 2);
  CHECK(minirtc::ComputeOpenH264ThreadCount(1) == 1);
  CHECK(minirtc::ComputeOpenH264ThreadCount(2) == 2);
  CHECK(minirtc::ComputeOpenH264ThreadCount(3) == 3);
  CHECK(minirtc::ComputeOpenH264ThreadCount(4) == 4);
  CHECK(minirtc::ComputeOpenH264ThreadCount(6) == 5);
  CHECK(minirtc::ComputeOpenH264ThreadCount(8) == 7);
  CHECK(minirtc::ComputeOpenH264ThreadCount(16) == 8);
}

void TestScreenContentTuning() {
  for (const auto pref : {
           MiniRtcVideoDegradationPreference::MaintainResolution,
           MiniRtcVideoDegradationPreference::Balanced,
           MiniRtcVideoDegradationPreference::MaintainFrameRate}) {
    const auto tuning = minirtc::ResolveOpenH264Tuning(
        MiniRtcVideoContentType::ScreenContent, pref, 2);
    CHECK(tuning.thread_count == 2);
    CHECK(tuning.slice_count == 2);
    CHECK(tuning.use_low_complexity);
    CHECK(!tuning.enable_frame_skip);
    CHECK(tuning.min_qp == 12);
    CHECK(tuning.max_qp == 32);
  }
}

void TestCameraTuningUnchanged() {
  const auto quality = minirtc::ResolveOpenH264Tuning(
      MiniRtcVideoContentType::RealtimeVideo,
      MiniRtcVideoDegradationPreference::MaintainResolution, 1);
  CHECK(quality.thread_count == 1);
  CHECK(quality.slice_count == 1);
  CHECK(!quality.use_low_complexity);
  CHECK(quality.enable_frame_skip);
  CHECK(quality.min_qp == 18);
  CHECK(quality.max_qp == 34);

  const auto fps = minirtc::ResolveOpenH264Tuning(
      MiniRtcVideoContentType::RealtimeVideo,
      MiniRtcVideoDegradationPreference::MaintainFrameRate, 4);
  CHECK(fps.thread_count == 4);
  CHECK(fps.slice_count == 4);
  CHECK(fps.use_low_complexity);
  CHECK(!fps.enable_frame_skip);
}

void TestBitrateLimits() {
  CHECK(minirtc::kDefaultMaxNetworkBitrateBps == 20'000'000);
  CHECK(minirtc::kMaxConfigurableBitrateBps == 100'000'000);
  CHECK(minirtc::kDefaultMaxEncoderBitrateBps == 100'000'000);
  CHECK(minirtc::StartingBitrates::IsValid(6'000'000));
  CHECK(minirtc::StartingBitrates::IsValid(100'000'000));
  CHECK(!minirtc::StartingBitrates::IsValid(100'000'001));
  CHECK(!minirtc::StartingBitrates::IsValid(299'999));
}

}  // namespace

int main() {
  TestThreadCounts();
  TestScreenContentTuning();
  TestCameraTuningUnchanged();
  TestBitrateLimits();
  std::cout << "openh264_tuning_and_bitrate_test: PASS\n";
  return 0;
}
