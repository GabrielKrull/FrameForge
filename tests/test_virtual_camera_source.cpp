#include "virtual_camera/VirtualCameraSource.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <iostream>

using Microsoft::WRL::ComPtr;

extern "C" HRESULT STDAPICALLTYPE FrameForgeDllGetClassObject(
    REFCLSID clsid, REFIID iid, void** object);

namespace {

int failures = 0;

#define CHECK_HR(expr) do { \
    const HRESULT checkHr = (expr); \
    if (FAILED(checkHr)) { \
        std::cerr << "FAIL line " << __LINE__ << ": " #expr \
                  << " returned 0x" << std::hex << static_cast<unsigned long>(checkHr) \
                  << std::dec << "\n"; \
        ++failures; \
    } \
} while (false)

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << "FAIL line " << __LINE__ << ": " #condition "\n"; \
        ++failures; \
    } \
} while (false)

HRESULT NextEvent(IMFMediaEventGenerator* generator, IMFMediaEvent** event) {
    return generator->GetEvent(MF_EVENT_FLAG_NO_WAIT, event);
}

} // namespace

int main() {
    CHECK_HR(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    CHECK_HR(MFStartup(MF_VERSION));

    ComPtr<IClassFactory> factory;
    CHECK_HR(FrameForgeDllGetClassObject(frameforge::virtual_camera::SourceClsid,
        IID_PPV_ARGS(&factory)));
    if (!factory) return 1;

    ComPtr<IMFMediaSourceEx> source;
    CHECK_HR(factory->CreateInstance(nullptr, IID_PPV_ARGS(&source)));
    if (!source) return 1;

    ComPtr<IMFPresentationDescriptor> presentation;
    CHECK_HR(source->CreatePresentationDescriptor(&presentation));
    DWORD streamCount = 0;
    CHECK_HR(presentation->GetStreamDescriptorCount(&streamCount));
    CHECK(streamCount == 1);

    BOOL selected = FALSE;
    ComPtr<IMFStreamDescriptor> streamDescriptor;
    CHECK_HR(presentation->GetStreamDescriptorByIndex(0, &selected, &streamDescriptor));
    CHECK(selected == TRUE);

    ComPtr<IMFMediaTypeHandler> handler;
    CHECK_HR(streamDescriptor->GetMediaTypeHandler(&handler));
    ComPtr<IMFMediaType> mediaType;
    CHECK_HR(handler->GetMediaTypeByIndex(0, &mediaType));
    GUID major = GUID_NULL;
    GUID subtype = GUID_NULL;
    UINT32 width = 0, height = 0, fpsNumerator = 0, fpsDenominator = 0;
    CHECK_HR(mediaType->GetGUID(MF_MT_MAJOR_TYPE, &major));
    CHECK_HR(mediaType->GetGUID(MF_MT_SUBTYPE, &subtype));
    CHECK_HR(MFGetAttributeSize(mediaType.Get(), MF_MT_FRAME_SIZE, &width, &height));
    CHECK_HR(MFGetAttributeRatio(mediaType.Get(), MF_MT_FRAME_RATE,
        &fpsNumerator, &fpsDenominator));
    CHECK(major == MFMediaType_Video);
    CHECK(subtype == MFVideoFormat_RGB32);
    CHECK(width == 640 && height == 360);
    CHECK(fpsNumerator == 30 && fpsDenominator == 1);

    ComPtr<IMFMediaSource> sourceBase;
    CHECK_HR(source.As(&sourceBase));
    ComPtr<IMFMediaEventGenerator> sourceEvents;
    CHECK_HR(source.As(&sourceEvents));

    PROPVARIANT startPosition;
    PropVariantInit(&startPosition);
    CHECK_HR(source->Start(presentation.Get(), nullptr, &startPosition));

    ComPtr<IMFMediaStream2> stream;
    bool foundStream = false;
    for (int i = 0; i < 8; ++i) {
        ComPtr<IMFMediaEvent> event;
        HRESULT hr = NextEvent(sourceEvents.Get(), &event);
        if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
        CHECK_HR(hr);
        if (FAILED(hr)) break;
        MediaEventType type = MEUnknown;
        CHECK_HR(event->GetType(&type));
        if (type != MENewStream) continue;
        PROPVARIANT value;
        PropVariantInit(&value);
        CHECK_HR(event->GetValue(&value));
        if (value.vt == VT_UNKNOWN && value.punkVal) {
            CHECK_HR(value.punkVal->QueryInterface(IID_PPV_ARGS(&stream)));
            foundStream = static_cast<bool>(stream);
        }
        PropVariantClear(&value);
    }
    CHECK(foundStream);

    if (stream) {
        ComPtr<IMFMediaEventGenerator> streamEvents;
        CHECK_HR(stream.As(&streamEvents));
        CHECK_HR(stream->RequestSample(nullptr));
        bool foundSample = false;
        for (int i = 0; i < 8; ++i) {
            ComPtr<IMFMediaEvent> event;
            HRESULT hr = NextEvent(streamEvents.Get(), &event);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
            CHECK_HR(hr);
            if (FAILED(hr)) break;
            MediaEventType type = MEUnknown;
            CHECK_HR(event->GetType(&type));
            if (type != MEMediaSample) continue;
            PROPVARIANT value;
            PropVariantInit(&value);
            CHECK_HR(event->GetValue(&value));
            ComPtr<IMFSample> sample;
            if (value.vt == VT_UNKNOWN && value.punkVal)
                CHECK_HR(value.punkVal->QueryInterface(IID_PPV_ARGS(&sample)));
            PropVariantClear(&value);
            CHECK(static_cast<bool>(sample));
            if (sample) {
                LONGLONG timestamp = -1;
                LONGLONG duration = 0;
                CHECK_HR(sample->GetSampleTime(&timestamp));
                CHECK_HR(sample->GetSampleDuration(&duration));
                CHECK(timestamp >= 0);
                CHECK(duration == 333333);
                DWORD bufferCount = 0;
                CHECK_HR(sample->GetBufferCount(&bufferCount));
                CHECK(bufferCount == 1);
                ComPtr<IMFMediaBuffer> buffer;
                CHECK_HR(sample->GetBufferByIndex(0, &buffer));
                DWORD currentLength = 0;
                CHECK_HR(buffer->GetCurrentLength(&currentLength));
                CHECK(currentLength == 640u * 360u * 4u);
                foundSample = true;
            }
            break;
        }
        CHECK(foundSample);
    }

    CHECK_HR(source->Stop());
    CHECK_HR(source->Shutdown());

    // Exercise the source through the normal Media Foundation Source Reader,
    // in addition to the direct COM contract checks above.
    ComPtr<IMFMediaSourceEx> readerSource;
    CHECK_HR(factory->CreateInstance(nullptr, IID_PPV_ARGS(&readerSource)));
    if (readerSource) {
        ComPtr<IMFMediaSource> readerSourceBase;
        CHECK_HR(readerSource.As(&readerSourceBase));
        ComPtr<IMFSourceReader> reader;
        CHECK_HR(MFCreateSourceReaderFromMediaSource(
            readerSourceBase.Get(), nullptr, &reader));
        if (reader) {
            DWORD streamIndex = 0;
            DWORD flags = 0;
            LONGLONG timestamp = -1;
            ComPtr<IMFSample> sample;
            CHECK_HR(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                0, &streamIndex, &flags, &timestamp, &sample));
            CHECK(sample != nullptr);
            CHECK((flags & MF_SOURCE_READERF_ENDOFSTREAM) == 0);
            if (sample) {
                DWORD bufferCount = 0;
                CHECK_HR(sample->GetBufferCount(&bufferCount));
                CHECK(bufferCount == 1);
                ComPtr<IMFMediaBuffer> buffer;
                CHECK_HR(sample->GetBufferByIndex(0, &buffer));
                DWORD currentLength = 0;
                CHECK_HR(buffer->GetCurrentLength(&currentLength));
                CHECK(currentLength == 640u * 360u * 4u);
            }
            reader->Flush(MF_SOURCE_READER_ALL_STREAMS);
        }
        CHECK_HR(readerSource->Shutdown());
    }

    MFShutdown();
    CoUninitialize();

    if (failures != 0) {
        std::cerr << failures << " virtual camera source assertion(s) failed\n";
        return 1;
    }
    std::cout << "Synthetic Media Foundation source passed its contract checks\n";
    return 0;
}
