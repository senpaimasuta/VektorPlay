// VektorPlay: NVIDIA RTX Video Super Resolution through the D3D11 video processor.
//
// Chain per frame:
//   upload (NV12 / YUY2 / BGRA)  ->  VP #1: colour convert + optional pre-downscale to NV12
//   ->  VP #2: upscale to the output size with the NVIDIA "PPE" stream extension (RTX VSR) enabled
//   ->  BGRA read back to system memory.
// In compare mode the left half is scaled by the plain video processor and the right half by VSR.
// Plain C++ (no Qt) so it can be compile-checked on its own. Windows only.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vp {

enum class VsrFormat { NV12, YUY2, BGRA };

struct VsrInput
{
    VsrFormat format = VsrFormat::NV12;
    int width = 0;
    int height = 0;
    const uint8_t *planes[2] = { nullptr, nullptr };
    int strides[2] = { 0, 0 };
};

struct VsrParams
{
    int pre_width = 0;     // size of the intermediate picture (== input for a plain upscale)
    int pre_height = 0;
    int out_width = 0;     // final size
    int out_height = 0;
    bool super_resolution = true;
    bool compare = false;  // left half without, right half with super resolution
};

struct VsrOutput
{
    int width = 0;
    int height = 0;
    int stride = 0;
    std::vector<uint8_t> bgra;
};

class D3D11Vsr
{
public:
    D3D11Vsr();
    ~D3D11Vsr();

    static bool compiledIn();
    bool init(std::string *error);
    bool isNvidia() const;
    std::string adapterName() const;
    // true when the driver accepted the RTX VSR stream extension for the current processor
    bool superResolutionAccepted() const;
    bool process(const VsrInput &in, const VsrParams &params, VsrOutput &out, std::string *error);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}
