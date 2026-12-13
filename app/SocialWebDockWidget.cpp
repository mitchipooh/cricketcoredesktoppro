#include "SocialWebDockWidget.h"

#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <atomic>
#include <functional>
#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <WebView2.h>
#endif

namespace {

#ifdef _WIN32
template <typename Interface, typename ArgT, typename Fn>
class SocialComHandler : public Interface {
public:
    SocialComHandler(const IID& iid, Fn fn) : m_iid(iid), m_fn(std::move(fn)) {}
    virtual ~SocialComHandler() = default;

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, m_iid)) {
            *ppv = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res, ArgT arg) override {
        m_fn(res, arg);
        return S_OK;
    }

private:
    IID m_iid;
    std::atomic<ULONG> m_ref{1};
    Fn m_fn;
};

template <typename Interface, typename ArgT, typename Fn>
SocialComHandler<Interface, ArgT, Fn>* makeSocialHandler(const IID& iid, Fn&& fn) {
    return new SocialComHandler<Interface, ArgT, Fn>(iid, std::forward<Fn>(fn));
}

using CreateEnvFn = HRESULT(STDAPICALLTYPE*)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

struct AccountEnvSlot {
    ICoreWebView2Environment* env = nullptr;
    bool creating = false;
    std::vector<std::function<void(ICoreWebView2Environment*)>> waiters;
};

HMODULE g_socialLoaderDll = nullptr;
std::unordered_map<std::string, AccountEnvSlot> g_accountEnvs;

void acquireSocialEnv(const QString& accountKey, std::function<void(ICoreWebView2Environment*)> cb) {
    const std::string key = accountKey.isEmpty() ? "guest" : accountKey.toStdString();
    auto& slot = g_accountEnvs[key];
    if (slot.env) {
        cb(slot.env);
        return;
    }
    slot.waiters.push_back(std::move(cb));
    if (slot.creating) return;
    slot.creating = true;

    if (!g_socialLoaderDll) {
        g_socialLoaderDll = LoadLibraryW(L"WebView2Loader.dll");
    }
    if (!g_socialLoaderDll) {
        slot.creating = false;
        auto w = std::move(slot.waiters);
        for (auto& fn : w) fn(nullptr);
        return;
    }
    auto createEnv = reinterpret_cast<CreateEnvFn>(
        GetProcAddress(g_socialLoaderDll, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!createEnv) {
        slot.creating = false;
        auto w = std::move(slot.waiters);
        for (auto& fn : w) fn(nullptr);
        return;
    }

    // Persistent per-account browser profile so YouTube/Facebook/Twitch sign-ins survive restarts
    const QString userData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                             + "/WebView2Social/" + QString::fromStdString(key);
    QDir().mkpath(userData);
    const std::wstring wUserData = userData.toStdWString();

    auto* handler = makeSocialHandler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, ICoreWebView2Environment*>(
        IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        [key](HRESULT hr, ICoreWebView2Environment* env) {
            auto& s = g_accountEnvs[key];
            s.creating = false;
            if (SUCCEEDED(hr) && env) {
                s.env = env;
                s.env->AddRef();
            }
            auto waiters = std::move(s.waiters);
            for (auto& fn : waiters) fn(s.env);
        });

    const HRESULT hr = createEnv(nullptr, wUserData.c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) {
        slot.creating = false;
        auto waiters = std::move(slot.waiters);
        for (auto& fn : waiters) fn(nullptr);
    }
}
#endif

class NativeWebContainer : public QWidget {
public:
    explicit NativeWebContainer(std::function<void()> onResize, QWidget* parent = nullptr)
        : QWidget(parent), m_onResize(std::move(onResize)) {
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_NoSystemBackground);
        setStyleSheet("background: #0B1120;");
        setMinimumSize(220, 200);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        if (m_onResize) m_onResize();
    }

private:
    std::function<void()> m_onResize;
};

} // namespace

struct SocialWebDockWidget::Impl {
#ifdef _WIN32
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
#endif
    bool initStarted = false;
    bool ready = false;
    bool destroyed = false;
    QString pendingUrl;
};

