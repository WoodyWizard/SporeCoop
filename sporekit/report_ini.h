// Portable settings redaction for problem reports. The caller decodes UTF-16 and masks private paths.
#pragma once

#include <string>

namespace sk {

inline std::string redact_ini(std::string s)
{
    // Binary or undecoded UTF-16 cannot be filtered reliably.
    if (s.find('\0') != std::string::npos)
        return {};
    std::string out;
    // BUG-1791 (CORE-12): strip leading UTF-8 BOM on line 1 so key matching works on BOM-prefixed INI files
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    auto should_redact_key = [](const std::string& raw_key) {
        size_t a = 0, b = raw_key.size();
        while (a < b && (raw_key[a] == ' ' || raw_key[a] == '\t' || raw_key[a] == '\r' ||
                         raw_key[a] == '\v' || raw_key[a] == '\f'))
            a++;
        while (b > a && (raw_key[b - 1] == ' ' || raw_key[b - 1] == '\t' || raw_key[b - 1] == '\r' ||
                         raw_key[b - 1] == '\v' || raw_key[b - 1] == '\f'))
            b--;
        std::string k;
        k.reserve(b - a);
        for (size_t j = a; j < b; j++) {
            unsigned char c = (unsigned char)raw_key[j];
            k.push_back((char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c));
        }
        if (k == "last_address" || k == "password")
            return true;
        if (k.size() > 6 && k.compare(0, 6, "server") == 0) {
            for (size_t j = 6; j < k.size(); j++)
                if (k[j] < '0' || k[j] > '9')
                    return false;
            return true;
        }
        return false;
    };
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find_first_of("\r\n", i);
        if (e != std::string::npos && s[e] == '\r' && e + 1 < s.size() && s[e + 1] == '\n')
            e++;
        std::string line = s.substr(i, e == std::string::npos ? std::string::npos : e - i + 1);
        size_t eq = line.find('=');
        if (eq != std::string::npos && should_redact_key(line.substr(0, eq)))
            line = line.substr(0, eq + 1) + "(hidden in reports)\n";
        out += line;
        if (e == std::string::npos)
            break;
        i = e + 1;
    }
    return out;
}

} // namespace sk
