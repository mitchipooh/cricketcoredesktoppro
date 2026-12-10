#include "MainWindow.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char* argv[]) {
#ifdef _WIN32
    HANDLE singleInstMutex = CreateMutexW(nullptr, TRUE, L"Local\\CricketCoreDesktopPro_SingleInstance");
    if (singleInstMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleInstMutex);
        // Bring existing CricketCore Desktop Pro window to the front instead of spawning duplicate audio/video engines
        EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
            if (!IsWindowVisible(hwnd)) return TRUE;
            wchar_t title[256]{};
            GetWindowTextW(hwnd, title, 255);
            if (wcsstr(title, L"CricketCore") != nullptr || wcsstr(title, L"Cricket Core") != nullptr) {
                if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
                return FALSE;
            }
            return TRUE;
        }, 0);
        return 0;
    }
#endif

    QApplication app(argc, argv);
    app.setApplicationName("Cricket Core Desktop Pro");
    app.setOrganizationName("CricketCore");
    app.setStyle(QStyleFactory::create("Fusion"));

    QPalette dark;
    dark.setColor(QPalette::Window, QColor("#0F172A"));
    dark.setColor(QPalette::WindowText, QColor("#F8FAFC"));
    dark.setColor(QPalette::Base, QColor("#1E293B"));
    dark.setColor(QPalette::AlternateBase, QColor("#0F172A"));
    dark.setColor(QPalette::Text, QColor("#F8FAFC"));
    dark.setColor(QPalette::Button, QColor("#1E293B"));
    dark.setColor(QPalette::ButtonText, QColor("#F8FAFC"));
    dark.setColor(QPalette::Highlight, QColor("#10B981"));
    dark.setColor(QPalette::HighlightedText, QColor("#022C22"));
    app.setPalette(dark);

    app.setStyleSheet(
        "QDockWidget::title { background: #1E293B; color: #CBD5E1; padding: 6px; font-weight: 700; }"
        "QListWidget { background: #0B1120; border: 1px solid #1E293B; border-radius: 4px; }"
        "QStatusBar { background: #020617; color: #94A3B8; border-top: 1px solid #1E293B; }");

    MainWindow win;
    win.show();
    const int rc = app.exec();
#ifdef _WIN32
    if (singleInstMutex) {
        ReleaseMutex(singleInstMutex);
        CloseHandle(singleInstMutex);
    }
#endif
    return rc;
}
