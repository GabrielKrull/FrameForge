#include "virtual_camera/VirtualCameraSource.h"

#include <windows.h>
#include <unknwn.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <ksmedia.h>
#include <wrl.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <new>
#include <string>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

namespace {
HMODULE g_module = nullptr;
}

namespace frameforge::virtual_camera {
namespace {

constexpr UINT32 kWidth = 640;
constexpr UINT32 kHeight = 360;
constexpr UINT32 kFps = 30;
constexpr DWORD kStreamId = 0;
constexpr LONGLONG kFrameDuration = 10'000'000 / kFps;

std::atomic_ulong g_liveObjects{ 0 };
std::atomic_ulong g_serverLocks{ 0 };

HRESULT MakeVideoType(IMFMediaType** result) {
    if (!result) return E_POINTER;
    *result = nullptr;

    ComPtr<IMFMediaType> type;
    HRESULT hr = MFCreateMediaType(&type);
    if (FAILED(hr)) return hr;
    if (FAILED(hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(hr = type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) ||
        FAILED(hr = MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight)) ||
        FAILED(hr = MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, kFps, 1)) ||
        FAILED(hr = MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1)) ||
        FAILED(hr = type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) ||
        FAILED(hr = type->SetUINT32(MF_MT_DEFAULT_STRIDE, kWidth * 4)) ||
        FAILED(hr = type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE)) ||
        FAILED(hr = type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE))) {
        return hr;
    }
    return type.CopyTo(result);
}

HRESULT MakeStreamDescriptor(IMFStreamDescriptor** result) {
    if (!result) return E_POINTER;
    *result = nullptr;
    ComPtr<IMFMediaType> type;
    HRESULT hr = MakeVideoType(&type);
    if (FAILED(hr)) return hr;

    IMFMediaType* types[] = { type.Get() };
    ComPtr<IMFStreamDescriptor> descriptor;
    hr = MFCreateStreamDescriptor(kStreamId, 1, types, &descriptor);
    if (FAILED(hr)) return hr;

    if (FAILED(hr = descriptor->SetGUID(
            MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE)) ||
        FAILED(hr = descriptor->SetUINT32(MF_DEVICESTREAM_STREAM_ID, kStreamId))) {
        return hr;
    }
    return descriptor.CopyTo(result);
}

HRESULT FillSyntheticSample(IMFSample** result, UINT64 sequence) {
    if (!result) return E_POINTER;
    *result = nullptr;

    constexpr DWORD bytes = kWidth * kHeight * 4;
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
    if (FAILED(hr)) return hr;

    BYTE* pixels = nullptr;
    DWORD maxLength = 0;
    DWORD currentLength = 0;
    hr = buffer->Lock(&pixels, &maxLength, &currentLength);
    if (FAILED(hr)) return hr;
    if (maxLength < bytes) {
        buffer->Unlock();
        return E_UNEXPECTED;
    }

    // Moving color bars plus a sequence-dependent green component make each
    // delivered sample distinguishable without any physical capture device.
    constexpr UINT32 barWidth = kWidth / 8;
    const UINT32 phase = static_cast<UINT32>(sequence % 8);
    for (UINT32 y = 0; y < kHeight; ++y) {
        for (UINT32 x = 0; x < kWidth; ++x) {
            const UINT32 bar = ((x + phase * barWidth) / barWidth) % 8;
            const bool top = y < kHeight / 2;
            const BYTE r = (bar & 4) ? 0xFF : 0;
            const BYTE g = (bar & 2) ? 0xFF : 0;
            const BYTE b = (bar & 1) ? 0xFF : 0;
            const size_t offset = (static_cast<size_t>(y) * kWidth + x) * 4;
            pixels[offset + 0] = b;
            pixels[offset + 1] = top ? static_cast<BYTE>((g + sequence * 7) & 0xFF) : g;
            pixels[offset + 2] = r;
            pixels[offset + 3] = 0xFF;
        }
    }

    hr = buffer->Unlock();
    if (FAILED(hr)) return hr;
    hr = buffer->SetCurrentLength(bytes);
    if (FAILED(hr)) return hr;

    ComPtr<IMFSample> sample;
    hr = MFCreateSample(&sample);
    if (FAILED(hr)) return hr;
    if (FAILED(hr = sample->AddBuffer(buffer.Get()))) return hr;

    const LONGLONG now = MFGetSystemTime(); // QPC-derived 100 ns timeline.
    if (FAILED(hr = sample->SetSampleTime(now)) ||
        FAILED(hr = sample->SetSampleDuration(kFrameDuration))) {
        return hr;
    }
    return sample.CopyTo(result);
}

class SyntheticMediaSource;

