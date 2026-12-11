"""The reference for upscalecheck: a picture through an upscaling network in PyTorch.

The image editor's upscaler (sandbox/src/Upscale.cpp, assets/shaders/upscale.comp) runs
ESRGAN-family networks in its own compute shaders. Whether it runs them RIGHT has an
answer: the same network in PyTorch, loaded by spandrel (the loader ComfyUI uses), given
the same pixels. This writes that answer for upscalecheck to compare with.

    python -I tools/upscale-oracle.py MODEL IN.png OUT.f32 [--blend OTHER W] [--cpu]
    python -I tools/upscale-oracle.py MODEL --save-legacy OUT.pth --save-safetensors OUT.safetensors

OUT.f32: b"F32\\0", width, height, channels (int32 each), then float32 rows, top first.
--blend: Real-ESRGAN's dni -- W * MODEL + (1 - W) * OTHER, parameter by parameter.
--save-*: the same weights written the old torch way (before the zip format) and as
.safetensors, so upscalecheck can test its readers on both.

Needs torch and spandrel: a ComfyUI's venv has both (FITZEL_TORCH_PYTHON points
upscalecheck at its python). Runs in fp32 -- the reference, not a race.
"""
import argparse
import struct
import sys

import numpy as np
import torch
from PIL import Image
from spandrel import ModelLoader


def state_dict(path):
    if path.lower().endswith(".safetensors"):
        from safetensors.torch import load_file
        sd = load_file(path)
    else:
        sd = torch.load(path, map_location="cpu", weights_only=True)
    for key in ("params_ema", "params"):  # Real-ESRGAN wraps its weights
        if isinstance(sd, dict) and key in sd and isinstance(sd[key], dict):
            return sd[key]
    return sd


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("model")
    ap.add_argument("input", nargs="?")
    ap.add_argument("output", nargs="?")
    ap.add_argument("--blend", nargs=2, metavar=("OTHER", "W"))
    ap.add_argument("--cpu", action="store_true")
    ap.add_argument("--save-legacy")
    ap.add_argument("--save-safetensors")
    a = ap.parse_args()

    sd = state_dict(a.model)
    if a.blend:
        other, w = state_dict(a.blend[0]), float(a.blend[1])
        sd = {k: w * v + (1 - w) * other[k] for k, v in sd.items()}
    if a.save_legacy:
        torch.save({"params_ema": sd}, a.save_legacy, _use_new_zipfile_serialization=False)
    if a.save_safetensors:
        from safetensors.torch import save_file
        save_file({k: v.contiguous() for k, v in sd.items()}, a.save_safetensors)
    if not a.input:
        return 0

    dev = "cuda" if torch.cuda.is_available() and not a.cpu else "cpu"
    model = ModelLoader().load_from_state_dict(sd).eval().to(dev)
    net = model.model.float()
    rgb = np.asarray(Image.open(a.input).convert("RGB"), dtype=np.float32) / 255.0
    x = torch.from_numpy(rgb).permute(2, 0, 1)[None].to(dev)
    with torch.no_grad():
        torch.backends.cuda.matmul.allow_tf32 = False
        torch.backends.cudnn.allow_tf32 = False
        y = net(x).clamp(0, 1)[0].permute(1, 2, 0).cpu().numpy().astype(np.float32)
    h, w, c = y.shape
    with open(a.output, "wb") as f:
        f.write(b"F32\0" + struct.pack("<3i", w, h, c))
        f.write(np.ascontiguousarray(y).tobytes())
    print(f"{model.architecture.name} x{model.scale}: {rgb.shape[1]}x{rgb.shape[0]} -> {w}x{h} on {dev}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
