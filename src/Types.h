#pragma once
#include <QDateTime>
#include <QImage>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <array>
#include <chrono>
#include <limits>
#include <opencv2/core.hpp>
#include <optional>
#include <vector>

namespace fs {
using Clock = std::chrono::steady_clock;
using Embedding = std::vector<float>;
inline constexpr int EnrollmentSampleCount = 15;
inline constexpr int MultiViewSampleCount = 22;
inline constexpr const char *AppVersion = "0.2.6";
enum class TrackState {
    Detected,
    Recognizing,
    Registered,
    Rechecking,
    UnknownCandidate,
    UnknownConfirmed,
    Uncertain,
    Unrecognizable
};
QString trackStateKey(TrackState);
enum class Status { Uncertain, Registered, Unknown };
enum class ReasonCode {
    Registered,
    Unknown,
    LowQuality,
    PoseOutOfRange,
    AlignmentFailed,
    ModelError,
    NoFace,
    UnstableResult,
    NoEnrollment,
    ThresholdUnset,
    DatabaseError
};
QString reasonKey(ReasonCode);
QString reasonText(ReasonCode);
QString statusText(Status s);
QString statusKey(Status s);
struct Settings {
    QString detectorPath, recognizerPath;
    int camera = 0, width = 640, height = 480, intervalMs = 150, mode = 1, samples = MultiViewSampleCount;
    int minSize = 96, normalSize = 120;
    double minBrightness = 45, maxBrightness = 215, minSharpness = 65, detectorScore = .85;
    double yawNormal = 25, yawLimit = 40, pitchNormal = 15, pitchLimit = 30, rollNormal = 25, rollLimit = 40;
    bool approximatePose = false, averageEmbeddings = false;
    bool diagnosticsEnabled = true;
    bool multiViewMatching = false;
    std::array<double, 3> multiViewThresholds{NAN, NAN, NAN};
    const std::array<double, 3> &activeThresholds() const {
        return multiViewMatching ? multiViewThresholds : thresholds;
    }
    std::array<double, 3> &activeThresholds() {
        return multiViewMatching ? multiViewThresholds : thresholds;
    }
    QString calibrationCaptureContext;
    double fx = 0, fy = 0, cx = 0, cy = 0; // zero: uncalibrated; calibration requires actual camera values
    bool customPreset =
        false; // Legacy JSON defaults to custom; fresh settings select balanced with unset thresholds.
    double retentionMargin = .07, recheckSeconds = 2;
    double retentionThreshold() const;
    void applyPreset(int index);
    double unknownSeconds = 2, cooldownSeconds = 30, trackExpirySeconds = 3;
    std::array<double, 3> thresholds{NAN, NAN, NAN};
    QString calibrationVersion, calibrationHash, calibrationGallery, calibrationProtocol;
    QStringList calibrationSessions, calibrationFiles, calibrationUnknownPeople;
    QJsonObject json() const;
    static Settings fromJson(const QJsonObject &);
    QString protocolKey() const;
    double threshold() const {
        return activeThresholds().at(mode);
    }
};
struct ViewMetadata {
    QString category, session;
    double yaw = NAN, pitch = NAN, roll = NAN, confidence = NAN, quality = NAN;
};
struct ViewSample {
    Embedding embedding;
    ViewMetadata view;
};
struct User {
    qint64 id = 0;
    QString name;
    std::vector<Embedding> embeddings;
    std::vector<ViewMetadata> views; // Index-aligned; empty category means legacy/unknown.
};
struct Face {
    cv::Rect box;
    std::array<cv::Point2f, 5> landmarks;
    float score = 0;
};
struct Pose {
    std::optional<double> yaw, pitch, roll;
    QString source;
};
struct Quality {
    bool usable = false;
    ReasonCode code = ReasonCode::LowQuality;
    QString reason;
    double brightness = NAN, sharpness = NAN, eyeDistance = NAN;
    double requiredSharpness = NAN;
    bool landmarksValid = false, clipped = false;
    cv::Rect visibleBox;
    QStringList failures;
    QJsonArray checks;
    double widthRatio = 0, heightRatio = 0, areaRatio = 0;
    Pose pose;
};
struct Observation {
    Face face;
    Quality quality;
    Embedding embedding;
    Status status = Status::Uncertain;
    ReasonCode code = ReasonCode::NoFace;
    ReasonCode rawCode = ReasonCode::NoFace;
    QString rawReason;
    bool registrationEligible = true;
    bool alignmentPassed = false, inferencePassed = false;
    cv::Mat alignedImage;
    ViewMetadata view; // Reliable geometric estimate only; confidence is a heuristic, not probability.
    qint64 userId = 0;
    qint64 top1UserId = 0, top2UserId = 0;
    double top2Similarity = NAN;
    QString name, reason;
    double similarity = NAN;
    int trackId = 0;
    TrackState trackingState = TrackState::Detected;
    double detectMs = 0, inferMs = 0, compareMs = 0;
};
struct Event {
    qint64 id = 0, userId = 0;
    int trackId = 0;
    QString session, name, firstSeen, lastSeen, alertAt, closedAt, review = "pending";
    Status status = Status::Uncertain;
    double similarity = NAN;
    bool alert = false;
    QImage preview;
};
struct FramePacket {
    QImage image;
    std::vector<Observation> faces;
    std::vector<Event> events;
    double fps = 0, detectMs = 0, inferMs = 0, compareMs = 0, totalMs = 0, cpu = NAN, memoryMb = 0;
    int actualWidth = 0, actualHeight = 0;
    double recognitionFps = 0, threshold = NAN;
    double detectionFps = NAN, arcfaceFps = NAN, previewFps = NAN;
    double readMs = NAN, frameAgeMs = NAN, copyMs = NAN, mutexWaitMs = NAN;
    quint64 droppedFrames = 0;
    QJsonObject cameraInfo;
    Clock::time_point received{};
    int loadedUsers = 0, loadedEmbeddings = 0;
    quint64 createdTracks = 0, insertedEvents = 0, eventWrites = 0;
    quint64 frameSequence = 0, galleryRevision = 0;
    QString dbPath, modelVersion, validationWarning;
    ReasonCode frameCode = ReasonCode::NoFace;
    QString message;
    QString measuredAt;
    int securityMode = 1, cameraIndex = 0;
    QJsonObject configuration;
};
bool normalize(Embedding &v);
double cosine(const Embedding &a, const Embedding &b);
QImage toImage(const cv::Mat &bgr);
QString utcNow();
QString fileHash(const QString &path);
QString galleryHash(const std::vector<User> &gallery);
QString diagnosticText(const FramePacket &);
QString recognitionText(const Observation &);
} // namespace fs
Q_DECLARE_METATYPE(fs::FramePacket)
Q_DECLARE_METATYPE(fs::Settings)
