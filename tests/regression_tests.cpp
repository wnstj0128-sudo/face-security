#include "Enrollment.h"
#include "enrollment_fixture.h"
#include "FrameProvider.h"
#include "Tracking.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <sqlite3.h>
#include <iostream>
#include <thread>
#include <cmath>
using namespace fs;
namespace {
int checks = 0;
void check(bool ok, const char *what) {
    ++checks;
    if (!ok)
        throw std::runtime_error(what);
}
template <class F> bool rejects(F f) {
    try {
        f();
        return false;
    } catch (const std::exception &) {
        return true;
    }
}
Embedding feature(int i) {
    Embedding e(512);
    e[0] = 1;
    e[i + 1] = .2f;
    normalize(e);
    return e;
}
Observation sample(int i) {
    Observation o;
    o.face.box = {0, 0, 140, 160};
    o.face.score = .99f;
    o.face = fixture::stageFace(i);
    o.quality.usable = o.alignmentPassed = o.inferencePassed = true;
    o.embedding = feature(i);
    o.alignedImage = cv::Mat(112, 112, CV_8UC3, cv::Scalar(40 + 10 * i, 40 + 10 * i, 40 + 10 * i));
    return o;
}
struct Counters {
    std::atomic<int> opens{0}, closes{0};
};
class SyntheticSource : public FrameSource {
    std::shared_ptr<Counters> counts_;

