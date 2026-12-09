#ifndef MINIRTC_OPENH264_TUNING_H_
#define MINIRTC_OPENH264_TUNING_H_

#include <algorithm>

#include "minirtc.h"

namespace minirtc {

struct OpenH264TuningParams {
  int thread_count = 1;
  int slice_count = 1;
  bool use_low_complexity = false;
  bool enable_frame_skip = true;
  int min_qp = 18;
  int max_qp = 34;
};

inline int ComputeOpenH264ThreadCount(unsigned int hardware_threads) {
  if (hardware_threads == 0) {
    return 2;
  }
  if (hardware_threads <= 4) {
    return static_cast<int>(hardware_threads);
  }
  return std::min<int>(static_cast<int>(hardware_threads) - 1, 8);
}

inline OpenH264TuningParams ResolveOpenH264Tuning(
    MiniRtcVideoContentType content_type,
    MiniRtcVideoDegradationPreference preference,
    unsigned int hardware_threads) {
  OpenH264TuningParams params;
  params.thread_count = ComputeOpenH264ThreadCount(hardware_threads);
  params.slice_count = params.thread_count > 1 ? params.thread_count : 1;

  if (content_type == MiniRtcVideoContentType::ScreenContent) {
    // Software encoding of desktop frames on low-core VMs (2-4 vCPU) is
    // heavily CPU-bound under MEDIUM_COMPLEXITY and drops erratically when
    // OpenH264 skips frames on top of MiniRTC's own admission/pacer control.
    params.use_low_complexity = true;
    params.enable_frame_skip = false;
    params.min_qp = 12;
    params.max_qp = 32;
    return params;
  }

  params.use_low_complexity =
      preference == MiniRtcVideoDegradationPreference::MaintainFrameRate;
  params.enable_frame_skip =
      preference != MiniRtcVideoDegradationPreference::MaintainFrameRate;
  params.min_qp = 18;
  params.max_qp = 34;
  return params;
}

}  // namespace minirtc

#endif  // MINIRTC_OPENH264_TUNING_H_
