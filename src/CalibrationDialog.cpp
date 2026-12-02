#include "CalibrationDialog.h"
#include "Calibration.h"
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTimer>
#include <QFileDialog>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPainter>
#include <QPainterPath>
#include <QMessageBox>
#include <QTabWidget>
#include <QHeaderView>
namespace fs {
namespace {
class ErrorCurve : public QWidget {
    QJsonArray points_;

  public:
    explicit ErrorCurve(QWidget *p) : QWidget(p) {
        setMinimumHeight(180);
    }
    void setReport(const QJsonObject &r) {
        points_ = r["curve"].toArray();
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#20262D"));
        p.setPen(QColor("#9FA8B2"));
        if (points_.empty()) {
            p.drawText(rect(), Qt::AlignCenter,
                       "측정 전 — 실제 사례가 있어야 FPIR/FNIR 그래프를 표시합니다.");
            return;
        }
        QRectF area(55, 28, width() - 80, height() - 65);
        p.drawRect(area);
        p.drawText(8, 22, "100%");
        p.drawText(22, height() - 34, "0%");
        p.drawText(55, height() - 10, "-1    코사인 임계값 → +1");
        p.drawText(width() - 280, 20, "FPIR 주황 / FNIR 녹색 (해당 사례)");
        for (auto metric : {"fpir", "fnir"}) {
            QPainterPath path;
            bool begun = false;
            for (auto v : points_) {
                auto o = v.toObject();
                auto rate = o[metric].toObject()["rate"];
                if (rate.isNull())
                    continue;
                QPointF pt(area.left() + (o["threshold"].toDouble() + 1) / 2 * area.width(),
                           area.bottom() - rate.toDouble() * area.height());
                if (!begun) {
                    path.moveTo(pt);
                    begun = true;
                } else
                    path.lineTo(pt);
            }
            p.setPen(QPen(QColor(QString(metric) == "fpir" ? "#FF8A24" : "#39C98A"), 2));
            p.drawPath(path);
        }
    }
};
} // namespace
CalibrationDialog::CalibrationDialog(QString path, std::shared_ptr<FrameProvider> provider,
                                     std::shared_ptr<RuntimeState> runtime,
                                     std::function<void(Settings, QJsonObject)> applied, QWidget *parent)
    : QDialog(parent), dbPath_(std::move(path)), provider_(std::move(provider)), runtime_(std::move(runtime)),
      applied_(std::move(applied)) {
    setWindowTitle("얼굴 인식 기준 보정 · 로컬 측정 / 검증 상태 구분");
    resize(1150, 900);
    db_ = std::make_unique<DatabaseManager>(dbPath_);
    auto *r = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    video_ = new VideoWidget;
    video_->setMinimumSize(360, 240);
    top->addWidget(video_, 1);
    auto *form = new QFormLayout;
    truth_ = new QComboBox;
    truth_->addItem("미등록자 (정답 ID 0)", qint64(0));
    auto settings = runtime_->settings().first;
    auto model = fileHash(settings.recognizerPath);
    auto users = db_->users(model);
    for (auto &u : users)
        if (!u.embeddings.empty())
            truth_->addItem(QString("등록 ID %1 · %2 (%3개)").arg(u.id).arg(u.name).arg(u.embeddings.size()),
                            u.id);
    form->addRow("실제 정답", truth_);
    person_ = new QLineEdit;
    person_->setPlaceholderText("미등록 참가자 익명 ID (예: U01)");
    form->addRow("인원 식별자", person_);
    session_ = new QLineEdit;
    session_->setPlaceholderText("실제 촬영 세션 ID — 새 프레임마다 바꾸지 마세요");
    form->addRow("촬영 세션", session_);
    dataset_ = new QLineEdit("camera-v1");
    form->addRow("데이터 버전", dataset_);
    split_ = new QComboBox;
    split_->addItems({"보정용 calibration", "최종 시험 test"});
    form->addRow("분리 용도", split_);
    distance_ = new QComboBox;
    distance_->addItems({"거리 미측정", "0.5 m", "1.0 m", "1.5 m", "2.0 m"});
    form->addRow("직접 측정한 거리", distance_);
    conditions_ = new QLineEdit;
    conditions_->setPlaceholderText(
        "선택 JSON: {\"yaw\":20,\"angle_source\":\"human_estimate\",\"lighting\":\"normal\"}");
    form->addRow("촬영 조건/각도 출처", conditions_);
    consent_ = new QCheckBox("참여자가 얼굴 측정과 로컬 결과 보관에 동의함");
    form->addRow(consent_);
    disjoint_ = new QCheckBox("등록 촬영과 다른 새 촬영 세션임");
    form->addRow(disjoint_);
    confirmed_ = new QCheckBox("측정 시점에 대상 얼굴이 있으며 정답 확인 (미등록=DB에 없는 사람)");
    form->addRow(confirmed_);
    top->addLayout(form, 2);
    r->addLayout(top);
    status_ = new QLabel("측정은 인증 판정이 아닙니다. 한 사람/세션 1사례, 실패도 기록. 보정/시험 미등록 "
                         "인원은 서로 분리하세요.");
    status_->setWordWrap(true);
    r->addWidget(status_);
    auto *buttons = new QHBoxLayout;
    capture_ = new QPushButton("3초 후 새 프레임 측정");
    cancel_ = new QPushButton("측정 취소 (LIVE 유지)");
    analyze_ = new QPushButton("보정 후보 계산");
    test_ = new QPushButton("분리된 test 평가");
    apply_ = new QPushButton("후보 기준 적용 · 검증 부족");
    export_ = new QPushButton("현재 결과 JSON 저장");
    for (auto *b : {capture_, cancel_, analyze_, test_, apply_, export_})
        buttons->addWidget(b);
    r->addLayout(buttons);
    auto *tabs = new QTabWidget;
    auto *summary = new QWidget;
    auto *summaryLayout = new QVBoxLayout(summary);
    metrics_ = new QTableWidget(3, 5);
    metrics_->setHorizontalHeaderLabels(
        {"모드", "후보/적용 임계값", "FPIR · n · Wilson 95%", "FNIR · n · Wilson 95%", "검증 상태"});
    metrics_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    metrics_->verticalHeader()->hide();
    metrics_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    metrics_->setMinimumHeight(150);
    summaryLayout->addWidget(metrics_);
    auto *curve = new ErrorCurve(summary);
    summaryLayout->addWidget(curve, 1);
    curve->setObjectName("errorCurve");
    output_ = new QPlainTextEdit;
    output_->setReadOnly(true);
    tabs->addTab(summary, "성능 요약 / 곡선");
    tabs->addTab(output_, "원본 측정·감사 JSON");
    r->addWidget(tabs, 1);
    showReport(CameraCalibration::audit(users));
    busy(false);
    connect(truth_, &QComboBox::currentIndexChanged, this, [this] {
        auto id = truth_->currentData().toLongLong();
        person_->setReadOnly(id != 0);
        person_->setText(id ? "registered:" + QString::number(id) : QString());
    });
    connect(capture_, &QPushButton::clicked, this, &CalibrationDialog::collect);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (worker_)
            worker_->requestInterruption();
    });
    connect(analyze_, &QPushButton::clicked, this, [this] { analyze(true); });
    connect(test_, &QPushButton::clicked, this, [this] { analyze(false); });
    connect(apply_, &QPushButton::clicked, this, [this] {
        try {
            auto s = runtime_->settings().first;
            auto model = fileHash(s.recognizerPath);
            auto g = db_->users(model);
            s = CameraCalibration::apply(candidate_, s, model, g);
            db_->saveSettings(s);
            runtime_->configure(s);
            applied_(s, candidate_);
            status_->setText("실측 보정 후보를 세 모드에 저장·적용했습니다. 독립 시험 전이며 검증 "
                             "부족입니다. LIVE 다음 주기에 적용됩니다.");
        } catch (const std::exception &e) {
            failure(e.what());
        }
    });
    connect(export_, &QPushButton::clicked, this, [this] {
        auto path = QFileDialog::getSaveFileName(this, "로컬 진단 결과 저장", "camera-calibration.json",
                                                 "JSON (*.json)");
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            failure("저장 파일 열기 실패");
            return;
        }
        f.write(QJsonDocument(report_).toJson());
        if (!f.commit())
            failure("저장 실패");
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        if (worker_) {
            auto f = provider_->latest();
            video_->setImage(toImage(f.image));
        }
    });
    timer->start(33);
}
CalibrationDialog::~CalibrationDialog() {
    if (worker_) {
        worker_->requestInterruption();
        worker_->wait();
    }
}
void CalibrationDialog::busy(bool on) {
    capture_->setEnabled(!on);
    cancel_->setEnabled(on);
    analyze_->setEnabled(!on);
    test_->setEnabled(!on);
    apply_->setEnabled(!on && !candidate_.isEmpty());
    for (QWidget *w : std::array<QWidget *, 10>{truth_, person_, session_, dataset_, split_, distance_,
                                                conditions_, consent_, disjoint_, confirmed_})
        w->setEnabled(!on);
}
void CalibrationDialog::failure(const QString &s) {
    status_->setText("오류: " + s);
}
void CalibrationDialog::showReport(const QJsonObject &o) {
    report_ = o;
    output_->setPlainText(QString::fromUtf8(QJsonDocument(o).toJson()));
    auto modes = o["modes"].toArray();
    auto metric = [](QJsonObject v) {
        return v["rate"].isDouble() ? QString("%1% · n=%2\n[%3, %4]%")
                                          .arg(v["rate"].toDouble() * 100, 0, 'f', 2)
                                          .arg(v["n"].toInt())
                                          .arg(v["low95"].toDouble() * 100, 0, 'f', 2)
                                          .arg(v["high95"].toDouble() * 100, 0, 'f', 2)
                                    : QString("측정 전");
    };
    for (int row = 0; row < 3; ++row) {
        auto m = row < modes.size() ? modes[row].toObject() : QJsonObject{};
        QStringList cells{QStringList{"편의", "균형", "엄격"}[row],
                          m["threshold"].isDouble() ? QString::number(m["threshold"].toDouble(), 'g', 17)
                                                    : "계산 전",
                          metric(m["fpir"].toObject()), metric(m["fnir"].toObject()),
                          m["target_status"].toString("측정 전")};
        for (int c = 0; c < cells.size(); ++c)
            metrics_->setItem(row, c, new QTableWidgetItem(cells[c]));
        metrics_->setRowHeight(row, 52);
    }
    for (auto *w : findChildren<QWidget *>())
        if (auto *c = dynamic_cast<ErrorCurve *>(w))
            c->setReport(o);
}
void CalibrationDialog::collect() {
    try {
        auto s = runtime_->settings().first;
        QJsonObject conditions;
        if (!conditions_->text().trimmed().isEmpty()) {
            QJsonParseError e;
            auto d = QJsonDocument::fromJson(conditions_->text().toUtf8(), &e);
            if (e.error != QJsonParseError::NoError || !d.isObject())
                throw std::runtime_error("촬영 조건 JSON 형식 오류");
            conditions = d.object();
        }
        for (auto axis : {"yaw", "pitch", "roll"})
            if (conditions.contains(axis) &&
                (!conditions[axis].isDouble() || conditions["angle_source"].toString().isEmpty()))
                throw std::runtime_error("각도는 숫자와 angle_source가 필요합니다.");
        if (distance_->currentIndex())
            conditions["distance_m"] = distance_->currentIndex() * .5;
        QJsonObject label{{"person_id", person_->text().trimmed()},
                          {"session_id", session_->text().trimmed()},
                          {"dataset_version", dataset_->text().trimmed()},
                          {"user_id", truth_->currentData().toLongLong()},
                          {"split", split_->currentIndex() ? "test" : "calibration"},
                          {"consent", consent_->isChecked()},
                          {"enrollment_disjoint", disjoint_->isChecked()},
                          {"truth_confirmed", confirmed_->isChecked()},
                          {"conditions", conditions}};
        CameraCalibration::validateLabel(label, db_->users(fileHash(s.recognizerPath)));
        CameraCalibration::validateAppend(label, db_->cameraCases());
        candidate_ = {};
        savedCase_ = false;
        worker_ = new Worker(s, dbPath_, Worker::Task::CaptureCase,
                             QString::fromUtf8(QJsonDocument(label).toJson(QJsonDocument::Compact)), this,
                             provider_, runtime_);
        busy(true);
        connect(worker_, &Worker::notice, this, [this](QString t) { status_->setText(t); });
        connect(worker_, &Worker::failure, this, &CalibrationDialog::failure);
        connect(worker_, &Worker::cameraCaseReady, this, [this](QJsonObject o) {
            try {
                db_->saveCameraCase(o);
                savedCase_ = true;
                showReport(o);
                status_->setText("실측 사례 저장 완료 (실패도 포함). 이미지/특징 벡터는 저장하지 않았습니다. "
                                 "같은 세션 재수집은 불가합니다.");
            } catch (const std::exception &e) {
                failure(e.what());
            }
        });
        connect(worker_, &QThread::finished, this, [this] {
            auto *w = worker_;
            if (w->isInterruptionRequested() && !savedCase_)
                status_->setText("측정 취소 완료 · 사례를 저장하지 않았으며 LIVE는 유지됩니다.");
            worker_ = nullptr;
            w->deleteLater();
            busy(false);
            video_->setImage({});
            if (closing_)
                close();
        });
        worker_->start();
    } catch (const std::exception &e) {
        failure(e.what());
    }
}
void CalibrationDialog::analyze(bool calibration) {
    try {
        auto s = runtime_->settings().first;
        auto m = fileHash(s.recognizerPath);
        auto g = db_->users(m);
        auto r =
            CameraCalibration::analyze(db_->cameraCases(), s, m, g, dataset_->text().trimmed(), calibration);
        db_->saveEvaluation(r);
        showReport(r);
        if (calibration)
            candidate_ = r;
        else
            candidate_ = {};
        busy(false);
        status_->setText(
            calibration
                ? "실측 분포 기반 후보 계산 완료. 작은 표본은 검증 부족입니다. 적용 버튼으로 저장하세요."
                : "독립 test 결과 계산 완료. 표본 수·Wilson 구간과 실패율을 함께 확인하세요.");
    } catch (const std::exception &e) {
        candidate_ = {};
        showReport(
            QJsonObject{{"error", QString::fromUtf8(e.what())}, {"status", "이번 요청의 성능 결과 없음"}});
        busy(false);
        failure(e.what());
    }
}
void CalibrationDialog::closeEvent(QCloseEvent *e) {
    if (worker_) {
        closing_ = true;
        worker_->requestInterruption();
        e->ignore();
    } else
        e->accept();
}
} // namespace fs
