#include "preview/PreviewDashboard.h"

#include "core/common.h"
#include "diagnostics/Logger.h"
#include "capture/DeviceCaptureSession.h"

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

namespace frameforge {
namespace {

ImVec4 StateColor(CaptureState state) {
    switch (state) {
    case CaptureState::Active: return { 0.28f, 0.82f, 0.54f, 1.0f };
    case CaptureState::Initializing:
    case CaptureState::Available:
    case CaptureState::Reconnecting: return { 0.95f, 0.68f, 0.22f, 1.0f };
    case CaptureState::RecoverableError: return { 0.95f, 0.30f, 0.28f, 1.0f };
    default: return { 0.62f, 0.67f, 0.73f, 1.0f };
    }
}

std::string FormatFps(const MediaTypeInfo& mode) {
    return std::format("{:.2f}", mode.Fps());
}

double ModeScore(const MediaTypeInfo& mode) {
    double score = mode.subtype == MFVideoFormat_NV12 ? 1000.0
        : mode.subtype == MFVideoFormat_UYVY || mode.subtype == MFVideoFormat_YUY2 ? 900.0
        : mode.subtype == MFVideoFormat_RGB32 || mode.subtype == MFVideoFormat_RGB24 ? 800.0
        : mode.subtype == MFVideoFormat_MJPG ? 200.0 : 100.0;
    const double pixels = static_cast<double>(mode.width) * mode.height;
    score += std::min(pixels, 2073600.0) / 10000.0;
    score += std::min(mode.Fps(), 60.0);
    return score;
}

} // namespace

PreviewDashboard::PreviewDashboard()
    : m_settingsPath(PreviewSettingsPath()) {
    wchar_t exePath[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (length > 0) {
        std::filesystem::path path(std::wstring(exePath, length));
        m_logPath = path.parent_path() / L"frameforge-preview.log";
    } else {
        m_logPath = std::filesystem::current_path() / L"frameforge-preview.log";
    }
}

PreviewDashboard::~PreviewDashboard() {
    if (m_controller) m_controller->Stop();
}

int PreviewDashboard::Run() {
    ComInitializer com;
    if (!com.IsInitialized()) {
        std::fprintf(stderr, "COM initialization failed: %s\n",
                     HResultToString(com.GetResult()).c_str());
        return 1;
    }
    MFInitializer mf;
    if (!mf.IsInitialized()) {
        std::fprintf(stderr, "Media Foundation initialization failed: %s\n",
                     HResultToString(mf.GetResult()).c_str());
        return 1;
    }

    Logger::Global().SetFileOutput(WideToUtf8(m_logPath.wstring()));
    RestoreSettings();
    const HRESULT enumeration = RefreshDevices();
    if (FAILED(enumeration)) {
        SetStatus(std::format("Falha ao enumerar dispositivos ({})",
                              HResultToString(enumeration)));
    }

    BuildRunnerForSelection();
    const double expectedFPS = SelectedModeIndex() >= 0
        ? m_devices[m_selectedDevice].modes[SelectedModeIndex()].Fps() : 0.0;
    m_controller = std::make_unique<PreviewController>(
        *m_runner, m_telemetry, 0.0, expectedFPS, 3, m_settings.verticalSync);
    m_controller->SetCloseWindowWhenCaptureEnds(false);
    m_controller->SetUiCallbacks(
        [this](D3D11Renderer& renderer, HWND hwnd) {
            return InitializeUi(renderer, hwnd);
        },
        [this](D3D11Renderer& renderer, bool frameUpdated,
               const TelemetrySnapshot& snapshot, const FrameStats& stats) {
            return RenderUi(renderer, frameUpdated, snapshot, stats);
        },
        [this]() { ShutdownUi(); },
        [this](HWND hwnd, UINT message, WPARAM wParam,
               LPARAM lParam, LRESULT& result) {
            return HandleWindowMessage(hwnd, message, wParam, lParam, result);
        });

    HRESULT hr = m_controller->Start(L"FrameForge", 1600, 920);
    if (FAILED(hr)) {
        SetStatus(std::format("Não foi possível iniciar a interface ({})",
                              HResultToString(hr)));
        std::fprintf(stderr, "%s\n", m_status.c_str());
        return 1;
    }
    SetStatus(m_devices.empty() ? "Nenhuma câmera encontrada" : "Iniciando captura");
    const int result = m_controller->Run();
    SaveSettings();
    return result;
}

HRESULT PreviewDashboard::InitializeUi(D3D11Renderer& renderer, HWND hwnd) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.ChildRounding = 7.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 6.0f;
    style.GrabRounding = 5.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowPadding = { 16.0f, 14.0f };
    style.FramePadding = { 10.0f, 8.0f };
    style.ItemSpacing = { 10.0f, 9.0f };
    style.Colors[ImGuiCol_Text] = { 0.94f, 0.92f, 0.89f, 1.0f };
    style.Colors[ImGuiCol_TextDisabled] = { 0.58f, 0.56f, 0.53f, 1.0f };
    style.Colors[ImGuiCol_WindowBg] = { 0.055f, 0.047f, 0.043f, 1.0f };
    style.Colors[ImGuiCol_ChildBg] = { 0.095f, 0.078f, 0.065f, 1.0f };
    style.Colors[ImGuiCol_PopupBg] = { 0.12f, 0.095f, 0.075f, 0.99f };
    style.Colors[ImGuiCol_Border] = { 0.25f, 0.17f, 0.12f, 0.85f };
    style.Colors[ImGuiCol_Separator] = { 0.29f, 0.19f, 0.13f, 0.85f };
    style.Colors[ImGuiCol_FrameBg] = { 0.16f, 0.12f, 0.095f, 1.0f };
    style.Colors[ImGuiCol_FrameBgHovered] = { 0.23f, 0.15f, 0.10f, 1.0f };
    style.Colors[ImGuiCol_FrameBgActive] = { 0.29f, 0.17f, 0.10f, 1.0f };
    style.Colors[ImGuiCol_Button] = { 0.63f, 0.27f, 0.10f, 1.0f };
    style.Colors[ImGuiCol_ButtonHovered] = { 0.82f, 0.37f, 0.12f, 1.0f };
    style.Colors[ImGuiCol_ButtonActive] = { 0.52f, 0.21f, 0.07f, 1.0f };
    style.Colors[ImGuiCol_Header] = { 0.40f, 0.20f, 0.10f, 1.0f };
    style.Colors[ImGuiCol_HeaderHovered] = { 0.58f, 0.27f, 0.11f, 1.0f };
    style.Colors[ImGuiCol_CheckMark] = { 1.0f, 0.59f, 0.25f, 1.0f };
    style.Colors[ImGuiCol_SliderGrab] = { 0.90f, 0.42f, 0.15f, 1.0f };

    if (!ImGui_ImplWin32_Init(hwnd)) {
        ImGui::DestroyContext();
        return E_FAIL;
    }
    if (!ImGui_ImplDX11_Init(renderer.Device(), renderer.Context())) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return E_FAIL;
    }
    m_imguiInitialized = true;
    return S_OK;
}

