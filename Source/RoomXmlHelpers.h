// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cctype>
#include <cstddef>
#include <string>

namespace roomxml
{
inline std::string trim(const std::string& input)
{
    size_t first = 0;
    while (first < input.size() && std::isspace(static_cast<unsigned char>(input[first])))
        ++first;
    size_t last = input.size();
    while (last > first && std::isspace(static_cast<unsigned char>(input[last - 1])))
        --last;
    return input.substr(first, last - first);
}

inline std::string sanitizeFileName(const std::string& name, const char* fallback)
{
    std::string out;
    const auto trimmed = trim(name);
    out.reserve(trimmed.size());
    for (unsigned char ch : trimmed) {
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|' || ch == ' ') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    while (!out.empty() && out.front() == '.')
        out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == ' '))
        out.pop_back();
    if (out.size() > 80)
        out.resize(80);
    return out.empty() ? std::string(fallback != nullptr ? fallback : "") : out;
}

inline std::string escapeXmlAttr(const std::string& raw)
{
    std::string out;
    out.reserve(raw.size() + 8);
    for (char ch : raw) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

inline std::string unescapeXmlAttr(const std::string& escaped)
{
    std::string out;
    out.reserve(escaped.size());
    for (size_t i = 0; i < escaped.size(); ++i) {
        if (escaped[i] == '&') {
            if (escaped.compare(i, 5, "&amp;") == 0) {
                out.push_back('&');
                i += 4;
            } else if (escaped.compare(i, 4, "&lt;") == 0) {
                out.push_back('<');
                i += 3;
            } else if (escaped.compare(i, 4, "&gt;") == 0) {
                out.push_back('>');
                i += 3;
            } else if (escaped.compare(i, 6, "&quot;") == 0) {
                out.push_back('"');
                i += 5;
            } else if (escaped.compare(i, 6, "&apos;") == 0) {
                out.push_back('\'');
                i += 5;
            } else {
                out.push_back('&');
            }
        } else {
            out.push_back(escaped[i]);
        }
    }
    return out;
}

inline std::string extractXmlAttr(const std::string& tag, const std::string& attrName)
{
    const std::string key = attrName + "=\"";
    size_t pos = 0;
    while (true) {
        pos = tag.find(key, pos);
        if (pos == std::string::npos)
            return {};
        // Require a whole attribute name (start of string or preceded by whitespace).
        if (pos == 0 || std::isspace(static_cast<unsigned char>(tag[pos - 1])))
            break;
        pos += 1;
    }
    pos += key.size();
    const size_t end = tag.find('"', pos);
    if (end == std::string::npos)
        return {};
    return unescapeXmlAttr(tag.substr(pos, end - pos));
}

} // namespace roomxml
