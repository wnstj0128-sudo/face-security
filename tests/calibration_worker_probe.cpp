#include "Worker.h"
#include "Calibration.h"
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
class FixtureSource : public FrameSource {
    cv::Mat image_;

  public:
    explicit FixtureSource(cv::Mat image) : image_(image) {}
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
    p.addOption({"models", "Model directory", "path", "models"});
    p.addOption({"image", "Static fixture instead of webcam (not independent accuracy)", "path"});
    p.addOption({"snapshot", "Closed SQLite snapshot copied to temporary DB only", "path"});
    p.addOption({"output", "JSON output", "path"});
    p.process(app);
    QJsonObject result;
    QStringList failures;
    try {
        QTemporaryDir temp;
        QString path = temp.filePath("probe.db");
        if (p.isSet("snapshot") && !QFile::copy(p.value("snapshot"), path))
            throw std::runtime_error("Snapshot copy failed");
        DatabaseManager db(path);
        auto s = db.settings();
        s.detectorPath = p.value("models") + "/face_detection_yunet_2023mar.onnx";
        s.recognizerPath = p.value("models") + "/w600k_r50.onnx";
        std::shared_ptr<FrameProvider> hub;
        bool fixture = p.isSet("image");
        qint64 known = 0;
        if (fixture) {
            auto image = cv::imread(p.value("image").toStdString());
            if (image.empty())
                throw std::runtime_error("Fixture unreadable");
            VisionPipeline pipe(s);
            auto faces = pipe.process(image, {}, true);
            if (faces.size() != 1 || !faces[0].inferencePassed)
                throw std::runtime_error("Fixture face unavailable");
            known = db.addUser("fixture - not a participant", std::vector<Embedding>(15, faces[0].embedding),
                               pipe.modelVersion());
            hub = std::make_shared<FrameProvider>([image] { return std::make_unique<FixtureSource>(image); });
        } else
            hub = std::make_shared<FrameProvider>();
        auto runtime = std::make_shared<RuntimeState>(s);
        // These confirmations are test inputs, not participant attestations. Webcam measurements below are
        // unlabelled and never used for accuracy.
        QJsonObject label{
            {"person_id", fixture ? "registered:" + QString::number(known) : "unlabelled-plumbing-fixture"},
            {"user_id", known},
            {"session_id", "plumbing-fixture"},
            {"dataset_version", "synthetic-plumbing-NOT-accuracy"},
            {"split", "calibration"},
            {"consent", true},
            {"enrollment_disjoint", true},
            {"truth_confirmed", true}};
        auto argument = QString::fromUtf8(QJsonDocument(label).toJson(QJsonDocument::Compact));
        Worker live(s, path, Worker::Task::Monitor, {}, nullptr, hub, runtime);
        Worker cancelled(s, path, Worker::Task::CaptureCase, argument, nullptr, hub, runtime);
        Worker capture(s, path, Worker::Task::CaptureCase, argument, nullptr, hub, runtime);
        int packets = 0, phase = 0, baseline = 0, cancelMeasurements = 0, measurements = 0, ticks = 0;
        bool stop = false;
        QJsonObject measurement;
        auto stopAll = [&] {
            stop = true;
            live.requestInterruption();
            cancelled.requestInterruption();
            capture.requestInterruption();
        };
        for (auto *w : {&live, &cancelled, &capture})
            QObject::connect(w, &Worker::failure, &app, [&](QString e) {
                failures << e;
                stopAll();
            });
        QObject::connect(&live, &Worker::frame, &app, [&](FramePacket frame) {
            ++packets;
            result["actual_width"] = frame.actualWidth;
            result["actual_height"] = frame.actualHeight;
            live.acknowledge();
        });
        QObject::connect(&cancelled, &Worker::cameraCaseReady, &app,
                         [&](QJsonObject) { ++cancelMeasurements; });
        QObject::connect(&capture, &Worker::cameraCaseReady, &app, [&](QJsonObject o) {
            ++measurements;
            measurement = o;
            if (fixture) {
                db.saveCameraCase(o);
                result["measurement_storage_roundtrip"] = db.cameraCases().size() == 1;
            } else {
                for (auto key : {"person_id", "user_id", "session_id", "consent", "truth_confirmed",
                                 "enrollment_disjoint", "split", "dataset_version"})
                    measurement.remove(key);
                measurement["kind"] = "unlabelled_camera_diagnostic";
            }
        });
        QTimer timer;
        timer.setInterval(50);
        QObject::connect(&timer, &QTimer::timeout, &app, [&] {
            if (++ticks > 1200) {
                failures << "60-second timeout";
                stopAll();
            }
            if (stop) {
                if (!live.isRunning() && !cancelled.isRunning() && !capture.isRunning())
                    app.quit();
                return;
            }
            if (phase == 0 && packets >= 3) {
                cancelled.start();
                phase = 1;
            } else if (phase == 1 && hub->consumers() == 2) {
                baseline = packets;
                cancelled.requestInterruption();
                phase = 2;
            } else if (phase == 2 && cancelled.isFinished() && packets >= baseline + 3) {
                result["live_continues_after_capture_cancel"] = true;
                capture.start();
                phase = 3;
            } else if (phase == 3 && capture.isFinished() && measurements == 1) {
                baseline = packets;
                phase = 4;
            } else if (phase == 4 && packets >= baseline + 3) {
                result["live_continues_after_measurement"] = true;
                phase = 5;
                stopAll();
            }
        });
        timer.start();
        live.start();
        app.exec();
        live.wait();
        cancelled.wait();
        capture.wait();
        result["success"] = failures.empty() && phase == 5 && measurements == 1 && cancelMeasurements == 0 &&
                            hub->openCount() == 1 && hub->consumers() == 0;
        result["cancelled_measurements"] = cancelMeasurements;
        result["completed_measurements"] = measurements;
        result["camera_open_count"] = hub->openCount();
        result["final_consumers"] = hub->consumers();
        result["live_packets"] = packets;
        result["measurement"] = measurement;
        result["actual_webcam"] = !fixture;
        result["camera_cases_saved_in_temporary_db"] = db.cameraCases().size();
    } catch (const std::exception &e) {
        failures << e.what();
        result["success"] = false;
    }
    result["failures"] = QJsonArray::fromStringList(failures);
    result["accuracy_verified"] = false;
    result["note"] = "Transport/cancellation test only. Static replay is not a new independent face. Webcam "
                     "output has no participant ground truth, is not saved as calibration data, and must not "
                     "be used to derive thresholds. Original DB untouched.";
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
