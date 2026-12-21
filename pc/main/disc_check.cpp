#include "disc_check.hpp"

#include "settings.hpp"

#include <nod.h>
#include <SDL3/SDL_messagebox.h>

#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace pc {
namespace {

// The disc the decomp is built from: Medal of Honor: Frontline, USA, revision 0.
constexpr char kGameId[] = "GMFE69";
constexpr int kRevision = 0;
constexpr char kTitle[] = "Medal of Honor: Frontline (USA, GMFE69, revision 0)";

// SHA-1 of the game's files as gameFilesHash() reads them: main.dol, the apploader, then every file and folder of the
// disc's file system in its order, each as its path, a NUL, its size (4 bytes, little-endian) and its bytes. Only
// what the game reads counts, so a good dump hashes the same as an ISO, RVZ, CISO, GCZ, WIA or scrubbed image.
// Computed from a dump matching the full-image hashes below.
constexpr char kGameFilesSha1[] = "5c784ecf1c140a4cb4ca168472c827533bd0369a";

// The game program on the disc, as the decomp checks it (extern/decomp/config/GMFE69/target.json).
constexpr char kElfName[] = "Moh2RelGC.elf";
constexpr char kElfSha1[] = "eb75ebc0073db35e75eba06742b151591d36c004";

// The whole 1:1 image of the same dump, for reference: what Dolphin's Verify and Redump list. RVZ and WIA images
// carry the original's SHA-1, which is compared with this.
constexpr unsigned long long kImageSize = 1459978240ull;
constexpr char kImageSha1[] = "483c0e66fddf9a7dd7a4ac1db94d14f34694071c";
// MD5 b6cdf7e9090f32ca51360341f951e51f, CRC32 33295df7.

constexpr char kWindowTitle[] = "Medal of Honor Frontline";

std::string hex(const unsigned char* bytes, size_t n) {
  std::string text;
  char digit[3];
  for (size_t i = 0; i < n; ++i) {
    std::snprintf(digit, sizeof digit, "%02x", bytes[i]);
    text += digit;
  }
  return text;
}

class Sha1 {
 public:
  Sha1() {
    BCryptOpenAlgorithmProvider(&m_algorithm, BCRYPT_SHA1_ALGORITHM, nullptr, 0);
    BCryptCreateHash(m_algorithm, &m_hash, nullptr, 0, nullptr, 0, 0);
  }
  ~Sha1() {
    if (m_hash != nullptr) {
      BCryptDestroyHash(m_hash);
    }
    if (m_algorithm != nullptr) {
      BCryptCloseAlgorithmProvider(m_algorithm, 0);
    }
  }
  Sha1(const Sha1&) = delete;
  Sha1& operator=(const Sha1&) = delete;
  void add(const void* data, size_t size) {
    BCryptHashData(m_hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0);
  }
  std::string finish() {
    unsigned char digest[20];
    BCryptFinishHash(m_hash, digest, sizeof digest, 0);
    return hex(digest, sizeof digest);
  }

