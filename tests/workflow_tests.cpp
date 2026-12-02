#include "Enrollment.h"
#include "Database.h"
#include "FrameProvider.h"
#include "Tracking.h"
#include "enrollment_fixture.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
using namespace fs;
int checks = 0;
void check(bool ok, const char *name) {
    ++checks;
    if (!ok)
        throw std::runtime_error(name);
}
template <class F> bool rejects(F f) {
    try {
        f();
        return false;
    } catch (...) {
        return true;
    }
}
Embedding embedding(int i) {
    Embedding e(512);
    e[0] = 1;
    e[i + 1] = .2f;
    normalize(e);
    return e;
}
Observation observation(int i) {
    Observation o;
    o.face = fixture::stageFace(i);
    o.quality.usable = o.alignmentPassed = o.inferencePassed = true;
    o.embedding = embedding(i);
    o.alignedImage = cv::Mat(112, 112, CV_8UC3, cv::Scalar::all(40 + i * 10));
    return o;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        Settings s;
        for (int stage = 0; stage < 5; ++stage) {
            int index = std::array<int, 5>{0, 5, 8, 11, 13}[stage];
            auto f = fixture::stageFace(index);
            auto p = EnrollmentDirection::estimate(f, {640, 480}, s);
            check(p.reliable, "projected pose reliable");
            check(EnrollmentDirection::matches(stage, p), "projected direction matches intended stage");
            for (int other = 0; other < 5; ++other)
                if (other != stage)
                    check(!EnrollmentDirection::matches(other, p), "wrong stage rejected");
        }
        auto mirrored = EnrollmentDirection::estimate(fixture::face(-20, 0, true), {640, 480}, s, true);
        check(mirrored.reliable && EnrollmentDirection::matches(1, mirrored),
              "mirrored input corrected to user's left");
        auto bad = fixture::face(0, 0);
        bad.landmarks[2].x += 55;
        check(!EnrollmentDirection::estimate(bad, {640, 480}, s).reliable, "inconsistent landmarks rejected");
        bad.landmarks[0].x = NAN;
        check(!EnrollmentDirection::estimate(bad, {640, 480}, s).reliable, "nonfinite landmarks rejected");
        check(!EnrollmentDirection::matches(
                  1, EnrollmentDirection::estimate(fixture::face(-55, 0), {640, 480}, s)),
              "excessive yaw rejected");
        EnrollmentCollector c;
        auto now = Clock::now();
        auto side = observation(5);
        fixture::offer(c, side, now);
        check(c.samples().empty(), "cannot begin with side pose");
        now += std::chrono::seconds(1);
        for (int i = 0; i < 15; ++i) {
            auto o = observation(i);
            fixture::offer(c, o, now + std::chrono::seconds(i));
            check(c.samples().size() == size_t(i + 1), "required stage sample accepted");
            if (i == 4 || i == 7 || i == 10 || i == 12)
                check(c.stageCount() == 0, "stage transition resets per-stage counter");
        }
        check(c.complete() && c.samples().size() == 15, "5+3+3+2+2 completion");
        fixture::offer(c, observation(15), now + std::chrono::seconds(16));
        check(c.samples().size() == 15, "no sample overrun");
        EnrollmentCollector partial;
        fixture::offer(partial, observation(0), now);
        fixture::offer(partial, observation(0), now + std::chrono::seconds(1));
        check(partial.samples().size() == 1, "duplicate sample rejected");
        auto wrong = observation(5);
        fixture::offer(partial, wrong, now + std::chrono::seconds(2));
        check(partial.samples().size() == 1 && partial.stage() == 0,
              "wrong direction does not advance stage");
        auto low = observation(1);
        low.quality.usable = false;
        partial.consume({low}, now + std::chrono::milliseconds(2200));
        check(partial.samples().size() == 1, "poor quality does not count");
        QTemporaryDir dir;
        auto path = dir.filePath("workflow.db");
        DatabaseManager db(path);
        auto id = db.addUser("participant", c.samples(), "model");
        RuntimeState runtime(s);
        runtime.reload(db, "model");
        auto old = runtime.gallery();
        Event e;
        e.session = "session";
        e.trackId = 1;
        e.userId = id;
        e.status = Status::Unknown;
        e.firstSeen = e.lastSeen = utcNow();
        e.alert = true;
        db.saveEvent(e);
        db.review(e.id, "test");
        db.deleteUser(id);
        runtime.reload(db, "model");
        check(db.users().empty(), "user and embeddings deleted");
        check(runtime.gallery().users->empty() && old.users->size() == 1 &&
                  runtime.gallery().revision > old.revision,
              "deleted gallery immediately published without changing old snapshot");
        check(db.events().size() == 1 && db.events()[0].userId == 0,
              "historical event retained with null user");
        db.saveEvent(e);
        check(db.events()[0].userId == 0, "stale in-flight user ID cannot break event FK");
        auto first = e;
        db.deleteEvents({e.id});
        check(db.events().empty(), "individual event deletion");
        db.saveEvent(e);
        check(db.events().empty() && e.id == first.id, "deleted active event not reinserted or reset");
        Event next = first;
        next.id = 0;
        next.trackId = 2;
        next.userId = 0;
        db.saveEvent(next);
        check(next.id == first.id, "fixture exercises SQLite rowid reuse");
        e.lastSeen = "STALE";
        e.alertAt = "STALE";
        db.saveEvent(e);
        check(db.events()[0].trackId == 2 && db.events()[0].lastSeen != "STALE" &&
                  db.events()[0].alertAt != "STALE",
              "stale deleted writer cannot corrupt reused rowid");
        Event third = next;
        third.id = 0;
        third.trackId = 3;
        db.saveEvent(third);
        Event fourth = next;
        fourth.id = 0;
        fourth.trackId = 4;
        db.saveEvent(fourth);
        db.deleteEvents({next.id, third.id});
        check(db.events().size() == 1 && db.events()[0].id == fourth.id,
              "batch selection deletes exactly selected IDs");
        id = db.addUser("kept", c.samples(), "model");
        sqlite3 *raw = nullptr;
        sqlite3_open(path.toUtf8().constData(), &raw);
        auto sql = [&](const char *q) {
            char *error = nullptr;
            int rc = sqlite3_exec(raw, q, nullptr, nullptr, &error);
            std::string message = error ? error : "SQL";
            sqlite3_free(error);
            if (rc != SQLITE_OK)
                throw std::runtime_error(message);
        };
        sql("CREATE TRIGGER block_user BEFORE DELETE ON users BEGIN SELECT RAISE(ABORT,'failure'); END");
        check(rejects([&] { db.deleteUser(id); }) && db.users()[0].embeddings.size() == 15,
              "user deletion failure rolls back all embeddings");
        sql("DROP TRIGGER block_user");
        Event fifth = fourth;
        fifth.id = 0;
        fifth.trackId = 5;
        db.saveEvent(fifth);
        sql("CREATE TRIGGER block_event BEFORE DELETE ON detection_events WHEN OLD.track_id=5 BEGIN SELECT "
            "RAISE(ABORT,'failure'); END");
        check(rejects([&] { db.deleteEvents({fourth.id, fifth.id}); }) && db.events().size() == 2,
              "batch delete failure rolls back earlier row");
        check(rejects([&] { db.deleteEvents({}, true); }) && db.events().size() == 2,
              "full delete failure rolls back");
        sql("DROP TRIGGER block_event");
        db.review(fifth.id, "review");
        db.deleteEvents({}, true);
        check(db.events().empty() && db.users().size() == 1 && db.users()[0].embeddings.size() == 15,
              "full history delete preserves biometrics");
        sqlite3_stmt *q = nullptr;
        sqlite3_prepare_v2(raw, "SELECT COUNT(*) FROM review_history", -1, &q, nullptr);
        sqlite3_step(q);
        check(sqlite3_column_int(q, 0) == 0, "reviews cascade with deleted events");
        sqlite3_finalize(q);
        sqlite3_prepare_v2(raw, "PRAGMA foreign_key_check", -1, &q, nullptr);
        check(sqlite3_step(q) == SQLITE_DONE, "FK integrity");
        sqlite3_finalize(q);
        sqlite3_close(raw);
        db.saveEvent(fourth);
        db.saveEvent(fifth);
        check(db.events().empty(), "ongoing events stay deleted after clear-all");
        {
            DatabaseManager reopen(path);
            check(reopen.users().size() == 1 && reopen.events().empty(), "restart keeps deletions and users");
        }
        std::cout << checks
                  << " workflow checks passed (synthetic pose, isolated DB; not real face accuracy)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
