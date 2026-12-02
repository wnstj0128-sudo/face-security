#include "Vision.h"
#include "Database.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
using namespace fs;
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser p;
    p.addHelpOption();
    p.addOption({"models", "Models directory", "path", "models"});
    p.addOption({"image", "Pipeline smoke image, no enrollment/storage", "path"});
    p.addOption({"camera", "Camera index, read for 5 seconds without saving images", "index"});
    p.addOption({"output", "JSON result file", "path"});
    p.addOption(
        {"db-roundtrip", "Use image features in temporary SQLite then compare same image; NOT accuracy"});
    p.process(app);
    QJsonObject result;
    try {
        Settings s;
        s.detectorPath = p.value("models") + "/face_detection_yunet_2023mar.onnx";
        s.recognizerPath = p.value("models") + "/w600k_r50.onnx";
        auto t = Clock::now();
        VisionPipeline pipeline(s);
        result["model_load_ms"] = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        result["model_sha256"] = pipeline.modelVersion();
        result["opencv_version"] = CV_VERSION;
        result["provider"] = "CPUExecutionProvider";
        FaceRecognizer recognizer(s.recognizerPath);
        cv::Mat synthetic(112, 112, CV_8UC3, cv::Scalar(127, 127, 127));
        recognizer.extract(synthetic);
        t = Clock::now();
        Embedding e;
        for (int i = 0; i < 10; ++i)
            e = recognizer.extract(synthetic);
        result["synthetic_tensor_benchmark_mean_ms"] =
            std::chrono::duration<double, std::milli>(Clock::now() - t).count() / 10;
        result["embedding_dimension"] = int(e.size());
        double normSquared = 0;
        for (float x : e)
            normSquared += double(x) * x;
        result["embedding_norm_squared"] = normSquared;
        result["note"] =
            "Smoke and speed checks only. Synthetic tensor benchmark is NOT recognition accuracy.";
        if (p.isSet("image")) {
            auto image = cv::imread(p.value("image").toStdString());
            if (image.empty())
                throw std::runtime_error("Image read failure");
            auto obs = pipeline.process(image, {}, true);
            result["detected_faces"] = int(obs.size());
            QJsonArray details;
            for (auto &o : obs)
                details.append(QJsonObject{{"quality_usable", o.quality.usable},
                                           {"reason", o.reason},
                                           {"features", int(o.embedding.size())},
                                           {"inference_ms", o.inferMs},
                                           {"face_width", o.face.box.width},
                                           {"face_height", o.face.box.height}});
            result["faces"] = details;
            if (p.isSet("db-roundtrip")) {
                if (obs.size() != 1 || obs[0].embedding.empty())
                    throw std::runtime_error("Roundtrip requires one usable face");
                QTemporaryDir temp;
                DatabaseManager db(temp.filePath("fixture.db"));
                std::vector<Embedding> fixtures(EnrollmentSampleCount, obs[0].embedding);
                auto id = db.addUser("storage fixture - NOT an accuracy evaluation", fixtures,
                                     pipeline.modelVersion());
                Settings experiment = s;
                experiment.thresholds.fill(.99);
                auto query = pipeline.process(image, {}, true).at(0);
                RecognitionPolicy::compare(query, db.users(pipeline.modelVersion()), experiment);
                result["same_image_database_roundtrip"] =
                    query.status == Status::Registered && query.userId == id;
                result["roundtrip_similarity"] = query.similarity;
                result["roundtrip_note"] = "Same-image serialization test, fifteen repeated fixture vectors, "
                                           "temporary DB deleted; NOT independent recognition evaluation.";
                if (query.status != Status::Registered || query.userId != id)
                    throw std::runtime_error("DB roundtrip failed");
            }
        }
        if (p.isSet("camera")) {
            s.camera = p.value("camera").toInt();
            CameraManager camera;
            camera.open(s);
            result["camera_info"] = camera.diagnostics();
            int captureFrames = 0;
            double totalReadMs = 0;
            t = Clock::now();
            while (std::chrono::duration<double>(Clock::now() - t).count() < 5) {
                cv::Mat image;
                auto readAt = Clock::now();
                if (camera.read(image)) {
                    ++captureFrames;
                    totalReadMs += std::chrono::duration<double,std::milli>(Clock::now()-readAt).count();
                }
            }
            result["capture_only_fps"] = captureFrames / std::chrono::duration<double>(Clock::now()-t).count();
            result["capture_read_mean_ms"] = captureFrames ? QJsonValue(totalReadMs/captureFrames) : QJsonValue();
            QJsonArray qualitySamples;
            QJsonObject qualityFailures;
            int frames = 0, detected = 0, embedded = 0;
            t = Clock::now();
            while (std::chrono::duration<double>(Clock::now() - t).count() < 5) {
                cv::Mat image;
                if (!camera.read(image))
                    continue;
                frames++;
                auto obs = pipeline.process(image, {}, false);
                detected += int(obs.size());
                for (auto &o : obs) {
                    if (!o.embedding.empty())
                        embedded++;
                    for (const auto &failure : o.quality.failures)
                        qualityFailures[failure] = qualityFailures[failure].toInt() + 1;
                    if (qualitySamples.size() < 25)
                        qualitySamples.append(QJsonObject{{"face_width",o.face.box.width},
                            {"face_height",o.face.box.height},{"quality_checks",o.quality.checks},
                            {"reason_code",reasonKey(o.code)},{"reason",o.reason},
                            {"embedding_dimension",int(o.embedding.size())}});
                }
                result["actual_width"] = image.cols;
                result["actual_height"] = image.rows;
            }
            result["camera_frames"] = frames;
            result["face_observations"] = detected;
            result["embedded_observations"] = embedded;
            result["quality_failures"] = qualityFailures;
            result["quality_samples"] = qualitySamples;
            result["processed_fps"] = frames / std::chrono::duration<double>(Clock::now() - t).count();
            if (!frames)
                throw std::runtime_error("No camera frames");
        }
        result["success"] = true;
    } catch (const std::exception &e) {
        result["success"] = false;
        result["error"] = QString::fromUtf8(e.what());
    }
    auto json = QJsonDocument(result).toJson(QJsonDocument::Indented);
    std::cout << json.constData();
    if (p.isSet("output")) {
        QFile f(p.value("output"));
        if (!f.open(QIODevice::WriteOnly))
            return 2;
        f.write(json);
    }
    return result["success"].toBool() ? 0 : 1;
}
