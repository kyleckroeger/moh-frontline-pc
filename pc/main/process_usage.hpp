#pragma once

// What the process holds: for the restart's log line (inplace_restart.cpp) and the frame log (frame_log.cpp), which
// tools/restart_soak.py and tools/monkey.py read to tell a leak from memory that is merely in use.
namespace pc {

struct ProcessUsage {
  unsigned long long privateBytes = 0;
  unsigned long handles = 0;
  unsigned long long graphicsBytes = 0;  // DXGI's count for this process, every adapter
  unsigned long long heapBytes = 0;      // in use in the process's heaps (malloc and new use them)
  unsigned long long heapBlocks = 0;
  unsigned long long heapCommitted = 0;  // the heaps' committed memory
};

// The heaps are walked (each locked meanwhile, a millisecond or two): not every frame.
ProcessUsage processUsage();

}  // namespace pc
