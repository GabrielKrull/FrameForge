#include "preview/PreviewController.h"

#include "core/common.h"
#include "diagnostics/Logger.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>

namespace frameforge {

PreviewController::PreviewController(
    CaptureRunner& runner,
    Telemetry& telemetry,
    double durationSec,
    double expectedFPS,
    std::size_t queueCapacity,
    bool verticalSync)
    : m_runner(&runner),
      m_telemetry(telemetry),
      m_durationSec(durationSec),
      m_expectedFPS(expectedFPS),
      m_verticalSync(verticalSync),
      m_queue(queueCapacity),
      m_metrics(telemetry.QpcFrequency()) {
}

PreviewController::~PreviewController() {
    Stop();
}

HRESULT PreviewController::Start(
    const wchar_t* title, int clientWidth, int clientHeight) {

    if (m_started) {
        return S_OK;
    }

    const int width  = clientWidth  > 0 ? clientWidth  : 1280;
    const int height = clientHeight > 0 ? clientHeight : 720;

    m_window.SetMessageCallback(m_windowMessage);
    HRESULT hr = m_window.Create(title, width, height);
    if (FAILED(hr)) {
        return hr;
    }

    m_windowHandle.store(m_window.Handle());

    RECT client{};
    GetClientRect(m_window.Handle(), &client);
    const UINT renderWidth  = static_cast<UINT>(std::max<LONG>(1, client.right));
    const UINT renderHeight = static_cast<UINT>(std::max<LONG>(1, client.bottom));

    hr = m_renderer.Initialize(m_window.Handle(), renderWidth, renderHeight);
    if (FAILED(hr)) {
        Logger::Global().Error("PreviewController",
            std::format("Renderer initialization failed: {}",
                HResultToString(hr)));
        m_windowHandle.store(nullptr);
        m_window.Close();
        return hr;
    }

    m_window.SetResizeCallback([this](UINT newWidth, UINT newHeight) {
        m_renderer.Resize(newWidth, newHeight);
    });

    if (m_uiInitialize) {
        hr = m_uiInitialize(m_renderer, m_window.Handle());
        if (FAILED(hr)) {
            m_windowHandle.store(nullptr);
            m_window.Close();
            m_renderer.Shutdown();
            return hr;
        }
    }

    m_started = true;
    StartCapture();

    Logger::Global().Info("PreviewController",
        std::format("Preview started (queue capacity {})",
            m_queue.Capacity()));
    return S_OK;
}

void PreviewController::CaptureThreadFunc() {
    ComInitializer com;
    if (!com.IsInitialized()) {
        m_captureResult.store(com.GetResult());
        m_telemetry.OnCaptureError(std::format(
            "capture thread COM init failed: {}",
            HResultToString(m_captureResult.load())));
        Logger::Global().Error("PreviewController",
            std::format("Capture thread COM init failed: {}",
                HResultToString(m_captureResult.load())));
    } else {
        m_captureResult.store(m_runner->Run(
            CaptureRunConfig{ m_durationSec, m_expectedFPS },
            m_metrics,
            [this](Frame&& frame) {
                m_telemetry.OnFrameReceived();
                if (m_frameObserver) {
                    m_frameObserver(frame);
                }
                const FrameQueue::PushResult result =
                    m_queue.Push(std::move(frame));
                if (result == FrameQueue::PushResult::ReplacedOldest) {
                    m_telemetry.OnFramesDropped();
                } else if (result == FrameQueue::PushResult::Rejected) {
                    m_telemetry.OnFrameRejected();
                }
            },
            &m_captureStop));
    }

    const HRESULT captureResult = m_captureResult.load();
    if (FAILED(captureResult)) {
        Logger::Global().Error("PreviewController",
            std::format("Capture loop failed: {}",
                HResultToString(captureResult)));
    }

    m_captureThreadActive.store(false, std::memory_order_release);

    // Capture ended on its own (duration elapsed, retries exhausted or
    // error): close the window so the UI loop can finish. A
    // user-initiated close simply makes this a no-op.
    HWND hwnd = m_windowHandle.load();
    if (m_closeWindowWhenCaptureEnds && hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
}

void PreviewController::UpdateWindowTitle(double elapsedSec) {
    const int64_t now = m_telemetry.NowQpc();
    if (m_lastTitleQpc != 0 &&
        m_telemetry.SecondsSince(m_lastTitleQpc) < 0.25) {
        return;
    }
    m_lastTitleQpc = now;

    const TelemetrySnapshot snapshot = m_telemetry.Snapshot();

    const std::string mode = snapshot.session.width > 0
        ? std::format("{}x{} @ {:.1f}", snapshot.session.width,
                      snapshot.session.height, snapshot.session.fps)
        : std::string("negotiating");

    const double shownFPS = elapsedSec > 0.0
        ? static_cast<double>(m_presented) / elapsedSec
        : 0.0;

    const std::string text = std::format(
        "FrameForge - {} | {} | in {} | shown {:.1f} | drop {} | reconnects {}",
        CaptureStateName(snapshot.state),
        mode,
        snapshot.framesReceived,
        shownFPS,
        snapshot.framesDropped + snapshot.framesRejected,
        snapshot.reconnectAttempts);

    if (text != m_lastTitleText) {
        m_lastTitleText = text;
        m_window.SetTitle(Utf8ToWide(text).c_str());
    }
}

int PreviewController::Run() {
    if (!m_started) {
        Logger::Global().Error("PreviewController",
            "Run called before Start");
        return 1;
    }

    const auto uiStart = std::chrono::steady_clock::now();
    auto nextUiSnapshot = uiStart;

    int exitCode = 0;

    while (m_window.IsOpen()) {
        if (!m_window.PumpMessages()) {
            break;
        }
        if (!m_window.IsOpen()) {
            break;
        }
        m_fullscreenWindow.PumpMessages();

        const double elapsedSec = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - uiStart).count();
        UpdateWindowTitle(elapsedSec);

        // Periodically persist an aggregated telemetry line so a long
        // run leaves a readable trail in the log, not just a final
        // report. MaybeEmitSummary() is a no-op until the interval
        // elapses and never touches the per-frame path.
        m_telemetry.MaybeEmitSummary(Logger::Global(), 5.0);

        Frame frame;
        bool frameUpdated = m_queue.WaitPopFor(
            frame, std::chrono::milliseconds(10));
        if (frameUpdated) {
            Frame newer;
            while (m_queue.TryPop(newer)) {
                ++m_skipped;
                m_telemetry.OnFrameSkipped();
                frame = std::move(newer);
            }
            m_latestFrame = std::move(frame);
        }

        HRESULT hr = S_OK;
        if (m_uiRender) {
            if (frameUpdated && m_latestFrame) {
                hr = m_renderer.UpdateFrameTexture(*m_latestFrame);
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextUiSnapshot) {
                m_cachedTelemetry = m_telemetry.Snapshot();
                m_cachedFrameStats = m_metrics.ComputeStats();
                nextUiSnapshot = now + std::chrono::milliseconds(500);
            }
            if (SUCCEEDED(hr)) {
                hr = m_uiRender(m_renderer, frameUpdated,
                                m_cachedTelemetry, m_cachedFrameStats);
            }
        } else if (frameUpdated && m_latestFrame) {
            hr = m_renderer.Render(*m_latestFrame);
            if (SUCCEEDED(hr)) {
                hr = m_renderer.Present(m_verticalSync ? 1u : 0u);
            }
        }

        if (SUCCEEDED(hr) && frameUpdated && m_fullscreenWindow.IsOpen() &&
            m_renderer.FrameTexture() && m_latestFrame) {
            hr = m_fullscreenRenderer.RenderTexture(
                m_renderer.FrameTexture(), m_latestFrame->width,
                m_latestFrame->height, false);
            if (SUCCEEDED(hr)) hr = m_fullscreenRenderer.Present(
                m_verticalSync ? 1u : 0u);
        }

        if (FAILED(hr)) {
            Logger::Global().Error("PreviewController",
                std::format("Preview render failed: {}",
                    HResultToString(hr)));
            exitCode = 1;
            break;
        }

        if (frameUpdated) {
            ++m_presented;
            m_telemetry.OnFramePresented();
        }
    }

    m_duration = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - uiStart).count();

