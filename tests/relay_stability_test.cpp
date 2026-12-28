// Standalone unit test for relay QoS stability, ALR overuse backoff floor,
// and desktop resolution floor consistency.
#include <cstdlib>
#include <iostream>
#include <vector>

#include "aimd_rate_control.h"
#include "probe_controller.h"
#include "relay_qos_config.h"
#include "resolution_adapter.h"

namespace {

using namespace minirtc;
using namespace minirtc::webrtc;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::cerr << "CHECK failed at line " << __LINE__ << ": " #cond << "\n"; \
      std::exit(1);                                                          \
    }                                                                        \
  } while (false)

void TestRelayQosConfigDefaultsAndUpstream() {
  const RelayQosConfig relay{};
  CHECK(relay.first_probe_scale == 1.5);
  CHECK(relay.alr_probe_scale == 1.25);
  CHECK(relay.alr_probing_interval_ms == 15000);
  CHECK(relay.further_probe_scale == 1.35);
  CHECK(relay.alr_overuse_backoff_floor == 0.70);

  const RelayQosConfig upstream = RelayQosConfig::Upstream();
  CHECK(upstream.first_probe_scale == 3.0);
  CHECK(upstream.second_probe_scale == 6.0);
  CHECK(upstream.alr_probe_scale == 2.0);
  CHECK(upstream.alr_probing_interval_ms == 5000);
  CHECK(upstream.alr_overuse_backoff_floor == 0.0);
}

void TestPostAdoptionProbeFailureInAlr() {
  ProbeController controller(/*require_video=*/false, RelayQosConfig{});
  controller.SetRelayPath(true);
  controller.EnablePeriodicAlrProbing(true);

  NetworkAvailability avail;
  avail.at_time = Timestamp::Millis(0);
  avail.network_available = true;
  CHECK(controller.OnNetworkAvailability(avail).empty());

  auto startup_probes = controller.SetBitrates(
      DataRate::KilobitsPerSec(300), DataRate::KilobitsPerSec(6000),
      DataRate::KilobitsPerSec(20000), Timestamp::Millis(100));
  CHECK(startup_probes.size() == 1);
  CHECK(startup_probes[0].target_data_rate == DataRate::KilobitsPerSec(9000));
  const int probe_id = startup_probes[0].id;

  controller.OnProbeSent(probe_id, Timestamp::Millis(100));
  controller.OnTransportFeedback(Timestamp::Millis(300), TimeDelta::Millis(40));
  controller.OnProbeResult(probe_id, 1.0);
  CHECK(controller.IsProbeResultReady(probe_id, Timestamp::Millis(300)));
  controller.OnProbeResultAdopted(probe_id, Timestamp::Millis(300),
                                  DataRate::KilobitsPerSec(9000));
  CHECK(controller
            .SetEstimatedBitrate(DataRate::KilobitsPerSec(9000),
                                 BandwidthLimitedCause::kDelayBasedLimited,
                                 Timestamp::Millis(300))
            .empty());

  // Simulate brief delay overuse in ALR on in-flight tail packets
  // (latest_send_time <= adopted_at) slashing bitrate below 75% of 9 Mbps.
  controller.SetAlrStartTime(Timestamp::Millis(320));
  controller.OnTransportFeedback(Timestamp::Millis(360), TimeDelta::Millis(60));
  controller.OnProbeHealthFeedback(
      Timestamp::Millis(360), Timestamp::Millis(290),
      DataRate::KilobitsPerSec(6300), /*delay_overuse=*/true, /*in_alr=*/true,
      DataSize::Bytes(1200));
  CHECK(controller
            .SetEstimatedBitrate(
                DataRate::KilobitsPerSec(6300),
                BandwidthLimitedCause::kDelayBasedLimitedDelayIncreased,
                Timestamp::Millis(360))
            .empty());

  // Return to normal delay state; backoff must block immediate RequestProbe
  // and ALR probes for failed_probe_backoff_ms (15000 ms).
  CHECK(controller
            .SetEstimatedBitrate(DataRate::KilobitsPerSec(6300),
                                 BandwidthLimitedCause::kDelayBasedLimited,
                                 Timestamp::Millis(500))
            .empty());
  CHECK(controller.RequestProbe(Timestamp::Millis(500)).empty());
  controller.OnTransportFeedback(Timestamp::Millis(6000), TimeDelta::Millis(40));
  CHECK(controller.Process(Timestamp::Millis(6000)).empty());
  controller.OnTransportFeedback(Timestamp::Millis(15000),
                                 TimeDelta::Millis(40));
  CHECK(controller.Process(Timestamp::Millis(15000)).empty());

  // After 15s backoff expires (360 + 15000 = 15360), a single modest 1.2x
  // recovery probe is allowed.
  controller.OnTransportFeedback(Timestamp::Millis(15500),
                                 TimeDelta::Millis(40));
  auto recovery = controller.Process(Timestamp::Millis(15500));
  CHECK(recovery.size() == 1);
  CHECK(recovery[0].target_data_rate == DataRate::KilobitsPerSec(7560));
}

