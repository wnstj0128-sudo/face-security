#pragma once
#include "Vision.h"
#include "Database.h"
#include <thread>
#include <mutex>
#include <atomic>
#include <functional>
namespace fs {
class FrameSource {
  public:
    virtual ~FrameSource() = default;
    virtual void open(const Settings &) = 0;
    virtual bool read(cv::Mat &) = 0;
    virtual void close() = 0;
    virtual QJsonObject diagnostics() const { return {}; }
};
struct CapturedFrame {
    cv::Mat image;
    quint64 sequence = 0;
    Clock::time_point received = Clock::now();
    double fps = 0;
    double readMs = NAN, copyMs = NAN, mutexWaitMs = NAN;
    QJsonObject cameraInfo;
    QString error;
};
// One owner per application; each independent consumer holds a lease. Old frames are overwritten.
class FrameProvider {
  public:
    using Factory = std::function<std::unique_ptr<FrameSource>()>;
    class Lease {
        FrameProvider *owner_ = nullptr;

      public:
        explicit Lease(FrameProvider *p = nullptr) : owner_(p) {}
        ~Lease() {
            if (owner_)
                owner_->release();
        }
        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;
        Lease(Lease &&other) noexcept : owner_(other.owner_) {
            other.owner_ = nullptr;
        }
    };
    explicit FrameProvider(Factory factory = {});
    ~FrameProvider();
    Lease acquire(const Settings &);
    CapturedFrame latest(quint64 afterSequence = 0) const;
    int consumers() const;
    int openCount() const;

  private:
    void release();
    mutable std::mutex lifecycle_, frames_;
    Factory factory_;
    std::unique_ptr<FrameSource> source_;
    std::thread capture_;
    std::atomic_bool stop_{false};
    int users_ = 0, opens_ = 0;
    Settings active_;
    CapturedFrame frame_;
};
struct GallerySnapshot {
    std::shared_ptr<const std::vector<User>> users;
    quint64 revision = 0;
    QString hash;
};
class RuntimeState {
    mutable std::mutex mutex_;
    Settings settings_;
    GallerySnapshot gallery_{std::make_shared<const std::vector<User>>(), 0, {}};
    quint64 settingsRevision_ = 0;
    int registrations_ = 0;

  public:
    explicit RuntimeState(Settings s) : settings_(std::move(s)) {}
    std::pair<Settings, quint64> settings() const;
    void configure(const Settings &);
    GallerySnapshot gallery() const;
    void reload(DatabaseManager &, const QString &modelVersion);
    void registrationActive(bool on);
    bool registering() const;
};
} // namespace fs
