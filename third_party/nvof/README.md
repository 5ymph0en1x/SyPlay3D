# NVIDIA Optical Flow SDK 5.0

The two unmodified Direct3D 11 and common API headers carry NVIDIA's MIT
license in the files themselves. They were obtained from a
[public mirror pinned to commit 55854fa](https://github.com/AlanBacker/VRChat-DLSS5-Cam/tree/55854fa6e71e111d9b3ca67df10a5c226c4d3c98/third_party/nvof).
Only these declarations are used. The runtime comes from the NVIDIA Windows
display driver and is loaded from System32. No driver binary is distributed.

| File | SHA-256 of downloaded bytes |
|---|---|
| nvOpticalFlowCommon.h | `F133879F7ADD54D42D71F5D7839A05962AF7AAA3620909E3CBFBECE77119D30F` |
| nvOpticalFlowD3D11.h | `4721A36321591E6882E68AD342F5113A64E6C55F066B563E205FD9CC1A91CAE3` |

See the [SDK](https://developer.nvidia.com/optical-flow-sdk) and
[NVOFA Programming Guide](https://docs.nvidia.com/video-technologies/optical-flow-sdk/nvofa-programming-guide/index.html).