SocialWebDockWidget::SocialWebDockWidget(const std::vector<std::pair<QString, QString>>& presets,
                                         QWidget* parent)
    : QWidget(parent), m_impl(std::make_unique<Impl>()), m_presets(presets) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    // Row 1: Platform preset selector + Back + Reload
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(3);
    m_platformCombo = new QComboBox();
    for (const auto& [label, url] : m_presets) {
        m_platformCombo->addItem(label, url);
    }
    m_platformCombo->addItem("Custom URL", "");

    m_backBtn = new QPushButton("←");
    m_backBtn->setMaximumWidth(26);
    m_backBtn->setToolTip("Back");
    m_reloadBtn = new QPushButton("↻");
    m_reloadBtn->setMaximumWidth(26);
    m_reloadBtn->setToolTip("Reload page");

    m_zoomOutBtn = new QPushButton("−");
    m_zoomOutBtn->setMaximumWidth(24);
    m_zoomOutBtn->setToolTip("Zoom out (fit more page content)");
    m_zoomResetBtn = new QPushButton("75%");
    m_zoomResetBtn->setMaximumWidth(40);
    m_zoomResetBtn->setToolTip("Click to toggle 75% / 100% zoom");
    m_zoomInBtn = new QPushButton("+");
    m_zoomInBtn->setMaximumWidth(24);
    m_zoomInBtn->setToolTip("Zoom in");

    topRow->addWidget(m_platformCombo, 1);
    topRow->addWidget(m_backBtn);
    topRow->addWidget(m_reloadBtn);
    topRow->addWidget(m_zoomOutBtn);
    topRow->addWidget(m_zoomResetBtn);
    topRow->addWidget(m_zoomInBtn);

    // Row 2: URL bar + Go
    auto* urlRow = new QHBoxLayout();
    urlRow->setSpacing(3);
    m_urlEdit = new QLineEdit();
    m_urlEdit->setPlaceholderText("Paste live dashboard or chat URL...");
    m_goBtn = new QPushButton("Go");
    m_goBtn->setMaximumWidth(36);
    m_goBtn->setStyleSheet("QPushButton { background: #0F766E; color: white; font-weight: 700; padding: 3px 6px; border-radius: 4px; }");
    urlRow->addWidget(m_urlEdit, 1);
    urlRow->addWidget(m_goBtn);

    m_webContainer = new NativeWebContainer([this]() { updateWebViewBounds(); }, this);
    m_webContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    root->addLayout(topRow);
    root->addLayout(urlRow);
    root->addWidget(m_webContainer, 1);

    if (!m_presets.empty()) {
        m_currentUrl = m_presets.front().second;
        m_urlEdit->setText(m_currentUrl);
    }

    connect(m_platformCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingUi || idx < 0) return;
        const QString presetUrl = m_platformCombo->itemData(idx).toString();
        if (!presetUrl.isEmpty()) {
            m_urlEdit->setText(presetUrl);
            navigateTo(presetUrl);
            emit navigationConfigChanged(currentPlatform(), presetUrl);
        }
    });

    auto goAction = [this]() {
        QString url = m_urlEdit->text().trimmed();
        if (url.isEmpty()) return;
        if (!url.startsWith("http://", Qt::CaseInsensitive) && !url.startsWith("https://", Qt::CaseInsensitive)) {
            url = "https://" + url;
            m_urlEdit->setText(url);
        }
        navigateTo(url);
        emit navigationConfigChanged(currentPlatform(), url);
    };
    connect(m_goBtn, &QPushButton::clicked, this, goAction);
    connect(m_urlEdit, &QLineEdit::returnPressed, this, goAction);

    connect(m_backBtn, &QPushButton::clicked, this, [this]() {
#ifdef _WIN32
        if (m_impl && m_impl->webview) {
            BOOL canBack = FALSE;
            if (SUCCEEDED(m_impl->webview->get_CanGoBack(&canBack)) && canBack) {
                m_impl->webview->GoBack();
            }
        }
#endif
    });

    connect(m_reloadBtn, &QPushButton::clicked, this, [this]() {
#ifdef _WIN32
        if (m_impl && m_impl->webview) {
            m_impl->webview->Reload();
        } else if (!m_currentUrl.isEmpty()) {
            navigateTo(m_currentUrl);
        }
#endif
    });

    connect(m_zoomOutBtn, &QPushButton::clicked, this, [this]() {
        setZoomFactor(m_zoomFactor - 0.10);
        emit zoomChanged(m_zoomFactor);
    });
    connect(m_zoomInBtn, &QPushButton::clicked, this, [this]() {
        setZoomFactor(m_zoomFactor + 0.10);
        emit zoomChanged(m_zoomFactor);
    });
    connect(m_zoomResetBtn, &QPushButton::clicked, this, [this]() {
        setZoomFactor(m_zoomFactor < 0.95 ? 1.0 : 0.75);
        emit zoomChanged(m_zoomFactor);
    });
}

