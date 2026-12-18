#pragma once

#include "PartitionedConvolution.hpp"

#include <array>

// Filter design is independent of sample rate and T60. Immutable filters can
// be reused when changing the damping or preparing another host block size.
std::shared_ptr<const ScheduledConvolution::Filters> designEarlyReflections(int order, int q, bool parallel = false);

// W and Y excite only degrees 0 and 1, even on a seventh-order bus.
// Capture those routes before FFT packing, for the editor's unit impulse.
using EarlyProbe = std::array<std::vector<float>, 4>;
EarlyProbe designEarlyProbe(int q);