HRESULT PreviewDashboard::RenderUi(
    D3D11Renderer& renderer,
    bool frameUpdated,
    const TelemetrySnapshot& telemetry,
    const FrameStats& frameStats) {
    (void)frameUpdated;
    if (!m_imguiInitialized) return E_NOT_VALID_STATE;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    const auto now = std::chrono::steady_clock::now();
    if (m_lastFpsUpdate.time_since_epoch().count() == 0) {
        m_lastFpsUpdate = now;
        m_lastPresentedCount = telemetry.framesPresented;
    } else if (now - m_lastFpsUpdate >= std::chrono::seconds(1)) {
        const double seconds = std::chrono::duration<double>(
            now - m_lastFpsUpdate).count();
        m_presentedFps = static_cast<double>(
            telemetry.framesPresented - m_lastPresentedCount) / seconds;
        m_lastPresentedCount = telemetry.framesPresented;
        m_lastFpsUpdate = now;
    }

    DrawDashboard(telemetry, frameStats);
    ImGui::Render();
    renderer.BeginUiFrame();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    return renderer.Present(m_settings.verticalSync ? 1u : 0u);
}

void PreviewDashboard::ShutdownUi() {
    if (!m_imguiInitialized) return;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    m_imguiInitialized = false;
}

bool PreviewDashboard::HandleWindowMessage(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) {
    if (!m_imguiInitialized) return false;
    result = ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam);
    return result != 0;
}

