#include "MainWindow.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QButtonGroup>
#include <QFontInfo>
#include <QRawFont>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMessageBox>
#include <QTimer>
#include <QAccessible>
#include <QTabWidget>
#include <QSplitter>
#include <QTemporaryDir>
#include <QCommandLineParser>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QDir>
#include <QStatusBar>
#include <QHeaderView>
#include <QScrollArea>
#include <cmath>
#include <iostream>
using namespace fs;
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    qRegisterMetaType<FramePacket>();
    qRegisterMetaType<Settings>();
    qRegisterMetaType<Event>();
    QCommandLineParser parser;
    parser.addOption({"models", "Models directory", "path", "models"});
    parser.addOption({"output", "JSON evidence", "path"});
    parser.addOption({"shots", "Screenshots directory", "path"});
    parser.process(app);
    QJsonArray checks;
    QJsonObject report;
    auto check = [&](bool ok, QString name) { checks.append(QJsonObject{{"name", name}, {"pass", ok}}); };
    QTemporaryDir temp;
    QString dbPath = temp.filePath("ui.db");
    Settings original;
    original.thresholds = {.9, .9, .9};
    original.customPreset = true;
    {
        DatabaseManager db(dbPath);
        db.saveSettings(original);
    }
    MainWindow window(dbPath, parser.value("models"));
    window.show();
    window.activateWindow();
    app.processEvents();
    auto *pages = window.findChild<QStackedWidget *>();
    auto *nav = window.findChild<QButtonGroup *>();
    auto *monitor = dynamic_cast<MonitoringPage *>(pages->widget(0));
    auto *reg = dynamic_cast<RegistrationPage *>(pages->widget(1));
    auto *history = dynamic_cast<DetectionHistoryPage *>(pages->widget(3));
    auto *settings = dynamic_cast<SettingsPage *>(pages->widget(4));
    check(window.isVisible() && pages->count() == 6, "main and six pages render");
    check(qEnvironmentVariableIsSet("FACESECURITY_NO_BUNDLED_FONTS") ||
              QFontInfo(ui::Theme::mono()).family() == "JetBrains Mono",
          "bundled JetBrains Mono selected");
    check(QRawFont::fromFont(ui::Theme::body()).supportsCharacter(0xD55C),
          "Korean font includes Hangul glyph");
    report["mono_font"] = QFontInfo(ui::Theme::mono()).family();
    report["korean_font"] = QFontInfo(ui::Theme::body()).family();
    report["device_pixel_ratio"] = window.devicePixelRatioF();
    bool navigation = true;
    for (int i = 0; i < 6; i++) {
        nav->button(i)->click();
        app.processEvents();
        navigation &= pages->currentIndex() == i && nav->button(i)->isChecked();
    }
    check(navigation, "navigation selects page and checked menu");
    nav->button(0)->click();
    app.processEvents();
    QImage image(640, 480, QImage::Format_RGB32);
    image.fill(QColor("#20262D"));
    monitor->video->setImage(image);
    app.processEvents();
    auto rect = monitor->video->imageRect();
    check(std::abs(double(rect.width()) / rect.height() - 4. / 3.) < .015 &&
              monitor->video->rect().contains(rect),
          "camera aspect ratio and bounds preserved");
    monitor->video->setImage({});
    FramePacket packet;
    packet.actualWidth = 640;
    packet.actualHeight = 480;
    packet.fps = 29.8;
    packet.recognitionFps = 6.2;
    packet.loadedUsers = 17;
    Observation a;
    a.trackId = 1;
    a.name = "등록자 예시";
    a.status = Status::Registered;
    a.face.box = {20,100,200,210};
    Observation b;
    b.trackId = 2;
    b.status = Status::Unknown;
    b.face.box = {300,100,96,105};
    Observation c;
    c.trackId = 3;
    c.name = "이전 이름 · 인증 아님";
    c.trackingState = TrackState::Rechecking;
    c.face.box = {460,100,140,160};
    packet.faces = {a, b, c};
    auto *metric = monitor->metrics["detected"];
    for (int i = 0; i < 50; i++)
        monitor->updatePacket(packet);
    check(monitor->metrics["detected"] == metric && metric->text() == "3" &&
              monitor->metrics["rechecking"]->text() == "1",
          "status labels update in place and rechecking separate");
    check(monitor->info->text().contains("17명") && monitor->metrics["registered"]->text() == "1",
          "gallery count distinct from visible registered count");
    check(monitor->metrics["captureFps"]->text() == "29.8" &&
              monitor->metrics["processingFps"]->text() == "6.2",
          "capture FPS distinct from recognition FPS");
    check(monitor->detections->item(0,2)->text().contains("200") &&
              monitor->detections->item(1,2)->text().contains("96"),
          "per face native pixel dimensions are independent, not aligned112");
    auto roiImage = annotateImage(image, {}, true);
    check(roiImage.size()==image.size() && roiImage!=image && image.pixelColor(115,48)==QColor("#20262D"),
          "registration ROI annotation preserves source image and resolution");
    auto annotated = annotateImage(image,packet.faces,false);
    check(annotated.size()==image.size() && annotated!=image,
          "annotation uses supplied frame snapshot without resizing");
    packet.faces[2].trackingState=TrackState::Unrecognizable;
    monitor->updatePacket(packet);
    check(monitor->detections->item(2,2)->text().contains("품질 부족 지속"),
          "persistent poor quality has distinct visible state");
    packet.faces[2].trackingState=TrackState::Rechecking;
    monitor->updatePacket(packet);
    DatabaseManager db(dbPath);
    Event event;
    event.session = "UI SYNTHETIC";
    event.trackId = 1;
    event.status = Status::Unknown;
    event.alert = true;
    event.firstSeen = event.lastSeen = utcNow();
    db.saveEvent(event);
    history->refresh->click();
    auto *cell = history->table->item(0, 0);
    for (int i = 0; i < 5; i++) {
        db.saveEvent(event);
        history->refresh->click();
    }
    check(history->table->rowCount() == 1 && history->table->item(0, 0) == cell &&
              monitor->detections->rowCount() == 3,
          "history event row reused independently of current detections");
    history->search->setText("NO_MATCH");
    check(history->table->isRowHidden(0), "local search hides unmatched row");
    history->search->clear();
    history->filter->setCurrentIndex(1);
    history->refresh->click();
    check(history->table->rowCount() == 0, "registered filter excludes unknown");
    history->filter->setCurrentIndex(2);
    history->refresh->click();
    check(!history->table->isRowHidden(0) && db.events().size() == 1, "filter does not mutate DB");
    history->filter->setCurrentIndex(0);
    history->refresh->click();
    check(history->table->verticalHeader()->defaultSectionSize() >= 36 &&
              history->table->item(0, 3)->textAlignment() & Qt::AlignHCenter,
          "table row height and time alignment");
    nav->button(4)->click();
    app.processEvents();
    check(settings->mode->currentIndex() == 3 && settings->read(original).threshold() == .9,
          "opening UI preserves custom 0.9 settings");
    check(settings->findChild<QTabWidget *>()->count() == 3, "basic advanced diagnostic settings separated");
    settings->mode->setCurrentIndex(1);
    emit settings->mode->activated(1);
    check(settings->read(original).threshold() == .65, "explicit balanced preset selects original policy");
    settings->numbers["retentionMargin"]->setValue(.08);
    check(settings->mode->currentIndex() == 3, "preset edit changes to custom");
    settings->save->click();
    {
        DatabaseManager reopened(dbPath);
        check(reopened.settings().threshold() == .65 && reopened.settings().retentionMargin == .08,
              "settings save survives SQLite reopen");
    }
    nav->button(1)->click();
    reg->progress->setValue(9);
    app.processEvents();
    check(reg->progress->maximum() == 22 && reg->findChild<QLabel *>("sampleCount")->text() == "09 / 22" &&
              reg->findChildren<QSpinBox *>().empty(),
          "fixed 22 samples and readable progress count");
    check(reg->viewBins.size() == 7, "seven multiview progress bins");
    reg->updateCoverage({{"direction_diagnostic", "5점 근사(실측 아님) · Yaw 30.0 / Pitch 0.0 / Roll 0.0\n현재 목표(근사): Yaw +24~+38 / Pitch ±12"}});
    check(reg->directionDiagnostic->text().contains("Yaw 30.0") &&
              !reg->directionDiagnostic->accessibleName().isEmpty(),
          "registration displays current approximate direction and accessible diagnostic");
    reg->updateCoverage({});
    check(!reg->directionDiagnostic->text().contains("30.0") &&
              reg->directionDiagnostic->text().contains("대기"),
          "registration reset clears previous direction diagnostic");
    reg->updateCoverage(
        QJsonObject{{"bins", QJsonArray{QJsonObject{{"count", 4}, {"active", false}, {"complete", true}}}}});
    check(reg->viewBins[0]->text().contains("완료") && reg->viewBins[0]->styleSheet().contains("#FF8A24"),
          "complete bin orange with text");
    reg->updateCoverage(
        QJsonObject{{"bins", QJsonArray{QJsonObject{{"count", 4}, {"active", true}, {"complete", false}}}}});
    check(!reg->viewBins[0]->text().contains("완료") && !reg->viewBins[0]->styleSheet().contains("#FF8A24"),
          "full count without angle coverage is not complete");
    auto kept = settings->read(original);
    settings->multiView->setChecked(true);
    auto fusion = settings->read(kept);
    check(fusion.multiViewMatching && !std::isfinite(fusion.threshold()) &&
              fusion.thresholds == kept.thresholds,
          "UI score flag keeps legacy thresholds and starts unset");
    settings->thresholds[0]->setText("0.4");
    settings->thresholds[1]->setText("0.5");
    settings->thresholds[2]->setText("0.6");
    settings->multiView->setChecked(false);
    auto legacyAgain = settings->read(kept);
    check(!legacyAgain.multiViewMatching && legacyAgain.threshold() == kept.threshold() &&
              legacyAgain.multiViewThresholds[1] == .5,
          "UI roundtrip preserves both threshold banks");
    settings->load(kept);
    reg->name->setFocus();
    app.processEvents();
    auto *focused = QApplication::focusWidget();
    QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
    QApplication::sendEvent(focused, &tab);
    app.processEvents();
    check(QApplication::focusWidget() != focused && reg->isAncestorOf(QApplication::focusWidget()),
          "Tab advances registration form");
    check(ui::Theme::stylesheet().contains("keyboardFocus") &&
              ui::Theme::stylesheet().contains("2px solid #FFAD5A"),
          "visible focus style exists");
    nav->button(3)->setFocus();
    QKeyEvent down(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
    QKeyEvent up(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
    QApplication::sendEvent(nav->button(3), &down);
    QApplication::sendEvent(nav->button(3), &up);
    app.processEvents();
    check(pages->currentIndex() == 3, "Space activates navigation button");
    nav->button(2)->setFocus();
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(nav->button(2), &enter);
    app.processEvents();
    check(pages->currentIndex() == 2, "Enter activates focused button");
    auto *accessible = QAccessible::queryAccessibleInterface(monitor->start);
    check(accessible && !accessible->text(QAccessible::Name).isEmpty() &&
              !reg->name->accessibleName().isEmpty(),
          "accessible names on principal controls");
    check(monitor->start->minimumHeight() >= 40 && reg->start->minimumHeight() >= 40 &&
              settings->save->minimumHeight() >= 40,
          "primary controls at least 40 logical px");
    check(!monitor->stop->isEnabled() && monitor->start->isEnabled(), "idle start stop enabled states");
    auto contrast = [](QColor a, QColor b) {
        auto luminance = [](QColor c) {
            auto f = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
            return .2126 * f(c.redF()) + .7152 * f(c.greenF()) + .0722 * f(c.blueF());
        };
        auto x = luminance(a), y = luminance(b);
        return (std::max(x, y) + .05) / (std::min(x, y) + .05);
    };
    QJsonObject ratios;
    bool contrastOk = true;
    for (auto color : {"#F3F5F7", "#AEB7C2", "#39C98A", "#F05A63", "#F0BC55"}) {
        double v = contrast(QColor(color), QColor("#20262D"));
        ratios[color] = v;
        contrastOk &= v >= 4.5;
    }
    check(contrastOk, "normal and status text contrast at least 4.5 on card");
    check(contrast(QColor("#15191E"), QColor("#FF8A24")) >= 4.5, "primary button contrast");
    report["contrast_ratios"] = ratios;
    nav->button(0)->click();
    app.processEvents();
    check(monitor->findChildren<QTableWidget *>().size() == 1 &&
              !monitor->findChild<QSplitter *>("monitorVertical"),
          "bottom history and manual panel removed");
    check(monitor->detections->rowCount() == 3 && monitor->metrics["detected"]->text() == "3",
          "three current faces three rows");
    auto *trackCell = monitor->detections->item(0, 0);
    for (int i = 0; i < 20; ++i)
        monitor->updatePacket(packet);
    check(monitor->detections->item(0, 0) == trackCell && monitor->detections->rowCount() == 3,
          "head-turn packets reuse track rows");
    check(monitor->detections->item(2, 2)->text().contains("인증 아님"),
          "rechecking explicitly not authenticated");
    auto absent = packet;
    absent.faces.clear();
    monitor->updatePacket(absent);
    check(monitor->detections->rowCount() == 0 && monitor->emptyDetections->isVisible() &&
              monitor->metrics["detected"]->text() == "0" && db.events().size() == 1,
          "no observations clears list but preserves history");
    packet.faces = {a};
    monitor->updatePacket(packet);
    check(monitor->detections->rowCount() == 1 && monitor->metrics["detected"]->text() == "1",
          "one face one row");
    packet.faces = {a, b, c};
    monitor->updatePacket(packet);
    bool branding = true;
    for (auto *label : window.findChildren<QLabel *>())
        branding &= !label->text().contains("CV LAB");
    check(branding, "header lab version removed");
    auto *userInfo = reg->findChild<QWidget *>("registrationUserInformation");
    check(userInfo && userInfo->findChildren<QLineEdit *>().size() == 1 &&
              userInfo->findChildren<QPushButton *>().size() == 2 && !userInfo->isAncestorOf(reg->progress) &&
              !userInfo->isAncestorOf(reg->hint),
          "registration form minimal and guidance beside preview");
    check(history->table->selectionMode() == QAbstractItemView::ExtendedSelection,
          "history supports multi-row selection");
    auto *focusButton = monitor->start;
    focusButton->setFocus(Qt::TabFocusReason);
    app.processEvents();
    check(focusButton->property("keyboardFocus").toBool(), "keyboard focus visible property");
    QMouseEvent mouse(QEvent::MouseButtonPress, QPointF(4, 4), QPointF(4, 4), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    // Event on disabled capture button would still alter state: use navigation to avoid camera start.
    auto *navButton = qobject_cast<QPushButton *>(nav->button(0));
    navButton->setFocus(Qt::TabFocusReason);
    QApplication::sendEvent(navButton, &mouse);
    check(!navButton->property("keyboardFocus").toBool(), "mouse focus outer ring disabled");
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(4, 4), QPointF(4, 4), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(navButton, &release);
    nav->button(3)->click();
    history->table->selectRow(0);
    history->review->click();
    check(db.events()[0].review == "reviewed", "manual review available in history");
    auto confirmNext = [&](bool yes) {
        QTimer::singleShot(0, [&app, yes] {
            for (auto *w : QApplication::topLevelWidgets())
                if (auto *m = qobject_cast<QMessageBox *>(w)) {
                    for (auto *b : m->buttons())
                        if (m->buttonRole(b) ==
                            (yes ? QMessageBox::DestructiveRole : QMessageBox::RejectRole)) {
                            b->click();
                            return;
                        }
                }
        });
    };
    history->table->selectRow(0);
    confirmNext(false);
    history->remove->click();
    check(db.events().size() == 1, "cancel event deletion preserves data");
    history->table->selectRow(0);
    confirmNext(true);
    history->remove->click();
    check(db.events().empty() && history->table->rowCount() == 0 && monitor->detections->rowCount() == 3,
          "selected deletion refreshes history not live list");
    Event multiA = event;
    multiA.id = 0;
    multiA.trackId = 6;
    db.saveEvent(multiA);
    Event multiB = event;
    multiB.id = 0;
    multiB.trackId = 7;
    db.saveEvent(multiB);
    Event multiC = event;
    multiC.id = 0;
    multiC.trackId = 8;
    db.saveEvent(multiC);
    history->refresh->click();
    history->table->clearSelection();
    for (int row : {0, 1})
        history->table->selectionModel()->select(history->table->model()->index(row, 0),
                                                 QItemSelectionModel::Select | QItemSelectionModel::Rows);
    confirmNext(true);
    history->remove->click();
    check(db.events().size() == 1 && db.events()[0].id == multiA.id, "UI deletes only selected two rows");
    Event other = event;
    other.id = 0;
    other.trackId = 9;
    db.saveEvent(other);
    history->refresh->click();
    confirmNext(true);
    history->removeAll->click();
    check(db.events().empty() && history->table->rowCount() == 0, "confirmed full history deletion");
    Embedding emb(512);
    emb[0] = 1;
    auto user = db.addUser("UI deletion fixture", std::vector<Embedding>(15, emb), "ui-model");
    history->refresh->click();
    auto *users = dynamic_cast<UserManagementPage *>(pages->widget(2));
    nav->button(2)->click();
    users->table->selectRow(0);
    confirmNext(false);
    users->remove->click();
    check(db.users().size() == 1, "user deletion cancellation");
    users->table->selectRow(0);
    confirmNext(true);
    users->remove->click();
    check(db.users().empty() && users->table->rowCount() == 0, "confirmed user deletion refreshes UI");
    reg->hint->setText("고개를 오른쪽으로 돌려 주세요.\n현재 단계: 오른쪽 1 / 3 · 전체 9 / 22");
    // Real widget rendering only. Test values are explicitly marked synthetic in every screenshot.
    window.statusBar()->showMessage("UI 검사용 합성 데이터 · 실제 얼굴 인식 결과 아님");
    reg->progress->setValue(8);
    reg->video->setImage(roiImage);
    monitor->video->setImage(annotated);
    reg->hint->setText("오른쪽 중간 · 전체 8 / 22\n너무 많이 돌렸습니다. 정면 쪽으로 조금 돌아와 주세요.");
    reg->updateCoverage({{"direction_diagnostic", "5점 근사(실측 아님) · Yaw 40.0 / Pitch 0.0 / Roll 0.0\n현재 목표(근사): Yaw +24~+38 / Pitch ±12"}});
    QJsonArray geometry;
    bool layoutOk = true;
    bool controlsVisible = true;
    for (auto size : {QSize(1280, 800), QSize(1440, 900), QSize(1920, 1080)}) {
        window.resize(size);
        app.processEvents();
        for (int page = 0; page < 6; page++) {
            nav->button(page)->click();
            app.processEvents();
            auto *w = pages->widget(page);
            bool bounded = window.rect().contains(pages->mapTo(&window, QPoint(0, 0))) && w->width() > 0 &&
                           w->height() > 0;
            layoutOk &= bounded;
            if (page == 0)
                controlsVisible &=
                    monitor->start->visibleRegion().boundingRect().height() >= monitor->start->height() - 2;
            if (page == 1)
                controlsVisible &=
                    reg->start->visibleRegion().boundingRect().height() >= reg->start->height() - 2;
            if (page == 4)
                controlsVisible &=
                    settings->save->visibleRegion().boundingRect().height() >= settings->save->height() - 2;
            geometry.append(QJsonObject{{"width", window.width()},
                                        {"height", window.height()},
                                        {"page", page},
                                        {"bounded_origin", bounded}});
            if (page == 4 && parser.isSet("shots")) {
                auto *tabs = settings->findChild<QTabWidget *>();
                for (int i = 0; i < tabs->count(); ++i) {
                    tabs->setCurrentIndex(i);
                    app.processEvents();
                    QDir().mkpath(parser.value("shots"));
                    window.grab().save(
                        parser.value("shots") +
                        QString("/settings-tab%1-%2x%3.png").arg(i).arg(size.width()).arg(size.height()));
                }
                tabs->setCurrentIndex(0);
                app.processEvents();
            }
            if (parser.isSet("shots")) {
                QDir().mkpath(parser.value("shots"));
                window.grab().save(
                    parser.value("shots") +
                    QString("/page%1-%2x%3.png").arg(page).arg(size.width()).arg(size.height()));
            }
        }
    }
    check(layoutOk, "all pages render at three requested window sizes");
    check(controlsVisible, "primary monitor registration and settings actions not clipped at target sizes");
    {
        MainWindow reopened(dbPath, parser.value("models"));
        auto *stack = reopened.findChild<QStackedWidget *>();
        auto *restored = dynamic_cast<SettingsPage *>(stack->widget(4));
        check(restored->mode->currentIndex() == 3 && restored->read(db.settings()).threshold() == .65 &&
                  restored->read(db.settings()).retentionMargin == .08,
              "saved settings restored in a new MainWindow");
    }
    report["geometry"] = geometry;
    window.resize(800, 500);
    app.processEvents();
    check(window.width() <= 800 && !window.findChildren<QScrollArea *>().empty(),
          "small window has scrollable content");
    bool ok = true;
    for (auto c : checks)
        ok &= c.toObject()["pass"].toBool();
    report["success"] = ok;
    report["checks"] = checks;
    report["count"] = checks.size();
    report["note"] = "Synthetic UI assertions and Qt rendering; not face accuracy. QT_SCALE_FACTOR exercises "
                     "Qt scaling, not a change to Windows display settings.";
    auto bytes = QJsonDocument(report).toJson();
    if (parser.isSet("output")) {
        QFile file(parser.value("output"));
        file.open(QIODevice::WriteOnly);
        file.write(bytes);
    }
    std::cout << bytes.constData();
    return ok ? 0 : 1;
}
