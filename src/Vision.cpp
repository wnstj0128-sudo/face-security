#include "Vision.h"
#include "MultiViewEnrollment.h"
#include <QFileInfo>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <opencv2/calib3d.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
namespace fs {
namespace {
double elapsed(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
} // namespace
void CameraManager::open(const Settings &s) {
    close();
    if (!capture_.open(s.camera, cv::CAP_DSHOW))
        throw std::runtime_error("카메라 연결 실패: 장치 번호와 Windows 카메라 권한을 확인하세요.");
    capture_.set(cv::CAP_PROP_FRAME_WIDTH, s.width);
    capture_.set(cv::CAP_PROP_FRAME_HEIGHT, s.height);
    capture_.set(cv::CAP_PROP_BUFFERSIZE, 1);
}
bool CameraManager::read(cv::Mat &m) {
    return capture_.read(m) && !m.empty();
}
void CameraManager::close() {
    capture_.release();
}
double CameraManager::width() const {
    return capture_.get(cv::CAP_PROP_FRAME_WIDTH);
}
double CameraManager::height() const {
    return capture_.get(cv::CAP_PROP_FRAME_HEIGHT);
}
QJsonObject CameraManager::diagnostics() const {
    if (!capture_.isOpened()) return {};
    const int code = int(capture_.get(cv::CAP_PROP_FOURCC));
    QString fourcc;
    for (int i = 0; i < 4; ++i) {
        const char c = char((code >> (8 * i)) & 255);
        if (c >= 32 && c <= 126) fourcc += QChar(c);
    }
    return {{"backend", QString::fromStdString(capture_.getBackendName())},
            {"reported_fps", capture_.get(cv::CAP_PROP_FPS)},
            {"fourcc", fourcc.size() == 4 ? fourcc : "NOT_AVAILABLE"},
            {"exposure_reported", capture_.get(cv::CAP_PROP_EXPOSURE)},
            {"auto_exposure_reported", capture_.get(cv::CAP_PROP_AUTO_EXPOSURE)},
            {"requested_fps", "NOT_AVAILABLE (driver default)"},
            {"note", "Backend-reported properties; zero may mean unsupported. No exposure override."}};
}
FaceDetector::FaceDetector(const Settings &s) {
    if (!QFileInfo::exists(s.detectorPath))
        throw std::runtime_error(("YuNet 파일 없음: " + s.detectorPath).toStdString());
    if (fileHash(s.detectorPath) != "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4")
        throw std::runtime_error("YuNet 2023mar SHA-256 불일치");
    QFile file(s.detectorPath);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("YuNet 파일 읽기 실패");
    const auto bytes = file.readAll();
    std::vector<uchar> model(bytes.begin(), bytes.end());
    net_ = cv::FaceDetectorYN::create("onnx", model, {}, {320, 320}, float(s.detectorScore), .3f, 5000,
                                      cv::dnn::DNN_BACKEND_OPENCV, cv::dnn::DNN_TARGET_CPU);
}
std::vector<Face> FaceDetector::detect(const cv::Mat &m) {
    net_->setInputSize(m.size());
    cv::Mat rows;
    net_->detect(m, rows);
    std::vector<Face> out;
    for (int i = 0; i < rows.rows; ++i) {
        auto p = rows.ptr<float>(i);
        bool valid = true;
        for (int j = 0; j < 15; ++j)
            valid &= std::isfinite(p[j]);
        if (!valid || p[2] <= 0 || p[3] <= 0)
            continue;
        Face f;
        f.box = {int(std::floor(p[0])), int(std::floor(p[1])), int(std::ceil(p[2])), int(std::ceil(p[3]))};
        f.score = p[14];
        for (int j = 0; j < 5; ++j)
            f.landmarks[j] = {p[4 + 2 * j], p[5 + 2 * j]};
        out.push_back(f);
    }
    return out;
}
cv::Mat FaceAligner::align(const cv::Mat &m, const Face &f) const {
    // YuNet: subject right eye (image left), left eye, nose, right mouth, left mouth.
    const std::array<cv::Point2d, 5> dst{
        {{38.2946, 51.6963}, {73.5318, 51.5014}, {56.0252, 71.7366}, {41.5493, 92.3655}, {70.7299, 92.2041}}};
    cv::Mat a(10, 4, CV_64F), b(10, 1, CV_64F), x;
    for (int i = 0; i < 5; ++i) {
        double u = f.landmarks[i].x, v = f.landmarks[i].y;
        double *r = a.ptr<double>(2 * i);
        r[0] = u;
        r[1] = -v;
        r[2] = 1;
        r[3] = 0;
        r = a.ptr<double>(2 * i + 1);
        r[0] = v;
        r[1] = u;
        r[2] = 0;
        r[3] = 1;
        b.at<double>(2 * i) = dst[i].x;
        b.at<double>(2 * i + 1) = dst[i].y;
    }
    if (!cv::solve(a, b, x, cv::DECOMP_SVD) || cv::norm(a * x - b) / std::sqrt(10.) > 7.)
        throw std::runtime_error("랜드마크 정렬 잔차가 큼");
    double scale = std::hypot(x.at<double>(0), x.at<double>(1));
    if (scale < .01 || scale > 8)
        throw std::runtime_error("정렬 배율 오류");
    cv::Mat t = (cv::Mat_<double>(2, 3) << x.at<double>(0), -x.at<double>(1), x.at<double>(2),
                 x.at<double>(1), x.at<double>(0), x.at<double>(3)),
            out;
    cv::warpAffine(m, out, t, {112, 112}, cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    return out;
}
Pose FacePoseEstimator::estimate(const Face &f, cv::Size sz, const Settings &s) const {
    Pose p;
    auto eye = f.landmarks[1] - f.landmarks[0];
    p.roll = std::atan2(eye.y, eye.x) * 180 / CV_PI;
    p.source = "5점 눈선 기울기; Yaw/Pitch 미측정";
    if (!s.approximatePose)
        return p;
    std::vector<cv::Point3d> model{{-32, -32, 0}, {32, -32, 0}, {0, 0, -30}, {-25, 30, -2}, {25, 30, -2}};
    std::vector<cv::Point2d> pts;
    for (auto v : f.landmarks)
        pts.push_back(v);
    double fx = s.fx > 0 ? s.fx : double(sz.width), fy = s.fy > 0 ? s.fy : fx,
           cx = s.fx > 0 ? s.cx : sz.width / 2., cy = s.fy > 0 ? s.cy : sz.height / 2.;
    cv::Mat k = (cv::Mat_<double>(3, 3) << fx, 0, cx, 0, fy, cy, 0, 0, 1), r, t, rot, q, u;
    if (cv::solvePnP(model, pts, k, cv::noArray(), r, t, false, cv::SOLVEPNP_EPNP) && t.at<double>(2) > 0) {
        cv::solvePnP(model, pts, k, cv::noArray(), r, t, true, cv::SOLVEPNP_ITERATIVE);
        cv::Rodrigues(r, rot);
        std::vector<cv::Point2d> projected;
        cv::projectPoints(model, r, t, k, cv::noArray(), projected);
        double err = 0;
        for (size_t i = 0; i < pts.size(); ++i)
            err += cv::norm(pts[i] - projected[i]);
        if (err / 5. < cv::norm(eye) * .15) {
            auto angles = cv::RQDecomp3x3(rot, q, u);
            p.pitch = angles[0];
            p.yaw = angles[1];
            p.source =
                s.fx > 0 ? "5점 PnP 근사 / 지정 내부행렬 / 무왜곡 가정" : "5점 PnP 근사 / 미보정 카메라";
        }
    }
    return p;
}
Quality FaceQualityChecker::check(const cv::Mat &m, const Face &f, const Settings &s) const {
    Quality q;
    auto gate = [&](QString code, QString description, double value, double minimum, double maximum) {
        const bool pass = std::isfinite(value) && value >= minimum && value <= maximum;
        q.checks.append(QJsonObject{{"code", code}, {"measured", std::isfinite(value) ? QJsonValue(value) : QJsonValue()},
                                    {"min", minimum}, {"max", maximum}, {"pass", pass}});
        if (!pass) {
            q.failures << code;
            if (!q.reason.isEmpty()) q.reason += " / ";
            q.reason += description;
            if (code == "FACE_TOO_BLURRY")
                q.reason += QString(" (측정 %1 / 필요 %2 이상). 거리를 계속 바꾸지 말고 조명·초점·흔들림을 확인하세요")
                    .arg(value, 0, 'f', 1).arg(minimum, 0, 'f', 1);
            else if (code == "FACE_WIDTH_TOO_SMALL" || code == "FACE_HEIGHT_TOO_SMALL")
                q.reason += QString(" (%1px / 필요 %2px 이상)").arg(value, 0, 'f', 0).arg(minimum, 0, 'f', 0);
            else if (code == "FACE_TOO_DARK" || code == "FACE_TOO_BRIGHT")
                q.reason += QString(" (밝기 %1 / 허용 %2~%3)").arg(value, 0, 'f', 1).arg(minimum).arg(maximum);
        }
    };
    if (m.empty() || m.type() != CV_8UC3 || f.box.width <= 0 || f.box.height <= 0) {
        gate("INVALID_FRAME", "원본 프레임/얼굴 영역 형식 오류", 0, 1, 1);
        return q;
    }
    q.widthRatio = double(f.box.width) / m.cols;
    q.heightRatio = double(f.box.height) / m.rows;
    q.areaRatio = q.widthRatio * q.heightRatio;
    q.visibleBox = f.box & cv::Rect(0, 0, m.cols, m.rows);
    q.clipped = q.visibleBox != f.box;
    gate("FACE_CLIPPED", "얼굴 경계 잘림", q.clipped ? 0 : 1, 1, 1);
    gate("FACE_WIDTH_TOO_SMALL", "원본 얼굴 가로 크기 부족", f.box.width, s.minSize, 100000);
    gate("FACE_HEIGHT_TOO_SMALL", "원본 얼굴 세로 크기 부족", f.box.height, s.minSize, 100000);
    gate("LOW_DETECTION_SCORE", "검출 신뢰도 부족", f.score, s.detectorScore, 1);
    q.landmarksValid = true;
    for (auto point : f.landmarks)
        q.landmarksValid &= std::isfinite(point.x) && std::isfinite(point.y) &&
                            point.x >= q.visibleBox.x && point.y >= q.visibleBox.y &&
                            point.x < q.visibleBox.x + q.visibleBox.width &&
                            point.y < q.visibleBox.y + q.visibleBox.height;
    gate("INVALID_LANDMARKS", "랜드마크가 유효 얼굴 영역 밖 또는 비정상", q.landmarksValid ? 1 : 0, 1, 1);
    if (q.landmarksValid) {
        q.eyeDistance = cv::norm(f.landmarks[1] - f.landmarks[0]);
        gate("EYES_TOO_CLOSE", "눈 사이 픽셀 부족", q.eyeDistance, 24, 100000);
        try { q.pose = FacePoseEstimator().estimate(f, m.size(), s); }
        catch (const cv::Exception &) { q.pose.source = "방향 추정 실패"; }
    }
    if (!q.visibleBox.empty()) {
        cv::Mat gray, lap;
        cv::cvtColor(m(q.visibleBox), gray, cv::COLOR_BGR2GRAY);
        q.brightness = cv::mean(gray)[0];
        cv::Laplacian(gray, lap, CV_64F);
        cv::Scalar mean, dev;
        cv::meanStdDev(lap, mean, dev);
        q.sharpness = dev[0] * dev[0];
        gate("FACE_TOO_DARK", "얼굴이 어두움", q.brightness, s.minBrightness, 255);
        gate("FACE_TOO_BRIGHT", "얼굴이 밝음", q.brightness, 0, s.maxBrightness);
    }
    bool recheck = f.box.width < s.normalSize || f.box.height < s.normalSize;
    bool poseFailure = false;
    auto angle = [&](const char *axis, std::optional<double> v, double normal, double limit) {
        if (!v) return;
        gate(QString(axis) + "_OUT_OF_RANGE", QString(axis) + " 얼굴 각도 제한 초과", std::abs(*v), 0, limit);
        poseFailure |= !std::isfinite(*v) || std::abs(*v) > limit;
        recheck |= std::abs(*v) > normal;
    };
    angle("YAW", q.pose.yaw, s.yawNormal, s.yawLimit);
    angle("PITCH", q.pose.pitch, s.pitchNormal, s.pitchLimit);
    angle("ROLL", q.pose.roll, s.rollNormal, s.rollLimit);
    q.requiredSharpness = s.minSharpness * (recheck ? 1.5 : 1.);
    if (!q.visibleBox.empty())
        gate("FACE_TOO_BLURRY", "흐림 / 선명도 기준 미달", q.sharpness, q.requiredSharpness, 1e9);
    if (s.approximatePose && q.landmarksValid && (!q.pose.yaw || !q.pose.pitch)) {
        gate("POSE_UNAVAILABLE", "방향 추정 실패", 0, 1, 1);
        poseFailure = true;
    }
    q.code = !q.landmarksValid ? ReasonCode::AlignmentFailed
             : poseFailure ? ReasonCode::PoseOutOfRange : ReasonCode::LowQuality;
    q.usable = q.failures.empty();
    return q;
}
FaceRecognizer::FaceRecognizer(const QString &path) {
    if (!QFileInfo::exists(path))
        throw std::runtime_error(("ArcFace 파일 없음: " + path).toStdString());
    version_ = fileHash(path);
    if (version_ != "4c06341c33c2ca1f86781dab0e829f88ad5b64be9fba56e56bc9ebdefc619e43")
        throw std::runtime_error("ArcFace SHA-256 불일치: 승인된 buffalo_l/w600k_r50 모델만 지원합니다. 다른 "
                                 "모델은 전처리 계약 검증 후 어댑터를 추가하세요.");
    options_.SetIntraOpNumThreads(2);
    options_.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    session_ = std::make_unique<Ort::Session>(env_, path.toStdWString().c_str(), options_);
    if (session_->GetInputCount() != 1 || session_->GetOutputCount() != 1)
        throw std::runtime_error("ArcFace 입력/출력 수 불일치");
    auto inType = session_->GetInputTypeInfo(0);
    auto outType = session_->GetOutputTypeInfo(0);
    auto in = inType.GetTensorTypeAndShapeInfo();
    auto out = outType.GetTensorTypeAndShapeInfo();
    auto shape = in.GetShape(), oshape = out.GetShape();
    if (in.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 4 || shape[1] != 3 ||
        shape[2] != 112 || shape[3] != 112 || (shape[0] != 1 && shape[0] != -1) ||
        out.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || oshape.size() != 2 || oshape[1] != 512)
        throw std::runtime_error("w600k_r50 계약 불일치: float32 NCHW [1,3,112,112] -> [1,512] 필요");
    Ort::AllocatorWithDefaultOptions alloc;
    input_ = session_->GetInputNameAllocated(0, alloc).get();
    output_ = session_->GetOutputNameAllocated(0, alloc).get();
}
Embedding FaceRecognizer::extract(const cv::Mat &m) {
    if (m.size() != cv::Size(112, 112) || m.type() != CV_8UC3)
        throw std::runtime_error("정렬 이미지 형식 오류");
    auto blob = cv::dnn::blobFromImage(m, 1. / 127.5, {112, 112}, cv::Scalar(127.5, 127.5, 127.5), true,
                                       false, CV_32F);
    std::array<int64_t, 4> shape{1, 3, 112, 112};
    auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto tensor =
        Ort::Value::CreateTensor<float>(mem, blob.ptr<float>(), blob.total(), shape.data(), shape.size());
    const char *ins[] = {input_.c_str()};
    const char *outs[] = {output_.c_str()};
    auto result = session_->Run(Ort::RunOptions{nullptr}, ins, &tensor, 1, outs, 1);
    if (result[0].GetTensorTypeAndShapeInfo().GetElementCount() != 512)
        throw std::runtime_error("특징 벡터 크기 오류");
    auto data = result[0].GetTensorData<float>();
    Embedding e(data, data + 512);
    if (!normalize(e))
        throw std::runtime_error("특징 벡터 NaN 또는 영벡터");
    return e;
}
void RecognitionPolicy::compare(Observation &o, const std::vector<User> &users, const Settings &s) {
    o.status = Status::Uncertain;
    o.code = ReasonCode::NoEnrollment;
    o.top1UserId = o.top2UserId = 0;
    o.top2Similarity = NAN;
    o.userId = 0;
    o.similarity = NAN;
    o.name.clear();
    if (!o.quality.usable || o.embedding.empty()) {
        o.reason = o.quality.reason;
        o.code = o.quality.code;
        return;
    }
    if (users.empty()) {
        o.reason = "등록 인원 없음 — 먼저 얼굴 등록";
        return;
    }
    double best = -2, second = -2;
    for (auto &u : users) {
        double score = -2;
        if (s.multiViewMatching) {
            score = multiViewScore(o, u);
        } else if (s.averageEmbeddings) {
            Embedding avg(o.embedding.size(), 0);
            for (auto &e : u.embeddings)
                if (e.size() == avg.size())
                    for (size_t j = 0; j < avg.size(); ++j)
                        avg[j] += e[j];
            if (normalize(avg))
                score = cosine(o.embedding, avg);
        } else
            for (auto &e : u.embeddings) {
                double v = cosine(o.embedding, e);
                if (std::isfinite(v))
                    score = std::max(score, v);
            }
        if (score > best) {
            second = best;
            o.top2UserId = o.userId;
            best = score;
            o.userId = u.id;
            o.name = u.name;
        } else if (score > second) {
            second = score;
            o.top2UserId = u.id;
        }
    }
    if (best < -1) {
        o.reason = "호환되는 등록 특징 없음";
        o.userId = 0;
        return;
    }
    o.similarity = best;
    o.top1UserId = o.userId;
    if (second >= -1)
        o.top2Similarity = second;
    if (!std::isfinite(s.threshold())) {
        o.code = ReasonCode::ThresholdUnset;
        o.reason = "임계값 미설정 — 설정/평가에서 기준을 지정하세요";
        return;
    }
    if (best >= s.threshold()) {
        o.status = Status::Registered;
        o.code = ReasonCode::Registered;
        o.reason.clear();
    } else {
        o.status = Status::Unknown;
        o.code = ReasonCode::Unknown;
        o.userId = 0;
        o.name = "UNKNOWN";
        o.reason = "미등록 후보";
    }
}
std::vector<Observation> VisionPipeline::process(const cv::Mat &m, const std::vector<User> &users,
                                                 bool registration) {
    auto t = Clock::now();
    auto faces = detector_.detect(m);
    detectMs = elapsed(t);
    inferMs = compareMs = 0;
    std::vector<Observation> out;
    const int selected = registration ? RegistrationRegion::select(faces, m.size()) : -1;
    for (size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
        auto &f = faces[faceIndex];
        Observation o;
        o.face = f;
        o.registrationEligible = !registration || int(faceIndex) == selected;
        if (!o.registrationEligible) {
            o.code = ReasonCode::UnstableResult;
            o.reason = "등록 ROI 밖 또는 대상 불명확 — 품질/특징 검사 미실행";
            o.rawCode = o.code; o.rawReason = o.reason;
            out.push_back(std::move(o));
            continue;
        }
        o.quality = quality_.check(m, f, settings_);
        o.reason = o.quality.reason;
        o.code = o.quality.code;
        if (o.quality.usable) {
            try {
                o.alignedImage = aligner_.align(m, f);
                o.alignmentPassed = true;
            } catch (const std::exception &e) {
                o.code = ReasonCode::AlignmentFailed;
                o.reason = QString::fromUtf8(e.what());
            }
            if (o.alignmentPassed) {
                auto a = Clock::now();
                try {
                    o.embedding = recognizer_.extract(o.alignedImage);
                    o.inferencePassed = true;
                } catch (const std::exception &e) {
                    o.code = ReasonCode::ModelError;
                    o.reason = QString::fromUtf8(e.what());
                }
                o.inferMs = elapsed(a);
                inferMs += o.inferMs;
                if (o.inferencePassed) {
                    a = Clock::now();
                    if (settings_.multiViewMatching) {
                        auto pose = EnrollmentDirection::estimate(f, m.size(), settings_);
                        if (pose.reliable) {
                            o.view.yaw = pose.yaw;
                            o.view.pitch = pose.pitch;
                            o.view.roll = pose.roll;
                            o.view.confidence = std::clamp(1. - pose.residual / .06, 0., 1.);
                            o.view.category = MultiViewCollector::category(MultiViewCollector::bucket(pose));
                        }
                    }
                    RecognitionPolicy::compare(o, users, settings_);
                    o.compareMs = elapsed(a);
                    compareMs += o.compareMs;
                }
            }
        }
        if (!registration)
            o.alignedImage.release();
        o.rawCode = o.code;
        o.rawReason = o.reason;
        out.push_back(std::move(o));
    }
    return out;
}
} // namespace fs
