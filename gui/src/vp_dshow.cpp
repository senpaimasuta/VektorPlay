// VektorPlay: DirectShow capture source (see vp_dshow.h).
#include "vp_dshow.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#endif

#include <algorithm>
#include <cwctype>
#include <cstdio>

namespace vp {

const char *dsFormatName(DsFormat f)
{
    switch (f) {
    case DsFormat::MJPEG: return "MJPEG";
    case DsFormat::YUY2: return "YUY2";
    case DsFormat::NV12: return "NV12";
    default: return "?";
    }
}

#ifdef _WIN32

// --- Sample Grabber / Null Renderer (qedit.dll; the header is no longer in the Windows SDK) ---
static const CLSID kClsidSampleGrabber = { 0xC1F400A0, 0x3F08, 0x11d3, { 0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };
static const CLSID kClsidNullRenderer = { 0xC1F400A4, 0x3F08, 0x11d3, { 0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };
static const IID kIidSampleGrabber = { 0x6B652FFF, 0x11FE, 0x4fce, { 0x92, 0xAD, 0x02, 0x66, 0xB5, 0xD7, 0xC7, 0x8F } };
static const IID kIidSampleGrabberCB = { 0x0579154A, 0x2B53, 0x4994, { 0xB0, 0xD0, 0xE7, 0x73, 0x14, 0x8E, 0xFF, 0x85 } };
static const GUID kSubtypeMJPG = { 0x47504A4D, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kSubtypeYUY2 = { 0x32595559, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kSubtypeNV12 = { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

struct ISampleGrabberCBX : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double sample_time, IMediaSample *sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double sample_time, BYTE *buffer, long length) = 0;
};

struct ISampleGrabberX : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL one_shot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE *type) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE *type) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long *size, long *buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample **sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCBX *callback, long which) = 0;
};

