#pragma once
#include "Types.h"
#include <QJsonArray>
#include <sqlite3.h>
namespace fs {
class DatabaseManager {
    sqlite3 *db_ = nullptr;
    void exec(const char *sql);

  public:
    explicit DatabaseManager(const QString &path);
    ~DatabaseManager();
    DatabaseManager(const DatabaseManager &) = delete;
    DatabaseManager &operator=(const DatabaseManager &) = delete;
    Settings settings() const;
    void saveSettings(const Settings &);
    std::vector<User> users(const QString &version = {}) const;
    qint64 addUser(const QString &name, const std::vector<Embedding> &, const QString &version);
    qint64 addMultiViewUser(const QString &, const std::vector<ViewSample> &, const QString &,
                            qint64 existingId = 0);
    void deleteUser(qint64);
    void purge();
    void saveEvent(Event &);
    std::vector<Event> events(const QString &date = {}, const QString &status = {}) const;
    void deleteEvents(const std::vector<qint64> &ids, bool all = false);
    void review(qint64, const QString &note);
    void saveEvaluation(const QJsonObject &);
    QJsonArray evaluations() const;
    QJsonArray cameraCases() const;
    void saveCameraCase(const QJsonObject &);
};
QString csvCell(QString s);
void exportEventsCsv(const QString &path, const std::vector<Event> &);
} // namespace fs
