#include "YouTubeBroadcastDialog.h"
#include <QUrlQuery>
#include <QBoxLayout>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QNetworkReply>
#include <QPushButton>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

YouTubeBroadcastDialog::YouTubeBroadcastDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Select scheduled YouTube live stream");
    resize(680, 460);
    auto* layout = new QVBoxLayout(this);
    auto* help = new QLabel("Sign in to your YouTube channel to select a scheduled or active live stream.");
    help->setWordWrap(true);
    layout->addWidget(help);
    login = new QPushButton("Sign in to YouTube");
    refresh = new QPushButton("Refresh scheduled streams");
    refresh->setEnabled(false);
    layout->addWidget(login);
    layout->addWidget(refresh);
    broadcasts = new QListWidget;
    layout->addWidget(broadcasts);
    status = new QLabel("Read-only access. Sign-in lasts until this picker is closed.");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    auto* row = new QHBoxLayout;
    use = new QPushButton("Use selected stream");
    use->setEnabled(false);
    auto* cancel = new QPushButton("Cancel");
    row->addWidget(use);
    row->addWidget(cancel);
    layout->addLayout(row);
    authTimer = new QTimer(this);
    authTimer->setSingleShot(true);
    connect(authTimer, &QTimer::timeout, this, [this] { callback.close(); fail("Sign-in timed out. Please try again."); });
    connect(login, &QPushButton::clicked, this, &YouTubeBroadcastDialog::signIn);
    connect(refresh, &QPushButton::clicked, this, [this] { loadBroadcasts(); });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(use, &QPushButton::clicked, this, &YouTubeBroadcastDialog::selectBroadcast);
    connect(broadcasts, &QListWidget::currentRowChanged, this, [this](int row) { use->setEnabled(row >= 0 && refresh->isEnabled()); });
    connect(&callback, &QTcpServer::newConnection, this, [this] {
        while (callback.hasPendingConnections()) {
            auto* socket = callback.nextPendingConnection();
            socket->setParent(this);
            QTimer::singleShot(10000, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                QByteArray bytes = socket->property("request").toByteArray() + socket->readAll();
                if (bytes.size() > 16384) { socket->disconnectFromHost(); return; }
                socket->setProperty("request", bytes);
                if (!bytes.contains("\r\n\r\n")) return;
                if (socket->property("handled").toBool()) return;
                socket->setProperty("handled", true);
                const auto parts = bytes.left(bytes.indexOf("\r\n")).split(' ');
                const QUrl url = QUrl::fromEncoded(parts.value(1));
                const QUrlQuery query(url);
                const bool valid = parts.value(0) == "GET" && url.path() == "/oauth2callback" && !state.isEmpty() && query.queryItemValue("state") == state;
                socket->write(valid ? "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nReturn to CricketCore Desktop Pro. You can close this tab."
                                    : "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nInvalid callback.");
                socket->disconnectFromHost();
                if (!valid) return;
                callback.close();
                authTimer->stop();
                state.clear();
                const QString code = query.queryItemValue("code");
                if (code.isEmpty()) { fail("YouTube sign-in was declined. Please try again."); return; }
                QUrlQuery body;
                body.addQueryItem("client_id", clientId);
                body.addQueryItem("client_secret", clientSecret);
                body.addQueryItem("code", code);
                body.addQueryItem("code_verifier", verifier);
                body.addQueryItem("redirect_uri", redirect);
                body.addQueryItem("grant_type", "authorization_code");
                QNetworkRequest req(QUrl("https://oauth2.googleapis.com/token"));
                req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
                req.setTransferTimeout(30000);
                auto* reply = network.post(req, body.query(QUrl::FullyEncoded).toUtf8());
                connect(reply, &QNetworkReply::finished, this, [this, reply] {
                    const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
                    const bool ok = reply->error() == QNetworkReply::NoError;
                    reply->deleteLater();
                    token = obj.value("access_token").toString();
                    verifier.clear();
                    clientSecret.clear();
                    if (!ok || token.isEmpty()) { fail("Google sign-in failed. Check the Desktop app credentials and consent screen configuration."); return; }
                    login->setEnabled(false);
                    loadBroadcasts();
                });
            });
        }
    });
}

void YouTubeBroadcastDialog::fail(const QString& message) {
    status->setText(message);
    login->setEnabled(true);
    refresh->setEnabled(!token.isEmpty());
    use->setEnabled(false);
}

