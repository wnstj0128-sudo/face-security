#include "Tracking.h"
#include <algorithm>
#include <cmath>
namespace fs {
namespace {
double secs(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(a - b).count();
}
double iou(cv::Rect a, cv::Rect b) {
    double n = (a & b).area();
    return n / (double(a.area()) + b.area() - n + 1e-9);
}
} // namespace
std::vector<Track *> FaceTracker::update(std::vector<Observation> &os, Clock::time_point now,
                                         const Settings &s, const QString &wall) {
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        auto &t = it->second;
        const double absent = secs(now, t.lastSeen);
        if (absent > s.trackExpirySeconds && !t.dormant) {
            if (t.event.id) {
                t.event.closedAt = wall;
                closed_.push_back(t.event);
            }
            t.dormant = true;
            t.confirmedUser = 0;
            t.votes.clear();
            t.candidate = Status::Uncertain;
        }
        // Conservative event-only reassociation: never carry an authenticated identity through absence.
        if (t.dormant && (absent > 8. || t.continuityBroken || !t.reliableEmbedding || !t.event.id))
            it = tracks_.erase(it);
        else {
            t.observed = false;
            ++it;
        }
    }
    struct Pair {
        int track, index;
        double score;
    };
    std::vector<Pair> pairs;
    std::map<int, int> degreeT;
    std::vector<int> degreeD(os.size(), 0);
    for (auto &[id, t] : tracks_)
        if (!t.continuityBroken)
            for (int i = 0; i < int(os.size()); ++i) {
                double v = iou(t.box, os[i].face.box);
                if (v < .25)
                    continue;
                double c = cosine(t.embedding, os[i].embedding);
                if (t.dormant &&
                    (!os[i].inferencePassed || !os[i].quality.usable || v < .5 || !std::isfinite(c) ||
                     c < std::max(.8, std::isfinite(s.threshold()) ? s.threshold() : 1.)))
                    continue;
                if (std::isfinite(c) && c < .25)
                    continue;
                pairs.push_back({id, i, v});
                degreeT[id]++;
                degreeD[i]++;
            }
    // Ambiguous tracks cannot compete again on subsequent frames or inherit identity.
    for (auto &p : pairs)
        if (degreeT[p.track] > 1 || degreeD[p.index] > 1) {
            auto &t = tracks_.at(p.track);
            t.continuityBroken = true;
            t.confirmedUser = 0;
            t.votes.clear();
        }
    std::vector<int> assigned(os.size(), 0);
    // Ambiguous intersections deliberately start new tracks; never merge two identities.
    for (auto &p : pairs)
        if (degreeT[p.track] == 1 && degreeD[p.index] == 1)
            assigned[p.index] = p.track;
    std::vector<Track *> result;
    for (int i = 0; i < int(os.size()); ++i) {
        auto &o = os[i];
        int id = assigned[i];
        if (!id) {
            id = nextId_++;
            Track t;
            t.id = id;
            t.start = t.lastSeen = t.candidateSince = now;
            t.event.trackId = id;
            t.event.session = session_;
            t.event.firstSeen = wall;
            tracks_.emplace(id, std::move(t));
        }
        auto &t = tracks_.at(id);
        bool gap = secs(now, t.lastSeen) > std::max(1.5, s.intervalMs / 1000. * 2.5);
        if (t.dormant) {
            t.dormant = false;
            t.event.closedAt.clear();
            t.lastSaved = {};
        }
        t.observed = true;
        t.lastSeen = now;
        t.box = o.face.box;
        if (!o.embedding.empty()) {
            t.embedding = o.embedding;
            t.reliableEmbedding = o.inferencePassed && o.quality.usable;
        }
        o.trackId = id;
        o.rawCode = o.code;
        o.rawReason = o.reason;
        const Status raw = o.status;
        const qint64 rawUser = o.userId;
        // Only successful quality/search outcomes are evidence. Missing/poor frames never vote UNKNOWN.
        const bool valid = o.quality.usable && raw != Status::Uncertain;
        if (gap) {
            t.votes.clear();
            t.confirmedUser = 0;
            t.candidate = Status::Uncertain;
            t.poorActive = false;
        }
        const bool poor = o.code == ReasonCode::LowQuality || o.code == ReasonCode::PoseOutOfRange ||
                          o.code == ReasonCode::AlignmentFailed;
        if (poor && !t.poorActive) { t.poorActive = true; t.poorSince = now; }
        if (!poor) t.poorActive = false;
        // Expired grace cannot be revived by the lower retention threshold on a later good frame.
        if (t.confirmedUser && secs(now, t.lastRecognized) >= s.recheckSeconds) {
            t.confirmedUser = 0;
            t.votes.clear();
            t.candidate = Status::Uncertain;
        }
        while (!t.votes.empty() && secs(now, t.votes.front().at) > std::max(3., s.intervalMs / 1000. * 5.))
            t.votes.pop_front();
        bool retained = valid && t.confirmedUser && o.top1UserId == t.confirmedUser &&
                        std::isfinite(o.similarity) && o.similarity >= s.retentionThreshold() &&
                        cosine(t.identityAnchor, o.embedding) >= .5;
        if (t.confirmedUser &&
            (retained || (valid && raw == Status::Registered && rawUser == t.confirmedUser))) {
            t.lastRecognized = now;
            t.stable = Status::Registered;
            t.state = TrackState::Registered;
            o.userId = t.confirmedUser;
            o.name = t.confirmedName;
            o.code = ReasonCode::Registered;
            o.reason = "동일 추적 대상 인식 유지";
            t.votes.clear();
            t.candidate = Status::Registered;
        } else if (t.confirmedUser && secs(now, t.lastRecognized) < s.recheckSeconds) {
            t.state = TrackState::Rechecking;
            t.stable = Status::Uncertain;
            o.reason = "이전 인식 결과: " + t.confirmedName + " / 재확인 중 (인증 아님) / " + o.reason;
            o.code = ReasonCode::UnstableResult;
            o.userId = 0;
            t.votes.clear();
            t.candidate = Status::Uncertain;
        } else {
            if (t.confirmedUser) {
                t.confirmedUser = 0;
                t.votes.clear();
                t.candidate = Status::Uncertain;
            }
            if (!valid) {
                t.votes.clear();
                t.candidate = Status::Uncertain;
                t.stable = Status::Uncertain;
                t.state = t.poorActive && secs(now, t.poorSince) >= 5. ? TrackState::Unrecognizable
                                                                    : TrackState::Uncertain;
            } else {
                if (raw != t.candidate || (raw == Status::Registered && rawUser != t.candidateUser)) {
                    t.candidate = raw;
                    t.candidateUser = rawUser;
                    t.candidateSince = now;
                }
                t.votes.push_back({now, raw == Status::Registered ? rawUser : 0});
                while (t.votes.size() > 5)
                    t.votes.pop_front();
                int votes = 0;
                for (auto &v : t.votes)
                    if (v.user == (raw == Status::Registered ? rawUser : 0))
                        ++votes;
                const double required = raw == Status::Unknown ? s.unknownSeconds : (s.mode == 2 ? 1.5 : .7);
                auto evidenceStart = t.candidateSince;
                if (raw == Status::Registered)
                    for (auto &v : t.votes)
                        if (v.user == rawUser) {
                            evidenceStart = std::min(evidenceStart, v.at);
                            break;
                        }
                bool ready = votes >= 3 && secs(now, evidenceStart) >= required;
                t.stable = ready ? raw : Status::Uncertain;
                t.state = raw == Status::Unknown
                              ? (ready ? TrackState::UnknownConfirmed : TrackState::UnknownCandidate)
                              : (ready ? TrackState::Registered : TrackState::Recognizing);
                if (ready && raw == Status::Registered) {
                    t.confirmedUser = rawUser;
                    t.confirmedName = o.name;
                    t.identityAnchor = o.embedding;
                    t.lastRecognized = now;
                }
                if (!ready) {
                    o.code = ReasonCode::UnstableResult;
                    o.reason = "유효 관측 및 경과 시간 확인 중";
                    o.userId = 0;
                }
            }
        }
        o.status = t.stable;
        o.trackingState = t.state;
        result.push_back(&t);
    }
    for (auto &[id, t] : tracks_)
        if (!t.observed) {
            t.poorActive = false;
            t.votes.clear();
            t.confirmedUser = 0; // Lost correspondence must reacquire identity.
            t.candidate = Status::Uncertain;
            t.candidateUser = 0;
            t.candidateSince = now;
            t.stable = Status::Uncertain;
        }
    return result;
}
bool AlertManager::shouldAlert(Track &t, Clock::time_point now, const Settings &s) {
    if (t.stable != Status::Unknown)
        return false;
    // One audible alert per continuous event; 30 s minimum applies to subsequent episodes.
    if (t.event.alert)
        return false;
    if (t.alerted && secs(now, t.lastAlert) < s.cooldownSeconds)
        return false;
    t.lastAlert = now;
    t.alerted = true;
    t.event.alert = true;
    t.event.alertAt = utcNow();
    return true;
}
void EventManager::update(Track &t, const Observation &o, const QString &wall, const cv::Mat &m) {
    auto &e = t.event;
    if (t.firstSeen.isEmpty())
        t.firstSeen = e.firstSeen.isEmpty() ? wall : e.firstSeen;
    // An event is a track lifetime, not a single recognition state. Never reset its ID.
    e.status = o.status;
    if (e.firstSeen.isEmpty())
        e.firstSeen = wall;
    e.lastSeen = wall;
    e.userId = o.status == Status::Registered ? o.userId : 0;
    e.name = o.status == Status::Registered ? o.name : o.status == Status::Unknown ? "UNKNOWN" : "";
    e.similarity = o.similarity;
    if (o.status == Status::Unknown) {
        auto roi = o.face.box & cv::Rect(0, 0, m.cols, m.rows);
        if (!roi.empty())
            e.preview = toImage(m(roi)).scaled(240, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
}
} // namespace fs
