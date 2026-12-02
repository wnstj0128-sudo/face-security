#include "Calibration.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace fs {
namespace {
QJsonValue number(double n) {
    return std::isfinite(n) ? QJsonValue(n) : QJsonValue();
}
QString key(const QJsonObject &o) {
    return o["person_id"].toString() + "/" + o["session_id"].toString();
}
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace
QString CameraCalibration::context(const Settings &s, const QString &m, const QString &g) {
    QJsonObject o{{"model", m},         {"gallery", g},     {"protocol", s.protocolKey()},
                  {"camera", s.camera}, {"width", s.width}, {"height", s.height}};
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
            .toHex());
}
void CameraCalibration::validateLabel(const QJsonObject &o, const std::vector<User> &users) {
    require(o["consent"].toBool() && o["enrollment_disjoint"].toBool() && o["truth_confirmed"].toBool(),
            "참여자 동의, 등록 촬영과 분리, 실제 정답 확인이 필요합니다.");
    require(!o["person_id"].toString().trimmed().isEmpty() &&
                !o["session_id"].toString().trimmed().isEmpty() &&
                !o["dataset_version"].toString().trimmed().isEmpty(),
            "인원·촬영 세션·데이터 버전이 필요합니다.");
    require(o["split"] == "calibration" || o["split"] == "test", "calibration/test 구분이 필요합니다.");
    require(o["user_id"].isDouble() && o["user_id"].toDouble() == double(o["user_id"].toInteger()) &&
                o["user_id"].toInteger() >= 0,
            "사용자 ID 정답 오류");
    auto id = o["user_id"].toInteger();
    require(!id || std::any_of(users.begin(), users.end(),
                               [&](const User &u) { return u.id == id && !u.embeddings.empty(); }),
            "호환 등록 ID가 없습니다.");
    require(!id || o["person_id"].toString() == "registered:" + QString::number(id),
            "등록자 익명 ID가 일치하지 않습니다.");
    require(id || !o["person_id"].toString().startsWith("registered:"),
            "미등록자 ID에 registered: 예약 접두사를 사용하지 마세요.");
}
void CameraCalibration::validateAppend(const QJsonObject &o, const QJsonArray &history) {
    for (auto v : history) {
        auto h = v.toObject();
        if (h["kind"] != "camera_case")
            continue;
        require(key(h) != key(o),
                "같은 사람/촬영 세션은 한 사례만 기록합니다. 연속 프레임을 별도 시험으로 세지 마세요.");
        if (h["person_id"] == o["person_id"]) {
            require(h["user_id"] == o["user_id"], "같은 익명 인원의 등록 정답이 달라졌습니다.");
            require(o["user_id"].toInteger() != 0 || h["split"] == o["split"],
                    "미등록자는 보정용과 최종 시험용 인원을 분리하세요.");
        }
    }
}
QJsonObject CameraCalibration::capture(const QJsonObject &label, const FramePacket &p, const Settings &s,
                                       const QString &g) {
    QJsonObject o = label;
    o["kind"] = "camera_case";
    o["id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    o["created_at"] = utcNow();
    o["model_version"] = p.modelVersion;
    o["gallery_sha256"] = g;
    o["context"] = context(s, p.modelVersion, g);
    o["protocol"] = s.protocolKey();
    o["frame_sequence"] = qint64(p.frameSequence);
    o["face_count"] = int(p.faces.size());
    o["detected"] = !p.faces.empty();
    o["searched"] = false;
    o["aligned"] = false;
    o["similarity"] = QJsonValue();
    o["nearest_user_id"] = 0;
    o["processing_ms"] = p.totalMs;
    o["camera_fps"] = p.fps;
    o["camera_info"] = p.cameraInfo;
    o["read_ms"] = number(p.readMs);
    o["frame_age_ms"] = number(p.frameAgeMs);
    o["detection_fps"] = number(p.detectionFps);
    o["arcface_frame_fps"] = number(p.arcfaceFps);
    o["detector_ms"] = p.detectMs;
    o["arcface_ms"] = p.inferMs;
    o["comparison_ms"] = p.compareMs;
    o["measurement_settings"] = s.json();
    o["capture_rule"] = "one fresh frame after 3-second countdown; failures retained";
    o["camera_index"] = s.camera;
    o["actual_width"] = p.actualWidth;
    o["actual_height"] = p.actualHeight;
    o["reason_code"] = p.faces.empty() ? "NO_FACE" : "MULTIPLE_FACES";
    o["reason"] = p.faces.empty() ? "얼굴 미검출" : "복수 얼굴 — 대상 불명확";
    if (p.faces.size() == 1) {
        auto &f = p.faces[0];
        o["searched"] = f.quality.usable && f.alignmentPassed && f.inferencePassed &&
                        std::isfinite(f.similarity) && f.top1UserId > 0;
        o["aligned"] = f.alignmentPassed;
        o["inference_passed"] = f.inferencePassed;
        o["quality_passed"] = f.quality.usable;
        o["quality_checks"] = f.quality.checks;
        o["quality_failures"] = QJsonArray::fromStringList(f.quality.failures);
        o["embedding_dimension"] = int(f.embedding.size());
        double norm = 0;
        for (float x : f.embedding)
            norm += double(x) * x;
        o["embedding_norm"] = f.inferencePassed ? number(std::sqrt(norm)) : QJsonValue();
        o["similarity"] = number(f.similarity);
        o["nearest_user_id"] = f.top1UserId;
        o["top2_similarity"] = number(f.top2Similarity);
        o["top2_user_id"] = f.top2UserId;
        o["reason_code"] = reasonKey(f.code);
        o["reason"] = f.reason;
        o["detector_score"] = f.face.score;
        o["face_width"] = f.face.box.width;
        o["face_height"] = f.face.box.height;
        o["brightness"] = f.quality.brightness;
        o["sharpness"] = f.quality.sharpness;
        o["eye_pixels"] = f.quality.eyeDistance;
        o["area_ratio"] = f.quality.areaRatio;
        o["width_ratio"] = f.quality.widthRatio;
        o["height_ratio"] = f.quality.heightRatio;
        o["pose_source"] = f.quality.pose.source;
        o["estimated_yaw"] = f.quality.pose.yaw ? number(*f.quality.pose.yaw) : QJsonValue();
        o["estimated_pitch"] = f.quality.pose.pitch ? number(*f.quality.pose.pitch) : QJsonValue();
        o["estimated_roll"] = f.quality.pose.roll ? number(*f.quality.pose.roll) : QJsonValue();
        o["inference_ms"] = f.inferMs;
    }
    return o; // No images, embedding arrays, or user names in stored measurements.
}
QJsonObject CameraCalibration::analyze(const QJsonArray &history, const Settings &s, const QString &model,
                                       const std::vector<User> &users, const QString &dataset,
                                       bool calibration) {
    auto gh = galleryHash(users), ctx = context(s, model, gh);
    QString split = calibration ? "calibration" : "test";
    std::vector<EvalCase> cases;
    QJsonArray selected, positive, negative;
    QSet<QString> people, sessions, unknownPeople;
    QJsonArray checked;
    for (auto v : history) {
        auto o = v.toObject();
        if (o["kind"] != "camera_case")
            continue;
        validateAppend(o, checked);
        checked.append(o);
        if (o["dataset_version"] != dataset || o["split"] != split)
            continue;
        require(o["context"] == ctx, "데이터 수집 이후 모델·등록 목록·품질 정책·카메라 설정이 바뀌었습니다. "
                                     "새 데이터 버전으로 재수집하세요.");
        validateLabel(o, users);
        EvalCase c;
        c.id = o["id"].toString();
        c.person = o["person_id"].toString();
        c.session = o["session_id"].toString();
        c.truth = o["user_id"].toInteger();
        c.bestUser = o["nearest_user_id"].toInteger();
        c.detected = o["detected"].toBool();
        c.aligned = o["aligned"].toBool();
        c.searched = o["searched"].toBool();
        c.score = o["similarity"].toDouble(NAN);
        c.ms = o["processing_ms"].toDouble();
        c.conditions = o["conditions"].toObject();
        require(!c.searched ||
                    (c.detected && c.aligned && std::isfinite(c.score) && c.score >= -1 && c.score <= 1 &&
                     std::any_of(users.begin(), users.end(),
                                 [&](const User &u) { return u.id == c.bestUser && !u.embeddings.empty(); })),
                "측정 사례의 특징 검색 결과가 올바르지 않습니다.");
        if (!calibration) {
            require(!s.calibrationSessions.contains(key(o)), "보정 세션을 최종 평가에 재사용할 수 없습니다.");
            require(c.truth || !s.calibrationUnknownPeople.contains(c.person),
                    "보정용 미등록 인원을 최종 평가에서 재사용할 수 없습니다.");
        }
        people.insert(c.person);
        sessions.insert(key(o));
        if (!c.truth)
            unknownPeople.insert(c.person);
        if (c.searched)
            (c.truth ? positive : negative).append(c.score);
        cases.push_back(c);
        selected.append(o);
    }
    require(!cases.empty(), "현재 데이터 버전의 측정 사례가 없습니다.");
    auto thresholds = s.activeThresholds();
    if (calibration)
        thresholds = EvaluationManager::calibrate(cases);
    else {
        require(s.calibrationGallery == gh && s.calibrationProtocol == s.protocolKey(),
                "현재 목록/정책에 적용한 보정 기준이 필요합니다.");
        require(s.calibrationCaptureContext == ctx,
                "현재 카메라 설정에 적용된 카메라 보정 기준이 필요합니다.");
        for (auto t : thresholds)
            require(std::isfinite(t), "세 모드 임계값을 먼저 보정하세요.");
    }
    QJsonArray modes, ts;
    QStringList names{"편의", "표준", "엄격"};
    double targets[]{.05, .01, .001};
    for (int i = 0; i < 3; ++i) {
        auto m = EvaluationManager::summarize(cases, thresholds[i]);
        m["mode"] = names[i];
        m["target_fpir"] = targets[i];
        auto fp = m["fpir"].toObject();
        m["target_status"] = !calibration && fp["n"].toInt() > 0 && fp["high95"].toDouble(1) <= targets[i]
                                 ? "해당 표본 Wilson 상한 충족 / 일반화 미보장"
                                 : "검증 부족";
        QJsonObject groups;
        for (auto axis : {"yaw", "pitch", "roll", "distance_m", "lighting"}) {
            QSet<QString> vals;
            for (const auto &c : cases)
                if (c.conditions.contains(axis))
                    vals.insert(c.conditions[axis].toVariant().toString() + " [" +
                                c.conditions["angle_source"].toString() + "]");
            for (auto val : vals) {
                std::vector<EvalCase> group;
                for (const auto &c : cases)
                    if (c.conditions.contains(axis) && c.conditions[axis].toVariant().toString() + " [" +
                                                               c.conditions["angle_source"].toString() +
                                                               "]" ==
                                                           val)
                        group.push_back(c);
                groups[QString(axis) + "=" + val] = EvaluationManager::summarize(group, thresholds[i]);
            }
        }
        m["conditions"] = groups;
        modes.append(m);
        ts.append(thresholds[i]);
    }
    std::vector<double> boundaries{-1, 1};
    for (auto &c : cases)
        if (c.searched) {
            boundaries.push_back(c.score);
            if (c.score < 1)
                boundaries.push_back(std::nextafter(c.score, 2.));
        }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    QJsonArray curve;
    for (double t : boundaries)
        curve.append(EvaluationManager::summarize(cases, t));
    return {{"kind", "camera_analysis"},
            {"split", split},
            {"dataset_version", dataset},
            {"created_at", utcNow()},
            {"model_version", model},
            {"gallery_sha256", gh},
            {"context", ctx},
            {"protocol", s.protocolKey()},
            {"sample_count", int(cases.size())},
            {"person_count", people.size()},
            {"unknown_person_count", unknownPeople.size()},
            {"enrolled_person_count", int(users.size())},
            {"session_count", sessions.size()},
            {"modes", modes},
            {"thresholds", ts},
            {"cases", selected},
            {"curve", curve},
            {"known_scores", positive},
            {"unknown_scores", negative},
            {"note", "보정은 최종 검증이 아닙니다. 인원/세션 상관성과 작은 표본에 주의. FPIR/FNIR은 실제 "
                     "검색 사례 분모; 실패는 별도 표시."},
            {"alert_metrics", QJsonValue()},
            {"alert_metrics_note",
             "단일 촬영 사례로 경고 이벤트 오류율은 측정할 수 없습니다. 별도 이벤트 정답 평가 필요."}};
}
Settings CameraCalibration::apply(const QJsonObject &r, const Settings &s, const QString &m,
                                  const std::vector<User> &g) {
    require(r["kind"] == "camera_analysis" && r["split"] == "calibration" &&
                r["context"] == context(s, m, galleryHash(g)),
            "후보 생성 이후 조건이 변경됐거나 보정 보고서가 아닙니다.");
    auto ts = r["thresholds"].toArray();
    require(ts.size() == 3, "세 임계값이 필요합니다.");
    auto recomputed = analyze(r["cases"].toArray(), s, m, g, r["dataset_version"].toString(), true);
    require(recomputed["thresholds"] == r["thresholds"],
            "저장 후보가 측정 사례로 계산한 기준과 일치하지 않습니다.");
    Settings out = s;
    double last = -1;
    for (int i = 0; i < 3; ++i) {
        double t = ts[i].toDouble(NAN);
        require(std::isfinite(t) && t >= last && t <= 1, "임계값 범위/순서 오류");
        out.activeThresholds()[i] = t;
        last = t;
    }
    out.calibrationVersion = r["dataset_version"].toString();
    out.calibrationGallery = galleryHash(g);
    out.calibrationProtocol = s.protocolKey();
    out.calibrationCaptureContext = r["context"].toString();
    out.calibrationHash = QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(r).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
            .toHex());
    // Keep all earlier exclusions so a subsequent calibration cannot silently reuse held-out data.
    for (auto v : r["cases"].toArray()) {
        auto o = v.toObject();
        out.calibrationSessions.append(key(o));
        if (!o["user_id"].toInteger())
            out.calibrationUnknownPeople.append(o["person_id"].toString());
    }
    out.calibrationSessions.removeDuplicates();
    out.calibrationUnknownPeople.removeDuplicates();
    return out;
}
QJsonObject CameraCalibration::audit(const std::vector<User> &users) {
    QJsonArray rows, pairs;
    for (auto &u : users) {
        double maxError = 0;
        for (auto &e : u.embeddings) {
            double n = 0;
            for (float x : e)
                n += double(x) * x;
            maxError = std::max(maxError, std::abs(std::sqrt(n) - 1));
        }
        rows.append(QJsonObject{{"user_id", u.id},
                                {"samples", int(u.embeddings.size())},
                                {"nonstandard_sample_count", u.embeddings.size() != EnrollmentSampleCount &&
                                                               u.embeddings.size() != MultiViewSampleCount},
                                {"legacy_metadata_samples", int(std::count_if(u.views.begin(), u.views.end(),
                                      [](const ViewMetadata &v) { return v.category.isEmpty(); }))},
                                {"loaded_norm_max_error", maxError}});
    }
    for (size_t i = 0; i < users.size(); ++i)
        for (size_t j = i + 1; j < users.size(); ++j) {
            double max = -2, sum = 0;
            int n = 0;
            for (auto &a : users[i].embeddings)
                for (auto &b : users[j].embeddings) {
                    double c = cosine(a, b);
                    if (std::isfinite(c)) {
                        max = std::max(max, c);
                        sum += c;
                        ++n;
                    }
                }
            if (n)
                pairs.append(QJsonObject{
                    {"user_a", users[i].id},
                    {"user_b", users[j].id},
                    {"pairs", n},
                    {"mean_cosine", sum / n},
                    {"max_cosine", max},
                    {"review", max >= .8
                                   ? "높은 교차 유사도: 중복 등록 가능성 수동 확인 (동일 인물 단정 아님)"
                                   : "유사도만으로 인원 관계 판정 불가"}});
        }
    return {{"users", rows},
            {"cross_user_pairs", pairs},
            {"note", "0.8은 중복 검토 안내용 휴리스틱이며 인식 임계값이 아닙니다. 원본 등록 이미지는 "
                     "미보관이므로 이미지 연결 검증 불가. 기존 10/12개 등록은 유지."}};
}
} // namespace fs
