#pragma once
#include "Types.h"
#include <memory>
#include <onnxruntime_cxx_api.h>
#include <opencv2/objdetect.hpp>
#include <opencv2/videoio.hpp>
namespace fs {
class CameraManager {
    cv::VideoCapture capture_;

  public:
    void open(const Settings &);
    bool read(cv::Mat &);
    void close();
    double width() const;
    double height() const;
    QJsonObject diagnostics() const;
};
class FaceDetector {
    cv::Ptr<cv::FaceDetectorYN> net_;

  public:
    explicit FaceDetector(const Settings &);
    std::vector<Face> detect(const cv::Mat &);
    void configure(const Settings &s) {
        net_->setScoreThreshold(float(s.detectorScore));
    }
};
class FaceAligner {
  public:
    cv::Mat align(const cv::Mat &, const Face &) const;
};
class FacePoseEstimator {
  public:
    Pose estimate(const Face &, cv::Size, const Settings &) const;
};
class FaceQualityChecker {
  public:
    Quality check(const cv::Mat &, const Face &, const Settings &) const;
};
class FaceRecognizer {
    Ort::Env env_{ORT_LOGGING_LEVEL_WARNING, "FaceSecurity"};
    Ort::SessionOptions options_;
    std::unique_ptr<Ort::Session> session_;
    std::string input_, output_;
    QString version_;

  public:
    explicit FaceRecognizer(const QString &path);
    Embedding extract(const cv::Mat &aligned);
    QString version() const {
        return version_;
    }
};
class RecognitionPolicy {
  public:
    static void compare(Observation &, const std::vector<User> &, const Settings &);
};
class VisionPipeline {
    Settings settings_;
    FaceDetector detector_;
    FaceAligner aligner_;
    FaceQualityChecker quality_;
    FaceRecognizer recognizer_;

  public:
    explicit VisionPipeline(const Settings &s) : settings_(s), detector_(s), recognizer_(s.recognizerPath) {}
    std::vector<Observation> process(const cv::Mat &, const std::vector<User> &, bool registration = false);
    QString modelVersion() const {
        return recognizer_.version();
    }
    double detectMs = 0, inferMs = 0, compareMs = 0;
    void configure(const Settings &s) {
        settings_ = s;
        detector_.configure(s);
    }
};
} // namespace fs
