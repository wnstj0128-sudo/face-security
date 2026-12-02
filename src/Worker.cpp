#include "Worker.h"
#include "Database.h"
#include "Evaluation.h"
#include "Enrollment.h"
#include "MultiViewEnrollment.h"
#include "Calibration.h"
#include <QJsonDocument>
#include <QFileInfo>
#include "Tracking.h"
#include "Vision.h"
#include <QPainter>
#include <QFontMetrics>
#include <QUuid>
#include <mutex>
#include <opencv2/imgproc.hpp>
#include <thread>
#include <functional>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif
namespace fs {
namespace {
double ms(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
class ProcessStats {
    Clock::time_point last = Clock::now();
    quint64 ticks = 0;

  public:
    void sample(FramePacket &p) {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS pm{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof(pm)))
            p.memoryMb = pm.WorkingSetSize / 1048576.;
        FILETIME c, e, k, u;
        if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
            auto value = [](FILETIME f) { return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
            quint64 n = value(k) + value(u);
            double wall = ms(last);
            if (ticks && wall > 0)
                p.cpu = std::clamp(double(n - ticks) / 10000. / wall * 100 /
                                       std::max(1u, std::thread::hardware_concurrency()),
                                   0., 100.);
            ticks = n;
            last = Clock::now();
        }
#endif
    }
};
QImage draw(const QImage &frame, const std::vector<Observation> &faces, bool registration) {
    auto image = frame.copy();
    if (image.isNull()) return image;
    QPainter p(&image);
    QFont font("Malgun Gothic");
    font.setPixelSize(std::max(13, frame.width() / 55));
    p.setFont(font);
    for (auto &o : faces) {
        if (registration && !o.registrationEligible) continue;
        QColor c = o.status == Status::Registered ? QColor("#39C98A")
                   : o.status == Status::Unknown  ? QColor("#F05A63")
                                                  : QColor("#F0BC55");
        p.setPen(QPen(c, 2));
        auto b = o.face.box;
        p.drawRect(b.x, b.y, b.width, b.height);
        QString name = registration ? "등록 대상" : o.status == Status::Registered ? o.name : recognitionText(o);
        QString label = QString("#%1 %2 · %3×%4 px").arg(o.trackId).arg(name).arg(b.width).arg(b.height);
        if (std::isfinite(o.similarity))
            label += QString("  %1").arg(o.similarity, 0, 'f', 3);
        int y = std::max(18, b.y - 8);
        int x = std::clamp(b.x, 0, std::max(0, frame.width() - 100));
        const int labelWidth = std::min(std::max(60, b.width), frame.width() - x);
        const QFontMetrics metrics(font);
        p.fillRect(QRect(x, y - 17, labelWidth, 22), QColor(21, 25, 30, 220));
        p.drawText(x + 3, y, metrics.elidedText(label, Qt::ElideRight, labelWidth - 6));
        if (!o.reason.isEmpty())
            p.drawText(x, std::min(frame.height() - 5, b.y + b.height + 18),
                       metrics.elidedText(o.reason, Qt::ElideRight, labelWidth));
    }
    if (registration) {
        const auto roi = RegistrationRegion::bounds({frame.width(), frame.height()});
        p.setPen(QPen(QColor("#FF8A24"), 2, Qt::DashLine));
        p.drawRect(roi.x, roi.y, roi.width, roi.height);
        std::vector<Face> detected;
        for (const auto &o : faces) detected.push_back(o.face);
        QString guidance;
        int selected = RegistrationRegion::select(detected, {frame.width(), frame.height()}, &guidance);
        if (selected >= 0)
            guidance = faces[size_t(selected)].quality.usable
                ? "위치 확인 완료 · 촬영 방향 안내를 따라 주세요"
                : "위치 확인 완료 · 거리보다 아래 품질 원인을 확인하세요";
        p.drawText(roi.x + 4, std::max(16, roi.y - 5),
                   QFontMetrics(font).elidedText(guidance, Qt::ElideRight, roi.width - 8));
    }
    return image;
}
} // namespace

QImage annotateFrame(const cv::Mat &m, const std::vector<Observation> &faces) {
    return draw(toImage(m), faces, false);
}
QImage annotateImage(const QImage &m, const std::vector<Observation> &faces, bool registration) {
    return draw(m, faces, registration);
}
Worker::Worker(Settings s, QString db, Task t, QString a, QObject *p, std::shared_ptr<FrameProvider> provider,
               std::shared_ptr<RuntimeState> runtime)
    : QThread(p), settings_(std::move(s)), dbPath_(QFileInfo(db).absoluteFilePath()), argument_(std::move(a)),
      task_(t), provider_(provider ? std::move(provider) : std::make_shared<FrameProvider>()),
      runtime_(runtime ? std::move(runtime) : std::make_shared<RuntimeState>(settings_)) {}
void Worker::run() {
    QString stage = "MODEL_ERROR";
    struct RegistrationGuard {
        std::shared_ptr<RuntimeState> state;
        ~RegistrationGuard() {
            if (state)
                state->registrationActive(false);
        }
    } guard;
    try {
        emit notice("모델 로딩 중… DB: " + dbPath_);
        VisionPipeline pipeline(settings_);
        stage = "DB_ERROR";
        DatabaseManager db(dbPath_);
        runtime_->reload(db, pipeline.modelVersion());
        auto snapshot = runtime_->gallery();
        if (task_ == Task::Initialize) {
            emit notice(
                QString("모델/DB 검증 완료 · 등록 %1명 · DB: %2").arg(snapshot.users->size()).arg(dbPath_));
            return;
        }
        if (task_ == Task::Evaluate || task_ == Task::Calibrate) {
            auto report = EvaluationManager::run(
                argument_, settings_, *snapshot.users, pipeline, task_ == Task::Calibrate,
                [this] { return isInterruptionRequested(); },
                [this](int a, int b) { emit notice(QString("평가 %1 / %2").arg(a).arg(b)); });
            db.saveEvaluation(report);
            if (task_ == Task::Calibrate) {
                db.saveSettings(settings_);
                runtime_->configure(settings_);
            }
            emit evaluationReady(report, settings_);
            return;
        }
        bool registering = task_ == Task::Register;
        auto initialSettings = runtime_->settings();
        settings_ = initialSettings.first;
        pipeline.configure(settings_);
        if (registering) {
            runtime_->registrationActive(true);
            guard.state = runtime_;
        }
        stage = "CAMERA_ERROR";
        auto lease = provider_->acquire(settings_);
        if (task_ == Task::CaptureCase) {
            auto label = QJsonDocument::fromJson(argument_.toUtf8()).object();
            CameraCalibration::validateLabel(label, *snapshot.users);
            CameraCalibration::validateAppend(label, db.cameraCases());
            auto originalContext =
                CameraCalibration::context(settings_, pipeline.modelVersion(), snapshot.hash);
            emit notice(
                "3초 후 새 프레임 1개를 측정합니다. 실패도 기록하며 좋은 프레임을 골라 재시도하지 않습니다.");
            auto countdown = Clock::now();
            while (ms(countdown) < 3000) {
                if (isInterruptionRequested())
                    return;
                QThread::msleep(10);
            }
            auto before = provider_->latest().sequence;
            CapturedFrame capture;
            auto deadline = Clock::now();
            do {
                if (isInterruptionRequested())
                    return;
                capture = provider_->latest(before);
                if (!capture.error.isEmpty())
                    throw std::runtime_error(capture.error.toStdString());
                if (ms(deadline) > 3000)
                    throw std::runtime_error("측정 시점에 새로운 카메라 프레임 없음");
                QThread::msleep(5);
            } while (capture.image.empty() || capture.sequence <= before);
            auto current = runtime_->settings().first;
            auto gallery = runtime_->gallery();
            if (CameraCalibration::context(current, pipeline.modelVersion(), gallery.hash) != originalContext)
                throw std::runtime_error("측정 중 등록 목록/정책/카메라 조건 변경 — 사례 저장 취소");
            FramePacket packet;
            packet.actualWidth = capture.image.cols;
            packet.actualHeight = capture.image.rows;
            packet.frameSequence = capture.sequence;
            packet.cameraInfo = capture.cameraInfo;
            packet.readMs = capture.readMs;
            packet.frameAgeMs = ms(capture.received);
            packet.modelVersion = pipeline.modelVersion();
            auto begin = Clock::now();
            stage = "MODEL_ERROR";
            packet.faces = pipeline.process(capture.image, *snapshot.users);
            packet.fps = capture.fps;
            packet.detectMs = pipeline.detectMs;
            packet.inferMs = pipeline.inferMs;
            packet.compareMs = pipeline.compareMs;
            packet.totalMs = ms(begin);
            if (isInterruptionRequested())
                return;
            if (CameraCalibration::context(runtime_->settings().first, pipeline.modelVersion(),
                                           runtime_->gallery().hash) != originalContext)
                throw std::runtime_error("추론 중 조건 변경 — 사례 저장 취소");
            emit cameraCaseReady(CameraCalibration::capture(label, packet, settings_, snapshot.hash));
            return;
        }
        auto session = QUuid::createUuid().toString(QUuid::WithoutBraces);
        emit notice(QString("카메라 스트림 공유 · %1 · 세션 %2").arg(registering ? "등록" : "LIVE", session));
        FaceTracker tracker(session), freshTracker("post-enrollment-validation");
        struct CloseEvents {
            FaceTracker &tracker;
            DatabaseManager &db;
            ~CloseEvents() {
                try {
                    for (auto &e : tracker.closeAll(utcNow()))
                        db.saveEvent(e);
                } catch (...) {
                }
            }
        } closeEvents{tracker, db};
        MultiViewCollector collector;
        ProcessStats stats;
        quint64 lastSequence = 0, galleryRevision = snapshot.revision,
                settingsRevision = initialSettings.second, savedSequence = 0;
        qint64 savedId = 0;
        QJsonObject validation;
        auto savedAt = Clock::now(), lastInfer = Clock::now() - std::chrono::seconds(2),
             fpsStart = Clock::now(), lastDbError = lastInfer;
        quint64 insertedEvents = 0, eventWrites = 0;
        quint64 skipped = 0;
        int cycles = 0, inferenceCycles = 0;
        double arcfaceFps = NAN;
        double recognitionFps = 0;
        while (!isInterruptionRequested()) {
            if (ms(lastInfer) < settings_.intervalMs) {
                QThread::msleep(5);
                continue;
            }
            stage = "CAMERA_ERROR";
            auto captured = provider_->latest(lastSequence);
            auto start = Clock::now();
            if (!captured.error.isEmpty())
                throw std::runtime_error(captured.error.toStdString());
            if (ms(captured.received) > 3000)
                throw std::runtime_error("3초 이상 새 카메라 프레임 없음 — 재연결 필요");
            if (captured.image.empty() || captured.sequence == lastSequence ||
                ms(lastInfer) < settings_.intervalMs) {
                QThread::msleep(5);
                continue;
            }
            if (lastSequence && captured.sequence > lastSequence + 1)
                skipped += captured.sequence - lastSequence - 1;
            lastSequence = captured.sequence;
            lastInfer = start;
            auto current = runtime_->settings();
            if (current.second != settingsRevision) {
                if (registering && !savedId && settings_.protocolKey() != current.first.protocolKey())
                    throw std::runtime_error(
                        "등록 중 품질/비교 정책이 변경되었습니다. 새 조건으로 다시 등록해 주세요.");
                bool policyChanged =
                    settings_.protocolKey() != current.first.protocolKey() ||
                    settings_.mode != current.first.mode ||
                    settings_.json()["multiViewThresholds"] != current.first.json()["multiViewThresholds"] ||
                    settings_.json()["thresholds"] != current.first.json()["thresholds"] ||
                    settings_.retentionMargin != current.first.retentionMargin ||
                    settings_.recheckSeconds != current.first.recheckSeconds ||
                    settings_.intervalMs != current.first.intervalMs;
                settings_ = current.first;
                settingsRevision = current.second;
                pipeline.configure(settings_);
                if (policyChanged)
                    tracker.resetDecisions();
            }
            snapshot = runtime_->gallery();
            if (snapshot.revision != galleryRevision) {
                galleryRevision = snapshot.revision;
                tracker.resetDecisions();
            }
            stage = "MODEL_ERROR";
            auto observations = pipeline.process(captured.image, *snapshot.users, registering);
            FramePacket packet;
            packet.received = captured.received;
            packet.readMs = captured.readMs;
            packet.copyMs = captured.copyMs;
            packet.mutexWaitMs = captured.mutexWaitMs;
            packet.cameraInfo = captured.cameraInfo;
            packet.frameAgeMs = ms(captured.received);
            packet.droppedFrames = skipped;
            packet.actualWidth = captured.image.cols;
            packet.actualHeight = captured.image.rows;
            packet.frameSequence = captured.sequence;
            packet.galleryRevision = galleryRevision;
            packet.dbPath = dbPath_;
            packet.modelVersion = pipeline.modelVersion();
            packet.measuredAt = utcNow();
            packet.securityMode = settings_.mode;
            packet.cameraIndex = settings_.camera;
            packet.configuration = settings_.json();
            packet.threshold = settings_.threshold();
            packet.loadedUsers = int(snapshot.users->size());
            for (auto &u : *snapshot.users)
                packet.loadedEmbeddings += int(u.embeddings.size());
            packet.fps = captured.fps;
            packet.detectMs = pipeline.detectMs;
            packet.inferMs = pipeline.inferMs;
            packet.compareMs = pipeline.compareMs;
            if (!std::isfinite(settings_.threshold()))
                packet.validationWarning =
                    "판별 임계값 미설정: 비교 점수는 표시하지만 등록/미등록 확정은 하지 않습니다.";
            else if (settings_.calibrationGallery.isEmpty() ||
                     settings_.calibrationGallery != snapshot.hash ||
                     settings_.calibrationProtocol != settings_.protocolKey() ||
                     (!settings_.calibrationCaptureContext.isEmpty() &&
                      settings_.calibrationCaptureContext !=
                          CameraCalibration::context(settings_, pipeline.modelVersion(), snapshot.hash)))
                packet.validationWarning =
                    "실험용 임계값 / 현재 등록 목록·정책의 성능 검증 부족 (임계값 유지)";
            if (registering) {
                if (!savedId) {
                    auto guide = collector.consume(observations, start, captured.image.size(), settings_);
                    emit registrationProgress(int(collector.samples().size()), MultiViewSampleCount, guide);
                    emit enrollmentCoverage(collector.coverage());
                    // Paused/failed collection keeps its camera lease and preview until explicit cancel.
                    // Failed collectors discard partial samples and require a new registration session.
                    if (collector.complete() && !isInterruptionRequested()) {
                        stage = "DB_ERROR";
                        savedId = db.addMultiViewUser(argument_, collector.samples(), pipeline.modelVersion(),
                                                      enrollmentUserId_);
                        savedSequence = captured.sequence;
                        savedAt = Clock::now();
                        runtime_->reload(db, pipeline.modelVersion());
                        auto stored = runtime_->gallery();
                        double maxError = 0;
                        int count = 0;
                        for (auto &u : *stored.users)
                            if (u.id == savedId) {
                                for (size_t i = 0; i < u.embeddings.size(); ++i) {
                                    if (i >= u.views.size() || u.views[i].session != collector.session())
                                        continue;
                                    for (size_t j = 0; j < 512; ++j)
                                        maxError = std::max(
                                            maxError, std::abs(double(u.embeddings[i][j]) -
                                                               collector.samples().at(count).embedding[j]));
                                    ++count;
                                }
                            }
                        validation = {{"user_id", savedId},
                                      {"stored_samples", count},
                                      {"dimension", 512},
                                      {"max_roundtrip_error", maxError},
                                      {"db_path", dbPath_},
                                      {"gallery_revision", qint64(stored.revision)},
                                      {"saved_frame_sequence", qint64(savedSequence)},
                                      {"fresh_frame_verified", false}};
                        emit registrationSaved(savedId);
                        emit registrationProgress(
                            MultiViewSampleCount, MultiViewSampleCount,
                            "얼굴 등록이 완료되었습니다. 카메라를 보며 새 프레임 인식 확인을 기다려 주세요.");
                    }
                } else if (captured.sequence > savedSequence && ms(savedAt) >= 800) {
                    validation["fresh_frame_sequence"] = qint64(captured.sequence);
                    validation["threshold"] = std::isfinite(settings_.threshold())
                                                  ? QJsonValue(settings_.threshold())
                                                  : QJsonValue();
                    auto selectedFace = std::find_if(observations.begin(), observations.end(),
                        [](const Observation &o) { return o.registrationEligible; });
                    if (selectedFace != observations.end()) {
                        auto &o = *selectedFace;
                        validation["top1_user_id"] = o.top1UserId;
                        validation["top1_similarity"] =
                            std::isfinite(o.similarity) ? QJsonValue(o.similarity) : QJsonValue();
                        validation["reason"] = o.reason;
                        std::vector<Observation> selected{ o };
                        freshTracker.update(selected, start, settings_, utcNow());
                        if (selected[0].status == Status::Registered && selected[0].userId == savedId) {
                            validation["fresh_frame_verified"] = true;
                            validation["matched_name"] = selected[0].name;
                            emit registrationValidated(validation);
                            return;
                        }
                    }
                    if (ms(savedAt) > 12000) {
                        validation["reason"] = std::isfinite(settings_.threshold())
                                                   ? "새 프레임 최종 일치 미확인 — 진단 필요"
                                                   : "임계값 미설정 — 저장 성공과 인식 성공은 별개";
                        emit registrationValidated(validation);
                        return;
                    }
                }
            } else {
                auto wall = utcNow();
                auto tracks = tracker.update(observations, start, settings_, wall);
                for (auto &closed : tracker.takeClosed()) {
                    try { db.saveEvent(closed); }
                    catch (const std::exception &e) { emit notice("종료 이벤트 DB 기록 실패: " + QString::fromUtf8(e.what())); }
                }
                for (size_t i = 0; i < tracks.size(); ++i) {
                    auto &t = *tracks[i];
                    // No event for an unconfirmed first observation or UNKNOWN candidate.
                    if (!t.event.id && observations[i].status == Status::Uncertain)
                        continue;
                    EventManager::update(t, observations[i], wall, captured.image);
                    bool sound = AlertManager::shouldAlert(t, start, settings_);
                    try {
                        if (!t.event.id || sound || t.persistedStatus != t.event.status ||
                            std::chrono::duration<double>(start - t.lastSaved).count() >= 1.) {
                            bool inserting = !t.event.id;
                            db.saveEvent(t.event);
                            ++eventWrites;
                            if (inserting)
                                ++insertedEvents;
                            t.lastSaved = start;
                            t.persistedStatus = t.event.status;
                        }
                    } catch (const std::exception &e) {
                        if (sound) {
                            t.event.alert = false;
                            t.event.alertAt.clear();
                            t.alerted = false;
                        }
                        sound = false;
                        if (ms(lastDbError) > 3000) {
                            emit notice("DB 기록 실패: " + QString::fromUtf8(e.what()));
                            lastDbError = start;
                        }
                    }
                    packet.events.push_back(t.event);
                    if (sound && t.event.id)
                        emit alarm(t.event);
                }
                if (runtime_->registering())
                    packet.message = "얼굴 등록 병행 중 — 대상 동일성 미확정, 모든 감시/경고 정책 유지";
            }
            ++cycles;
            if (std::any_of(observations.begin(), observations.end(), [](const Observation &o) { return o.inferencePassed; }))
                ++inferenceCycles;
            if (ms(fpsStart) >= 1000) {
                recognitionFps = cycles / (ms(fpsStart) / 1000.);
                arcfaceFps = inferenceCycles / (ms(fpsStart) / 1000.);
                cycles = 0;
                inferenceCycles = 0;
                fpsStart = Clock::now();
            }
            packet.recognitionFps = recognitionFps;
            packet.detectionFps = recognitionFps;
            packet.arcfaceFps = arcfaceFps;
            packet.createdTracks = tracker.createdTracks();
            packet.insertedEvents = insertedEvents;
            packet.eventWrites = eventWrites;
            packet.faces = std::move(observations);
            packet.frameCode = packet.faces.empty() ? ReasonCode::NoFace : packet.faces.front().code;
            packet.totalMs = ms(start);
            stats.sample(packet);
            if (!pending_.exchange(true)) {
                packet.image = toImage(captured.image);
                emit frame(std::move(packet));
            }
        }
        stage = "DB_ERROR";
        for (auto &closed : tracker.closeAll(utcNow()))
            db.saveEvent(closed);
        if (savedId) {
            validation["reason"] = "저장 후 새 프레임 검증 취소됨";
            emit registrationValidated(validation);
        }
    } catch (const std::exception &e) {
        emit failure(stage + ": " + QString::fromUtf8(e.what()));
    } catch (...) {
        emit failure(stage + ": 알 수 없는 처리 오류");
    }
}
} // namespace fs
