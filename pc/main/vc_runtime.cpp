// The Visual C++ runtime check (vc_runtime.hpp).
//
// SDL3.dll, webgpu_dawn.dll and nod.dll need the runtime (vcruntime140.dll and its siblings). Were they loaded with
// the .exe, Windows would refuse to start it where the runtime is missing, with its own "was not found" message,
// before any of the game's code ran. So the .exe loads them when first used (-Wl,--delayload, pc/main/CMakeLists.txt),
// and this file checks for the runtime first, in a constructor that runs before the game's own static constructors.
// Where it's there, the DLLs are loaded at once, as Windows did before. Where it isn't, a player is asked whether to
// install it: Microsoft's installer is downloaded from Microsoft, its signature checked, and run with Windows'
// permission prompt. A test run (vc_runtime's quietRun) gets one line on stderr and exit code 3 instead.
//
// Test switches (environment variables; with MOH_TEST_VCRT set, nothing is ever installed or opened):
//   MOH_TEST_VCRT=missing|old             the first check says the runtime is missing or too old; later ones are real
//   MOH_TEST_VCRT=missing-always|old-always   every check does
//   MOH_TEST_VCRT_LOG=FILE                each step is written to FILE
//   MOH_TEST_VCRT_DIR=FOLDER              download into FOLDER instead of the temporary folder
//   MOH_TEST_VCRT_URL=URL                 download from URL (to test a failed download)
//   MOH_TEST_VCRT_FILE=FILE               use FILE as the download (its signature is still checked)
//   MOH_TEST_VCRT_INSTALL_EXIT=N          the installer's exit code to act out (0 if unset)
//   MOH_TEST_VCRT_THEN_EXIT=1             exit (code 0) once the check has passed and the DLLs are loaded

#include "vc_runtime.hpp"

#include "console.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace pc {
namespace {

// The oldest runtime the DLLs may use: the Visual C++ version they were built with (their PE header's linker version),
// as Microsoft requires (a runtime at least as new as the build tools). tools/package.py checks it against the DLLs.
constexpr int kNeedMajor = 14;
constexpr int kNeedMinor = 51;
// The runtime's DLLs the prebuilt DLLs import (tools/package.py checks that there are no others).
constexpr const wchar_t* kRuntimeDlls[] = {L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll",
                                          L"msvcp140_atomic_wait.dll"};
// Microsoft's permanent link to the newest x64 Visual C++ v14 Redistributable.
constexpr wchar_t kUrl[] = L"https://aka.ms/vc14/vc_redist.x64.exe";
constexpr wchar_t kTitle[] = L"Medal of Honor Frontline";
constexpr int kExitCode = 3;  // the game can't run without it

char g_summary[96] = "not checked";

// --- Test switches and the test log ---

std::wstring env(const wchar_t* name) {
  const wchar_t* value = _wgetenv(name);
  return value != nullptr ? value : L"";
}

bool testing() { return !env(L"MOH_TEST_VCRT").empty(); }

void note(const wchar_t* format, ...) {
  const std::wstring path = env(L"MOH_TEST_VCRT_LOG");
  if (path.empty()) {
    return;
  }
  if (std::FILE* f = _wfopen(path.c_str(), L"a")) {
    va_list args;
    va_start(args, format);
    wchar_t line[2048];
    std::vswprintf(line, sizeof line / sizeof *line, format, args);
    va_end(args);
    std::fprintf(f, "%ls\n", line);
    std::fclose(f);
  }
}

// --- The check ---

struct Check {
  bool ok = false;
  bool missing = false;  // else too old
  bool notFound = false;  // missing: not there at all, rather than there but unusable
  std::wstring dll;      // the DLL that is missing or too old
  std::wstring path;     // where it was found
  std::wstring version;  // its version, if found
};

std::wstring versionText(const VS_FIXEDFILEINFO& info) {
  wchar_t text[48];
  std::swprintf(text, 48, L"%u.%u.%u", HIWORD(info.dwFileVersionMS), LOWORD(info.dwFileVersionMS),
                HIWORD(info.dwFileVersionLS));
  return text;
}

bool fileVersion(const std::wstring& path, VS_FIXEDFILEINFO* out) {
  DWORD ignored = 0;
  const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
  if (size == 0) {
    return false;
  }
  std::vector<char> data(size);
  VS_FIXEDFILEINFO* info = nullptr;
  UINT length = 0;
  if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
      !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || length < sizeof *info) {
    return false;
  }
  *out = *info;
  return true;
}

