/**
 * json_parse.hpp - Lightweight, header-only JSON parsing utilities.
 *
 * Generic helpers for reading JSON config files from disk into typed
 * values. Header-only so consumers can include without linking.
 */

#ifndef OGX_JSON_PARSE_HPP
#define OGX_JSON_PARSE_HPP

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ogx {
namespace json {

inline const char* skip_ws(const char* p) {
    if (!p) return nullptr;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

inline const char* parse_string(const char* p, std::string& out) {
    p = skip_ws(p);
    if (*p != '"') return nullptr;
    p++;

    out.clear();
    while (*p && *p != '"') {
        if (*p == '\\' && *(p + 1)) {
            p++;
            switch (*p) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                default: out += *p; break;
            }
        } else {
            out += *p;
        }
        p++;
    }
    if (*p != '"') return nullptr;
    return p + 1;
}

inline const char* parse_number(const char* p, double& out) {
    if (!p) return nullptr;
    p = skip_ws(p);
    char* endptr;
    out = strtod(p, &endptr);
    if (endptr == p) return nullptr;
    return endptr;
}

inline const char* parse_bool(const char* p, bool& out) {
    if (!p) return nullptr;
    p = skip_ws(p);
    if (strncmp(p, "true", 4) == 0) {
        out = true;
        return p + 4;
    }
    if (strncmp(p, "false", 5) == 0) {
        out = false;
        return p + 5;
    }
    return nullptr;
}

inline const char* skip_value(const char* p) {
    p = skip_ws(p);
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\\' && *(p + 1)) p++;
            p++;
        }
        return *p ? p + 1 : nullptr;
    } else if (*p == '{') {
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '{') depth++;
            else if (*p == '}') depth--;
            else if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && *(p + 1)) p++;
                    p++;
                }
            }
            p++;
        }
        return p;
    } else if (*p == '[') {
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '[') depth++;
            else if (*p == ']') depth--;
            else if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && *(p + 1)) p++;
                    p++;
                }
            }
            p++;
        }
        return p;
    } else if (strncmp(p, "null", 4) == 0) {
        return p + 4;
    } else if (strncmp(p, "true", 4) == 0) {
        return p + 4;
    } else if (strncmp(p, "false", 5) == 0) {
        return p + 5;
    } else if (*p == '-' || (*p >= '0' && *p <= '9')) {
        while (*p && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+' || *p == 'e' || *p == 'E')) {
            p++;
        }
        return p;
    }
    return nullptr;
}

// Find and return pointer to start of a nested object by key
inline const char* find_object(const char* json, const char* key) {
    const char* p = skip_ws(json);
    if (*p != '{') return nullptr;
    p++;

    while (*p) {
        p = skip_ws(p);
        if (*p == '}') return nullptr;

        std::string k;
        p = parse_string(p, k);
        if (!p) return nullptr;

        p = skip_ws(p);
        if (*p != ':') return nullptr;
        p++;
        p = skip_ws(p);

        if (k == key) {
            return p;
        }

        p = skip_value(p);
        if (!p) return nullptr;

        p = skip_ws(p);
        if (*p == ',') p++;
    }
    return nullptr;
}

// Parse a float value from a nested object
inline bool parse_float_from_object(const char* obj, const char* key, float& out) {
    const char* p = find_object(obj, key);
    if (p) {
        double val;
        if (parse_number(p, val)) {
            out = (float)val;
            return true;
        }
    }
    return false;
}

// Parse a double value from a nested object
inline bool parse_double_from_object(const char* obj, const char* key, double& out) {
    const char* p = find_object(obj, key);
    if (p) {
        double val;
        if (parse_number(p, val)) {
            out = val;
            return true;
        }
    }
    return false;
}

// Parse a long value from a nested object
inline bool parse_long_from_object(const char* obj, const char* key, long& out) {
    const char* p = find_object(obj, key);
    if (p) {
        double val;
        if (parse_number(p, val)) {
            out = (long)val;
            return true;
        }
    }
    return false;
}

// Parse an int value from a nested object
inline bool parse_int_from_object(const char* obj, const char* key, int& out) {
    const char* p = find_object(obj, key);
    if (p) {
        double val;
        if (parse_number(p, val)) {
            out = (int)val;
            return true;
        }
    }
    return false;
}

// Parse a bool value from a nested object
inline bool parse_bool_from_object(const char* obj, const char* key, bool& out) {
    const char* p = find_object(obj, key);
    if (p) {
        return parse_bool(p, out) != nullptr;
    }
    return false;
}

// Parse a string value from a nested object
inline bool parse_string_from_object(const char* obj, const char* key, std::string& out) {
    const char* p = find_object(obj, key);
    if (p) {
        return parse_string(p, out) != nullptr;
    }
    return false;
}

// Find and return pointer to start of a JSON array by key
// Returns pointer to '[' or nullptr if not found
inline const char* find_array(const char* json, const char* key) {
    const char* p = find_object(json, key);
    if (p && *p == '[') {
        return p;
    }
    return nullptr;
}

// Parse a fixed-size float array from a JSON object field
// Returns true if found and parsed, false otherwise. Partial fills up to max_count.
inline bool parse_float_array_from_object(const char* obj, const char* key, float* out, int max_count) {
    const char* arr = find_array(obj, key);
    if (!arr) return false;
    const char* p = arr + 1;  // skip '['
    for (int i = 0; i < max_count; i++) {
        p = skip_ws(p);
        if (!p || *p == ']') break;
        out[i] = strtof(p, const_cast<char**>(&p));
        p = skip_ws(p);
        if (*p == ',') p++;
    }
    return true;
}

// Iterator helper for JSON arrays
// Returns pointer to first element (after '[') or nullptr
inline const char* array_begin(const char* arr) {
    if (!arr || *arr != '[') return nullptr;
    const char* p = skip_ws(arr + 1);
    if (*p == ']') return nullptr;  // Empty array
    return p;
}

// Advance to next array element
// Returns pointer to next element or nullptr if at end
inline const char* array_next(const char* elem) {
    if (!elem) return nullptr;
    const char* p = skip_value(elem);
    if (!p) return nullptr;
    p = skip_ws(p);
    if (*p == ',') {
        p = skip_ws(p + 1);
        if (*p && *p != ']') return p;
    }
    return nullptr;
}

// Extract a substring from JSON (for storing raw JSON fragments)
inline std::string extract_json_value(const char* start) {
    const char* end = skip_value(start);
    if (!end || end <= start) return "";
    return std::string(start, end - start);
}

}  // namespace json
}  // namespace ogx

#endif  // OGX_JSON_PARSE_HPP
