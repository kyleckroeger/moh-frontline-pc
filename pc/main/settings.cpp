#include "settings.hpp"

#include <cstdio>
#include <fstream>
#include <system_error>

namespace pc {
namespace {

std::string trim(const std::string& s) {
  const size_t first = s.find_first_not_of(" \t\r");
  const size_t last = s.find_last_not_of(" \t\r");
  return first == std::string::npos ? std::string() : s.substr(first, last - first + 1);
}

// The key a line sets, or empty for comments and blank lines.
std::string keyOf(const std::string& line) {
  const size_t equals = line.find('=');
  if (line.empty() || line[0] == '#' || line[0] == ';' || equals == std::string::npos) {
    return {};
  }
  return trim(line.substr(0, equals));
}

}  // namespace

void Settings::load(const std::filesystem::path& file) {
  m_file = file;
  m_lines.clear();
  std::ifstream in(file);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    m_lines.push_back(line);
  }
}

std::string Settings::get(const char* key) const {
  std::string value;
  for (const std::string& line : m_lines) {
    if (keyOf(line) == key) {
      value = trim(line.substr(line.find('=') + 1));  // the last one counts
    }
  }
  return value;
}

void Settings::set(const char* key, const std::string& value) {
  const std::string line = std::string(key) + " = " + value;
  bool found = false;
  for (auto it = m_lines.begin(); it != m_lines.end();) {
    if (keyOf(*it) == key) {
      if (found) {
        it = m_lines.erase(it);  // a repeat would override the new value
        continue;
      }
      *it = line;
      found = true;
    }
    ++it;
  }
  if (!found) {
    m_lines.push_back(line);
  }
}

bool Settings::save() const {
  if (m_file.empty()) {
    return false;
  }
  // Written beside the file, then moved over it, so a crash mid-write never leaves half a file.
  std::filesystem::path temp = m_file;
  temp += ".new";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    for (const std::string& line : m_lines) {
      out << line << "\r\n";
    }
    if (!out) {
      std::fprintf(stderr, "can't write %s\n", temp.string().c_str());
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temp, m_file, ec);
  if (ec) {
    std::fprintf(stderr, "can't write %s: %s\n", m_file.string().c_str(), ec.message().c_str());
    return false;
  }
  return true;
}

Settings& settings() {
  static Settings s;
  return s;
}

}  // namespace pc
