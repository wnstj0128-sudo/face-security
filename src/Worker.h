#pragma once
#include "Types.h"
#include "FrameProvider.h"
#include <QThread>
#include <atomic>
namespace fs {
class Worker : public QThread {
    Q_OBJECT
  public:
    enum class Task { Initialize, Monitor, Register, Evaluate, Calibrate, CaptureCase };
    Worker(Settings settings, QString dbPath, Task task, QString argument = {}, QObject *parent = nullptr,
           std::shared_ptr<FrameProvider> provider = {}, std::shared_ptr<RuntimeState> runtime = {});
    void setEnrollmentUser(qint64 id) {
        enrollmentUserId_ = id;
    }
    void acknowledge() {
        pending_.store(false);
    }
  signals:
    void frame(fs::FramePacket packet);
    void notice(QString message);
    void failure(QString message);
    void alarm(fs::Event event);
    void registrationProgress(int collected, int target, QString instruction);
    void registrationSaved(qint64 id);
    void enrollmentCoverage(QJsonObject report);
    void registrationValidated(QJsonObject report);
    void evaluationReady(QJsonObject report, fs::Settings settings);
    void cameraCaseReady(QJsonObject measurement);

  protected:
    void run() override;

  private:
    qint64 enrollmentUserId_ = 0;
    Settings settings_;
    QString dbPath_, argument_;
    Task task_;
    std::atomic_bool pending_{false};
    std::shared_ptr<FrameProvider> provider_;
    std::shared_ptr<RuntimeState> runtime_;
};
QImage annotateFrame(const cv::Mat &, const std::vector<Observation> &);
QImage annotateImage(const QImage &, const std::vector<Observation> &, bool registration = false);
} // namespace fs
Q_DECLARE_METATYPE(fs::Event)