template<typename T> static void safeRelease(T *&p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static void freeMediaType(AM_MEDIA_TYPE *mt)
{
    if (!mt)
        return;
    if (mt->cbFormat && mt->pbFormat)
        CoTaskMemFree(mt->pbFormat);
    if (mt->pUnk)
        mt->pUnk->Release();
    CoTaskMemFree(mt);
}

static std::string hrText(const char *what, HRESULT hr)
{
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

static std::wstring lower(std::wstring s)
{
    for (auto &c : s)
        c = wchar_t(std::towlower(c));
    return s;
}

// "\\?\usb#vid_..&pid_..#serial#{interface-guid}\global" -> part before the interface GUID,
// so Media Foundation ids (used by Qt) match DirectShow device paths.
static std::wstring deviceKey(const std::wstring &path)
{
    std::wstring p = lower(path);
    const auto pos = p.rfind(L"#{");
    return pos == std::wstring::npos ? p : p.substr(0, pos);
}

class GrabberCallback : public ISampleGrabberCBX
{
public:
    DShowSource::FrameCallback callback;
    DsMode mode;
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid == IID_IUnknown || riid == kIidSampleGrabberCB) {
            *ppv = static_cast<ISampleGrabberCBX *>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP SampleCB(double, IMediaSample *sample) override
    {
        if (!sample || !callback)
            return S_OK;
        BYTE *data = nullptr;
        if (FAILED(sample->GetPointer(&data)) || !data)
            return S_OK;
        const long size = sample->GetActualDataLength();
        if (size > 0)
            callback(data, size_t(size), mode);
        return S_OK;
    }
    STDMETHODIMP BufferCB(double, BYTE *, long) override { return S_OK; }
};

struct DShowSource::Impl
{
    IGraphBuilder *graph = nullptr;
    ICaptureGraphBuilder2 *builder = nullptr;
    IBaseFilter *source = nullptr;
    IBaseFilter *grabber_filter = nullptr;
    ISampleGrabberX *grabber = nullptr;
    IBaseFilter *null_renderer = nullptr;
    IMediaControl *control = nullptr;
    IPin *capture_pin = nullptr;
    IAMStreamConfig *config = nullptr;
    GrabberCallback cb;
    std::vector<DsMode> modes;
    bool running = false;

    void releaseAll()
    {
        if (control && running)
            control->Stop();
        running = false;
        if (grabber)
            grabber->SetCallback(nullptr, 0);
        safeRelease(control);
        safeRelease(config);
        safeRelease(capture_pin);
        safeRelease(null_renderer);
        safeRelease(grabber);
        safeRelease(grabber_filter);
        safeRelease(source);
        safeRelease(builder);
        safeRelease(graph);
        cb.callback = nullptr;
    }

    static IPin *firstPin(IBaseFilter *filter, PIN_DIRECTION dir)
    {
        IEnumPins *pins = nullptr;
        if (FAILED(filter->EnumPins(&pins)))
            return nullptr;
        IPin *pin = nullptr;
        IPin *found = nullptr;
        while (pins->Next(1, &pin, nullptr) == S_OK) {
            PIN_DIRECTION d;
            if (SUCCEEDED(pin->QueryDirection(&d)) && d == dir) {
                found = pin;
                break;
            }
            pin->Release();
        }
        pins->Release();
        return found;
    }

    static bool readMode(const AM_MEDIA_TYPE *mt, const VIDEO_STREAM_CONFIG_CAPS &caps, DsMode &mode)
    {
        if (!mt || mt->majortype != MEDIATYPE_Video || !mt->pbFormat)
            return false;
        const BITMAPINFOHEADER *bmi = nullptr;
        REFERENCE_TIME interval = 0;
        if (mt->formattype == FORMAT_VideoInfo && mt->cbFormat >= sizeof(VIDEOINFOHEADER)) {
            auto *vih = reinterpret_cast<const VIDEOINFOHEADER *>(mt->pbFormat);
            bmi = &vih->bmiHeader;
            interval = vih->AvgTimePerFrame;
        } else if (mt->formattype == FORMAT_VideoInfo2 && mt->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
            auto *vih = reinterpret_cast<const VIDEOINFOHEADER2 *>(mt->pbFormat);
            bmi = &vih->bmiHeader;
            interval = vih->AvgTimePerFrame;
        }
        if (!bmi)
            return false;
        if (caps.MinFrameInterval > 0)
            interval = caps.MinFrameInterval;   // fastest rate the mode supports
        mode.width = bmi->biWidth;
        mode.height = std::abs(bmi->biHeight);
        mode.fps = interval > 0 ? 10000000.0 / double(interval) : 0;
        if (mt->subtype == kSubtypeMJPG)
            mode.format = DsFormat::MJPEG;
        else if (mt->subtype == kSubtypeYUY2)
            mode.format = DsFormat::YUY2;
        else if (mt->subtype == kSubtypeNV12)
            mode.format = DsFormat::NV12;
        else
            mode.format = DsFormat::Other;
        return mode.width > 0 && mode.height > 0 && mode.format != DsFormat::Other;
    }
};

DShowSource::DShowSource() : d(new Impl) {}
DShowSource::~DShowSource() { d->releaseAll(); }
bool DShowSource::compiledIn() { return true; }
const std::vector<DsMode> &DShowSource::modes() const { return d->modes; }

std::vector<DsDevice> DShowSource::devices()
{
    std::vector<DsDevice> out;
    ICreateDevEnum *dev_enum = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_ICreateDevEnum, reinterpret_cast<void **>(&dev_enum))))
        return out;
    IEnumMoniker *monikers = nullptr;
    if (dev_enum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0) == S_OK) {
        IMoniker *moniker = nullptr;
        while (monikers->Next(1, &moniker, nullptr) == S_OK) {
            IPropertyBag *bag = nullptr;
            if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag, reinterpret_cast<void **>(&bag)))) {
                DsDevice dev;
                VARIANT var;
                VariantInit(&var);
                if (SUCCEEDED(bag->Read(L"FriendlyName", &var, nullptr)) && var.vt == VT_BSTR)
                    dev.name = var.bstrVal;
                VariantClear(&var);
                VariantInit(&var);
                if (SUCCEEDED(bag->Read(L"DevicePath", &var, nullptr)) && var.vt == VT_BSTR)
                    dev.path = var.bstrVal;
                VariantClear(&var);
                out.push_back(dev);
                bag->Release();
            }
            moniker->Release();
        }
        monikers->Release();
    }
    dev_enum->Release();
    return out;
}

