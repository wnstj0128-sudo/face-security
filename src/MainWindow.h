#pragma once
#include "Database.h"
#include "Types.h"
#include "Worker.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateEdit>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QWidget>
namespace fs {
class VideoWidget : public QWidget {
    QImage image_;
    qint64 paintedKey_ = 0;
    Clock::time_point fpsSince_ = Clock::now();
    int paints_ = 0;
    double fps_ = NAN;

  public:
    explicit VideoWidget(QWidget *p = nullptr);
    void setImage(const QImage &i) {
        if (image_.isNull() || i.isNull()) {
            fpsSince_ = Clock::now(); paints_ = 0; fps_ = NAN; paintedKey_ = 0;
        }
        image_ = i;
        update();
    }

    QRect imageRect() const;
    double previewFps() const { return fps_; }

  protected:
    void paintEvent(QPaintEvent *) override;
};
class MonitoringPage : public QWidget {
    QMap<int, QString> previousNames_;

  public:
    VideoWidget *video;
    QLabel *info, *cameraMeta, *monitoringState, *emptyDetections;
    QMap<QString, QLabel *> metrics;
    QTableWidget *detections;
    QPushButton *start, *stop;
    void updatePacket(const FramePacket &);
    void clearDetections();
    MonitoringPage();
};
class RegistrationPage : public QWidget {
  public:
    VideoWidget *video;
    QLineEdit *name;
    QPushButton *start, *stop;
    QProgressBar *progress;
    QLabel *hint, *liveState, *quality, *cameraState, *directionDiagnostic;
    std::array<QLabel *, 7> viewBins;
    void updateCoverage(const QJsonObject &);
    RegistrationPage();
};
class UserManagementPage : public QWidget {
  public:
    QTableWidget *table;
    QPushButton *refresh, *remove, *purge, *enrollViews;
    QLabel *empty;
    UserManagementPage();
};
class DetectionHistoryPage : public QWidget {
  public:
    QTableWidget *table;
    QDateEdit *date;
    QCheckBox *allDates;
    QComboBox *filter;
    QPushButton *refresh, *exportCsv, *detail, *review, *remove, *removeAll;
    QLineEdit *search;
    QLabel *empty;
    void applySearch();
    DetectionHistoryPage();
};
class SettingsPage : public QWidget {
    Settings loaded_;
    bool loading_ = false;
    int baseMode_ = 1;
    QLabel *policySummary_;
    void refreshPolicySummary();

  public:
    QLineEdit *detector, *recognizer;
    QComboBox *mode, *resolution;
    QSpinBox *camera, *interval;
    QCheckBox *pose, *average, *multiView;
    std::array<QLineEdit *, 3> thresholds;
    QMap<QString, QDoubleSpinBox *> numbers;
    QPushButton *save;
    QPlainTextEdit *diagnostic;
    QPushButton *saveDiagnostic;
    QPushButton *cameraCalibration;
    QCheckBox *diagnosticsEnabled;
    SettingsPage();
    void load(const Settings &);
    Settings read(const Settings &) const;
};
class EvaluationPage : public QWidget {
  public:
    QPushButton *calibrate, *evaluate, *eventEvaluate, *save, *cancel;
    QTableWidget *table;
    QPlainTextEdit *report;
    QLabel *state;
    EvaluationPage();
    void display(const QJsonObject &);
};
class MainWindow : public QMainWindow {
    Q_OBJECT
    QString dbPath_, models_;
    std::unique_ptr<DatabaseManager> db_;
    Settings settings_;
    Worker *monitorWorker_ = nullptr, *registrationWorker_ = nullptr, *jobWorker_ = nullptr;
    std::shared_ptr<FrameProvider> provider_ = std::make_shared<FrameProvider>();
    std::shared_ptr<RuntimeState> runtime_;
    FramePacket monitorPacket_, registrationPacket_;
    QStackedWidget *pages_;
    QLabel *system_, *message_;
    QPushButton *retry_;
    MonitoringPage *monitor_;
    RegistrationPage *registration_;
    UserManagementPage *users_;
    DetectionHistoryPage *history_;
    SettingsPage *settingsPage_;
    EvaluationPage *evaluation_;
    QJsonObject lastReport_, registrationValidation_;
    std::vector<Event> historyRows_;
    bool closing_ = false;
    int refreshTick_ = 0;
    void recover();
    void begin(Worker::Task, QString argument = {}, qint64 enrollmentUser = 0);
    void stop(Worker::Task);
    void stopAll();
    void setBusy(bool);
    void refresh();
    void deleteHistory(bool all);
    void showDetail(qint64);
    void displayFrame(const FramePacket &);
    void error(const QString &);

  protected:
    void closeEvent(QCloseEvent *) override;

  public:
    MainWindow(QString dbPath, QString models);
    ~MainWindow();
    void initialize() {
        begin(Worker::Task::Initialize);
    }
};
} // namespace fs
