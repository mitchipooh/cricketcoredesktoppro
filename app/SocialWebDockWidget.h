#pragma once

#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QWidget>
#include <memory>
#include <utility>
#include <vector>

class SocialWebDockWidget : public QWidget {
    Q_OBJECT
public:
    explicit SocialWebDockWidget(const std::vector<std::pair<QString, QString>>& presets,
                                 QWidget* parent = nullptr);
    ~SocialWebDockWidget() override;

    void setAccountKey(const QString& accountKey);
    void setCricketCoreAuthJson(const QString& rawAuthJson);
    void setPlatformAndUrl(const QString& platform, const QString& url, bool navigateNow = true);
    void setZoomFactor(double zoom);
    double zoomFactor() const { return m_zoomFactor; }
    QString currentPlatform() const;
    QString currentUrl() const;
    void navigateTo(const QString& url);
    void shutdown();

signals:
    void navigationConfigChanged(const QString& platform, const QString& url);
    void zoomChanged(double zoom);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void ensureWebViewInitialized();
    void updateWebViewBounds();
    void injectCricketCoreAuthScript();

    struct Impl;
    std::unique_ptr<Impl> m_impl;

    std::vector<std::pair<QString, QString>> m_presets;
    QComboBox* m_platformCombo = nullptr;
    QLineEdit* m_urlEdit = nullptr;
    QPushButton* m_backBtn = nullptr;
    QPushButton* m_reloadBtn = nullptr;
    QPushButton* m_zoomOutBtn = nullptr;
    QPushButton* m_zoomResetBtn = nullptr;
    QPushButton* m_zoomInBtn = nullptr;
    QPushButton* m_goBtn = nullptr;
    QWidget* m_webContainer = nullptr;

    QString m_accountKey = "guest";
    QString m_pbAuthJson;
    QString m_currentUrl;
    double m_zoomFactor = 0.75;
    bool m_updatingUi = false;
};
