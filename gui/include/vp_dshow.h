// VektorPlay: DirectShow capture source (the approach OBS and Veyra use for capture cards).
// Opens the card's native modes (MJPEG / YUY2 / NV12) without Windows' own format conversion,
// connects source -> Sample Grabber -> Null Renderer with no reference clock and hands every
// sample to a callback (on the DirectShow streaming thread). Plain C++, Windows only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vp {

enum class DsFormat { MJPEG, YUY2, NV12, Other };

struct DsMode
{
    int width = 0;
    int height = 0;
    double fps = 0;
    DsFormat format = DsFormat::Other;
    int cap_index = -1;      // IAMStreamConfig capability index
};

struct DsDevice
{
    std::wstring name;
    std::wstring path;
};

class DShowSource
{
public:
    // data/size: one complete sample (an MJPEG image or a raw frame); valid during the call only
    using FrameCallback = std::function<void(const uint8_t *data, size_t size, const DsMode &mode)>;

    DShowSource();
    ~DShowSource();

    static bool compiledIn();
    // COM must be initialised on the calling thread for all methods below.
    static std::vector<DsDevice> devices();
    bool open(const std::wstring &path, const std::wstring &name, std::string *error);
    const std::vector<DsMode> &modes() const;
    bool start(int mode_index, FrameCallback callback, std::string *error);
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

const char *dsFormatName(DsFormat f);

}
