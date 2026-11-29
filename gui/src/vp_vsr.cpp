// VektorPlay: NVIDIA RTX Video Super Resolution through the D3D11 video processor (see vp_vsr.h).
#include "vp_vsr.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace vp {

#ifdef _WIN32

using Microsoft::WRL::ComPtr;

// NVIDIA "post processing engine" stream extension used by RTX Video Super Resolution
// (the same interface the NVIDIA driver documents for D3D11 video players, e.g. mpv / VLC).
static const GUID kNvidiaPPEInterfaceGUID = { 0xd43ce1b3, 0x1f4b, 0x48ac, { 0xba, 0xee, 0xc3, 0xc2, 0x53, 0x75, 0xe6, 0xf7 } };
struct NvidiaStreamExtension
{
    UINT version;
    UINT method;
    UINT enable;
};
static constexpr UINT kNvidiaVsrVersion = 0x1;
static constexpr UINT kNvidiaVsrMethod = 0x2;

static std::string hrText(const char *what, HRESULT hr)
{
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

struct D3D11Vsr::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VideoDevice> vdevice;
    ComPtr<ID3D11VideoContext> vcontext;
    bool nvidia = false;
    std::string adapter;
    bool vsr_accepted = false;

    // current configuration
    VsrFormat fmt = VsrFormat::NV12;
    int in_w = 0, in_h = 0, pre_w = 0, pre_h = 0, out_w = 0, out_h = 0;
    bool built = false;
    bool mid_is_nv12 = true;

    ComPtr<ID3D11Texture2D> upload;       // staging, CPU write
    ComPtr<ID3D11Texture2D> input;        // default
    ComPtr<ID3D11Texture2D> mid;          // intermediate (NV12 or BGRA)
    ComPtr<ID3D11Texture2D> output;       // BGRA render target
    ComPtr<ID3D11Texture2D> readback;     // staging, CPU read

    ComPtr<ID3D11VideoProcessorEnumerator> enum1, enum2;
    ComPtr<ID3D11VideoProcessor> proc1, proc2, proc2_plain;
    ComPtr<ID3D11VideoProcessorInputView> in_view1, in_view2, in_view2_plain;
    ComPtr<ID3D11VideoProcessorOutputView> out_view1, out_view2, out_view2_plain;

    void release()
    {
        in_view1.Reset(); in_view2.Reset(); in_view2_plain.Reset();
        out_view1.Reset(); out_view2.Reset(); out_view2_plain.Reset();
        proc1.Reset(); proc2.Reset(); proc2_plain.Reset();
        enum1.Reset(); enum2.Reset();
        upload.Reset(); input.Reset(); mid.Reset(); output.Reset(); readback.Reset();
        built = false;
        vsr_accepted = false;
    }

    static DXGI_FORMAT dxgiFormat(VsrFormat f)
    {
        switch (f) {
        case VsrFormat::NV12: return DXGI_FORMAT_NV12;
        case VsrFormat::YUY2: return DXGI_FORMAT_YUY2;
        default: return DXGI_FORMAT_B8G8R8A8_UNORM;
        }
    }

    bool createEnum(int iw, int ih, int ow, int oh, ComPtr<ID3D11VideoProcessorEnumerator> &e, std::string *err)
    {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd = {};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputFrameRate.Numerator = 60;
        cd.InputFrameRate.Denominator = 1;
        cd.InputWidth = UINT(iw);
        cd.InputHeight = UINT(ih);
        cd.OutputFrameRate.Numerator = 60;
        cd.OutputFrameRate.Denominator = 1;
        cd.OutputWidth = UINT(ow);
        cd.OutputHeight = UINT(oh);
        cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_QUALITY;
        const HRESULT hr = vdevice->CreateVideoProcessorEnumerator(&cd, &e);
        if (FAILED(hr)) {
            if (err) *err = hrText("CreateVideoProcessorEnumerator", hr);
            return false;
        }
        return true;
    }

    bool supports(ID3D11VideoProcessorEnumerator *e, DXGI_FORMAT f, UINT flag)
    {
        UINT flags = 0;
        return SUCCEEDED(e->CheckVideoProcessorFormat(f, &flags)) && (flags & flag);
    }

    bool inputView(ID3D11VideoProcessorEnumerator *e, ID3D11Texture2D *tex, ComPtr<ID3D11VideoProcessorInputView> &view, HRESULT *hr_out = nullptr)
    {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vd = {};
        vd.FourCC = 0;
        vd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipSlice = 0;
        vd.Texture2D.ArraySlice = 0;
        const HRESULT hr = vdevice->CreateVideoProcessorInputView(tex, e, &vd, &view);
        if (hr_out) *hr_out = hr;
        return SUCCEEDED(hr);
    }

    bool outputView(ID3D11VideoProcessorEnumerator *e, ID3D11Texture2D *tex, ComPtr<ID3D11VideoProcessorOutputView> &view, HRESULT *hr_out = nullptr)
    {
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC vd = {};
        vd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipSlice = 0;
        const HRESULT hr = vdevice->CreateVideoProcessorOutputView(tex, e, &vd, &view);
        if (hr_out) *hr_out = hr;
        return SUCCEEDED(hr);
    }

    bool texture(int w, int h, DXGI_FORMAT f, D3D11_USAGE usage, UINT bind, UINT cpu, ComPtr<ID3D11Texture2D> &tex)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = UINT(w);
        td.Height = UINT(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = f;
        td.SampleDesc.Count = 1;
        td.Usage = usage;
        td.BindFlags = bind;
        td.CPUAccessFlags = cpu;
        tex.Reset();
        return SUCCEEDED(device->CreateTexture2D(&td, nullptr, &tex));
    }

    bool build(VsrFormat f, int iw, int ih, const VsrParams &p, std::string *err)
    {
        release();
        fmt = f;
        in_w = iw; in_h = ih;
        pre_w = p.pre_width; pre_h = p.pre_height;
        out_w = p.out_width; out_h = p.out_height;

        // --- VP #1: input -> intermediate
        if (!createEnum(in_w, in_h, pre_w, pre_h, enum1, err))
            return false;
        const DXGI_FORMAT in_fmt = dxgiFormat(f);
        if (!supports(enum1.Get(), in_fmt, D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT)) {
            if (err) *err = "the video processor does not accept this input format";
            return false;
        }
        if (!texture(in_w, in_h, in_fmt, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, upload)) {
            if (err) *err = "cannot create the upload texture";
            return false;
        }
        // Drivers differ in which bind flags they accept for video processor input; try the usual ones.
        const UINT input_binds[] = { D3D11_BIND_DECODER, D3D11_BIND_SHADER_RESOURCE, D3D11_BIND_RENDER_TARGET, 0u };
        bool have_input = false;
        HRESULT last_hr = E_FAIL;
        for (UINT bind : input_binds) {
            if (!texture(in_w, in_h, in_fmt, D3D11_USAGE_DEFAULT, bind, 0, input))
                continue;
            if (inputView(enum1.Get(), input.Get(), in_view1, &last_hr)) {
                have_input = true;
                break;
            }
        }
        if (!have_input) {
            if (err) *err = hrText("CreateVideoProcessorInputView", last_hr);
            return false;
        }

        mid_is_nv12 = supports(enum1.Get(), DXGI_FORMAT_NV12, D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT);
        bool have_mid = false;
        if (mid_is_nv12 && texture(pre_w, pre_h, DXGI_FORMAT_NV12, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, mid))
            have_mid = outputView(enum1.Get(), mid.Get(), out_view1);
        if (!have_mid) {
            mid_is_nv12 = false;
            if (!texture(pre_w, pre_h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, mid)
                || !outputView(enum1.Get(), mid.Get(), out_view1, &last_hr)) {
                if (err) *err = hrText("CreateVideoProcessorOutputView (intermediate)", last_hr);
                return false;
            }
        }
        HRESULT hr = vdevice->CreateVideoProcessor(enum1.Get(), 0, &proc1);
        if (FAILED(hr)) {
            if (err) *err = hrText("CreateVideoProcessor (convert)", hr);
            return false;
        }

        // --- VP #2: intermediate -> output (RTX VSR)
        if (!createEnum(pre_w, pre_h, out_w, out_h, enum2, err))
            return false;
        if (!inputView(enum2.Get(), mid.Get(), in_view2, &last_hr)) {
            if (err) *err = hrText("CreateVideoProcessorInputView (intermediate)", last_hr);
            return false;
        }
        if (!texture(out_w, out_h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, output)
            || !outputView(enum2.Get(), output.Get(), out_view2, &last_hr)) {
            if (err) *err = hrText("CreateVideoProcessorOutputView (output)", last_hr);
            return false;
        }
        if (!texture(out_w, out_h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, readback)) {
            if (err) *err = "cannot create the read-back texture";
            return false;
        }
        hr = vdevice->CreateVideoProcessor(enum2.Get(), 0, &proc2);
        if (FAILED(hr)) {
            if (err) *err = hrText("CreateVideoProcessor (upscale)", hr);
            return false;
        }
        // plain scaler for the compare view (separate processor so the extension state does not leak)
        if (SUCCEEDED(vdevice->CreateVideoProcessor(enum2.Get(), 0, &proc2_plain))) {
            inputView(enum2.Get(), mid.Get(), in_view2_plain);
            outputView(enum2.Get(), output.Get(), out_view2_plain);
        }

        if (nvidia) {
            NvidiaStreamExtension ext = { kNvidiaVsrVersion, kNvidiaVsrMethod, 1 };
            hr = vcontext->VideoProcessorSetStreamExtension(proc2.Get(), 0, &kNvidiaPPEInterfaceGUID, sizeof(ext), &ext);
            vsr_accepted = SUCCEEDED(hr);
            if (proc2_plain) {
                NvidiaStreamExtension off = { kNvidiaVsrVersion, kNvidiaVsrMethod, 0 };
                vcontext->VideoProcessorSetStreamExtension(proc2_plain.Get(), 0, &kNvidiaPPEInterfaceGUID, sizeof(off), &off);
            }
        }
        built = true;
        return true;
    }

    static D3D11_VIDEO_PROCESSOR_COLOR_SPACE yuvSpace()
    {
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE cs = {};
        cs.Usage = 0;
        cs.RGB_Range = 0;
        cs.YCbCr_Matrix = 1;   // BT.709 (HD sources)
        cs.YCbCr_xvYCC = 0;
        cs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        return cs;
    }

    static D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgbSpace()
    {
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE cs = {};
        cs.Usage = 0;
        cs.RGB_Range = 0;      // full 0-255
        cs.YCbCr_Matrix = 1;
        cs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        return cs;
    }

    void blt(ID3D11VideoProcessor *proc, ID3D11VideoProcessorInputView *in, ID3D11VideoProcessorOutputView *out,
             const RECT &src, const RECT &dst, const RECT &target,
             const D3D11_VIDEO_PROCESSOR_COLOR_SPACE &in_cs, const D3D11_VIDEO_PROCESSOR_COLOR_SPACE &out_cs, HRESULT *hr)
    {
        vcontext->VideoProcessorSetStreamFrameFormat(proc, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        vcontext->VideoProcessorSetStreamColorSpace(proc, 0, &in_cs);
        vcontext->VideoProcessorSetOutputColorSpace(proc, &out_cs);
        vcontext->VideoProcessorSetStreamAutoProcessingMode(proc, 0, FALSE);
        vcontext->VideoProcessorSetStreamSourceRect(proc, 0, TRUE, &src);
        vcontext->VideoProcessorSetStreamDestRect(proc, 0, TRUE, &dst);
        vcontext->VideoProcessorSetOutputTargetRect(proc, TRUE, &target);
        D3D11_VIDEO_PROCESSOR_STREAM stream = {};
        stream.Enable = TRUE;
        stream.pInputSurface = in;
        *hr = vcontext->VideoProcessorBlt(proc, out, 0, 1, &stream);
    }
};

D3D11Vsr::D3D11Vsr() : d(new Impl) {}
D3D11Vsr::~D3D11Vsr() { if (d) d->release(); }

bool D3D11Vsr::compiledIn() { return true; }
bool D3D11Vsr::isNvidia() const { return d->nvidia; }
std::string D3D11Vsr::adapterName() const { return d->adapter; }
bool D3D11Vsr::superResolutionAccepted() const { return d->vsr_accepted; }

bool D3D11Vsr::init(std::string *error)
{
    if (d->device)
        return true;
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(factory.GetAddressOf()));
    if (FAILED(hr)) {
        if (error) *error = hrText("CreateDXGIFactory1", hr);
        return false;
    }
    ComPtr<IDXGIAdapter1> chosen, fallback;
    DXGI_ADAPTER_DESC1 chosen_desc = {}, fallback_desc = {};
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(a->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            continue;
        if (desc.VendorId == 0x10DE && !chosen) {
            chosen = a;
            chosen_desc = desc;
        } else if (!fallback) {
            fallback = a;
            fallback_desc = desc;
        }
    }
    if (!chosen) {
        chosen = fallback;
        chosen_desc = fallback_desc;
    }
    if (!chosen) {
        if (error) *error = "no graphics adapter found";
        return false;
    }
    d->nvidia = chosen_desc.VendorId == 0x10DE;
    char name[256] = {};
    WideCharToMultiByte(CP_UTF8, 0, chosen_desc.Description, -1, name, int(sizeof(name)) - 1, nullptr, nullptr);
    d->adapter = name;

    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    hr = D3D11CreateDevice(chosen.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                           D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           levels, UINT(sizeof(levels) / sizeof(levels[0])), D3D11_SDK_VERSION,
                           &d->device, nullptr, &d->context);
    if (FAILED(hr)) {
        if (error) *error = hrText("D3D11CreateDevice", hr);
        return false;
    }
    if (FAILED(d->device.As(&d->vdevice)) || FAILED(d->context.As(&d->vcontext))) {
        d->device.Reset();
        d->context.Reset();
        if (error) *error = "the graphics driver has no D3D11 video processor";
        return false;
    }
    return true;
}

