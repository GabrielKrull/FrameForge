#pragma once

#include "core/common.h"

namespace frameforge::virtual_camera {

// Creates a per-user, session-lifetime camera backed by the synthetic test
// source. Blocks until Enter, then stops and removes the session camera.
HRESULT RunSyntheticSession();

} // namespace frameforge::virtual_camera
