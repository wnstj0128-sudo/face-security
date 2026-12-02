#pragma once
#include "Types.h"
#include "Vision.h"
#include <QJsonArray>
#include <functional>
namespace fs {
struct EvalCase {
    QString id, person, session, hash, reason;
    QJsonObject conditions;
    qint64 truth = 0, bestUser = 0;
    bool detected = false, aligned = false, searched = false;
    double score = NAN, ms = 0;
    Quality quality;
    cv::Size faceSize;
};
QJsonObject binomial(int errors, int n);
class EvaluationManager {
  public:
    static QJsonObject run(const QString &manifest, Settings &settings, const std::vector<User> &gallery,
                           VisionPipeline &pipeline, bool calibrate, const std::function<bool()> &cancel,
                           const std::function<void(int, int)> &progress);
    static QJsonObject summarize(const std::vector<EvalCase> &, double threshold);
    static std::array<double, 3> calibrate(const std::vector<EvalCase> &);
    static QJsonObject evaluateEvents(const QString &manifest, const std::vector<Event> &events);
};
} // namespace fs