class SyntheticMediaStream final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                          Microsoft::WRL::ChainInterfaces<IMFMediaStream2,
                              IMFMediaStream, IMFMediaEventGenerator>> {
public:
    SyntheticMediaStream() { ++g_liveObjects; }
    ~SyntheticMediaStream() { --g_liveObjects; }

    HRESULT Initialize(IMFMediaSource* parent) {
        std::lock_guard lock(m_lock);
        m_parent = parent;
        HRESULT hr = MFCreateEventQueue(&m_events);
        if (FAILED(hr)) return hr;
        return MakeStreamDescriptor(&m_descriptor);
    }

    void DetachParent() { m_parent = nullptr; }
    void Shutdown() {
        ComPtr<IMFMediaEventQueue> events;
        {
            std::lock_guard lock(m_lock);
            m_parent = nullptr;
            events = std::move(m_events);
            m_descriptor.Reset();
            m_state = MF_STREAM_STATE_STOPPED;
        }
        if (events) events->Shutdown();
    }

    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** event) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->GetEvent(flags, event) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->BeginGetEvent(callback, state) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->EndGetEvent(result, event) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extendedType,
        HRESULT status, const PROPVARIANT* eventValue) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->QueueEventParamVar(type, extendedType, status, eventValue)
                      : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** source) override {
        if (!source) return E_POINTER;
        *source = nullptr;
        ComPtr<IMFMediaSource> parent;
        {
            std::lock_guard lock(m_lock);
            if (!m_parent) return MF_E_SHUTDOWN;
            parent = m_parent;
        }
        return parent.CopyTo(source);
    }
    HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        *descriptor = nullptr;
        std::lock_guard lock(m_lock);
        if (!m_descriptor) return MF_E_SHUTDOWN;
        return m_descriptor.CopyTo(descriptor);
    }
    HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* token) override {
        std::lock_guard lock(m_lock);
        if (!m_events) return MF_E_SHUTDOWN;
        if (m_state != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;
        ComPtr<IMFSample> sample;
        HRESULT hr = FillSyntheticSample(&sample, m_sequence++);
        if (FAILED(hr)) return hr;
        if (token && FAILED(hr = sample->SetUnknown(MFSampleExtension_Token, token))) return hr;
        return m_events->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
    }
    HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE state) override {
        std::lock_guard lock(m_lock);
        if (!m_events) return MF_E_SHUTDOWN;
        if (state != MF_STREAM_STATE_STOPPED && state != MF_STREAM_STATE_RUNNING)
            return MF_E_INVALIDREQUEST;
        m_state = state;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE* state) override {
        if (!state) return E_POINTER;
        std::lock_guard lock(m_lock);
        if (!m_events) return MF_E_SHUTDOWN;
        *state = m_state;
        return S_OK;
    }

    ComPtr<IMFStreamDescriptor> Descriptor() const {
        std::lock_guard lock(m_lock);
        return m_descriptor;
    }

private:
    ComPtr<IMFMediaEventQueue> GetEventQueue() const {
        std::lock_guard lock(m_lock);
        return m_events;
    }

    mutable std::mutex m_lock;
    IMFMediaSource* m_parent = nullptr; // weak; cleared by source Shutdown.
    ComPtr<IMFMediaEventQueue> m_events;
    ComPtr<IMFStreamDescriptor> m_descriptor;
    MF_STREAM_STATE m_state = MF_STREAM_STATE_STOPPED;
    UINT64 m_sequence = 0;
};

