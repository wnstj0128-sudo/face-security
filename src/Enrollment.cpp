#include "Enrollment.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/calib3d.hpp>
#include <algorithm>
#include <cmath>
namespace fs {
namespace {
constexpr std::array<int, 5> starts{0, 5, 8, 11, 13}, targets{5, 3, 3, 2, 2};
const std::vector<cv::Point3d> model{{-32, -32, 0}, {32, -32, 0}, {0, 0, -30}, {-25, 30, -2}, {25, 30, -2}};
bool fit(const std::vector<cv::Point2d> &points, const cv::Mat &k, EnrollmentPose &out) {
    cv::Mat r, t, rotation, q, u;
    if (!cv::solvePnP(model, points, k, cv::noArray(), r, t, false, cv::SOLVEPNP_EPNP))
        return false;
    if (!cv::solvePnP(model, points, k, cv::noArray(), r, t, true, cv::SOLVEPNP_ITERATIVE))
        return false;
    if (!cv::checkRange(r) || !cv::checkRange(t) || t.at<double>(2) <= 100)
        return false;
    cv::Rodrigues(r, rotation);
    std::vector<cv::Point2d> projected;
    cv::projectPoints(model, r, t, k, cv::noArray(), projected);
    double maximum = 0, sum = 0, eye = cv::norm(points[1] - points[0]);
    for (size_t i = 0; i < 5; ++i) {
        double error = cv::norm(points[i] - projected[i]);
        sum += error * error;
        maximum = std::max(maximum, error);
    }
    out.residual = std::sqrt(sum / 5) / eye;
    auto angles = cv::RQDecomp3x3(rotation, q, u);
    out.pitch = angles[0];
    out.yaw = angles[1];
    out.roll = angles[2];
    return std::isfinite(out.pitch) && std::isfinite(out.yaw) && std::isfinite(out.roll) &&
           out.residual <= .06 && maximum / eye <= .10 && std::abs(out.pitch) < 40 &&
           std::abs(out.yaw) < 45 && std::abs(out.roll) < 20;
}
} // namespace
EnrollmentPose EnrollmentDirection::estimate(const Face &f, cv::Size size, const Settings &s, bool mirrored) {
    EnrollmentPose result;
    result.reason = "방향 추정 신뢰도 부족 — 정면에서 천천히 다시 움직여 주세요.";
    if (size.width <= 0 || size.height <= 0 || f.score < s.detectorScore)
        return result;
    std::vector<cv::Point2d> points;
    for (auto p : f.landmarks) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.x < 0 || p.y < 0 || p.x >= size.width ||
            p.y >= size.height)
            return result;
        points.emplace_back(p.x, p.y);
    }
    // Optional mirrored input is unmirrored BEFORE PnP; indices stay anatomical (YuNet order).
    if (mirrored)
        for (auto &p : points)
            p.x = size.width - 1 - p.x;
    double eye = cv::norm(points[1] - points[0]);
    if (eye < 24 || points[1].x <= points[0].x || points[4].x <= points[3].x)
        return result;
    auto eyeMid = (points[0] + points[1]) * .5, mouthMid = (points[3] + points[4]) * .5;
    if (mouthMid.y - eyeMid.y < eye * .3 || mouthMid.y - eyeMid.y > eye * 1.8)
        return result;
    double fx = s.fx > 0 ? s.fx : double(size.width), fy = s.fy > 0 ? s.fy : fx;
    double cx = s.fx > 0 ? s.cx : size.width / 2., cy = s.fy > 0 ? s.cy : size.height / 2.;
    cv::Mat k = (cv::Mat_<double>(3, 3) << fx, 0, cx, 0, fy, cy, 0, 0, 1);
    try {
        if (!fit(points, k, result))
            return result;
        // An uncalibrated camera must not change direction under modest focal-length perturbation.
        if (!(s.fx > 0 && s.fy > 0))
            for (double scale : {.8, 1.2}) {
                auto altered = k.clone();
                altered.at<double>(0, 0) *= scale;
                altered.at<double>(1, 1) *= scale;
                EnrollmentPose check;
                if (!fit(points, altered, check) || std::abs(check.yaw - result.yaw) > 5 ||
                    std::abs(check.pitch - result.pitch) > 5)
                    return result;
            }
        result.reliable = true;
        result.reason =
            s.fx > 0 ? "5점 PnP 근사 · 지정 내부행렬 · 무왜곡 가정" : "5점 PnP 근사 · 미보정 카메라";
    } catch (const cv::Exception &) {
    }
    return result;
}
bool EnrollmentDirection::matches(int stage, const EnrollmentPose &p, double frontYaw, double frontPitch) {
    if (!p.reliable || std::abs(p.roll) > 18)
        return false;
    double yaw = p.yaw - frontYaw, pitch = p.pitch - frontPitch;
    // Camera x points right, y down, nose z negative. User LEFT => negative yaw; UP => negative pitch.
    switch (stage) {
    case 0:
        return std::abs(p.yaw) <= 8 && std::abs(p.pitch) <= 7;
    case 1:
        return yaw <= -12 && yaw >= -32 && std::abs(pitch) <= 12;
    case 2:
        return yaw >= 12 && yaw <= 32 && std::abs(pitch) <= 12;
    case 3:
        return pitch <= -8 && pitch >= -23 && std::abs(yaw) <= 10;
    case 4:
        return pitch >= 8 && pitch <= 23 && std::abs(yaw) <= 10;
    default:
        return false;
    }
}
int EnrollmentCollector::stage() const {
    for (int i = 4; i >= 0; --i)
        if (samples_.size() >= size_t(starts[i]))
            return i;
    return 0;
}
int EnrollmentCollector::stageCount() const {
    return int(samples_.size()) - starts[stage()];
}
int EnrollmentCollector::stageTarget() const {
    return targets[stage()];
}
void EnrollmentCollector::reset() {
    samples_.clear();
    images_.clear();
    frontYaw_ = frontPitch_ = 0;
    stableCount_ = 0;
}
QString EnrollmentCollector::guidance() const {
    if (complete())
        return "얼굴 샘플 15개 수집 완료 · 저장 확인 중";
    QStringList instructions{"정면을 바라봐 주세요.", "고개를 왼쪽으로 돌려 주세요.",
                             "고개를 오른쪽으로 돌려 주세요.", "고개를 위로 들어 주세요.",
                             "고개를 아래로 숙여 주세요."};
    QStringList names{"정면", "왼쪽", "오른쪽", "위쪽", "아래쪽"};
    return instructions[stage()] + QString("\n현재 단계: %1 %2 / %3 · 전체 %4 / 15")
                                       .arg(names[stage()])
                                       .arg(stageCount())
                                       .arg(stageTarget())
                                       .arg(samples_.size());
}
QString EnrollmentCollector::consume(const std::vector<Observation> &os, Clock::time_point now, cv::Size size,
                                     const Settings &settings) {
    auto elapsed = [&](Clock::time_point t) { return std::chrono::duration<double>(now - t).count(); };
    auto message = [&](QString text) { return guidance() + "\n" + text; };
    if (complete())
        return guidance();
    if (os.size() != 1 || !os[0].quality.usable || !os[0].alignmentPassed || !os[0].inferencePassed) {
        stableCount_ = 0;
        if (elapsed(lastGood_) > 3)
            reset();
        return message(os.empty()      ? "얼굴 미검출"
                       : os.size() > 1 ? "복수 얼굴 — 등록 수집 보류"
                                       : os[0].reason);
    }
    const auto &o = os[0];
    auto vector = o.embedding;
    if (vector.size() != 512 || !normalize(vector)) {
        stableCount_ = 0;
        return message("특징 벡터 유효성 실패");
    }
    if (!samples_.empty() && (elapsed(lastGood_) > 3 || cosine(samples_.front(), vector) < .5))
        reset();
    lastGood_ = now;
    auto pose = EnrollmentDirection::estimate(o.face, size, settings);
    if (!EnrollmentDirection::matches(stage(), pose, frontYaw_, frontPitch_)) {
        stableCount_ = 0;
        return message(pose.reliable
                           ? "현재 단계와 다른 방향 또는 과도한 회전 — 안내 방향으로 천천히 움직여 주세요."
                           : pose.reason);
    }
    if (stableCount_ == 0 || elapsed(previousDirection_) > .75) {
        stableCount_ = 0;
        stableSince_ = now;
    }
    previousDirection_ = now;
    ++stableCount_;
    if (stableCount_ < 3 || elapsed(stableSince_) < .3)
        return message("방향 안정화 확인 중 · 추정값은 실측 각도가 아닙니다.");
    if (elapsed(lastSample_) < .8)
        return message("수집 간격 대기");
    if (o.alignedImage.empty())
        return message("정렬 이미지 없음");
    cv::Mat gray;
    cv::cvtColor(o.alignedImage, gray, cv::COLOR_BGR2GRAY);
    for (size_t i = 0; i < images_.size(); ++i) {
        cv::Mat diff;
        cv::absdiff(gray, images_[i], diff);
        if (cv::mean(diff)[0] < 7 || cosine(samples_[i], vector) > .9995)
            return message("유사 프레임 제외 — 방향을 유지하며 조금 움직여 주세요.");
    }
    int previousStage = stage();
    if (previousStage == 0) {
        frontYaw_ = (frontYaw_ * samples_.size() + pose.yaw) / (samples_.size() + 1);
        frontPitch_ = (frontPitch_ * samples_.size() + pose.pitch) / (samples_.size() + 1);
    }
    samples_.push_back(std::move(vector));
    images_.push_back(gray);
    lastSample_ = now;
    if (stage() != previousStage)
        stableCount_ = 0;
    return message("품질·정렬·방향 검사 통과 · " + pose.reason);
}
} // namespace fs
