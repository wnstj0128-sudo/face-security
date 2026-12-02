#include "Calibration.h"
#include "Database.h"
#include "FrameProvider.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <iostream>
using namespace fs;
namespace {
int checks = 0;
void check(bool b, const char *m) {
    ++checks;
    if (!b)
        throw std::runtime_error(m);
}
template <class F> bool rejects(F f) {
    try {
        f();
        return false;
    } catch (const std::exception &) {
        return true;
    }
}
Embedding unit(int n) {
    Embedding e(512);
    e[n] = 1;
    return e;
}
QJsonObject label(qint64 id, QString person, QString session, QString split = "calibration") {
    return {{"user_id", id},
            {"person_id", person},
            {"session_id", session},
            {"split", split},
            {"dataset_version", "synthetic-unit-only"},
            {"consent", true},
            {"truth_confirmed", true},
            {"enrollment_disjoint", true}};
}
FramePacket packet(double score, qint64 nearest = 1) {
    FramePacket p;
    p.actualWidth = 640;
    p.actualHeight = 480;
    p.modelVersion = "fixture-model";
    p.totalMs = 12;
    p.frameSequence = 12;
    Observation o;
    o.face.box = {20, 20, 150, 160};
    o.face.score = .97f;
    o.quality.usable = true;
    o.alignmentPassed = o.inferencePassed = true;
    o.embedding = unit(0);
    o.top1UserId = nearest;
    o.similarity = score;
    o.code = ReasonCode::ThresholdUnset;
    p.faces = {o};
    return p;
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        Settings s;
        std::vector<User> g{{1, "private name not in report", std::vector<Embedding>(15, unit(0))},
                            {2, "second fixture", std::vector<Embedding>(15, unit(1))}};
        auto gh = galleryHash(g);
        auto known = label(1, "registered:1", "known-cal");
        CameraCalibration::validateLabel(known, g);
        auto unknown = label(0, "U01", "unknown-cal");
        CameraCalibration::validateLabel(unknown, g);
        auto bad = known;
        bad["consent"] = false;
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }), "consent required");
        bad = known;
        bad["enrollment_disjoint"] = false;
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }), "enrollment separation required");
        bad = known;
        bad["truth_confirmed"] = false;
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }),
              "ground truth confirmation required");
        bad = known;
        bad["user_id"] = 99;
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }), "unknown registered ID rejected");
        bad = known;
        bad["person_id"] = "alias";
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }),
              "registered alias cannot evade split checks");
        bad = unknown;
        bad["person_id"] = "registered:1";
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }),
              "unknown cannot use registered prefix");
        bad = known;
        bad["session_id"] = "";
        check(rejects([&] { CameraCalibration::validateLabel(bad, g); }), "session required");
        auto kc = CameraCalibration::capture(known, packet(.9), s, gh);
        auto uc = CameraCalibration::capture(unknown, packet(.3), s, gh);
        check(kc["searched"].toBool() && kc["similarity"].toDouble() == .9,
              "scores collected without threshold");
        auto json = QJsonDocument(kc).toJson();
        check(!json.contains("private name") && !kc.contains("embedding") && !kc.contains("image"),
              "metadata excludes name vector and image");
        check(kc["embedding_dimension"].toInt() == 512 && kc["actual_width"].toInt() == 640,
              "actual pipeline dimensions retained");
        FramePacket none = packet(.9);
        none.faces.clear();
        auto missed = CameraCalibration::capture(label(1, "registered:1", "miss"), none, s, gh);
        check(!missed["detected"].toBool() && !missed["searched"].toBool() && missed["similarity"].isNull(),
              "miss retained without invented score");
        auto low = packet(NAN);
        low.faces[0].quality.usable = false;
        low.faces[0].inferencePassed = false;
        low.faces[0].code = ReasonCode::LowQuality;
        auto lowCase = CameraCalibration::capture(label(1, "registered:1", "low"), low, s, gh);
        check(lowCase["detected"].toBool() && !lowCase["searched"].toBool() &&
                  lowCase["reason_code"] == "LOW_QUALITY",
              "quality failure retained separately");
        auto multi = packet(.9);
        multi.faces.push_back(multi.faces[0]);
        auto mc = CameraCalibration::capture(known, multi, s, gh);
        check(!mc["searched"].toBool() && mc["reason_code"] == "MULTIPLE_FACES",
              "ambiguous multi face not searched");
        check(rejects([&] { CameraCalibration::validateAppend(kc, {kc}); }),
              "same session not independent twice");
        auto reused = uc;
        reused["split"] = "test";
        reused["session_id"] = "other-session";
        check(rejects([&] { CameraCalibration::validateAppend(reused, {uc}); }),
              "unknown person split leakage rejected");
        check(rejects([&] { CameraCalibration::validateAppend(uc, {reused}); }),
              "reverse split leakage rejected");
        check(rejects([&] {
                  CameraCalibration::analyze({kc}, s, "fixture-model", g, "synthetic-unit-only", true);
              }),
              "known-only cannot calibrate");
        check(rejects([&] {
                  CameraCalibration::analyze({uc}, s, "fixture-model", g, "synthetic-unit-only", true);
              }),
              "unknown-only cannot calibrate");
        QJsonArray cases{kc, missed, lowCase};
        for (int i = 0; i < 100; ++i)
            cases.append(CameraCalibration::capture(label(0, QString("negative-%1").arg(i), "cal"),
                                                    packet(i / 125.), s, gh));
        auto r = CameraCalibration::analyze(cases, s, "fixture-model", g, "synthetic-unit-only", true);
        auto ts = r["thresholds"].toArray();
        check(ts.size() == 3 && ts[0].toDouble() < ts[1].toDouble() && ts[1].toDouble() < ts[2].toDouble(),
              "data derived ordered modes");
        check(r["sample_count"].toInt() == 103 && r["person_count"].toInt() == 101,
              "person and session sample counts distinct");
        auto mode = r["modes"].toArray()[0].toObject();
        check(mode["fpir"].toObject()["n"].toInt() == 100 && mode["fnir"].toObject()["n"].toInt() == 1,
              "search denominators exclude acquisition failures");
        check(mode["detection_miss"].toObject()["errors"].toInt() == 1 &&
                  mode["uncertain"].toObject()["errors"].toInt() == 1,
              "miss and uncertain rates separated");
        check(mode["target_status"] == "검증 부족", "calibration never marked validated");
        double prevFp = 2, prevFn = -1;
        bool monotonic = true;
        for (auto v : r["curve"].toArray()) {
            auto o = v.toObject();
            double fp = o["fpir"].toObject()["rate"].toDouble(), fn = o["fnir"].toObject()["rate"].toDouble();
            monotonic &= fp <= prevFp && fn >= prevFn;
            prevFp = fp;
            prevFn = fn;
        }
        check(monotonic, "higher thresholds FPIR nonincreasing FNIR nondecreasing");
        auto applied = CameraCalibration::apply(r, s, "fixture-model", g);
        check(applied.thresholds[1] == ts[1].toDouble(), "apply computed thresholds");
        check(applied.calibrationSessions.size() == 103 && applied.calibrationUnknownPeople.size() == 100,
              "split exclusion persists");
        auto tampered = r;
        auto altered = ts;
        altered[0] = -.9;
        tampered["thresholds"] = altered;
        check(rejects([&] { CameraCalibration::apply(tampered, s, "fixture-model", g); }),
              "unmeasured candidate tampering rejected");
        auto changed = s;
        changed.width = 1280;
        check(rejects([&] { CameraCalibration::apply(r, changed, "fixture-model", g); }),
              "camera change invalidates candidate");
        changed = s;
        changed.minSharpness += 1;
        check(rejects([&] {
                  CameraCalibration::analyze(cases, changed, "fixture-model", g, "synthetic-unit-only", true);
              }),
              "quality change invalidates stored scores");
        auto modifiedGallery = g;
        modifiedGallery.push_back(User{2, "other", {unit(1)}});
        check(rejects([&] { CameraCalibration::apply(r, s, "fixture-model", modifiedGallery); }),
              "gallery change invalidates candidate");
        auto testKnown =
            CameraCalibration::capture(label(1, "registered:1", "known-test", "test"), packet(.9), s, gh);
        auto testUnknown = CameraCalibration::capture(label(0, "held-out-unknown", "unknown-test", "test"),
                                                      packet(.2), s, gh);
        auto history = cases;
        history.append(testKnown);
        history.append(testUnknown);
        auto test =
            CameraCalibration::analyze(history, applied, "fixture-model", g, "synthetic-unit-only", false);
        check(test["sample_count"].toInt() == 2, "final test uses only held out cases");
        check(test["modes"].toArray()[0].toObject()["target_status"] == "검증 부족",
              "small final test not security proof");
        check(rejects([&] {
                  CameraCalibration::analyze(history, s, "fixture-model", g, "synthetic-unit-only", false);
              }),
              "test cannot authenticate with missing thresholds");
        auto wrong = packet(.99, 2);
        auto wrongCase =
            CameraCalibration::capture(label(1, "registered:1", "wrong-test", "test"), wrong, s, gh);
        history.append(wrongCase);
        test = CameraCalibration::analyze(history, applied, "fixture-model", g, "synthetic-unit-only", false);
        check(test["modes"].toArray()[0].toObject()["fnir"].toObject()["errors"].toInt() == 1,
              "wrong identity contributes FNIR");
        check(test["modes"].toArray()[0].toObject()["wrong_identity"].toObject()["errors"].toInt() == 1,
              "wrong identity separately counted");
        check(test["alert_metrics"].isNull(), "frame case cannot fabricate event error rates");
        auto diagnosticOff = s;
        diagnosticOff.diagnosticsEnabled = false;
        check(diagnosticOff.protocolKey() == s.protocolKey(),
              "diagnostic toggle does not invalidate calibration");
        check(!Settings::fromJson(diagnosticOff.json()).diagnosticsEnabled, "diagnostic setting roundtrip");
        QTemporaryDir dir;
        DatabaseManager db(dir.filePath("test.db"));
        db.addUser("fixture", std::vector<Embedding>(15, unit(0)), "fixture-model");
        db.addUser("fixture2", std::vector<Embedding>(15, unit(1)), "fixture-model");
        db.saveCameraCase(kc);
        db.saveCameraCase(uc);
        check(db.cameraCases().size() == 2, "camera cases persisted in SQLite");
        check(rejects([&] { db.saveCameraCase(kc); }) && db.cameraCases().size() == 2,
              "duplicate transaction rolls back");
        check(db.users()[0].embeddings.size() == 15, "measurement saves do not alter enrollment");
        db.saveSettings(applied);
        db.saveEvaluation(r);
        {
            DatabaseManager reopened(dir.filePath("test.db"));
            check(reopened.cameraCases().size() == 2 && reopened.settings().thresholds == applied.thresholds,
                  "restart measurement and threshold persistence");
            check(reopened.settings().calibrationCaptureContext == applied.calibrationCaptureContext,
                  "camera calibration provenance persists");
        }
        check(db.evaluations().size() == 1, "measurement cases do not hide reports");
        RuntimeState rt(applied);
        auto newer = applied;
        newer.mode = 2;
        rt.configure(newer);
        check(rt.settings().first.threshold() == applied.thresholds[2], "LIVE security mode policy revision");
        check(rejects([&] { EvaluationManager::summarize({}, NAN); }),
              "NaN threshold not false measured metrics");
        EvalCase invalid;
        invalid.searched = true;
        invalid.score = NAN;
        check(rejects([&] { EvaluationManager::calibrate({invalid}); }),
              "nonfinite calibration score rejected");
        check(EvaluationManager::summarize({}, .5)["fpir"].toObject()["rate"].isNull(),
              "no data reports unmeasured not zero");
        auto audit = CameraCalibration::audit({g[0], User{2, "same template", {unit(0)}}});
        check(audit["cross_user_pairs"].toArray()[0].toObject()["max_cosine"].toDouble() == 1,
              "duplicate possibility audit measures cross user similarity");
        check(!QJsonDocument(audit).toJson().contains("private name"), "audit exports IDs without names");
        std::cout << "PASS " << checks << " calibration checks (synthetic only, NOT recognition accuracy)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
