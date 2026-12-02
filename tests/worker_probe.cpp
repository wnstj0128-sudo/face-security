#include "Worker.h"
#include "Database.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTemporaryDir>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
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
    parser.addOption({"output", "Metrics JSON", "path"});
    parser.process(app);
    QTemporaryDir temp;
    QString database = temp.filePath("worker-smoke.db");
    Settings s;
    s.detectorPath = parser.value("models") + "/face_detection_yunet_2023mar.onnx";
    s.recognizerPath = parser.value("models") + "/w600k_r50.onnx";
    DatabaseManager db(database);
    Worker worker(s, database, Worker::Task::Monitor);
    int packets = 0, alarms = 0, definitive = 0;
    double maxFps = 0;
    bool stopping = false;
    QString failure;
    QJsonObject result;
    QObject::connect(&worker, &Worker::failure, &app, [&](QString text) { failure = text; });
    QObject::connect(&worker, &Worker::alarm, &app, [&](Event) { alarms++; });
    QObject::connect(&worker, &Worker::frame, &app, [&](FramePacket p) {
        packets++;
        maxFps = std::max(maxFps, p.fps);
        for (auto &o : p.faces)
            if (o.status != Status::Uncertain)
                definitive++;
        result["actual_width"] = p.actualWidth;
        result["actual_height"] = p.actualHeight;
        worker.acknowledge();
        if (!stopping) {
            stopping = true;
            QTimer::singleShot(5000, &app, [&] { worker.requestInterruption(); });
        }
    });
    QObject::connect(&worker, &QThread::finished, &app, &QCoreApplication::quit);
    QTimer::singleShot(20000, &app, [&] {
        failure = "Worker timeout";
        worker.requestInterruption();
    });
    worker.start();
    app.exec();
    worker.wait();
    result["success"] = failure.isEmpty() && packets > 0 && alarms == 0 && definitive == 0;
    result["error"] = failure;
    result["delivered_preview_packets"] = packets;
    result["maximum_measured_camera_fps"] = maxFps;
    result["alarm_count"] = alarms;
    result["definitive_results_without_enrollment"] = definitive;
    result["saved_metadata_events"] = int(db.events().size());
    result["note"] =
        "Actual camera worker, empty gallery, no image recording; isolated temporary DB deleted. Checks "
        "camera ownership, queue delivery and no false definite decisions without enrollment.";
    auto bytes = QJsonDocument(result).toJson(QJsonDocument::Indented);
    std::cout << bytes.constData();
    if (parser.isSet("output")) {
        QFile file(parser.value("output"));
        if (!file.open(QIODevice::WriteOnly))
            return 2;
        file.write(bytes);
    }
    return result["success"].toBool() ? 0 : 1;
}
