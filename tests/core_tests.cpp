#include "Database.h"
#include "Evaluation.h"
#include "Tracking.h"
#include "Types.h"
#include "Vision.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
using namespace fs;
namespace {
int checks = 0;
void check(bool b, const char *m) {
    ++checks;
    if (!b)
        throw std::runtime_error(m);
}
Embedding unit(int i) {
    Embedding e(512, 0);
    e.at(i) = 1;
    return e;
}
Observation observation(Status s, qint64 id = 0) {
    Observation o;
    o.face.box = {10, 10, 140, 160};
    o.embedding = unit(0);
    o.quality.usable = true;
    o.status = s;
    o.userId = id;
    return o;
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        auto a = unit(0), b = unit(1);
        check(cosine(a, a) == 1, "self similarity");
        check(cosine(a, b) == 0, "orthogonal");
        check(std::isnan(cosine(a, {})), "dimension safety");
        Embedding zero(512);
        check(!normalize(zero), "zero reject");
        a[0] = NAN;
        check(!normalize(a), "NaN reject");
        Settings s;
        check(!std::isfinite(s.threshold()), "unset threshold");
        auto round = Settings::fromJson(s.json());
        check(!std::isfinite(round.threshold()), "unset roundtrip");
        User user{1, "synthetic", {unit(0)}};
        Observation o = observation(Status::Uncertain);
        RecognitionPolicy::compare(o, {user}, s);
        check(o.status == Status::Uncertain, "unconfigured cannot recognize");
        s.thresholds.fill(.5);
        RecognitionPolicy::compare(o, {user}, s);
        check(o.status == Status::Registered && o.userId == 1, "registered");
        o.embedding = unit(1);
        RecognitionPolicy::compare(o, {user}, s);
        check(o.status == Status::Unknown, "unknown");
        o.quality.usable = false;
        RecognitionPolicy::compare(o, {user}, s);
        check(o.status == Status::Uncertain, "poor quality never unknown");
        o.quality.usable = true;
        RecognitionPolicy::compare(o, {}, s);
        check(o.status == Status::Uncertain, "no enrollment");
        QTemporaryDir dir;
        {
            DatabaseManager db(dir.filePath("test.db"));
            db.saveSettings(s);
            check(db.settings().threshold() == .5, "settings persistence");
            std::vector<Embedding> es(EnrollmentSampleCount, unit(0));
            auto id = db.addUser("=synthetic user", es, "test-model");
            check(db.users("test-model").at(0).embeddings.size() == EnrollmentSampleCount,
                  "embedding roundtrip");
            check(db.users("wrong-model").at(0).embeddings.empty(), "model isolation");
            Event event;
            event.session = "test";
            event.trackId = 1;
            event.userId = id;
            event.status = Status::Unknown;
            event.firstSeen = event.lastSeen = utcNow();
            db.saveEvent(event);
            auto first = event.id;
            db.saveEvent(event);
            check(db.events().size() == 1, "event update no duplicate");
            db.review(first, "test review");
            db.saveEvent(event);
            check(db.events()[0].review == "reviewed", "review not overwritten by worker");
            exportEventsCsv(dir.filePath("out.csv"), db.events());
            check(csvCell("=formula").startsWith("\"'="), "CSV formula escape");
            db.deleteUser(id);
            check(db.users().empty(), "cascade user delete");
            check(db.events()[0].userId == 0, "event foreign key null");
            db.purge();
            check(db.events().empty(), "purge");
        }
        auto t = Clock::now();
        FaceTracker tracker("test");
        std::vector<Observation> faces{observation(Status::Unknown)};
        auto tracks = tracker.update(faces, t, s, utcNow());
        check(faces[0].status == Status::Uncertain, "no instantaneous unknown");
        int id = faces[0].trackId;
        for (int i = 1; i <= 8; ++i) {
            faces = {observation(Status::Unknown)};
            tracks = tracker.update(faces, t + std::chrono::milliseconds(i * 250), s, utcNow());
        }
        check(faces[0].trackId == id && faces[0].status == Status::Unknown, "time stabilization");
        check(AlertManager::shouldAlert(*tracks[0], t + std::chrono::seconds(2), s), "first alarm");
        check(!AlertManager::shouldAlert(*tracks[0], t + std::chrono::seconds(40), s),
              "continuous event no repeat");
        faces.clear();
        tracker.update(faces, t + std::chrono::milliseconds(2200), s, utcNow());
        faces = {observation(Status::Unknown)};
        tracks = tracker.update(faces, t + std::chrono::milliseconds(2300), s, utcNow());
        check(faces[0].status == Status::Uncertain, "gap resets confirmation");
        faces = {observation(Status::Unknown)};
        tracker.update(faces, t + std::chrono::seconds(8), s, utcNow());
        check(faces[0].trackId != id, "expired ID not reused");
        FaceTracker overlap("overlap");
        faces = {observation(Status::Unknown), observation(Status::Unknown)};
        overlap.update(faces, t, s, utcNow());
        int old = faces[0].trackId;
        faces = {observation(Status::Unknown), observation(Status::Unknown)};
        overlap.update(faces, t + std::chrono::milliseconds(200), s, utcNow());
        check(faces[0].trackId != old && faces[0].trackId != faces[1].trackId,
              "ambiguous crossing creates separate tracks");
        std::vector<EvalCase> cases(4);
        cases[0].truth = 1;
        cases[0].bestUser = 1;
        cases[0].detected = cases[0].searched = true;
        cases[0].score = .8;
        cases[1].truth = 1;
        cases[1].bestUser = 2;
        cases[1].detected = cases[1].searched = true;
        cases[1].score = .9;
        cases[2].detected = cases[2].searched = true;
        cases[2].score = .6;
        cases[3].detected = false;
        auto report = EvaluationManager::summarize(cases, .5);
        check(report["fpir"].toObject()["errors"].toInt() == 1, "FPIR count");
        check(report["fpir"].toObject()["n"].toInt() == 1, "search denominator excludes miss");
        check(report["fnir"].toObject()["errors"].toInt() == 1, "wrong identity is FNIR");
        check(report["wrong_identity"].toObject()["errors"].toInt() == 1, "wrong identity separate");
        check(report["detection_miss"].toObject()["errors"].toInt() == 1, "detection miss separate");
        check(binomial(0, 0)["rate"].isNull(), "unmeasured null");
        check(binomial(0, 10)["high95"].toDouble() > .1, "small sample uncertainty");
        auto thresholds = EvaluationManager::calibrate(cases);
        check(thresholds[0] > .6 && thresholds[0] <= thresholds[1] && thresholds[1] <= thresholds[2],
              "data-derived ordered thresholds");
        Face f;
        f.box = {0, 0, 80, 80};
        f.score = .99f;
        f.landmarks = {cv::Point2f(25, 25), {55, 25}, {40, 40}, {30, 60}, {50, 60}};
        cv::Mat img(200, 200, CV_8UC3, cv::Scalar(128, 128, 128));
        check(!FaceQualityChecker().check(img, f, s).usable, "small original face rejected");
        auto pose = FacePoseEstimator().estimate(f, img.size(), s);
        check(!pose.yaw && !pose.pitch && pose.roll.has_value(), "no fabricated yaw pitch");
        {
            QString manifest = dir.filePath("event-truth.json");
            QJsonArray exposures;
            auto add = [&](QString person, bool registered, QJsonArray tracks) {
                exposures.append(QJsonObject{{"person_id", person},
                                             {"session_id", "synthetic-test-session"},
                                             {"registered", registered},
                                             {"visible_at", "2026-11-06T01:00:00.000Z"},
                                             {"last_visible_at", "2026-11-06T01:00:10.000Z"},
                                             {"track_ids", tracks}});
            };
            add("known", true, {1});
            add("unknown", false, {2});
            add("missed", false, {});
            QFile file(manifest);
            check(file.open(QIODevice::WriteOnly), "event fixture open");
            file.write(QJsonDocument(QJsonObject{{"dataset_version", "synthetic-unit-only"},
                                                 {"consent_obtained", true},
                                                 {"exposures", exposures}})
                           .toJson());
            file.close();
            Event a;
            a.session = "synthetic-test-session";
            a.trackId = 1;
            a.alert = true;
            a.alertAt = "2026-11-06T01:00:02.000Z";
            Event b = a;
            b.trackId = 2;
            b.alertAt = "2026-11-06T01:00:03.000Z";
            Event c = b;
            c.alertAt = "2026-11-06T01:00:05.000Z";
            auto metrics = EvaluationManager::evaluateEvents(manifest, {a, b, c});
            check(metrics["registered_false_alert_rate"].toObject()["rate"].toDouble() == 1.,
                  "known false alerts");
            check(metrics["unknown_missed_alert_rate"].toObject()["rate"].toDouble() == .5,
                  "undetected person in alert denominator");
            check(metrics["mean_unknown_alert_delay_seconds"].toDouble() == 3., "alert latency");
            check(metrics["duplicate_alert_count"].toInt() == 1, "duplicate alerts");
            DatabaseManager eventsDb(dir.filePath("events.db"));
            a.firstSeen = a.lastSeen = "2026-11-06T01:00:00.000Z";
            a.status = Status::Unknown;
            eventsDb.saveEvent(a);
            check(eventsDb.events()[0].alertAt == a.alertAt, "alert timestamp persistence");
            eventsDb.saveEvaluation(metrics);
            check(eventsDb.evaluations().size() == 1, "event evaluation persistence");
            bool rejected = false;
            try {
                EvaluationManager::evaluateEvents(manifest, {a});
            } catch (const std::exception &) {
                rejected = true;
            }
            check(rejected, "missing track labels rejected");
        }
        std::cout << "PASS " << checks << " checks (synthetic unit tests, not recognition accuracy)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
