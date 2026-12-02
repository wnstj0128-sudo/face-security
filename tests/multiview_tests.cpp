#include "MultiViewEnrollment.h"
#include "Database.h"
#include "Vision.h"
#include "enrollment_fixture.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <iostream>
#include <cmath>
using namespace fs;
int checks = 0;
void check(bool value, const char *name) {
    ++checks;
    if (!value)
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
Observation observation(double yaw, double pitch, int serial) {
    Observation o;
    o.face = fixture::face(yaw, pitch);
    o.quality.usable = true;
    o.quality.sharpness = 200;
    o.quality.brightness = 128;
    o.alignmentPassed = o.inferencePassed = true;
    o.embedding.assign(512, 0);
    o.embedding[0] = 1;
    o.embedding[1 + serial % 510] = .3f;
    normalize(o.embedding);
    o.alignedImage = cv::Mat(112, 112, CV_8UC3);
    cv::RNG rng(100 + serial);
    rng.fill(o.alignedImage, cv::RNG::UNIFORM, 0, 255);
    return o;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        if (app.arguments().size() == 3 && app.arguments()[1] == "--audit") {
            DatabaseManager db(app.arguments()[2]);
            auto users = db.users();
            int embeddings = 0, metadata = 0;
            for (auto &u : users) {
                embeddings += int(u.embeddings.size());
                for (auto &v : u.views)
                    if (!v.category.isEmpty())
                        ++metadata;
            }
            std::cout << "users=" << users.size() << " embeddings=" << embeddings << " metadata=" << metadata
                      << " events=" << db.events().size() << std::endl;
            return 0;
        }
        Settings s;
        s.thresholds = {.6, .65, .75};
        auto start = Clock::now();
        int tick = 0, serial = 0;
        auto at = [&](double seconds) { return start + std::chrono::milliseconds(int(seconds * 1000)); };
        // A one-FPS camera must not reset direction stability on every valid observation.
        MultiViewCollector slow;
        for (int i = 0; i < 15 && slow.phase() == 0; ++i)
            slow.consume({observation(3 * std::sin(i * .65), 0, i)}, at(i), {640, 480}, s);
        check(slow.phase() == 1 && slow.samples().size() == 4,
              "one FPS valid frontal observations advance instead of perpetual stabilizing");
        MultiViewCollector gaps;
        for (int i = 0; i < 10; ++i)
            gaps.consume({observation(3 * std::sin(i), 0, i)}, at(i * 1.6), {640, 480}, s);
        check(gaps.samples().empty(), "gaps above1.5s still reset valid direction evidence");
        for (auto pair : std::vector<std::pair<double, int>>{{0, 0}, {15, 1}, {-15, 2}, {30, 3}, {-30, 4}}) {
            auto p = EnrollmentDirection::estimate(fixture::face(pair.first, 0), {640, 480}, s);
            check(MultiViewCollector::bucket(p) == pair.second, "yaw bucket and anatomical direction");
            auto mirrored =
                EnrollmentDirection::estimate(fixture::face(pair.first, 0, true), {640, 480}, s, true);
            check(MultiViewCollector::bucket(mirrored) == pair.second, "mirrored input direction");
        }
        for (auto pair : std::vector<std::pair<double, int>>{{-15, 5}, {15, 6}})
            check(MultiViewCollector::bucket(EnrollmentDirection::estimate(fixture::face(0, pair.first),
                                                                           {640, 480}, s)) == pair.second,
                  "pitch bucket");
        EnrollmentPose bad;
        bad.reliable = false;
        check(MultiViewCollector::bucket(bad) == -1, "unreliable pose excluded");
        MultiViewCollector c;
        std::array<bool, 9> checkedReturn{};
        std::array<bool, 9> checkedGuidance{};
        while (!c.complete() && tick < 1500) {
            int phase = c.phase();
            if ((phase == 2 || phase == 5) && !checkedGuidance[phase]) {
                checkedGuidance[phase] = true;
                const double sign = phase == 2 ? 1 : -1;
                auto message = [&](double yaw, double pitch) {
                    auto copy = c;
                    return copy.consume({observation(sign * yaw, pitch, serial++)}, at(tick * .2),
                                        {640, 480}, s);
                };
                check(message(18, 0).contains("조금 더"), "underturn requests slightly more rotation");
                check(message(40, 0).contains("너무 많이"), "overshoot requests return not more rotation");
                check(message(-30, 0).contains("반대 방향"), "opposite rotation reports anatomical side");
                check(message(30, 16).contains("턱을 조금 들어"), "pitch mismatch corrects pitch not yaw");
                check(message(30, -16).contains("턱을 조금 내려"), "raised chin corrects pitch not yaw");
                check(message(30, 0).contains("방향이 맞습니다"), "valid turn stops asking for more");
                check(!message(30, 0).contains("조금 더"), "valid medium rotation has no stale turn prompt");
                auto waiting = c;
                waiting.consume({observation(sign * 30, 0, serial++)}, at(tick * .2), {640, 480}, s);
                check(waiting.coverage()["direction_diagnostic"].toString().contains("Yaw"),
                      "current reliable direction is visible for troubleshooting");
                auto unreliable = observation(sign * 30, 0, serial++);
                unreliable.face.landmarks[0] = {-1, -1};
                waiting.consume({unreliable}, at(tick * .2 + .2), {640, 480}, s);
                check(waiting.coverage()["direction_diagnostic"].toString().contains("추정 불가") &&
                          waiting.coverage()["stable_observations"].toInt() == 0,
                      "unreliable direction clears stale angles and stability");
                check(waiting.samples().size() == c.samples().size(),
                      "invalid direction never adds sample despite corrected guidance");
            }
            if ((phase == 3 || phase == 6) && !checkedReturn[phase]) {
                checkedReturn[phase] = true;
                auto count = c.samples().size();
                c.consume({observation(phase == 3 ? -15 : 0, phase == 6 ? -15 : 0, serial++)}, at(tick * .2),
                          {640, 480}, s);
                check(c.phase() == phase && c.samples().size() == count,
                      "return front required before next sweep");
                ++tick;
            }
            double vary = std::sin(tick * .65), yaw = 0, pitch = 0;
            if (phase == 0 || phase == 3 || phase == 6)
                yaw = 3 * vary;
            if (phase == 1)
                yaw = 16 + 4 * vary;
            if (phase == 2)
                yaw = 30 + 4 * vary;
            if (phase == 4)
                yaw = -16 - 4 * vary;
            if (phase == 5)
                yaw = -30 - 4 * vary;
            if (phase == 7)
                pitch = -15 - 3 * vary;
            if (phase == 8)
                pitch = 15 + 3 * vary;
            c.consume({observation(yaw, pitch, serial++)}, at(tick * .2), {640, 480}, s);
            ++tick;
        }
        check(c.complete() && !c.failed() && c.samples().size() == 22,
              "continuous sequence completes exactly22");
        MultiViewCollector slowSession;
        for (int i = 0; i < 290 && !slowSession.complete() && !slowSession.failed(); ++i) {
            const auto phase = slowSession.phase();
            const double vary = std::sin(i * .65);
            double yaw = 3 * vary, pitch = 0;
            if (phase == 1) yaw = 16 + 4 * vary;
            if (phase == 2) yaw = 30 + 4 * vary;
            if (phase == 4) yaw = -16 - 4 * vary;
            if (phase == 5) yaw = -30 - 4 * vary;
            if (phase == 7) { yaw = 0; pitch = -15 - 3 * vary; }
            if (phase == 8) { yaw = 0; pitch = 15 + 3 * vary; }
            slowSession.consume({observation(yaw, pitch, i)}, at(i), {640, 480}, s);
        }
        check(slowSession.complete() && slowSession.samples().size() == 22,
              "one FPS sequence completes both medium turns and all22samples");
        std::array<int, 7> counts{};
        for (auto &sample : c.samples()) {
            check(sample.embedding.size() == 512 && !sample.view.session.isEmpty(), "valid vector metadata");
            for (int i = 0; i < 7; ++i)
                if (sample.view.category == MultiViewCollector::category(i))
                    ++counts[i];
        }
        check(counts == MultiViewCollector::targets, "all seven bins exact targets");
        auto old = c.samples();
        c.consume({}, at(400), {640, 480}, s);
        check(c.samples().size() == 22, "complete freezes samples");
        MultiViewCollector wrong;
        for (int i = 0; i < 20; ++i)
            wrong.consume({observation(-15, 0, i)}, at(i * .2), {640, 480}, s);
        check(wrong.samples().empty() && wrong.phase() == 0, "wrong direction cannot fill front");
        MultiViewCollector quality;
        auto low = observation(0, 0, 1);
        low.quality.usable = false;
        quality.consume({low}, at(0), {640, 480}, s);
        check(quality.samples().empty(), "low quality excluded");
        low.quality.usable = true;
        low.alignmentPassed = false;
        quality.consume({low}, at(.2), {640, 480}, s);
        check(quality.samples().empty(), "alignment failure excluded");
        MultiViewCollector duplicate;
        auto fixed = observation(0, 0, 1);
        for (int i = 0; i < 35; ++i)
            duplicate.consume({fixed}, at(i * .2), {640, 480}, s);
        check(duplicate.samples().size() == 1, "same image/vector never fills bin");
        MultiViewCollector flat;
        for (int i = 0; i < 35; ++i)
            flat.consume({observation(0, 0, i)}, at(i * .2), {640, 480}, s);
        check(flat.phase() == 0, "new images without angle coverage do not advance");
        MultiViewCollector multi;
        multi.consume({fixed}, at(0), {640, 480}, s);
        multi.consume({fixed, fixed}, at(.2), {640, 480}, s);
        check(!multi.failed() && multi.samples().empty(), "multiple faces inside ROI pause collection");
        MultiViewCollector missing;
        missing.consume({fixed}, at(0), {640, 480}, s);
        missing.consume({}, at(4), {640, 480}, s);
        check(missing.failed(), "tracking loss ends session");
        MultiViewCollector switched;
        switched.consume({fixed}, at(0), {640, 480}, s);
        auto other = fixed;
        other.embedding.assign(512, 0);
        other.embedding[400] = 1;
        switched.consume({other}, at(.2), {640, 480}, s);
        check(switched.failed(), "different identity cannot continue");
        MultiViewCollector timeout;
        timeout.consume({}, at(0), {640, 480}, s);
        timeout.consume({}, at(46), {640, 480}, s);
        check(timeout.failed(), "bounded phase timeout");
        MultiViewCollector jump;
        jump.consume({fixed}, at(0), {640, 480}, s);
        other = fixed;
        other.face.box.x += 300;
        jump.consume({other}, at(.2), {640, 480}, s);
        check(!jump.failed() && jump.samples().empty(), "outside ROI jump pauses without accepting samples");
        MultiViewCollector insideJump;
        other = fixed;
        other.face.box = {120,100,120,160};
        insideJump.consume({other}, at(0), {640,480}, s);
        other.face.box.x += 200;
        insideJump.consume({other}, at(.2), {640,480}, s);
        check(insideJump.failed(), "discontinuous position inside ROI rejected");
        QTemporaryDir temp;
        auto path = temp.filePath("legacy.db");
        qint64 legacyId = 0;
        {
            DatabaseManager db(path);
            legacyId = db.addUser("legacy", std::vector<Embedding>(15, fixed.embedding), "model");
            db.saveSettings(s);
            Event e;
            e.session = "old";
            e.trackId = 7;
            e.firstSeen = e.lastSeen = utcNow();
            e.status = Status::Unknown;
            db.saveEvent(e);
        }
        sqlite3 *raw = nullptr;
        sqlite3_open(path.toUtf8().constData(), &raw);
        sqlite3_exec(raw, "DROP TABLE embedding_views; PRAGMA user_version=3;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
        DatabaseManager db(path);
        check(!QDir(temp.path()).entryList({"*.before-multiview-v4-*.bak"}, QDir::Files).empty(),
              "migration creates online backup");
        auto gallery = db.users("model");
        check(gallery.size() == 1 && gallery[0].embeddings.size() == 15 &&
                  gallery[0].views[0].category.isEmpty(),
              "legacy has no invented pose metadata");
        check(db.events().size() == 1 && db.settings().threshold() == .65,
              "migration preserves events/settings");
        auto hashBefore = galleryHash(gallery);
        auto id = db.addMultiViewUser("views", c.samples(), "model");
        gallery = db.users("model");
        check(gallery.size() == 2 && gallery[1].embeddings.size() == 22, "new user22 stored");
        check(gallery[1].views[0].session == c.session() && gallery[1].views[0].category == "FRONTAL",
              "metadata roundtrip");
        check(cosine(gallery[1].embeddings[0], c.samples()[0].embedding) > .999999, "embedding roundtrip");
        check(rejects([&] { db.addMultiViewUser("duplicate", c.samples(), "model"); }),
              "duplicate session blocked");
        auto extra = c.samples();
        for (auto &sample : extra)
            sample.view.session = "append-session";
        db.addMultiViewUser("legacy", extra, "model", legacyId);
        gallery = db.users("model");
        check(gallery[0].embeddings.size() == 37 && gallery[0].views[0].category.isEmpty(),
              "explicit append preserves15legacy");
        check(galleryHash(gallery) != hashBefore, "new views invalidate gallery calibration");
        auto corrupt = extra;
        corrupt[0].view.category = "DOWN";
        check(rejects([&] { db.addMultiViewUser("bad", corrupt, "model"); }), "invalid coverage rejected");
        corrupt = extra;
        corrupt.pop_back();
        check(rejects([&] { db.addMultiViewUser("bad", corrupt, "model"); }),
              "partial session not persisted");
        corrupt = extra;
        corrupt[0].embedding[0] = NAN;
        check(rejects([&] { db.addMultiViewUser("bad", corrupt, "model"); }), "nonfinite vector rejected");
        check(db.users().size() == 2, "failed validation creates no user");
        sqlite3_open(path.toUtf8().constData(), &raw);
        sqlite3_exec(raw,
                     "CREATE TRIGGER fail_view BEFORE INSERT ON embedding_views BEGIN SELECT "
                     "RAISE(ABORT,'injected'); END;",
                     nullptr, nullptr, nullptr);
        for (auto &sample : extra)
            sample.view.session = "rollback";
        check(rejects([&] { db.addMultiViewUser("rollback", extra, "model"); }), "injected write failure");
        check(db.users().size() == 2 && db.users()[0].embeddings.size() == 37,
              "transaction rolls back features/user");
        sqlite3_exec(raw, "DROP TRIGGER fail_view;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
        Settings fusion = s;
        fusion.multiViewMatching = true;
        check(!std::isfinite(fusion.threshold()), "new scoring threshold independent and unset");
        fusion.applyPreset(1);
        check(!std::isfinite(fusion.threshold()) && fusion.thresholds == s.thresholds,
              "presets do not invent fusion thresholds");
        fusion.multiViewThresholds = {.45, .55, .7};
        db.saveSettings(fusion);
        auto reloaded = db.settings();
        check(reloaded.multiViewMatching && reloaded.threshold() == .55 &&
                  reloaded.thresholds == s.thresholds,
              "both threshold banks survive restart");
        check(s.protocolKey() != fusion.protocolKey(), "scoring switch invalidates calibration protocol");
        auto changed = fusion;
        changed.multiViewThresholds[1] = .56;
        check(changed.protocolKey() == fusion.protocolKey(), "threshold is not scoring protocol");
        auto probe = observation(0, 0, 310);
        RecognitionPolicy::compare(probe, gallery, s);
        check(probe.top1UserId > 0 && std::isfinite(probe.similarity),
              "legacy comparison accepts new22 gallery");
        fusion.multiViewThresholds.fill(NAN);
        RecognitionPolicy::compare(probe, gallery, fusion);
        check(probe.code == ReasonCode::ThresholdUnset && probe.status == Status::Uncertain &&
                  std::isfinite(probe.similarity),
              "fusion scores without authentication when unset");
        other.embedding.assign(512, 0);
        other.embedding[400] = 1;
        User aggregate{55, "aggregate", {fixed.embedding, other.embedding, other.embedding}};
        probe = fixed;
        double mixed = multiViewScore(probe, aggregate);
        check(mixed < .9, "multiple samples integrated instead of single max");
        User nearUser{56, "views", {fixed.embedding, other.embedding, other.embedding, other.embedding}};
        nearUser.views = {{"FRONTAL", "x", 0, 0, 0, 1, 1},
                          {"FRONTAL", "x", 0, 0, 0, 1, 1},
                          {"RIGHT_MILD", "x", 15, 0, 0, 1, 1},
                          {"RIGHT_MILD", "x", 15, 0, 0, 1, 1}};
        probe.view = {"FRONTAL", "", 0, 0, 0, 1, 1};
        check(std::isfinite(multiViewScore(probe, nearUser)), "near angle still includes other groups");
        probe = observation(0, 0, 42);
        User exact{99, "winner", {probe.embedding, probe.embedding, probe.embedding}};
        fusion.multiViewThresholds.fill(.8);
        RecognitionPolicy::compare(probe, {aggregate, exact}, fusion);
        check(probe.top1UserId == 99 && probe.status == Status::Registered,
              "all users searched and exact aggregate wins");
        db.deleteUser(id);
        check(db.users().size() == 1 && db.users()[0].embeddings.size() == 37,
              "delete cascade keeps unrelated legacy and append");
        {
            DatabaseManager reopened(path);
            check(reopened.users()[0].embeddings.size() == 37, "registered data survives reopen");
        }
        std::cout << "Passed " << checks << " multiview checks; synthetic inputs, not biometric accuracy."
                  << std::endl;
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAILED after " << checks << ": " << e.what() << std::endl;
        return 1;
    }
}
