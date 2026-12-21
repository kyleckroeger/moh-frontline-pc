// settings.ini in the user folder: "key = value" lines, with comments (# or ;) kept as they are when the port
// writes a value back.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace pc {

class Settings {
 public:
  void load(const std::filesystem::path& file);
  // The value of key, or empty.
  std::string get(const char* key) const;
  // Replaces key's line, or adds one at the end; save() writes the file.
  void set(const char* key, const std::string& value);
  bool save() const;
  const std::filesystem::path& file() const { return m_file; }

 private:
  std::filesystem::path m_file;
  std::vector<std::string> m_lines;
};

// The user folder's settings.ini, loaded at start.
Settings& settings();

// A text file's lines, for settings.ini and bindings.ini: UTF-8 with or without a byte order mark (Notepad writes
// one when asked), or UTF-16 with one (Notepad's "Unicode"), as UTF-8 without line ends. False if the file is there
// but can't be read (a folder, no permission, locked); missing is set when it isn't there at all.
bool readTextLines(const std::filesystem::path& file, std::vector<std::string>* lines, bool* missing = nullptr);

}  // namespace pc