HRESULT PreviewDashboard::QueryModesForDevice(
    const DeviceInfo& device, std::vector<MediaTypeInfo>& modes) {
    modes.clear();
    VideoCapturer capturer;
    HRESULT hr = capturer.Initialize(device.activate);
    if (SUCCEEDED(hr)) hr = capturer.QueryMediaTypes(modes);
    capturer.Close();
    return hr;
}

HRESULT PreviewDashboard::RefreshDevices() {
    std::string preferredLink;
    PreviewSettings preferredMode = m_settings;
    if (m_selectedDevice >= 0 && m_selectedDevice < static_cast<int>(m_devices.size())) {
        preferredLink = m_devices[m_selectedDevice].symbolicLink;
        const int modeIndex = SelectedModeIndex();
        if (modeIndex >= 0) {
            const auto& mode = m_devices[m_selectedDevice].modes[modeIndex];
            preferredMode.width = mode.width;
            preferredMode.height = mode.height;
            preferredMode.fpsNum = mode.fpsNum;
            preferredMode.fpsDen = mode.fpsDen;
            preferredMode.subtype = mode.SubtypeName();
        }
    } else {
        preferredLink = m_settings.deviceSymbolicLink;
    }

    DeviceEnumerator enumerator;
    std::vector<DeviceInfo> found;
    HRESULT hr = enumerator.EnumerateVideo(found);
    if (FAILED(hr)) return hr;

    std::vector<DeviceEntry> refreshed;
    refreshed.reserve(found.size());
    for (const DeviceInfo& device : found) {
        DeviceEntry entry;
        entry.index = device.index;
        entry.name = device.friendlyName;
        entry.symbolicLink = device.symbolicLink;
        const HRESULT modeResult = QueryModesForDevice(device, entry.modes);
        entry.status = SUCCEEDED(modeResult) && !entry.modes.empty()
            ? "Disponível" : std::format("Modos indisponíveis ({})",
                                          HResultToString(modeResult));
        refreshed.push_back(std::move(entry));
    }
    enumerator.ReleaseActivators();
    m_devices = std::move(refreshed);

    m_selectedDevice = FindDeviceBySymbolicLink(preferredLink);
    if (m_selectedDevice < 0 && !m_devices.empty()) {
        m_selectedDevice = 0;
        if (!preferredLink.empty()) {
            SetStatus("Dispositivo salvo não encontrado; usando alternativa disponível");
        }
    }
    if (m_selectedDevice >= 0) {
        DeviceEntry& selected = m_devices[m_selectedDevice];
        m_selectedMode = FindMode(selected, preferredMode);
        if (m_selectedMode < 0) SelectBestMode(selected);
        m_settings.deviceSymbolicLink = selected.symbolicLink;
        if (m_selectedMode >= 0) {
            const auto& mode = selected.modes[m_selectedMode];
            m_settings.width = mode.width;
            m_settings.height = mode.height;
            m_settings.fpsNum = mode.fpsNum;
            m_settings.fpsDen = mode.fpsDen;
            m_settings.subtype = mode.SubtypeName();
        }
    } else {
        m_selectedMode = -1;
        SetStatus("Nenhuma câmera encontrada");
    }
    return S_OK;
}

void PreviewDashboard::SelectBestMode(DeviceEntry& device) {
    m_selectedMode = -1;
    double bestScore = -1.0;
    for (size_t i = 0; i < device.modes.size(); ++i) {
        const double score = ModeScore(device.modes[i]);
        if (score > bestScore) {
            bestScore = score;
            m_selectedMode = static_cast<int>(i);
        }
    }
}

void PreviewDashboard::RestoreSettings() {
    if (LoadPreviewSettings(m_settingsPath, m_settings)) {
        m_settings.fpsDen = std::max<uint32_t>(1, m_settings.fpsDen);
        m_status = "Preferências restauradas";
    } else {
        m_settings = PreviewSettings{};
    }
}

void PreviewDashboard::SaveSettings() {
    if (m_selectedDevice >= 0 && m_selectedDevice < static_cast<int>(m_devices.size())) {
        m_settings.deviceSymbolicLink = m_devices[m_selectedDevice].symbolicLink;
        const int modeIndex = SelectedModeIndex();
        if (modeIndex >= 0) {
            const auto& mode = m_devices[m_selectedDevice].modes[modeIndex];
            m_settings.width = mode.width;
            m_settings.height = mode.height;
            m_settings.fpsNum = mode.fpsNum;
            m_settings.fpsDen = mode.fpsDen;
            m_settings.subtype = mode.SubtypeName();
        }
    }
    if (!SavePreviewSettings(m_settingsPath, m_settings)) {
        SetStatus("Não foi possível salvar as preferências");
    }
}

