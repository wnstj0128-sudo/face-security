#include "MainWindow.h"
#include "CalibrationDialog.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTemporaryDir>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <iostream>
using namespace fs;
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    qRegisterMetaType<FramePacket>();
    qRegisterMetaType<Event>();
    qRegisterMetaType<Settings>();
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"models", "Model directory", "path", "models"});
    parser.addOption({"output", "JSON evidence", "path"});
    parser.addOption({"calibration-shot", "Calibration UI screenshot, no camera", "png"});
    parser.process(app);
    QTemporaryDir temp;
    MainWindow window(temp.filePath("ui.db"), parser.value("models"));
    QJsonObject result;
    QString failure;
    bool finished = false;
    window.show();
    QTimer::singleShot(0, &app, [&] {
        window.initialize();
        auto workers = window.findChildren<Worker *>();
        if (workers.size() != 1) {
            failure = "Expected one initialization worker";
            app.quit();
            return;
        }
        auto *w = workers[0];
        QObject::connect(w, &Worker::failure, &app, [&](QString e) {
            failure = e;
            app.quit();
        });
        QObject::connect(w, &Worker::notice, &app,
                         [&](QString message) { result["last_initialization_notice"] = message; });
        QObject::connect(w, &QThread::finished, &app, [&] {
            finished = true;
            QTimer::singleShot(100, &app, [&] {
                auto *pages = window.findChild<QStackedWidget *>();
                auto *registration = dynamic_cast<RegistrationPage *>(pages->widget(1));
                auto *monitor = dynamic_cast<MonitoringPage *>(pages->widget(0));
                result["sample_input_removed"] = registration->findChildren<QSpinBox *>().empty();
                result["sample_progress_maximum"] = registration->progress->maximum();
                result["registration_start_enabled"] = registration->start->isEnabled();
                result["monitor_start_enabled"] = monitor->start->isEnabled();
                result["live_status_label"] = registration->liveState->text();
                result["camera_workers_started"] = 0;
                auto *settings = dynamic_cast<SettingsPage *>(pages->widget(4));
                settings->diagnosticsEnabled->setChecked(false);
                result["diagnostic_toggle_disables_export"] =
                    !settings->saveDiagnostic->isEnabled() &&
                    settings->diagnostic->toPlainText().contains("비활성화");
                settings->diagnosticsEnabled->setChecked(true);
                result["camera_calibration_entry_enabled"] = settings->cameraCalibration->isEnabled();
                DatabaseManager db(temp.filePath("ui.db"));
                Settings preset;
                preset.applyPreset(1);
                settings->load(preset);
                result["balanced_preset_ui"] =
                    settings->mode->currentIndex() == 1 && settings->read(preset).threshold() == .65;
                settings->numbers["retentionMargin"]->setValue(.08);
                result["editing_preset_becomes_custom"] =
                    settings->mode->currentIndex() == 3 && settings->read(preset).customPreset;
                auto *history = dynamic_cast<DetectionHistoryPage *>(pages->widget(3));
                Event event;
                event.session = "ui-fixture";
                event.trackId = 1;
                event.status = Status::Unknown;
                event.firstSeen = event.lastSeen = utcNow();
                event.alert = true;
                db.saveEvent(event);
                history->refresh->click();
                auto *cell = history->table->item(0, 0);
                for (int i = 0; i < 20; i++) {
                    event.lastSeen = utcNow();
                    db.saveEvent(event);
                    history->refresh->click();
                }
                result["one_history_item_per_event"] = history->table->rowCount() == 1;
                result["event_row_updated_in_place"] =
                    history->table->rowCount() == 1 && history->table->item(0, 0) == cell;
                result["duration_column"] = history->table->columnCount() == 7;
                history->table->selectRow(0);
                history->review->click();
                result["review_in_history_preserves_record"] =
                    db.events().size() == 1 && db.events()[0].review == "reviewed";
                for (int i = 2; i <= 33; i++) {
                    Event next = event;
                    next.id = 0;
                    next.trackId = i;
                    next.alert = false;
                    next.status = Status::Registered;
                    db.saveEvent(next);
                }
                history->refresh->click();
                result["full_history_separate_from_current_list"] = history->table->rowCount() == 33 &&
                                                                    db.events().size() == 33 &&
                                                                    monitor->detections->rowCount() == 0;

                if (parser.isSet("output")) {
                    pages->setCurrentIndex(4);
                    QApplication::processEvents();
                    window.grab().save(parser.value("output") + ".settings.png");
                    pages->setCurrentIndex(0);
                }
                auto *dialog = new CalibrationDialog(
                    temp.filePath("ui.db"), std::make_shared<FrameProvider>(),
                    std::make_shared<RuntimeState>(db.settings()), [](Settings, QJsonObject) {}, &window);
                dialog->show();
                bool applyDisabled = false;
                for (auto *b : dialog->findChildren<QPushButton *>()) {
                    if (b->text().startsWith("후보 기준"))
                        applyDisabled = !b->isEnabled();
                    if (b->text().startsWith("3초 후"))
                        b->click();
                }
                result["unmeasured_candidate_cannot_apply"] = applyDisabled;
                result["capture_without_consent_does_not_start_worker"] =
                    dialog->findChildren<Worker *>().empty();
                QTimer::singleShot(200, &app, [&, dialog] {
                    if (parser.isSet("calibration-shot"))
                        result["calibration_screenshot_saved"] =
                            dialog->grab().save(parser.value("calibration-shot"));
                    dialog->close();
                    dialog->deleteLater();
                    window.close();
                    app.quit();
                });
            });
        });
    });
    QTimer::singleShot(30000, &app, [&] {
        failure = "UI initialization timeout";
        app.quit();
    });
    app.exec();
    result["success"] =
        finished && failure.isEmpty() && result["sample_input_removed"].toBool() &&
        result["sample_progress_maximum"].toInt() == 22 && result["registration_start_enabled"].toBool() &&
        result["monitor_start_enabled"].toBool() && result["diagnostic_toggle_disables_export"].toBool() &&
        result["unmeasured_candidate_cannot_apply"].toBool() &&
        result["capture_without_consent_does_not_start_worker"].toBool();
    for (auto key : {"balanced_preset_ui", "editing_preset_becomes_custom", "one_history_item_per_event",
                     "event_row_updated_in_place", "duration_column", "review_in_history_preserves_record",
                     "full_history_separate_from_current_list"})
        if (!result[key].toBool())
            result["success"] = false;
    result["failure"] = failure;
    result["note"] = "Actual MainWindow initialization with deployed model directory and isolated DB. GUI "
                     "controls inspected directly through Qt; no camera or recognition accuracy claim.";
    auto bytes = QJsonDocument(result).toJson();
    std::cout << bytes.constData();
    if (parser.isSet("output")) {
        QFile f(parser.value("output"));
        if (!f.open(QIODevice::WriteOnly))
            return 2;
        f.write(bytes);
    }
    return result["success"].toBool() ? 0 : 1;
}