 private:
  BCRYPT_ALG_HANDLE m_algorithm = nullptr;
  BCRYPT_HASH_HANDLE m_hash = nullptr;
};

struct NodFree {
  void operator()(NodHandle* handle) const { nod_free(handle); }
};
using Nod = std::unique_ptr<NodHandle, NodFree>;

std::string nodError() {
  const char* message = nod_error_message();
  return message != nullptr ? message : "unknown error";
}

struct Header {
  std::string problem;  // empty: the right game and revision
  std::string imageSha1;  // the original image's SHA-1 if the format keeps it (RVZ, WIA), else empty
};

Header checkHeader(NodHandle* disc) {
  NodDiscHeader header{};
  if (nod_disc_header(disc, &header) != NOD_RESULT_OK) {
    return {"Can't read the disc header: " + nodError() + "."};
  }
  const std::string id(header.game_id, 6);
  std::string title(header.game_title, sizeof header.game_title);
  title = title.c_str();
  if (!NOD_MAGIC_EQ(header.gcn_magic, GCN_MAGIC)) {
    return {"This isn't a GameCube disc image (it is " + id + ", " + title + ")."};
  }
  if (id != kGameId) {
    std::string what = "This disc image is " + title + " (" + id + "), not " + kTitle + ".";
    if (id.compare(0, 3, "GMF") == 0 && id.compare(4, 2, "69") == 0) {
      what += " It is another region's release of the game: the port is built from the US one.";
    }
    return {what};
  }
  if (header.disc_version != kRevision) {
    char text[256];
    std::snprintf(text, sizeof text,
                  "This disc image is revision %d of Medal of Honor: Frontline (USA). The port is built from "
                  "revision %d, the one the decompilation matches, and other revisions aren't supported.",
                  header.disc_version, kRevision);
    return {text};
  }
  Header result;
  NodDiscMeta meta{};
  if (nod_disc_meta(disc, &meta) == NOD_RESULT_OK) {
    static const unsigned char kZero[20] = {};
    if (std::memcmp(meta.sha1, kZero, sizeof kZero) != 0) {
      result.imageSha1 = hex(meta.sha1, sizeof meta.sha1);
    }
  }
  return result;
}

struct FilesHash {
  std::string problem;  // reading failed
  std::string sha1;     // the game's files (kGameFilesSha1)
  std::string elfSha1;  // Moh2RelGC.elf alone
  unsigned long long bytes = 0;
};

struct FstEntry {
  uint32_t index;
  std::string path;
  bool directory;
  uint32_t size;
};

FilesHash hashGameFiles(NodHandle* disc) {
  FilesHash result;
  NodHandle* raw = nullptr;
  if (nod_disc_open_partition(disc, 0, nullptr, &raw) != NOD_RESULT_OK) {
    result.problem = "Can't read the disc's file system: " + nodError() + ".";
    return result;
  }
  Nod partition{raw};
  NodPartitionMeta meta{};
  if (nod_partition_meta(partition.get(), &meta) != NOD_RESULT_OK) {
    result.problem = "Can't read the disc's file system: " + nodError() + ".";
    return result;
  }
  Sha1 all;
  all.add(meta.raw_dol.data, meta.raw_dol.size);
  all.add(meta.raw_apploader.data, meta.raw_apploader.size);

  // Every entry with its full path. Directories' size is the index after their last child.
  struct Walk {
    std::vector<FstEntry> entries;
    std::vector<std::pair<uint32_t, std::string>> folders;  // end index, path
  } walk;
  nod_partition_iterate_fst(
      partition.get(),
      [](uint32_t index, NodNodeKind kind, const char* name, uint32_t size, void* user) -> uint32_t {
        auto& w = *static_cast<Walk*>(user);
        while (!w.folders.empty() && index >= w.folders.back().first) {
          w.folders.pop_back();
        }
        if (index == 0) {  // the root
          w.folders.emplace_back(size, "");
          return index + 1;
        }
        std::string path = (w.folders.empty() ? std::string() : w.folders.back().second) + "/" + name;
        const bool directory = kind == NOD_NODE_KIND_DIRECTORY;
        w.entries.push_back({index, path, directory, directory ? 0u : size});
        if (directory) {
          w.folders.emplace_back(size, path);
        }
        return index + 1;
      },
      &walk);
  if (walk.entries.empty()) {
    result.problem = "The disc's file system is empty.";
    return result;
  }

  std::vector<uint8_t> buffer(4 << 20);
  for (const FstEntry& entry : walk.entries) {
    all.add(entry.path.c_str(), entry.path.size() + 1);
    const uint8_t size[4] = {static_cast<uint8_t>(entry.size), static_cast<uint8_t>(entry.size >> 8),
                             static_cast<uint8_t>(entry.size >> 16), static_cast<uint8_t>(entry.size >> 24)};
    all.add(size, sizeof size);
    if (entry.directory) {
      continue;
    }
    NodHandle* rawFile = nullptr;
    if (nod_partition_open_file(partition.get(), entry.index, &rawFile) != NOD_RESULT_OK) {
      result.problem = "Can't read " + entry.path + " on the disc: " + nodError() + ".";
      return result;
    }
    Nod file{rawFile};
    const bool elf = entry.path == std::string("/") + kElfName;
    Sha1 alone;
    uint64_t left = entry.size;
    while (left > 0) {
      const int64_t n = nod_read(file.get(), buffer.data(), static_cast<size_t>(std::min<uint64_t>(left, buffer.size())));
      if (n <= 0) {
        result.problem = "Reading " + entry.path + " on the disc failed" + (n < 0 ? ": " + nodError() : std::string()) +
                         ". The image may be damaged or cut short.";
        return result;
      }
      all.add(buffer.data(), static_cast<size_t>(n));
      if (elf) {
        alone.add(buffer.data(), static_cast<size_t>(n));
      }
      left -= static_cast<uint64_t>(n);
      result.bytes += static_cast<uint64_t>(n);
    }
    if (elf) {
      result.elfSha1 = alone.finish();
    }
  }
  result.sha1 = all.finish();
  return result;
}

Nod openDisc(const std::string& path, std::string* problem) {
  NodDiscOptions options{};
  options.preloader_threads = 2;  // decompresses ahead of the hash in RVZ and other compressed formats
  NodHandle* raw = nullptr;
  if (nod_disc_open(path.c_str(), &options, &raw) != NOD_RESULT_OK) {
    const std::string why = nodError();
    if (why.find("(os error") != std::string::npos) {  // Windows wouldn't open it: in use, or not allowed
      *problem = "The game can't open the disc image (" + why + ").";
    } else {
      *problem = "This file isn't a disc image the game can read (" + why +
                 "). Disc images are .iso, .gcm or .rvz files, or another format Dolphin writes.";
    }
    return nullptr;
  }
  return Nod{raw};
}

struct Result {
  std::string problem;      // empty: good
  bool canPlayAnyway = false;  // the right game and revision, but the files differ
  std::string filesSha1;
  int elf = -1;  // the game program matches the decomp's: 1 yes, 0 no, -1 not hashed this time
};

// The game's files' hash as settings.ini remembers it for this image ("SIZE TIME SHA1"), or empty.
std::string identity(const std::string& path) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    return {};
  }
  const auto time = std::filesystem::last_write_time(path, ec);
  if (ec) {
    return {};
  }
  return std::to_string(size) + " " + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