void PreviewDashboard::BuildRunnerForSelection() {
    DeviceCaptureOptions options;
    options.deviceIndex = m_selectedDevice >= 0
        ? m_devices[m_selectedDevice].index : 0;
    options.configurePreviewOutput = true;
    if (m_selectedDevice >= 0 && m_selectedDevice < static_cast<int>(m_devices.size())) {
        const DeviceEntry& selected = m_devices[m_selectedDevice];
        options.preferredName = selected.name;
        options.preferredSymbolicLink = selected.symbolicLink;
        const int mode = SelectedModeIndex();
        if (mode >= 0) options.mediaTypeIndex = selected.modes[mode].index;
    }

    ReconnectPolicy policy;
    policy.maxAttempts = 0;
    policy.baseDelayMs = 500;
    policy.maxDelayMs = 5000;
    auto factory = [options]() {
        return std::unique_ptr<ICaptureSession>(
            std::make_unique<DeviceCaptureSession>(options));
    };
    m_runner = std::make_unique<CaptureRunner>(
        std::move(factory), policy, m_telemetry);
}

void PreviewDashboard::ApplySettings() {
    const int requestedDevice = m_selectedDevice;
    const int requestedMode = m_selectedMode;
    if (m_controller && requestedDevice == m_appliedDevice &&
        requestedMode == m_appliedMode) {
        if (!m_controller->IsCaptureRunning()) m_controller->StartCapture();
        SetStatus("Configuração já aplicada");
        return;
    }

    if (m_controller) m_controller->StopCapture();
    m_settings.deviceSymbolicLink = requestedDevice >= 0 &&
        requestedDevice < static_cast<int>(m_devices.size())
        ? m_devices[requestedDevice].symbolicLink : std::string{};
    if (requestedMode >= 0 && requestedDevice >= 0 &&
        requestedDevice < static_cast<int>(m_devices.size()) &&
        requestedMode < static_cast<int>(m_devices[requestedDevice].modes.size())) {
        const auto& mode = m_devices[requestedDevice].modes[requestedMode];
        m_settings.width = mode.width;
        m_settings.height = mode.height;
        m_settings.fpsNum = mode.fpsNum;
        m_settings.fpsDen = mode.fpsDen;
        m_settings.subtype = mode.SubtypeName();
    }

    const std::string requestedLink = m_settings.deviceSymbolicLink;
    const HRESULT refreshResult = RefreshDevices();
    if (FAILED(refreshResult)) {
        SetStatus(std::format("Falha ao atualizar dispositivos ({})",
                              HResultToString(refreshResult)));
    }
    const int refreshedDevice = FindDeviceBySymbolicLink(requestedLink);
    if (refreshedDevice >= 0) m_selectedDevice = refreshedDevice;
    else if (!m_devices.empty()) m_selectedDevice = 0;

    const int modeIndex = SelectedModeIndex();
    const double fps = modeIndex >= 0
        ? m_devices[m_selectedDevice].modes[modeIndex].Fps() : 0.0;
    auto nextRunner = [&]() {
        auto oldRunner = std::move(m_runner);
        BuildRunnerForSelection();
        auto replacement = std::move(m_runner);
        if (oldRunner && m_controller) {
            m_controller->RestartCapture(*replacement, fps);
        }
        m_runner = std::move(replacement);
    };
    nextRunner();
    m_controller->SetVerticalSync(m_settings.verticalSync);
    m_appliedDevice = m_selectedDevice;
    m_appliedMode = m_selectedMode;
    SaveSettings();
    SetStatus(m_devices.empty() ? "Sem dispositivo; tentando reconectar"
                                : "Configuração aplicada; captura iniciada");
}

void PreviewDashboard::ToggleCapture() {
    if (!m_controller) return;
    if (m_controller->IsCaptureRunning()) {
        m_controller->StopCapture();
        SetStatus("Captura parada pelo usuário");
    } else {
        m_controller->StartCapture();
        SetStatus("Iniciando captura");
    }
}