void YouTubeBroadcastDialog::signIn() {
    clientId = qEnvironmentVariable("CRICKETCORE_YOUTUBE_CLIENT_ID").trimmed();
    clientSecret = qEnvironmentVariable("CRICKETCORE_YOUTUBE_CLIENT_SECRET").trimmed();
    if (clientId.isEmpty() || clientSecret.isEmpty()) {
        const QStringList candidates = {
            QDir(QCoreApplication::applicationDirPath()).filePath("cricketcore-desktop-youtube-oauth.json"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("cricketcore-desktop-youtube-oauth.json"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)).filePath("cricketcore-desktop-youtube-oauth.json"),
        };
        for (const QString& path : candidates) {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) continue;
            const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
            const QJsonObject obj = root.contains("installed") ? root.value("installed").toObject() : root;
            const QString id = obj.value("client_id").toString().trimmed();
            const QString secret = obj.value("client_secret").toString().trimmed();
            if (!id.isEmpty() && !secret.isEmpty()) {
                clientId = id;
                clientSecret = secret;
                break;
            }
        }
    }
    if (clientId.isEmpty() || clientSecret.isEmpty()) {
        fail("YouTube OAuth config not found. Place cricketcore-desktop-youtube-oauth.json next to the app or on your Desktop.");
        return;
    }
    token.clear();
    broadcasts->clear();
    refresh->setEnabled(false);
    use->setEnabled(false);
    callback.close();
    if (!callback.listen(QHostAddress::LocalHost, 0)) { fail("Cannot open the local Google sign-in callback port."); return; }
    verifier = QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128);
    state = QUuid::createUuid().toString(QUuid::Id128);
    redirect = QString("http://127.0.0.1:%1/oauth2callback").arg(callback.serverPort());
    QUrl url("https://accounts.google.com/o/oauth2/v2/auth");
    QUrlQuery query;
    query.addQueryItem("client_id", clientId);
    query.addQueryItem("redirect_uri", redirect);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("scope", "https://www.googleapis.com/auth/youtube.readonly");
    query.addQueryItem("state", state);
    query.addQueryItem("code_challenge", QString::fromLatin1(QCryptographicHash::hash(verifier.toUtf8(), QCryptographicHash::Sha256).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)));
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("prompt", "select_account");
    url.setQuery(query);
    login->setEnabled(false);
    status->setText("Complete Google sign-in in your browser. Waiting up to 3 minutes...");
    authTimer->start(180000);
    if (!QDesktopServices::openUrl(url)) { authTimer->stop(); callback.close(); fail("Cannot open the browser for Google sign-in."); }
}

void YouTubeBroadcastDialog::get(const QString& resource, const QUrlQuery& query, std::function<void(QJsonObject)> done) {
    QUrl url("https://www.googleapis.com/youtube/v3/" + resource);
    url.setQuery(query);
    QNetworkRequest req(url);
    req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    req.setTransferTimeout(30000);
    auto* reply = network.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && doc.isObject();
        reply->deleteLater();
        if (!ok) {
            if (code == 401) token.clear();
            fail(code == 401 ? "YouTube session expired. Sign in again." : QString("YouTube request failed (%1). Check that YouTube Data API v3 and live streaming are enabled and that this account has channel access.").arg(code));
            return;
        }
        done(doc.object());
    });
}

void YouTubeBroadcastDialog::loadBroadcasts(const QString& page) {
    if (page.isEmpty()) broadcasts->clear();
    refresh->setEnabled(false);
    login->setEnabled(false);
    use->setEnabled(false);
    status->setText("Loading scheduled broadcasts...");
    QUrlQuery query;
    query.addQueryItem("part", "snippet,contentDetails,status");
    query.addQueryItem("broadcastStatus", "upcoming");
    query.addQueryItem("maxResults", "50");
    if (!page.isEmpty()) query.addQueryItem("pageToken", page);
    get("liveBroadcasts", query, [this](QJsonObject obj) {
        for (const auto& entry : obj.value("items").toArray()) {
            const auto broadcast = entry.toObject();
            const auto snippet = broadcast.value("snippet").toObject();
            const auto date = QDateTime::fromString(snippet.value("scheduledStartTime").toString(), Qt::ISODate);
            auto* item = new QListWidgetItem(snippet.value("title").toString() + " — " + (date.isValid() ? date.toLocalTime().toString("yyyy-MM-dd HH:mm t") : "Time not set"), broadcasts);
            item->setData(Qt::UserRole, broadcast);
            item->setToolTip("https://www.youtube.com/watch?v=" + broadcast.value("id").toString());
        }
        const QString next = obj.value("nextPageToken").toString();
        if (!next.isEmpty()) { loadBroadcasts(next); return; }
        refresh->setEnabled(true);
        use->setEnabled(broadcasts->currentRow() >= 0);
        status->setText(broadcasts->count() ? "Select a scheduled broadcast. Its existing bound stream must be configured in YouTube Studio." : "No scheduled broadcasts found. Schedule one in YouTube Studio, then refresh.");
    });
}

void YouTubeBroadcastDialog::selectBroadcast() {
    auto* item = broadcasts->currentItem();
    if (!item) return;
    const auto broadcast = item->data(Qt::UserRole).toJsonObject();
    const QString bound = broadcast.value("contentDetails").toObject().value("boundStreamId").toString();
    if (bound.isEmpty()) { fail("This broadcast has no bound encoder stream. Configure its stream key in YouTube Studio, then refresh."); return; }
    broadcastId = broadcast.value("id").toString();
    broadcastTitle = broadcast.value("snippet").toObject().value("title").toString();
    use->setEnabled(false);
    refresh->setEnabled(false);
    QUrlQuery query;
    query.addQueryItem("part", "cdn");
    query.addQueryItem("id", bound);
    get("liveStreams", query, [this](QJsonObject obj) {
        const auto items = obj.value("items").toArray();
        const auto cdn = items.isEmpty() ? QJsonObject{} : items.first().toObject().value("cdn").toObject();
        const auto info = cdn.value("ingestionInfo").toObject();
        ingestionUrl = info.value("rtmpsIngestionAddress").toString();
        if (ingestionUrl.isEmpty()) ingestionUrl = info.value("ingestionAddress").toString();
        streamKey = info.value("streamName").toString();
        const auto scheme = QUrl(ingestionUrl).scheme();
        if (streamKey.isEmpty() || (scheme != "rtmp" && scheme != "rtmps")) { fail("No RTMP encoder details available. Configure an RTMP stream in YouTube Studio."); return; }
        accept();
    });
}
