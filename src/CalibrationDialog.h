#pragma once
#include "MainWindow.h"
#include <QDialog>
#include <functional>
namespace fs {
class CalibrationDialog : public QDialog {
    QString dbPath_;
    std::shared_ptr<FrameProvider> provider_;
    std::shared_ptr<RuntimeState> runtime_;
    std::unique_ptr<DatabaseManager> db_;
    Worker *worker_ = nullptr;
    VideoWidget *video_;
    QComboBox *truth_, *split_, *distance_;
    QLineEdit *person_, *session_, *dataset_, *conditions_;
    QCheckBox *consent_, *disjoint_, *confirmed_;
    QPushButton *capture_, *cancel_, *analyze_, *test_, *apply_, *export_;
    QPlainTextEdit *output_;
    QTableWidget *metrics_;
    QLabel *status_;
    QJsonObject candidate_, report_;
    std::function<void(Settings, QJsonObject)> applied_;
    bool closing_ = false, savedCase_ = false;
    void collect();
    void analyze(bool calibration);
    void busy(bool);
    void showReport(const QJsonObject &);
    void failure(const QString &);

  protected:
    void closeEvent(QCloseEvent *) override;

  public:
    CalibrationDialog(QString dbPath, std::shared_ptr<FrameProvider>, std::shared_ptr<RuntimeState>,
                      std::function<void(Settings, QJsonObject)>, QWidget *parent);
    ~CalibrationDialog();
};
} // namespace fs