class SyntheticMediaSource final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                          Microsoft::WRL::ChainInterfaces<IMFMediaSourceEx,
                              IMFMediaSource, IMFMediaEventGenerator>,
                          IMFGetService, IKsControl> {
public:
    SyntheticMediaSource() { ++g_liveObjects; }
    ~SyntheticMediaSource() {
        Shutdown();
        --g_liveObjects;
    }

    HRESULT Initialize() {
        HRESULT hr = MFCreateEventQueue(&m_events);
        if (FAILED(hr)) return hr;
        hr = MFCreateAttributes(&m_attributes, 2);
        if (FAILED(hr)) return hr;
        m_stream = Make<SyntheticMediaStream>();
        if (!m_stream) return E_OUTOFMEMORY;
        ComPtr<IMFMediaSource> self;
        hr = QueryInterface(IID_PPV_ARGS(&self));
        if (FAILED(hr)) return hr;
        return m_stream->Initialize(self.Get());
    }

    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** event) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->GetEvent(flags, event) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->BeginGetEvent(callback, state) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->EndGetEvent(result, event) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extendedType,
        HRESULT status, const PROPVARIANT* eventValue) override {
        ComPtr<IMFMediaEventQueue> events = GetEventQueue();
        return events ? events->QueueEventParamVar(type, extendedType, status, eventValue)
                      : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        std::lock_guard lock(m_lock);
        if (!m_events) return MF_E_SHUTDOWN;
        *characteristics = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(
        IMFPresentationDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        *descriptor = nullptr;
        std::lock_guard lock(m_lock);
        if (!m_events || !m_stream) return MF_E_SHUTDOWN;
        auto streamDescriptor = m_stream->Descriptor();
        if (!streamDescriptor) return MF_E_SHUTDOWN;
        IMFStreamDescriptor* streams[] = { streamDescriptor.Get() };
        HRESULT hr = MFCreatePresentationDescriptor(1, streams, descriptor);
        if (SUCCEEDED(hr)) hr = (*descriptor)->SelectStream(0);
        if (FAILED(hr) && *descriptor) { (*descriptor)->Release(); *descriptor = nullptr; }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* descriptor,
        const GUID* timeFormat, const PROPVARIANT* startPosition) override {
        std::lock_guard lock(m_lock);
        if (!descriptor || !m_events || !m_stream) return E_INVALIDARG;
        if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        if (startPosition && startPosition->vt != VT_EMPTY &&
            !(startPosition->vt == VT_I8 && startPosition->hVal.QuadPart == 0))
            return MF_E_UNSUPPORTED_TIME_FORMAT;
        DWORD count = 0;
        HRESULT hr = descriptor->GetStreamDescriptorCount(&count);
        if (FAILED(hr) || count != 1) return FAILED(hr) ? hr : MF_E_INVALIDSTREAMNUMBER;
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> actual;
        hr = descriptor->GetStreamDescriptorByIndex(0, &selected, &actual);
        if (FAILED(hr)) return hr;
        if (!selected) return MF_E_INVALIDREQUEST;

        hr = m_stream->SetStreamState(MF_STREAM_STATE_RUNNING);
        if (FAILED(hr)) return hr;
        ComPtr<IUnknown> streamUnknown;
        hr = m_stream.As(&streamUnknown);
        if (FAILED(hr)) return hr;
        if (FAILED(hr = m_events->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK,
                                                     streamUnknown.Get())) ||
            FAILED(hr = m_events->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK,
                                                     nullptr)) ||
            FAILED(hr = m_stream->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, nullptr)))
            return hr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        std::lock_guard lock(m_lock);
        if (!m_events) return MF_E_SHUTDOWN;
        if (m_stream) {
            m_stream->SetStreamState(MF_STREAM_STATE_STOPPED);
            m_stream->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, nullptr);
        }
        return m_events->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        std::lock_guard lock(m_lock);
        return m_events ? MF_E_INVALID_STATE_TRANSITION : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        ComPtr<IMFMediaEventQueue> events;
        ComPtr<SyntheticMediaStream> stream;
        {
            std::lock_guard lock(m_lock);
            events = std::move(m_events);
            stream = std::move(m_stream);
            m_attributes.Reset();
        }
        if (stream) stream->Shutdown();
        if (events) events->Shutdown();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSourceAttributes(IMFAttributes** attributes) override {
        if (!attributes) return E_POINTER;
        *attributes = nullptr;
        std::lock_guard lock(m_lock);
        return m_attributes ? m_attributes.CopyTo(attributes) : MF_E_SHUTDOWN;
    }
    HRESULT STDMETHODCALLTYPE GetStreamAttributes(DWORD streamId,
        IMFAttributes** attributes) override {
        if (!attributes) return E_POINTER;
        *attributes = nullptr;
        if (streamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
        ComPtr<SyntheticMediaStream> stream;
        {
            std::lock_guard lock(m_lock);
            stream = m_stream;
        }
        if (!stream) return MF_E_SHUTDOWN;
        auto descriptor = stream->Descriptor();
        if (!descriptor) return MF_E_SHUTDOWN;
        ComPtr<IMFAttributes> streamAttributes;
        HRESULT hr = descriptor.As(&streamAttributes);
        return FAILED(hr) ? hr : streamAttributes.CopyTo(attributes);
    }
    HRESULT STDMETHODCALLTYPE SetD3DManager(IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID, REFIID, LPVOID* object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }

    HRESULT STDMETHODCALLTYPE KsProperty(PKSPROPERTY, ULONG, PVOID, ULONG,
        ULONG* bytesReturned) override {
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE KsMethod(PKSMETHOD, ULONG, PVOID, ULONG,
        ULONG* bytesReturned) override {
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
    HRESULT STDMETHODCALLTYPE KsEvent(PKSEVENT, ULONG, PVOID, ULONG,
        ULONG* bytesReturned) override {
        if (bytesReturned) *bytesReturned = 0;
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }

private:
    ComPtr<IMFMediaEventQueue> GetEventQueue() const {
        std::lock_guard lock(m_lock);
        return m_events;
    }

    mutable std::mutex m_lock;
    ComPtr<IMFMediaEventQueue> m_events;
    ComPtr<IMFAttributes> m_attributes;
    ComPtr<SyntheticMediaStream> m_stream;
};

class SourceClassFactory final : public IClassFactory {
public:
    SourceClassFactory() { ++g_liveObjects; }
    ~SourceClassFactory() { --g_liveObjects; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) {
            *object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --m_refs;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid,
        void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto source = Make<SyntheticMediaSource>();
        if (!source) return E_OUTOFMEMORY;
        HRESULT hr = source->Initialize();
        if (FAILED(hr)) return hr;
        return source->QueryInterface(iid, object);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) ++g_serverLocks;
        else if (g_serverLocks.load() > 0) --g_serverLocks;
        return S_OK;
    }
private:
    std::atomic_ulong m_refs{ 1 };
};

} // namespace
} // namespace frameforge::virtual_camera

