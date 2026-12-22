#include "frame_dump.hpp"

#include "menu_mouse.hpp"
#include "settings_overlay.hpp"

#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>

#include <algorithm>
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

bool writePpm(const std::filesystem::path& path, const std::vector<unsigned char>& rgba, u32 width, u32 height) {
  std::FILE* f = std::fopen(path.string().c_str(), "wb");
  if (f == nullptr) {
    std::fprintf(stderr, "can't write %s\n", path.string().c_str());
    return false;
  }
  std::fprintf(f, "P6\n%u %u\n255\n", width, height);
  std::vector<unsigned char> rgb;
  rgb.reserve(rgba.size() / 4 * 3);
  for (size_t i = 0; i < rgba.size(); i += 4) {
    rgb.insert(rgb.end(), {rgba[i], rgba[i + 1], rgba[i + 2]});
  }
  std::fwrite(rgb.data(), 1, rgb.size(), f);
  std::fclose(f);
  return true;
}

// --picture-updates. The copies in an update's window each replace the stream's capture, so the
// last one, the frame Flip copied out, is what remains when the next pad read closes the window.
std::vector<unsigned> g_pictureUpdates;
struct Picture {
  std::string name;
  AuroraReadbackStream stream = 0;
  u64 id = 0;
  u32 width = 0, height = 0;
  int waited = 0;
};
Picture g_open;      // the window being captured (stream 0: none)
bool g_armed = false;
std::vector<Picture> g_closed;  // windows closed, their capture not read back yet
u64 g_pictureId = 0;

void collectPictures() {
  for (auto it = g_closed.begin(); it != g_closed.end();) {
    std::vector<unsigned char> rgba(static_cast<size_t>(it->width) * it->height * 4);
    AuroraReadbackDest dest{it->id, rgba.data(), static_cast<u32>(rgba.size()), GX_FALSE};
    if (AuroraReadbackGet(it->stream, &dest, 1) && dest.found) {
      writePpm(g_directory / (it->name + ".ppm"), rgba, it->width, it->height);
    } else if (++it->waited <= 120) {
      ++it;
      continue;
    } else {
      std::fprintf(stderr, "%s was never read back\n", it->name.c_str());
    }
    AuroraReadbackDestroyStream(it->stream);
    it = g_closed.erase(it);
  }
}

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
  drawMenuMouseOutlines(rgba.data(), g_width, g_height);
  char name[32];
  std::snprintf(name, sizeof name, "frame_%06d.ppm", g_frame);
  writePpm(g_directory / name, rgba, g_width, g_height);
}

// The folder for the pictures: false, having said why, if it can't be made (no pictures are written then).
bool makeDirectory(const std::filesystem::path& directory) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    std::fprintf(stderr, "--dump-frames: can't make %s: %s\n", directory.string().c_str(), ec.message().c_str());
    return false;
  }
  return true;
}

}  // namespace

void initFrameDump(const std::string& directory, int every) {
  if (directory.empty()) {
    return;
  }
  g_directory = directory;
  if (!makeDirectory(g_directory)) {
    return;
  }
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

bool frameDumpPending() { return g_inFlight || !g_closed.empty(); }

void initPictureDump(const std::string& directory, const std::vector<unsigned>& updates) {
  if (directory.empty() || updates.empty()) {
    return;
  }
  g_directory = directory;
  if (!makeDirectory(g_directory)) {
    return;
  }
  g_pictureUpdates = updates;
}

void picturePadRead(unsigned boot, unsigned update) {
  if (g_armed && g_open.stream != 0) {
    g_closed.push_back(g_open);
  }
  g_open = Picture{};
  g_armed = false;
  // The window of `update - 1` closes here; it was armed at that update's pad read.
  if (std::find(g_pictureUpdates.begin(), g_pictureUpdates.end(), update) != g_pictureUpdates.end()) {
    g_armed = true;
    char name[48];
    std::snprintf(name, sizeof name, "pic_%u_%06u", boot, update);
    g_open.name = name;
  }
}

void rebootPictureDump() {
  if (g_armed && g_open.stream != 0) {
    g_closed.push_back(g_open);
  } else if (g_open.stream != 0) {
    AuroraReadbackDestroyStream(g_open.stream);
  }
  g_open = Picture{};
  g_armed = false;
}

void pictureCopy() {
  if (g_pictureUpdates.empty()) {
    return;
  }
  if (g_armed) {
    if (g_open.stream == 0) {
      g_open.stream = AuroraReadbackCreateStream();
    }
    g_open.id = ++g_pictureId;
    if (AuroraReadbackCaptureColor(g_open.stream, g_open.id, &g_open.width, &g_open.height) == GX_FALSE) {
      std::fprintf(stderr, "%s: no capture\n", g_open.name.c_str());
    }
  }
  collectPictures();
}

}  // namespace pc