bool newEnough(const VS_FIXEDFILEINFO& info) {
  const int major = HIWORD(info.dwFileVersionMS);
  const int minor = LOWORD(info.dwFileVersionMS);
  return major > kNeedMajor || (major == kNeedMajor && minor >= kNeedMinor);
}

// Loads each of the runtime's DLLs as the prebuilt DLLs' imports would be (the usual search: the game's folder, then
// System32) and checks its version. Where all are there and new enough they stay loaded; otherwise none stays, so a
// runtime installed afterwards is the one loaded next time.
Check check(int pass) {
  Check result;
  const std::wstring test = env(L"MOH_TEST_VCRT");
  if ((pass == 0 && (test == L"missing" || test == L"old")) || test == L"missing-always" || test == L"old-always") {
    result.missing = test.rfind(L"missing", 0) == 0;
    result.notFound = result.missing;
    result.dll = result.missing ? L"vcruntime140.dll" : L"msvcp140.dll";
    result.path = L"C:\\Windows\\System32\\" + result.dll;
    result.version = result.missing ? L"" : L"14.40.33810";
    note(L"check %d: %ls %ls (MOH_TEST_VCRT=%ls)", pass, result.dll.c_str(),
         result.missing ? L"missing" : L"too old: 14.40.33810", test.c_str());
    return result;
  }
  std::vector<HMODULE> loaded;
  std::wstring lowest;
  // A damaged DLL is reported here, not in Windows' own "Bad Image" box.
  DWORD errorMode = 0;
  SetThreadErrorMode(SEM_FAILCRITICALERRORS, &errorMode);
  for (const wchar_t* dll : kRuntimeDlls) {
    HMODULE module = LoadLibraryW(dll);
    if (module == nullptr) {
      result.missing = true;
      result.notFound = GetLastError() == ERROR_MOD_NOT_FOUND;
      result.dll = dll;
      break;
    }
    loaded.push_back(module);
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(module, path, sizeof path / sizeof *path);
    VS_FIXEDFILEINFO info{};
    if (n == 0 || !fileVersion(path, &info) || !newEnough(info)) {
      result.dll = dll;
      result.path = n != 0 ? path : L"";
      result.version = info.dwSignature != 0 ? versionText(info) : L"unknown";
      break;
    }
    if (lowest.empty()) {
      lowest = versionText(info);  // vcruntime140.dll's, which the installer names
    }
  }
  SetThreadErrorMode(errorMode, nullptr);
  result.ok = result.dll.empty();
  if (!result.ok) {
    for (HMODULE module : loaded) {
      FreeLibrary(module);
    }
    note(L"check %d: %ls %ls%ls", pass, result.dll.c_str(), result.missing ? L"missing" : L"too old: ",
         result.version.c_str());
  } else {
    std::snprintf(g_summary, sizeof g_summary, "%ls (needs %d.%d)", lowest.c_str(), kNeedMajor, kNeedMinor);
    note(L"check %d: ok, %ls", pass, lowest.c_str());
  }
  return result;
}

std::wstring problem(const Check& c) {
  wchar_t text[512];
  if (c.missing) {
    std::swprintf(text, 512, L"Microsoft's Visual C++ Redistributable isn't installed on this PC (%ls %ls).",
                  c.dll.c_str(), c.notFound ? L"was not found" : L"couldn't be loaded");
  } else {
    std::swprintf(text, 512,
                  L"The Microsoft Visual C++ Redistributable on this PC is version %ls; the game needs %d.%d or "
                  L"later.",
                  c.version.c_str(), kNeedMajor, kNeedMinor);
  }
  return text;
}

