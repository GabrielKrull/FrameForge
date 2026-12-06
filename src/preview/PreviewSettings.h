#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace frameforge {

enum class PreviewPresentationMode : uint32_t {
    Fit = 0,
    Fill = 1,
};

struct PreviewSettings {
    std::string deviceSymbolicLink;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t fpsNum = 0;
    uint32_t fpsDen = 1;
    std::string subtype;
    bool verticalSync = true;
    PreviewPresentationMode presentation = PreviewPresentationMode::Fit;
};

std::filesystem::path PreviewSettingsPath();
bool LoadPreviewSettings(const std::filesystem::path& path,
                         PreviewSettings& settings);
bool SavePreviewSettings(const std::filesystem::path& path,
                         const PreviewSettings& settings);

} // namespace frameforge
