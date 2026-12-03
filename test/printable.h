// Test helper for the characters that YAML allows only in quoted scalars.

#ifndef IGNAME_TEST_PRINTABLE_H_
#define IGNAME_TEST_PRINTABLE_H_

#include <string>

// Replaces each character that YAML allows only in quoted scalars with a
// printable one of the same length and kind: DEL with 'x', C1 controls with
// U+00A0 and U+FFFE/U+FFFF with U+FFFD.
inline std::string MakePrintable(std::string s) {
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    const unsigned char next =
        i + 1 < s.size() ? static_cast<unsigned char>(s[i + 1]) : 0;
    if (c == 0x7F) {
      s[i] = 'x';
    } else if (c == 0xC2 && next >= 0x80 && next <= 0x9F && next != 0x85) {
      s[i + 1] = static_cast<char>(0xA0);
    } else if (c == 0xEF && next == 0xBF && i + 2 < s.size() &&
               (static_cast<unsigned char>(s[i + 2]) & 0xFE) == 0xBE) {
      s[i + 2] = static_cast<char>(0xBD);
    }
  }
  return s;
}

#endif  // IGNAME_TEST_PRINTABLE_H_
