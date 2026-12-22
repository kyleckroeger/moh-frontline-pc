#include "process_usage.hpp"

#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_4.h>
#include <psapi.h>

namespace pc {

ProcessUsage processUsage() {
  ProcessUsage u;
  PROCESS_MEMORY_COUNTERS_EX memory{};
  memory.cb = sizeof memory;
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof memory);
  u.privateBytes = memory.PrivateUsage;
  DWORD handles = 0;
  GetProcessHandleCount(GetCurrentProcess(), &handles);
  u.handles = handles;
  static auto* create = [] {
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    return dxgi != nullptr ? reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(
                                 reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")))
                           : nullptr;
  }();
  IDXGIFactory1* factory = nullptr;
  if (create != nullptr && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
      IDXGIAdapter3* adapter3 = nullptr;
      if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter3)))) {
        for (const auto group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
          DXGI_QUERY_VIDEO_MEMORY_INFO info{};
          if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, group, &info))) {
            u.graphicsBytes += info.CurrentUsage;
          }
        }
        adapter3->Release();
      }
      adapter->Release();
    }
    factory->Release();
  }
  std::vector<HANDLE> heaps(GetProcessHeaps(0, nullptr) + 16);
  heaps.resize(GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data()));
  for (HANDLE heap : heaps) {
    if (!HeapLock(heap)) {
      continue;
    }
    PROCESS_HEAP_ENTRY entry{};
    while (HeapWalk(heap, &entry)) {
      if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0) {
        u.heapBytes += entry.cbData;
        ++u.heapBlocks;
      } else if ((entry.wFlags & PROCESS_HEAP_REGION) != 0) {
        u.heapCommitted += entry.Region.dwCommittedSize;
      }
    }
    HeapUnlock(heap);
  }
  return u;
}

}  // namespace pc
