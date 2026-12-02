#pragma once
#include "Types.h"
#include <map>
#include <deque>
namespace fs {
struct Track {
    int id = 0;
    cv::Rect box;
    Embedding embedding;
    QString firstSeen, confirmedName;
    qint64 confirmedUser = 0;
    Embedding identityAnchor;
    Clock::time_point lastRecognized{}, lastSaved{};
    Status persistedStatus = Status::Uncertain;
    TrackState state = TrackState::Detected;
    struct Vote {
        Clock::time_point at;
        qint64 user;
    };
    std::deque<Vote> votes;
    bool continuityBroken = false, reliableEmbedding = false, dormant = false;
    bool poorActive = false;
    Clock::time_point poorSince{};
    Clock::time_point lastSeen, start, candidateSince, lastAlert;
    Status candidate = Status::Uncertain, stable = Status::Uncertain;
    qint64 candidateUser = 0;
    Event event;
    bool observed = false, alerted = false;
};
class FaceTracker {
    std::map<int, Track> tracks_;
    int nextId_ = 1;
    QString session_;
    std::vector<Event> closed_;

  public:
    quint64 createdTracks() const {
        return nextId_ - 1;
    }
    explicit FaceTracker(QString session) : session_(std::move(session)) {}
    void resetDecisions() {
        for (auto &pair : tracks_) {
            auto &t = pair.second;
            t.confirmedUser = 0;
            t.poorActive = false;
            t.identityAnchor.clear();
            t.votes.clear();
            t.state = TrackState::Recognizing;
            t.candidate = Status::Uncertain;
            t.stable = Status::Uncertain;
            t.candidateUser = 0;
            t.candidateSince = Clock::now();
        }
    }
    std::vector<Event> takeClosed() {
        auto result = std::move(closed_);
        closed_.clear();
        return result;
    }
    std::vector<Event> closeAll(const QString &wall) {
        for (auto &[id, t] : tracks_)
            if (t.event.id) {
                t.event.closedAt = wall;
                closed_.push_back(t.event);
            }
        tracks_.clear();
        return takeClosed();
    }
    std::vector<Track *> update(std::vector<Observation> &, Clock::time_point, const Settings &,
                                const QString &wallTime);
};
class AlertManager {
  public:
    static bool shouldAlert(Track &, Clock::time_point, const Settings &);
};
class EventManager {
  public:
    static void update(Track &, const Observation &, const QString &, const cv::Mat &);
};
} // namespace fs
