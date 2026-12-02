#include "Worker.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTemporaryDir>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <opencv2/imgcodecs.hpp>
#include <thread>
#include <iostream>
using namespace fs;
class ReplaySource : public FrameSource {
    cv::Mat image_;

  public:
    explicit ReplaySource(cv::Mat image) : image_(std::move(image)) {}
    void open(const Settings &) override {}
    bool read(cv::Mat &m) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
        m = image_.clone();
        return true;
    }
    void close() override {}
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    qRegisterMetaType<FramePacket>();
    qRegisterMetaType<Event>();
    qRegisterMetaType<Settings>();
    QCommandLineParser p;
    p.addHelpOption();
    p.addOption({"delete-history", "Delete an active event while monitoring continues"});
    p.addOption({"stability", "Run event lifecycle fixture instead of cache fixture"});
    p.addOption({"models", "Model directory", "path", "models"});
    p.addOption({"image", "Existing one-face fixture", "path"});
    p.addOption({"output", "JSON evidence", "path"});
    p.process(app);
    QJsonObject result;
    QString failure;
    try {
        cv::Mat image = cv::imread(p.value("image").toStdString());
        if (image.empty())
            throw std::runtime_error("Image missing");
        Settings s;
        s.thresholds.fill(.99); // SAME-IMAGE serialization fixture only; never applied to user DB.
        s.detectorPath = p.value("models") + "/face_detection_yunet_2023mar.onnx";
        s.recognizerPath = p.value("models") + "/w600k_r50.onnx";
        VisionPipeline pipeline(s);
        auto enrollment = pipeline.process(image, {}, true);
        auto monitoring = pipeline.process(image, {}, false);
        if (enrollment.size() != 1 || monitoring.size() != 1 || !enrollment[0].inferencePassed ||
            !monitoring[0].inferencePassed)
            throw std::runtime_error("Fixture requires one usable face");
        result["registration_live_preprocessing_similarity"] =
            cosine(enrollment[0].embedding, monitoring[0].embedding);
        QTemporaryDir temp;
        QString path = temp.filePath("fixture.db");
        DatabaseManager db(path);
        auto hub = std::make_shared<FrameProvider>([image] { return std::make_unique<ReplaySource>(image); });
        auto runtime = std::make_shared<RuntimeState>(s);
        Worker worker(s, path, Worker::Task::Monitor, {}, nullptr, hub, runtime);
        int phase = 0, packets = 0, alarms = 0;
        auto phaseSince = Clock::now();
        quint64 maxInserts = 0;
        QObject::connect(&worker, &Worker::alarm, &app, [&](Event) { ++alarms; });
        qint64 user = 0;
        quint64 startRevision = 0;
        QJsonArray transitions;
        QObject::connect(&worker, &Worker::failure, &app, [&](QString e) {
            failure = e;
            worker.requestInterruption();
        });
        QObject::connect(&worker, &Worker::frame, &app, [&](FramePacket packet) {
            ++packets;
            worker.acknowledge();
            if (packet.faces.empty())
                return;
            auto &o = packet.faces[0];
            transitions.append(QJsonObject{
                {"sequence", qint64(packet.frameSequence)},
                {"gallery_revision", qint64(packet.galleryRevision)},
                {"reason", reasonKey(o.code)},
                {"loaded_embeddings", packet.loadedEmbeddings},
                {"similarity", std::isfinite(o.similarity) ? QJsonValue(o.similarity) : QJsonValue()}});
            try {
                if (p.isSet("delete-history")) {
                    maxInserts = std::max(maxInserts, packet.insertedEvents);
                    if (phase == 0) {
                        Embedding different(512, 0);
                        different[0] = 1;
                        user = db.addUser("synthetic mismatch", std::vector<Embedding>(15, different),
                                          pipeline.modelVersion());
                        runtime->reload(db, pipeline.modelVersion());
                        phase = 1;
                    } else if (phase == 1 && o.status == Status::Unknown && !db.events().empty()) {
                        result["confirmed_unknown_before_delete"] = true;
                        result["track_before_delete"] = o.trackId;
                        db.deleteEvents({}, true);
                        phase = 2;
                        phaseSince = Clock::now();
                    } else if (phase == 2 &&
                               std::chrono::duration<double>(Clock::now() - phaseSince).count() > 3) {
                        result["record_stays_deleted"] = db.events().empty();
                        result["track_preserved"] = o.trackId == result["track_before_delete"].toInt();
                        result["unknown_continues"] = o.status == Status::Unknown;
                        result["insert_count"] = qint64(maxInserts);
                        result["alarm_count"] = alarms;
                        phase = 3;
                        worker.requestInterruption();
                    }
                    return;
                }
                if (p.isSet("stability")) {
                    maxInserts = std::max(maxInserts, packet.insertedEvents);
                    result["capture_fps"] = packet.fps;
                    result["recognition_fps"] = packet.recognitionFps;
                    result["cpu_percent"] = packet.cpu;
                    result["memory_mb"] = packet.memoryMb;
                    result["inference_ms"] = packet.inferMs;
                    result["track_creations"] = qint64(packet.createdTracks);
                    result["live_event_writes"] = qint64(packet.eventWrites);
                    auto elapsed = std::chrono::duration<double>(Clock::now() - phaseSince).count();
                    if (phase == 0) {
                        Embedding different(512, 0);
                        different[0] = 1;
                        user = db.addUser("synthetic impostor gallery", std::vector<Embedding>(15, different),
                                          pipeline.modelVersion());
                        runtime->reload(db, pipeline.modelVersion());
                        phase = 1;
                        phaseSince = Clock::now();
                    } else if (phase == 1 && o.status == Status::Unknown && elapsed > 3.) {
                        result["unknown_confirmed"] = true;
                        s.minBrightness = 254;
                        s.maxBrightness = 255;
                        runtime->configure(s);
                        phase = 2;
                        phaseSince = Clock::now();
                    } else if (phase == 2 && elapsed > 1. && o.code == ReasonCode::LowQuality) {
                        result["poor_quality_not_unknown"] = o.status == Status::Uncertain;
                        s.minBrightness = 45;
                        s.maxBrightness = 215;
                        runtime->configure(s);
                        phase = 3;
                        phaseSince = Clock::now();
                    } else if (phase == 3 && o.status == Status::Unknown) {
                        db.deleteUser(user);
                        user = db.addUser("same image serialization",
                                          std::vector<Embedding>(15, enrollment[0].embedding),
                                          pipeline.modelVersion());
                        runtime->reload(db, pipeline.modelVersion());
                        phase = 4;
                    } else if (phase == 4 && o.status == Status::Registered) {
                        result["registered_recovery"] = true;
                        phase = 5;
                        worker.requestInterruption();
                    }
                    return;
                }
                if (phase == 0 && o.code == ReasonCode::NoEnrollment) {
                    startRevision = packet.galleryRevision;
                    user = db.addUser("serialization fixture - not a participant",
                                      std::vector<Embedding>(15, enrollment[0].embedding),
                                      pipeline.modelVersion());
                    runtime->reload(db, pipeline.modelVersion());
                    phase = 1;
                } else if (phase == 1 && o.status == Status::Registered && o.userId == user) {
                    result["new_gallery_recognized_without_worker_restart"] =
                        packet.galleryRevision > startRevision;
                    result["threshold_preserved"] = packet.threshold == .99;
                    result["matched_similarity"] = o.similarity;
                    s.thresholds.fill(NAN);
                    runtime->configure(s);
                    phase = 2;
                } else if (phase == 2 && o.code == ReasonCode::ThresholdUnset) {
                    result["unset_threshold_is_explicit"] = true;
                    db.deleteUser(user);
                    runtime->reload(db, pipeline.modelVersion());
                    phase = 3;
                } else if (phase == 3 && o.code == ReasonCode::NoEnrollment) {
                    result["deletion_visible_without_restart"] = packet.loadedEmbeddings == 0;
                    phase = 4;
                    worker.requestInterruption();
                }
            } catch (const std::exception &e) {
                failure = e.what();
                worker.requestInterruption();
            }
        });
        QObject::connect(&worker, &QThread::finished, &app, &QCoreApplication::quit);
        QTimer::singleShot(20000, &app, [&] {
            failure = "Fixture timeout";
            worker.requestInterruption();
        });
        worker.start();
        app.exec();
        worker.wait();
        result["success"] = failure.isEmpty() &&
                            phase == (p.isSet("delete-history") ? 3
                                      : p.isSet("stability")    ? 5
                                                                : 4) &&
                            result["registration_live_preprocessing_similarity"].toDouble() > .999999;
        result["packets"] = packets;
        result["camera_source_open_count"] = hub->openCount();
        result["transitions"] = transitions;
        result["metadata_events_saved"] = int(db.events().size());
        if (p.isSet("delete-history"))
            result["success"] = result["success"].toBool() && result["record_stays_deleted"].toBool() &&
                                result["track_preserved"].toBool() && result["unknown_continues"].toBool() &&
                                maxInserts == 1 && alarms == 1 && db.events().empty();
        if (p.isSet("stability")) {
            result["audible_alert_requests"] = alarms;
            result["event_inserts"] = qint64(maxInserts);
            result["closed_on_stop"] = db.events().size() == 1 && !db.events()[0].closedAt.isEmpty();
            result["success"] = result["success"].toBool() && db.events().size() == 1 && alarms == 1 &&
                                maxInserts == 1 && result["closed_on_stop"].toBool();
        }
    } catch (const std::exception &e) {
        failure = e.what();
        result["success"] = false;
    }
    result["failure"] = failure;
    result["note"] = "Real YuNet/ArcFace, repeated static fixture frames, fifteen repeated DB fixture "
                     "vectors, threshold .99 exclusively in temporary DB. Tests pipeline parity and live "
                     "cache invalidation, NOT independent recognition accuracy or enrollment diversity.";
    auto bytes = QJsonDocument(result).toJson();
    std::cout << bytes.constData();
    if (p.isSet("output")) {
        QFile f(p.value("output"));
        if (!f.open(QIODevice::WriteOnly))
            return 2;
        f.write(bytes);
    }
    return result["success"].toBool() ? 0 : 1;
}