void PreviewDashboard::Reconnect() {
    if (m_controller) m_controller->StopCapture();
    RefreshDevices();
    const double fps = SelectedModeIndex() >= 0
        ? m_devices[m_selectedDevice].modes[SelectedModeIndex()].Fps() : 0.0;
    auto oldRunner = std::move(m_runner);
    BuildRunnerForSelection();
    auto replacement = std::move(m_runner);
    m_controller->RestartCapture(*replacement, fps);
    m_runner = std::move(replacement);
    m_appliedDevice = m_selectedDevice;
    m_appliedMode = m_selectedMode;
    SetStatus("Reconexão solicitada");
}

int PreviewDashboard::SelectedModeIndex() const {
    if (m_selectedDevice < 0 || m_selectedDevice >= static_cast<int>(m_devices.size())) return -1;
    const auto& modes = m_devices[m_selectedDevice].modes;
    return m_selectedMode >= 0 && m_selectedMode < static_cast<int>(modes.size())
        ? m_selectedMode : -1;
}

int PreviewDashboard::FindDeviceBySymbolicLink(std::string_view link) const {
    if (link.empty()) return -1;
    for (size_t i = 0; i < m_devices.size(); ++i) {
        if (m_devices[i].symbolicLink == link) return static_cast<int>(i);
    }
    return -1;
}

int PreviewDashboard::FindMode(const DeviceEntry& device,
                               const PreviewSettings& settings) const {
    if (settings.width == 0 || settings.height == 0 || settings.subtype.empty()) return -1;
    for (size_t i = 0; i < device.modes.size(); ++i) {
        const auto& mode = device.modes[i];
        if (mode.width == settings.width && mode.height == settings.height &&
            mode.fpsNum == settings.fpsNum && mode.fpsDen == settings.fpsDen &&
            mode.SubtypeName() == settings.subtype) return static_cast<int>(i);
    }
    return -1;
}

std::string PreviewDashboard::ModeLabel(const MediaTypeInfo& mode) const {
    return std::format("{} x {}  |  {:.2f} FPS  |  {}",
                       mode.width, mode.height, mode.Fps(), mode.SubtypeName());
}

void PreviewDashboard::SetStatus(std::string status) {
    m_status = std::move(status);
}

void PreviewDashboard::DrawPreviewImage(D3D11Renderer& renderer) {
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float frameWidth = static_cast<float>(m_settings.width);
    const float frameHeight = static_cast<float>(m_settings.height);
    if (renderer.FrameTexture() && frameWidth > 0.0f && frameHeight > 0.0f &&
        available.x > 8.0f && available.y > 8.0f) {
        const float frameAspect = frameWidth / frameHeight;
        const float areaAspect = available.x / available.y;
        ImVec2 size = available;
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (m_settings.presentation == PreviewPresentationMode::Fit) {
            if (frameAspect > areaAspect) size.y = size.x / frameAspect;
            else size.x = size.y * frameAspect;
        } else if (frameAspect > areaAspect) {
            const float visibleU = areaAspect / frameAspect;
            uv0.x = (1.0f - visibleU) * 0.5f;
            uv1.x = 1.0f - uv0.x;
        } else {
            const float visibleV = frameAspect / areaAspect;
            uv0.y = (1.0f - visibleV) * 0.5f;
            uv1.y = 1.0f - uv0.y;
        }
        const ImTextureRef texture(static_cast<void*>(renderer.FrameTexture()));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available.x - size.x) * 0.5f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (available.y - size.y) * 0.5f);
        ImGui::Image(texture, size, uv0, uv1);
    } else {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + available.y * 0.40f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 30.0f);
        ImGui::TextColored({ 0.64f, 0.70f, 0.76f, 1.0f },
            m_devices.empty() ? "Conecte uma câmera USB para iniciar" : "Aguardando sinal da câmera...");
    }
}

