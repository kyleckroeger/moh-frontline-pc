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

}  // namespace pc