bool DShowSource::open(const std::wstring &path, const std::wstring &name, std::string *error)
{
    d->releaseAll();
    d->modes.clear();

    // find the device: same device path (ignoring the interface GUID), else the same name
    ICreateDevEnum *dev_enum = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_ICreateDevEnum, reinterpret_cast<void **>(&dev_enum));
    if (FAILED(hr)) {
        if (error) *error = hrText("CoCreateInstance(SystemDeviceEnum)", hr);
        return false;
    }
    IMoniker *chosen = nullptr;
    IMoniker *by_name = nullptr;
    const std::wstring want_key = deviceKey(path);
    const std::wstring want_name = lower(name);
    IEnumMoniker *monikers = nullptr;
    if (dev_enum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0) == S_OK) {
        IMoniker *moniker = nullptr;
        while (!chosen && monikers->Next(1, &moniker, nullptr) == S_OK) {
            IPropertyBag *bag = nullptr;
            bool keep = false;
            if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag, reinterpret_cast<void **>(&bag)))) {
                VARIANT var;
                VariantInit(&var);
                std::wstring dev_path, dev_name;
                if (SUCCEEDED(bag->Read(L"DevicePath", &var, nullptr)) && var.vt == VT_BSTR)
                    dev_path = var.bstrVal;
                VariantClear(&var);
                VariantInit(&var);
                if (SUCCEEDED(bag->Read(L"FriendlyName", &var, nullptr)) && var.vt == VT_BSTR)
                    dev_name = var.bstrVal;
                VariantClear(&var);
                bag->Release();
                if (!want_key.empty() && !dev_path.empty() && deviceKey(dev_path) == want_key) {
                    chosen = moniker;
                    keep = true;
                } else if (!by_name && !want_name.empty() && lower(dev_name) == want_name) {
                    by_name = moniker;
                    keep = true;
                }
            }
            if (!keep)
                moniker->Release();
        }
        monikers->Release();
    }
    dev_enum->Release();
    if (!chosen) {
        chosen = by_name;
        by_name = nullptr;
    }
    safeRelease(by_name);
    if (!chosen) {
        if (error) *error = "the capture card was not found by DirectShow";
        return false;
    }
    hr = chosen->BindToObject(nullptr, nullptr, IID_IBaseFilter, reinterpret_cast<void **>(&d->source));
    chosen->Release();
    if (FAILED(hr)) {
        if (error) *error = hrText("opening the capture card", hr);
        return false;
    }

    hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, reinterpret_cast<void **>(&d->graph));
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2, reinterpret_cast<void **>(&d->builder));
    if (SUCCEEDED(hr))
        hr = d->builder->SetFiltergraph(d->graph);
    if (SUCCEEDED(hr))
        hr = d->graph->AddFilter(d->source, L"Capture");
    if (SUCCEEDED(hr))
        hr = d->builder->FindPin(d->source, PINDIR_OUTPUT, &PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, FALSE, 0, &d->capture_pin);
    if (SUCCEEDED(hr))
        hr = d->capture_pin->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void **>(&d->config));
    if (FAILED(hr)) {
        if (error) *error = hrText("preparing the capture graph", hr);
        d->releaseAll();
        return false;
    }

    int count = 0, size = 0;
    if (SUCCEEDED(d->config->GetNumberOfCapabilities(&count, &size)) && size == int(sizeof(VIDEO_STREAM_CONFIG_CAPS))) {
        for (int i = 0; i < count; ++i) {
            VIDEO_STREAM_CONFIG_CAPS caps = {};
            AM_MEDIA_TYPE *mt = nullptr;
            if (FAILED(d->config->GetStreamCaps(i, &mt, reinterpret_cast<BYTE *>(&caps))))
                continue;
            DsMode mode;
            if (Impl::readMode(mt, caps, mode)) {
                mode.cap_index = i;
                d->modes.push_back(mode);
            }
            freeMediaType(mt);
        }
    }
    if (d->modes.empty()) {
        if (error) *error = "the capture card reports no usable video modes";
        d->releaseAll();
        return false;
    }
    return true;
}

