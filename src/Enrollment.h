#pragma once
#include "Types.h"
namespace fs {
// Enrollment only. These generic-model angles are estimates, not calibrated measurements.
struct EnrollmentPose {
    bool reliable = false;
    double yaw = NAN, pitch = NAN, roll = NAN, residual = NAN;
    QString reason;
};
class EnrollmentDirection {
  public:
    static EnrollmentPose estimate(const Face &, cv::Size, const Settings &, bool mirroredInput = false);
    static bool matches(int stage, const EnrollmentPose &, double frontYaw = 0, double frontPitch = 0);
};
class EnrollmentCollector {
    std::vector<Embedding> samples_;
    std::vector<cv::Mat> images_;
    double frontYaw_ = 0, frontPitch_ = 0;
    int stableCount_ = 0;
    Clock::time_point stableSince_{}, previousDirection_{};
    Clock::time_point lastSample_ = Clock::now() - std::chrono::seconds(2), lastGood_ = Clock::now();
    void reset();

  public:
    QString consume(const std::vector<Observation> &, Clock::time_point, cv::Size frameSize = {640, 480},
                    const Settings &settings = {});
    bool complete() const {
        return samples_.size() == EnrollmentSampleCount;
    }
    const std::vector<Embedding> &samples() const {
        return samples_;
    }
    int stage() const;
    int stageCount() const;
    int stageTarget() const;
    QString guidance() const;
};
} // namespace fs
