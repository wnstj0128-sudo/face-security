#include "MainWindow.h"
#include "MultiViewEnrollment.h"
#include "ui/Theme.h"
#include <QShortcut>
#include <QTabWidget>
#include <QFrame>
#include <QSet>
#include <charconv>
#include "CalibrationDialog.h"
#include "Evaluation.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPainter>
#include <QSaveFile>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
namespace fs {
namespace {
QLabel *label(QString t, bool muted = false) {
    auto *w = new QLabel(t);
    w->setWordWrap(true);
    w->setTextFormat(Qt::PlainText);
    if (muted)
        w->setObjectName("muted");
    return w;
}
QPushButton *button(QString t, bool primary = false) {
    auto *b = new QPushButton(t);
    if (primary)
        b->setObjectName("primary");
    b->setMinimumHeight(40);
    b->setFocusPolicy(Qt::StrongFocus);
    ui::Theme::describe(b, t);
    return b;
}
QTableWidget *table(QStringList headers) {
    auto *t = new QTableWidget(0, int(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    t->horizontalHeader()->setStretchLastSection(true);
    t->verticalHeader()->setDefaultSectionSize(38);
    t->setShowGrid(false);
    for (int c = 0; c < headers.size(); ++c)
        t->setColumnWidth(c, c == 0 ? 78 : c == 1 ? 104 : c == 2 ? 160 : 150);
    t->setMinimumSize(0, 100);
    t->verticalHeader()->hide();
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    return t;
}
QString localTime(const QString &s) {
    return QDateTime::fromString(s, Qt::ISODateWithMs).toLocalTime().toString("MM-dd HH:mm:ss");
}
QString exactNumber(double d) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), d);
    return QString::fromLatin1(buffer, result.ptr - buffer);
}
QString score(double d) {
    return std::isfinite(d) ? QString::number(d, 'f', 4) : QStringLiteral("측정 전");
}
void fillEvents(QTableWidget *t, const std::vector<Event> &es, int limit) {
    const int count = std::min(limit, int(es.size()));
    QSet<qint64> wanted;
    for (int r = 0; r < count; ++r)
        wanted.insert(es[r].id);
    for (int r = t->rowCount() - 1; r >= 0; --r)
        if (!t->item(r, 0) || !wanted.contains(t->item(r, 0)->data(Qt::UserRole).toLongLong()))
            t->removeRow(r);
    for (int r = 0; r < count; ++r) {
        int existing = -1;
        for (int j = r; j < t->rowCount(); ++j)
            if (t->item(j, 0) && t->item(j, 0)->data(Qt::UserRole).toLongLong() == es[r].id) {
                existing = j;
                break;
            }
        if (existing != r) {
            QList<QTableWidgetItem *> cells;
            if (existing >= 0) {
                for (int c = 0; c < t->columnCount(); ++c)
                    cells.append(t->takeItem(existing, c));
                t->removeRow(existing);
            }
            t->insertRow(r);
            for (int c = 0; c < cells.size(); ++c)
                t->setItem(r, c, cells[c]);
        }
        auto &e = es[r];
        QStringList row{QString::number(e.id),
                        (e.status == Status::Registered ? "● "
                         : e.status == Status::Unknown  ? "! "
                                                        : "? ") +
                            statusText(e.status),
                        e.name.isEmpty() ? (e.status == Status::Unknown ? "UNKNOWN" : "—") : e.name,
                        localTime(e.firstSeen),
                        localTime(e.lastSeen),
                        QString::number(std::max<qint64>(
                            0, QDateTime::fromString(e.firstSeen, Qt::ISODateWithMs)
                                   .secsTo(QDateTime::fromString(e.lastSeen, Qt::ISODateWithMs)))) +
                            "초",
                        e.review == "pending"    ? "확인 필요"
                        : e.review == "reviewed" ? "처리 완료"
                                                 : "정상"};
        for (int c = 0; c < row.size(); ++c) {
            auto *i = t->item(r, c);
            if (!i) {
                i = new QTableWidgetItem;
                t->setItem(r, c, i);
            }
            i->setText(row[c]);
            i->setFont(c == 0 || c == 3 || c == 4 || c == 5 ? ui::Theme::mono() : ui::Theme::body());
            i->setTextAlignment(c == 0 || c == 3 || c == 4 || c == 5 ? Qt::AlignCenter
                                                                     : Qt::AlignLeft | Qt::AlignVCenter);
            i->setData(Qt::UserRole, e.id);
            if (c == 1)
                i->setForeground(QColor(e.status == Status::Registered ? "#39C98A"
                                        : e.status == Status::Unknown  ? "#F05A63"
                                                                       : "#F0BC55"));
        }
    }
}
void filterRows(QTableWidget *table, const QString &query, int filter = 0) {
    int visible = 0;
    for (int r = 0; r < table->rowCount(); ++r) {
        auto text = [&](int c) { return table->item(r, c) ? table->item(r, c)->text() : QString(); };
        auto status = text(1);
        bool match = filter == 0 || (filter == 1 && status == "● 등록") ||
                     (filter == 2 && status == "! 미등록") || (filter == 3 && status == "? 인식 불가") ||
                     (filter == 4 && text(6) == "확인 필요");
        match =
            match && (query.trimmed().isEmpty() || (text(0) + " " + status + " " + text(2) + " " + text(6))
                                                       .contains(query.trimmed(), Qt::CaseInsensitive));
        table->setRowHidden(r, !match);
        if (match)
            ++visible;
    }
    table->setProperty("visibleRows", visible);
}
QLabel *heading(QString text) {
    auto *w = label(text);
    w->setProperty("role", "heading");
    return w;
}
QWidget *card(QVBoxLayout *&layout) {
    auto *w = new QFrame;
    w->setProperty("role", "card");
    layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    return w;
}
QScrollArea *scrollPage(QWidget *w) {
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(w);
    return scroll;
}
qint64 selected(QTableWidget *t) {
    auto *item = t->item(t->currentRow(), 0);
    return item ? item->data(Qt::UserRole).toLongLong() : 0;
}
QString formatMetric(const QJsonObject &m) {
    if (!m["n"].toInt())
        return "측정 전 (n=0)";
    return QString("%1% · %2/%3\n95% CI %4–%5%")
        .arg(m["rate"].toDouble() * 100, 0, 'f', 2)
        .arg(m["errors"].toInt())
        .arg(m["n"].toInt())
        .arg(m["low95"].toDouble() * 100, 0, 'f', 2)
        .arg(m["high95"].toDouble() * 100, 0, 'f', 2);
}
} // namespace
VideoWidget::VideoWidget(QWidget *p) : QWidget(p) {
    setMinimumSize(240, 160);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui::Theme::describe(this, "카메라 미리보기",
                        "원본 영상의 종횡비를 유지합니다. 영상은 기본적으로 저장하지 않습니다.");
}
QRect VideoWidget::imageRect() const {
    if (image_.isNull())
        return {};
    auto size = image_.size();
    size.scale(this->size(), Qt::KeepAspectRatio);
    return QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size);
}
void VideoWidget::paintEvent(QPaintEvent *) {
    if (!image_.isNull() && image_.cacheKey() != paintedKey_) {
        paintedKey_ = image_.cacheKey();
        ++paints_;
        double seconds = std::chrono::duration<double>(Clock::now() - fpsSince_).count();
        if (seconds >= 1) { fps_ = paints_ / seconds; paints_ = 0; fpsSince_ = Clock::now(); }
    }
    QPainter p(this);
    p.fillRect(rect(), QColor("#101419"));
    if (image_.isNull()) {
        p.setFont(ui::Theme::mono(16, QFont::Medium));
        p.setPen(QColor("#AEB7C2"));
        p.drawText(rect().adjusted(24, 24, -24, -24), Qt::AlignCenter,
                   "CAMERA STANDBY\n\n감시 또는 얼굴 등록을 시작하세요");
    } else
        p.drawImage(imageRect(), image_);
    p.setPen(QColor("#38414B"));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}
