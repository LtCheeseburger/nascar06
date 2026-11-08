#pragma once
#include <algorithm>

namespace mac {
// Queue sizes are measured in 10 ms mixer blocks, in the stream's input format.
// Keep bounded latency, but give a busy renderer more scheduling margin after starvation.
struct AudioBufferPolicy {
    int depth = 6;
    bool primed = false;
    bool Observe(int queued_bytes) {
        bool starved = primed && queued_bytes == 0;
        if (starved) depth = std::min(depth + 2, 12);
        return starved;
    }
};
}
