#include "AuthDialog.h"
#include "PocketBaseSession.h"

#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

AuthDialog::AuthDialog(PocketBaseSession* session, QWidget* parent)
    : QDialog(parent), m_session(session) {
    setWindowTitle("Sign In — Cricket Core Desktop Pro");
    setMinimumWidth(400);

    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    layout->setContentsMargins(24, 24, 24, 24);

    auto* title = new QLabel("Cricket Core Desktop Pro");
    title->setStyleSheet("font-size: 18px; font-weight: 700; color: #F8FAFC;");
    layout->addWidget(title);

    auto* subtitle = new QLabel("Sign in with your CricketCore account (https://cricketcore.pro) to sync live matches and broadcast overlays.");
    subtitle->setWordWrap(true);
    subtitle->setStyleSheet("color: #94A3B8; font-size: 12px;");
    layout->addWidget(subtitle);

    m_googleBtn = new QPushButton("Continue with Google");
    m_googleBtn->setMinimumHeight(40);
    m_googleBtn->setStyleSheet(
        "QPushButton { background-color: #10B981; color: #022C22; font-weight: 700; border-radius: 6px; padding: 8px 16px; }"
        "QPushButton:hover { background-color: #34D399; }");
    layout->addWidget(m_googleBtn);

    auto* divider = new QLabel("— or sign in with email —");
    divider->setAlignment(Qt::AlignCenter);
    divider->setStyleSheet("color: #64748B; font-size: 11px;");
    layout->addWidget(divider);

    m_emailEdit = new QLineEdit();
    m_emailEdit->setPlaceholderText("Email address");
    m_emailEdit->setMinimumHeight(34);
    layout->addWidget(m_emailEdit);

    m_passwordEdit = new QLineEdit();
    m_passwordEdit->setPlaceholderText("Password");
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_passwordEdit->setMinimumHeight(34);
    layout->addWidget(m_passwordEdit);

    m_loginBtn = new QPushButton("Sign In with Email");
    m_loginBtn->setMinimumHeight(36);
    layout->addWidget(m_loginBtn);

    m_statusLabel = new QLabel("");
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setStyleSheet("color: #38BDF8; font-size: 12px;");
    layout->addWidget(m_statusLabel);

    connect(m_googleBtn, &QPushButton::clicked, this, [this]() {
        m_statusLabel->setStyleSheet("color: #38BDF8; font-size: 12px;");
        m_session->startGoogleOAuth();
    });

    connect(m_loginBtn, &QPushButton::clicked, this, [this]() {
        m_statusLabel->setStyleSheet("color: #38BDF8; font-size: 12px;");
        m_session->signInWithPassword(m_emailEdit->text(), m_passwordEdit->text());
    });

    connect(m_session, &PocketBaseSession::authStatusMessage, this, [this](const QString& msg) {
        m_statusLabel->setText(msg);
    });

    connect(m_session, &PocketBaseSession::authError, this, [this](const QString& err) {
        m_statusLabel->setStyleSheet("color: #F87171; font-size: 12px;");
        m_statusLabel->setText(err);
    });

    connect(m_session, &PocketBaseSession::authStateChanged, this, [this](bool ok, const QString&, const QString&) {
        if (ok) accept();
    });
}