MonitoringPage::MonitoringPage() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(12);
    auto *top = new QSplitter(Qt::Horizontal);
    top->setObjectName("monitorColumns");
    top->setChildrenCollapsible(false);
    top->setHandleWidth(5);
    auto *leftWidget = new QWidget;
    auto *left = new QVBoxLayout(leftWidget);
    left->setContentsMargins(0, 0, 10, 0);
    left->setSpacing(8);
    auto *title = new QHBoxLayout;
    auto *camTitle = label("LIVE CAM 01");
    camTitle->setFont(ui::Theme::mono(15, QFont::Medium));
    title->addWidget(camTitle);
    cameraMeta = label("해상도 · 카메라 FPS 측정 전", true);
    cameraMeta->setFont(ui::Theme::mono(12));
    title->addStretch();
    title->addWidget(cameraMeta);
    left->addLayout(title);
    video = new VideoWidget;
    left->addWidget(video, 1);
    auto *controls = new QHBoxLayout;
    start = button("▶ 감시 시작", true);
    stop = button("■ 감시 중지");
    controls->addWidget(start);
    controls->addWidget(stop);
    controls->addStretch();
    controls->addWidget(label("로컬 처리 · 녹화 꺼짐", true));
    left->addLayout(controls);
    top->addWidget(leftWidget);
    auto *side = new QWidget;
    side->setMinimumWidth(300);
    auto *right = new QVBoxLayout(side);
    right->setContentsMargins(4, 0, 0, 0);
    right->setSpacing(12);
    QVBoxLayout *lv;
    auto *live = card(lv);
    lv->setContentsMargins(12, 8, 12, 8);
    lv->setSpacing(4);
    auto *titleRow = new QHBoxLayout;
    auto *statusTitle = label("SYSTEM STATUS");
    statusTitle->setFont(ui::Theme::mono(13, QFont::Medium));
    titleRow->addWidget(statusTitle);
    titleRow->addStretch();
    monitoringState = label("○ 감시 중지");
    monitoringState->setProperty("role", "badge");
    monitoringState->setFont(ui::Theme::body(12));
    monitoringState->setStyleSheet("padding:2px 5px;");
    titleRow->addWidget(monitoringState);
    lv->addLayout(titleRow);
    auto *stats = new QGridLayout;
    stats->setSpacing(6);
    QStringList keys{"detected", "registered", "unknown", "rechecking", "captureFps", "processingFps"};
    QStringList titles{"현재 검출", "현재 등록자", "현재 미등록", "재확인 중", "카메라 FPS", "인식 처리 FPS"};
    for (int i = 0; i < keys.size(); ++i) {
        auto *item = new QVBoxLayout;
        item->setSpacing(1);
        auto *caption = label(titles[i], true);
        caption->setFont(ui::Theme::body(12));
        item->addWidget(caption);
        auto *value = label("—");
        value->setFont(ui::Theme::mono(22, QFont::Medium));
        value->setMinimumHeight(24);
        value->setProperty("role", "value");
        if (i == 1)
            value->setProperty("tone", "success");
        if (i == 2)
            value->setProperty("tone", "error");
        if (i == 3)
            value->setProperty("tone", "warning");
        metrics[keys[i]] = value;
        ui::Theme::describe(value, titles[i] + " 값");
        item->addWidget(value);
        stats->addLayout(item, i / 3, i % 3);
    }
    lv->addLayout(stats);
    info = label("카메라 대기 · 등록 DB —명\n인식 결과는 실험용이며 인증 수단이 아닙니다.", true);
    info->setFont(ui::Theme::mono(12));
    lv->addWidget(info);
    right->addWidget(live);
    QVBoxLayout *listLayout;
    auto *listCard = card(listLayout);
    auto *listTitle = label("CURRENT DETECTIONS");
    listTitle->setFont(ui::Theme::mono(14, QFont::Medium));
    listLayout->addWidget(listTitle);
    emptyDetections = label("현재 감지된 인원이 없습니다", true);
    listLayout->addWidget(emptyDetections);
    detections = table({"TRACK", "이름", "현재 상태"});
    detections->setObjectName("currentDetections");
    detections->setAccessibleName("현재 영상에서 검출된 인원 목록");
    detections->setColumnWidth(0, 64);
    detections->setColumnWidth(1, 100);
    detections->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    detections->verticalHeader()->setDefaultSectionSize(78);
    listLayout->addWidget(detections, 1);
    listLayout->addWidget(label("전체 이력·수동 확인은 감지 기록 메뉴에서 확인하세요.", true));
    right->addWidget(listCard, 1);
    top->addWidget(side);
    top->setStretchFactor(0, 7);
    top->setStretchFactor(1, 3);
    top->setSizes({900, 410});
    root->addWidget(top, 1);
}
void MonitoringPage::clearDetections() {
    previousNames_.clear();
    detections->setRowCount(0);
    emptyDetections->show();
    for (auto key : {"detected", "registered", "unknown", "rechecking"})
        metrics[key]->setText("0");
}
void MonitoringPage::updatePacket(const FramePacket &p) {
    // Only observations from this inference frame; dormant tracker entries/events are never used.
    QMap<int, const Observation *> current;
    for (const auto &o : p.faces)
        if (o.trackId > 0)
            current[o.trackId] = &o;
    for (auto it = previousNames_.begin(); it != previousNames_.end();) {
        if (!current.contains(it.key()))
            it = previousNames_.erase(it);
        else
            ++it;
    }
    for (int row = detections->rowCount() - 1; row >= 0; --row)
        if (!current.contains(detections->item(row, 0)->data(Qt::UserRole).toInt()))
            detections->removeRow(row);
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
        int row = -1;
        for (int r = 0; r < detections->rowCount(); ++r)
            if (detections->item(r, 0)->data(Qt::UserRole).toInt() == it.key())
                row = r;
        if (row < 0) {
            row = detections->rowCount();
            detections->insertRow(row);
        }
        const auto &o = *it.value();
        bool recheck = o.trackingState == TrackState::Rechecking;
        if (o.status == Status::Registered)
            previousNames_[it.key()] = o.name;
        else if (!recheck)
            previousNames_.remove(it.key());
        QString state = recheck                          ? "RECHECKING\n인증 아님"
                        : o.status == Status::Registered ? "REGISTERED\n등록자"
                        : o.status == Status::Unknown    ? "UNREGISTERED\n미등록"
                        : o.trackingState == TrackState::UnknownCandidate
                            ? "확인 중\n미등록 후보"
                            : "인식 보류\n" + reasonText(o.code);
        QString name = o.status == Status::Registered ? o.name
                       : recheck                      ? previousNames_.value(it.key(), "이전 인식")
                       : o.status == Status::Unknown  ? "UNKNOWN"
                                                      : "—";
        if (o.trackingState == TrackState::Unrecognizable) state = recognitionText(o);
        state += QString("\nFACE %1×%2 px").arg(o.face.box.width).arg(o.face.box.height);
        QStringList values{QString::number(it.key()), name, state};
        for (int c = 0; c < 3; ++c) {
            auto *item = detections->item(row, c);
            if (!item) {
                item = new QTableWidgetItem;
                detections->setItem(row, c, item);
            }
            item->setText(values[c]);
            item->setData(Qt::UserRole, it.key());
            item->setFont(c == 1 ? ui::Theme::body() : ui::Theme::mono(12));
            item->setToolTip(o.reason + "\n" + o.quality.failures.join(", "));
            if (c == 2)
                item->setForeground(QColor(recheck || o.status == Status::Uncertain ? "#F0BC55"
                                           : o.status == Status::Registered         ? "#39C98A"
                                                                                    : "#F05A63"));
        }
    }
    emptyDetections->setVisible(current.isEmpty());
    int registered = 0, unknown = 0, rechecking = 0, uncertain = 0;
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
        const auto &o = *it.value();
        if (o.status == Status::Registered)
            ++registered;
        else if (o.status == Status::Unknown)
            ++unknown;
        else
            ++uncertain;
        if (o.trackingState == TrackState::Rechecking)
            ++rechecking;
    }
    metrics["detected"]->setText(QString::number(current.size()));
    metrics["registered"]->setText(QString::number(registered));
    metrics["unknown"]->setText(QString::number(unknown));
    metrics["rechecking"]->setText(QString::number(rechecking));
    metrics["captureFps"]->setText(p.fps > 0 ? QString::number(p.fps, 'f', 1) : "—");
    metrics["processingFps"]->setText(p.recognitionFps > 0 ? QString::number(p.recognitionFps, 'f', 1) : "—");
    cameraMeta->setText(QString("%1 × %2 · %3 FPS")
                            .arg(p.actualWidth)
                            .arg(p.actualHeight)
                            .arg(p.fps > 0 ? QString::number(p.fps, 'f', 1) : "측정 중"));
    info->setText(
        QString("카메라 연결 · 등록 DB %1명 · 인식 보류 %2명\nArcFace %3 ms · CPU %4% · 메모리 %5 MB")
            .arg(p.loadedUsers)
            .arg(uncertain)
            .arg(std::any_of(p.faces.begin(), p.faces.end(),
                             [](const Observation &o) { return o.inferencePassed; })
                     ? score(p.inferMs)
                     : "—",
                 std::isfinite(p.cpu) ? QString::number(p.cpu, 'f', 1) : "—",
                 QString::number(p.memoryMb, 'f', 0)));
    QStringList reasons;
    for (auto &o : p.faces)
        if (!o.reason.isEmpty())
            reasons << o.reason;
    info->setToolTip(reasons.join("\n") + "\n" + p.validationWarning + "\n" + p.message);
}
RegistrationPage::RegistrationPage() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(heading("얼굴 등록"));
    auto *split = new QSplitter(Qt::Horizontal);
    split->setChildrenCollapsible(false);
    auto *cameraPanel = new QWidget;
    auto *cameraLayout = new QVBoxLayout(cameraPanel);
    cameraLayout->setContentsMargins(0, 0, 12, 0);
    hint = label("정면을 바라봐 주세요.\n정면 → 오른쪽 → 정면 복귀 → 왼쪽 → 정면 복귀 → 위 → 아래");
    hint->setFont(ui::Theme::body(17, QFont::Medium));
    cameraLayout->addWidget(hint);
    video = new VideoWidget;
    cameraLayout->addWidget(video, 1);
    auto *sampleCount = label("00 / 22");
    sampleCount->setObjectName("sampleCount");
    sampleCount->setFont(ui::Theme::mono(22, QFont::Medium));
    cameraLayout->addWidget(sampleCount);
    progress = new QProgressBar;
    progress->setRange(0, MultiViewSampleCount);
    progress->setValue(0);
    progress->setTextVisible(false);
    ui::Theme::describe(progress, "유효 얼굴 샘플 수집 진행률",
                        "정면4 · 약한 좌우 각4 · 중간 좌우 각3 · 위아래 각2");
    connect(progress, &QProgressBar::valueChanged, this,
            [sampleCount](int v) { sampleCount->setText(QString("%1 / 22").arg(v, 2, 10, QChar('0'))); });
    cameraLayout->addWidget(progress);
    auto *coverageLayout = new QGridLayout;
    QStringList names{"정면", "오른쪽 약함", "왼쪽 약함", "오른쪽 중간", "왼쪽 중간", "위", "아래"};
    for (int i = 0; i < 7; ++i) {
        viewBins[i] = label(names[i] + " 0 / " + QString::number(MultiViewCollector::targets[i]), true);
        viewBins[i]->setObjectName("viewBin" + QString::number(i));
        viewBins[i]->setProperty("binTitle", names[i]);
        coverageLayout->addWidget(viewBins[i], i / 4, i % 4);
    }
    cameraLayout->addLayout(coverageLayout);
    cameraState = label("○ 카메라 대기 · 비미러 영상 · 방향은 본인의 왼쪽/오른쪽", true);
    directionDiagnostic = label("방향 검사 대기 · 5점 근사이며 실측 각도가 아닙니다.", true);
    directionDiagnostic->setObjectName("registrationDirectionDiagnostic");
    ui::Theme::describe(directionDiagnostic, "얼굴 등록 방향 진단",
                        "이번 프레임의 근사 방향과 현재 수집 목표 구간. 실측 각도가 아닙니다.");
    quality = label("얼굴 검출 · 품질 검사 대기", true);
    liveState = label("LIVE 감시: 중지", true);
    cameraLayout->addWidget(cameraState);
    cameraLayout->addWidget(directionDiagnostic);
    cameraLayout->addWidget(quality);
    cameraLayout->addWidget(liveState);
    split->addWidget(cameraPanel);
    QVBoxLayout *form;
    auto *panel = card(form);
    panel->setMinimumWidth(260);
    panel->setObjectName("registrationUserInformation");
    form->addWidget(label("USER INFORMATION"));
    name = new QLineEdit;
    name->setPlaceholderText("등록할 이름");
    ui::Theme::describe(name, "등록할 사용자 이름");
    form->addWidget(name);
    start = button("얼굴 등록", true);
    stop = button("등록 취소");
    stop->hide();
    form->addWidget(start);
    form->addWidget(stop);
    form->addStretch();
    split->addWidget(panel);
    split->setSizes({900, 320});
    split->setStretchFactor(0, 7);
    split->setStretchFactor(1, 3);
    root->addWidget(split, 1);
}
void RegistrationPage::updateCoverage(const QJsonObject &report) {
    directionDiagnostic->setText(report.value("direction_diagnostic").toString(
        "방향 검사 대기 · 5점 근사이며 실측 각도가 아닙니다."));
    auto bins = report["bins"].toArray();
    for (int i = 0; i < 7; ++i) {
        auto bin = i < bins.size() ? bins[i].toObject() : QJsonObject{};
        int count = bin["count"].toInt(), target = MultiViewCollector::targets[i];
        bool done = bin["complete"].toBool();
        QString state = done ? "완료" : bin["active"].toBool() ? "수집 중" : "대기";
        viewBins[i]->setText(QString("%1  %2/%3 · %4")
                                 .arg(viewBins[i]->property("binTitle").toString())
                                 .arg(count)
                                 .arg(target)
                                 .arg(state));
        viewBins[i]->setStyleSheet(done                     ? "color:#FF8A24"
                                   : bin["active"].toBool() ? "color:#F3F5F7"
                                                            : "color:#AEB7C2");
    }
}
UserManagementPage::UserManagementPage() {
    auto *r = new QVBoxLayout(this);
    r->addWidget(heading("등록 인원 관리"));
    empty = label("등록된 사용자가 없습니다. 얼굴 등록을 먼저 진행해 주세요.", true);
    r->addWidget(empty);
    r->addWidget(label(
        "삭제하면 해당 사용자의 특징 벡터가 함께 삭제됩니다. 과거 감지 기록의 사용자 연결은 해제됩니다.",
        true));
    table = fs::table({"사용자 ID", "이름", "저장 특징 수"});
    r->addWidget(table);
    auto *b = new QHBoxLayout;
    refresh = button("새로 고침");
    remove = button("선택 사용자 삭제");
    remove->setProperty("danger", true);
    purge = button("프로젝트 데이터 전체 삭제");
    purge->setProperty("danger", true);
    b->addWidget(refresh);
    b->addWidget(remove);
    enrollViews = button("선택 사용자에 다중 시점 추가");
    b->addWidget(enrollViews);
    b->addStretch();
    b->addWidget(purge);
    r->addLayout(b);
}
DetectionHistoryPage::DetectionHistoryPage() {
    auto *r = new QVBoxLayout(this);
    r->addWidget(heading("감지 기록"));
    auto *f = new QHBoxLayout;
    date = new QDateEdit(QDate::currentDate());
    date->setCalendarPopup(true);
    allDates = new QCheckBox("전체 날짜");
    allDates->setChecked(true);
    filter = new QComboBox;
    filter->addItems({"전체 상태", "등록", "미등록", "인식 불가", "확인 필요"});
    refresh = button("조회", true);
    exportCsv = button("CSV 내보내기");
    detail = button("상세 확인");
    f->addWidget(date);
    f->addWidget(allDates);
    f->addWidget(filter);
    f->addWidget(refresh);
    f->addStretch();
    f->addWidget(detail);
    f->addWidget(exportCsv);
    r->addLayout(f);
    r->addWidget(label(
        "최신 10,000건까지 조회·내보내기 · 화면은 현지 시간, CSV는 UTC · 출입 방향을 의미하지 않음", true));
    table = fs::table({"이벤트", "상태", "이름", "최초 감지", "마지막 감지", "지속 시간", "처리 상태"});
    search = new QLineEdit;
    search->setPlaceholderText("조회 결과에서 이름 · 상태 · 이벤트 검색");
    search->setClearButtonEnabled(true);
    ui::Theme::describe(search, "전체 감지 기록 검색");
    r->addWidget(search);
    auto *actions = new QHBoxLayout;
    review = button("선택 기록 처리 완료");
    remove = button("선택 기록 삭제");
    remove->setProperty("danger", true);
    removeAll = button("전체 기록 삭제");
    removeAll->setProperty("danger", true);
    actions->addWidget(review);
    actions->addWidget(remove);
    actions->addStretch();
    actions->addWidget(removeAll);
    r->addLayout(actions);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui::Theme::describe(table, "감지 기록", "Ctrl 또는 Shift로 여러 행을 선택할 수 있습니다.");
    empty = label("아직 저장된 감지 기록이 없습니다.", true);
    r->addWidget(empty);
    r->addWidget(table);
    connect(search, &QLineEdit::textChanged, this, [this] { applySearch(); });
}
void DetectionHistoryPage::applySearch() {
    filterRows(table, search->text());
    empty->setVisible(table->property("visibleRows").toInt() == 0);
    empty->setText(table->rowCount() ? "검색 조건에 맞는 기록이 없습니다."
                                     : "아직 저장된 감지 기록이 없습니다.");
}
SettingsPage::SettingsPage() {
    auto *root = new QVBoxLayout(this);
    root->addWidget(heading("인식 설정"));
    auto *tabs = new QTabWidget;
    tabs->setObjectName("settingsTabs");
    root->addWidget(tabs, 1);
    auto *basicBody = new QWidget;
    auto *basic = new QFormLayout(basicBody);
    auto *diagnosticBody = new QWidget;
    auto *diagnosticForm = new QFormLayout(diagnosticBody);
    auto *body = new QWidget;
    auto *form = new QFormLayout(body);
    detector = new QLineEdit;
    recognizer = new QLineEdit;
    detector->setFont(ui::Theme::mono());
    recognizer->setFont(ui::Theme::mono());
    auto pathRow = [&](QLineEdit *edit) {
        auto *w = new QWidget;
        auto *l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        l->addWidget(edit);
        auto *b = button("찾기");
        l->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, edit] {
            auto p = QFileDialog::getOpenFileName(this, "ONNX 모델 선택", {}, "ONNX (*.onnx)");
            if (!p.isEmpty())
                edit->setText(p);
        });
        return w;
    };
    form->addRow("YuNet 2023mar", pathRow(detector));
    form->addRow("ArcFace w600k_r50", pathRow(recognizer));
    camera = new QSpinBox;
    camera->setRange(0, 15);
    basic->addRow("카메라 장치 번호", camera);
    resolution = new QComboBox;
    resolution->addItems({"320 × 240", "640 × 480", "1280 × 720"});
    basic->addRow("요청 해상도 (실제 값은 LIVE 표시)", resolution);
    interval = new QSpinBox;
    interval->setRange(30, 2000);
    interval->setSuffix(" ms");
    basic->addRow("인식 실행 간격", interval);
    camera->setMaximumWidth(360);
    resolution->setMaximumWidth(360);
    interval->setMaximumWidth(360);
    mode = new QComboBox;
    mode->addItems({"편의", "균형", "엄격", "사용자 지정"});
    mode->setParent(this);
    mode->hide();
    auto *segmented = new QWidget;
    auto *choices = new QHBoxLayout(segmented);
    choices->setContentsMargins(0, 0, 0, 0);
    auto *presets = new QButtonGroup(this);
    presets->setExclusive(true);
    for (int i = 0; i < 4; ++i) {
        auto *b = button(mode->itemText(i));
        b->setObjectName("nav");
        b->setCheckable(true);
        presets->addButton(b, i);
        choices->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, i] {
            mode->setCurrentIndex(i);
            emit mode->activated(i);
        });
    }
    connect(mode, &QComboBox::currentIndexChanged, this,
            [presets](int i) { presets->button(i)->setChecked(true); });
    basic->addRow("실험용 운영 모드", segmented);
    basic->addRow(label(
        "선택한 값은 ‘설정 저장’을 눌러야 적용됩니다. 기존 사용자 설정은 자동 변경되지 않습니다.", true));
    policySummary_ = label("", true);
    policySummary_->setFont(ui::Theme::mono(16));
    policySummary_->setMargin(16);
    policySummary_->setProperty("role", "card");
    basic->addRow(policySummary_);
    auto *restore = button("기본 프리셋 복원 (균형 · 실험용)");
    basic->addRow(restore);
    connect(restore, &QPushButton::clicked, this, [this] {
        auto s = loaded_;
        s.applyPreset(1);
        load(s);
    });
    connect(mode, &QComboBox::activated, this, [this](int index) {
        if (index < 3) {
            auto s = loaded_;
            s.applyPreset(index);
            load(s);
        } else
            refreshPolicySummary();
    });
    QStringList names{"편의 임계값", "균형 임계값", "엄격 임계값"};
    for (int i = 0; i < 3; ++i) {
        thresholds[i] = new QLineEdit;
        ui::Theme::describe(thresholds[i], names[i],
                            "값을 높이면 등록자 판정이 엄격해지지만 정상 등록자도 인식되지 않을 수 있습니다. "
                            "-1~1 또는 미설정.");
        thresholds[i]->setFont(ui::Theme::mono());
        thresholds[i]->setPlaceholderText("측정 전 — 평가에서 조정하거나 실험값 입력");
        form->addRow(names[i], thresholds[i]);
    }
    form->addRow(
        label("직접 입력한 값은 검증되지 않은 실험값입니다. 모드별 FPIR 목표는 성능 보장이 아닙니다.", true));
    average = new QCheckBox("평균 특징 벡터 비교 (기본: 다중 특징 최대값)");
    form->addRow(average);
    multiView = new QCheckBox("다중 시점 통합 비교 · 실험 기능");
    multiView->setObjectName("multiViewMatching");
    basic->addRow(multiView);
    basic->addRow(label("기존 비교와 별도 임계값을 사용합니다. 최초 전환은 미설정이며, 보정 후 적용하세요. "
                        "새로운 방식의 정확도는 아직 검증되지 않았습니다.",
                        true));
    pose = new QCheckBox("5점 solvePnP 근사 Yaw/Pitch 사용 — 실측 아님");
    form->addRow(pose);
    auto num = [&](QString key, QString title, double lo, double hi, double step) {
        auto *s = new QDoubleSpinBox;
        s->setRange(lo, hi);
        s->setDecimals(step < 1 ? 2 : 0);
        s->setSingleStep(step);
        numbers[key] = s;
        ui::Theme::describe(
            s, title,
            "실험용 설정입니다. 품질·시간 기준을 강화하면 판정 보류나 인식 지연이 늘어날 수 있습니다.");
        form->addRow(title, s);
    };
    num("retentionMargin", "최초 기준 − 유지 기준 차이 (0~0.20)", 0, .2, .01);
    num("recheckSeconds", "재확인 유예 시간 s", .1, 10, .1);
    num("unknownSeconds", "미등록 연속 확인 시간 s", .5, 10, .1);
    num("cooldownSeconds", "같은 추적의 경고 최소 간격 s", 1, 300, 1);
    num("trackExpirySeconds", "추적 종료 대기 s", .5, 10, .1);
    num("minSize", "최소 얼굴 가로·세로 px", 32, 500, 1);
    num("normalSize", "정상 시도 얼굴 px", 32, 600, 1);
    num("minBrightness", "최소 밝기", 0, 254, 1);
    num("maxBrightness", "최대 밝기", 1, 255, 1);
    num("minSharpness", "최소 Laplacian 분산", 0, 5000, 1);
    num("detectorScore", "최소 검출 점수", .1, 1, .01);
    for (auto axis : QStringList{"yaw", "pitch", "roll"}) {
        num(axis + "Normal", axis + " 정상 한계 °", 0, 89, 1);
        num(axis + "Limit", axis + " 제한 한계 °", 1, 90, 1);
    }
    num("fx", "카메라 fx (0 = 근사)", 0, 10000, 1);
    num("fy", "카메라 fy (0 = 근사)", 0, 10000, 1);
    num("cx", "카메라 cx", 0, 10000, 1);
    num("cy", "카메라 cy", 0, 10000, 1);
    form->addRow(label("입력 내부행렬은 렌즈 왜곡이 보정된 영상에만 해당합니다. 일반 5점 얼굴 모델의 방향 "
                       "추정 오차는 별도 검증해야 합니다.",
                       true));
    diagnosticForm->addRow(label("인식 진단 — 실제 측정값 / 미실행 단계는 N/A"));
    cameraCalibration = button("얼굴 인식 기준 보정 · 카메라 실측", true);
    diagnosticForm->addRow(cameraCalibration);
    diagnosticsEnabled = new QCheckBox("인식 진단 활성화 (로컬 표시/명시적 파일 내보내기만)");
    diagnosticsEnabled->setChecked(true);
    diagnosticForm->addRow(diagnosticsEnabled);
    diagnostic = new QPlainTextEdit;
    diagnostic->setReadOnly(true);
    diagnostic->setMaximumBlockCount(2000);
    diagnostic->setMinimumHeight(330);
    diagnostic->setPlaceholderText("LIVE 또는 얼굴 등록을 시작하면 단계별 진단이 표시됩니다.");
    diagnosticForm->addRow(diagnostic);
    saveDiagnostic = button("현재 인식 진단 저장");
    connect(diagnosticsEnabled, &QCheckBox::toggled, this, [this](bool on) {
        saveDiagnostic->setEnabled(on);
        if (!on)
            diagnostic->setPlainText("인식 진단 비활성화");
    });
    diagnosticForm->addRow(saveDiagnostic);
    basic->addRow(label("편의는 등록자 미인식을 줄이는 방향, 엄격은 미등록자 오인 수용을 줄이는 방향의 시험 "
                        "정책입니다. 실제 FPIR·FNIR은 평가 자료가 있을 때만 표시합니다.",
                        true));
    tabs->addTab(scrollPage(basicBody), "기본 설정");
    tabs->addTab(scrollPage(body), "고급 설정");
    tabs->addTab(scrollPage(diagnosticBody), "보정 · 인식 진단");
    save = button("설정 저장 · 판별 정책 즉시 적용", true);
    root->addWidget(save);
    for (auto *edit : thresholds)
        connect(edit, &QLineEdit::textEdited, this, [this] {
            if (!loading_)
                mode->setCurrentIndex(3);
            refreshPolicySummary();
        });
    for (auto key :
         {"retentionMargin", "recheckSeconds", "unknownSeconds", "cooldownSeconds", "trackExpirySeconds"})
        connect(numbers[key], &QDoubleSpinBox::valueChanged, this, [this](double) {
            if (!loading_)
                mode->setCurrentIndex(3);
            refreshPolicySummary();
        });
    connect(multiView, &QCheckBox::toggled, this, [this](bool enabled) {
        if (loading_)
            return;
        try {
            auto next = read(loaded_);
            next.multiViewMatching = enabled;
            next.calibrationHash.clear();
            next.calibrationProtocol.clear();
            next.calibrationGallery.clear();
            next.calibrationCaptureContext.clear();
            next.calibrationVersion.clear();
            load(next);
        } catch (const std::exception &e) {
            loading_ = true;
            multiView->setChecked(loaded_.multiViewMatching);
            loading_ = false;
            QMessageBox::warning(this, "비교 방식 변경", QString::fromUtf8(e.what()));
        }
    });
}
void SettingsPage::refreshPolicySummary() {
    if (loading_)
        return;
    bool ok = false;
    auto t = thresholds[baseMode_]->text().toDouble(&ok);
    policySummary_->setText(
        QString("최초 인식 기준    %1\n인식 유지 기준    %2\n재확인 유예       %4초\n%3 · 실험용 / 미검증. "
                "실제 FPIR·FNIR은 평가 "
                "화면 참조.")
            .arg(ok ? score(t) : "미설정",
                 ok ? score(std::max(-1., t - numbers["retentionMargin"]->value())) : "미설정",
                 loaded_.calibrationHash.isEmpty() ? "수동/시험 기준" : "보정 후보 있음 — 독립 시험 필요")
            .arg(numbers["recheckSeconds"]->value(), 0, 'f', 1));
}
void SettingsPage::load(const Settings &s) {
    loading_ = true;
    loaded_ = s;
    baseMode_ = s.mode;
    diagnosticsEnabled->setChecked(s.diagnosticsEnabled);
    detector->setText(s.detectorPath);
    recognizer->setText(s.recognizerPath);
    camera->setValue(s.camera);
    resolution->setCurrentIndex(s.width == 320 ? 0 : s.width == 1280 ? 2 : 1);
    interval->setValue(s.intervalMs);
    mode->setCurrentIndex(s.customPreset ? 3 : s.mode);
    average->setChecked(s.averageEmbeddings);
    multiView->setChecked(s.multiViewMatching);
    average->setEnabled(!s.multiViewMatching);
    pose->setChecked(s.approximatePose);
    for (int i = 0; i < 3; ++i)
        thresholds[i]->setText(std::isfinite(s.activeThresholds()[i]) ? exactNumber(s.activeThresholds()[i])
                                                                      : "");
    auto j = s.json();
    for (auto it = numbers.begin(); it != numbers.end(); ++it)
        it.value()->setValue(j[it.key()].toDouble());
    loading_ = false;
    refreshPolicySummary();
}
Settings SettingsPage::read(const Settings &previous) const {
    auto j = previous.json();
    for (auto it = numbers.begin(); it != numbers.end(); ++it)
        j[it.key()] = it.value()->value();
    Settings s = Settings::fromJson(j);
    s.diagnosticsEnabled = diagnosticsEnabled->isChecked();
    s.detectorPath = detector->text().trimmed();
    s.recognizerPath = recognizer->text().trimmed();
    s.camera = camera->value();
    int widths[]{320, 640, 1280}, heights[]{240, 480, 720};
    s.width = widths[resolution->currentIndex()];
    s.height = heights[resolution->currentIndex()];
    s.intervalMs = interval->value();
    s.mode = baseMode_;
    s.customPreset = mode->currentIndex() == 3;
    s.approximatePose = pose->isChecked();
    s.averageEmbeddings = average->isChecked();
    s.multiViewMatching = loaded_.multiViewMatching;
    s.thresholds = loaded_.thresholds;
    s.multiViewThresholds = loaded_.multiViewThresholds;
    bool changed = false;
    double last = -1;
    for (int i = 0; i < 3; ++i) {
        auto t = thresholds[i]->text().trimmed();
        bool ok = false;
        s.activeThresholds()[i] = t.isEmpty() ? NAN : t.toDouble(&ok);
        if (!t.isEmpty() && (!ok || s.activeThresholds()[i] < -1 || s.activeThresholds()[i] > 1 ||
                             !std::isfinite(s.activeThresholds()[i])))
            throw std::runtime_error("임계값은 -1~1 숫자 또는 빈칸이어야 합니다.");
        if (std::isfinite(s.activeThresholds()[i])) {
            if (s.activeThresholds()[i] < last)
                throw std::runtime_error("편의 ≤ 균형 ≤ 엄격 임계값 순서가 필요합니다.");
            last = s.activeThresholds()[i];
        }
        if (std::isfinite(s.activeThresholds()[i]) != std::isfinite(previous.activeThresholds()[i]) ||
            (std::isfinite(s.activeThresholds()[i]) &&
             s.activeThresholds()[i] != previous.activeThresholds()[i]))
            changed = true;
    }
    if (s.minBrightness >= s.maxBrightness || s.minSize > s.normalSize || s.yawNormal > s.yawLimit ||
        s.pitchNormal > s.pitchLimit || s.rollNormal > s.rollLimit)
        throw std::runtime_error("최소/정상 기준은 최대/제한 기준 이하여야 합니다.");
    if (changed || s.protocolKey() != previous.protocolKey() || s.recognizerPath != previous.recognizerPath ||
        s.detectorPath != previous.detectorPath) {
        s.calibrationGallery.clear();
        s.calibrationCaptureContext.clear();
        s.calibrationVersion.clear();
        s.calibrationHash.clear();
        s.calibrationProtocol
            .clear(); /* Retain split exclusion lists to prevent accidental evaluation leakage. */
    }
    return s;
}
EvaluationPage::EvaluationPage() {
    auto *r = new QVBoxLayout(this);
    state = label("측정 전 — 등록 영상과 분리한 평가 데이터셋이 필요합니다.");
    r->addWidget(state);
    r->addWidget(label("1. calibration JSON으로 임계값 조정 → 2. 별도 test JSON으로 최종 평가. 각 사람/촬영 "
                       "세션은 하나의 시험 사례로 취급합니다.",
                       true));
    auto *b = new QHBoxLayout;
    calibrate = button("임계값 조정", true);
    evaluate = button("평가 실행", true);
    eventEvaluate = button("경고 이벤트 평가");
    save = button("결과 저장 (JSON + CSV)");
    cancel = button("평가 취소");
    for (auto *w : {calibrate, evaluate, eventEvaluate, save, cancel})
        b->addWidget(w);
    r->addLayout(b);
    table = fs::table({"모드", "임계값", "FPIR", "FNIR", "검출 실패", "인식 불가", "검증 상태"});
    table->setRowCount(3);
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 7; ++c)
            table->setItem(i, c,
                           new QTableWidgetItem(c == 0 ? QStringList{"편의", "균형", "엄격"}[i] : "측정 전"));
    table->setMinimumHeight(240);
    r->addWidget(table);
    report = new QPlainTextEdit;
    report->setReadOnly(true);
    report->setPlaceholderText("실제 평가의 사례별 결과·각도·거리별 그룹·표본 수·신뢰구간이 표시됩니다.");
    r->addWidget(report, 1);
}
void EvaluationPage::display(const QJsonObject &o) {
    state->setText(QString("%1 | %2 | %3명 / %4세션 / %5사례")
                       .arg(o["dataset_version"].toString(), o["split"].toString())
                       .arg(o["person_count"].toInt())
                       .arg(o["session_count"].toInt())
                       .arg(o["sample_count"].toInt()));
    if (o["kind"].toString() == "event_evaluation") {
        table->setColumnCount(2);
        table->setHorizontalHeaderLabels({"경고 이벤트 지표", "실측 결과"});
        QStringList names{"등록자 오경고율", "미등록자 경고 누락률", "평균 경고 지연", "중복 경고 횟수"};
        QStringList values{formatMetric(o["registered_false_alert_rate"].toObject()),
                           formatMetric(o["unknown_missed_alert_rate"].toObject()),
                           o["mean_unknown_alert_delay_seconds"].isDouble()
                               ? QString::number(o["mean_unknown_alert_delay_seconds"].toDouble(), 'f', 3) +
                                     " s"
                               : "측정 전",
                           QString::number(o["duplicate_alert_count"].toInt())};
        table->setRowCount(4);
        for (int i = 0; i < 4; ++i) {
            table->setItem(i, 0, new QTableWidgetItem(names[i]));
            table->setItem(i, 1, new QTableWidgetItem(values[i]));
            table->setRowHeight(i, 60);
        }
        report->setPlainText(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)));
        return;
    }
    table->setColumnCount(7);
    table->setHorizontalHeaderLabels(
        {"모드", "임계값", "FPIR", "FNIR", "검출 실패", "인식 불가", "검증 상태"});
    auto modes = o["modes"].toArray();
    table->setRowCount(int(modes.size()));
    for (int i = 0; i < modes.size(); ++i) {
        auto m = modes[i].toObject();
        QStringList row{m["mode"].toString(),
                        score(m["threshold"].toDouble()),
                        formatMetric(m["fpir"].toObject()),
                        formatMetric(m["fnir"].toObject()),
                        formatMetric(m["detection_miss"].toObject()),
                        formatMetric(m["uncertain"].toObject()),
                        m["target_status"].toString()};
        for (int c = 0; c < row.size(); ++c)
            table->setItem(i, c, new QTableWidgetItem(row[c]));
        table->setRowHeight(i, 70);
    }
    report->setPlainText(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)));
}

