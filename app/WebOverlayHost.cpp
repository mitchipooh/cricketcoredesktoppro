#include "WebOverlayHost.h"

#include <QByteArray>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QResizeEvent>
#include <QStandardPaths>
#include <QTextStream>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <WebView2.h>
#endif

namespace {

void wvLog(const QString& msg) {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    QFile f(dir + "/webview_debug.log");
    if (f.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << msg << "\n";
    }
}

#ifdef _WIN32
template <typename Interface, typename ArgT, typename Fn>
class SimpleComHandler : public Interface {
public:
    SimpleComHandler(const IID& iid, Fn fn) : m_iid(iid), m_fn(std::move(fn)) {}
    virtual ~SimpleComHandler() = default;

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
SimpleComHandler<Interface, ArgT, Fn>* makeComHandler(const IID& iid, Fn&& fn) {
    return new SimpleComHandler<Interface, ArgT, Fn>(iid, std::forward<Fn>(fn));
}

template <typename Interface, typename Fn>
class SimpleVoidComHandler : public Interface {
public:
    SimpleVoidComHandler(const IID& iid, Fn fn) : m_iid(iid), m_fn(std::move(fn)) {}
    virtual ~SimpleVoidComHandler() = default;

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
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res) override {
        m_fn(res);
        return S_OK;
    }

private:
    IID m_iid;
    std::atomic<ULONG> m_ref{1};
    Fn m_fn;
};

template <typename Interface, typename Fn>
SimpleVoidComHandler<Interface, Fn>* makeVoidComHandler(const IID& iid, Fn&& fn) {
    return new SimpleVoidComHandler<Interface, Fn>(iid, std::forward<Fn>(fn));
}

template <typename Interface, typename SenderT, typename ArgsT, typename Fn>
class SimpleEventComHandler : public Interface {
public:
    SimpleEventComHandler(const IID& iid, Fn fn) : m_iid(iid), m_fn(std::move(fn)) {}
    virtual ~SimpleEventComHandler() = default;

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
    HRESULT STDMETHODCALLTYPE Invoke(SenderT sender, ArgsT args) override {
        m_fn(sender, args);
        return S_OK;
    }

private:
    IID m_iid;
    std::atomic<ULONG> m_ref{1};
    Fn m_fn;
};

template <typename Interface, typename SenderT, typename ArgsT, typename Fn>
SimpleEventComHandler<Interface, SenderT, ArgsT, Fn>* makeEventComHandler(const IID& iid, Fn&& fn) {
    return new SimpleEventComHandler<Interface, SenderT, ArgsT, Fn>(iid, std::forward<Fn>(fn));
}

uint64_t fnv1a64(const uint8_t* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

using CreateEnvFn = HRESULT(STDAPICALLTYPE*)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

// Shared process-wide WebView2 environment (prevents 0x800700aa ERROR_BUSY across multiple browser sources)
HMODULE g_loaderDll = nullptr;
ICoreWebView2Environment* g_sharedEnv = nullptr;
bool g_envCreating = false;
std::vector<std::function<void(ICoreWebView2Environment*)>> g_pendingEnvWaiters;

void acquireSharedEnv(std::function<void(ICoreWebView2Environment*)> cb) {
    if (g_sharedEnv) {
        cb(g_sharedEnv);
        return;
    }
    g_pendingEnvWaiters.push_back(std::move(cb));
    if (g_envCreating) return;
    g_envCreating = true;

    if (!g_loaderDll) {
        g_loaderDll = LoadLibraryW(L"WebView2Loader.dll");
    }
    if (!g_loaderDll) {
        wvLog("ERROR: WebView2Loader.dll not found");
        g_envCreating = false;
        auto waiters = std::move(g_pendingEnvWaiters);
        for (auto& w : waiters) w(nullptr);
        return;
    }
    auto createEnv = reinterpret_cast<CreateEnvFn>(
        GetProcAddress(g_loaderDll, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!createEnv) {
        wvLog("ERROR: CreateCoreWebView2EnvironmentWithOptions missing");
        g_envCreating = false;
        auto waiters = std::move(g_pendingEnvWaiters);
        for (auto& w : waiters) w(nullptr);
        return;
    }

    const QString userData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                             + QString("/WebView2Overlay_%1").arg(GetCurrentProcessId());
    QDir().mkpath(userData);
    const std::wstring wUserData = userData.toStdWString();

    auto* envHandler = makeComHandler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, ICoreWebView2Environment*>(
        IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        [](HRESULT hr, ICoreWebView2Environment* env) {
            g_envCreating = false;
            if (SUCCEEDED(hr) && env) {
                g_sharedEnv = env;
                g_sharedEnv->AddRef();
                wvLog("OK: Shared WebView2 environment created");
            } else {
                wvLog(QString("ERROR: Shared Env failed hr=0x%1").arg(static_cast<uint32_t>(hr), 0, 16));
            }
            auto waiters = std::move(g_pendingEnvWaiters);
            for (auto& w : waiters) w(g_sharedEnv);
        });

    // Disable Windows occlusion throttling & require no user gesture so WebRTC/VDO.Ninja/YouTube never freeze offscreen
    SetEnvironmentVariableW(
        L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
        L"--autoplay-policy=no-user-gesture-required "
        L"--disable-background-timer-throttling "
        L"--disable-backgrounding-occluded-windows "
        L"--disable-renderer-backgrounding "
        L"--disable-features=CalculateNativeWinOcclusion");
    const HRESULT hr = createEnv(nullptr, wUserData.c_str(), nullptr, envHandler);
    envHandler->Release();
    if (FAILED(hr)) {
        g_envCreating = false;
        wvLog(QString("ERROR: createEnv call failed hr=0x%1").arg(static_cast<uint32_t>(hr), 0, 16));
        auto waiters = std::move(g_pendingEnvWaiters);
        for (auto& w : waiters) w(nullptr);
    }
}
#endif

} // namespace

struct WebOverlayHost::Impl {
#ifdef _WIN32
    HWND hostHwnd = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    ICoreWebView2DevToolsProtocolEventReceiver* screencastReceiver = nullptr;
    EventRegistrationToken screencastToken{};
    bool screencastActive = false;
    std::chrono::steady_clock::time_point lastScreencastAt{};
    std::chrono::steady_clock::time_point lastTransparentFallbackAt{};

    // Persistent GDI DIB for zero-compression PrintWindow(PW_RENDERFULLCONTENT) fallback on opaque WebRTC/<video> sources
    HDC pwMemDc = nullptr;
    HBITMAP pwDib = nullptr;
    HGDIOBJ pwOldObj = nullptr;
    void* pwBits = nullptr;
    int pwWidth = 0;
    int pwHeight = 0;
    uint64_t lastPwHash = 0;

    void releasePrintWindowSurface() {
        if (pwMemDc && pwOldObj) {
            SelectObject(pwMemDc, pwOldObj);
            pwOldObj = nullptr;
        }
        if (pwDib) { DeleteObject(pwDib); pwDib = nullptr; }
        if (pwMemDc) { DeleteDC(pwMemDc); pwMemDc = nullptr; }
        pwBits = nullptr;
        pwWidth = 0;
        pwHeight = 0;
        lastPwHash = 0;
    }

    bool ensurePrintWindowSurface(int w, int h) {
        if (pwMemDc && pwDib && pwBits && pwWidth == w && pwHeight == h) return true;
        releasePrintWindowSurface();
        HDC screenDc = GetDC(nullptr);
        pwMemDc = CreateCompatibleDC(screenDc);
        ReleaseDC(nullptr, screenDc);
        if (!pwMemDc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down BGRA
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        pwDib = CreateDIBSection(pwMemDc, &bmi, DIB_RGB_COLORS, &pwBits, nullptr, 0);
        if (!pwDib || !pwBits) {
            releasePrintWindowSurface();
            return false;
        }
        pwOldObj = SelectObject(pwMemDc, pwDib);
        pwWidth = w;
        pwHeight = h;
        return true;
    }
#endif
    bool ready = false;
    bool destroyed = false;
    bool interacting = false;
    bool transparentMode = true;
    int targetFps = 30;
    QString pendingUrl;
    QString authJson;
    size_t lastImageSize = 0;
    uint64_t lastImageHash = 0;
    uint64_t framesCaptured = 0;

    // Background image decode worker so Base64 + PNG/JPEG decoding never blocks the Qt UI thread
    std::mutex decodeMutex;
    std::condition_variable decodeCv;
    std::atomic<bool> decodeRunning{false};
    bool hasPendingDecode = false;
    QByteArray pendingBytes;
    bool pendingIsBase64 = false;
    bool pendingIsJpeg = false;
    std::thread decodeThread;

#ifdef _WIN32
    void startScreencast(int width, int height) {
        if (!ready || !webview) return;
        // Opaque browser sources (VDO.Ninja, YouTube, CricHQ) use direct 60Hz PrintWindow(PW_RENDERFULLCONTENT)
        // for minimal latency (zero JPEG/Base64/IPC/worker-hop delay). Only transparent overlays use CDP PNG screencast.
        if (!transparentMode) {
            stopScreencast();
            return;
        }
        const int everyNth = 1; // Immediate frame delivery on every compositor tick
        const QString params = QString("{\"format\":\"png\",\"maxWidth\":%1,\"maxHeight\":%2,\"everyNthFrame\":%3}")
                                   .arg(width).arg(height).arg(everyNth);
        auto* noop = makeComHandler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, LPCWSTR>(
            IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, [](HRESULT, LPCWSTR) {});
        webview->CallDevToolsProtocolMethod(L"Page.startScreencast", params.toStdWString().c_str(), noop);
        noop->Release();
        screencastActive = true;
    }

    void stopScreencast() {
        if (!ready || !webview || !screencastActive) return;
        auto* noop = makeComHandler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, LPCWSTR>(
            IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, [](HRESULT, LPCWSTR) {});
        webview->CallDevToolsProtocolMethod(L"Page.stopScreencast", L"{}", noop);
        noop->Release();
        screencastActive = false;
    }
#endif
};

WebOverlayHost::WebOverlayHost(QObject* parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()) {
    // 60 Hz low-latency capture timer for direct PrintWindow on opaque sources (VDO.Ninja/YouTube) & watchdog for overlays
    m_captureTimer.setTimerType(Qt::PreciseTimer);
    m_captureTimer.setInterval(16);
    connect(&m_captureTimer, &QTimer::timeout, this, &WebOverlayHost::requestCapture);

    // Start dedicated background decode worker
    m_impl->decodeRunning.store(true);
    m_impl->decodeThread = std::thread([this]() {
        while (m_impl->decodeRunning.load()) {
            QByteArray bytes;
            bool isBase64 = false;
            bool isJpeg = false;
            {
                std::unique_lock<std::mutex> lock(m_impl->decodeMutex);
                m_impl->decodeCv.wait(lock, [this]() {
                    return !m_impl->decodeRunning.load() || m_impl->hasPendingDecode;
                });
                if (!m_impl->decodeRunning.load()) break;
                bytes = std::move(m_impl->pendingBytes);
                isBase64 = m_impl->pendingIsBase64;
                isJpeg = m_impl->pendingIsJpeg;
                m_impl->hasPendingDecode = false;
            }
            if (bytes.isEmpty()) continue;

            const QByteArray imgBytes = isBase64 ? QByteArray::fromBase64(bytes) : bytes;
            QImage img;
            if (!img.loadFromData(imgBytes, isJpeg ? "JPG" : "PNG")) continue;
            if (img.format() != QImage::Format_ARGB32) {
                img = img.convertToFormat(QImage::Format_ARGB32);
            }

            cc::VideoFrame frame;
            frame.width = static_cast<uint32_t>(img.width());
            frame.height = static_cast<uint32_t>(img.height());
            frame.stride = static_cast<uint32_t>(img.bytesPerLine());
            frame.format = cc::PixelFormat::BGRA8;
            frame.data.resize(static_cast<size_t>(img.sizeInBytes()));
            std::memcpy(frame.data.data(), img.constBits(), frame.data.size());

            QMetaObject::invokeMethod(this, [this, frame = std::move(frame)]() mutable {
                if (m_impl->destroyed) return;
                if (m_impl->framesCaptured == 0) {
                    wvLog(QString("OK: First WebView2 frame captured! %1x%2").arg(frame.width).arg(frame.height));
                }
                ++m_impl->framesCaptured;
                emit overlayFrameReady(frame);
            }, Qt::QueuedConnection);
        }
    });
}

WebOverlayHost::~WebOverlayHost() {
    shutdown();
}

bool WebOverlayHost::initialize(int width, int height) {
    m_width = width;
    m_height = height;
#ifdef _WIN32
    if (m_impl->hostHwnd) {
        return true;
    }
    m_impl->destroyed = false;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CCDesktopProWebOverlayHost";
    RegisterClassW(&wc);

    // On-screen layered window at alpha=1, bottom Z-order, click-through:
    // invisible to the user while keeping Windows DWM actively compositing Chromium!
    m_impl->hostHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        wc.lpszClassName, L"", WS_POPUP,
        0, 0, m_width, m_height,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!m_impl->hostHwnd) {
        wvLog("ERROR: CreateWindowExW failed");
        return false;
    }
    SetLayeredWindowAttributes(m_impl->hostHwnd, 0, 1, LWA_ALPHA);
    ShowWindow(m_impl->hostHwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(m_impl->hostHwnd, HWND_BOTTOM, 0, 0, m_width, m_height,
                 SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);

    acquireSharedEnv([this](ICoreWebView2Environment* env) {
        if (m_impl->destroyed || !env || !m_impl->hostHwnd) {
            emit statusChanged("WebView2 unavailable — using native scorebar");
            return;
        }

        auto* ctrlHandler = makeComHandler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, ICoreWebView2Controller*>(
            IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            [this](HRESULT chr, ICoreWebView2Controller* ctrl) {
                if (m_impl->destroyed || FAILED(chr) || !ctrl) {
                    wvLog(QString("ERROR: Controller failed hr=0x%1").arg(static_cast<uint32_t>(chr), 0, 16));
                    emit statusChanged("WebView2 controller failed");
                    return;
                }
                wvLog("OK: WebView2 controller created");
                m_impl->controller = ctrl;
                m_impl->controller->AddRef();

                RECT bounds{0, 0, m_width, m_height};
                m_impl->controller->put_Bounds(bounds);
                m_impl->controller->put_IsVisible(TRUE);

                ICoreWebView2Controller2* ctrl2 = nullptr;
                if (SUCCEEDED(m_impl->controller->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
                    ctrl2->put_DefaultBackgroundColor(transparent);
                    ctrl2->Release();
                }

                m_impl->controller->get_CoreWebView2(&m_impl->webview);
                if (!m_impl->webview) return;

                auto* noop1 = makeComHandler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, LPCWSTR>(
                    IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, [](HRESULT, LPCWSTR) {});
                m_impl->webview->CallDevToolsProtocolMethod(L"Page.enable", L"{}", noop1);
                noop1->Release();

                auto* noop2 = makeComHandler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, LPCWSTR>(
                    IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, [](HRESULT, LPCWSTR) {});
                m_impl->webview->CallDevToolsProtocolMethod(
                    L"Emulation.setDefaultBackgroundColorOverride",
                    L"{\"color\":{\"r\":0,\"g\":0,\"b\":0,\"a\":0}}",
                    noop2);
                noop2->Release();

                // Subscribe to high-FPS CDP Page.screencastFrame push stream (30-60 FPS directly from Chromium Viz)
                if (SUCCEEDED(m_impl->webview->GetDevToolsProtocolEventReceiver(L"Page.screencastFrame", &m_impl->screencastReceiver)) &&
                    m_impl->screencastReceiver) {
                    auto* evHandler = makeEventComHandler<
                        ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
                        ICoreWebView2*,
                        ICoreWebView2DevToolsProtocolEventReceivedEventArgs*>(
                        IID_ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
                        [this](ICoreWebView2* wv, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
                            if (m_impl->destroyed || !args) return;
                            LPWSTR jsonPtr = nullptr;
                            if (FAILED(args->get_ParameterObjectAsJson(&jsonPtr)) || !jsonPtr) return;
                            const QByteArray utf8 = QString::fromWCharArray(jsonPtr).toUtf8();
                            CoTaskMemFree(jsonPtr);

                            // Fast-path parse sessionId and data without full JSON DOM allocation
                            int sessionId = -1;
                            const int sidKey = utf8.indexOf("\"sessionId\":");
                            if (sidKey >= 0) {
                                int p = sidKey + 12;
                                while (p < utf8.size() && (utf8[p] == ' ' || utf8[p] == '\t')) ++p;
                                int end = p;
                                while (end < utf8.size() && utf8[end] >= '0' && utf8[end] <= '9') ++end;
                                if (end > p) sessionId = utf8.mid(p, end - p).toInt();
                            }
                            if (sessionId >= 0 && wv) {
                                const std::wstring ack = QString("{\"sessionId\":%1}").arg(sessionId).toStdWString();
                                wv->CallDevToolsProtocolMethod(L"Page.screencastFrameAck", ack.c_str(), nullptr);
                            }

                            if (!m_active) return;
                            m_impl->lastScreencastAt = std::chrono::steady_clock::now();
                            const int dataKey = utf8.indexOf("\"data\":\"");
                            if (dataKey < 0) return;
                            const int valStart = dataKey + 8;
                            const int valEnd = utf8.indexOf('"', valStart);
                            if (valEnd <= valStart) return;

                            const size_t len = static_cast<size_t>(valEnd - valStart);
                            const uint64_t hash = fnv1a64(reinterpret_cast<const uint8_t*>(utf8.constData() + valStart), len);
                            if (len == m_impl->lastImageSize && hash == m_impl->lastImageHash) return;
                            m_impl->lastImageSize = len;
                            m_impl->lastImageHash = hash;

                            QByteArray b64(utf8.constData() + valStart, static_cast<qsizetype>(len));
                            {
                                std::lock_guard<std::mutex> lock(m_impl->decodeMutex);
                                m_impl->pendingBytes = std::move(b64);
                                m_impl->pendingIsBase64 = true;
                                m_impl->pendingIsJpeg = !m_impl->transparentMode;
                                m_impl->hasPendingDecode = true;
                            }
                            m_impl->decodeCv.notify_one();
                        });
                    m_impl->screencastReceiver->add_DevToolsProtocolEventReceived(evHandler, &m_impl->screencastToken);
                    evHandler->Release();
                }

                QString initJs =
                    "try {"
                    "  const applyHide = () => {"
                    "    document.documentElement.style.background='transparent';"
                    "    if (document.body) document.body.style.background='transparent';"
                    "    if (!document.getElementById('cc-desktop-clean-style')) {"
                    "      const s = document.createElement('style');"
                    "      s.id = 'cc-desktop-clean-style';"
                    "      s.textContent = '.absolute.top-4.left-4[class*=\"z-[300]\"], .absolute.top-6.right-6[class*=\"z-[300]\"] { display: none !important; opacity: 0 !important; visibility: hidden !important; }';"
                    "      (document.head || document.documentElement).appendChild(s);"
                    "    }"
                    "  };"
                    "  applyHide();"
                    "  window.addEventListener('DOMContentLoaded', applyHide);"
                    "} catch(e) {}";
                if (!m_impl->authJson.isEmpty()) {
                    QString escaped = m_impl->authJson;
                    escaped.replace("\\", "\\\\").replace("'", "\\'");
                    initJs = QString("try { localStorage.setItem('pocketbase_auth', '%1'); } catch(e) {} ").arg(escaped) + initJs;
                }
                auto* scriptDone = makeComHandler<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler, LPCWSTR>(
                    IID_ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler, [](HRESULT, LPCWSTR) {});
                m_impl->webview->AddScriptToExecuteOnDocumentCreated(initJs.toStdWString().c_str(), scriptDone);
                scriptDone->Release();

                m_impl->ready = true;
                emit statusChanged("Live CricketCore Web Overlay ready");

                if (!m_impl->pendingUrl.isEmpty()) {
                    const HRESULT navHr = m_impl->webview->Navigate(m_impl->pendingUrl.toStdWString().c_str());
                    wvLog(QString("Navigating to: %1 (hr=0x%2)").arg(m_impl->pendingUrl).arg(static_cast<uint32_t>(navHr), 0, 16));
                    if (m_active) {
                        m_impl->startScreencast(m_width, m_height);
                        if (!m_captureTimer.isActive()) m_captureTimer.start();
                    }
                }
            });

        env->CreateCoreWebView2Controller(m_impl->hostHwnd, ctrlHandler);
        ctrlHandler->Release();
    });

    return true;
#else
    return false;
#endif
}

void WebOverlayHost::shutdown() {
    m_captureTimer.stop();
    m_active = false;
    m_impl->lastImageSize = 0;
    m_impl->lastImageHash = 0;
    m_impl->destroyed = true;
    m_impl->decodeRunning.store(false);
    m_impl->decodeCv.notify_all();
    if (m_impl->decodeThread.joinable()) {
        m_impl->decodeThread.join();
    }
#ifdef _WIN32
    m_impl->stopScreencast();
    m_impl->releasePrintWindowSurface();
    if (m_impl->screencastReceiver) {
        m_impl->screencastReceiver->remove_DevToolsProtocolEventReceived(m_impl->screencastToken);
        m_impl->screencastReceiver->Release();
        m_impl->screencastReceiver = nullptr;
    }
    if (m_impl->webview) { m_impl->webview->Release(); m_impl->webview = nullptr; }
    if (m_impl->controller) { m_impl->controller->Close(); m_impl->controller->Release(); m_impl->controller = nullptr; }
    if (m_impl->hostHwnd) { DestroyWindow(m_impl->hostHwnd); m_impl->hostHwnd = nullptr; }
#endif
    m_impl->ready = false;
}

void WebOverlayHost::setPocketBaseAuthJson(const QString& authJson) {
    m_impl->authJson = authJson;
#ifdef _WIN32
    if (m_impl->ready && m_impl->webview && !authJson.isEmpty()) {
        QString escaped = authJson;
        escaped.replace("\\", "\\\\").replace("'", "\\'");
        const QString js = QString("try { localStorage.setItem('pocketbase_auth', '%1'); } catch(e) {}").arg(escaped);
        m_impl->webview->ExecuteScript(js.toStdWString().c_str(), nullptr);
    }
#endif
}

void WebOverlayHost::loadOverlayUrl(const QString& rawUrl) {
    QString url = rawUrl.trimmed();
    if (!url.isEmpty() && !url.startsWith("http://", Qt::CaseInsensitive) &&
        !url.startsWith("https://", Qt::CaseInsensitive) &&
        !url.startsWith("file://", Qt::CaseInsensitive)) {
        url = "https://" + url;
    }
    m_impl->pendingUrl = url;
    m_active = !url.isEmpty();
#ifdef _WIN32
    if (m_impl->ready && m_impl->webview && !url.isEmpty()) {
        const HRESULT navHr = m_impl->webview->Navigate(url.toStdWString().c_str());
        wvLog(QString("Navigating to: %1 (hr=0x%2)").arg(url).arg(static_cast<uint32_t>(navHr), 0, 16));
        m_impl->startScreencast(m_width, m_height);
        if (!m_captureTimer.isActive()) m_captureTimer.start();
    }
#endif
}

void WebOverlayHost::reload() {
#ifdef _WIN32
    if (m_impl->ready && m_impl->webview) {
        m_impl->webview->Reload();
    } else if (!m_impl->pendingUrl.isEmpty()) {
        loadOverlayUrl(m_impl->pendingUrl);
    }
#endif
}

void WebOverlayHost::openInteractDialog(QWidget* parent, const QString& title) {
#ifdef _WIN32
    if (!m_impl->ready || !m_impl->controller || !m_impl->webview) {
        QMessageBox::information(parent, "Browser Source",
                                 "This browser source is still initializing. Please try Interact again in a moment.");
        return;
    }

    QDialog dlg(parent);
    dlg.setWindowTitle("Interact — " + title);
    dlg.resize(1040, 640);
    auto* root = new QVBoxLayout(&dlg);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    auto* navRow = new QHBoxLayout();
    navRow->setSpacing(4);
    auto* backBtn = new QPushButton("←");
    backBtn->setMaximumWidth(30);
    auto* reloadBtn = new QPushButton("↻");
    reloadBtn->setMaximumWidth(30);
    auto* urlEdit = new QLineEdit(m_impl->pendingUrl);
    auto* goBtn = new QPushButton("Go");
    goBtn->setStyleSheet("QPushButton { background: #0F766E; color: white; font-weight: 700; padding: 4px 10px; border-radius: 4px; }");
    auto* doneBtn = new QPushButton("Done");
    doneBtn->setStyleSheet("QPushButton { background: #10B981; color: #022C22; font-weight: 800; padding: 4px 14px; border-radius: 4px; }");
    navRow->addWidget(backBtn);
    navRow->addWidget(reloadBtn);
    navRow->addWidget(urlEdit, 1);
    navRow->addWidget(goBtn);
    navRow->addWidget(doneBtn);
    root->addLayout(navRow);

    class InteractNativeHost : public QWidget {
    public:
        explicit InteractNativeHost(std::function<void()> onResize, QWidget* p = nullptr)
            : QWidget(p), m_onResize(std::move(onResize)) {
            setAttribute(Qt::WA_NativeWindow, true);
            setAttribute(Qt::WA_NoSystemBackground, true);
            setStyleSheet("background: #0B1120;");
            setMinimumSize(400, 260);
        }
    protected:
        void resizeEvent(QResizeEvent* ev) override {
            QWidget::resizeEvent(ev);
            if (m_onResize) m_onResize();
        }
    private:
        std::function<void()> m_onResize;
    };

    auto syncBounds = [this](QWidget* host) {
        if (!m_impl->controller || !host) return;
        const qreal dpr = host->devicePixelRatioF();
        const int w = std::max(1, static_cast<int>(host->width() * dpr));
        const int h = std::max(1, static_cast<int>(host->height() * dpr));
        RECT bounds{0, 0, w, h};
        m_impl->controller->put_Bounds(bounds);
    };

    InteractNativeHost* webHost = nullptr;
    webHost = new InteractNativeHost([&]() { syncBounds(webHost); }, &dlg);
    webHost->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    root->addWidget(webHost, 1);

    auto doNavigate = [&]() {
        QString u = urlEdit->text().trimmed();
        if (u.isEmpty()) return;
        if (!u.startsWith("http://", Qt::CaseInsensitive) &&
            !u.startsWith("https://", Qt::CaseInsensitive) &&
            !u.startsWith("file://", Qt::CaseInsensitive)) {
            u = "https://" + u;
            urlEdit->setText(u);
        }
        loadOverlayUrl(u);
        emit urlChanged(u);
    };

    connect(backBtn, &QPushButton::clicked, &dlg, [this]() {
        if (m_impl->webview) {
            BOOL canBack = FALSE;
            if (SUCCEEDED(m_impl->webview->get_CanGoBack(&canBack)) && canBack) {
                m_impl->webview->GoBack();
            }
        }
    });
    connect(reloadBtn, &QPushButton::clicked, &dlg, [this]() { reload(); });
    connect(goBtn, &QPushButton::clicked, &dlg, doNavigate);
    connect(urlEdit, &QLineEdit::returnPressed, &dlg, doNavigate);
    connect(doneBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    // Reparent the live WebView2 controller directly into the Interact dialog
    HWND dlgHwnd = reinterpret_cast<HWND>(webHost->winId());
    m_impl->controller->put_ParentWindow(dlgHwnd);
    m_impl->controller->put_IsVisible(TRUE);
    QTimer::singleShot(30, &dlg, [&]() {
        syncBounds(webHost);
        if (m_impl->controller) {
            m_impl->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
    });

    m_impl->interacting = true;
    dlg.exec();
    m_impl->interacting = false;

    // Seamlessly reparent back to the offscreen capture host preserving login/state
    if (!m_impl->destroyed && m_impl->controller && m_impl->hostHwnd) {
        m_impl->controller->put_ParentWindow(m_impl->hostHwnd);
        RECT origBounds{0, 0, m_width, m_height};
        m_impl->controller->put_Bounds(origBounds);
        m_impl->controller->put_IsVisible(TRUE);
        m_impl->controller->NotifyParentWindowPositionChanged();
        // Capture current URL in case user navigated inside the Interact dialog
        LPWSTR uriPtr = nullptr;
        if (m_impl->webview && SUCCEEDED(m_impl->webview->get_Source(&uriPtr)) && uriPtr) {
            const QString curUri = QString::fromWCharArray(uriPtr);
            CoTaskMemFree(uriPtr);
            if (!curUri.isEmpty() && curUri != "about:blank" && curUri != m_impl->pendingUrl) {
                m_impl->pendingUrl = curUri;
                emit urlChanged(curUri);
            }
        }
        // Restart CDP screencast after WebView2 finishes re-attaching its surface to hostHwnd
        if (m_active) {
            m_impl->stopScreencast();
            if (!m_captureTimer.isActive()) m_captureTimer.start();
            QTimer::singleShot(150, this, [this]() {
                if (m_impl && !m_impl->destroyed && m_active && !m_impl->interacting && m_impl->controller) {
                    RECT b{0, 0, m_width, m_height};
                    m_impl->controller->put_Bounds(b);
                    m_impl->controller->put_IsVisible(TRUE);
                    m_impl->controller->NotifyParentWindowPositionChanged();
                    m_impl->startScreencast(m_width, m_height);
                }
            });
        }
    }
#else
    Q_UNUSED(parent);
    Q_UNUSED(title);
#endif
}

void WebOverlayHost::setActive(bool active) {
    m_active = active;
    if (active && m_impl->ready && !m_impl->pendingUrl.isEmpty()) {
#ifdef _WIN32
        m_impl->startScreencast(m_width, m_height);
#endif
        if (!m_captureTimer.isActive()) m_captureTimer.start();
    } else {
#ifdef _WIN32
        m_impl->stopScreencast();
#endif
        m_captureTimer.stop();
    }
}

void WebOverlayHost::setTransparentMode(bool transparent) {
    if (m_impl->transparentMode != transparent) {
        m_impl->transparentMode = transparent;
        m_impl->lastImageSize = 0;
        m_impl->lastImageHash = 0;
#ifdef _WIN32
        m_impl->lastPwHash = 0;
        if (m_active && m_impl->ready) {
            m_impl->stopScreencast();
            m_impl->startScreencast(m_width, m_height);
        }
#endif
    }
}

void WebOverlayHost::setTargetFps(int fps) {
    const int clamped = std::clamp(fps, 15, 60);
    if (m_impl->targetFps != clamped) {
        m_impl->targetFps = clamped;
        m_captureTimer.setInterval(std::max(16, 1000 / clamped));
#ifdef _WIN32
        if (m_active && m_impl->ready && m_impl->screencastActive) {
            m_impl->stopScreencast();
            m_impl->startScreencast(m_width, m_height);
        }
#endif
    }
}

bool WebOverlayHost::isReady() const {
    return m_impl->ready;
}

void WebOverlayHost::requestCapture() {
#ifdef _WIN32
    if (!m_active || !m_impl->ready || !m_impl->webview || !m_impl->hostHwnd || m_impl->interacting) return;

    // Primary ultra-low-latency path for opaque browser sources (VDO.Ninja WebRTC, YouTube, CricHQ):
    // Direct raw BGRA capture from DWM via PrintWindow(PW_RENDERFULLCONTENT) — zero JPEG/Base64/IPC/worker-hop delay!
    if (!m_impl->transparentMode) {
        if (m_impl->ensurePrintWindowSurface(m_width, m_height) &&
            PrintWindow(m_impl->hostHwnd, m_impl->pwMemDc, PW_RENDERFULLCONTENT)) {
            const auto* src32 = static_cast<const uint32_t*>(m_impl->pwBits);
            const size_t pxCount = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
            // Fast sampled hash (every 64 pixels = 256 bytes) to skip unchanged frames in < 0.05ms
            uint64_t h = 14695981039346656037ULL;
            for (size_t i = 0; i < pxCount; i += 64) {
                h ^= static_cast<uint64_t>(src32[i]);
                h *= 1099511628211ULL;
            }
            if (h != m_impl->lastPwHash) {
                m_impl->lastPwHash = h;
                cc::VideoFrame frame;
                frame.width = static_cast<uint32_t>(m_width);
                frame.height = static_cast<uint32_t>(m_height);
                frame.stride = static_cast<uint32_t>(m_width) * 4;
                frame.format = cc::PixelFormat::BGRA8;
                frame.data.resize(pxCount * 4);
                auto* dst32 = reinterpret_cast<uint32_t*>(frame.data.data());
                for (size_t i = 0; i < pxCount; ++i) {
                    dst32[i] = src32[i] | 0xFF000000u;
                }
                ++m_impl->framesCaptured;
                emit overlayFrameReady(frame);
            }
        }
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto sinceScreencastMs = (m_impl->lastScreencastAt.time_since_epoch().count() > 0)
        ? std::chrono::duration_cast<std::chrono::milliseconds>(now - m_impl->lastScreencastAt).count()
        : 999999;

    // While CDP Page.screencastFrame is actively streaming transparent overlays, stay idle
    if (sinceScreencastMs < 400) return;

    // Transparent overlay fallback (e.g. static page with no repaints): poll at most once per second via CapturePreview PNG
    const auto sinceFallbackMs = (m_impl->lastTransparentFallbackAt.time_since_epoch().count() > 0)
        ? std::chrono::duration_cast<std::chrono::milliseconds>(now - m_impl->lastTransparentFallbackAt).count()
        : 999999;
    if (sinceFallbackMs < 1000 || m_captureInFlight) return;
    m_impl->lastTransparentFallbackAt = now;
    m_captureInFlight = true;

    IStream* memStream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) || !memStream) {
        m_captureInFlight = false;
        return;
    }

    const bool useJpeg = !m_impl->transparentMode;
    const COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT fmt = useJpeg
        ? COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG
        : COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG;

    auto* handler = makeVoidComHandler<ICoreWebView2CapturePreviewCompletedHandler>(
        IID_ICoreWebView2CapturePreviewCompletedHandler,
        [this, memStream, useJpeg](HRESULT hr) {
            m_captureInFlight = false;
            if (m_impl->destroyed || FAILED(hr)) {
                memStream->Release();
                return;
            }

            STATSTG st{};
            if (SUCCEEDED(memStream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0) {
                const size_t sz = static_cast<size_t>(st.cbSize.QuadPart);
                HGLOBAL hGlobal = nullptr;
                if (SUCCEEDED(GetHGlobalFromStream(memStream, &hGlobal)) && hGlobal) {
                    const void* ptr = GlobalLock(hGlobal);
                    if (ptr) {
                        const uint64_t hash = fnv1a64(static_cast<const uint8_t*>(ptr), sz);
                        if (sz != m_impl->lastImageSize || hash != m_impl->lastImageHash) {
                            m_impl->lastImageSize = sz;
                            m_impl->lastImageHash = hash;
                            QByteArray copy(static_cast<const char*>(ptr), static_cast<qsizetype>(sz));
                            {
                                std::lock_guard<std::mutex> lock(m_impl->decodeMutex);
                                m_impl->pendingBytes = std::move(copy);
                                m_impl->pendingIsBase64 = false;
                                m_impl->pendingIsJpeg = useJpeg;
                                m_impl->hasPendingDecode = true;
                            }
                            m_impl->decodeCv.notify_one();
                        }
                        GlobalUnlock(hGlobal);
                    }
                }
            }
            memStream->Release();
        });

    const HRESULT captureResult = m_impl->webview->CapturePreview(fmt, memStream, handler);
    if (FAILED(captureResult)) {
        m_captureInFlight = false;
        memStream->Release();
    }
    handler->Release();
#endif
}
