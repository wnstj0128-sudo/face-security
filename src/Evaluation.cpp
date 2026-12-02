#include "Evaluation.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <opencv2/imgcodecs.hpp>
#include <set>
#include <stdexcept>
namespace fs {
QJsonObject binomial(int errors, int n) {
    QJsonObject o{{"errors", errors}, {"n", n}};
    if (!n) {
        o["rate"] = QJsonValue();
        o["low95"] = QJsonValue();
        o["high95"] = QJsonValue();
        o["validation"] = "측정 전";
        return o;
    }
    double p = double(errors) / n, z = 1.95996398454, d = 1 + z * z / n, center = (p + z * z / (2 * n)) / d,
           half = z * std::sqrt(p * (1 - p) / n + z * z / (4. * n * n)) / d;
    o["rate"] = p;
    o["low95"] = std::max(0., center - half);
    o["high95"] = std::min(1., center + half);
    o["validation"] = "Wilson 95%; 사람/세션 상관성으로 추가 불확실성 가능";
    return o;
}
QJsonObject EvaluationManager::summarize(const std::vector<EvalCase> &cases, double t) {
    if (!std::isfinite(t) || t < -1 || t > 1)
        throw std::runtime_error("평가에는 유효한 코사인 임계값이 필요합니다.");
    int n = int(cases.size()), miss = 0, uncertain = 0, unknownSearch = 0, knownSearch = 0, fp = 0, fn = 0,
        wrong = 0, known = 0, unknown = 0, correct = 0;
    double ms = 0;
    for (auto &c : cases) {
        ms += c.ms;
        if (c.truth)
            known++;
        else
            unknown++;
        if (!c.detected)
            miss++;
        else if (!c.searched)
            uncertain++;
        if (!c.searched)
            continue;
        bool accepted = c.score >= t;
        if (!c.truth) {
            unknownSearch++;
            if (accepted)
                fp++;
        } else {
            knownSearch++;
            if (!accepted || c.bestUser != c.truth)
                fn++;
            if (accepted && c.bestUser != c.truth)
                wrong++;
            if (accepted && c.bestUser == c.truth)
                correct++;
        }
    }
    return {{"threshold", t},
            {"fpir", binomial(fp, unknownSearch)},
            {"fnir", binomial(fn, knownSearch)},
            {"known_identification_success", binomial(correct, knownSearch)},
            {"wrong_identity", binomial(wrong, knownSearch)},
            {"detection_miss", binomial(miss, n)},
            {"uncertain", binomial(uncertain, n)},
            {"known_end_to_end_failure", binomial(known - correct, known)},
            {"known_cases", known},
            {"unknown_cases", unknown},
            {"mean_processing_ms", n ? QJsonValue(ms / n) : QJsonValue()}};
}
std::array<double, 3> EvaluationManager::calibrate(const std::vector<EvalCase> &cases) {
    std::vector<double> negatives;
    int positive = 0;
    for (auto &c : cases)
        if (c.searched) {
            if (!std::isfinite(c.score) || c.score < -1 || c.score > 1)
                throw std::runtime_error("보정 유사도 값이 유효하지 않습니다.");
            if (!c.truth)
                negatives.push_back(c.score);
            else
                positive++;
        }
    if (negatives.empty() || !positive)
        throw std::runtime_error("임계값 조정에는 검색 가능한 등록자와 미등록자 사례가 모두 필요합니다.");
    std::sort(negatives.begin(), negatives.end(), std::greater<double>());
    std::array<double, 3> out;
    std::array<double, 3> targets{.05, .01, .001};
    for (int i = 0; i < 3; ++i) {
        size_t allowed = size_t(std::floor(targets[i] * negatives.size()));
        double t = std::nextafter(negatives.at(allowed), 2.);
        if (t > 1)
            throw std::runtime_error("미등록 유사도가 1입니다. 데이터 누출 또는 중복을 확인하세요.");
        out[i] = t;
    }
    return out;
}
QJsonObject EvaluationManager::evaluateEvents(const QString &path, const std::vector<Event> &events) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("이벤트 평가 manifest 읽기 실패");
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(file.readAll(), &err);
    auto root = doc.object();
    auto cases = root["exposures"].toArray();
    if (err.error != QJsonParseError::NoError || root["dataset_version"].toString().isEmpty() ||
        cases.isEmpty() || !root["consent_obtained"].toBool())
        throw std::runtime_error("이벤트 정답 데이터의 버전·동의·exposures를 확인하세요.");
    int known = 0, unknown = 0, falseAlerts = 0, missed = 0, duplicates = 0, delays = 0;
    double delaySum = 0;
    QSet<QString> keys, people, usedTracks;
    QJsonArray detail;
    for (auto value : cases) {
        auto c = value.toObject();
        QString person = c["person_id"].toString(), session = c["session_id"].toString();
        auto first = QDateTime::fromString(c["visible_at"].toString(), Qt::ISODateWithMs);
        auto last = QDateTime::fromString(c["last_visible_at"].toString(), Qt::ISODateWithMs);
        QString key = person + "/" + session;
        if (person.isEmpty() || session.isEmpty() || keys.contains(key) || !first.isValid() ||
            !last.isValid() || first > last || !c["registered"].isBool())
            throw std::runtime_error("독립 인원/세션, UTC 관측 시작·종료와 registered 정답이 필요합니다.");
        keys.insert(key);
        people.insert(person);
        QSet<int> tracks;
        for (auto t : c["track_ids"].toArray()) {
            int id = t.toInt();
            QString track = session + "/" + QString::number(id);
            if (id <= 0 || usedTracks.contains(track))
                throw std::runtime_error(
                    "추적 ID는 한 정답 인원에게만 연결할 수 있습니다. 교차 시 수동 검토 필요.");
            bool found = std::any_of(events.begin(), events.end(),
                                     [&](const Event &e) { return e.session == session && e.trackId == id; });
            if (!found)
                throw std::runtime_error(
                    "정답의 추적 ID가 조회 기록에 없습니다. 세션/ID와 10,000건 조회 한계를 확인하세요.");
            usedTracks.insert(track);
            tracks.insert(id);
        }
        int alarms = 0;
        QDateTime earliest;
        for (auto &e : events)
            if (e.session == session && tracks.contains(e.trackId) && e.alert) {
                auto at = QDateTime::fromString(e.alertAt, Qt::ISODateWithMs);
                if (!at.isValid())
                    throw std::runtime_error("경고 발생 시각이 없는 구버전 기록은 지연 평가 불가");
                if (at >= first && at <= last) {
                    alarms++;
                    if (!earliest.isValid() || at < earliest)
                        earliest = at;
                }
            }
        bool registered = c["registered"].toBool();
        if (registered) {
            known++;
            if (alarms)
                falseAlerts++;
        } else {
            unknown++;
            if (!alarms)
                missed++;
            else {
                delaySum += first.msecsTo(earliest) / 1000.;
                delays++;
            }
        }
        duplicates += std::max(0, alarms - 1);
        QJsonObject row{{"person_id", person},
                        {"session_id", session},
                        {"registered", registered},
                        {"alarms", alarms},
                        {"duplicate_alerts", std::max(0, alarms - 1)},
                        {"delay_seconds",
                         earliest.isValid() ? QJsonValue(first.msecsTo(earliest) / 1000.) : QJsonValue()}};
        detail.append(row);
    }
    return {{"kind", "event_evaluation"},
            {"dataset_version", root["dataset_version"]},
            {"manifest_sha256", fileHash(path)},
            {"created_at", utcNow()},
            {"sample_count", cases.size()},
            {"person_count", people.size()},
            {"session_count", keys.size()},
            {"registered_false_alert_rate", binomial(falseAlerts, known)},
            {"unknown_missed_alert_rate", binomial(missed, unknown)},
            {"mean_unknown_alert_delay_seconds", delays ? QJsonValue(delaySum / delays) : QJsonValue()},
            {"alert_delay_n", delays},
            {"duplicate_alert_count", duplicates},
            {"cases", detail},
            {"note", "관리자가 실제 인원과 추적 ID를 연결한 정답에 기반. track_ids=[]인 미검출 인원도 분모에 "
                     "포함. 프레임 FPIR/FNIR과 구분."}};
}
QJsonObject EvaluationManager::run(const QString &path, Settings &s, const std::vector<User> &gallery,
                                   VisionPipeline &pipeline, bool calibration,
                                   const std::function<bool()> &cancel,
                                   const std::function<void(int, int)> &progress) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw std::runtime_error("평가 manifest 열기 실패");
    QJsonParseError parse;
    auto doc = QJsonDocument::fromJson(f.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        throw std::runtime_error("평가 JSON 형식 오류");
    auto manifest = doc.object();
    auto samples = manifest["samples"].toArray();
    QString split = manifest["split"].toString(), version = manifest["dataset_version"].toString();
    if (version.isEmpty() || samples.isEmpty() || !manifest["consent_obtained"].toBool() ||
        !manifest["enrollment_disjoint"].toBool())
        throw std::runtime_error("데이터 버전, 동의, 등록 촬영과 분리 여부, samples를 확인하세요.");
    if (split != (calibration ? "calibration" : "test"))
        throw std::runtime_error("조정용 calibration과 최종 test 데이터셋을 분리하세요.");
    auto gh = galleryHash(gallery);
    if (!calibration) {
        for (double t : s.activeThresholds())
            if (!std::isfinite(t))
                throw std::runtime_error("세 모드의 임계값을 먼저 조정하세요.");
        if (!s.calibrationGallery.isEmpty() &&
            (gh != s.calibrationGallery || s.protocolKey() != s.calibrationProtocol))
            throw std::runtime_error(
                "등록 데이터 또는 품질/비교 정책이 조정 이후 변경되었습니다. 재조정하세요.");
    }
    std::set<qint64> validUsers;
    for (auto &u : gallery)
        if (!u.embeddings.empty())
            validUsers.insert(u.id);
    if (validUsers.empty())
        throw std::runtime_error("평가할 등록 데이터 없음");
    std::vector<EvalCase> cases;
    QSet<QString> sessions, hashes, ids, people, unknownPeople;
    QStringList files;
    int index = 0;
    for (auto item : samples) {
        if (cancel())
            throw std::runtime_error("평가 취소됨");
        auto v = item.toObject();
        EvalCase c;
        c.id = v["id"].toString();
        c.person = v["person_id"].toString();
        c.session = v["session_id"].toString();
        c.truth = v["user_id"].toInteger();
        c.conditions = v["conditions"].toObject();
        if ((c.conditions.contains("yaw") || c.conditions.contains("pitch") ||
             c.conditions.contains("roll")) &&
            c.conditions["angle_source"].toString().isEmpty())
            throw std::runtime_error("각도 조건에는 angle_source(실측/통제/사람 추정)를 명시하세요.");
        if (c.id.isEmpty() || c.person.isEmpty() || c.session.isEmpty() || ids.contains(c.id) ||
            sessions.contains(c.person + "/" + c.session))
            throw std::runtime_error(
                "고유 id, person_id, session_id 필요. 같은 사람/세션에서 한 사례만 사용하세요.");
        if (!v.contains("user_id") || c.truth < 0 || (c.truth && !validUsers.count(c.truth)))
            throw std::runtime_error("user_id는 등록 ID 또는 미등록자 0이어야 합니다.");
        QString file = QDir(QFileInfo(path).absolutePath()).absoluteFilePath(v["path"].toString());
        c.hash = fileHash(file);
        QString sessionKey = c.person + "/" + c.session;
        if (hashes.contains(c.hash))
            throw std::runtime_error("같은 이미지/영상을 여러 독립 사례로 중복 사용했습니다.");
        if (!calibration &&
            (s.calibrationFiles.contains(c.hash) || s.calibrationSessions.contains(sessionKey) ||
             (!c.truth && s.calibrationUnknownPeople.contains(c.person))))
            throw std::runtime_error("조정/시험 간 파일, 촬영 세션 또는 미등록 인원 중복");
        ids.insert(c.id);
        sessions.insert(sessionKey);
        hashes.insert(c.hash);
        people.insert(c.person);
        if (!c.truth)
            unknownPeople.insert(c.person);
        files << c.hash;
        cv::Mat image;
        if (v.contains("timestamp_ms")) {
            cv::VideoCapture cap(file.toStdString());
            double requested = v["timestamp_ms"].toDouble(-1);
            if (!cap.isOpened() || requested < 0 || !cap.set(cv::CAP_PROP_POS_MSEC, requested) ||
                !cap.read(image))
                throw std::runtime_error("영상의 지정 시각 읽기 실패");
            c.conditions["requested_timestamp_ms"] = requested;
            c.conditions["decoded_timestamp_ms"] = cap.get(cv::CAP_PROP_POS_MSEC);
        } else {
            QFile img(file);
            if (!img.open(QIODevice::ReadOnly))
                throw std::runtime_error("이미지 읽기 실패");
            auto bytes = img.readAll();
            std::vector<uchar> buffer(bytes.begin(), bytes.end());
            image = cv::imdecode(buffer, cv::IMREAD_COLOR);
        }
        if (image.empty())
            throw std::runtime_error(("이미지 디코딩 실패: " + file).toStdString());
        auto start = Clock::now();
        auto obs = pipeline.process(image, gallery);
        c.ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        c.detected = !obs.empty();
        c.conditions["actual_width"] = image.cols;
        c.conditions["actual_height"] = image.rows;
        c.conditions["actual_resolution"] = QString("%1x%2").arg(image.cols).arg(image.rows);
        if (obs.size() == 1) {
            auto &o = obs[0];
            c.aligned = o.alignmentPassed;
            c.searched = o.quality.usable && std::isfinite(o.similarity);
            c.score = o.similarity;
            c.quality = o.quality;
            c.faceSize = o.face.box.size();
            c.reason = o.reason;
            // Recompare without rejection to recover nearest ID regardless of current threshold.
            Settings ranking = s;
            ranking.activeThresholds().fill(-1.);
            RecognitionPolicy::compare(o, gallery, ranking);
            c.bestUser = o.userId;
        } else
            c.reason = obs.empty() ? "검출 실패" : "복수 얼굴 — 단일 대상 평가 사례 필요";
        cases.push_back(c);
        progress(++index, int(samples.size()));
    }
    if (calibration) {
        s.calibrationCaptureContext.clear();
        s.activeThresholds() = calibrate(cases);
        s.calibrationVersion = version;
        s.calibrationHash = fileHash(path);
        s.calibrationGallery = gh;
        s.calibrationProtocol = s.protocolKey();
        s.calibrationSessions = sessions.values();
        s.calibrationFiles = files;
        s.calibrationUnknownPeople = unknownPeople.values();
    }
    QJsonArray modes;
    QStringList names{"편의", "표준", "엄격"};
    std::array<double, 3> targets{.05, .01, .001};
    for (int i = 0; i < 3; ++i) {
        auto report = summarize(cases, s.activeThresholds()[i]);
        report["mode"] = names[i];
        report["target_fpir"] = targets[i];
        auto fp = report["fpir"].toObject();
        report["target_status"] =
            !calibration && fp["n"].toInt() > 0 && fp["high95"].toDouble(1) <= targets[i]
                ? "해당 표본 Wilson 상한 충족 / 일반화 미보장"
                : "검증 부족";
        QJsonObject groups;
        for (auto key : {"yaw", "pitch", "roll", "distance_m", "lighting", "camera", "actual_resolution"}) {
            auto conditionKey = [key](const EvalCase &c) {
                QString value = c.conditions[key].toVariant().toString();
                if (QStringList{"yaw", "pitch", "roll"}.contains(key))
                    value += " [" + c.conditions["angle_source"].toString() + "]";
                return value;
            };
            QSet<QString> values;
            for (auto &c : cases)
                if (c.conditions.contains(key))
                    values.insert(conditionKey(c));
            for (auto &value : values) {
                std::vector<EvalCase> group;
                for (auto &c : cases)
                    if (c.conditions.contains(key) && conditionKey(c) == value)
                        group.push_back(c);
                groups[QString(key) + "=" + value] = summarize(group, s.activeThresholds()[i]);
            }
        }
        report["conditions"] = groups;
        modes.append(report);
    }
    QJsonArray detail;
    for (auto &c : cases) {
        QJsonObject o{{"id", c.id},
                      {"person_id", c.person},
                      {"session_id", c.session},
                      {"user_id", c.truth},
                      {"nearest_user_id", c.bestUser},
                      {"detected", c.detected},
                      {"aligned", c.aligned},
                      {"searched", c.searched},
                      {"similarity", std::isfinite(c.score) ? QJsonValue(c.score) : QJsonValue()},
                      {"processing_ms", c.ms},
                      {"reason", c.reason},
                      {"conditions", c.conditions},
                      {"face_width", c.faceSize.width},
                      {"face_height", c.faceSize.height},
                      {"brightness", c.quality.brightness},
                      {"laplacian_variance", c.quality.sharpness},
                      {"eye_pixels", c.quality.eyeDistance},
                      {"pose_source", c.quality.pose.source},
                      {"width_ratio", c.quality.widthRatio},
                      {"height_ratio", c.quality.heightRatio},
                      {"area_ratio", c.quality.areaRatio}};
        o["estimated_yaw"] = c.quality.pose.yaw ? QJsonValue(*c.quality.pose.yaw) : QJsonValue();
        o["estimated_pitch"] = c.quality.pose.pitch ? QJsonValue(*c.quality.pose.pitch) : QJsonValue();
        o["estimated_roll"] = c.quality.pose.roll ? QJsonValue(*c.quality.pose.roll) : QJsonValue();
        QJsonArray decisions;
        for (int i = 0; i < 3; ++i) {
            bool accepted = c.searched && c.score >= s.activeThresholds()[i];
            QString status = !c.detected   ? "detection_miss"
                             : !c.searched ? "uncertain"
                             : accepted    ? "registered"
                                           : "unknown";
            decisions.append(QJsonObject{
                {"mode", names[i]},
                {"threshold", s.activeThresholds()[i]},
                {"status", status},
                {"predicted_user_id", accepted ? c.bestUser : 0},
                {"correct", c.searched ? QJsonValue(c.truth ? (accepted && c.bestUser == c.truth) : !accepted)
                                       : QJsonValue()},
                {"wrong_registered_identity", bool(c.truth && accepted && c.bestUser != c.truth)}});
        }
        o["mode_results"] = decisions;
        detail.append(o);
    }
    return {{"dataset_version", version},
            {"manifest_sha256", fileHash(path)},
            {"split", split},
            {"created_at", utcNow()},
            {"sample_count", int(cases.size())},
            {"person_count", people.size()},
            {"unknown_person_count", unknownPeople.size()},
            {"enrolled_person_count", int(gallery.size())},
            {"session_count", sessions.size()},
            {"model_name", "buffalo_l/w600k_r50"},
            {"model_version", pipeline.modelVersion()},
            {"yunet_sha256", fileHash(s.detectorPath)},
            {"gallery_sha256", gh},
            {"settings", s.json()},
            {"modes", modes},
            {"cases", detail},
            {"denominators", "FPIR/FNIR: 실제 특징 검색 수행 사례. 검출/품질 실패 별도; "
                             "known_end_to_end_failure는 실패 전체 포함."},
            {"alert_metrics", QJsonValue()},
            {"alert_metrics_note",
             "단일 이미지/영상 표본 평가는 경고 이벤트 평가가 아님. 실시간 이벤트의 정답 라벨링 실험 필요."}};
}
} // namespace fs
