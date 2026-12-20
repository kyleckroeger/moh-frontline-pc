#include "frame_dump.hpp"

#include "settings_overlay.hpp"

#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>

#include <cstdio>
#include <filesystem>
#include <vector>

namespace pc {
namespace {

// The GPU finishes a capture a few frames after it is asked for. A stream keeps
// only its latest result, so one capture is in flight at a time.
std::filesystem::path g_directory;
int g_every = 0;
AuroraReadbackStream g_stream = 0;
bool g_inFlight = false;
int g_frame = 0;
int g_waited = 0;
u32 g_width = 0;
u32 g_height = 0;

void collect() {
  std::vector<unsigned char> rgba(static_cast<size_t>(g_width) * g_height * 4);
  AuroraReadbackDest dest{static_cast<u64>(g_frame), rgba.data(), static_cast<u32>(rgba.size()), GX_FALSE};
  if (!AuroraReadbackGet(g_stream, &dest, 1) || !dest.found) {
    if (++g_waited > 120) {
      std::fprintf(stderr, "frame %d was never read back\n", g_frame);
      g_inFlight = false;
    }
    return;
  }
  g_inFlight = false;
  overlayDumpedFrame(g_frame, rgba.data(), g_width, g_height);
  char name[32];
  std::snprintf(name, sizeof name, "frame_%06d.ppm", g_frame);
  const std::string path = (g_directory / name).string();
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) {
    std::fprintf(stderr, "can't write %s\n", path.c_str());
    return;
  }
  std::fprintf(f, "P6\n%u %u\n255\n", g_width, g_height);
  std::vector<unsigned char> rgb;
  rgb.reserve(rgba.size() / 4 * 3);
  for (size_t i = 0; i < rgba.size(); i += 4) {
    rgb.insert(rgb.end(), {rgba[i], rgba[i + 1], rgba[i + 2]});
  }
  std::fwrite(rgb.data(), 1, rgb.size(), f);
  std::fclose(f);
}

}  // namespace

void initFrameDump(const std::string& directory, int every) {
  if (directory.empty()) {
    return;
  }
  g_directory = directory;
  std::filesystem::create_directories(g_directory);
  g_every = every;
  g_stream = AuroraReadbackCreateStream();
}

void dumpFrame(int frame) {
  if (g_every == 0) {
    return;
  }
  if (g_inFlight) {
    collect();
  }
  if (!g_inFlight && frame % g_every == 0) {
    g_inFlight = AuroraReadbackCaptureColor(g_stream, static_cast<u64>(frame), &g_width, &g_height) != GX_FALSE;
    g_frame = frame;
    g_waited = 0;
  }
}

bool frameDumpPending() { return g_inFlight; }

}  // namespace pc
