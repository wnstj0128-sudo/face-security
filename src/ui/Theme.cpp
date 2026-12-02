#include "Theme.h"
#include <QApplication>
#include <QFontDatabase>
#include <QDir>
#include <QPalette>
#include <QWidget>
#include <QPushButton>
#include <QLineEdit>
#include <QComboBox>
#include <QAbstractSpinBox>
#include <QPlainTextEdit>
#include <QLabel>
#include <QFormLayout>
#include <QProxyStyle>
#include <QFocusEvent>
#include <QKeyEvent>
namespace fs::ui {
namespace {
class ButtonStyle : public QProxyStyle {
  public:
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget = nullptr) const override {
        if (element == PE_FrameFocusRect && qobject_cast<const QPushButton *>(widget))
            return;
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
};
class FocusModality : public QObject {
  public:
    explicit FocusModality(QObject *parent) : QObject(parent) {}
    bool eventFilter(QObject *object, QEvent *event) override {
        auto *button = qobject_cast<QPushButton *>(object);
        if (!button)
            return false;
        bool visible = button->property("keyboardFocus").toBool();
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::FocusOut)
            visible = false;
        else if (event->type() == QEvent::FocusIn) {
            auto reason = static_cast<QFocusEvent *>(event)->reason();
            visible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                      reason == Qt::ShortcutFocusReason;
        } else if (event->type() == QEvent::KeyPress)
            visible = true;
        if (visible != button->property("keyboardFocus").toBool()) {
            button->setProperty("keyboardFocus", visible);
            button->style()->unpolish(button);
            button->style()->polish(button);
            button->update();
        }
        return false;
    }
};
QString bodyFamily = "Malgun Gothic", monoFamily = "Consolas";
} // namespace
void Theme::initialize() {
    static bool initialized = false;
    if (initialized)
        return;
    initialized = true;
    QApplication::setStyle(new ButtonStyle);
    qApp->installEventFilter(new FocusModality(qApp));
    if (!qEnvironmentVariableIsSet("FACESECURITY_NO_BUNDLED_FONTS")) {
        QDir dir(QApplication::applicationDirPath() + "/fonts");
        for (auto &f : dir.entryList({"*.ttf", "*.otf"}, QDir::Files))
            QFontDatabase::addApplicationFont(dir.filePath(f));
    }
    const auto families = QFontDatabase::families();
    for (const auto &name : QStringList{"Pretendard", "Noto Sans KR", "Malgun Gothic", "Segoe UI"})
        if (families.contains(name)) {
            bodyFamily = name;
            break;
        }
    for (const auto &name : QStringList{"JetBrains Mono", "Consolas", "Cascadia Mono"})
        if (families.contains(name)) {
            monoFamily = name;
            break;
        }
    QApplication::setFont(body());
    auto p = QApplication::palette();
    p.setColor(QPalette::Window, QColor("#15191E"));
    p.setColor(QPalette::WindowText, QColor("#F3F5F7"));
    p.setColor(QPalette::Base, QColor("#20262D"));
    p.setColor(QPalette::Text, QColor("#F3F5F7"));
    p.setColor(QPalette::Button, QColor("#2B323B"));
    p.setColor(QPalette::ButtonText, QColor("#F3F5F7"));
    p.setColor(QPalette::Highlight, QColor("#FF8A24"));
    p.setColor(QPalette::HighlightedText, QColor("#15191E"));
    QApplication::setPalette(p);
}
QFont Theme::body(int px, QFont::Weight w) {
    QFont f;
    f.setFamilies({bodyFamily, "Noto Sans KR", "Malgun Gothic", "Segoe UI"});
    f.setPixelSize(px);
    f.setWeight(w);
    return f;
}
QFont Theme::mono(int px, QFont::Weight w) {
    QFont f;
    f.setFamilies({monoFamily, bodyFamily, "Noto Sans KR", "Malgun Gothic"});
    f.setPixelSize(px);
    f.setWeight(w);
    return f;
}
void Theme::describe(QWidget *w, const QString &name, const QString &description) {
    w->setAccessibleName(name);
    w->setAccessibleDescription(description.isEmpty() ? name : description);
    w->setToolTip(description.isEmpty() ? name : description);
}
void Theme::polish(QWidget *root) {
    for (auto *b : root->findChildren<QPushButton *>()) {
        b->setMinimumHeight(40);
        b->setAutoDefault(true);
        b->setFocusPolicy(Qt::StrongFocus);
        if (b->accessibleName().isEmpty())
            describe(b, b->text());
    }
    for (auto *f : root->findChildren<QFormLayout *>()) {
        f->setRowWrapPolicy(QFormLayout::WrapLongRows);
        f->setVerticalSpacing(14);
        for (int r = 0; r < f->rowCount(); ++r) {
            auto *l = f->itemAt(r, QFormLayout::LabelRole);
            auto *v = f->itemAt(r, QFormLayout::FieldRole);
            if (l && v && l->widget() && v->widget())
                if (auto *label = qobject_cast<QLabel *>(l->widget())) {
                    label->setBuddy(v->widget());
                    if (v->widget()->accessibleName().isEmpty())
                        describe(v->widget(), label->text());
                }
        }
    }
    for (auto *w : root->findChildren<QWidget *>()) {
        if (qobject_cast<QLineEdit *>(w) || qobject_cast<QAbstractSpinBox *>(w) ||
            qobject_cast<QComboBox *>(w))
            w->setMinimumHeight(36);
        if (qobject_cast<QPlainTextEdit *>(w) || qobject_cast<QAbstractSpinBox *>(w))
            w->setFont(mono());
    }
}
QString Theme::stylesheet() {
    return R"QSS(
QMainWindow {background:#15191E;}
QLabel {background:transparent;}
QLabel#muted,QLabel[role="eyebrow"] {color:#AEB7C2;}
QLabel[role="heading"] {font-size:21px;font-weight:600;}
QLabel[role="badge"] {background:#20262D;border:1px solid #657282;border-radius:5px;padding:5px 10px;color:#AEB7C2;}
QLabel[role="value"] {font-size:20px;font-weight:600;}
QLabel[tone="success"] {color:#39C98A;} QLabel[tone="warning"]{color:#F0BC55;} QLabel[tone="error"]{color:#F05A63;}
QFrame[role="card"],QWidget[role="card"] {background:#20262D;border:1px solid #38414B;border-radius:8px;}
QGroupBox {background:#20262D;border:1px solid #38414B;border-radius:8px;margin-top:18px;padding:14px;}
QGroupBox::title {subcontrol-origin:margin;left:12px;color:#AEB7C2;}
QPushButton {background:#2B323B;color:#F3F5F7;border:1px solid #657282;border-radius:6px;padding:6px 14px;}
QPushButton:hover {background:#343D47;border-color:#FFAD5A;}
QPushButton:pressed {background:#15191E;border-color:#E87515;}
QPushButton:disabled {color:#8B96A3;background:#20262D;border-color:#38414B;}
QPushButton#primary {background:#FF8A24;color:#15191E;border-color:#FF8A24;font-weight:600;}
QPushButton#primary:hover {background:#FFAD5A;} QPushButton#primary:pressed {background:#E87515;}
QPushButton#primary:disabled {background:#53402E;color:#AEB7C2;border-color:#53402E;}
QPushButton#nav {background:transparent;border-color:transparent;color:#AEB7C2;}
QPushButton#nav:checked {background:#2B323B;color:#FFAD5A;border-bottom:3px solid #FF8A24;}
QPushButton[danger="true"] {color:#F05A63;}
QLineEdit,QSpinBox,QDoubleSpinBox,QComboBox,QDateEdit,QPlainTextEdit {background:#1B2026;color:#F3F5F7;border:1px solid #657282;border-radius:5px;padding:6px;selection-background-color:#FF8A24;selection-color:#15191E;}
QPushButton[keyboardFocus="true"]:focus,QLineEdit:focus,QSpinBox:focus,QDoubleSpinBox:focus,QComboBox:focus,QDateEdit:focus,QPlainTextEdit:focus,QTableWidget:focus {border:2px solid #FFAD5A;}
QPushButton#nav[keyboardFocus="true"]:focus,QPushButton#primary[keyboardFocus="true"]:focus {border:2px solid #FFAD5A;}
QCheckBox {spacing:8px;min-height:28px;border:2px solid transparent;} QCheckBox:focus {border:2px solid #FFAD5A;border-radius:3px;}
QCheckBox::indicator {width:18px;height:18px;}
QTableWidget {background:#20262D;alternate-background-color:#252C34;border:1px solid #38414B;border-radius:6px;gridline-color:#38414B;}
QTableWidget::item {padding:4px 8px;} QTableWidget::item:selected {background:#63401E;color:#F3F5F7;}
QHeaderView::section {background:#2B323B;color:#AEB7C2;padding:9px 8px;border:0;border-bottom:1px solid #38414B;}
QProgressBar {border:1px solid #657282;border-radius:5px;background:#15191E;color:#F3F5F7;text-align:center;min-height:28px;}
QProgressBar::chunk {background:#FF8A24;border-radius:4px;}
QScrollArea {border:0;background:transparent;}
QSplitter::handle {background:#38414B;} QSplitter::handle:hover {background:#FF8A24;}
QTabWidget::pane {border:0;}
QTabBar::tab {background:#20262D;color:#AEB7C2;padding:12px 22px;border-bottom:2px solid #38414B;}
QTabBar::tab:selected {color:#FFAD5A;border-bottom:2px solid #FF8A24;}
QTabBar::tab:focus {border:2px solid #FFAD5A;}
QToolTip {background:#2B323B;color:#F3F5F7;border:1px solid #657282;padding:8px;}
)QSS";
}
} // namespace fs::ui
