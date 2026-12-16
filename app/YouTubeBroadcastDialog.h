#pragma once
#include <QDialog>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTcpServer>
#include <functional>
class QUrlQuery;
class QLabel;
class QListWidget;
class QPushButton;
class QTimer;

class YouTubeBroadcastDialog : public QDialog {
public:
    explicit YouTubeBroadcastDialog(QWidget* parent = nullptr);
    QString broadcastId, broadcastTitle, ingestionUrl, streamKey;
private:
    void signIn();
    bool loadOAuthClientConfig();
    void tryRestoreSession();
    void refreshAccessToken(const QString& refreshToken);
    void saveSession(const QString& accessToken, const QString& refreshToken, int expiresInSec);
    void loadBroadcasts(const QString& page = {});
    void loadBroadcastsForStatus(const QString& statusFilter, const QString& page = {});
    void selectBroadcast();
    void fail(const QString& message);
    void get(const QString& resource, const QUrlQuery& query, std::function<void(QJsonObject)> done);
    QNetworkAccessManager network;
    QTcpServer callback;
    QString clientId, clientSecret, verifier, state, redirect, token, refreshToken;
    QLabel* status;
    QListWidget* broadcasts;
    QPushButton *login, *refresh, *use;
    QTimer* authTimer;
};
