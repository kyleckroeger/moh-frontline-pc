#include "settings.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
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

// UTF-16 (little- or big-endian) as UTF-8; a lone surrogate becomes U+FFFD.
std::string utf16ToUtf8(const std::string& bytes, bool bigEndian) {
  std::string out;
  const auto unit = [&](size_t i) {
    const unsigned a = static_cast<unsigned char>(bytes[i]);
    const unsigned b = static_cast<unsigned char>(bytes[i + 1]);
    return bigEndian ? (a << 8 | b) : (b << 8 | a);
  };
  for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
    unsigned c = unit(i);
    if (c >= 0xd800 && c < 0xdc00 && i + 3 < bytes.size() && unit(i + 2) >= 0xdc00 && unit(i + 2) < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + (unit(i + 2) - 0xdc00);
      i += 2;
    } else if (c >= 0xd800 && c < 0xe000) {
      c = 0xfffd;
    }
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else if (c < 0x800) {
      out += static_cast<char>(0xc0 | c >> 6);
      out += static_cast<char>(0x80 | (c & 0x3f));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xe0 | c >> 12);
      out += static_cast<char>(0x80 | (c >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (c & 0x3f));
    } else {
      out += static_cast<char>(0xf0 | c >> 18);
      out += static_cast<char>(0x80 | (c >> 12 & 0x3f));
      out += static_cast<char>(0x80 | (c >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (c & 0x3f));
    }
  }
  return out;
}

}  // namespace

bool readTextLines(const std::filesystem::path& file, std::vector<std::string>* lines, bool* missing) {
  lines->clear();
  std::error_code ec;
  const bool exists = std::filesystem::exists(file, ec);
  if (missing != nullptr) {
    *missing = !exists && !ec;
  }
  std::ifstream in(file, std::ios::binary);
  if (!in || std::filesystem::is_directory(file, ec)) {
    return false;
  }
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) {
    return false;
  }
  if (text.size() >= 2 && (text.compare(0, 2, "\xff\xfe") == 0 || text.compare(0, 2, "\xfe\xff") == 0)) {
    text = utf16ToUtf8(text.substr(2), text[0] == '\xfe');
  } else if (text.compare(0, 3, "\xef\xbb\xbf") == 0) {
    text.erase(0, 3);
  }
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines->push_back(std::move(line));
    start = end + 1;
  }
  return true;
}

void Settings::load(const std::filesystem::path& file) {
  m_file = file;
  bool missing = false;
  if (!readTextLines(file, &m_lines, &missing) && !missing) {
    // Kept as it is: a change made in the settings is then not saved, rather than writing over the player's file.
    std::fprintf(stderr, "can't read %s: the settings are the defaults, and changes to them aren't saved\n",
                 file.string().c_str());
    m_file.clear();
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
