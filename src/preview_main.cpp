#include "core/common.h"
#include "preview/PreviewDashboard.h"

#include <cstdio>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc > 1 && (std::string_view(argv[1]) == "--help" ||
                     std::string_view(argv[1]) == "-h")) {
        std::puts(
            "FrameForgePreview — configurable live capture preview\n"
            "\n"
            "Open the window to select a video device and one of its native\n"
            "Media Foundation modes. Preferences are stored in LocalAppData.\n"
            "Close the window to stop capture and exit.");
        return 0;
    }

    frameforge::PreviewDashboard app;
    return app.Run();
}
