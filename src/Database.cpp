#include "Database.h"
#include "Calibration.h"
#include "MultiViewEnrollment.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace fs {
namespace {
struct Statement {
    sqlite3 *db;
    sqlite3_stmt *q = nullptr;
    Statement(sqlite3 *d, const char *s) : db(d) {
        if (sqlite3_prepare_v2(db, s, -1, &q, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    ~Statement() {
        sqlite3_finalize(q);
    }
    void text(int i, const QString &s) {
        auto b = s.toUtf8();
        sqlite3_bind_text(q, i, b.constData(), int(b.size()), SQLITE_TRANSIENT);
    }
    void integer(int i, qint64 n) {
        sqlite3_bind_int64(q, i, n);
    }
    void real(int i, double n) {
        if (std::isfinite(n))
            sqlite3_bind_double(q, i, n);
        else
            sqlite3_bind_null(q, i);
    }
    void done() {
        if (sqlite3_step(q) != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    bool row() {
        int r = sqlite3_step(q);
        if (r == SQLITE_ROW)
            return true;
        if (r != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(db));
        return false;
    }
    QString str(int i) const {
        auto p = sqlite3_column_text(q, i);
        return p ? QString::fromUtf8(reinterpret_cast<const char *>(p)) : QString();
    }
};
} // namespace
void DatabaseManager::exec(const char *s) {
    char *err = nullptr;
    int rc = sqlite3_exec(db_, s, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string message = err ? err : "SQLite failure";
        sqlite3_free(err);
        throw std::runtime_error(message);
    }
}
DatabaseManager::DatabaseManager(const QString &path) {
    if (path != ":memory:")
        QDir().mkpath(QFileInfo(path).absolutePath());
    if (sqlite3_open_v2(path.toUtf8().constData(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        QString err = db_ ? sqlite3_errmsg(db_) : "SQLite open failure";
        sqlite3_close(db_);
        db_ = nullptr;
        throw std::runtime_error(err.toStdString());
    }
    try {
        sqlite3_busy_timeout(db_, 3000);
        exec("PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA secure_delete=ON;");
        exec(R"SQL(
 CREATE TABLE IF NOT EXISTS users(user_id INTEGER PRIMARY KEY,name TEXT NOT NULL,created_at TEXT NOT NULL,updated_at TEXT NOT NULL);
 CREATE TABLE IF NOT EXISTS face_embeddings(embedding_id INTEGER PRIMARY KEY,user_id INTEGER NOT NULL REFERENCES users ON DELETE CASCADE,embedding_data BLOB NOT NULL,model_name TEXT NOT NULL,model_version TEXT NOT NULL,embedding_dimension INTEGER NOT NULL,created_at TEXT NOT NULL);
 CREATE TABLE IF NOT EXISTS detection_events(event_id INTEGER PRIMARY KEY,session_id TEXT NOT NULL,track_id INTEGER NOT NULL,user_id INTEGER REFERENCES users ON DELETE SET NULL,recognition_status TEXT NOT NULL,first_seen_at TEXT NOT NULL,last_seen_at TEXT NOT NULL,similarity_score REAL,review_status TEXT NOT NULL,alert_triggered INTEGER NOT NULL);
 CREATE TABLE IF NOT EXISTS review_history(review_id INTEGER PRIMARY KEY,event_id INTEGER NOT NULL REFERENCES detection_events ON DELETE CASCADE,action TEXT NOT NULL,reviewed_at TEXT NOT NULL,note TEXT);
 CREATE TABLE IF NOT EXISTS recognition_settings(setting_id INTEGER PRIMARY KEY CHECK(setting_id=1),security_mode INTEGER,recognition_threshold REAL,min_face_size INTEGER,quality_threshold REAL,pose_yaw_limit REAL,pose_pitch_limit REAL,pose_roll_limit REAL,updated_at TEXT NOT NULL,config_json TEXT NOT NULL);
 CREATE TABLE IF NOT EXISTS evaluation_runs(evaluation_id INTEGER PRIMARY KEY,model_name TEXT,model_version TEXT,security_mode TEXT,threshold REAL,sample_count INTEGER,fpir REAL,fnir REAL,detection_miss_rate REAL,uncertain_rate REAL,created_at TEXT,dataset_version TEXT,report_json TEXT);
 CREATE INDEX IF NOT EXISTS events_time ON detection_events(first_seen_at DESC);
 CREATE INDEX IF NOT EXISTS embeddings_user ON face_embeddings(user_id);

 )SQL");
        bool hasAlert = false;
        {
            Statement columns(db_, "PRAGMA table_info(detection_events)");
            while (columns.row())
                if (columns.str(1) == "alerted_at")
                    hasAlert = true;
        }
        if (!hasAlert)
            exec("ALTER TABLE detection_events ADD COLUMN alerted_at TEXT");
        bool hasClosed = false;
        {
            Statement columns(db_, "PRAGMA table_info(detection_events)");
            while (columns.row())
                if (columns.str(1) == "closed_at")
                    hasClosed = true;
        }
        if (!hasClosed) {
            // SQLite online backup includes committed WAL contents; never copy a live .db alone.
            if (path != ":memory:") {
                sqlite3 *backupDb = nullptr;
                auto backupPath = path + ".before-event-v3-" +
                                  QDateTime::currentDateTimeUtc().toString("yyyyMMddHHmmsszzz") + ".bak";
                if (sqlite3_open(backupPath.toUtf8().constData(), &backupDb) != SQLITE_OK) {
                    sqlite3_close(backupDb);
                    throw std::runtime_error("Migration backup open failed");
                }
                auto backup = sqlite3_backup_init(backupDb, "main", db_, "main");
                int rc = backup ? sqlite3_backup_step(backup, -1) : SQLITE_ERROR;
                if (backup)
                    sqlite3_backup_finish(backup);
                sqlite3_close(backupDb);
                if (rc != SQLITE_DONE)
                    throw std::runtime_error("Migration backup failed");
            }
            exec("BEGIN IMMEDIATE; ALTER TABLE detection_events ADD COLUMN closed_at TEXT; "
                 "UPDATE detection_events SET closed_at=last_seen_at; COMMIT;");
        }
        exec("CREATE UNIQUE INDEX IF NOT EXISTS one_active_track ON detection_events(session_id,track_id) "
             "WHERE closed_at IS NULL;");
        bool hasViews = false;
        {
            Statement q(db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='embedding_views'");
            hasViews = q.row();
        }
        if (!hasViews) {
            if (path != ":memory:") {
                sqlite3 *dest = nullptr;
                auto backupPath = path + ".before-multiview-v4-" +
                                  QDateTime::currentDateTimeUtc().toString("yyyyMMddHHmmsszzz") + ".bak";
                int rc = sqlite3_open(backupPath.toUtf8().constData(), &dest);
                if (rc == SQLITE_OK) {
                    auto backup = sqlite3_backup_init(dest, "main", db_, "main");
                    rc = backup ? sqlite3_backup_step(backup, -1) : SQLITE_ERROR;
                    if (backup)
                        sqlite3_backup_finish(backup);
                }
                sqlite3_close(dest);
                if (rc != SQLITE_DONE)
                    throw std::runtime_error("Multi-view migration backup failed");
            }
            exec("BEGIN IMMEDIATE");
            try {
                exec("CREATE TABLE IF NOT EXISTS embedding_views("
                     "embedding_id INTEGER PRIMARY KEY REFERENCES face_embeddings ON DELETE CASCADE,"
                     "pose_category TEXT NOT NULL CHECK(pose_category IN "
                     "('FRONTAL','RIGHT_MILD','LEFT_MILD','RIGHT_MEDIUM','LEFT_MEDIUM','UP','DOWN')),"
                     "yaw_estimate REAL NOT NULL,pitch_estimate REAL NOT NULL,roll_estimate REAL NOT NULL,"
                     "pose_confidence REAL NOT NULL,quality_score REAL NOT NULL,enrollment_session_id TEXT "
                     "NOT NULL);"
                     "CREATE INDEX IF NOT EXISTS views_session ON embedding_views(enrollment_session_id);"
                     "PRAGMA user_version=4;");
                exec("COMMIT");
            } catch (...) {
                exec("ROLLBACK");
                throw;
            }
        }
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}
DatabaseManager::~DatabaseManager() {
    if (db_)
        sqlite3_close(db_);
}
Settings DatabaseManager::settings() const {
    Statement q(db_, "SELECT config_json FROM recognition_settings WHERE setting_id=1");
    return q.row() ? Settings::fromJson(QJsonDocument::fromJson(q.str(0).toUtf8()).object()) : Settings{};
}
void DatabaseManager::saveSettings(const Settings &s) {
    Statement q(db_, "INSERT OR REPLACE INTO recognition_settings VALUES(1,?,?,?,?,?,?,?,?,?)");
    q.integer(1, s.mode);
    q.real(2, s.threshold());
    q.integer(3, s.minSize);
    q.real(4, s.minSharpness);
    q.real(5, s.yawLimit);
    q.real(6, s.pitchLimit);
    q.real(7, s.rollLimit);
    q.text(8, utcNow());
    q.text(9, QString::fromUtf8(QJsonDocument(s.json()).toJson(QJsonDocument::Compact)));
    q.done();
}
std::vector<User> DatabaseManager::users(const QString &version) const {
    Statement q(db_, "SELECT user_id,name FROM users ORDER BY user_id");
    std::vector<User> out;
    while (q.row()) {
        User u;
        u.id = sqlite3_column_int64(q.q, 0);
        u.name = q.str(1);
        Statement e(
            db_, "SELECT "
                 "e.embedding_data,e.embedding_dimension,e.model_version,v.pose_category,v.yaw_estimate,v."
                 "pitch_estimate,v.roll_estimate,v.pose_confidence,v.quality_score,v.enrollment_session_id "
                 "FROM face_embeddings e LEFT JOIN embedding_views v ON v.embedding_id=e.embedding_id WHERE "
                 "e.user_id=? ORDER BY e.embedding_id");
        e.integer(1, u.id);
        while (e.row()) {
            if (!version.isEmpty() && e.str(2) != version)
                continue;
            int n = sqlite3_column_int(e.q, 1), bytes = sqlite3_column_bytes(e.q, 0);
            if (n != 512 || bytes != n * int(sizeof(float)))
                throw std::runtime_error("저장 특징 벡터 손상");
            Embedding v(n);
            std::memcpy(v.data(), sqlite3_column_blob(e.q, 0), bytes);
            if (!normalize(v))
                throw std::runtime_error("저장 특징 벡터 비정상");
            u.embeddings.push_back(std::move(v));
            ViewMetadata view;
            if (sqlite3_column_type(e.q, 3) != SQLITE_NULL) {
                view.category = e.str(3);
                view.yaw = sqlite3_column_double(e.q, 4);
                view.pitch = sqlite3_column_double(e.q, 5);
                view.roll = sqlite3_column_double(e.q, 6);
                view.confidence = sqlite3_column_double(e.q, 7);
                view.quality = sqlite3_column_double(e.q, 8);
                view.session = e.str(9);
            }
            u.views.push_back(view);
        }
        out.push_back(std::move(u));
    }
    return out;
}
qint64 DatabaseManager::addUser(const QString &name, const std::vector<Embedding> &es,
                                const QString &version) {
    if (name.trimmed().isEmpty() || es.size() != EnrollmentSampleCount)
        throw std::runtime_error("이름과 정확히 15개의 유효 특징 필요");
    for (auto e : es)
        if (e.size() != 512 || !normalize(e))
            throw std::runtime_error("특징 벡터 오류");
    exec("BEGIN IMMEDIATE");
    try {
        Statement u(db_, "INSERT INTO users(name,created_at,updated_at) VALUES(?,?,?)");
        u.text(1, name.trimmed());
        u.text(2, utcNow());
        u.text(3, utcNow());
        u.done();
        qint64 id = sqlite3_last_insert_rowid(db_);
        for (auto &e : es) {
            Statement q(db_, "INSERT INTO "
                             "face_embeddings(user_id,embedding_data,model_name,model_version,embedding_"
                             "dimension,created_at) VALUES(?,?,'buffalo_l/w600k_r50',?,512,?)");
            q.integer(1, id);
            sqlite3_bind_blob(q.q, 2, e.data(), int(e.size() * sizeof(float)), SQLITE_TRANSIENT);
            q.text(3, version);
            q.text(4, utcNow());
            q.done();
        }
        {
            Statement verify(db_, "SELECT embedding_data,embedding_dimension,model_version FROM "
                                  "face_embeddings WHERE user_id=? ORDER BY embedding_id");
            verify.integer(1, id);
            size_t count = 0;
            while (verify.row()) {
                if (count >= es.size() || sqlite3_column_int(verify.q, 1) != 512 ||
                    verify.str(2) != version || sqlite3_column_bytes(verify.q, 0) != 2048 ||
                    std::memcmp(sqlite3_column_blob(verify.q, 0), es[count].data(), 2048) != 0)
                    throw std::runtime_error("등록 저장/재조회 검증 실패 — 트랜잭션 취소");
                ++count;
            }
            if (count != EnrollmentSampleCount)
                throw std::runtime_error("등록 특징 개수 불일치");
        }
        exec("COMMIT");
        return id;
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
qint64 DatabaseManager::addMultiViewUser(const QString &name, const std::vector<ViewSample> &samples,
                                         const QString &version, qint64 existingId) {
    if (name.trimmed().isEmpty() || version.isEmpty() || samples.size() != MultiViewSampleCount ||
        existingId < 0)
        throw std::runtime_error("이름, 모델 버전과 22개 방향 샘플이 필요합니다.");
    std::array<int, 7> counts{};
    QString session = samples.front().view.session;
    if (session.isEmpty())
        throw std::runtime_error("등록 세션 누락");
    for (auto &sample : samples) {
        auto e = sample.embedding;
        auto &v = sample.view;
        double norm = 0;
        for (auto f : e)
            norm += double(f) * f;
        int b = -1;
        for (int i = 0; i < 7; ++i)
            if (v.category == MultiViewCollector::category(i))
                b = i;
        EnrollmentPose pose;
        pose.reliable = true;
        pose.yaw = v.yaw;
        pose.pitch = v.pitch;
        pose.roll = v.roll;
        if (e.size() != 512 || !normalize(e) || std::abs(norm - 1) > 1e-4 || b < 0 || !std::isfinite(v.yaw) ||
            !std::isfinite(v.pitch) || !std::isfinite(v.roll) || MultiViewCollector::bucket(pose) != b ||
            !std::isfinite(v.confidence) || !std::isfinite(v.quality) || v.confidence < 0 ||
            v.confidence > 1 || v.quality < 0 || v.quality > 1 || v.session != session)
            throw std::runtime_error("다중 시점 특징/방향 정보 오류");
        ++counts[b];
    }
    if (counts != MultiViewCollector::targets)
        throw std::runtime_error("방향별 샘플 개수 불일치");
    exec("BEGIN IMMEDIATE");
    try {
        {
            Statement q(db_, "SELECT 1 FROM embedding_views WHERE enrollment_session_id=? LIMIT 1");
            q.text(1, session);
            if (q.row())
                throw std::runtime_error("이미 저장한 등록 세션");
        }
        qint64 id = existingId;
        if (id) {
            Statement q(db_, "SELECT name FROM users WHERE user_id=?");
            q.integer(1, id);
            if (!q.row() || q.str(0) != name.trimmed())
                throw std::runtime_error("갱신 대상 사용자 확인 실패");
        } else {
            Statement q(db_, "INSERT INTO users(name,created_at,updated_at) VALUES(?,?,?)");
            q.text(1, name.trimmed());
            q.text(2, utcNow());
            q.text(3, utcNow());
            q.done();
            id = sqlite3_last_insert_rowid(db_);
        }
        for (auto &sample : samples) {
            Statement q(db_, "INSERT INTO "
                             "face_embeddings(user_id,embedding_data,model_name,model_version,embedding_"
                             "dimension,created_at) VALUES(?,?,'buffalo_l/w600k_r50',?,512,?)");
            q.integer(1, id);
            sqlite3_bind_blob(q.q, 2, sample.embedding.data(), 2048, SQLITE_TRANSIENT);
            q.text(3, version);
            q.text(4, utcNow());
            q.done();
            auto eid = sqlite3_last_insert_rowid(db_);
            Statement v(db_, "INSERT INTO embedding_views VALUES(?,?,?,?,?,?,?,?)");
            v.integer(1, eid);
            v.text(2, sample.view.category);
            v.real(3, sample.view.yaw);
            v.real(4, sample.view.pitch);
            v.real(5, sample.view.roll);
            v.real(6, sample.view.confidence);
            v.real(7, sample.view.quality);
            v.text(8, session);
            v.done();
            Statement verify(db_, "SELECT embedding_data,embedding_dimension,model_version FROM "
                                  "face_embeddings WHERE embedding_id=?");
            verify.integer(1, eid);
            if (!verify.row() || sqlite3_column_bytes(verify.q, 0) != 2048 ||
                sqlite3_column_int(verify.q, 1) != 512 || verify.str(2) != version ||
                std::memcmp(sqlite3_column_blob(verify.q, 0), sample.embedding.data(), 2048))
                throw std::runtime_error("저장/재조회 불일치");
        }
        {
            Statement q(db_, "UPDATE users SET updated_at=? WHERE user_id=?");
            q.text(1, utcNow());
            q.integer(2, id);
            q.done();
        }
        exec("COMMIT");
        return id;
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
void DatabaseManager::deleteUser(qint64 id) {
    exec("BEGIN IMMEDIATE");
    try {
        Statement q(db_, "DELETE FROM users WHERE user_id=?");
        q.integer(1, id);
        q.done(); // FK CASCADE embeddings; SET NULL historical event user.
        exec("COMMIT");
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
void DatabaseManager::deleteEvents(const std::vector<qint64> &ids, bool all) {
    exec("BEGIN IMMEDIATE");
    try {
        if (all)
            exec("DELETE FROM detection_events");
        else
            for (auto id : ids) {
                if (id <= 0)
                    throw std::runtime_error("유효하지 않은 이벤트 ID");
                Statement q(db_, "DELETE FROM detection_events WHERE event_id=?");
                q.integer(1, id);
                q.done();
            }
        // review_history cascades; users/embeddings/tracking are untouched.
        exec("COMMIT");
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
void DatabaseManager::purge() {
    exec("BEGIN IMMEDIATE");
    try {
        exec("DELETE FROM review_history; DELETE FROM detection_events; DELETE FROM face_embeddings; "
             "DELETE FROM users; DELETE FROM evaluation_runs; DELETE FROM recognition_settings;");
        exec("COMMIT");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
    // Deletion has committed. Optional compaction must not report a failed deletion or
    // leave a transaction open if another connection currently holds a read snapshot.
    sqlite3_exec(db_, "PRAGMA wal_checkpoint(TRUNCATE); VACUUM;", nullptr, nullptr, nullptr);
}
void DatabaseManager::saveEvent(Event &e) {
    exec("BEGIN IMMEDIATE");
    const auto previousId = e.id;
    try {
        if (!e.id) {
            Statement q(db_,
                        "INSERT INTO "
                        "detection_events(session_id,track_id,user_id,recognition_status,first_seen_at,last_"
                        "seen_at,similarity_score,review_status,alert_triggered) VALUES(?,?,(SELECT user_id "
                        "FROM users WHERE user_id=?),?,?,?,?,?,?) "
                        "ON CONFLICT(session_id,track_id) WHERE closed_at IS NULL DO NOTHING");
            q.text(1, e.session);
            q.integer(2, e.trackId);
            if (e.userId)
                q.integer(3, e.userId);
            else
                sqlite3_bind_null(q.q, 3);
            q.text(4, statusKey(e.status));
            q.text(5, e.firstSeen);
            q.text(6, e.lastSeen);
            q.real(7, e.similarity);
            q.text(8, e.status == Status::Unknown ? "pending" : "normal");
            q.integer(9, e.alert);
            q.done();
            Statement existing(db_, "SELECT event_id FROM detection_events WHERE session_id=? AND track_id=? "
                                    "AND closed_at IS NULL");
            existing.text(1, e.session);
            existing.integer(2, e.trackId);
            if (!existing.row())
                throw std::runtime_error("Active event missing");
            e.id = sqlite3_column_int64(existing.q, 0);
        }
        {
            Statement q(db_, "UPDATE detection_events SET "
                             "last_seen_at=?,similarity_score=?,alert_triggered=MAX(alert_triggered,?), "
                             "recognition_status=?,user_id=(SELECT user_id FROM users WHERE "
                             "user_id=?),closed_at=?,review_status=CASE WHEN "
                             "review_status='reviewed' THEN 'reviewed' "
                             "WHEN ?='unknown' OR alert_triggered=1 THEN 'pending' ELSE 'normal' END WHERE "
                             "event_id=? AND session_id=? AND track_id=?");
            q.text(1, e.lastSeen);
            q.real(2, e.similarity);
            q.integer(3, e.alert);
            q.text(4, statusKey(e.status));
            if (e.userId)
                q.integer(5, e.userId);
            else
                sqlite3_bind_null(q.q, 5);
            if (e.closedAt.isEmpty())
                sqlite3_bind_null(q.q, 6);
            else
                q.text(6, e.closedAt);
            q.text(7, statusKey(e.status));
            q.integer(8, e.id);
            q.text(9, e.session);
            q.integer(10, e.trackId);
            // Deleted active rows remain absent. Never reset e.id or INSERT again.
            // session/track also guard a SQLite rowid reused by a different event.
            q.done();
        }
        if (!e.alertAt.isEmpty()) {
            Statement q(
                db_,
                "UPDATE detection_events SET alerted_at=? WHERE event_id=? AND session_id=? AND track_id=?");
            q.text(1, e.alertAt);
            q.integer(2, e.id);
            q.text(3, e.session);
            q.integer(4, e.trackId);
            q.done();
        }
        exec("COMMIT");
    } catch (...) {
        e.id = previousId;
        exec("ROLLBACK");
        throw;
    }
}
std::vector<Event> DatabaseManager::events(const QString &date, const QString &status) const {
    Statement q(
        db_, "SELECT "
             "e.event_id,e.track_id,e.user_id,e.recognition_status,e.first_seen_at,e.last_seen_at,e."
             "similarity_score,e.review_status,e.alert_triggered,COALESCE(u.name,''),e.session_id,e."
             "alerted_at,e.closed_at FROM detection_events e LEFT JOIN users u ON u.user_id=e.user_id WHERE "
             "(?='' OR date(e.first_seen_at,'localtime')=?) AND (?='' OR e.recognition_status=? OR "
             "(?='pending' AND e.review_status='pending')) "
             "ORDER BY e.event_id DESC LIMIT 10000");
    q.text(1, date);
    q.text(2, date);
    q.text(3, status);
    q.text(4, status);
    q.text(5, status);
    std::vector<Event> out;
    while (q.row()) {
        Event e;
        e.id = sqlite3_column_int64(q.q, 0);
        e.trackId = sqlite3_column_int(q.q, 1);
        e.userId = sqlite3_column_int64(q.q, 2);
        e.status = q.str(3) == "registered" ? Status::Registered
                   : q.str(3) == "unknown"  ? Status::Unknown
                                            : Status::Uncertain;
        e.firstSeen = q.str(4);
        e.lastSeen = q.str(5);
        e.similarity = sqlite3_column_type(q.q, 6) == SQLITE_NULL ? NAN : sqlite3_column_double(q.q, 6);
        e.review = q.str(7);
        e.alert = sqlite3_column_int(q.q, 8) != 0;
        e.name = q.str(9);
        e.session = q.str(10);
        e.alertAt = q.str(11);
        e.closedAt = q.str(12);
        out.push_back(e);
    }
    return out;
}
void DatabaseManager::review(qint64 id, const QString &note) {
    exec("BEGIN IMMEDIATE");
    try {
        Statement q(db_, "UPDATE detection_events SET review_status='reviewed' WHERE event_id=? AND "
                         "review_status='pending'");
        q.integer(1, id);
        q.done();
        if (sqlite3_changes(db_) != 1)
            throw std::runtime_error("검토할 미등록 이벤트 없음");
        Statement h(db_,
                    "INSERT INTO review_history(event_id,action,reviewed_at,note) VALUES(?,'reviewed',?,?)");
        h.integer(1, id);
        h.text(2, utcNow());
        h.text(3, note);
        h.done();
        exec("COMMIT");
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
void DatabaseManager::saveEvaluation(const QJsonObject &o) {
    QJsonArray modes = o["modes"].toArray();
    if (modes.isEmpty())
        modes.append(QJsonObject{{"mode", "event"}});
    for (auto v : modes) {
        auto m = v.toObject();
        Statement q(db_, "INSERT INTO "
                         "evaluation_runs(model_name,model_version,security_mode,threshold,sample_count,fpir,"
                         "fnir,detection_miss_rate,uncertain_rate,created_at,dataset_version,report_json) "
                         "VALUES('buffalo_l/w600k_r50',?,?,?,?,?,?,?,?,?,?,?)");
        q.text(1, o["model_version"].toString());
        q.text(2, m["mode"].toString());
        q.real(3, m["threshold"].toDouble(NAN));
        q.integer(4, o["sample_count"].toInt());
        q.real(5, m["fpir"].toObject()["rate"].toDouble(NAN));
        q.real(6, m["fnir"].toObject()["rate"].toDouble(NAN));
        q.real(7, m["detection_miss"].toObject()["rate"].toDouble(NAN));
        q.real(8, m["uncertain"].toObject()["rate"].toDouble(NAN));
        q.text(9, utcNow());
        q.text(10, o["dataset_version"].toString());
        q.text(11, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
        q.done();
    }
}
QJsonArray DatabaseManager::evaluations() const {
    Statement q(
        db_, "SELECT report_json FROM evaluation_runs WHERE COALESCE(json_extract(report_json,'$.kind'),'') "
             "<> 'camera_case' GROUP BY report_json ORDER BY "
             "MAX(evaluation_id) DESC LIMIT 100");
    QJsonArray a;
    while (q.row()) {
        auto o = QJsonDocument::fromJson(q.str(0).toUtf8()).object();
        if (o["kind"] != "camera_case")
            a.append(o);
    }
    return a;
}
QJsonArray DatabaseManager::cameraCases() const {
    Statement q(db_,
                "SELECT report_json FROM evaluation_runs WHERE security_mode='event' ORDER BY evaluation_id");
    QJsonArray out;
    while (q.row()) {
        auto o = QJsonDocument::fromJson(q.str(0).toUtf8()).object();
        if (o["kind"] == "camera_case")
            out.append(o);
    }
    return out;
}
void DatabaseManager::saveCameraCase(const QJsonObject &o) {
    if (o["kind"] != "camera_case")
        throw std::runtime_error("카메라 측정 사례 형식 오류");
    exec("BEGIN IMMEDIATE");
    try {
        auto gallery = users(o["model_version"].toString());
        CameraCalibration::validateLabel(o, gallery);
        if (galleryHash(gallery) != o["gallery_sha256"].toString())
            throw std::runtime_error("측정 후 등록 목록 변경 — 오래된 사례 저장 취소");
        CameraCalibration::validateAppend(o, cameraCases());
        saveEvaluation(o);
        exec("COMMIT");
    } catch (...) {
        exec("ROLLBACK");
        throw;
    }
}
QString csvCell(QString s) {
    if (!s.isEmpty() && QString("=+-@\t\r").contains(s.front()))
        s.prepend('\'');
    s.replace('"', "\"\"");
    return '"' + s + '"';
}
void exportEventsCsv(const QString &path, const std::vector<Event> &es) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        throw std::runtime_error("CSV 파일 열기 실패");
    f.write("\xEF\xBB\xBF");
    f.write("event_id,session,track_id,status,name,first_seen_utc,last_seen_utc,similarity,review,alert,"
            "alerted_at_utc,closed_at_utc,duration_seconds\r\n");
    for (auto &e : es) {
        QStringList r{QString::number(e.id),
                      e.session,
                      QString::number(e.trackId),
                      statusKey(e.status),
                      e.name,
                      e.firstSeen,
                      e.lastSeen,
                      std::isfinite(e.similarity) ? QString::number(e.similarity, 'f', 6) : "",
                      e.review,
                      e.alert ? "1" : "0",
                      e.alertAt,
                      e.closedAt,
                      QString::number(std::max<qint64>(
                          0, QDateTime::fromString(e.firstSeen, Qt::ISODateWithMs)
                                 .secsTo(QDateTime::fromString(e.lastSeen, Qt::ISODateWithMs))))};
        for (auto &x : r)
            x = csvCell(x);
        f.write((r.join(',') + "\r\n").toUtf8());
    }
    if (!f.commit())
        throw std::runtime_error("CSV 저장 실패");
}
} // namespace fs