Result check(const std::string& path, bool full, bool useCache) {
  Result result;
  Nod disc = openDisc(path, &result.problem);
  if (!disc) {
    return result;
  }
  const Header header = checkHeader(disc.get());
  if (!header.problem.empty()) {
    result.problem = header.problem;
    return result;
  }
  if (!header.imageSha1.empty()) {
    std::fprintf(stderr, "disc image: the original image's SHA-1 is %s%s\n", header.imageSha1.c_str(),
                 header.imageSha1 == kImageSha1 ? " (a good dump)" : " (not the known good dump)");
  }
  if (!full) {
    return result;
  }
  const std::string id = identity(path);
  const std::string cached = settings().get("disc_check");
  if (useCache && !id.empty() && cached.rfind(id + " ", 0) == 0) {
    result.filesSha1 = cached.substr(id.size() + 1);
  } else {
    const auto start = std::chrono::steady_clock::now();
    std::fprintf(stderr, "checking the disc image's game files: %s\n", path.c_str());
    const FilesHash files = hashGameFiles(disc.get());
    if (!files.problem.empty()) {
      result.problem = files.problem;
      return result;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "game files: %.0f MB in %.1f s, SHA-1 %s; %s SHA-1 %s\n", files.bytes / 1e6, seconds,
                 files.sha1.c_str(), kElfName, files.elfSha1.c_str());
    result.filesSha1 = files.sha1;
    result.elf = files.elfSha1 == kElfSha1 ? 1 : 0;
    if (!id.empty()) {
      settings().set("disc_check", id + " " + files.sha1);
      settings().save();
    }
  }
  if (result.filesSha1 != kGameFilesSha1 && result.filesSha1 != settings().get("disc_accepted")) {
    result.problem = std::string("The game's files in this disc image don't match a good dump of ") + kTitle +
                     ". The image may be damaged, cut short or modified, and the game may not work.\n\n"
                     "Expected SHA-1 of the game's files: " + kGameFilesSha1 + "\nThis image's: " + result.filesSha1 +
                     (result.elf == 1   ? std::string("\nThe game program (") + kElfName + ") is intact; other files differ."
                      : result.elf == 0 ? std::string("\nThe game program (") + kElfName + ") differs too."
                                        : std::string()) +
                     "\n\nDumping the disc again usually fixes it. Dolphin's Verify (in the game's Properties) "
                     "checks a whole image against Redump's list of good dumps.";
    result.canPlayAnyway = true;
  }
  return result;
}

std::string utf8(const wchar_t* text) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n - 1 : 0, '\0');
  if (n > 0) {
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
  }
  return out;
}