void PreviewDashboard::DrawDashboard(
    const TelemetrySnapshot& telemetry, const FrameStats& frameStats) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos({ 0.0f, 0.0f });
    ImGui::SetNextWindowSize(io.DisplaySize);
    const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("FrameForge dashboard", nullptr, rootFlags);

    ImGui::TextColored({ 1.0f, 0.57f, 0.23f, 1.0f }, "FRAMEFORGE");
    ImGui::SameLine();
    ImGui::TextDisabled("LIVE CAPTURE");
    ImGui::SameLine(ImGui::GetWindowWidth() - 230.0f);
    ImGui::TextColored(StateColor(telemetry.state), "%.*s",
        static_cast<int>(CaptureStateName(telemetry.state).size()),
        CaptureStateName(telemetry.state).data());
    ImGui::Separator();

    const float bodyHeight = ImGui::GetContentRegionAvail().y;
    const float totalWidth = ImGui::GetContentRegionAvail().x;
    const float panelWidth = std::clamp(totalWidth * 0.30f, 330.0f, 440.0f);
    ImGui::BeginChild("Preview area", { totalWidth - panelWidth - 10.0f, bodyHeight },
                      ImGuiChildFlags_Borders);
    ImGui::Text("Pré-visualização");
    ImGui::SameLine(ImGui::GetWindowWidth() - 190.0f);
    ImGui::TextDisabled("%u × %u", telemetry.session.width, telemetry.session.height);
    ImGui::Separator();
    DrawPreviewImage(m_controller->Renderer());
    if (ImGui::Button("Abrir vídeo em tela cheia", { -1.0f, 0.0f })) {
        const HRESULT hr = m_controller->OpenFullscreen();
        SetStatus(SUCCEEDED(hr) ? "Tela cheia aberta (Esc para voltar)"
                                : std::format("Falha ao abrir tela cheia ({})",
                                              HResultToString(hr)));
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("Controls and diagnostics", { panelWidth, bodyHeight },
                      ImGuiChildFlags_Borders);

    ImGui::TextColored({ 1.0f, 0.62f, 0.30f, 1.0f }, "CAPTURA");
    const char* selectedDeviceName = m_selectedDevice >= 0 && m_selectedDevice < static_cast<int>(m_devices.size())
        ? m_devices[m_selectedDevice].name.c_str() : "Nenhum dispositivo";
    if (ImGui::BeginCombo("Dispositivo", selectedDeviceName)) {
        for (size_t i = 0; i < m_devices.size(); ++i) {
            const bool selected = m_selectedDevice == static_cast<int>(i);
            if (ImGui::Selectable(m_devices[i].name.c_str(), selected)) {
                m_selectedDevice = static_cast<int>(i);
                SelectBestMode(m_devices[i]);
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Atualizar dispositivos", { -1.0f, 0.0f })) {
        m_controller->StopCapture();
        RefreshDevices();
        auto oldRunner = std::move(m_runner);
        BuildRunnerForSelection();
        auto replacement = std::move(m_runner);
        const double fps = SelectedModeIndex() >= 0
            ? m_devices[m_selectedDevice].modes[SelectedModeIndex()].Fps() : 0.0;
        m_controller->RestartCapture(*replacement, fps);
        m_runner = std::move(replacement);
        (void)oldRunner;
        m_appliedDevice = m_selectedDevice;
        m_appliedMode = m_selectedMode;
        SetStatus("Lista de dispositivos atualizada");
    }

    const bool hasModes = m_selectedDevice >= 0 &&
        m_selectedDevice < static_cast<int>(m_devices.size()) &&
        !m_devices[m_selectedDevice].modes.empty();
    const char* selectedModeLabel = hasModes && SelectedModeIndex() >= 0
        ? ModeLabel(m_devices[m_selectedDevice].modes[m_selectedMode]).c_str()
        : "Selecione um dispositivo";
    if (ImGui::BeginCombo("Modo de vídeo", selectedModeLabel,
                          ImGuiComboFlags_HeightLarge)) {
        if (hasModes) {
            const auto& modes = m_devices[m_selectedDevice].modes;
            for (size_t i = 0; i < modes.size(); ++i) {
                const std::string label = ModeLabel(modes[i]);
                const bool selected = m_selectedMode == static_cast<int>(i);
                if (ImGui::Selectable(label.c_str(), selected)) {
                    m_selectedMode = static_cast<int>(i);
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::PushStyleColor(ImGuiCol_Button, { 0.82f, 0.38f, 0.13f, 1.0f });
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, { 0.96f, 0.49f, 0.16f, 1.0f });
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, { 0.65f, 0.28f, 0.09f, 1.0f });
    if (ImGui::Button("Aplicar configuração", { -1.0f, 0.0f })) ApplySettings();
    ImGui::PopStyleColor(3);

    ImGui::Spacing();
    ImGui::TextColored({ 1.0f, 0.62f, 0.30f, 1.0f }, "CONTROLES");
    if (ImGui::Button(m_controller->IsCaptureRunning() ? "Parar captura" : "Iniciar captura",
                      { (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f, 0.0f })) {
        ToggleCapture();
    }
    ImGui::SameLine();
    if (ImGui::Button("Reconectar", { -1.0f, 0.0f })) Reconnect();
    bool vsync = m_settings.verticalSync;
    if (ImGui::Checkbox("Sincronização vertical (VSync)", &vsync)) {
        m_settings.verticalSync = vsync;
        m_controller->SetVerticalSync(vsync);
        SaveSettings();
    }
    int presentation = static_cast<int>(m_settings.presentation);
    const char* presentationItems[] = { "Ajustar à área", "Preencher e recortar" };
    if (ImGui::Combo("Apresentação", &presentation, presentationItems, 2)) {
        m_settings.presentation = presentation == 1
            ? PreviewPresentationMode::Fill : PreviewPresentationMode::Fit;
        SaveSettings();
    }

    ImGui::Spacing();
    ImGui::TextColored({ 1.0f, 0.62f, 0.30f, 1.0f }, "DIAGNÓSTICO");
    ImGui::Separator();
    const std::string currentMode = telemetry.session.width > 0
        ? std::format("{} × {} @ {:.2f} FPS",
                      telemetry.session.width, telemetry.session.height,
                      telemetry.session.fps)
        : "Ainda sem modo negociado";
    ImGui::Text("Modo ativo: %s", currentMode.c_str());
    ImGui::Text("Formato de preview: %s",
        telemetry.session.format == FrameFormat::NV12 ? "NV12" : "BGRA");
    ImGui::Columns(2, "diagnostic metrics", false);
    ImGui::Text("Entrada"); ImGui::NextColumn(); ImGui::Text("%.2f FPS", frameStats.effectiveFPS); ImGui::NextColumn();
    ImGui::Text("Apresentados"); ImGui::NextColumn(); ImGui::Text("%.2f FPS", m_presentedFps); ImGui::NextColumn();
    ImGui::Text("Frames recebidos"); ImGui::NextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(telemetry.framesReceived)); ImGui::NextColumn();
    ImGui::Text("Descartados"); ImGui::NextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(telemetry.framesDropped)); ImGui::NextColumn();
    ImGui::Text("Pulados"); ImGui::NextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(telemetry.framesSkipped)); ImGui::NextColumn();
    ImGui::Text("Erros de captura"); ImGui::NextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(telemetry.captureErrors)); ImGui::NextColumn();
    ImGui::Text("Reconexões"); ImGui::NextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(telemetry.reconnectAttempts)); ImGui::NextColumn();
    ImGui::Text("Intervalo médio"); ImGui::NextColumn();
    ImGui::Text(frameStats.totalFrames > 1 ? "%.3f ms" : "indisponível",
                frameStats.intervalAvgMs); ImGui::NextColumn();
    ImGui::Text("Desvio padrão"); ImGui::NextColumn();
    ImGui::Text(frameStats.totalFrames > 1 ? "%.3f ms" : "indisponível",
                frameStats.intervalStdDev); ImGui::NextColumn();
    ImGui::Columns(1);

    if (ImGui::Button("Abrir log", { -1.0f, 0.0f })) OpenLog();
    if (ImGui::Button("Exportar diagnóstico", { -1.0f, 0.0f })) ExportDiagnostics();
    ImGui::Separator();
    ImGui::TextColored({ 0.63f, 0.70f, 0.76f, 1.0f }, "%s", m_status.c_str());
    if (!m_lastError.empty()) {
        ImGui::TextWrapped("%s", m_lastError.c_str());
    }
    ImGui::EndChild();
    ImGui::End();
}

void PreviewDashboard::OpenLog() {
    if (!std::filesystem::exists(m_logPath)) {
        SetStatus("Ainda não há arquivo de log");
        return;
    }
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", m_logPath.c_str(),
                                            nullptr, nullptr, SW_SHOWNORMAL);
    SetStatus(reinterpret_cast<INT_PTR>(result) > 32
        ? "Log aberto" : "Não foi possível abrir o log");
}

void PreviewDashboard::ExportDiagnostics() {
    const std::filesystem::path path = m_settingsPath.parent_path() / L"diagnostics.json";
    if (m_telemetry.ExportJson(WideToUtf8(path.wstring()))) {
        SetStatus("Diagnóstico exportado para LocalAppData\\FrameForge");
    } else {
        SetStatus("Falha ao exportar o diagnóstico");
    }
}

} // namespace frameforge
