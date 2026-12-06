#include "preview/PreviewSettings.h"

#include <windows.h>
#include <shlobj.h>

#include <charconv>
#include <fstream>
#include <iterator>
#include <string_view>

namespace frameforge {
namespace {

std::string Escape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n') { out += "\\n"; continue; }
        if (c == '\r') { out += "\\r"; continue; }
        out.push_back(c);
    }
    return out;
}

bool ReadString(std::string_view json, std::string_view key, std::string& out) {
    const std::string token = '"' + std::string(key) + '"';
    size_t pos = json.find(token);
    if (pos == std::string_view::npos) return false;
    pos = json.find(':', pos + token.size());
    if (pos == std::string_view::npos) return false;
    pos = json.find('"', pos + 1);
    if (pos == std::string_view::npos) return false;
    ++pos;
    out.clear();
    bool escaped = false;
    for (; pos < json.size(); ++pos) {
        const char c = json[pos];
        if (escaped) {
            out.push_back(c == 'n' ? '\n' : c == 'r' ? '\r' : c);
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == '"') {
            return true;
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool ReadNumber(std::string_view json, std::string_view key, uint32_t& out) {
    const std::string token = '"' + std::string(key) + '"';
    size_t pos = json.find(token);
    if (pos == std::string_view::npos) return false;
    pos = json.find(':', pos + token.size());
    if (pos == std::string_view::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    const char* begin = json.data() + pos;
    const char* end = json.data() + json.size();
    auto result = std::from_chars(begin, end, out);
    return result.ec == std::errc{};
}

bool ReadBool(std::string_view json, std::string_view key, bool& out) {
    const std::string token = '"' + std::string(key) + '"';
    size_t pos = json.find(token);
    if (pos == std::string_view::npos) return false;
    pos = json.find(':', pos + token.size());
    if (pos == std::string_view::npos) return false;
    pos = json.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string_view::npos) return false;
    if (json.substr(pos, 4) == "true") { out = true; return true; }
    if (json.substr(pos, 5) == "false") { out = false; return true; }
    return false;
}

} // namespace

std::filesystem::path PreviewSettingsPath() {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                    nullptr, &localAppData))) {
        return std::filesystem::current_path() / L"FrameForgePreview.json";
    }
    std::filesystem::path directory(localAppData);
    CoTaskMemFree(localAppData);
    directory /= L"FrameForge";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    return directory / L"preview.json";
}

bool LoadPreviewSettings(const std::filesystem::path& path,
                         PreviewSettings& settings) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::string json((std::istreambuf_iterator<char>(file)), {});
    ReadString(json, "device_symbolic_link", settings.deviceSymbolicLink);
    ReadNumber(json, "width", settings.width);
    ReadNumber(json, "height", settings.height);
    ReadNumber(json, "fps_num", settings.fpsNum);
    ReadNumber(json, "fps_den", settings.fpsDen);
    ReadString(json, "subtype", settings.subtype);
    ReadBool(json, "vsync", settings.verticalSync);
    uint32_t presentation = 0;
    if (ReadNumber(json, "presentation", presentation)) {
        settings.presentation = presentation == 1
            ? PreviewPresentationMode::Fill : PreviewPresentationMode::Fit;
    }
    if (settings.fpsDen == 0) settings.fpsDen = 1;
    return true;
}

bool SavePreviewSettings(const std::filesystem::path& path,
                         const PreviewSettings& settings) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file << "{\n"
         << "  \"device_symbolic_link\": \"" << Escape(settings.deviceSymbolicLink) << "\",\n"
         << "  \"width\": " << settings.width << ",\n"
         << "  \"height\": " << settings.height << ",\n"
         << "  \"fps_num\": " << settings.fpsNum << ",\n"
         << "  \"fps_den\": " << settings.fpsDen << ",\n"
         << "  \"subtype\": \"" << Escape(settings.subtype) << "\",\n"
         << "  \"vsync\": " << (settings.verticalSync ? "true" : "false") << ",\n"
         << "  \"presentation\": " << static_cast<uint32_t>(settings.presentation) << "\n"
         << "}\n";
    return static_cast<bool>(file);
}

} // namespace frameforge
