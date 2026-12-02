#include "Tracking.h"
#include "Database.h"
#include "Vision.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
using namespace fs;
static int checks = 0;
void check(bool x, const char *why) {
    ++checks;
    if (!x)
        throw std::runtime_error(why);
}
Embedding unit(int i = 0) {
    Embedding e(512, 0);
    e[i] = 1;
    return e;
}
Observation face(double score = .85, qint64 user = 1, int x = 10) {
    Observation o;
    o.face.box = {x, 10, 140, 160};
    o.quality.usable = true;
    o.alignmentPassed = o.inferencePassed = true;
    o.embedding = unit();
    o.similarity = score;
    o.top1UserId = user;
    o.userId = score >= .65 ? user : 0;
    o.status = score >= .65 ? Status::Registered : Status::Unknown;
    o.code = o.userId ? ReasonCode::Registered : ReasonCode::Unknown;
    o.name = "fixture";
    return o;
}
struct Harness {
    Settings s;
    FaceTracker tracker{"synthetic"};
    Clock::time_point start = Clock::now();
    std::vector<Observation> os;
    std::vector<Track *> tracks;
    int tick = 0;
    Harness() {
        s.thresholds = {.6, .65, .75};
    }
    Track &step(Observation o) {
        os = {o};
        tracks = tracker.update(os, start + std::chrono::milliseconds(250 * tick++), s, utcNow());
        return *tracks[0];
    }
    void registered() {
        for (int i = 0; i < 5; i++)
            step(face());
    }
};
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc == 2) {
        try {
            DatabaseManager db(QString::fromLocal8Bit(argv[1]));
            auto users = db.users();
            size_t n = 0;
            for (auto &u : users)
                n += u.embeddings.size();
            std::cout << "users=" << users.size() << " embeddings=" << n << " events=" << db.events().size()
                      << "\n";
            return 0;
        } catch (const std::exception &e) {
            std::cerr << e.what();
            return 1;
        }
    }
    try {
        Settings s;
        s.applyPreset(1);
        check(s.threshold() == .65 && std::abs(s.retentionThreshold() - .58) < 1e-9,
              "balanced experimental preset");
        s.applyPreset(0);
        check(s.threshold() == .60, "convenience preset");
        s.applyPreset(2);
        check(s.threshold() == .75 && s.recheckSeconds == 1.5, "strict preset");
        s.calibrationHash = "fixture";
        s.thresholds = {.3, .4, .5};
        s.applyPreset(1);
        check(s.threshold() == .4, "calibrated candidate priority");
        s.retentionMargin = -1;
        check(s.retentionThreshold() <= s.threshold(), "invalid retention cannot exceed entry");
        s = Settings{};
        check(!std::isfinite(s.retentionThreshold()), "unset never grants retained identity");
        Harness h;
        h.step(face());
        check(h.os[0].status == Status::Uncertain, "single frame not authenticated");
        h.registered();
        check(h.os[0].status == Status::Registered, "time and valid votes acquire identity");
        int track = h.os[0].trackId;
        h.step(face(.60));
        check(h.os[0].status == Status::Registered && h.os[0].userId == 1,
              "hysteresis retains same user below entry");
        h.step(face(.45));
        check(h.os[0].trackingState == TrackState::Rechecking && h.os[0].status == Status::Uncertain,
              "rotation enters recheck not unknown");
        check(h.os[0].userId == 0 && h.os[0].reason.contains("인증 아님"),
              "previous name not authentication");
        h.step(face());
        check(h.os[0].status == Status::Registered && h.os[0].trackId == track,
              "front recovery same identity and track");
        auto poor = face();
        poor.status = Status::Uncertain;
        poor.quality.usable = false;
        poor.embedding.clear();
        poor.code = ReasonCode::LowQuality;
        for (int i = 0; i < 30; i++)
            h.step(poor);
        check(h.os[0].status == Status::Uncertain && h.tracks[0]->confirmedUser == 0,
              "poor quality expires identity without unknown");
        check(!AlertManager::shouldAlert(*h.tracks[0], Clock::now(), h.s), "poor quality never alarms");
        for (int i = 0; i < 9; i++)
            h.step(face(.3));
        check(h.os[0].status == Status::Unknown, "sustained valid mismatch confirms unknown");
        check(AlertManager::shouldAlert(*h.tracks[0], Clock::now(), h.s), "confirmed unknown alerts");
        check(!AlertManager::shouldAlert(*h.tracks[0], Clock::now() + std::chrono::seconds(60), h.s),
              "continuous event never re-alerts");
        Harness switched;
        switched.registered();
        switched.step(face(.61, 2));
        check(switched.os[0].status != Status::Registered,
              "retention cannot transfer to different best user");
        Harness mixed;
        for (int i = 0; i < 20; i++)
            mixed.step(i % 2 ? poor : face(.2));
        check(mixed.os[0].status != Status::Unknown, "invalid frames break unknown evidence");
        Harness votes;
        votes.step(face());
        votes.step(face());
        votes.step(face(.3));
        votes.step(face());
        check(votes.os[0].status == Status::Registered, "three of recent five and elapsed acquisition");
        QTemporaryDir dir;
        DatabaseManager db(dir.filePath("events.db"));
        auto uid = db.addUser("synthetic", std::vector<Embedding>(15, unit()), "model");
        Harness events;
        events.registered();
        auto &t = *events.tracks[0];
        auto o = events.os[0];
        o.userId = uid;
        EventManager::update(t, o, "2026-11-08T00:00:01.000Z", {});
        db.saveEvent(t.event);
        auto id = t.event.id;
        auto first = t.event.firstSeen;
        for (int i = 0; i < 4000; i++) {
            o.status = i % 3 == 0 ? Status::Unknown : i % 3 == 1 ? Status::Uncertain : Status::Registered;
            EventManager::update(t, o, "2026-11-08T00:00:05.000Z", {});
            db.saveEvent(t.event);
        }
        check(t.event.id == id && db.events().size() == 1, "4000 state transitions one event row");
        check(db.events()[0].firstSeen == first, "first seen immutable across state changes");
        o.status = Status::Unknown;
        EventManager::update(t, o, utcNow(), {});
        t.event.alert = true;
        db.saveEvent(t.event);
        Event duplicate = t.event;
        duplicate.id = 0;
        db.saveEvent(duplicate);
        check(duplicate.id == id && db.events().size() == 1, "database active session track uniqueness");
        db.review(id, "review");
        o.status = Status::Uncertain;
        EventManager::update(t, o, utcNow(), {});
        db.saveEvent(t.event);
        check(db.events()[0].review == "reviewed" && db.events()[0].alert,
              "review and alert survive uncertainty");
        t.event.closedAt = utcNow();
        db.saveEvent(t.event);
        check(!db.events()[0].closedAt.isEmpty(), "event closure stored");
        Event separate = t.event;
        separate.id = 0;
        separate.closedAt.clear();
        separate.session = "other-session";
        db.saveEvent(separate);
        check(db.events().size() == 2, "new session track IDs isolated");
        Settings persisted;
        persisted.applyPreset(1);
        persisted.customPreset = true;
        persisted.retentionMargin = .1;
        persisted.recheckSeconds = 2.5;
        db.saveSettings(persisted);
        {
            DatabaseManager reopened(dir.filePath("events.db"));
            auto r = reopened.settings();
            check(r.customPreset && r.threshold() == .65 && r.recheckSeconds == 2.5 &&
                      r.retentionMargin == .1,
                  "policy persists across reopen");
            check(reopened.users().size() == 1 && reopened.users()[0].embeddings.size() == 15,
                  "event changes preserve gallery");
        }
        Harness two;
        two.os = {face(.3, 1, 0), face(.3, 1, 400)};
        auto ts = two.tracker.update(two.os, two.start, two.s, utcNow());
        check(ts.size() == 2 && ts[0]->id != ts[1]->id, "two simultaneous unknown tracks independent");
        Harness crossing;
        crossing.registered();
        auto old = crossing.os[0].trackId;
        crossing.os = {face(.3), face(.3)};
        crossing.tracks = crossing.tracker.update(
            crossing.os, crossing.start + std::chrono::milliseconds(1400), crossing.s, utcNow());
        check(crossing.os[0].trackId != old && crossing.os[1].trackId != old &&
                  crossing.os[0].status != Status::Registered,
              "ambiguous crossing revokes old identity");
        Harness reset;
        reset.registered();
        auto stableId = reset.os[0].trackId;
        reset.tracker.resetDecisions();
        reset.step(face());
        check(reset.os[0].trackId == stableId && reset.os[0].status == Status::Uncertain,
              "policy/gallery change reacquires without changing track");
        Harness expired;
        expired.registered();
        EventManager::update(*expired.tracks[0], expired.os[0], utcNow(), {});
        expired.tracks[0]->event.id = 777;
        expired.os.clear();
        expired.tracker.update(expired.os, expired.start + std::chrono::seconds(5), expired.s, utcNow());
        auto closed = expired.tracker.takeClosed();
        check(closed.size() == 1 && closed[0].id == 777 && !closed[0].closedAt.isEmpty(),
              "lost track closes event once");
        check(expired.tracker.takeClosed().empty(), "closed event drain no duplicates");
        expired.os = {face(.3)};
        auto returned =
            expired.tracker.update(expired.os, expired.start + std::chrono::seconds(6), expired.s, utcNow());
        check(returned[0]->event.id == 777 && expired.os[0].status == Status::Uncertain &&
                  returned[0]->confirmedUser == 0,
              "strong reappearance reuses event only not identity");
        Harness reject;
        reject.registered();
        EventManager::update(*reject.tracks[0], reject.os[0], utcNow(), {});
        reject.tracks[0]->event.id = 888;
        auto alien = face(.3);
        alien.embedding = unit(1);
        reject.os = {alien};
        auto different =
            reject.tracker.update(reject.os, reject.start + std::chrono::seconds(5), reject.s, utcNow());
        check(different[0]->event.id == 0, "time proximity alone cannot merge events");
        Harness fast;
        for (int i = 0; i < 10; i++) {
            fast.os = {face()};
            fast.tracker.update(fast.os, fast.start + std::chrono::milliseconds(150 * i), fast.s, utcNow());
        }
        check(fast.os[0].status == Status::Registered, "default 150ms cadence can reach registration");

        std::cout << "PASS " << checks << " stability checks (synthetic; not accuracy)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
