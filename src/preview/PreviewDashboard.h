#pragma once

#include "capture/CaptureRunner.h"
#include "capture/DeviceEnumerator.h"
#include "capture/VideoCapturer.h"
#include "diagnostics/Telemetry.h"
#include "preview/PreviewController.h"
#include "preview/PreviewSettings.h"

#include <filesystem>
#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace frameforge {

class PreviewDashboard {
public:
    PreviewDashboard();
    ~PreviewDashboard();

    PreviewDashboard(const PreviewDashboard&) = delete;
    PreviewDashboard& operator=(const PreviewDashboard&) = delete;

    int Run();

private:
    struct DeviceEntry {
        int index = 0;
        std::string name;
        std::string symbolicLink;
        std::vector<MediaTypeInfo> modes;
        std::string status;
    };

    HRESULT InitializeUi(D3D11Renderer& renderer, HWND hwnd);
    HRESULT RenderUi(D3D11Renderer& renderer,
                     bool frameUpdated,
                     const TelemetrySnapshot& telemetry,
                     const FrameStats& frameStats);
    void ShutdownUi();
    bool HandleWindowMessage(HWND hwnd, UINT message,
                             WPARAM wParam, LPARAM lParam,
                             LRESULT& result);

    HRESULT RefreshDevices();
    HRESULT QueryModesForDevice(const DeviceInfo& device,
                                std::vector<MediaTypeInfo>& modes);
    void SelectBestMode(DeviceEntry& device);
    void RestoreSettings();
    void SaveSettings();
    void ApplySettings();
    void ToggleCapture();
    void Reconnect();
    void BuildRunnerForSelection();
    int SelectedModeIndex() const;
    int FindDeviceBySymbolicLink(std::string_view symbolicLink) const;
    int FindMode(const DeviceEntry& device,
                 const PreviewSettings& settings) const;
    std::string ModeLabel(const MediaTypeInfo& mode) const;
    void DrawDashboard(const TelemetrySnapshot& telemetry,
                       const FrameStats& frameStats);
    void DrawPreviewImage(D3D11Renderer& renderer);
    void SetStatus(std::string status);
    void OpenLog();
    void ExportDiagnostics();

    Telemetry m_telemetry;
    std::filesystem::path m_settingsPath;
    std::filesystem::path m_logPath;
    PreviewSettings m_settings;
    std::vector<DeviceEntry> m_devices;
    int m_selectedDevice = -1;
    int m_selectedMode = -1;
    int m_appliedDevice = -2;
    int m_appliedMode = -2;
    std::string m_status = "Inicializando";
    std::string m_lastError;
    bool m_imguiInitialized = false;
    bool m_forceReconnect = false;
    uint64_t m_lastPresentedCount = 0;
    double m_presentedFps = 0.0;
    int64_t m_lastPresentedQpc = 0;
    std::chrono::steady_clock::time_point m_lastFpsUpdate{};

    std::unique_ptr<CaptureRunner> m_runner;
    std::unique_ptr<PreviewController> m_controller;
};

} // namespace frameforge
