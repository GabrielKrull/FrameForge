// Integration probe for the official Microsoft Windows-Camera sample source.
// The camera is session-scoped and is removed before this process exits.
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// GUIDs defined by Microsoft's VirtualCameraMediaSource sample.
static constexpr GUID kSampleSourceClsid =
    { 0x7b89b92e, 0xfe71, 0x42d0, { 0x8a, 0x41, 0xe1, 0x37, 0xd0, 0x6e, 0xa1, 0x84 } };
static constexpr GUID kSampleCameraKind =
    { 0xc7f7c57b, 0xdf30, 0x41d0, { 0xaf, 0xfc, 0x15, 0x20, 0x1c, 0xdf, 0x92, 0x0d } };

static constexpr wchar_t kCameraName[] = L"FrameForge Phase 5 Probe";

static void PrintHr(const wchar_t* operation, HRESULT hr) {
    std::fwprintf(stderr, L"%ls failed: 0x%08X\n", operation,
                  static_cast<unsigned>(hr));
}

static HRESULT FindProbeCamera(IMFActivate** activator) {
    if (!activator) return E_POINTER;
    *activator = nullptr;

    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 1);
    if (FAILED(hr)) return hr;
    hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                             MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) return hr;

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(attributes.Get(), &devices, &count);
    if (FAILED(hr)) return hr;

    HRESULT result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    for (UINT32 i = 0; i < count; ++i) {
        WCHAR* name = nullptr;
        UINT32 length = 0;
        const HRESULT nameResult = devices[i]->GetAllocatedString(
            MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length);
        if (SUCCEEDED(nameResult) && name) {
            const std::wstring friendlyName(name, length);
            if (friendlyName.find(kCameraName) != std::wstring::npos) {
                *activator = devices[i];
                (*activator)->AddRef();
                result = S_OK;
            }
            CoTaskMemFree(name);
        }
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return result;
}

int wmain() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        PrintHr(L"CoInitializeEx", hr);
        return 1;
    }

    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) {
        PrintHr(L"MFStartup", hr);
        CoUninitialize();
        return 1;
    }

    ComPtr<IMFVirtualCamera> camera;
    ComPtr<IMFActivate> activator;
    bool started = false;
    int exitCode = 1;
    hr = MFCreateVirtualCamera(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_CurrentUser,
        kCameraName,
        L"{7B89B92E-FE71-42D0-8A41-E137D06EA184}",
        nullptr,
        0,
        &camera);
    if (FAILED(hr)) {
        PrintHr(L"MFCreateVirtualCamera", hr);
        goto cleanup;
    }

    // SimpleMediaSource is value 0 in the sample's VirtualCameraKind enum.
    hr = camera->SetUINT32(kSampleCameraKind, 0);
    if (FAILED(hr)) {
        PrintHr(L"IMFVirtualCamera::SetUINT32(VCAM_KIND)", hr);
        goto cleanup;
    }
    hr = camera->Start(nullptr);
    if (FAILED(hr)) {
        PrintHr(L"IMFVirtualCamera::Start", hr);
        goto cleanup;
    }
    started = true;
    std::wprintf(L"Started session camera: %ls\n", kCameraName);

    hr = FindProbeCamera(&activator);
    if (FAILED(hr)) {
        PrintHr(L"MFEnumDeviceSources (probe camera)", hr);
        goto cleanup;
    }
    std::wprintf(L"Probe camera is visible to Media Foundation.\n");

    {
        ComPtr<IMFMediaSource> source;
        hr = activator->ActivateObject(IID_PPV_ARGS(&source));
        if (FAILED(hr)) {
            PrintHr(L"IMFActivate::ActivateObject", hr);
            goto cleanup;
        }

        ComPtr<IMFSourceReader> reader;
        hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader);
        if (FAILED(hr)) {
            PrintHr(L"MFCreateSourceReaderFromMediaSource", hr);
            source->Shutdown();
            goto cleanup;
        }

        ComPtr<IMFMediaType> nativeType;
        hr = reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                        0, &nativeType);
        if (FAILED(hr)) {
            PrintHr(L"GetNativeMediaType", hr);
            source->Shutdown();
            goto cleanup;
        }

        GUID subtype{};
        UINT64 frameSize = 0;
        UINT64 frameRate = 0;
        (void)nativeType->GetGUID(MF_MT_SUBTYPE, &subtype);
        (void)nativeType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize);
        (void)nativeType->GetUINT64(MF_MT_FRAME_RATE, &frameRate);
        std::wprintf(L"Native media type: %ux%u, subtype=%08X, rate=%u/%u\n",
            static_cast<UINT32>(frameSize >> 32),
            static_cast<UINT32>(frameSize & 0xffffffffu), subtype.Data1,
            static_cast<UINT32>(frameRate >> 32),
            static_cast<UINT32>(frameRate & 0xffffffffu));

        hr = reader->SetCurrentMediaType(
            MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, nativeType.Get());
        if (FAILED(hr)) {
            PrintHr(L"SetCurrentMediaType", hr);
            source->Shutdown();
            goto cleanup;
        }

        UINT64 samples = 0;
        LONGLONG firstTimestamp = 0;
        LONGLONG lastTimestamp = 0;
        while (samples < 120) {
            DWORD streamIndex = 0;
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            ComPtr<IMFSample> sample;
            hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                &streamIndex, &flags, &timestamp, &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) || !sample) {
                if (SUCCEEDED(hr)) hr = E_FAIL;
                PrintHr(L"ReadSample", hr);
                break;
            }
            if (samples == 0) firstTimestamp = timestamp;
            lastTimestamp = timestamp;
            ++samples;
        }
        const double span = samples > 1
            ? static_cast<double>(lastTimestamp - firstTimestamp) / 10'000'000.0
            : 0.0;
        std::wprintf(L"Samples read: %llu, span: %.3f s, result=0x%08X\n",
            static_cast<unsigned long long>(samples), span,
            static_cast<unsigned>(hr));
        source->Shutdown();
        if (SUCCEEDED(hr) && samples == 120) exitCode = 0;
    }

cleanup:
    if (started) {
        const HRESULT stopResult = camera->Stop();
        if (FAILED(stopResult)) PrintHr(L"IMFVirtualCamera::Stop", stopResult);
        const HRESULT removeResult = camera->Remove();
        if (FAILED(removeResult)) PrintHr(L"IMFVirtualCamera::Remove", removeResult);
    }
    if (camera) camera->Shutdown();
    MFShutdown();
    CoUninitialize();
    return exitCode;
}
