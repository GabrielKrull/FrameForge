#include "virtual_camera/VirtualCameraSession.h"
#include "virtual_camera/VirtualCameraSource.h"

#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <iterator>
#include <iostream>
#include <string>

using Microsoft::WRL::ComPtr;

namespace frameforge::virtual_camera {

HRESULT RunSyntheticSession() {
    wchar_t sourceId[40]{};
    if (StringFromGUID2(SourceClsid, sourceId,
            static_cast<int>(std::size(sourceId))) == 0) {
        return E_UNEXPECTED;
    }

    ComPtr<IMFVirtualCamera> camera;
    HRESULT hr = MFCreateVirtualCamera(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_CurrentUser,
        L"FrameForge Synthetic",
        sourceId,
        nullptr,
        0,
        &camera);
    if (FAILED(hr)) return hr;

    hr = camera->Start(nullptr);
    if (FAILED(hr)) {
        camera->Shutdown();
        return hr;
    }

    std::cout << "FrameForge Synthetic Windows Virtual Camera is active.\n"
              << "Select it in OBS to view the generated color bars.\n"
              << "Press Enter here to stop and remove this session camera.\n";
    std::string line;
    std::getline(std::cin, line);

    const HRESULT stopHr = camera->Stop();
    const HRESULT shutdownHr = camera->Shutdown();
    return FAILED(stopHr) ? stopHr : shutdownHr;
}

} // namespace frameforge::virtual_camera