bool DShowSource::start(int mode_index, FrameCallback callback, std::string *error)
{
    if (!d->config || mode_index < 0 || mode_index >= int(d->modes.size())) {
        if (error) *error = "invalid mode";
        return false;
    }
    const DsMode mode = d->modes[size_t(mode_index)];
    VIDEO_STREAM_CONFIG_CAPS caps = {};
    AM_MEDIA_TYPE *mt = nullptr;
    HRESULT hr = d->config->GetStreamCaps(mode.cap_index, &mt, reinterpret_cast<BYTE *>(&caps));
    if (FAILED(hr)) {
        if (error) *error = hrText("GetStreamCaps", hr);
        return false;
    }
    // ask for the fastest frame rate of this mode
    if (caps.MinFrameInterval > 0) {
        if (mt->formattype == FORMAT_VideoInfo)
            reinterpret_cast<VIDEOINFOHEADER *>(mt->pbFormat)->AvgTimePerFrame = caps.MinFrameInterval;
        else if (mt->formattype == FORMAT_VideoInfo2)
            reinterpret_cast<VIDEOINFOHEADER2 *>(mt->pbFormat)->AvgTimePerFrame = caps.MinFrameInterval;
    }
    hr = d->config->SetFormat(mt);
    if (FAILED(hr)) {
        freeMediaType(mt);
        if (error) *error = hrText("SetFormat", hr);
        return false;
    }

    hr = CoCreateInstance(kClsidSampleGrabber, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, reinterpret_cast<void **>(&d->grabber_filter));
    if (SUCCEEDED(hr))
        hr = d->grabber_filter->QueryInterface(kIidSampleGrabber, reinterpret_cast<void **>(&d->grabber));
    if (SUCCEEDED(hr))
        hr = d->grabber->SetMediaType(mt);
    if (SUCCEEDED(hr))
        hr = d->grabber->SetBufferSamples(FALSE);
    if (SUCCEEDED(hr))
        hr = d->grabber->SetOneShot(FALSE);
    if (SUCCEEDED(hr))
        hr = d->graph->AddFilter(d->grabber_filter, L"Grabber");
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(kClsidNullRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, reinterpret_cast<void **>(&d->null_renderer));
    if (SUCCEEDED(hr))
        hr = d->graph->AddFilter(d->null_renderer, L"Null");
    if (FAILED(hr)) {
        freeMediaType(mt);
        if (error) *error = hrText("creating the Sample Grabber", hr);
        return false;
    }

    IPin *grab_in = Impl::firstPin(d->grabber_filter, PINDIR_INPUT);
    IPin *grab_out = Impl::firstPin(d->grabber_filter, PINDIR_OUTPUT);
    IPin *null_in = Impl::firstPin(d->null_renderer, PINDIR_INPUT);
    hr = (grab_in && grab_out && null_in) ? S_OK : E_FAIL;
    // direct connection with the native type: no decoder gets inserted by intelligent connect
    if (SUCCEEDED(hr))
        hr = d->graph->ConnectDirect(d->capture_pin, grab_in, mt);
    if (SUCCEEDED(hr))
        hr = d->graph->ConnectDirect(grab_out, null_in, nullptr);
    safeRelease(grab_in);
    safeRelease(grab_out);
    safeRelease(null_in);
    freeMediaType(mt);
    if (FAILED(hr)) {
        if (error) *error = hrText("connecting the capture card", hr);
        return false;
    }

    // no reference clock: samples are delivered as soon as they arrive (lowest latency, no drops)
    IMediaFilter *media_filter = nullptr;
    if (SUCCEEDED(d->graph->QueryInterface(IID_IMediaFilter, reinterpret_cast<void **>(&media_filter)))) {
        media_filter->SetSyncSource(nullptr);
        media_filter->Release();
    }

    d->cb.callback = std::move(callback);
    d->cb.mode = mode;
    hr = d->grabber->SetCallback(&d->cb, 0);
    if (SUCCEEDED(hr))
        hr = d->graph->QueryInterface(IID_IMediaControl, reinterpret_cast<void **>(&d->control));
    if (SUCCEEDED(hr))
        hr = d->control->Run();
    if (FAILED(hr)) {
        if (error) *error = hrText("starting the capture (is another app using the card?)", hr);
        return false;
    }
    d->running = true;
    return true;
}

void DShowSource::stop()
{
    d->releaseAll();
}

#else // !_WIN32

struct DShowSource::Impl { std::vector<DsMode> modes; };
DShowSource::DShowSource() : d(new Impl) {}
DShowSource::~DShowSource() = default;
bool DShowSource::compiledIn() { return false; }
std::vector<DsDevice> DShowSource::devices() { return {}; }
bool DShowSource::open(const std::wstring &, const std::wstring &, std::string *error)
{
    if (error) *error = "DirectShow needs Windows";
    return false;
}
const std::vector<DsMode> &DShowSource::modes() const { return d->modes; }
bool DShowSource::start(int, FrameCallback, std::string *error)
{
    if (error) *error = "DirectShow needs Windows";
    return false;
}
void DShowSource::stop() {}

#endif

}
