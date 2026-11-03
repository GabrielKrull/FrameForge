#pragma once

#include <guiddef.h>

namespace frameforge::virtual_camera {

// Stable class id used by MFCreateVirtualCamera and the COM source DLL.
inline constexpr CLSID SourceClsid =
    { 0x5c8856d3, 0x8f20, 0x4c8b, { 0x9b, 0xd4, 0x2a, 0x2e, 0x47, 0x21, 0x5a, 0x10 } };

} // namespace frameforge::virtual_camera
