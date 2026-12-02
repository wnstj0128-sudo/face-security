#include "Worker.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTemporaryDir>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <iostream>
using namespace fs;
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    qRegisterMetaType<FramePacket>();
    qRegisterMetaType<Event>();
    qRegisterMetaType<Settings>();
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"models", "Model directory", "path", "models"});
    parser.addOption({"snapshot", "SQLite backup snapshot copied to temporary DB; source unchanged", "path"});
    parser.addOption({"output", "JSON result", "path"});
    parser.process(app);
    QTemporaryDir temp;
    QString path = temp.filePath("probe.db");
    if (parser.isSet("snapshot") && !QFile::copy(parser.value("snapshot"), path))
        return 2;
    DatabaseManager db(path);
    Settings s = db.settings();
    s.detectorPath = parser.value("models") + "/face_detection_yunet_2023mar.onnx";
    s.recognizerPath = parser.value("models") + "/w600k_r50.onnx";
    auto hub = std::make_shared<FrameProvider>();
    auto runtime = std::make_shared<RuntimeState>(s);
    Worker live(s, path, Worker::Task::Monitor, {}, nullptr, hub, runtime);
    Worker reg(s, path, Worker::Task::Register, "temporary camera integration probe", nullptr, hub, runtime);
    Worker reg2(s, path, Worker::Task::Register, "temporary second probe", nullptr, hub, runtime);
    Worker live2(s, path, Worker::Task::Monitor, {}, nullptr, hub, runtime);
    std::array<Worker *, 4> workers{&live, &reg, &reg2, &live2};
    std::array<int, 4> packets{};
    QStringList failures;
    QJsonArray phases, observations, timings;
    QJsonObject result;
    int phase = 0, base = 0, ticks = 0, heartbeat = 0, detected = 0, embedded = 0, qualityRejected = 0;
    double maxCameraFps = 0, maxRecognitionFps = 0, totalInferMs = 0;
    QString latestDiagnostic;
    bool stopping = false;
    auto stop = [&] {
        stopping = true;
        for (auto *w : workers)
            w->requestInterruption();
    };
    auto record = [&](QString label) {
        phases.append(QJsonObject{{"phase", label},
                                  {"camera_consumers", hub->consumers()},
                                  {"camera_open_count", hub->openCount()},
                                  {"live_packets", packets[0] + packets[3]},
                                  {"registration_packets", packets[1] + packets[2]}});
    };
    for (int index = 0; index < 4; ++index) {
        auto *w = workers[index];
        QObject::connect(w, &Worker::failure, &app, [&, index](QString message) {
            failures << QString::number(index) + ": " + message;
            stop();
        });
        QObject::connect(w, &Worker::frame, &app, [&, index, w](FramePacket p) {
            ++packets[index];
            maxCameraFps = std::max(maxCameraFps, p.fps);
            maxRecognitionFps = std::max(maxRecognitionFps, p.recognitionFps);
            result["actual_width"] = p.actualWidth;
            result["actual_height"] = p.actualHeight;
            result["loaded_users"] = p.loadedUsers;
            result["loaded_embeddings"] = p.loadedEmbeddings;
            result["threshold"] = std::isfinite(p.threshold) ? QJsonValue(p.threshold) : QJsonValue();
            totalInferMs += p.inferMs;
            if (timings.size() < 120)
                timings.append(QJsonObject{{"consumer",index},{"phase",phase},
                    {"camera_fps",p.fps},{"detection_fps",p.detectionFps},
                    {"arcface_frame_fps",p.arcfaceFps},{"read_ms",p.readMs},
                    {"frame_age_ms",p.frameAgeMs},{"copy_ms",p.copyMs},
                    {"mutex_wait_ms",p.mutexWaitMs},{"total_ms",p.totalMs},
                    {"cpu_percent",p.cpu},{"memory_mb",p.memoryMb},
                    {"skipped_frames",qint64(p.droppedFrames)}});
            result["camera_info"] = p.cameraInfo;
            if (index == 0 || index == 3)
                latestDiagnostic = diagnosticText(p);
            for (const auto &o : p.faces) {
                ++detected;
                if (o.inferencePassed)
                    ++embedded;
                if (!o.quality.usable)
                    ++qualityRejected;
                if (observations.size() < 120)
                    observations.append(QJsonObject{
                        {"consumer", index},
                        {"sequence", qint64(p.frameSequence)},
                        {"reason_code", reasonKey(o.code)},
                        {"reason", o.reason},
                        {"raw_reason_code",reasonKey(o.rawCode)},
                        {"quality_checks",o.quality.checks},
                        {"quality_pass", o.quality.usable},
                        {"aligned", o.alignmentPassed},
                        {"embedding_dimension", int(o.embedding.size())},
                        {"top1_user_id", o.top1UserId},
                        {"top1_similarity",
                         std::isfinite(o.similarity) ? QJsonValue(o.similarity) : QJsonValue()},
                        {"top2_similarity",
                         std::isfinite(o.top2Similarity) ? QJsonValue(o.top2Similarity) : QJsonValue()},
                        {"face_width", o.face.box.width},
                        {"face_height", o.face.box.height},
                        {"brightness", o.quality.brightness},
                        {"sharpness", o.quality.sharpness},
                        {"inference_ms", o.inferMs}});
            }
            w->acknowledge();
        });
    }
    QTimer timer;
    timer.setInterval(100);
    QObject::connect(&timer, &QTimer::timeout, &app, [&] {
        ++heartbeat;
        if (++ticks > 900) {
            failures << "90-second integration timeout";
            stop();
        }
        if (stopping) {
            bool running = false;
            for (auto *w : workers)
                running |= w->isRunning();
            if (!running)
                app.quit();
            return;
        }
        if (phase == 0 && packets[0] >= 6) {
            record("LIVE alone");
            reg.start();
            phase = 1;
        } else if (phase == 1 && packets[1] >= 6 && hub->consumers() == 2) {
            record("T05 LIVE then registration");
            base = packets[0];
            reg.requestInterruption();
            phase = 2;
        } else if (phase == 2 && reg.isFinished() && packets[0] >= base + 6) {
            record("registration stopped; LIVE continues");
            reg2.start();
            phase = 3;
        } else if (phase == 3 && packets[2] >= 6 && hub->consumers() == 2) {
            record("both active again");
            base = packets[2];
            live.requestInterruption();
            phase = 4;
        } else if (phase == 4 && live.isFinished() && packets[2] >= base + 6) {
            record("T07 LIVE stopped; registration continues");
            live2.start();
            phase = 5;
        } else if (phase == 5 && packets[3] >= 6 && hub->consumers() == 2) {
            record("T06 registration then LIVE");
            phase = 6;
            stop();
        }
    });
    timer.start();
    live.start();
    app.exec();
    for (auto *w : workers)
        w->wait();
    result["success"] = failures.empty() && phase == 6 && hub->openCount() == 1 && hub->consumers() == 0;
    result["failures"] = QJsonArray::fromStringList(failures);
    result["phases"] = phases;
    result["camera_open_count"] = hub->openCount();
    result["final_consumers"] = hub->consumers();
    result["qt_event_loop_heartbeats"] = heartbeat;
    result["duration_seconds"] = ticks / 10.;
    result["maximum_camera_fps"] = maxCameraFps;
    result["maximum_recognition_cycle_fps"] = maxRecognitionFps;
    result["face_observations"] = detected;
    result["embedding_observations"] = embedded;
    result["quality_rejections"] = qualityRejected;
    result["total_inference_ms"] = totalInferMs;
    result["face_diagnostics"] = observations;
    result["timings"] = timings;
    result["latest_live_diagnostic"] = latestDiagnostic;
    result["temporary_db_only"] = true;
    result["independent_identity_accuracy_verified"] = false;
    result["note"] = "Actual webcam and separate YuNet/ArcFace workers, shared latest-frame hub. No images "
                     "recorded. Scores lack participant ground truth and are not accuracy measurements. "
                     "Snapshot and live user database unchanged.";
    auto bytes = QJsonDocument(result).toJson();
    std::cout << bytes.constData();
    if (parser.isSet("output")) {
        QFile f(parser.value("output"));
        if (!f.open(QIODevice::WriteOnly))
            return 2;
        f.write(bytes);
    }
    return result["success"].toBool() ? 0 : 1;
}
