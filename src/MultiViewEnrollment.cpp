#include "MultiViewEnrollment.h"
#include <QUuid>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <map>
#include <cmath>
namespace fs {
namespace {
constexpr std::array<int, 9> phaseBin{0, 1, 3, -1, 2, 4, -1, 5, 6};
double seconds(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(a - b).count();
}
double angleDistance(const ViewMetadata &a, const ViewMetadata &b) {
    return std::hypot(a.yaw - b.yaw, a.pitch - b.pitch);
}
QString directionInstruction(int wanted, const EnrollmentPose &p) {
    if (!p.reliable)
        return p.reason;
    if (std::abs(p.roll) > 18)
        return "고개를 옆으로 기울이지 말고 눈높이를 수평으로 맞춰 주세요.";
    if (wanted == 1 || wanted == 2 || wanted == 3 || wanted == 4) {
        if (std::abs(p.pitch) > 12)
            return p.pitch < 0 ? "고개가 너무 들려 있습니다. 더 돌리지 말고 턱을 조금 내려 주세요."
                               : "고개가 너무 숙여져 있습니다. 더 돌리지 말고 턱을 조금 들어 주세요.";
        const bool right = wanted == 1 || wanted == 3;
        const double turn = right ? p.yaw : -p.yaw;
        const double low = wanted <= 2 ? 10 : 24, high = wanted <= 2 ? 22 : 38;
        if (turn > high)
            return "너무 많이 돌렸습니다. 정면 쪽으로 조금 돌아와 주세요.";
        if (turn < -8)
            return right ? "반대 방향입니다. 본인의 오른쪽으로 돌아 주세요. (영상은 비미러)"
                         : "반대 방향입니다. 본인의 왼쪽으로 돌아 주세요. (영상은 비미러)";
        if (turn < low)
            return right ? "고개를 본인의 오른쪽으로 조금 더 천천히 돌려 주세요."
                         : "고개를 본인의 왼쪽으로 조금 더 천천히 돌려 주세요.";
    }
    if (wanted == 0) {
        if (std::abs(p.yaw) > 8)
            return "카메라 정면 쪽으로 돌아와 주세요.";
        return p.pitch < -7 ? "턱을 조금 내려 정면을 바라봐 주세요."
                            : "턱을 조금 들어 정면을 바라봐 주세요.";
    }
    if (wanted >= 5) {
        if (std::abs(p.yaw) > 10)
            return "좌우 회전을 줄여 카메라 정면에 맞춰 주세요.";
        const double turn = wanted == 5 ? -p.pitch : p.pitch;
        if (turn > 24)
            return "위아래로 너무 많이 움직였습니다. 정면 쪽으로 조금 돌아와 주세요.";
        return wanted == 5 ? "고개를 천천히 들어 주세요." : "고개를 천천히 숙여 주세요.";
    }
    return "현재 방향을 잠시 유지해 주세요.";
}
} // namespace
cv::Rect RegistrationRegion::bounds(cv::Size size) {
    return {int(size.width * .18), int(size.height * .10), int(size.width * .64), int(size.height * .80)};
}
int RegistrationRegion::select(const std::vector<Face> &faces, cv::Size size, QString *reason) {
    const auto roi = bounds(size);
    int relevant = 0, selected = -1;
    for (int i = 0; i < int(faces.size()); ++i) {
        const auto &b = faces[i].box;
        if (b.width <= 0 || b.height <= 0) continue;
        const double overlap = double((b & roi).area()) / (double(b.width) * b.height);
        const bool centered = roi.contains(cv::Point(b.x + b.width / 2, b.y + b.height / 2));
        if (centered || overlap > .10) {
            ++relevant;
            if (centered && overlap >= .85) selected = i;
        }
    }
    QString text;
    if (relevant > 1) { selected = -2; text = "등록 영역에 여러 명이 있습니다. 한 명만 남아 주세요. 수집 일시 정지"; }
    else if (selected < 0) text = relevant ? "얼굴 전체를 주황색 등록 영역 안으로 이동해 주세요."
                                         : "등록 영역 안으로 얼굴을 이동해 주세요.";
    if (reason) *reason = text;
    return selected;
}
QString MultiViewCollector::category(int b) {
    static const QStringList names{"FRONTAL",     "RIGHT_MILD", "LEFT_MILD", "RIGHT_MEDIUM",
                                   "LEFT_MEDIUM", "UP",         "DOWN"};
    return b >= 0 && b < 7 ? names[b] : QString();
}
int MultiViewCollector::bucket(const EnrollmentPose &p) {
    if (!p.reliable || std::abs(p.roll) > 18)
        return -1;
    if (std::abs(p.yaw) <= 8 && std::abs(p.pitch) <= 7)
        return 0;
    if (std::abs(p.pitch) <= 12) {
        if (p.yaw >= 10 && p.yaw <= 22)
            return 1;
        if (p.yaw <= -10 && p.yaw >= -22)
            return 2;
        if (p.yaw >= 24 && p.yaw <= 38)
            return 3;
        if (p.yaw <= -24 && p.yaw >= -38)
            return 4;
    }
    if (std::abs(p.yaw) <= 10) {
        if (p.pitch <= -8 && p.pitch >= -24)
            return 5;
        if (p.pitch >= 8 && p.pitch <= 24)
            return 6;
    }
    return -1;
}
QString MultiViewCollector::guidance() const {
    if (failed_)
        return failure_ + "\n등록을 다시 시작하거나 취소해 주세요. 임시 샘플은 저장되지 않았습니다.";
    if (complete())
        return "22개 다중 시점 샘플 수집 완료 · 저장 확인 중";
    static const QStringList phases{"정면", "오른쪽 약함", "오른쪽 중간", "정면 복귀",
                                    "왼쪽 약함", "왼쪽 중간", "정면 복귀", "위", "아래"};
    return phases[phase_] + QString(" · 전체 %1 / 22\n").arg(selected_.size()) + instruction_;
}
QJsonObject MultiViewCollector::coverage() const {
    QJsonArray bins;
    for (int i = 0; i < 7; ++i) {
        int phaseForBin = 0;
        while (phaseForBin < 9 && phaseBin[phaseForBin] != i)
            ++phaseForBin;
        bins.append(QJsonObject{{"category", category(i)},
                                {"count", int(bins_[i].size())},
                                {"target", targets[i]},
                                {"active", !complete() && phaseBin[phase_] == i},
                                {"complete", !failed_ && phase_ > phaseForBin}});
    }
    QString diagnostic = "방향 추정 불가 · " + currentPose_.reason;
    if (currentPose_.reliable) {
        static const QStringList limits{"Yaw ±8 / Pitch ±7", "Yaw +10~+22 / Pitch ±12",
                                        "Yaw +24~+38 / Pitch ±12", "Yaw ±8 / Pitch ±7",
                                        "Yaw -22~-10 / Pitch ±12", "Yaw -38~-24 / Pitch ±12",
                                        "Yaw ±8 / Pitch ±7", "Yaw ±10 / Pitch -24~-8",
                                        "Yaw ±10 / Pitch +8~+24"};
        diagnostic = QString("5점 근사(실측 아님) · Yaw %1 / Pitch %2 / Roll %3")
                         .arg(currentPose_.yaw, 0, 'f', 1)
                         .arg(currentPose_.pitch, 0, 'f', 1)
                         .arg(currentPose_.roll, 0, 'f', 1);
        if (!complete())
            diagnostic += "\n현재 목표(근사): " + limits[phase_];
    }
    return {{"bins", bins}, {"phase", phase_}, {"complete", complete()}, {"failed", failed_},
            {"direction_diagnostic", diagnostic}, {"stable_observations", stable_}};
}
void MultiViewCollector::rebuild() {
    selected_.clear();
    for (auto &bin : bins_)
        for (auto &c : bin)
            selected_.push_back(c.sample);
}
QString MultiViewCollector::consume(const std::vector<Observation> &os, Clock::time_point now, cv::Size size,
                                    const Settings &s) {
    if (complete() || failed_)
        return guidance();
    currentPose_ = {};
    currentPose_.reason = "이번 프레임의 품질·정렬·특징 검사 미통과 또는 얼굴 미검출";
    if (!started_) {
        started_ = true;
        began_ = phaseAt_ = lastGood_ = now;
        lastSample_ = now - std::chrono::seconds(2);
        session_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    auto fail = [&](QString reason) {
        failed_ = true;
        failure_ = reason;
        bins_ = {};
        selected_.clear();
        return guidance();
    };
    if (seconds(now, began_) > 300 || seconds(now, phaseAt_) > 45)
        return fail("방향 수집 시간 초과");
    auto hold = [&](QString reason) {
        stable_ = 0;
        instruction_ = reason;
        return guidance();
    };
    auto respond = [&](QString reason) {
        instruction_ = reason;
        return guidance();
    };
    std::vector<Face> detected;
    for (const auto &o : os) detected.push_back(o.face);
    QString selectionReason;
    int selected = RegistrationRegion::select(detected, size, &selectionReason);
    if (selected < 0) {
        if (!identity_.empty() && seconds(now, lastGood_) > 3)
            return fail("등록 대상 연결을 3초 이상 확인하지 못했습니다. 취소 후 다시 시작해 주세요.");
        return hold(selectionReason);
    }
    const auto &o = os[size_t(selected)];
    if (!identity_.empty() && seconds(now, lastGood_) > 3)
        return fail("유효한 얼굴 추적이 3초 이상 끊겼습니다.");
    if (!o.quality.usable || !o.alignmentPassed || !o.inferencePassed)
        return hold(o.reason.isEmpty() ? "영상 품질 또는 정렬 검사 실패" : o.reason);
    auto embedding = o.embedding;
    if (embedding.size() != 512 || !normalize(embedding) || o.alignedImage.empty())
        return hold("특징 벡터 또는 정렬 이미지 오류");
    if (!identity_.empty()) {
        double movement = cv::norm(
            cv::Point2d(o.face.box.x + o.face.box.width * .5, o.face.box.y + o.face.box.height * .5) -
            cv::Point2d(previousBox_.x + previousBox_.width * .5, previousBox_.y + previousBox_.height * .5));
        double scale = double(o.face.box.area()) / std::max(1, previousBox_.area());
        if (movement > std::max(previousBox_.width, previousBox_.height) * .65 || scale < .5 || scale > 2 ||
            cosine(identity_, embedding) < .45 || cosine(previousEmbedding_, embedding) < .5)
            return fail("등록 대상의 동일성을 확인할 수 없습니다.");
    } else {
        identity_ = embedding;
    }
    previousEmbedding_ = embedding;
    previousBox_ = o.face.box;
    lastGood_ = now;
    auto pose = EnrollmentDirection::estimate(o.face, size, s);
    currentPose_ = pose;
    int b = bucket(pose), wanted = phaseBin[phase_];
    if (b != (wanted < 0 ? 0 : wanted))
        return hold(directionInstruction(wanted < 0 ? 0 : wanted, pose));
    // Keep three distinct valid observations and all identity/quality gates. A one-FPS
    // camera can accumulate evidence; gaps above 1.5s still reset it (loss limit is 3s).
    if (stable_ == 0 || seconds(now, previous_) > 1.5) {
        stable_ = 0;
        stableAt_ = now;
    }
    previous_ = now;
    ++stable_;
    if (stable_ < 3 || seconds(now, stableAt_) < .3)
        return respond(QString("방향이 맞습니다. 더 돌리지 말고 잠시 유지해 주세요. (확인 %1/3)").arg(stable_));
    auto advance = [&] {
        ++phase_;
        phaseAt_ = now;
        stable_ = 0;
        if (!complete())
            instruction_ = directionInstruction(phaseBin[phase_] < 0 ? 0 : phaseBin[phase_], pose);
    };
    if (wanted < 0) {
        if (seconds(now, stableAt_) >= .5)
            advance();
        return guidance();
    }
    if (seconds(now, lastSample_) < .4)
        return respond("방향이 맞습니다. 현재 구간에서 수집 간격을 기다리고 있습니다.");
    cv::Mat gray;
    cv::cvtColor(o.alignedImage, gray, cv::COLOR_BGR2GRAY);
    for (auto &bin : bins_)
        for (auto &c : bin) {
            cv::Mat difference;
            cv::absdiff(gray, c.gray, difference);
            if (cv::mean(difference)[0] < 7 || cosine(c.sample.embedding, embedding) > .9995)
                return respond("유사 프레임 제외 — 더 크게 돌리지 말고 현재 구간 안에서 작게 움직여 주세요.");
        }
    ViewMetadata v{category(b),
                   session_,
                   pose.yaw,
                   pose.pitch,
                   pose.roll,
                   std::clamp(1. - pose.residual / .06, 0., 1.),
                   0};
    // Ranking only; this quality score and pose confidence are not calibrated probabilities.
    v.quality = .25 * std::clamp(double(o.face.score), 0., 1.) +
                .25 * std::clamp(o.quality.sharpness / std::max(1., s.minSharpness * 3), 0., 1.) +
                .2 * std::clamp(std::min(o.face.box.width, o.face.box.height) / 180., 0., 1.) +
                .15 * std::clamp(1. - std::abs(o.quality.brightness - 127.5) / 127.5, 0., 1.) +
                .15 * v.confidence;
    auto &bin = bins_[b];
    std::vector<Candidate> candidates = bin;
    candidates.push_back({{embedding, v}, gray.clone()});
    // Bounded greedy selection: best quality first, then quality plus angular diversity.
    std::vector<Candidate> chosen;
    while (!candidates.empty() && chosen.size() < size_t(targets[b])) {
        auto best = candidates.begin();
        double bestRank = -1;
        for (auto it = candidates.begin(); it != candidates.end(); ++it) {
            double diversity = 10;
            for (auto &c : chosen)
                diversity = std::min(diversity, angleDistance(c.sample.view, it->sample.view));
            double rank = it->sample.view.quality + (chosen.empty() ? 0 : .25 * std::min(1., diversity / 4.));
            if (rank > bestRank) {
                bestRank = rank;
                best = it;
            }
        }
        chosen.push_back(*best);
        candidates.erase(best);
    }
    bin = std::move(chosen);
    lastSample_ = now;
    rebuild();
    double span = 0;
    for (auto &a : bin)
        for (auto &c : bin)
            span = std::max(span, angleDistance(a.sample.view, c.sample.view));
    if (bin.size() == size_t(targets[b]) && span >= (b == 0 || b >= 5 ? 2. : 3.) &&
        seconds(now, phaseAt_) >= 1.5) {
        advance();
        return guidance();
    }
    if (bin.size() == size_t(targets[b]) && span < (b == 0 || b >= 5 ? 2. : 3.))
        return respond("샘플 수는 충족했습니다. 같은 구간 안에서 작게 움직여 방향 다양성을 채워 주세요.");
    return respond(QString("방향이 맞습니다. 현재 구간에서 작게 움직여 주세요. (유효 샘플 %1/%2)")
                       .arg(bin.size()).arg(targets[b]));
}
double multiViewScore(const Observation &o, const User &u) {
    struct Group {
        std::vector<double> scores;
        double yaw = 0, pitch = 0;
        int poses = 0;
    };
    std::map<QString, Group> groups;
    for (size_t i = 0; i < u.embeddings.size(); ++i) {
        double score = cosine(o.embedding, u.embeddings[i]);
        if (!std::isfinite(score))
            continue;
        ViewMetadata v = i < u.views.size() ? u.views[i] : ViewMetadata{};
        auto &g = groups[v.category];
        g.scores.push_back(score);
        if (!v.category.isEmpty() && std::isfinite(v.yaw) && std::isfinite(v.pitch)) {
            g.yaw += v.yaw;
            g.pitch += v.pitch;
            ++g.poses;
        }
    }
    if (groups.empty())
        return -2;
    double all = 0, near = 0, distance = 1e9;
    int count = 0;
    for (auto &item : groups) {
        auto &g = item.second;
        std::sort(g.scores.begin(), g.scores.end(), std::greater<double>());
        int n = std::min(3, int(g.scores.size()));
        double score = 0;
        for (int i = 0; i < n; ++i)
            score += g.scores[i] / n;
        all += score;
        ++count;
        if (g.poses && std::isfinite(o.view.yaw) && std::isfinite(o.view.pitch)) {
            double d = std::hypot(o.view.yaw - g.yaw / g.poses, o.view.pitch - g.pitch / g.poses);
            if (d < distance) {
                distance = d;
                near = score;
            }
        }
    }
    return distance < 1e9 ? .7 * (all / count) + .3 * near : all / count;
}
} // namespace fs
