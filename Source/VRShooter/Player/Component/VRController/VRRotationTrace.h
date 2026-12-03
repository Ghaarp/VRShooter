#pragma once

#include "ProfilingDebugging/MiscTrace.h"

namespace VRRotationTrace
{
	// Game thread only. Render callbacks carry the capture decision with the view.
	bool IsCapturing();
}
