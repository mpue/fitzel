#pragma once

#include <map>
#include <string>
#include <vector>

// A neural network's weights the way PyTorch people hand them around, read
// without Python: a .pth (torch.save of a state dict -- the zip archive torch
// writes since 1.6, and the plain stream before it) or a .safetensors (what
// ComfyUI and most model sites use now). The image editor's upscaler reads its
// networks through here (Upscale.hpp), the shipped ones and any the user has.
//
// A .pth is a pickle, and unpickling is running code: a pickle may name any
// Python function to call. Nothing here runs anything. The reader is a small
// pickle machine that knows the handful of opcodes torch.save writes and the few
// names it reduces (OrderedDict, _rebuild_tensor_v2, _rebuild_parameter);
// everything else it is asked to build becomes an opaque value that is carried
// along and dropped. A file that is a trap is, here, a file without tensors.
namespace weights {

// One tensor: its shape as the file gives it (a convolution's weights are
// out, in, kh, kw) and its numbers as floats, row-major -- whatever strides or
// storage offset it had in the file (a view of a bigger storage is gathered).
// Integer tensors (BatchNorm's num_batches_tracked, an index table) keep their
// shape and have no data.
struct Tensor {
    std::vector<int>   dims;
    std::vector<float> data;
    std::size_t count() const {
        std::size_t n = 1;
        for (int d : dims) n *= static_cast<std::size_t>(d);
        return n;
    }
};
// By name. A .pth's nested dicts are flattened with dots: a Real-ESRGAN file's
// {"params_ema": {"conv_first.weight": ...}} becomes "params_ema.conv_first.weight".
using Tensors = std::map<std::string, Tensor>;

// The names and shapes only (every Tensor's data empty) -- a .safetensors'
// header, a .pth's pickle. Cheap: a 60 MB file costs a few kilobytes of reading,
// which is what a model list wants when it looks at a folder.
bool readShapes(const std::string& path, Tensors& out, std::string& err);
// All of it.
bool read(const std::string& path, Tensors& out, std::string& err);

// The file types this reads (by extension, lower case): ".pth", ".pt", ".ckpt",
// ".safetensors".
bool isWeightsFile(const std::string& path);

} // namespace weights
