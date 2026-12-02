#include "Vision.h"
#include "MultiViewEnrollment.h"
#include "Tracking.h"
#include "FrameProvider.h"
#include "Database.h"
#include "enrollment_fixture.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <thread>
using namespace fs;
int checks = 0;
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
Observation sample(int serial = 0) {
    Observation o;
    o.face = fixture::face(3 * std::sin(serial * .65), 0);
    o.quality.usable = o.alignmentPassed = o.inferencePassed = true;
    o.quality.sharpness = 200; o.quality.brightness = 128;
    o.embedding.assign(512, 0); o.embedding[0] = 1; o.embedding[serial % 500 + 1] = .3f;
    normalize(o.embedding);
    o.alignedImage = cv::Mat(112, 112, CV_8UC3);
    cv::RNG(serial + 100).fill(o.alignedImage, cv::RNG::UNIFORM, 0, 255);
    return o;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        Settings s; s.thresholds.fill(.65);
        FaceQualityChecker quality;
        auto face = fixture::face(0, 0);
        cv::Mat image(480, 640, CV_8UC3);
        cv::RNG(42).fill(image, cv::RNG::UNIFORM, 60, 190);
        auto q = quality.check(image, face, s);
        check(q.usable && q.landmarksValid, "large sharp frontal fixture passes original quality thresholds");
        check(q.visibleBox == face.box && q.widthRatio == 200./640, "original coordinates not112x112");
        cv::Mat dark(480, 640, CV_8UC3, cv::Scalar::all(10));
        q = quality.check(dark, face, s);
        check(q.failures.contains("FACE_TOO_DARK") && q.failures.contains("FACE_TOO_BLURRY"), "dark plus blur retain both failures");
        check(q.brightness == 10 && q.sharpness == 0 && q.requiredSharpness == 65, "measured values and actual sharpness threshold");
        cv::Mat bright(480, 640, CV_8UC3, cv::Scalar::all(250));
        check(quality.check(bright, face, s).failures.contains("FACE_TOO_BRIGHT"), "overexposure diagnosed separately");
        auto small = face;
        small.box.width = 95;
        check(quality.check(image, small, s).failures.contains("FACE_WIDTH_TOO_SMALL"), "95pixel side rejected");
        small.box.width = 96;
        check(!quality.check(image, small, s).failures.contains("FACE_WIDTH_TOO_SMALL"), "96pixel width boundary accepted independent of other gates");
        check(quality.check(image, small, s).requiredSharpness == 97.5, "small face recheck sharpness multiplier visible");
        auto invalid = face; invalid.landmarks[0].x = NAN;
        q = quality.check(image, invalid, s);
        check(!q.usable && q.code == ReasonCode::AlignmentFailed && !q.landmarksValid, "NaN landmarks rejected before casts and PnP");
        check(!q.pose.yaw && !q.pose.roll, "invalid landmarks never produce angles");
        auto clipped = face; clipped.box = {-10, 100, 200, 220};
        q = quality.check(image, clipped, s);
        check(q.clipped && q.visibleBox.width == 190 && q.failures.contains("FACE_CLIPPED"), "visible clip measured separately");
        check(!quality.check({}, face, s).usable, "empty input safe");
        check(std::isnan(quality.check({}, face, s).brightness), "unmeasured brightness not zero");
        auto rotated = face;
        rotated.landmarks[1] = rotated.landmarks[0] + cv::Point2f(25, 55);
        q = quality.check(image, rotated, s);
        check(q.failures.contains("ROLL_OUT_OF_RANGE"), "roll limit has its own failure");
        auto roi = RegistrationRegion::bounds({640,480});
        check(roi == cv::Rect(115,48,409,384), "normalized registration ROI uses original dimensions");
        auto outside = face; outside.box = {0,0,80,80};
        auto outside2 = outside; outside2.box.x = 550;
        check(RegistrationRegion::select({face}, {640,480}) == 0, "inside one selected");
        check(RegistrationRegion::select({outside,face}, {640,480}) == 1, "outside one does not affect target");
        check(RegistrationRegion::select({outside,face,outside2}, {640,480}) == 1, "outside two ignored");
        check(RegistrationRegion::select({face,face}, {640,480}) == -2, "two inside ambiguous");
        check(RegistrationRegion::select({outside,outside2}, {640,480}) == -1, "outside only waits");
        auto edge = face; edge.box = {100,100,50,100};
        check(RegistrationRegion::select({edge}, {640,480}) == -1, "center alone insufficient overlap");
        auto large = face; large.box = {440,260,400,440};
        check(RegistrationRegion::select({large}, {1280,960}) == 0, "resolution scales ROI consistently");
        auto start = Clock::now();
        auto at = [&](double seconds) { return start + std::chrono::milliseconds(int(seconds*1000)); };
        MultiViewCollector collector;
        auto target = sample(), other = sample(1); other.face = outside;
        collector.consume({target,other}, at(0), {640,480}, s);
        collector.consume({target,other}, at(.2), {640,480}, s);
        collector.consume({target,other}, at(.4), {640,480}, s);
        check(collector.samples().size() == 1, "outside face never contributes features");
        auto text = collector.consume({target,target}, at(.6), {640,480}, s);
        check(!collector.failed() && collector.samples().size() == 1 && text.contains("일시 정지"), "multiple inside pause preserves partial data");
        for (int i=0;i<3;++i) collector.consume({sample(2)}, at(.8+i*.2), {640,480}, s);
        check(!collector.failed() && collector.samples().size() == 2, "same identity reacquires valid evidence after pause");
        auto replacement = sample(3); replacement.embedding.assign(512,0); replacement.embedding[400]=1;
        collector.consume({replacement}, at(1.4), {640,480}, s);
        check(collector.failed() && collector.samples().empty(), "replacement discards session, never mixes identities");
        MultiViewCollector missing;
        missing.consume({target}, at(0), {640,480}, s);
        missing.consume({other}, at(1), {640,480}, s);
        check(!missing.failed(), "short ROI absence pauses");
        missing.consume({target}, at(3.2), {640,480}, s);
        check(missing.failed(), "long absence requires restart even if a face returns");
        auto badSettings = Settings::fromJson({{"thresholds",QJsonArray{-2.,.65,2.}}, {"minBrightness", "invalid"}});
        check(std::isnan(badSettings.thresholds[0]) && std::isnan(badSettings.thresholds[2]), "out of range stored thresholds cannot authenticate");
        check(badSettings.minBrightness==45, "invalid JSON type does not turn threshold into0");
        FaceTracker tracker("quality-regression");
        auto valid = sample(); valid.similarity=.8; valid.userId=valid.top1UserId=7;
        valid.status=Status::Registered; valid.code=ReasonCode::Registered; valid.name="synthetic";
        std::vector<Observation> os;
        auto step=[&](Observation o,double sec) {os={o};return tracker.update(os,at(sec),s,utcNow()).front();};
        step(valid,0);step(valid,1);step(valid,2);
        check(os[0].status==Status::Registered, "one FPS LIVE can acquire identity");
        auto poor=valid;poor.quality.usable=false;poor.status=Status::Uncertain;poor.code=ReasonCode::LowQuality;
        poor.embedding.clear();poor.inferencePassed=false;poor.similarity=NAN;
        step(poor,2.5);
        check(os[0].trackingState==TrackState::Rechecking && os[0].rawCode==ReasonCode::LowQuality, "recheck preserves raw failure");
        step(poor,3.5);
        auto retention=valid;retention.similarity=.6;retention.status=Status::Unknown;retention.userId=0;retention.code=ReasonCode::Unknown;
        step(retention,4.1);
        check(os[0].status!=Status::Registered, "expired grace cannot revive via lower retention threshold");
        for(int i=0;i<24;++i) step(poor,4.3+i*.25);
        check(os[0].trackingState==TrackState::Unrecognizable && os[0].status==Status::Uncertain, "five seconds poor quality is unrecognizable not unknown");
        auto track=step(valid,10.4);
        check(os[0].status!=Status::Registered, "recovery needs initial voting again");
        step(valid,10.8);step(valid,11.2);
        check(os[0].status==Status::Registered, "good frames recover through initial threshold and votes");
        check(!AlertManager::shouldAlert(*track,at(11.2),s), "registered recovery does not alert");
        QTemporaryDir temporary;
        auto dbPath = temporary.filePath("rollback.db");
        DatabaseManager db(dbPath);
        Embedding stored(512,0); stored[0]=1;
        db.addUser("rollback fixture", std::vector<Embedding>(15,stored), "fixture");
        Event event; event.session="rollback"; event.trackId=1;
        event.firstSeen=event.lastSeen=utcNow(); db.saveEvent(event);
        sqlite3 *connection=nullptr;
        check(sqlite3_open(dbPath.toUtf8().constData(),&connection)==SQLITE_OK, "open failure injection connection");
        check(sqlite3_exec(connection,"CREATE TRIGGER reject_purge BEFORE DELETE ON users BEGIN SELECT RAISE(ABORT,'injected failure'); END;",nullptr,nullptr,nullptr)==SQLITE_OK, "inject purge failure");
        bool rejected=false;
        try {db.purge();} catch(const std::exception &) {rejected=true;}
        check(rejected && db.events().size()==1 && db.users()[0].embeddings.size()==15, "purge failure rolls back all earlier deletes");
        check(sqlite3_exec(connection,"DROP TRIGGER reject_purge",nullptr,nullptr,nullptr)==SQLITE_OK, "purge rollback releases writer transaction");
        sqlite3_close(connection);
        db.purge();
        check(db.users().empty() && db.events().empty(), "successful explicit purge remains supported on temporary database");
        std::cout<<"Passed "<<checks<<" quality/ROI/state checks (synthetic, not participant accuracy).\n";
        return 0;
    } catch(const std::exception &e) { std::cerr<<"FAILED after "<<checks<<": "<<e.what()<<"\n"; return 1; }
}