// --- Test runs: no dialogs ---

bool usable(HANDLE handle) {
  return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

// A run nobody watches, or one that only prints: the options main.cpp treats as a test run, those that print and exit,
// and output redirected to a pipe or file. A player's run has no output handles at all (a Windows program).
bool quietRun() {
  if (usable(GetStdHandle(STD_OUTPUT_HANDLE)) || usable(GetStdHandle(STD_ERROR_HANDLE))) {
    return true;
  }
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool quiet = false;
  for (int i = 1; argv != nullptr && i < argc; ++i) {
    for (const wchar_t* flag : {L"--headless", L"--lockstep", L"--press", L"--input-script", L"--window-test",
                                L"--help", L"-h", L"--version", L"--verify-disc", L"--restart-supervised"}) {
      quiet = quiet || std::wcscmp(argv[i], flag) == 0;
    }
  }
  LocalFree(argv);
  return quiet;
}

// --- Dialogs ---

// TaskDialogIndirect is in version 6 of the common controls, which the .exe's manifest doesn't ask for (so that SDL's
// own dialogs stay as they are): its resource 2 is a manifest that does, activated just for these dialogs.
using TaskDialogFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);

struct Controls {
  HANDLE context = INVALID_HANDLE_VALUE;
  TaskDialogFn taskDialog = nullptr;
};

Controls& controls() {
  static Controls c = [] {
    Controls made;
    wchar_t exe[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, exe, sizeof exe / sizeof *exe);
    ACTCTXW actctx{sizeof actctx};
    actctx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
    actctx.lpSource = exe;
    actctx.lpResourceName = MAKEINTRESOURCEW(2);
    made.context = CreateActCtxW(&actctx);
    ULONG_PTR cookie = 0;
    if (made.context != INVALID_HANDLE_VALUE && ActivateActCtx(made.context, &cookie)) {
      if (HMODULE comctl = LoadLibraryW(L"comctl32.dll")) {
        made.taskDialog = reinterpret_cast<TaskDialogFn>(GetProcAddress(comctl, "TaskDialogIndirect"));
      }
      DeactivateActCtx(0, cookie);
    }
    note(L"task dialog: %ls", made.taskDialog != nullptr ? L"yes" : L"no (message boxes instead)");
    return made;
  }();
  return c;
}

// Shows a task dialog with the common controls 6 active. Returns the button clicked, or 0 if it couldn't.
int showTaskDialog(TASKDIALOGCONFIG* config) {
  Controls& c = controls();
  if (c.taskDialog == nullptr) {
    return 0;
  }
  ULONG_PTR cookie = 0;
  ActivateActCtx(c.context, &cookie);
  int button = 0;
  const HRESULT hr = c.taskDialog(config, &button, nullptr, nullptr);
  DeactivateActCtx(0, cookie);
  return SUCCEEDED(hr) ? button : 0;
}

constexpr int kInstall = 100;
constexpr int kOpenPage = 101;

// Asks whether to install. True for Install.
bool askToInstall(const Check& c) {
  wchar_t found[256];
  if (c.missing) {
    std::swprintf(found, 256, L"It isn't installed on this PC (%ls %ls).", c.dll.c_str(),
                  c.notFound ? L"was not found" : L"couldn't be loaded");
  } else {
    std::swprintf(found, 256, L"This PC has version %ls; the game needs %d.%d or later.", c.version.c_str(),
                  kNeedMajor, kNeedMinor);
  }
  const std::wstring content =
      std::wstring(found) + (c.missing ? L"\n\nInstall it now?" : L"\n\nUpdate it now?") +
      L" It is a download of about 20 MB from Microsoft, and Windows will ask for your permission to install it.";
  const TASKDIALOG_BUTTON buttons[] = {{kInstall, L"Install"}, {IDCANCEL, L"Cancel"}};
  TASKDIALOGCONFIG config{sizeof config};
  config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
  config.pszWindowTitle = kTitle;
  config.pszMainIcon = TD_WARNING_ICON;
  config.pszMainInstruction = c.missing ? L"Medal of Honor: Frontline needs the Microsoft Visual C++ Redistributable"
                                        : L"Medal of Honor: Frontline needs a newer Microsoft Visual C++ "
                                          L"Redistributable";
  config.pszContent = content.c_str();
  config.cButtons = 2;
  config.pButtons = buttons;
  config.nDefaultButton = kInstall;
  note(L"dialog: ask: %ls", content.c_str());
  int button = showTaskDialog(&config);
  if (button == 0) {
    const std::wstring text = std::wstring(config.pszMainInstruction) + L".\n\n" + content;
    button = MessageBoxW(nullptr, text.c_str(), kTitle, MB_YESNO | MB_ICONWARNING) == IDYES ? kInstall : IDCANCEL;
  }
  note(L"answer: %ls", button == kInstall ? L"Install" : L"Cancel");
  return button == kInstall;
}

