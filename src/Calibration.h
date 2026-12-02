#pragma once
#include "Evaluation.h"
namespace fs {
class CameraCalibration {
  public:
    static QString context(const Settings &, const QString &model, const QString &gallery);
    static void validateLabel(const QJsonObject &, const std::vector<User> &);
    static void validateAppend(const QJsonObject &, const QJsonArray &history);
    static QJsonObject capture(const QJsonObject &label, const FramePacket &, const Settings &,
                               const QString &gallery);
    static QJsonObject analyze(const QJsonArray &, const Settings &, const QString &model,
                               const std::vector<User> &, const QString &dataset, bool calibration);
    static Settings apply(const QJsonObject &, const Settings &, const QString &model,
                          const std::vector<User> &);
    static QJsonObject audit(const std::vector<User> &);
};
} // namespace fs
