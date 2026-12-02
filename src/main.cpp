#include "MainWindow.h"
#include <QApplication>
#include <QButtonGroup>
#include <QScrollArea>
#include <QScrollBar>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#endif
namespace {
void protectDirectory(const QString &path) {
    if (!QDir().mkpath(path))
        throw std::runtime_error("데이터 폴더 생성 실패");
#ifdef _WIN32
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        throw std::runtime_error("사용자 접근 토큰 조회 실패");
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::vector<char> buffer(needed);
    if (!GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed)) {
        CloseHandle(token);
        throw std::runtime_error("사용자 SID 조회 실패");
    }
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &sid))
        throw std::runtime_error("SID 변환 실패");
    std::wstring descriptor = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + std::wstring(sid) + L")";
    LocalFree(sid);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(descriptor.c_str(), SDDL_REVISION_1, &sd,
                                                              nullptr))
        throw std::runtime_error("접근 제어 설정 실패");
    bool ok = SetFileSecurityW(path.toStdWString().c_str(),
                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd);
    LocalFree(sd);
    if (!ok)
        throw std::runtime_error("데이터 폴더 ACL 적용 실패");
#endif
}
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("FaceSecurity");
    app.setApplicationVersion(fs::AppVersion);
    app.setOrganizationName("CVLab");
    qRegisterMetaType<fs::FramePacket>();
    qRegisterMetaType<fs::Settings>();
    qRegisterMetaType<fs::Event>();
    QCommandLineParser parser;
    parser.setApplicationDescription("Offline C++ face recognition research console");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"models", "Model directory", "path",
                      QDir(QCoreApplication::applicationDirPath()).filePath("models")});
    parser.addOption({"db", "Database path (default: protected LocalAppData)", "path"});
    parser.addOption({"smoke", "UI-only smoke test; isolated temporary DB and screenshot, no camera", "png"});
    parser.addOption(
        {"smoke-page", "UI smoke page index: 0 monitoring, 1 registration, 4 settings", "index", "0"});
    parser.process(app);
    QTemporaryDir temp;
    QString db = parser.value("db");
    if (parser.isSet("smoke"))
        db = temp.filePath("smoke.db");
    else if (db.isEmpty())
        db = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                 .filePath("face-security.db");
    try {
        // Never rewrite permissions on an arbitrary existing --db parent directory.
        if (!parser.isSet("db") || parser.isSet("smoke"))
            protectDirectory(QFileInfo(db).absolutePath());
        else if (!QDir().mkpath(QFileInfo(db).absolutePath()))
            throw std::runtime_error("사용자 지정 DB 폴더 생성 실패");
        fs::MainWindow window(db, parser.value("models"));
        window.show();
        if (!parser.isSet("smoke"))
            QTimer::singleShot(0, &window, &fs::MainWindow::initialize);
        if (parser.isSet("smoke")) {
            int page = std::clamp(parser.value("smoke-page").toInt(), 0, 5);
            auto *navigation = window.findChild<QButtonGroup *>();
            if (navigation && navigation->button(page))
                navigation->button(page)->click();
            if (page == 4)
                QTimer::singleShot(250, &window, [&window] {
                    auto *pages = window.findChild<QStackedWidget *>();
                    if (pages)
                        if (auto *scroll = pages->currentWidget()->findChild<QScrollArea *>())
                            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                });
            QTimer::singleShot(1000, &app, [&] {
                bool ok = window.grab().save(parser.value("smoke"));
                app.exit(ok ? 0 : 3);
            });
        }
        return app.exec();
    } catch (const std::exception &e) {
        QMessageBox::critical(nullptr, "시스템 초기화 실패", QString::fromUtf8(e.what()));
        return 1;
    }
}