    Stop();

    // Any frame still queued was never shown; count it as discarded so
    // received == presented + skipped + queueDropped holds at exit.
    const std::size_t stillQueued = m_queue.Size();
    if (stillQueued > 0) {
        m_telemetry.OnFramesDropped(static_cast<uint64_t>(stillQueued));
    }
    m_queue.Clear();

    if (m_duration > 0.0) {
        m_presentedFPS = static_cast<double>(m_presented) / m_duration;
    }

    // Final state is shown in the counters/report, not in the title.
    m_telemetry.EmitSummary(Logger::Global());

    return exitCode;
}

void PreviewController::Stop() {
    m_stop.store(true);
    StopCapture();
    m_queue.Close();

    if (m_started) {
        CloseFullscreen();
        if (m_uiShutdown) {
            m_uiShutdown();
        }
        m_windowHandle.store(nullptr);
        m_window.Close();
        m_renderer.Shutdown();
        m_started = false;

        Logger::Global().Info("PreviewController", "Preview stopped");
    }
}

HRESULT PreviewController::OpenFullscreen() {
    if (!m_started || !m_renderer.IsInitialized()) return E_NOT_VALID_STATE;
    if (m_fullscreenWindow.IsOpen()) {
        SetForegroundWindow(m_fullscreenWindow.Handle());
        return S_OK;
    }

    HMONITOR monitor = MonitorFromWindow(m_window.Handle(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return HRESULT_FROM_WIN32(GetLastError());

    m_fullscreenWindow.SetPostQuitMessageOnDestroy(false);
    HRESULT hr = m_fullscreenWindow.CreateFullscreen(
        L"FrameForge - Tela cheia (Esc para voltar)", info.rcMonitor);
    if (FAILED(hr)) return hr;
    const UINT width = static_cast<UINT>(info.rcMonitor.right - info.rcMonitor.left);
    const UINT height = static_cast<UINT>(info.rcMonitor.bottom - info.rcMonitor.top);
    hr = m_fullscreenRenderer.InitializeSharedWindow(
        m_fullscreenWindow.Handle(), width, height,
        m_renderer.Device(), m_renderer.Context());
    if (FAILED(hr)) {
        CloseFullscreen();
        return hr;
    }
    m_fullscreenWindow.SetResizeCallback([this](UINT w, UINT h) {
        m_fullscreenRenderer.Resize(w, h);
    });
    return S_OK;
}

void PreviewController::CloseFullscreen() {
    m_fullscreenWindow.Close();
    m_fullscreenRenderer.Shutdown();
}

PreviewStats PreviewController::GetStats() const {
    const TelemetrySnapshot snapshot = m_telemetry.Snapshot();

    PreviewStats stats;
    stats.received       = m_queue.TotalPushed();
    stats.queueDropped   = m_queue.TotalDropped();
    stats.skipped        = m_skipped;
    stats.presented      = m_presented;
    stats.durationSec    = m_duration;
    stats.presentedFPS   = m_presentedFPS;
    stats.captureResult  = m_captureResult.load();
    stats.state          = snapshot.state;
    stats.captureErrors  = snapshot.captureErrors;
    stats.reconnectAttempts = snapshot.reconnectAttempts;
    stats.successfulOpens = snapshot.successfulOpens;
    return stats;
}

void PreviewController::SetUiCallbacks(
    UiInitializeCallback initialize,
    UiFrameCallback render,
    UiShutdownCallback shutdown,
    WindowMessageCallback message) {
    m_uiInitialize = std::move(initialize);
    m_uiRender = std::move(render);
    m_uiShutdown = std::move(shutdown);
    m_windowMessage = std::move(message);
}

void PreviewController::StopCapture() {
    m_captureStop.store(true, std::memory_order_release);
    if (m_captureThread.joinable()) {
        m_captureThread.join();
    }
    m_queue.Clear();
    m_latestFrame.reset();
}

void PreviewController::StartCapture() {
    if (m_stop.load()) return;
    if (m_captureThread.joinable()) m_captureThread.join();
    m_captureStop.store(false, std::memory_order_release);
    m_metrics.Reset();
    m_metrics.SetExpectedFPS(m_expectedFPS);
    m_captureResult.store(S_OK);
    m_captureThreadActive.store(true, std::memory_order_release);
    m_captureThread = std::thread(&PreviewController::CaptureThreadFunc, this);
}

void PreviewController::RestartCapture(
    CaptureRunner& runner, double expectedFPS) {
    StopCapture();
    m_runner = &runner;
    m_expectedFPS = expectedFPS;
    StartCapture();
}

} // namespace frameforge
