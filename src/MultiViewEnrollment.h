#pragma once
#include "Enrollment.h"
#include <QJsonArray>
namespace fs {
// Full-frame detection first; selection and displayed ROI share these original-frame coordinates.
class RegistrationRegion {
  public:
    static cv::Rect bounds(cv::Size);
    static int select(const std::vector<Face> &, cv::Size, QString *reason = nullptr);
};
class MultiViewCollector {
    struct Candidate {
        ViewSample sample;
        cv::Mat gray;
    };
    std::array<std::vector<Candidate>, 7> bins_;
    std::vector<ViewSample> selected_;
    int phase_ = 0, stable_ = 0;
    bool started_ = false, failed_ = false;
    Clock::time_point began_{}, phaseAt_{}, stableAt_{}, previous_{}, lastGood_{}, lastSample_{};
    Embedding identity_, previousEmbedding_;
    cv::Rect previousBox_;
    QString session_, failure_;
    QString instruction_ = "정면을 바라봐 주세요.";
    EnrollmentPose currentPose_;
    void rebuild();

  public:
    static constexpr std::array<int, 7> targets{4, 4, 4, 3, 3, 2, 2};
    static QString category(int);
    static int bucket(const EnrollmentPose &);
    int phase() const {
        return phase_;
    }
    bool complete() const {
        return phase_ == 9;
    }
    bool failed() const {
        return failed_;
    }
    QString guidance() const;
    QJsonObject coverage() const;
    QString consume(const std::vector<Observation> &, Clock::time_point, cv::Size, const Settings &);
    const std::vector<ViewSample> &samples() const {
        return selected_;
    }
    QString session() const {
        return session_;
    }
};
// All users and all populated angle groups participate; no single maximum score.
double multiViewScore(const Observation &, const User &);
} // namespace fs