// Says why it couldn't be installed and offers Microsoft's download in the browser instead.
void offerBrowser(const std::wstring& why) {
  wchar_t content[1536];
  std::swprintf(content, sizeof content / sizeof *content,
                L"%ls\n\nYou can download it in your browser instead: run the file it downloads, "
                L"VC_redist.x64.exe, then start the game again.\n\n%ls",
                why.c_str(), kUrl);
  const TASKDIALOG_BUTTON buttons[] = {{kOpenPage, L"Download in browser"}, {IDCLOSE, L"Close"}};
  TASKDIALOGCONFIG config{sizeof config};
  config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
  config.pszWindowTitle = kTitle;
  config.pszMainIcon = TD_ERROR_ICON;
  config.pszMainInstruction = L"The Visual C++ Redistributable wasn't installed";
  config.pszContent = content;
  config.cButtons = 2;
  config.pButtons = buttons;
  config.nDefaultButton = kOpenPage;
  note(L"dialog: failed: %ls", why.c_str());
  int button = showTaskDialog(&config);
  if (button == 0) {
    const std::wstring text = std::wstring(content) + L"\n\nOpen the download in your browser now?";
    button = MessageBoxW(nullptr, text.c_str(), kTitle, MB_YESNO | MB_ICONERROR) == IDYES ? kOpenPage : IDCLOSE;
  }
  if (button != kOpenPage) {
    note(L"answer: Close");
    return;
  }
  if (testing()) {
    note(L"answer: Download in browser: would open %ls", kUrl);
    return;
  }
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  ShellExecuteW(nullptr, L"open", kUrl, nullptr, nullptr, SW_SHOWNORMAL);
  if (SUCCEEDED(com)) {
    CoUninitialize();
  }
}

// --- Download and signature ---

struct Download {
  std::wstring url;
  std::wstring path;  // where it goes
  volatile LONG cancel = 0;
  volatile LONG done = 0;
  volatile LONG64 received = 0;
  volatile LONG64 total = 0;
  std::wstring error;     // empty: downloaded and verified
  HANDLE file = nullptr;  // the verified file, held open so it can't be changed before it runs
  std::wstring version;   // the installer's version
};

// "WHAT (error N: Windows' text for it)".
std::wstring lastError(const wchar_t* what, DWORD code) {
  wchar_t* message = nullptr;
  const bool winhttp = code >= 12000 && code < 12200;
  FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS |
                     (winhttp ? FORMAT_MESSAGE_FROM_HMODULE : 0),
                 winhttp ? GetModuleHandleW(L"winhttp.dll") : nullptr, code, 0, reinterpret_cast<wchar_t*>(&message),
                 0, nullptr);
  std::wstring text = message != nullptr ? message : L"";
  LocalFree(message);
  while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ' || text.back() == L'.')) {
    text.pop_back();
  }
  wchar_t number[32];
  std::swprintf(number, 32, code >= 0x80000000u ? L"error %#lx" : L"error %lu", code);
  return std::wstring(what) + (*what != L'\0' ? L" (" : L"(") + number + (text.empty() ? L"" : L": " + text) + L")";
}

