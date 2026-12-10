#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QPushButton;
class PocketBaseSession;

class AuthDialog : public QDialog {
    Q_OBJECT
public:
    explicit AuthDialog(PocketBaseSession* session, QWidget* parent = nullptr);

private:
    PocketBaseSession* m_session = nullptr;
    QLineEdit* m_emailEdit = nullptr;
    QLineEdit* m_passwordEdit = nullptr;
    QLabel* m_statusLabel = nullptr;
    QPushButton* m_googleBtn = nullptr;
    QPushButton* m_loginBtn = nullptr;
};