bool D3D11Vsr::process(const VsrInput &in, const VsrParams &p, VsrOutput &out, std::string *error)
{
    if (!d->device) {
        if (error) *error = "not initialised";
        return false;
    }
    if (in.width < 2 || in.height < 2 || p.pre_width < 2 || p.pre_height < 2 || p.out_width < 2 || p.out_height < 2) {
        if (error) *error = "invalid size";
        return false;
    }
    if (!d->built || d->fmt != in.format || d->in_w != in.width || d->in_h != in.height
        || d->pre_w != p.pre_width || d->pre_h != p.pre_height || d->out_w != p.out_width || d->out_h != p.out_height) {
        if (!d->build(in.format, in.width, in.height, p, error)) {
            d->release();
            return false;
        }
    }

    // --- upload
    D3D11_MAPPED_SUBRESOURCE m = {};
    HRESULT hr = d->context->Map(d->upload.Get(), 0, D3D11_MAP_WRITE, 0, &m);
    if (FAILED(hr)) {
        if (error) *error = hrText("Map (upload)", hr);
        return false;
    }
    uint8_t *dst = static_cast<uint8_t *>(m.pData);
    const int w = in.width, h = in.height;
    switch (in.format) {
    case VsrFormat::NV12: {
        for (int y = 0; y < h; ++y)
            std::memcpy(dst + size_t(y) * m.RowPitch, in.planes[0] + size_t(y) * in.strides[0], size_t(w));
        uint8_t *uv = dst + size_t(m.RowPitch) * size_t(h);
        for (int y = 0; y < h / 2; ++y)
            std::memcpy(uv + size_t(y) * m.RowPitch, in.planes[1] + size_t(y) * in.strides[1], size_t(w));
        break;
    }
    case VsrFormat::YUY2:
        for (int y = 0; y < h; ++y)
            std::memcpy(dst + size_t(y) * m.RowPitch, in.planes[0] + size_t(y) * in.strides[0], size_t(w) * 2);
        break;
    case VsrFormat::BGRA:
        for (int y = 0; y < h; ++y)
            std::memcpy(dst + size_t(y) * m.RowPitch, in.planes[0] + size_t(y) * in.strides[0], size_t(w) * 4);
        break;
    }
    d->context->Unmap(d->upload.Get(), 0);
    d->context->CopyResource(d->input.Get(), d->upload.Get());

    // --- VP #1: colour conversion / pre-scale into the intermediate picture
    const RECT in_rect = { 0, 0, w, h };
    const RECT pre_rect = { 0, 0, p.pre_width, p.pre_height };
    const auto in_cs = in.format == VsrFormat::BGRA ? Impl::rgbSpace() : Impl::yuvSpace();
    const auto mid_cs = d->mid_is_nv12 ? Impl::yuvSpace() : Impl::rgbSpace();
    d->blt(d->proc1.Get(), d->in_view1.Get(), d->out_view1.Get(), in_rect, pre_rect, pre_rect, in_cs, mid_cs, &hr);
    if (FAILED(hr)) {
        if (error) *error = hrText("VideoProcessorBlt (convert)", hr);
        return false;
    }

    // --- VP #2: upscale (RTX VSR), optionally side by side with the plain scaler
    const RECT out_rect = { 0, 0, p.out_width, p.out_height };
    ID3D11VideoProcessor *vsr_proc = p.super_resolution ? d->proc2.Get() : (d->proc2_plain ? d->proc2_plain.Get() : d->proc2.Get());
    ID3D11VideoProcessorInputView *vsr_in = (vsr_proc == d->proc2_plain.Get()) ? d->in_view2_plain.Get() : d->in_view2.Get();
    ID3D11VideoProcessorOutputView *vsr_out = (vsr_proc == d->proc2_plain.Get()) ? d->out_view2_plain.Get() : d->out_view2.Get();
    if (p.compare && d->proc2_plain && p.super_resolution) {
        const int half_src = (p.pre_width / 2) & ~1;
        const int half_dst = int(int64_t(half_src) * p.out_width / p.pre_width);
        const RECT src_l = { 0, 0, half_src, p.pre_height }, dst_l = { 0, 0, half_dst, p.out_height };
        const RECT src_r = { half_src, 0, p.pre_width, p.pre_height }, dst_r = { half_dst, 0, p.out_width, p.out_height };
        d->blt(d->proc2_plain.Get(), d->in_view2_plain.Get(), d->out_view2_plain.Get(), src_l, dst_l, dst_l, mid_cs, Impl::rgbSpace(), &hr);
        if (SUCCEEDED(hr))
            d->blt(d->proc2.Get(), d->in_view2.Get(), d->out_view2.Get(), src_r, dst_r, dst_r, mid_cs, Impl::rgbSpace(), &hr);
    } else {
        d->blt(vsr_proc, vsr_in, vsr_out, pre_rect, out_rect, out_rect, mid_cs, Impl::rgbSpace(), &hr);
    }
    if (FAILED(hr)) {
        if (error) *error = hrText("VideoProcessorBlt (upscale)", hr);
        return false;
    }

    // --- read back
    d->context->CopyResource(d->readback.Get(), d->output.Get());
    hr = d->context->Map(d->readback.Get(), 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) {
        if (error) *error = hrText("Map (read back)", hr);
        return false;
    }
    out.width = p.out_width;
    out.height = p.out_height;
    out.stride = p.out_width * 4;
    out.bgra.resize(size_t(out.stride) * size_t(out.height));
    const uint8_t *src = static_cast<const uint8_t *>(m.pData);
    for (int y = 0; y < out.height; ++y)
        std::memcpy(out.bgra.data() + size_t(y) * out.stride, src + size_t(y) * m.RowPitch, size_t(out.stride));
    d->context->Unmap(d->readback.Get(), 0);
    return true;
}

#else // !_WIN32

struct D3D11Vsr::Impl {};
D3D11Vsr::D3D11Vsr() : d(new Impl) {}
D3D11Vsr::~D3D11Vsr() = default;
bool D3D11Vsr::compiledIn() { return false; }
bool D3D11Vsr::init(std::string *error) { if (error) *error = "RTX Video Super Resolution needs Windows"; return false; }
bool D3D11Vsr::isNvidia() const { return false; }
std::string D3D11Vsr::adapterName() const { return {}; }
bool D3D11Vsr::superResolutionAccepted() const { return false; }
bool D3D11Vsr::process(const VsrInput &, const VsrParams &, VsrOutput &, std::string *error)
{
    if (error) *error = "RTX Video Super Resolution needs Windows";
    return false;
}

#endif

}