// Downloads d.url to d.path (following Microsoft's redirects; HTTPS only). Empty on success, else why not.
std::wstring fetch(Download& d) {
  URL_COMPONENTSW parts{sizeof parts};
  wchar_t host[256];
  wchar_t path[2048];
  parts.lpszHostName = host;
  parts.dwHostNameLength = 256;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 2048;
  if (!WinHttpCrackUrl(d.url.c_str(), 0, 0, &parts)) {
    return lastError(L"Not a web address", GetLastError());
  }
  HINTERNET session = WinHttpOpen(L"moh_frontline", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (session == nullptr) {  // before Windows 8.1
    session = WinHttpOpen(L"moh_frontline", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                          WINHTTP_NO_PROXY_BYPASS, 0);
  }
  HINTERNET connection = session != nullptr ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
  HINTERNET request =
      connection != nullptr
          ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                               parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
          : nullptr;
  std::wstring error;
  HANDLE out = INVALID_HANDLE_VALUE;
  if (parts.nScheme != INTERNET_SCHEME_HTTPS) {
    error = L"Not an https address";
  } else if (request == nullptr || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                                       WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
             !WinHttpReceiveResponse(request, nullptr)) {
    error = lastError(L"Couldn't connect to Microsoft's download server", GetLastError());
  } else {
    DWORD status = 0;
    DWORD size = sizeof status;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    wchar_t length[32] = L"";
    size = sizeof length;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &size,
                            WINHTTP_NO_HEADER_INDEX)) {
      d.total = _wtoi64(length);
    }
    if (status != 200) {
      wchar_t text[96];
      std::swprintf(text, 96, L"Microsoft's download server answered %lu", status);
      error = text;
    } else {
      const std::wstring part = d.path + L".part";
      out = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (out == INVALID_HANDLE_VALUE) {
        error = lastError(L"Couldn't write the download", GetLastError());
      }
      std::vector<char> buffer(1 << 16);
      while (error.empty()) {
        if (d.cancel) {
          error = L"cancelled";
          break;
        }
        DWORD got = 0;
        if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &got)) {
          error = lastError(L"The download stopped", GetLastError());
          break;
        }
        if (got == 0) {
          if (d.total > 0 && d.received != d.total) {
            error = L"The download stopped before its end";
          }
          break;
        }
        DWORD wrote = 0;
        if (!WriteFile(out, buffer.data(), got, &wrote, nullptr) || wrote != got) {
          error = lastError(L"Couldn't write the download", GetLastError());
          break;
        }
        d.received += got;
      }
      CloseHandle(out);
      if (error.empty() && !MoveFileExW(part.c_str(), d.path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        error = lastError(L"Couldn't write the download", GetLastError());
      }
      if (!error.empty()) {
        DeleteFileW(part.c_str());
      }
    }
  }
  if (request != nullptr) {
    WinHttpCloseHandle(request);
  }
  if (connection != nullptr) {
    WinHttpCloseHandle(connection);
  }
  if (session != nullptr) {
    WinHttpCloseHandle(session);
  }
  return error;
}

std::wstring certName(PCCERT_CONTEXT cert, DWORD type, const void* parameter) {
  wchar_t name[256] = L"";
  CertGetNameStringW(cert, type, 0, const_cast<void*>(parameter), name, 256);
  return name;
}