void TestUnadoptedProbeDelayCongestionBackoff() {
  ProbeController controller(/*require_video=*/false, RelayQosConfig{});
  controller.SetRelayPath(true);
  controller.EnablePeriodicAlrProbing(true);

  NetworkAvailability avail;
  avail.at_time = Timestamp::Millis(0);
  avail.network_available = true;
  CHECK(controller.OnNetworkAvailability(avail).empty());

  auto startup_probes = controller.SetBitrates(
      DataRate::KilobitsPerSec(300), DataRate::KilobitsPerSec(6000),
      DataRate::KilobitsPerSec(20000), Timestamp::Millis(100));
  CHECK(startup_probes.size() == 1);
  controller.OnProbeSent(startup_probes[0].id, Timestamp::Millis(100));

  // Probe never adopted; instead delay overuse drops bitrate by 30% within the
  // probe wait window (no 10% packet loss).
  controller.OnTransportFeedback(Timestamp::Millis(250), TimeDelta::Millis(80));
  CHECK(controller
            .SetEstimatedBitrate(
                DataRate::KilobitsPerSec(4200),
                BandwidthLimitedCause::kDelayBasedLimitedDelayIncreased,
                Timestamp::Millis(250))
            .empty());

  // Return to normal delay state. Startup retry and RequestProbe must both be
  // blocked during the 15s failure backoff.
  controller.OnTransportFeedback(Timestamp::Millis(2000),
                                 TimeDelta::Millis(40));
  CHECK(controller
            .SetEstimatedBitrate(DataRate::KilobitsPerSec(4200),
                                 BandwidthLimitedCause::kDelayBasedLimited,
                                 Timestamp::Millis(2000))
            .empty());
  CHECK(controller.Process(Timestamp::Millis(2000)).empty());
  CHECK(controller.RequestProbe(Timestamp::Millis(2000)).empty());
}

void TestRelayAlrProbingInterval() {
  ProbeController controller(/*require_video=*/false, RelayQosConfig{});
  controller.SetRelayPath(true);
  controller.EnablePeriodicAlrProbing(true);

  NetworkAvailability avail;
  avail.at_time = Timestamp::Millis(0);
  avail.network_available = true;
  CHECK(controller.OnNetworkAvailability(avail).empty());

  auto startup_probes = controller.SetBitrates(
      DataRate::KilobitsPerSec(300), DataRate::KilobitsPerSec(4000),
      DataRate::KilobitsPerSec(20000), Timestamp::Millis(100));
  CHECK(startup_probes.size() == 1);
  controller.OnProbeSent(startup_probes[0].id, Timestamp::Millis(100));
  // Let startup probe time out cleanly without congestion.
  controller.OnTransportFeedback(Timestamp::Millis(2000),
                                 TimeDelta::Millis(30));
  controller.SetAlrStartTime(Timestamp::Millis(2000));
  // Consume startup retries by adopting a probe first so we specifically test
  // steady-state ALR probing interval.
  controller.OnProbeResult(startup_probes[0].id, 1.0);
  controller.OnProbeResultAdopted(startup_probes[0].id, Timestamp::Millis(200),
                                  DataRate::KilobitsPerSec(4000));
  CHECK(controller
            .SetEstimatedBitrate(DataRate::KilobitsPerSec(4000),
                                 BandwidthLimitedCause::kDelayBasedLimited,
                                 Timestamp::Millis(200))
            .empty());
  controller.SetAlrStartTime(Timestamp::Millis(200));

  // Advance past probe wait time (kProbingComplete) and verify no ALR probe at
  // 5s or 10s.
  CHECK(controller.Process(Timestamp::Millis(2000)).empty());
  CHECK(controller.Process(Timestamp::Millis(6000)).empty());
  CHECK(controller.Process(Timestamp::Millis(12000)).empty());

  // At 15.3s (15s after ALR start / last probe), ALR probe fires at 1.25x.
  auto alr_probes = controller.Process(Timestamp::Millis(15300));
  CHECK(alr_probes.size() == 1);
  CHECK(alr_probes[0].target_data_rate == DataRate::KilobitsPerSec(5000));
}