void SocialWebDockWidget::setZoomFactor(double zoom) {
    m_zoomFactor = std::clamp(zoom, 0.35, 1.50);
    if (m_zoomResetBtn) {
        m_zoomResetBtn->setText(QString("%1%").arg(static_cast<int>(m_zoomFactor * 100.0 + 0.5)));
    }
#ifdef _WIN32
    if (m_impl && m_impl->controller) {
        m_impl->controller->put_ZoomFactor(m_zoomFactor);
    }
#endif
}

SocialWebDockWidget::~SocialWebDockWidget() {
    shutdown();
}

void SocialWebDockWidget::setAccountKey(const QString& accountKey) {
    const QString next = accountKey.isEmpty() ? "guest" : accountKey;
    if (next == m_accountKey) return;
    const QString savedUrl = m_currentUrl;
    shutdown();
    m_impl->destroyed = false;
    m_accountKey = next;
    m_impl->pendingUrl = savedUrl;
    if (isVisible()) {
        ensureWebViewInitialized();
    }
}

void SocialWebDockWidget::setPlatformAndUrl(const QString& platform, const QString& url, bool navigateNow) {
    m_updatingUi = true;
    int matchIdx = m_platformCombo->findText(platform);
    if (matchIdx < 0) matchIdx = m_platformCombo->count() - 1; // Custom URL
    if (matchIdx >= 0) m_platformCombo->setCurrentIndex(matchIdx);
    const QString effectiveUrl = !url.isEmpty()
        ? url
        : m_platformCombo->itemData(matchIdx).toString();
    m_urlEdit->setText(effectiveUrl);
    m_currentUrl = effectiveUrl;
    m_updatingUi = false;

    if (navigateNow && !effectiveUrl.isEmpty()) {
        navigateTo(effectiveUrl);
    } else {
        m_impl->pendingUrl = effectiveUrl;
    }
}

QString SocialWebDockWidget::currentPlatform() const {
    return m_platformCombo ? m_platformCombo->currentText() : QString();
}

QString SocialWebDockWidget::currentUrl() const {
    return m_currentUrl;
}

void SocialWebDockWidget::navigateTo(const QString& url) {
    m_currentUrl = url;
    m_impl->pendingUrl = url;
#ifdef _WIN32
    if (m_impl->ready && m_impl->webview && !url.isEmpty()) {
        m_impl->webview->Navigate(url.toStdWString().c_str());
    } else if (isVisible()) {
        ensureWebViewInitialized();
    }
#endif
}

void SocialWebDockWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureWebViewInitialized();
    updateWebViewBounds();
}