// Whether the file, open as `file`, carries a valid Authenticode signature by Microsoft: one Windows trusts, whose
// signer is Microsoft Corporation and whose chain ends at one of Microsoft's own root certificates. Empty if so.
std::wstring checkSignature(HANDLE file, const std::wstring& path) {
  WINTRUST_FILE_INFO info{sizeof info};
  info.pcwszFilePath = path.c_str();
  info.hFile = file;
  WINTRUST_DATA data{sizeof data};
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &info;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const LONG trust = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
  std::wstring error;
  if (trust != ERROR_SUCCESS) {
    error = lastError(L"The download isn't validly signed", static_cast<DWORD>(trust));
  } else {
    CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
    CRYPT_PROVIDER_SGNR* signer = provider != nullptr ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
    if (signer == nullptr || signer->csCertChain < 2) {
      error = L"The download's signature has no certificate chain";
    } else {
      const std::wstring organization =
          certName(signer->pasCertChain[0].pCert, CERT_NAME_ATTR_TYPE, szOID_ORGANIZATION_NAME);
      const std::wstring root =
          certName(signer->pasCertChain[signer->csCertChain - 1].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, nullptr);
      note(L"signature: valid; signer %ls (%ls), root %ls", organization.c_str(),
           certName(signer->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, nullptr).c_str(), root.c_str());
      if (organization != L"Microsoft Corporation" || root.rfind(L"Microsoft Root Certificate Authority", 0) != 0) {
        error = L"The download isn't signed by Microsoft (signed by " + organization + L", " + root + L")";
      }
    }
  }
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
  return error;
}