// Windows' own Open dialog. Empty if the player cancels.
std::string pickDiscImage() {
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  std::string path;
  IFileOpenDialog* dialog = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
    // The formats nod reads (.nkit.iso and scrubbed images are .iso too).
    static const COMDLG_FILTERSPEC kTypes[] = {
        {L"GameCube disc images", L"*.iso;*.gcm;*.rvz;*.wia;*.ciso;*.gcz;*.wbfs;*.tgc;*.nfs"},
        {L"All files", L"*.*"},
    };
    dialog->SetFileTypes(2, kTypes);
    dialog->SetTitle(L"Choose your Medal of Honor: Frontline (USA) disc image");
    dialog->SetOkButtonLabel(L"Play");
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(dialog->Show(nullptr))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dialog->GetResult(&item))) {
        PWSTR name = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
          path = utf8(name);
          CoTaskMemFree(name);
        }
        item->Release();
      }
    }
    dialog->Release();
  } else {
    std::fprintf(stderr, "can't open Windows' file dialog\n");
  }
  if (SUCCEEDED(init)) {
    CoUninitialize();
  }
  return path;
}

enum Answer { kChoose, kPlay, kQuit };

Answer ask(const std::string& message, bool canPlayAnyway) {
  SDL_MessageBoxButtonData buttons[3];
  int n = 0;
  buttons[n++] = {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, kChoose, "Choose another"};
  if (canPlayAnyway) {
    buttons[n++] = {0, kPlay, "Play anyway"};
  }
  buttons[n++] = {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kQuit, "Quit"};
  const SDL_MessageBoxData box{SDL_MESSAGEBOX_WARNING, nullptr, kWindowTitle, message.c_str(), n, buttons, nullptr};
  int answer = kQuit;
  if (!SDL_ShowMessageBox(&box, &answer)) {
    return kQuit;
  }
  return static_cast<Answer>(answer);
}

bool isFile(const std::string& path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::is_regular_file(std::filesystem::path(path), ec);
}

}  // namespace

DiscChoice findDisc(const std::string& given, bool interactive, bool fullCheck) {
  std::string path = given;
  bool picked = false;
  if (path.empty()) {
    path = settings().get("disc");
    if (!path.empty() && !isFile(path) && interactive) {
      const std::string message = "The disc image chosen before isn't there any more:\n" + path +
                                  "\n\nChoose your copy of " + kTitle + ".";
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, kWindowTitle, message.c_str(), nullptr);
      path.clear();
    }
  }
  for (;;) {
    if (!isFile(path)) {
      if (!interactive) {
        std::fprintf(stderr, path.empty() ? "no disc image given\n" : "can't find the disc image: %s\n", path.c_str());
        return {{}, 2};
      }
      if (!picked && path.empty() && given.empty()) {
        // The first run: say what's needed before the dialog opens.
        const std::string message = std::string("Choose your own copy of ") + kTitle +
                                    ": a disc image such as an .iso or .rvz file, as Dolphin or a disc dumper "
                                    "makes it.\n\nThe game remembers it in settings.ini.";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, kWindowTitle, message.c_str(), nullptr);
      }
      path = pickDiscImage();
      if (path.empty()) {
        return {{}, 0};
      }
      picked = true;
    }
    const Result result = check(path, fullCheck, true);
    if (result.problem.empty()) {
      if (picked) {
        settings().set("disc", path);
        settings().save();
      }
      return {path, 0};
    }
    std::fprintf(stderr, "%s: %s\n", path.c_str(), result.problem.c_str());
    if (!interactive) {
      return {{}, 2};
    }
    switch (ask(path + "\n\n" + result.problem, result.canPlayAnyway)) {
    case kPlay:
      settings().set("disc_accepted", result.filesSha1);  // don't ask again for this image
      if (picked) {
        settings().set("disc", path);
      }
      settings().save();
      return {path, 0};
    case kChoose:
      path.clear();
      break;
    case kQuit:
      return {{}, 2};
    }
  }
}

int verifyDisc(const std::string& path) {
  const Result result = check(path, true, false);
  if (!result.problem.empty()) {
    std::fprintf(stderr, "%s\n", result.problem.c_str());
    return 1;
  }
  std::fprintf(stderr, "%s: a good dump of %s\n", path.c_str(), kTitle);
  return 0;
}

}  // namespace pc