MainWindow::MainWindow(QString dbPath, QString models)
    : dbPath_(std::move(dbPath)), models_(std::move(models)) {
    ui::Theme::initialize();
    setWindowTitle("FACE SECURITY · " + QString(AppVersion));
    resize(1440, 900);
    setMinimumSize(720, 440);
    auto *central = new QWidget;
    setCentralWidget(central);
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(18, 14, 18, 10);
    root->setSpacing(12);
    auto *header = new QHBoxLayout;
    auto *brand = label("FACE <span style='color:#FF8A24'>SECURITY</span>");
    brand->setTextFormat(Qt::RichText);
    brand->setFont(ui::Theme::mono(23, QFont::DemiBold));
    header->addWidget(brand);
    header->addStretch();
    system_ = label("○ SYSTEM STANDBY");
    system_->setFont(ui::Theme::mono(12));
    system_->setProperty("role", "badge");
    header->addWidget(system_);
    retry_ = button("시스템 재연결");
    header->addWidget(retry_);
    root->addLayout(header);
    auto *nav = new QHBoxLayout;
    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    QStringList names{"실시간 감시", "얼굴 등록", "등록 인원", "감지 기록", "설정", "정확도 평가"};
    for (int i = 0; i < names.size(); ++i) {
        auto *b = button(names[i]);
        b->setCheckable(true);
        b->setObjectName("nav");
        group->addButton(b, i);
        nav->addWidget(b);
        ui::Theme::describe(b, names[i], QString("%1 화면으로 이동 · Alt+%2").arg(names[i]).arg(i + 1));
        auto *shortcut = new QShortcut(QKeySequence(QString("Alt+%1").arg(i + 1)), this);
        connect(shortcut, &QShortcut::activated, b, &QPushButton::click);
        if (!i)
            b->setChecked(true);
    }
    nav->addStretch();
    auto *navWidget = new QWidget;
    navWidget->setLayout(nav);
    auto *navScroll = scrollPage(navWidget);
    navScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    navScroll->setMaximumHeight(64);
    root->addWidget(navScroll);
    pages_ = new QStackedWidget;
    monitor_ = new MonitoringPage;
    registration_ = new RegistrationPage;
    users_ = new UserManagementPage;
    history_ = new DetectionHistoryPage;
    settingsPage_ = new SettingsPage;
    evaluation_ = new EvaluationPage;
    for (QWidget *p :
         std::array<QWidget *, 6>{monitor_, registration_, users_, history_, settingsPage_, evaluation_})
        pages_->addWidget(p);
    pages_->setMinimumSize(900, 560);
    root->addWidget(scrollPage(pages_), 1);
    auto *settingsShortcut = button("설정");
    header->addWidget(settingsShortcut);
    connect(settingsShortcut, &QPushButton::clicked, this, [group] { group->button(4)->click(); });
    auto *find = new QShortcut(QKeySequence::Find, this);
    connect(find, &QShortcut::activated, this, [this, group] {
        if (pages_->currentIndex() == 0)
            group->button(3)->click();
        if (pages_->currentIndex() == 3)
            history_->search->setFocus();
    });
    auto *startLive = new QShortcut(QKeySequence("Ctrl+M"), this);
    connect(startLive, &QShortcut::activated, monitor_->start, &QPushButton::click);
    auto *stopLive = new QShortcut(QKeySequence("Ctrl+Shift+M"), this);
    connect(stopLive, &QShortcut::activated, monitor_->stop, &QPushButton::click);
    message_ = label("초기화 중…", true);
    message_->setMinimumHeight(30);
    root->addWidget(message_);
    connect(group, &QButtonGroup::idClicked, pages_, &QStackedWidget::setCurrentIndex);
    connect(retry_, &QPushButton::clicked, this, [this] { recover(); });
    connect(monitor_->start, &QPushButton::clicked, this, [this] { begin(Worker::Task::Monitor); });
    connect(monitor_->stop, &QPushButton::clicked, this, [this] { stop(Worker::Task::Monitor); });
    connect(registration_->name, &QLineEdit::textEdited, this, [this] {
        registration_->setProperty("enrollmentUserId", 0);
        registration_->start->setText("얼굴 등록");
    });
    connect(registration_->stop, &QPushButton::clicked, this, [this] { stop(Worker::Task::Register); });
    connect(registration_->start, &QPushButton::clicked, this, [this] {
        if (registration_->name->text().trimmed().isEmpty()) {
            error("등록할 이름을 입력해 주세요.");
            return;
        }

        if (QMessageBox::question(this, "얼굴 등록 동의 확인",
                                  "참여자의 얼굴 특징 22개와 방향 정보를 이 PC에 저장합니다. 참여자의 "
                                  "생체정보 수집 동의를 받았습니까?",
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        begin(Worker::Task::Register, registration_->name->text().trimmed(),
              registration_->property("enrollmentUserId").toLongLong());
    });
    connect(users_->refresh, &QPushButton::clicked, this, &MainWindow::refresh);
    connect(history_->refresh, &QPushButton::clicked, this, &MainWindow::refresh);
    connect(users_->enrollViews, &QPushButton::clicked, this, [this] {
        auto id = selected(users_->table);
        if (!id || !db_) {
            error("다중 시점을 추가할 사용자를 선택해 주세요.");
            return;
        }
        auto name = users_->table->item(users_->table->currentRow(), 1)->text();
        if (QMessageBox::question(this, "다중 시점 추가 동의",
                                  QString("'%1' 사용자에게 새 방향 특징 22개를 추가합니다. 기존 특징은 "
                                          "유지됩니다.\n동일 참여자의 생체정보 수집 동의를 받았습니까?")
                                      .arg(name),
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        registration_->name->setText(name);
        registration_->setProperty("enrollmentUserId", id);
        registration_->start->setText("기존 사용자에 추가 · 재시도");
        if (auto *navigation = findChild<QButtonGroup *>())
            navigation->button(1)->click();
        begin(Worker::Task::Register, name, id);
    });
    connect(users_->remove, &QPushButton::clicked, this, [this] {
        auto id = selected(users_->table);
        if (!id || !db_)
            return;
        const auto name = users_->table->item(users_->table->currentRow(), 1)->text();
        QMessageBox confirm(QMessageBox::Warning, "등록 인원 삭제",
                            QString("'%1' 사용자를 삭제하시겠습니까?\n해당 사용자의 등록 정보와 얼굴 특징 "
                                    "데이터가 삭제됩니다.\n과거 감지 기록은 유지됩니다.")
                                .arg(name),
                            QMessageBox::NoButton, this);
        auto *cancel = confirm.addButton("취소", QMessageBox::RejectRole);
        auto *remove = confirm.addButton("삭제", QMessageBox::DestructiveRole);
        confirm.setDefaultButton(cancel);
        confirm.exec();
        if (confirm.clickedButton() == remove) {
            try {
                db_->deleteUser(id);
                message_->setText("등록 인원 삭제 완료 · LIVE 목록 갱신 중");
                runtime_->reload(*db_, fileHash(settings_.recognizerPath));
                for (auto &o : monitorPacket_.faces) {
                    o.status = Status::Uncertain;
                    o.userId = 0;
                    o.name.clear();
                    o.trackingState = TrackState::Recognizing;
                    o.code = ReasonCode::UnstableResult;
                    o.reason = "등록 목록 변경 — 다음 프레임 재확인";
                }
                if (monitorWorker_)
                    displayFrame(monitorPacket_);
                settingsPage_->load(settings_);
                refresh();
            } catch (const std::exception &e) {
                error(e.what());
            }
        }
    });
    connect(users_->purge, &QPushButton::clicked, this, [this] {
        if (!db_)
            return;
        auto text = QInputDialog::getText(
            this, "전체 데이터 삭제",
            "등록 정보, 특징, 감지 기록, 검토 이력, 평가, 설정을 삭제하려면 DELETE 입력");
        if (text != "DELETE")
            return;
        try {
            db_->purge();
            monitor_->video->setImage({});
            registration_->video->setImage({});
            registration_->name->clear();
            registration_->progress->setValue(0);
            lastReport_ = {};
            recover();
            evaluation_->report->clear();
            evaluation_->state->setText("측정 전 — 데이터 삭제 완료");
            evaluation_->table->setColumnCount(7);
            evaluation_->table->setHorizontalHeaderLabels(
                {"모드", "임계값", "FPIR", "FNIR", "검출 실패", "인식 불가", "검증 상태"});
            evaluation_->table->setRowCount(3);
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 7; ++c)
                    evaluation_->table->setItem(
                        r, c,
                        new QTableWidgetItem(c == 0 ? QStringList{"편의", "균형", "엄격"}[r] : "측정 전"));
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    connect(settingsPage_->save, &QPushButton::clicked, this, [this] {
        try {
            if (!db_)
                throw std::runtime_error("DB 연결 필요");
            auto next = settingsPage_->read(settings_);
            if ((monitorWorker_ || registrationWorker_) &&
                (next.camera != settings_.camera || next.width != settings_.width ||
                 next.height != settings_.height || next.detectorPath != settings_.detectorPath ||
                 next.recognizerPath != settings_.recognizerPath))
                throw std::runtime_error("카메라/모델 변경은 LIVE와 등록을 모두 중지한 후 적용하세요. 판별 "
                                         "정책은 실행 중 변경할 수 있습니다.");
            db_->saveSettings(next);
            settings_ = next;
            settingsPage_->load(next);
            runtime_->configure(next);
            message_->setText("설정 저장 완료 · 검증되지 않은 임계값은 실험용입니다.");
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    connect(history_->exportCsv, &QPushButton::clicked, this, [this] {
        auto p = QFileDialog::getSaveFileName(this, "감지 기록 저장", "detection-events.csv", "CSV (*.csv)");
        if (p.isEmpty())
            return;
        try {
            refresh();
            exportEventsCsv(p, historyRows_);
            message_->setText("CSV 저장 완료: " + p);
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    connect(history_->detail, &QPushButton::clicked, this, [this] { showDetail(selected(history_->table)); });
    connect(history_->table, &QTableWidget::cellDoubleClicked, this,
            [this](int, int) { showDetail(selected(history_->table)); });
    connect(history_->review, &QPushButton::clicked, this, [this] {
        auto id = selected(history_->table);
        if (!id || !db_)
            return;
        try {
            db_->review(id, "감지 기록 화면에서 처리 완료");
            refresh();
            message_->setText("검토 완료 — 얼굴 등록 상태는 변경되지 않았습니다.");
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    connect(history_->remove, &QPushButton::clicked, this, [this] { deleteHistory(false); });
    connect(history_->removeAll, &QPushButton::clicked, this, [this] { deleteHistory(true); });
    auto evaluate = [this](bool calibration) {
        auto p = QFileDialog::getOpenFileName(this, calibration ? "조정용 manifest" : "최종 평가 manifest",
                                              {}, "JSON (*.json)");
        if (!p.isEmpty())
            begin(calibration ? Worker::Task::Calibrate : Worker::Task::Evaluate, p);
    };
    connect(evaluation_->calibrate, &QPushButton::clicked, this, [evaluate] { evaluate(true); });
    connect(evaluation_->evaluate, &QPushButton::clicked, this, [evaluate] { evaluate(false); });
    connect(evaluation_->cancel, &QPushButton::clicked, this, [this] { stop(Worker::Task::Evaluate); });
    connect(evaluation_->eventEvaluate, &QPushButton::clicked, this, [this] {
        if (!db_)
            return;
        auto p = QFileDialog::getOpenFileName(this, "경고 이벤트 정답 JSON", {}, "JSON (*.json)");
        if (p.isEmpty())
            return;
        try {
            lastReport_ = EvaluationManager::evaluateEvents(p, db_->events());
            db_->saveEvaluation(lastReport_);
            evaluation_->display(lastReport_);
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    connect(evaluation_->save, &QPushButton::clicked, this, [this] {
        if (lastReport_.isEmpty()) {
            error("저장할 실제 평가 결과가 없습니다.");
            return;
        }
        auto path = QFileDialog::getSaveFileName(this, "평가 결과 저장", "evaluation.json", "JSON (*.json)");
        if (path.isEmpty())
            return;
        try {
            QSaveFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                throw std::runtime_error("평가 파일 열기 실패");
            f.write(QJsonDocument(lastReport_).toJson(QJsonDocument::Indented));
            if (!f.commit())
                throw std::runtime_error("평가 JSON 저장 실패");
            QSaveFile csv(path + ".csv");
            if (!csv.open(QIODevice::WriteOnly))
                throw std::runtime_error("평가 CSV 열기 실패");
            csv.write("\xEF\xBB\xBF");
            bool eventReport = lastReport_["kind"].toString() == "event_evaluation";
            QStringList fields =
                eventReport
                    ? QStringList{"person_id", "session_id",       "registered",
                                  "alarms",    "duplicate_alerts", "delay_seconds"}
                    : QStringList{"id",        "person_id", "session_id", "user_id",    "nearest_user_id",
                                  "detected",  "aligned",   "searched",   "similarity", "processing_ms",
                                  "conditions"};
            csv.write((fields.join(',') + "\r\n").toUtf8());
            for (auto v : lastReport_["cases"].toArray()) {
                auto o = v.toObject();
                QStringList cells;
                for (auto k : fields)
                    cells << csvCell(
                        k == "conditions"
                            ? QString::fromUtf8(QJsonDocument(o[k].toObject()).toJson(QJsonDocument::Compact))
                            : o[k].toVariant().toString());
                csv.write((cells.join(',') + "\r\n").toUtf8());
            }
            if (!csv.commit())
                throw std::runtime_error("평가 CSV 저장 실패");
            message_->setText("JSON + 사례 CSV 저장 완료");
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    setStyleSheet(ui::Theme::stylesheet());
    ui::Theme::polish(this);
    connect(settingsPage_->saveDiagnostic, &QPushButton::clicked, this, [this] {
        auto path = QFileDialog::getSaveFileName(this, "진단 저장", "recognition-debug.txt", "Text (*.txt)");
        if (path.isEmpty())
            return;
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(settingsPage_->diagnostic->toPlainText().toUtf8());
            if (!file.commit())
                error("진단 저장");
        } else
            error("현재 인식 진단 저장");
    });
    connect(settingsPage_->cameraCalibration, &QPushButton::clicked, this, [this] {
        if (!db_ || registrationWorker_ || jobWorker_)
            return;
        try {
            CalibrationDialog dialog(
                dbPath_, provider_, runtime_,
                [this](Settings s, QJsonObject report) {
                    settings_ = s;
                    settingsPage_->load(s);
                    lastReport_ = report;
                    evaluation_->display(report);
                },
                this);
            ui::Theme::polish(&dialog);
            dialog.exec();
        } catch (const std::exception &e) {
            error(e.what());
        }
    });
    recover();
    setBusy(false);
    auto *previewTimer = new QTimer(this);
    connect(previewTimer, &QTimer::timeout, this, [this, lastSequence = quint64(0)]() mutable {
        if (!monitorWorker_ && !registrationWorker_) return;
        auto stale = [](const FramePacket &p) {
            return p.image.isNull() || std::chrono::duration<double>(Clock::now() - p.received).count() > 3;
        };
        const bool monitorRaw = monitorWorker_ && stale(monitorPacket_);
        const bool registrationRaw = registrationWorker_ && stale(registrationPacket_);
        if (!monitorRaw && !registrationRaw) return;
        auto frame = provider_->latest(lastSequence);
        if (frame.image.empty()) return;
        lastSequence = frame.sequence;
        // Before the first result (or after expiry) show raw input, never old boxes on a new image.
        if (monitorRaw) {
            monitor_->video->setImage(toImage(frame.image));
            monitor_->clearDetections();
        }
        if (registrationRaw) registration_->video->setImage(annotateImage(toImage(frame.image), {}, true));
    });
    previewTimer->start(33);
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        if (db_ && (monitorWorker_ || registrationWorker_) && ++refreshTick_ % 2 == 0)
            refresh();
    });
    timer->start(1000);
}
MainWindow::~MainWindow() {
    stopAll();
    for (auto *w : {monitorWorker_, registrationWorker_, jobWorker_})
        if (w)
            w->wait();
}
void MainWindow::recover() {
    try {
        db_ = std::make_unique<DatabaseManager>(dbPath_);
        settings_ = db_->settings();
        if (settings_.detectorPath.isEmpty())
            settings_.detectorPath = QDir(models_).filePath("face_detection_yunet_2023mar.onnx");
        if (settings_.recognizerPath.isEmpty())
            settings_.recognizerPath = QDir(models_).filePath("w600k_r50.onnx");
        runtime_ = std::make_shared<RuntimeState>(settings_);
        settingsPage_->load(settings_);
        settingsPage_->diagnostic->setPlainText(settings_.diagnosticsEnabled ? "실제 DB 경로: " + dbPath_
                                                                             : "인식 진단 비활성화");
        refresh();
        auto reports = db_->evaluations();
        if (!reports.isEmpty()) {
            lastReport_ = reports[0].toObject();
            evaluation_->display(lastReport_);
        }
        message_->setText(db_->users().empty() ? "등록 인원이 없습니다. 얼굴 등록 메뉴에서 먼저 등록하세요."
                          : !std::isfinite(settings_.threshold())
                              ? "등록 데이터 있음 · 판별 임계값 미설정: 설정/평가에서 기준 지정 필요"
                              : "준비 완료 · 모델은 실행 시작 시 검증합니다. PAD 미구현 / 수업 실험용");
        system_->setText("● SYSTEM READY");
    } catch (const std::exception &e) {
        db_.reset();
        error("DB 초기화 실패: " + QString::fromUtf8(e.what()));
        system_->setText("● DB ERROR");
    }
}

void MainWindow::setBusy(bool) {
    bool monitor = monitorWorker_, registration = registrationWorker_, job = jobWorker_;
    monitor_->start->setEnabled(!monitor && !job);
    monitor_->stop->setEnabled(monitor);
    registration_->start->setEnabled(!registration && !job);
    registration_->stop->setEnabled(registration);
    registration_->name->setEnabled(!registration);
    registration_->stop->setVisible(registration);
    monitor_->monitoringState->setText(monitor ? "● 감시 실행" : "○ 감시 중지");
    if (!monitor) {
        monitor_->clearDetections();
        for (auto *value : monitor_->metrics)
            value->setText("—");
        monitor_->cameraMeta->setText("감시 중지 · 측정 전");
    }
    registration_->liveState->setText(monitor ? "LIVE 감시: 실행 중 — 등록과 독립"
                                              : "LIVE 감시: 중지 — 등록해도 자동 시작되지 않음");
    for (auto *b :
         {evaluation_->calibrate, evaluation_->evaluate, evaluation_->eventEvaluate, users_->purge, retry_})
        b->setEnabled(!monitor && !registration && !job);
    users_->remove->setEnabled(!registration && !job);
    users_->enrollViews->setEnabled(!registration && !job);
    settingsPage_->save->setEnabled(!job);
    settingsPage_->cameraCalibration->setEnabled(!job && !registration && bool(db_));
    evaluation_->cancel->setEnabled(job);
}
void MainWindow::begin(Worker::Task task, QString argument, qint64 enrollmentUser) {
    bool monitor = task == Worker::Task::Monitor, registration = task == Worker::Task::Register;
    Worker *&slot = monitor ? monitorWorker_ : registration ? registrationWorker_ : jobWorker_;
    if (slot || jobWorker_ || (!monitor && !registration && (monitorWorker_ || registrationWorker_))) {
        error("선택한 작업이 실행 중입니다. LIVE와 등록은 각각 시작/중지할 수 있습니다.");
        return;
    }
    if (!db_) {
        recover();
        if (!db_)
            return;
    }
    try {
        auto next = settingsPage_->read(settings_);
        if ((monitorWorker_ || registrationWorker_) &&
            (next.camera != settings_.camera || next.width != settings_.width ||
             next.height != settings_.height || next.detectorPath != settings_.detectorPath ||
             next.recognizerPath != settings_.recognizerPath))
            throw std::runtime_error(
                "공유 중인 카메라/모델 설정이 변경되었습니다. 기존 설정을 복원하거나 두 작업을 중지하세요.");
        settings_ = next;
        db_->saveSettings(settings_);
        runtime_->configure(settings_);
    } catch (const std::exception &e) {
        error(e.what());
        return;
    }
    slot = new Worker(settings_, dbPath_, task, argument, this, provider_, runtime_);
    auto *w = slot;
    w->setEnrollmentUser(enrollmentUser);
    if (monitor)
        monitorPacket_ = {};
    if (registration) {
        registrationPacket_ = {};
        registrationValidation_ = {};
        registration_->progress->setValue(0);
        registration_->updateCoverage({});
        registration_->hint->setText(
            "정면을 바라봐 주세요.\n정면 → 오른쪽 → 정면 복귀 → 왼쪽 → 정면 복귀 → 위 → 아래");
    }
    setBusy(true);
    connect(w, &Worker::frame, this, [this, w, monitor, registration](FramePacket p) {
        if (monitor) {
            if (p.galleryRevision < runtime_->gallery().revision) {
                for (auto &o : p.faces) {
                    o.status = Status::Uncertain;
                    o.userId = 0;
                    o.name.clear();
                    o.trackingState = TrackState::Recognizing;
                    o.code = ReasonCode::UnstableResult;
                    o.reason = "등록 목록 변경 — 다음 프레임 재확인";
                }
            }
            p.previewFps = monitor_->video->previewFps();
            monitor_->video->setImage(annotateImage(p.image, p.faces));
            monitorPacket_ = p;
            displayFrame(p);
        } else if (registration) {
            p.previewFps = registration_->video->previewFps();
            registration_->video->setImage(annotateImage(p.image, p.faces, true));
            registrationPacket_ = p;
            registration_->cameraState->setText(
                QString("● 카메라 연결 · %1 × %2 · 비미러 · 본인의 왼쪽/오른쪽")
                    .arg(p.actualWidth)
                    .arg(p.actualHeight));
            auto target = std::find_if(p.faces.begin(), p.faces.end(), [](const Observation &o) { return o.registrationEligible; });
            registration_->quality->setText(target == p.faces.end() ? "ROI 대상 대기 · 카메라 유지 / 수집 보류"
                : target->quality.usable ? "● ROI 대상 얼굴 품질 적합" : target->quality.reason);

        }
        if ((monitor || !monitorWorker_) && settingsPage_->diagnosticsEnabled->isChecked()) {
            auto text = diagnosticText(p);
            if (!registrationValidation_.isEmpty())
                text += "\n최근 등록 직후 검증\n" +
                        QString::fromUtf8(QJsonDocument(registrationValidation_).toJson());
            settingsPage_->diagnostic->setPlainText(text);
        }
        w->acknowledge();
    });
    connect(w, &Worker::notice, this, [this](const QString &text) {
        message_->setStyleSheet("");
        message_->setText(text);
        system_->setText(monitorWorker_        ? "● LIVE RUNNING"
                         : registrationWorker_ ? "● REGISTRATION"
                                               : "● SYSTEM READY");
    });
    connect(w, &Worker::failure, this, [this, monitor](QString text) {
        if (monitor) {
            monitorPacket_ = {};
            monitor_->clearDetections();
        }
        if (settingsPage_->diagnosticsEnabled->isChecked())
            settingsPage_->diagnostic->appendPlainText(text);
        error(text);
    });
    connect(w, &Worker::alarm, this, [this](Event e) {
        QApplication::beep();
        system_->setText("● REVIEW REQUIRED");
        message_->setStyleSheet("color:#F05A63");
        message_->setText(QString("미등록 인원 확인 필요 · Track %1 · 이벤트 %2 · 등록 중에도 경고 유지")
                              .arg(e.trackId)
                              .arg(e.id));
        refresh();
    });
    connect(w, &Worker::enrollmentCoverage, this,
            [this](QJsonObject report) { registration_->updateCoverage(report); });
    connect(w, &Worker::registrationProgress, this, [this](int n, int target, QString text) {
        registration_->progress->setRange(0, target);
        registration_->progress->setValue(n);
        registration_->hint->setText(text);
    });
    connect(w, &Worker::registrationSaved, this, [this](qint64 id) {
        registration_->setProperty("enrollmentUserId", 0);
        registration_->start->setText("얼굴 등록");
        registration_->hint->setText(
            QString("얼굴 등록이 완료되었습니다. · ID %1 · 새 프레임으로 인식 검증 중").arg(id));
        message_->setText("등록 데이터 갱신 완료 · LIVE는 다음 인식 주기에 새 목록 사용 · 기존 임계값 유지");
        refresh();
    });
    connect(w, &Worker::registrationValidated, this, [this](QJsonObject r) {
        registrationValidation_ = r;
        bool verified = r["fresh_frame_verified"].toBool();
        registration_->hint->setText(
            verified ? "얼굴 등록이 완료되었습니다. · 새로운 프레임에서 이름 일치 확인"
                     : "얼굴 등록이 완료되었습니다. · 새 프레임 인식은 미확인: " + r["reason"].toString());
        if (settingsPage_->diagnosticsEnabled->isChecked())
            settingsPage_->diagnostic->appendPlainText("\n등록 직후 검증\n" +
                                                       QString::fromUtf8(QJsonDocument(r).toJson()));
    });
    connect(w, &Worker::evaluationReady, this, [this](QJsonObject r, Settings s) {
        settings_ = s;
        runtime_->configure(s);
        settingsPage_->load(s);
        lastReport_ = r;
        evaluation_->display(r);
        message_->setText("실제 평가 완료 · 표본 수와 검증 상태 확인");
    });
    connect(w, &QThread::finished, this, [this, w, monitor, registration] {
        if (monitor) {
            monitorWorker_ = nullptr;
            monitorPacket_ = {};
            monitor_->clearDetections();
            monitor_->video->setImage({});
            monitor_->info->setText("감시 상태: 중지\n다른 기능이 카메라를 사용하면 스트림은 유지됩니다.");
        } else if (registration) {
            if (w->isInterruptionRequested() && registration_->progress->value() < MultiViewSampleCount) {
                registration_->progress->setValue(0);
                registration_->updateCoverage({});
                registration_->hint->setText("등록이 취소되었습니다. 임시 샘플은 저장하지 않았습니다.");
            }
            registrationWorker_ = nullptr;
            registrationPacket_ = {};
            registration_->video->setImage({});
        } else
            jobWorker_ = nullptr;
        setBusy(false);
        system_->setText(monitorWorker_        ? "● LIVE RUNNING"
                         : registrationWorker_ ? "● REGISTRATION"
                                               : "● SYSTEM READY");
        refresh();
        w->deleteLater();
        if (closing_ && !monitorWorker_ && !registrationWorker_ && !jobWorker_)
            close();
    });
    w->start();
}
void MainWindow::stop(Worker::Task task) {
    auto *w = task == Worker::Task::Monitor    ? monitorWorker_
              : task == Worker::Task::Register ? registrationWorker_
                                               : jobWorker_;
    if (w) {
        w->requestInterruption();
        message_->setText("선택 작업 중지 중 — 다른 작업과 카메라 사용은 유지됩니다.");
    }
}
void MainWindow::stopAll() {
    for (auto *w : {monitorWorker_, registrationWorker_, jobWorker_})
        if (w)
            w->requestInterruption();
}
void MainWindow::closeEvent(QCloseEvent *e) {
    if (monitorWorker_ || registrationWorker_ || jobWorker_) {
        closing_ = true;
        stopAll();
        e->ignore();
    } else
        e->accept();
}
void MainWindow::error(const QString &s) {
    message_->setText(s);
    message_->setStyleSheet("color:#F05A63;");
    QString action = s.contains("카메라") ? "\n\nLIVE/등록 입력에 영향을 줍니다. 다른 프로그램의 카메라 "
                                            "사용과 장치·권한을 확인한 뒤 재연결해 주세요."
                     : s.contains("DB")   ? "\n\n사용자/기록 저장에 영향을 줍니다. 저장 경로와 쓰기 권한을 "
                                            "확인한 뒤 시스템 재연결을 선택하세요."
                                          : "\n\n입력값 또는 모델 경로를 확인하고 다시 시도해 주세요.";
    QMessageBox::warning(this, "FACE SECURITY · 작업 확인", s + action);
}
void MainWindow::displayFrame(const FramePacket &p) {

    monitor_->updatePacket(p);
}
void MainWindow::refresh() {
    if (!db_)
        return;
    try {
        auto us = db_->users();
        users_->empty->setVisible(us.empty());
        users_->table->setRowCount(int(us.size()));
        for (int i = 0; i < int(us.size()); ++i) {
            QStringList row{QString::number(us[i].id), us[i].name, QString::number(us[i].embeddings.size())};
            for (int c = 0; c < 3; ++c) {
                auto *x = users_->table->item(i, c);
                if (!x) {
                    x = new QTableWidgetItem;
                    users_->table->setItem(i, c, x);
                }
                x->setText(row[c]);
                x->setFont(c == 1 ? ui::Theme::body() : ui::Theme::mono());
                x->setData(Qt::UserRole, us[i].id);
            }
        }
        QStringList keys{"", "registered", "unknown", "uncertain", "pending"};
        historyRows_ = db_->events(
            history_->allDates->isChecked() ? QString() : history_->date->date().toString("yyyy-MM-dd"),
            keys[history_->filter->currentIndex()]);
        fillEvents(history_->table, historyRows_, 10000);
        history_->applySearch();
    } catch (const std::exception &e) {
        message_->setText("DB 조회 실패: " + QString::fromUtf8(e.what()));
    }
}
void MainWindow::deleteHistory(bool all) {
    if (!db_)
        return;
    std::vector<qint64> ids;
    for (const auto &index : history_->table->selectionModel()->selectedRows())
        if (!history_->table->isRowHidden(index.row()))
            ids.push_back(history_->table->item(index.row(), 0)->data(Qt::UserRole).toLongLong());
    if (!all && ids.empty()) {
        message_->setText("삭제할 기록을 선택해 주세요.");
        return;
    }
    QMessageBox confirm(
        QMessageBox::Warning, all ? "감지 기록 전체 삭제" : "선택 감지 기록 삭제",
        all ? "저장된 감지 기록을 모두 삭제하시겠습니까?\n삭제된 기록은 복구할 수 없습니다."
            : QString("선택한 %1개 기록을 삭제하시겠습니까?\n삭제된 기록은 복구할 수 없습니다.")
                  .arg(ids.size()),
        QMessageBox::NoButton, this);
    auto *cancel = confirm.addButton("취소", QMessageBox::RejectRole);
    auto *remove = confirm.addButton(all ? "전체 삭제" : "삭제", QMessageBox::DestructiveRole);
    confirm.setDefaultButton(cancel);
    confirm.exec();
    if (confirm.clickedButton() != remove)
        return;
    try {
        db_->deleteEvents(ids, all);
        refresh();
        message_->setText("기록 삭제 완료 · 등록 정보와 LIVE 추적은 유지됩니다.");
    } catch (const std::exception &e) {
        error(e.what());
    }
}
void MainWindow::showDetail(qint64 id) {
    if (!id || !db_)
        return;
    try {
        for (auto &e : db_->events())
            if (e.id == id) {
                QMessageBox::information(
                    this, "이벤트 상세",
                    QString("이벤트 %1 / 임시 Track %2\n세션 %3\n상태 %4 / %5\n최초 %6\n마지막 %7\n유사도 "
                            "%8\n처리 %9\n경고 %10\n\n관측 기록이며 실제 입장/퇴장을 의미하지 않습니다.")
                        .arg(e.id)
                        .arg(e.trackId)
                        .arg(e.session, statusText(e.status), e.name, e.firstSeen, e.lastSeen,
                             score(e.similarity), e.review, e.alert ? "발생" : "없음"));
                break;
            }
    } catch (const std::exception &e) {
        error(e.what());
    }
}
} // namespace fs