DWORD WINAPI downloadThread(void* parameter) {
  Download& d = *static_cast<Download*>(parameter);
  const std::wstring given = testing() ? env(L"MOH_TEST_VCRT_FILE") : L"";
  if (!given.empty()) {
    d.path = given;
    note(L"download: skipped, using %ls", given.c_str());
  } else {
    note(L"download: %ls to %ls", d.url.c_str(), d.path.c_str());
    d.error = fetch(d);
    note(L"download: %ls, %lld bytes", d.error.empty() ? L"done" : d.error.c_str(), static_cast<long long>(d.received));
  }
  if (d.error.empty()) {
    // Others may read it but not change or delete it until it has run.
    d.file = CreateFileW(d.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
    if (d.file == INVALID_HANDLE_VALUE) {
      d.file = nullptr;
      d.error = lastError(L"Couldn't open the download", GetLastError());
    } else {
      d.error = checkSignature(d.file, d.path);
    }
  }
  VS_FIXEDFILEINFO info{};
  if (d.error.empty() && fileVersion(d.path, &info)) {
    d.version = versionText(info);
    note(L"installer version %ls", d.version.c_str());
    if (!newEnough(info)) {
      wchar_t text[256];
      std::swprintf(text, 256, L"Microsoft's download is version %ls, older than the %d.%d the game needs",
                    d.version.c_str(), kNeedMajor, kNeedMinor);
      d.error = text;
    }
  }
  InterlockedExchange(&d.done, 1);
  return 0;
}

std::wstring megabytes(LONG64 bytes) {
  wchar_t text[32];
  std::swprintf(text, 32, L"%.1f", static_cast<double>(bytes) / 1e6);
  return text;
}

HRESULT CALLBACK progressCallback(HWND window, UINT notification, WPARAM wparam, LPARAM, LONG_PTR data) {
  Download& d = *reinterpret_cast<Download*>(data);
  if (notification == TDN_TIMER) {
    if (d.done) {
      SendMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
      return S_OK;
    }
    const LONG64 total = d.total;
    const LONG64 received = d.received;
    if (total > 0) {
      SendMessageW(window, TDM_SET_PROGRESS_BAR_POS, static_cast<WPARAM>(received * 100 / total), 0);
      const std::wstring text = L"Downloading from Microsoft: " + megabytes(received) + L" of " + megabytes(total) +
                                L" MB";
      SendMessageW(window, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(text.c_str()));
    }
  } else if (notification == TDN_BUTTON_CLICKED && wparam == IDCANCEL && !d.done) {
    InterlockedExchange(&d.cancel, 1);
    note(L"download: Cancel clicked");
  }
  return S_OK;
}

// Downloads and checks the installer, showing its progress. False if cancelled (d.cancel) or failed (d.error says why).
bool download(Download& d) {
  HANDLE thread = CreateThread(nullptr, 0, downloadThread, &d, 0, nullptr);
  if (thread == nullptr) {
    d.error = lastError(L"Couldn't start the download", GetLastError());
    return false;
  }
  TASKDIALOGCONFIG config{sizeof config};
  config.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
  config.pszWindowTitle = kTitle;
  config.pszMainInstruction = L"Downloading the Microsoft Visual C++ Redistributable";
  config.pszContent = L"Connecting to Microsoft...";
  config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
  config.pfCallback = progressCallback;
  config.lpCallbackData = reinterpret_cast<LONG_PTR>(&d);
  note(L"dialog: progress");
  if (showTaskDialog(&config) == 0) {
    note(L"download: no progress dialog");
  }
  if (d.cancel) {
    // The game exits: a download that is still connecting isn't waited for (WinHTTP may take a minute to give up).
    if (WaitForSingleObject(thread, 2000) == WAIT_OBJECT_0) {
      DeleteFileW((d.path + L".part").c_str());
    }
    return false;
  }
  WaitForSingleObject(thread, INFINITE);
  CloseHandle(thread);
  return d.error.empty();
}

// --- Installing ---

// Runs the verified installer with Windows' permission prompt and waits for it. Empty if it installed.
std::wstring install(Download& d, bool* restart) {
  const wchar_t* parameters = L"/install /passive /norestart";
  DWORD code = 0;
  if (testing()) {
    note(L"install: would run \"%ls\" %ls, as administrator (ShellExecuteEx runas)", d.path.c_str(), parameters);
    code = static_cast<DWORD>(_wtoi(env(L"MOH_TEST_VCRT_INSTALL_EXIT").c_str()));
  } else {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW run{sizeof run};
    run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    run.lpVerb = L"runas";
    run.lpFile = d.path.c_str();
    run.lpParameters = parameters;
    run.nShow = SW_SHOWNORMAL;
    const bool started = ShellExecuteExW(&run) && run.hProcess != nullptr;
    const DWORD error = started ? 0 : GetLastError();
    if (SUCCEEDED(com)) {
      CoUninitialize();
    }
    if (!started) {
      return error == ERROR_CANCELLED ? L"Windows' permission to install was not given."
                                      : lastError(L"The installer didn't start", error);
    }
    WaitForSingleObject(run.hProcess, INFINITE);
    GetExitCodeProcess(run.hProcess, &code);
    CloseHandle(run.hProcess);
  }
  note(L"install: exit code %lu", code);
  // 3010: installed, Windows must restart to finish; 1641: it is restarting; 1638: a newer one is installed already.
  *restart = code == 3010 || code == 1641;
  if (code == 0 || code == 3010 || code == 1641 || code == 1638) {
    return L"";
  }
  if (code == 1602) {
    return L"The installation was cancelled.";
  }
  wchar_t text[96];
  std::swprintf(text, 96, L"The installer stopped with error %lu.", code);
  return text;
}

void finished(Download& d) {
  if (d.file != nullptr) {
    CloseHandle(d.file);
    d.file = nullptr;
  }
  if (!testing() && !d.path.empty()) {
    DeleteFileW(d.path.c_str());
  }
}

// Asks, downloads, installs and checks again. Returns only if the runtime is there now; otherwise exits.
void installOrExit(const Check& first) {
  if (!askToInstall(first)) {
    std::_Exit(kExitCode);
  }
  Download d;
  d.url = testing() && !env(L"MOH_TEST_VCRT_URL").empty() ? env(L"MOH_TEST_VCRT_URL") : kUrl;
  std::wstring folder = testing() ? env(L"MOH_TEST_VCRT_DIR") : L"";
  if (folder.empty()) {
    wchar_t temp[MAX_PATH + 1];
    GetTempPathW(MAX_PATH + 1, temp);
    folder = std::wstring(temp) + L"Medal of Honor Frontline";
  }
  CreateDirectoryW(folder.c_str(), nullptr);
  d.path = folder + L"\\VC_redist.x64.exe";
  if (!download(d)) {
    if (d.cancel) {
      note(L"exit: download cancelled");
      std::_Exit(kExitCode);
    }
    finished(d);
    offerBrowser(d.error + L".");
    std::_Exit(kExitCode);
  }
  bool restart = false;
  const std::wstring error = install(d, &restart);
  finished(d);
  if (!error.empty()) {
    offerBrowser(error);
    std::_Exit(kExitCode);
  }
  const Check again = check(1);
  if (again.ok) {
    note(L"installed: the game starts");
    return;
  }
  if (restart) {
    note(L"dialog: restart Windows");
    MessageBoxW(nullptr, L"The Visual C++ Redistributable is installed, but Windows must restart to finish. Restart "
                         L"Windows, then start the game again.",
                kTitle, MB_OK | MB_ICONINFORMATION);
    std::_Exit(kExitCode);
  }
  offerBrowser(L"The installer finished, but the game still can't use it. " + problem(again));
  std::_Exit(kExitCode);
}

// --- Loading the DLLs that need the runtime ---

// Loads the DLLs the .exe loads on first use (its delay-import table), from the game's folder, as Windows would have
// loaded them with the .exe: a missing one is reported now rather than at its first call.
void loadDelayedDlls(bool quiet) {
  const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
  if (directory.VirtualAddress == 0) {
    return;
  }
  wchar_t folder[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(nullptr, folder, sizeof folder / sizeof *folder);
  std::wstring dir(folder, n);
  dir.resize(dir.find_last_of(L'\\') + 1);
  for (const auto* entry = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR*>(base + directory.VirtualAddress);
       entry->DllNameRVA != 0; ++entry) {
    const char* name = reinterpret_cast<const char*>(base + entry->DllNameRVA);
    std::wstring path = dir;
    for (const char* c = name; *c != '\0'; ++c) {
      path += static_cast<wchar_t>(*c);
    }
    DWORD errorMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &errorMode);
    const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    const DWORD error = GetLastError();
    SetThreadErrorMode(errorMode, nullptr);
    if (module != nullptr) {
      continue;
    }
    const std::wstring why = lastError(L"", error);
    wchar_t text[1024];
    std::swprintf(text, 1024, L"%hs couldn't be loaded from the game's folder %ls. Unzip the whole release again.",
                  name, why.c_str());
    note(L"load: %ls", text);
    if (quiet) {
      std::fprintf(stderr, "%ls\n", text);
    } else {
      MessageBoxW(nullptr, text, kTitle, MB_OK | MB_ICONERROR);
    }
    std::_Exit(kExitCode);
  }
}

// After checkCpu (101) and before every other static constructor.
__attribute__((constructor(102))) void checkVcRuntime() {
  const bool quiet = quietRun();
  if (testing()) {
    // Proof that nothing that needs the runtime loaded before this check.
    std::wstring loaded;
    for (const wchar_t* dll : {L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll",
                               L"msvcp140_atomic_wait.dll", L"SDL3.dll", L"webgpu_dawn.dll", L"nod.dll",
                               L"dxcompiler.dll"}) {
      if (GetModuleHandleW(dll) != nullptr) {
        loaded += std::wstring(loaded.empty() ? L"" : L", ") + dll;
      }
    }
    note(L"start: quiet run %ls; loaded before the check: %ls", quiet ? L"yes" : L"no",
         loaded.empty() ? L"none" : loaded.c_str());
  }
  const Check first = check(0);
  if (!first.ok) {
    if (quiet) {
      setUpConsole();
      std::fprintf(stderr, "%ls Install it from %ls\n", problem(first).c_str(), kUrl);
      note(L"exit: quiet run, printed");
      std::fflush(nullptr);
      std::_Exit(kExitCode);
    }
    installOrExit(first);
  }
  loadDelayedDlls(quiet);
  if (testing()) {
    note(L"loaded: SDL3.dll %ls", GetModuleHandleW(L"SDL3.dll") != nullptr ? L"yes" : L"no");
    if (!env(L"MOH_TEST_VCRT_THEN_EXIT").empty()) {
      note(L"exit: the game would start");
      std::_Exit(0);
    }
  }
}

}  // namespace

const char* vcRuntimeSummary() { return g_summary; }

}  // namespace pc
