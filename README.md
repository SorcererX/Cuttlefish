# Cuttlefish

A camera viewer for the cameras SepiaCore's SensorInterface opens (ZWO ASI, Aravis/GenICam, V4L2): live view
from SepiaStream with stretch, histogram and false colour, camera settings over SepiaComm (`camera_msgs`), ROI
minimap, darks, FITS capture, and live stacking.

## Parts

| Folder | What |
|---|---|
| `Cuttlefish/` | the viewer (Dear ImGui, GLFW, OpenGL) |
| `Demosaic/` | Bayer demosaicking: bilinear, MHC, VNG (from dcraw), GBTF, RI and MLRI (from IPOL 358) |
| `Merge/` | merging aligned raw frames for the stacker: drizzle, kernel merge, Wronski's merge |

## Building

Needs SepiaStream, SepiaComm and SepiaCore installed (CMake finds them by their package files; SepiaCore's gives
`camera_msgs.proto`), and OpenCV, GLFW, Dear ImGui (`libimgui-dev`), protobuf, ZeroMQ and yaml-cpp. Installed
elsewhere than `/usr/local`, add `-DCMAKE_PREFIX_PATH=<their prefix>`.

```sh
cmake -S . -B build
cmake --build build
cmake --install build
```

Run it with `Cuttlefish --input_name <stream>`, e.g. `ASI_0`.

## Patents

- Wronski et al.'s merge is the subject of US patent 12,182,967 (Google LLC, to 2 December 2040). It is built
  only with `-DSEPIA_WRONSKI=ON` (the default); turn it off for builds distributed where that matters.
- Malvar-He-Cutler demosaicking is the subject of US patent 7,502,505 (to 25 January 2027).

## License

2-clause BSD, see `LICENSE`. `Demosaic/LICENSE-IPOL358.txt` covers the code ported from IPOL article 358 and must
go with binaries; `Demosaic/src/vng.cpp` carries dcraw's notice.
