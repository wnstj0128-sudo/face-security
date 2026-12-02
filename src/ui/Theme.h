#pragma once
#include <QFont>
#include <QString>
class QWidget;
namespace fs::ui {
class Theme {
  public:
    static void initialize();
    static QFont body(int px = 14, QFont::Weight weight = QFont::Normal);
    static QFont mono(int px = 13, QFont::Weight weight = QFont::Normal);
    static QString stylesheet();
    static void describe(QWidget *, const QString &name, const QString &description = {});
    static void polish(QWidget *);
};
} // namespace fs::ui