void SocialWebDockWidget::ensureWebViewInitialized() {
#ifdef _WIN32
    if (m_impl->destroyed || m_impl->initStarted || !m_webContainer) return;
    HWND hostHwnd = reinterpret_cast<HWND>(m_webContainer->winId());
    if (!hostHwnd) return;

    m_impl->initStarted = true;
    acquireSocialEnv(m_accountKey, [this, hostHwnd](ICoreWebView2Environment* env) {
        if (m_impl->destroyed || !env) {
            m_impl->initStarted = false;
            return;
        }
        auto* ctrlHandler = makeSocialHandler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, ICoreWebView2Controller*>(
            IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            [this](HRESULT hr, ICoreWebView2Controller* ctrl) {
                if (m_impl->destroyed || FAILED(hr) || !ctrl) {
                    m_impl->initStarted = false;
                    return;
                }
                m_impl->controller = ctrl;
                m_impl->controller->AddRef();
                m_impl->controller->put_IsVisible(TRUE);
                m_impl->controller->put_ZoomFactor(m_zoomFactor);
                m_impl->controller->get_CoreWebView2(&m_impl->webview);
                m_impl->ready = (m_impl->webview != nullptr);
                updateWebViewBounds();

                if (m_impl->ready) {
                    injectCricketCoreAuthScript();
                    const QString target = !m_impl->pendingUrl.isEmpty() ? m_impl->pendingUrl : m_currentUrl;
                    if (!target.isEmpty()) {
                        m_impl->webview->Navigate(target.toStdWString().c_str());
                    }
                }
            });

        const HRESULT hr = env->CreateCoreWebView2Controller(hostHwnd, ctrlHandler);
        ctrlHandler->Release();
        if (FAILED(hr)) {
            m_impl->initStarted = false;
        }
    });
#endif
}

void SocialWebDockWidget::updateWebViewBounds() {
#ifdef _WIN32
    if (!m_impl || !m_impl->controller || !m_webContainer) return;
    const qreal dpr = m_webContainer->devicePixelRatioF();
    const int w = std::max(1, static_cast<int>(m_webContainer->width() * dpr));
    const int h = std::max(1, static_cast<int>(m_webContainer->height() * dpr));
    RECT bounds{0, 0, w, h};
    m_impl->controller->put_Bounds(bounds);
#endif
}

void SocialWebDockWidget::setCricketCoreAuthJson(const QString& rawAuthJson) {
    if (m_pbAuthJson == rawAuthJson) return;
    m_pbAuthJson = rawAuthJson;
    injectCricketCoreAuthScript();
}

void SocialWebDockWidget::injectCricketCoreAuthScript() {
#ifdef _WIN32
    if (!m_impl || !m_impl->ready || !m_impl->webview || m_pbAuthJson.isEmpty()) return;
    QString escaped = m_pbAuthJson;
    escaped.replace("\\", "\\\\").replace("'", "\\'").replace("\n", "\\n").replace("\r", "");
    const QString script = QString(
        "(function(){"
        "  try {"
        "    if (location.hostname && (location.hostname === 'cricketcore.pro' || location.hostname.endsWith('.cricketcore.pro'))) {"
        "      var nextVal = '%1';"
        "      if (localStorage.getItem('pocketbase_auth') !== nextVal) {"
        "        localStorage.setItem('pocketbase_auth', nextVal);"
        "      }"
        "    }"
        "  } catch(e) {}"
        "})();"
    ).arg(escaped);
    const std::wstring wScript = script.toStdWString();
    m_impl->webview->AddScriptToExecuteOnDocumentCreated(wScript.c_str(), nullptr);
    // Also apply immediately if already on cricketcore.pro
    const QString immediateScript = QString(
        "(function(){"
        "  try {"
        "    if (location.hostname && (location.hostname === 'cricketcore.pro' || location.hostname.endsWith('.cricketcore.pro'))) {"
        "      var nextVal = '%1';"
        "      if (localStorage.getItem('pocketbase_auth') !== nextVal) {"
        "        localStorage.setItem('pocketbase_auth', nextVal);"
        "        location.reload();"
        "      }"
        "    }"
        "  } catch(e) {}"
        "})();"
    ).arg(escaped);
    m_impl->webview->ExecuteScript(immediateScript.toStdWString().c_str(), nullptr);
#endif
}

void SocialWebDockWidget::shutdown() {
    if (!m_impl) return;
    m_impl->destroyed = true;
    m_impl->ready = false;
    m_impl->initStarted = false;
#ifdef _WIN32
    if (m_impl->controller) {
        m_impl->controller->Close();
        m_impl->controller->Release();
        m_impl->controller = nullptr;
    }
    if (m_impl->webview) {
        m_impl->webview->Release();
        m_impl->webview = nullptr;
    }
#endif
}