  public:
    explicit SyntheticSource(std::shared_ptr<Counters> c) : counts_(c) {}
    void open(const Settings &) override {
        ++counts_->opens;
    }
    bool read(cv::Mat &m) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        m = cv::Mat(48, 64, CV_8UC3, cv::Scalar(123, 123, 123));
        return true;
    }
    void close() override {
        ++counts_->closes;
    }
};
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        Settings s;
        s.thresholds = {.4, .5, .6};
        check(EnrollmentSampleCount == 15, "single enrollment constant");
        auto legacy = s.json();
        legacy["samples"] = 10;
        check(Settings::fromJson(legacy).samples == MultiViewSampleCount,
              "legacy settings cannot change sample target");
        EnrollmentCollector collector;
        auto start = Clock::now();
        auto o = sample(0);
        collector.consume({}, start);
        check(collector.samples().empty(), "no face not collected");
        collector.consume({o, o}, start);
        check(collector.samples().empty(), "multiple faces not collected");
        auto bad = o;
        bad.quality.usable = false;
        collector.consume({bad}, start);
        check(collector.samples().empty(), "low quality not collected");
        bad = o;
        bad.alignmentPassed = false;
        collector.consume({bad}, start);
        check(collector.samples().empty(), "failed alignment not collected");
        bad = o;
        bad.inferencePassed = false;
        collector.consume({bad}, start);
        check(collector.samples().empty(), "model failure not collected");
        bad = o;
        bad.embedding[0] = NAN;
        collector.consume({bad}, start);
        check(collector.samples().empty(), "NaN sample not collected");
        fixture::offer(collector, o, start);
        check(collector.samples().size() == 1, "first valid sample");
        collector.consume({sample(1)}, start + std::chrono::milliseconds(100));
        check(collector.samples().size() == 1, "capture interval enforced");
        collector.consume({o}, start + std::chrono::seconds(1));
        check(collector.samples().size() == 1, "duplicate image and embedding rejected");
        for (int i = 1; i < 15; ++i)
            fixture::offer(collector, sample(i), start + std::chrono::seconds(i + 1));
        check(collector.complete() && collector.samples().size() == 15,
              "exactly fifteen distinct synthetic samples");
        collector.consume({sample(16)}, start + std::chrono::seconds(17));
        check(collector.samples().size() == 15, "complete collector cannot overrun");
        QTemporaryDir dir;
        QString path = dir.filePath("regression.db");
        DatabaseManager db(path);
        check(rejects([&] { db.addUser("fixture", std::vector<Embedding>(14, feature(0)), "model"); }),
              "reject fourteen");
        check(rejects([&] { db.addUser("fixture", std::vector<Embedding>(16, feature(0)), "model"); }),
              "reject sixteen");
        auto vectors = collector.samples();
        vectors[5][0] = INFINITY;
        check(rejects([&] { db.addUser("fixture", vectors, "model"); }), "reject infinite embedding");
        check(db.users().empty(), "invalid enrollment leaves no user");
        auto id = db.addUser("fixture", collector.samples(), "model");
        auto stored = db.users("model");
        check(stored.size() == 1 && stored[0].embeddings.size() == 15, "DB exact count after commit");
        check(cosine(stored[0].embeddings[8], collector.samples()[8]) > .999999,
              "DB roundtrip numerical integrity");
        RuntimeState runtime(s);
        runtime.reload(db, "model");
        auto old = runtime.gallery();
        runtime.reload(db, "model");
        check(runtime.gallery().revision == old.revision, "unchanged reload preserves LIVE confirmation");
        auto id2 = db.addUser("fixture2", std::vector<Embedding>(15, feature(30)), "model");
        runtime.reload(db, "model");
        auto newer = runtime.gallery();
        check(old.users->size() == 1 && newer.users->size() == 2 && newer.revision > old.revision,
              "immutable gallery publication");
        check(runtime.settings().first.threshold() == .5, "enrollment reload preserves threshold");
        db.deleteUser(id2);
        runtime.reload(db, "model");
        check(runtime.gallery().users->size() == 1 && newer.users->size() == 2,
              "deletion updates next snapshot safely");
        s.mode = 2;
        runtime.configure(s);
        check(runtime.settings().first.threshold() == .6, "live mode revision");
        auto rev = runtime.settings().second;
        runtime.configure(s);
        check(runtime.settings().second == rev, "unchanged settings do not reset stabilization");
        db.saveSettings(s);
        {
            DatabaseManager reopened(path);
            check(reopened.users("model")[0].id == id && reopened.settings().threshold() == .6,
                  "restart persistence");
        }
        sqlite3 *raw = nullptr;
        sqlite3_open(path.toUtf8().constData(), &raw);
        auto rc = sqlite3_exec(raw,
                               "DELETE FROM face_embeddings WHERE embedding_id IN (SELECT embedding_id FROM "
                               "face_embeddings ORDER BY embedding_id DESC LIMIT 5)",
                               nullptr, nullptr, nullptr);
        sqlite3_close(raw);
        check(rc == SQLITE_OK && db.users("model")[0].embeddings.size() == 10,
              "legacy ten-sample users remain readable");
        sqlite3_open(path.toUtf8().constData(), &raw);
        sqlite3_exec(raw,
                     "CREATE TRIGGER simulated_disk_failure BEFORE INSERT ON face_embeddings "
                     "WHEN (SELECT count(*) FROM face_embeddings WHERE user_id=NEW.user_id)>=5 "
                     "BEGIN SELECT RAISE(ABORT,'simulated write failure'); END",
                     nullptr, nullptr, nullptr);
        sqlite3_close(raw);
        check(rejects([&] { db.addUser("must roll back", collector.samples(), "model"); }),
              "SQLite write failure propagates");
        check(db.users().size() == 1 && db.users()[0].embeddings.size() == 10,
              "partial failed save rolls back without damaging existing user");
        o = sample(0);
        s.thresholds.fill(NAN);
        RecognitionPolicy::compare(o, stored, s);
        check(o.code == ReasonCode::ThresholdUnset && std::isfinite(o.similarity) &&
                  o.status == Status::Uncertain,
              "unset threshold reports real score without definitive identity");
        s.thresholds.fill(.5);
        RecognitionPolicy::compare(o, stored, s);
        check(o.code == ReasonCode::Registered && o.top1UserId == id, "identity at finite test policy");
        User runner{42, "runner", {feature(30), feature(31)}};
        RecognitionPolicy::compare(o, {stored[0], runner}, s);
        check(o.top2UserId == 42 && std::isfinite(o.top2Similarity), "top2 is distinct user");
        o.embedding.assign(512, 0);
        o.embedding[511] = 1;
        RecognitionPolicy::compare(o, stored, s);
        check(o.code == ReasonCode::Unknown && o.userId == 0, "good quality nonmatch is unknown");
        RecognitionPolicy::compare(o, {}, s);
        check(o.code == ReasonCode::NoEnrollment, "missing gallery separate");
        auto counts = std::make_shared<Counters>();
        FrameProvider hub([counts] { return std::make_unique<SyntheticSource>(counts); });
        {
            auto live = std::make_unique<FrameProvider::Lease>(hub.acquire(s));
            auto reg = std::make_unique<FrameProvider::Lease>(hub.acquire(s));
            check(hub.consumers() == 2 && hub.openCount() == 1 && counts->opens == 1,
                  "A live then registration single device");
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            auto f = hub.latest();
            check(!f.image.empty() && f.sequence > 0, "shared frame delivered");
            f.image.setTo(cv::Scalar());
            check(hub.latest().image.at<cv::Vec3b>(0, 0)[0] == 123, "consumer cannot mutate shared capture");
            auto mismatch = s;
            mismatch.width = 1280;
            check(rejects([&] { hub.acquire(mismatch); }) && hub.consumers() == 2,
                  "conflicting device request rejected without leak");
            auto seq = hub.latest().sequence;
            live.reset();
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            check(hub.consumers() == 1 && hub.latest().sequence > seq && counts->closes == 0,
                  "D live stop preserves registration capture");
            reg.reset();
            check(hub.consumers() == 0 && counts->closes == 1, "last consumer closes device");
        }
        {
            auto reg = hub.acquire(s);
            {
                auto live = hub.acquire(s);
                check(hub.openCount() == 2 && hub.consumers() == 2,
                      "C registration then live shares reopened device");
            }
            check(hub.consumers() == 1, "B registration does not auto start monitoring");
        }
        check(counts->closes == 2 && hub.latest().image.empty(), "release clears frame memory");
        FaceTracker tracker("test");
        o = sample(0);
        o.status = Status::Registered;
        o.userId = id;
        std::vector<Observation> faces{o};
        tracker.update(faces, start, s, utcNow());
        int track = faces[0].trackId;
        tracker.resetDecisions();
        faces = {o};
        tracker.update(faces, start + std::chrono::milliseconds(300), s, utcNow());
        check(faces[0].trackId == track && faces[0].status == Status::Uncertain,
              "gallery update preserves track but reconfirms identity");
        Face face;
        face.box = {0, 0, 140, 160};
        face.score = .99f;
        face.landmarks = {cv::Point2f(30, 40), {90, 40}, {60, 75}, {40, 110}, {80, 110}};
        cv::Mat gray(200, 200, CV_8UC3, cv::Scalar(128, 128, 128));
        auto q = FaceQualityChecker().check(gray, face, s);
        check(!q.usable && q.code == ReasonCode::LowQuality, "blur reason distinct");
        face.landmarks[1] = {50, 110};
        q = FaceQualityChecker().check(gray, face, s);
        check(!q.usable && q.code == ReasonCode::PoseOutOfRange, "measured eye roll beyond limit");
        FramePacket p;
        p.faces = {o};
        p.threshold = NAN;
        check(diagnosticText(p).contains("Top-1") && diagnosticText(p).contains("512"),
              "diagnostic includes features and matching stages");
        std::cout << "PASS " << checks << " regression checks (synthetic, NOT recognition accuracy)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