void TestAimdAlrOveruseBackoffFloor() {
  // Relay path with 0.70 ALR backoff floor.
  AimdRateControl relay_rc(/*send_side=*/true);
  relay_rc.SetMinBitrate(DataRate::KilobitsPerSec(300));
  relay_rc.SetStartBitrate(DataRate::KilobitsPerSec(6000));
  relay_rc.SetRtt(TimeDelta::Millis(50));
  relay_rc.SetAlrBackoffFloor(0.70);
  relay_rc.SetInApplicationLimitedRegion(true);

  const RateControlInput sparse_overuse(BandwidthUsage::kBwOverusing,
                                        DataRate::KilobitsPerSec(500));
  const DataRate after_first =
      relay_rc.Update(sparse_overuse, Timestamp::Millis(1000));
  CHECK(after_first == DataRate::KilobitsPerSec(4200));

  // Must respect RTT interval (50 ms) in ALR rather than collapsing on every
  // feedback packet when sparse throughput < 0.5 * estimate.
  CHECK(!relay_rc.TimeToReduceFurther(Timestamp::Millis(1010),
                                      DataRate::KilobitsPerSec(500)));
  CHECK(relay_rc.TimeToReduceFurther(Timestamp::Millis(1050),
                                     DataRate::KilobitsPerSec(500)));

  // Sustained congestion over another RTT continues decaying smoothly.
  const DataRate after_second =
      relay_rc.Update(sparse_overuse, Timestamp::Millis(1050));
  CHECK(after_second == DataRate::KilobitsPerSec(2940));

  // Leaving ALR immediately applies standard throughput-based backoff.
  relay_rc.SetInApplicationLimitedRegion(false);
  const DataRate after_non_alr =
      relay_rc.Update(sparse_overuse, Timestamp::Millis(1100));
  CHECK(after_non_alr < DataRate::KilobitsPerSec(500));

  // Direct path (floor = 0.0) retains exact upstream behavior.
  AimdRateControl direct_rc(/*send_side=*/true);
  direct_rc.SetMinBitrate(DataRate::KilobitsPerSec(300));
  direct_rc.SetStartBitrate(DataRate::KilobitsPerSec(6000));
  direct_rc.SetRtt(TimeDelta::Millis(50));
  direct_rc.SetInApplicationLimitedRegion(true);
  const DataRate direct_after =
      direct_rc.Update(sparse_overuse, Timestamp::Millis(1000));
  CHECK(direct_after < DataRate::KilobitsPerSec(500));
}

void TestResolutionAdapterFloorConsistency() {
  int width = 0;
  int height = 0;

  // ScreenContent + Balanced must floor at 720p on low bitrate.
  ResolutionAdapter balanced(
      MiniRtcVideoQualityHigh, 60, MiniRtcVideoContentType::ScreenContent,
      MiniRtcVideoDegradationPreference::Balanced);
  CHECK(balanced.GetResolution(1'000'000, 1920, 1080, &width, &height) == 0);
  CHECK(width == 1280 && height == 720);

  // Non-strict-aspect 1366x768 with Low quality / Balanced must still succeed.
  ResolutionAdapter balanced_low(
      MiniRtcVideoQualityLow, 60, MiniRtcVideoContentType::ScreenContent,
      MiniRtcVideoDegradationPreference::Balanced);
  CHECK(balanced_low.GetResolution(800'000, 1366, 768, &width, &height) == 0);
  CHECK(width >= 1200 && height >= 680 && width % 2 == 0 && height % 2 == 0);

  // ScreenContent + MaintainFrameRate must floor at 540p.
  ResolutionAdapter fps_mode(
      MiniRtcVideoQualityHigh, 60, MiniRtcVideoContentType::ScreenContent,
      MiniRtcVideoDegradationPreference::MaintainFrameRate);
  CHECK(fps_mode.GetResolution(500'000, 1920, 1080, &width, &height) == 0);
  CHECK(width == 960 && height == 540);

  // ScreenContent + MaintainResolution stays at native 1080p.
  ResolutionAdapter quality_mode(
      MiniRtcVideoQualityHigh, 60, MiniRtcVideoContentType::ScreenContent,
      MiniRtcVideoDegradationPreference::MaintainResolution);
  CHECK(quality_mode.GetResolution(500'000, 1920, 1080, &width, &height) == 0);
  CHECK(width == 1920 && height == 1080);

  // RealtimeVideo (camera) can still scale down below 540p.
  ResolutionAdapter camera(
      MiniRtcVideoQualityHigh, 30, MiniRtcVideoContentType::RealtimeVideo,
      MiniRtcVideoDegradationPreference::Balanced);
  CHECK(camera.GetResolution(200'000, 1920, 1080, &width, &height) == 0);
  CHECK(width < 960 && height < 540);
}

}  // namespace

int main() {
  TestRelayQosConfigDefaultsAndUpstream();
  TestPostAdoptionProbeFailureInAlr();
  TestUnadoptedProbeDelayCongestionBackoff();
  TestRelayAlrProbingInterval();
  TestAimdAlrOveruseBackoffFloor();
  TestResolutionAdapterFloorConsistency();
  std::cout << "relay_stability_test: PASS\n";
  return 0;
}