extern "C" HRESULT STDAPICALLTYPE
FrameForgeDllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    using namespace frameforge::virtual_camera;
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != SourceClsid) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) SourceClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(iid, object);
    factory->Release();
    return hr;
}

extern "C" HRESULT STDAPICALLTYPE FrameForgeDllCanUnloadNow() {
    using namespace frameforge::virtual_camera;
    return (g_liveObjects.load() == 0 && g_serverLocks.load() == 0) ? S_OK : S_FALSE;
}

namespace {

HRESULT GetSourceClsidText(wchar_t* text, int capacity) {
    if (!text || capacity <= 0) return E_INVALIDARG;
    return StringFromGUID2(frameforge::virtual_camera::SourceClsid,
        text, capacity) != 0 ? S_OK : E_FAIL;
}

HRESULT RegisterSourceClass() {
    if (!g_module) return E_UNEXPECTED;

    wchar_t modulePath[32768]{};
    const DWORD pathLength = GetModuleFileNameW(g_module, modulePath,
        static_cast<DWORD>(std::size(modulePath)));
    if (pathLength == 0 || pathLength >= std::size(modulePath))
        return HRESULT_FROM_WIN32(GetLastError());

    wchar_t clsidText[40]{};
    HRESULT hr = GetSourceClsidText(clsidText, static_cast<int>(std::size(clsidText)));
    if (FAILED(hr)) return hr;
    const std::wstring clsidPath =
        std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsidText;
    HKEY clsidKey = nullptr;
    LONG status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, clsidPath.c_str(), 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &clsidKey, nullptr);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);

    status = RegSetValueExW(clsidKey, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(L"FrameForge Synthetic Camera Source"),
        static_cast<DWORD>(sizeof(L"FrameForge Synthetic Camera Source")));
    RegCloseKey(clsidKey);
    if (status != ERROR_SUCCESS) {
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidPath.c_str());
        return HRESULT_FROM_WIN32(status);
    }

    const std::wstring serverPath = clsidPath + L"\\InprocServer32";
    HKEY serverKey = nullptr;
    status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, serverPath.c_str(), 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &serverKey, nullptr);
    if (status != ERROR_SUCCESS) {
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidPath.c_str());
        return HRESULT_FROM_WIN32(status);
    }
    status = RegSetValueExW(serverKey, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(modulePath),
        static_cast<DWORD>((pathLength + 1) * sizeof(wchar_t)));
    if (status == ERROR_SUCCESS) {
        constexpr wchar_t threadingModel[] = L"Both";
        status = RegSetValueExW(serverKey, L"ThreadingModel", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(threadingModel), sizeof(threadingModel));
    }
    RegCloseKey(serverKey);
    if (status != ERROR_SUCCESS) RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidPath.c_str());
    return status == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT UnregisterSourceClass() {
    wchar_t clsidText[40]{};
    HRESULT hr = GetSourceClsidText(clsidText, static_cast<int>(std::size(clsidText)));
    if (FAILED(hr)) return hr;
    const std::wstring clsidPath =
        std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsidText;
    const LONG status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidPath.c_str());
    return (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND ||
            status == ERROR_PATH_NOT_FOUND)
        ? S_OK : HRESULT_FROM_WIN32(status);
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_module = nullptr;
    }
    return TRUE;
}

extern "C" HRESULT STDAPICALLTYPE FrameForgeDllRegisterServer() {
    return RegisterSourceClass();
}

extern "C" HRESULT STDAPICALLTYPE FrameForgeDllUnregisterServer() {
    return UnregisterSourceClass();
}
