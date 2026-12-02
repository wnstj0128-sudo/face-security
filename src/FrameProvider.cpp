#include "FrameProvider.h"
#include <stdexcept>
namespace fs {
namespace {
class DeviceSource : public FrameSource {
    CameraManager device_;

  public:
    void open(const Settings &s) override {
        device_.open(s);
    }
    bool read(cv::Mat &m) override {
        return device_.read(m);
    }
    void close() override {
        device_.close();
    }
    QJsonObject diagnostics() const override { return device_.diagnostics(); }
};
} // namespace
FrameProvider::FrameProvider(Factory f)
    : factory_(f ? std::move(f) : Factory([] { return std::make_unique<DeviceSource>(); })) {}
FrameProvider::~FrameProvider() {
    std::lock_guard<std::mutex> l(lifecycle_);
    stop_ = true;
    if (capture_.joinable())
        capture_.join();
    if (source_)
        source_->close();
}
FrameProvider::Lease FrameProvider::acquire(const Settings &s) {
    std::lock_guard<std::mutex> l(lifecycle_);
    if (users_) {
        if (active_.camera != s.camera || active_.width != s.width || active_.height != s.height)
            throw std::runtime_error(
                "공유 카메라 사용 중: 장치/해상도 변경은 모든 소비자 종료 후 가능합니다.");
        ++users_;
        return Lease(this);
    }
    source_ = factory_();
    source_->open(s);
    active_ = s;
    stop_ = false;
    {
        std::lock_guard<std::mutex> f(frames_);
        frame_ = {};
        frame_.received = Clock::now(); // Allow the first read the same startup grace as later reads.
        frame_.cameraInfo = source_->diagnostics();
    }
    try {
        capture_ = std::thread([this] {
            auto start = Clock::now();
            int count = 0;
            double fps = 0;
            while (!stop_) {
                try {
                    cv::Mat image;
                    auto readAt = Clock::now();
                    if (!source_->read(image) || image.empty()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        continue;
                    }
                    auto now = Clock::now();
                    ++count;
                    double seconds = std::chrono::duration<double>(now - start).count();
                    if (seconds >= 1) {
                        fps = count / seconds;
                        count = 0;
                        start = now;
                    }
                    std::lock_guard<std::mutex> f(frames_);
                    frame_.image = std::move(image);
                    frame_.received = now;
                    ++frame_.sequence;
                    frame_.fps = fps;
                    frame_.readMs = std::chrono::duration<double, std::milli>(now - readAt).count();
                } catch (const std::exception &e) {
                    std::lock_guard<std::mutex> f(frames_);
                    frame_.error = QString::fromUtf8(e.what());
                    break;
                }
            }
        });
    } catch (...) {
        source_->close();
        throw;
    }
    users_ = 1;
    ++opens_;
    return Lease(this);
}
void FrameProvider::release() {
    std::lock_guard<std::mutex> l(lifecycle_);
    if (users_ && --users_ == 0) {
        stop_ = true;
        if (capture_.joinable())
            capture_.join();
        source_->close();
        source_.reset();
        std::lock_guard<std::mutex> f(frames_);
        frame_ = {};
    }
}
CapturedFrame FrameProvider::latest(quint64 afterSequence) const {
    auto begin = Clock::now();
    CapturedFrame result;
    {
        std::lock_guard<std::mutex> f(frames_);
        auto locked = Clock::now();
        result = frame_; // shared immutable publication; capture replaces, never edits this buffer
        result.mutexWaitMs = std::chrono::duration<double, std::milli>(locked - begin).count();
    }
    auto copyAt = Clock::now();
    if (result.sequence == afterSequence) result.image.release();
    else result.image = result.image.clone(); // copy outside capture mutex; consumers may edit their copy
    result.copyMs = std::chrono::duration<double, std::milli>(Clock::now() - copyAt).count();
    return result;
}
int FrameProvider::consumers() const {
    std::lock_guard<std::mutex> l(lifecycle_);
    return users_;
}
int FrameProvider::openCount() const {
    std::lock_guard<std::mutex> l(lifecycle_);
    return opens_;
}
std::pair<Settings, quint64> RuntimeState::settings() const {
    std::lock_guard<std::mutex> l(mutex_);
    return {settings_, settingsRevision_};
}
void RuntimeState::configure(const Settings &s) {
    std::lock_guard<std::mutex> l(mutex_);
    if (settings_.json() != s.json()) {
        settings_ = s;
        ++settingsRevision_;
    }
}
GallerySnapshot RuntimeState::gallery() const {
    std::lock_guard<std::mutex> l(mutex_);
    return gallery_;
}
void RuntimeState::reload(DatabaseManager &db, const QString &version) {
    std::lock_guard<std::mutex> l(mutex_);
    auto users = std::make_shared<const std::vector<User>>(db.users(version));
    auto hash = galleryHash(*users);
    // Starting registration must not restart LIVE confirmation if the gallery did not change.
    gallery_ = {users, gallery_.revision + (hash != gallery_.hash ? 1 : 0), hash};
}
void RuntimeState::registrationActive(bool on) {
    std::lock_guard<std::mutex> l(mutex_);
    registrations_ += on ? 1 : -1;
}
bool RuntimeState::registering() const {
    std::lock_guard<std::mutex> l(mutex_);
    return registrations_ > 0;
}
} // namespace fs
