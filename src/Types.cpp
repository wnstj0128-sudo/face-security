#include "Types.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
namespace fs {
QString trackStateKey(TrackState s) {
    static const char *keys[]{"DETECTED",          "RECOGNIZING",       "REGISTERED", "RECHECKING",
                              "UNKNOWN_CANDIDATE", "UNKNOWN_CONFIRMED", "UNCERTAIN", "UNRECOGNIZABLE"};
    return keys[static_cast<int>(s)];
}
double Settings::retentionThreshold() const {
    return std::isfinite(threshold()) ? std::max(-1., threshold() - std::clamp(retentionMargin, 0., .2))
                                      : NAN;
}
void Settings::applyPreset(int index) {
    mode = std::clamp(index, 0, 2);
    customPreset = false;
    // Calibration candidates have priority. Uncalibrated defaults are explicitly experimental.
    if (calibrationHash.isEmpty() && !multiViewMatching)
        thresholds = {.60, .65, .75};
    retentionMargin = mode == 2 ? .04 : .07;
    recheckSeconds = mode == 2 ? 1.5 : 2.;
    unknownSeconds = 2.;
    trackExpirySeconds = 3.;
    cooldownSeconds = 30.;
}
QString reasonKey(ReasonCode c) {
    switch (c) {
    case ReasonCode::Registered:
        return "REGISTERED";
    case ReasonCode::Unknown:
        return "UNKNOWN";
    case ReasonCode::LowQuality:
        return "LOW_QUALITY";
    case ReasonCode::PoseOutOfRange:
        return "POSE_OUT_OF_RANGE";
    case ReasonCode::AlignmentFailed:
        return "ALIGNMENT_FAILED";
    case ReasonCode::ModelError:
        return "MODEL_ERROR";
    case ReasonCode::NoFace:
        return "NO_FACE";
    case ReasonCode::UnstableResult:
        return "UNSTABLE_RESULT";
    case ReasonCode::NoEnrollment:
        return "NO_ENROLLMENT";
    case ReasonCode::ThresholdUnset:
        return "THRESHOLD_UNSET";
    case ReasonCode::DatabaseError:
        return "DB_ERROR";
    }
    return "MODEL_ERROR";
}
QString reasonText(ReasonCode c) {
    switch (c) {
    case ReasonCode::Registered:
        return "등록";
    case ReasonCode::Unknown:
        return "미등록 인원";
    case ReasonCode::LowQuality:
        return "인식 불가 - 영상 품질";
    case ReasonCode::PoseOutOfRange:
        return "인식 불가 - 얼굴 각도";
    case ReasonCode::AlignmentFailed:
        return "인식 불가 - 정렬 실패";
    case ReasonCode::ModelError:
        return "얼굴 인식 시스템 오류";
    case ReasonCode::NoFace:
        return "얼굴 미검출";
    case ReasonCode::UnstableResult:
        return "인식 재확인 중";
    case ReasonCode::NoEnrollment:
        return "등록 데이터 없음";
    case ReasonCode::ThresholdUnset:
        return "판별 기준 미설정 - 설정/평가 필요";
    case ReasonCode::DatabaseError:
        return "등록 데이터 조회 오류";
    }
    return "시스템 오류";
}
QString recognitionText(const Observation &o) {
    if (o.status == Status::Registered) return "등록자 일치";
    if (o.status == Status::Unknown) return "미등록 인원";
    if (o.trackingState == TrackState::Rechecking) return "인식 재확인 · 인증 아님";
    if (o.trackingState == TrackState::UnknownCandidate) return "미등록 후보 · 확인 중";
    if (o.trackingState == TrackState::Recognizing) return "인식 중 · 유효 관측 확인";
    if (o.trackingState == TrackState::Unrecognizable) return "인식 불가 · 품질 부족 지속";
    return reasonText(o.code);
}
QString diagnosticText(const FramePacket &p) {
    auto n = [](double v) { return std::isfinite(v) ? QString::number(v, 'f', 5) : QString("N/A"); };
    QString text =
        QString("FACE RECOGNITION DIAGNOSTICS\nDB: %1\nModel SHA256: %2\nCamera: %3 x %4 | capture FPS "
                "%5 | recognition FPS %6\nRegistered User Count: %7\nLoaded Embedding Count: "
                "%8\nGallery Revision: %9\nCurrent Threshold: %10\n%11\n")
            .arg(p.dbPath, p.modelVersion)
            .arg(p.actualWidth)
            .arg(p.actualHeight)
            .arg(n(p.fps), n(p.recognitionFps))
            .arg(p.loadedUsers)
            .arg(p.loadedEmbeddings)
            .arg(p.galleryRevision)
            .arg(n(p.threshold), p.validationWarning);
    text.prepend(
        QString(
            "Version: %1\nMeasured at: %2\nCamera Status: frame received | device %3\nSecurity Mode: %4\n")
            .arg(AppVersion, p.measuredAt)
            .arg(p.cameraIndex)
            .arg(QStringList{"편의", "균형", "엄격"}.value(p.securityMode)));
    text +=
        QString("Track creations: %1 | Event inserts: %2 | Live event writes: %3 (closure writes excluded)\n")
            .arg(p.createdTracks)
            .arg(p.insertedEvents)
            .arg(p.eventWrites);
    text += p.configuration["multiViewMatching"].toBool()
                ? "Scoring: multi-view group-top3 / 70:30 (experimental)\n"
                : "Scoring: legacy (average or maximum)\n";
    text += "Reproduction Settings: " +
            QString::fromUtf8(QJsonDocument(p.configuration).toJson(QJsonDocument::Compact)) + "\n";
    text += QString("Frame sequence: %1 | skipped input frames: %2\nDetection FPS: %3 | ArcFace frame FPS: %4 | UI preview FPS: %5\nRead ms: %6 | frame age at inference ms: %7 | copy ms: %8 | mutex wait ms: %9\nCamera properties: %10\n")
                .arg(p.frameSequence).arg(p.droppedFrames)
                .arg(n(p.detectionFps), n(p.arcfaceFps), n(p.previewFps), n(p.readMs), n(p.frameAgeMs),
                     n(p.copyMs), n(p.mutexWaitMs), QString::fromUtf8(QJsonDocument(p.cameraInfo).toJson(QJsonDocument::Compact)));
    if (p.faces.empty())
        return text + "Detected Face: NO\nRecognition Result: " + reasonKey(p.frameCode) +
               "\nFailure Reason: " + p.message;
    for (const auto &o : p.faces) {
        double norm = 0;
        for (float x : o.embedding)
            norm += double(x) * x;
        text += "Tracking State: " + trackStateKey(o.trackingState) + "\n";
        text += "Landmarks valid: " + QString(o.quality.landmarksValid ? "YES" : "NO / NOT EVALUATED") +
                " | Embedding L2 norm: " + (o.inferencePassed ? n(std::sqrt(norm)) : QString("N/A")) + "\n";
        auto angle = [&](std::optional<double> a) { return a ? n(*a) : QString("추정 불가"); };
        text += QString("\nTrack %1 | Detected Face: YES\nQuality Check: %2\nBrightness: %3 | Sharpness: %4 "
                        "| face: %5 x %6 px | detector score: %7\nAlignment: %8\nArcFace: %9 | Embedding "
                        "Dimension: %10\nYaw: %11 | Pitch: %12 | Roll: %13\nPose reliability: %14\nTop-1 "
                        "User ID: %15 | Top-1 Similarity: %16\nTop-2 User ID: %17 | Top-2 Similarity: "
                        "%18\nRecognition Result: %19\nFailure Reason: %20\nArcFace ms: %21\n")
                    .arg(o.trackId)
                    .arg(o.quality.usable ? "PASS" : "FAIL")
                    .arg(n(o.quality.brightness), n(o.quality.sharpness))
                    .arg(o.face.box.width)
                    .arg(o.face.box.height)
                    .arg(n(o.face.score), o.alignmentPassed ? "PASS" : "NOT PASSED",
                         o.inferencePassed ? "PASS" : "NOT PASSED")
                    .arg(o.embedding.size())
                    .arg(angle(o.quality.pose.yaw), angle(o.quality.pose.pitch), angle(o.quality.pose.roll),
                         o.quality.pose.source)
                    .arg(o.top1UserId ? QString::number(o.top1UserId) : "N/A", n(o.similarity),
                         o.top2UserId ? QString::number(o.top2UserId) : "N/A", n(o.top2Similarity),
                         reasonKey(o.code), o.trackingState == TrackState::Rechecking ? "이전 신원 재확인 (이름 생략)" : o.reason,
                         o.inferencePassed ? n(o.inferMs) : "NOT_AVAILABLE");
        text += QString("Raw reason: %1 | Final UI: %2\nVisible face: %3 x %4 px | clipped: %5\nFailures: %6\nMeasured/required checks: %7\n")
                    .arg(reasonKey(o.rawCode), recognitionText(o))
                    .arg(o.quality.visibleBox.width).arg(o.quality.visibleBox.height)
                    .arg(o.quality.clipped ? "YES" : "NO", o.quality.failures.join(", "),
                         QString::fromUtf8(QJsonDocument(o.quality.checks).toJson(QJsonDocument::Compact)));
    }
    return text;
}
QString statusText(Status s) {
    return s == Status::Registered ? QStringLiteral("등록")
           : s == Status::Unknown  ? QStringLiteral("미등록")
                                   : QStringLiteral("인식 불가");
}
QString statusKey(Status s) {
    return s == Status::Registered ? "registered" : s == Status::Unknown ? "unknown" : "uncertain";
}
QString utcNow() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}
QJsonObject Settings::json() const {
    QJsonObject o;
#define PUT(x) o[#x] = x
    PUT(detectorPath);
    PUT(recognizerPath);
    PUT(camera);
    PUT(width);
    PUT(height);
    PUT(intervalMs);
    PUT(mode);
    PUT(samples);
    PUT(diagnosticsEnabled);
    PUT(multiViewMatching);
    PUT(calibrationCaptureContext);
    PUT(minSize);
    PUT(normalSize);
    PUT(minBrightness);
    PUT(maxBrightness);
    PUT(minSharpness);
    PUT(detectorScore);
    PUT(yawNormal);
    PUT(yawLimit);
    PUT(pitchNormal);
    PUT(pitchLimit);
    PUT(rollNormal);
    PUT(rollLimit);
    PUT(approximatePose);
    PUT(fx);
    PUT(fy);
    PUT(cx);
    PUT(cy);
    PUT(averageEmbeddings);
    PUT(customPreset);
    PUT(retentionMargin);
    PUT(recheckSeconds);
    PUT(unknownSeconds);
    PUT(cooldownSeconds);
    PUT(trackExpirySeconds);
    PUT(calibrationVersion);
    PUT(calibrationHash);
    PUT(calibrationGallery);
    PUT(calibrationProtocol);
#undef PUT
    QJsonArray t;
    for (double v : thresholds)
        t.append(std::isfinite(v) ? QJsonValue(v) : QJsonValue());
    o["thresholds"] = t;
    QJsonArray mt;
    for (double v : multiViewThresholds)
        mt.append(std::isfinite(v) ? QJsonValue(v) : QJsonValue());
    o["multiViewThresholds"] = mt;
    o["calibrationSessions"] = QJsonArray::fromStringList(calibrationSessions);
    o["calibrationFiles"] = QJsonArray::fromStringList(calibrationFiles);
    o["calibrationUnknownPeople"] = QJsonArray::fromStringList(calibrationUnknownPeople);
    return o;
}
Settings Settings::fromJson(const QJsonObject &o) {
    Settings s;
#define STR(x)                                                                                               \
    if (o.contains(#x))                                                                                      \
    s.x = o[#x].toString()
#define NUM(x)                                                                                               \
    if (o[#x].isDouble())                                                                                      \
    s.x = static_cast<decltype(s.x)>(o[#x].toDouble())
    STR(detectorPath);
    STR(recognizerPath);
    STR(calibrationVersion);
    STR(calibrationHash);
    STR(calibrationGallery);
    STR(calibrationProtocol);
    STR(calibrationCaptureContext);
    NUM(camera);
    NUM(width);
    NUM(height);
    NUM(intervalMs);
    NUM(mode);
    NUM(samples);
    NUM(minSize);
    NUM(normalSize);
    NUM(minBrightness);
    NUM(maxBrightness);
    NUM(minSharpness);
    NUM(detectorScore);
    NUM(yawNormal);
    NUM(yawLimit);
    NUM(pitchNormal);
    NUM(pitchLimit);
    NUM(rollNormal);
    NUM(rollLimit);
    NUM(fx);
    NUM(fy);
    NUM(cx);
    NUM(cy);
    NUM(retentionMargin);
    NUM(recheckSeconds);
    NUM(unknownSeconds);
    NUM(cooldownSeconds);
    NUM(trackExpirySeconds);
#undef NUM
#undef STR
    s.customPreset = o["customPreset"].toBool(true);
    s.retentionMargin = std::clamp(s.retentionMargin, 0., .2);
    s.recheckSeconds = std::clamp(s.recheckSeconds, .1, 10.);
    s.approximatePose = o["approximatePose"].toBool();
    s.diagnosticsEnabled = o["diagnosticsEnabled"].toBool(true);
    s.averageEmbeddings = o["averageEmbeddings"].toBool();
    s.multiViewMatching = o["multiViewMatching"].toBool();
    auto mt = o["multiViewThresholds"].toArray();
    for (int i = 0; i < std::min(3, int(mt.size())); ++i)
        if (mt[i].isDouble())
            s.multiViewThresholds[i] = mt[i].toDouble();
    auto a = o["thresholds"].toArray();
    for (int i = 0; i < std::min(3, int(a.size())); ++i)
        if (a[i].isDouble())
            s.thresholds[i] = a[i].toDouble();
    for (auto v : o["calibrationSessions"].toArray())
        s.calibrationSessions << v.toString();
    for (auto v : o["calibrationFiles"].toArray())
        s.calibrationFiles << v.toString();
    for (auto v : o["calibrationUnknownPeople"].toArray())
        s.calibrationUnknownPeople << v.toString();
    s.mode = std::clamp(s.mode, 0, 2);
    for (auto *bank : {&s.thresholds, &s.multiViewThresholds})
        for (double &v : *bank)
            if (!std::isfinite(v) || v < -1 || v > 1) v = NAN;
    s.width = std::clamp(s.width, 160, 7680);
    s.height = std::clamp(s.height, 120, 4320);
    s.minSize = std::clamp(s.minSize, 16, 2048);
    s.normalSize = std::clamp(s.normalSize, s.minSize, 4096);
    if (s.minBrightness < 0 || s.maxBrightness > 255 || s.minBrightness >= s.maxBrightness) {
        s.minBrightness = 45; s.maxBrightness = 215;
    }
    s.minSharpness = std::clamp(s.minSharpness, 0., 1e6);
    s.detectorScore = std::clamp(s.detectorScore, .01, 1.);
    s.unknownSeconds = std::clamp(s.unknownSeconds, .5, 60.);
    s.trackExpirySeconds = std::clamp(s.trackExpirySeconds, .5, 30.);
    s.cooldownSeconds = std::clamp(s.cooldownSeconds, 0., 3600.);
    s.intervalMs = std::max(30, s.intervalMs);
    s.samples = MultiViewSampleCount; // Ignore legacy/user-supplied sample counts; existing embeddings
                                      // remain intact.
    return s;
}
QString Settings::protocolKey() const {
    auto o = json();
    o.remove("multiViewThresholds");
    if (!multiViewMatching)
        o.remove("multiViewMatching");
    else
        o["multiViewScoringVersion"] = "group-top3-70-30-v1";
    for (auto k : {"retentionMargin",
                   "recheckSeconds",
                   "customPreset",
                   "thresholds",
                   "mode",
                   "camera",
                   "width",
                   "height",
                   "samples",
                   "intervalMs",
                   "calibrationVersion",
                   "calibrationHash",
                   "calibrationGallery",
                   "calibrationProtocol",
                   "calibrationSessions",
                   "diagnosticsEnabled",
                   "calibrationCaptureContext",
                   "calibrationFiles",
                   "calibrationUnknownPeople",
                   "detectorPath",
                   "recognizerPath"})
        o.remove(k);
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
            .toHex());
}
bool normalize(Embedding &v) {
    double n = 0;
    for (float x : v) {
        if (!std::isfinite(x))
            return false;
        n += double(x) * x;
    }
    if (n < 1e-12)
        return false;
    for (float &x : v)
        x = float(x / std::sqrt(n));
    return true;
}
double cosine(const Embedding &a, const Embedding &b) {
    if (a.empty() || a.size() != b.size())
        return NAN;
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        ab += double(a[i]) * b[i];
        aa += double(a[i]) * a[i];
        bb += double(b[i]) * b[i];
    }
    return aa > 0 && bb > 0 ? std::clamp(ab / std::sqrt(aa * bb), -1., 1.) : NAN;
}
QImage toImage(const cv::Mat &bgr) {
    if (bgr.empty())
        return {};
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return QImage(rgb.data, rgb.cols, rgb.rows, int(rgb.step), QImage::Format_RGB888).copy();
}
QString fileHash(const QString &p) {
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly))
        throw std::runtime_error(("Cannot read: " + p).toStdString());
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(&f);
    return QString::fromLatin1(h.result().toHex());
}
QString galleryHash(const std::vector<User> &g) {
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (auto &u : g) {
        h.addData(QByteArray::number(u.id));
        for (auto &e : u.embeddings)
            h.addData(
                QByteArray(reinterpret_cast<const char *>(e.data()), qsizetype(e.size() * sizeof(float))));
        for (auto &v : u.views)
            if (!v.category.isEmpty()) {
                QJsonObject item{{"category", v.category}, {"session", v.session},
                                 {"yaw", v.yaw},           {"pitch", v.pitch},
                                 {"roll", v.roll},         {"confidence", v.confidence},
                                 {"quality", v.quality}};
                h.addData(QJsonDocument(item).toJson(QJsonDocument::Compact));
            }
    }
    return QString::fromLatin1(h.result().toHex());
}
} // namespace fs
