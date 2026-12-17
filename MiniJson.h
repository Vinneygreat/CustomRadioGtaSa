#pragma once

// Small self-contained JSON reader for the radio.dat schema used by Flame's Story.
// Supports objects, arrays, strings (including \uXXXX), numbers, booleans and null.

#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include <utility>

namespace crjson {

struct Value {
    enum class Type { Null, Boolean, Number, String, Array, Object } type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::map<std::string, Value> object;

    const Value& operator[](const char* key) const {
        static const Value nullValue{};
        auto it = object.find(key ? key : "");
        return it == object.end() ? nullValue : it->second;
    }

    const Value& operator[](int index) const {
        static const Value nullValue{};
        return index < 0 ? nullValue : (*this)[static_cast<std::size_t>(index)];
    }

    const Value& operator[](std::size_t index) const {
        static const Value nullValue{};
        return index < array.size() ? array[index] : nullValue;
    }

    std::size_t size() const {
        if (type == Type::Array) return array.size();
        if (type == Type::Object) return object.size();
        return 0;
    }

    std::string asString(const std::string& fallback = {}) const {
        return type == Type::String ? string : fallback;
    }

    double asNumber(double fallback = 0.0) const {
        return type == Type::Number ? number : fallback;
    }
};

class Parser {
public:
    explicit Parser(const std::string& input) : m_input(input) {}

    bool Parse(Value& out, std::string& error) {
        m_pos = 0;
        SkipWhitespace();
        if (!ParseValue(out)) {
            error = m_error.empty() ? "Invalid JSON" : m_error;
            return false;
        }
        SkipWhitespace();
        if (m_pos != m_input.size()) {
            error = "Unexpected characters after JSON value";
            return false;
        }
        return true;
    }

private:
    const std::string& m_input;
    std::size_t m_pos = 0;
    std::string m_error;

    void Fail(const char* message) {
        if (m_error.empty()) m_error = message;
    }

    void SkipWhitespace() {
        while (m_pos < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[m_pos]))) ++m_pos;
    }

    bool Consume(char ch) {
        SkipWhitespace();
        if (m_pos < m_input.size() && m_input[m_pos] == ch) { ++m_pos; return true; }
        return false;
    }

    static void AppendUtf8(std::string& out, unsigned int cp) {
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ReadHex4(unsigned int& value) {
        if (m_pos + 4 > m_input.size()) return false;
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_input[m_pos++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned int>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned int>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        SkipWhitespace();
        if (m_pos >= m_input.size() || m_input[m_pos++] != '"') return false;
        out.clear();
        while (m_pos < m_input.size()) {
            char c = m_input[m_pos++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) { Fail("Control character in string"); return false; }
            if (c != '\\') { out.push_back(c); continue; }
            if (m_pos >= m_input.size()) { Fail("Incomplete string escape"); return false; }
            c = m_input[m_pos++];
            switch (c) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned int cp = 0;
                    if (!ReadHex4(cp)) { Fail("Invalid Unicode escape"); return false; }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (m_pos + 2 > m_input.size() || m_input[m_pos] != '\\' || m_input[m_pos + 1] != 'u') {
                            Fail("Invalid Unicode surrogate pair"); return false;
                        }
                        m_pos += 2;
                        unsigned int low = 0;
                        if (!ReadHex4(low) || low < 0xDC00 || low > 0xDFFF) { Fail("Invalid Unicode low surrogate"); return false; }
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: Fail("Unknown string escape"); return false;
            }
        }
        Fail("Unterminated string");
        return false;
    }

    bool ParseNumber(Value& out) {
        SkipWhitespace();
        const std::size_t start = m_pos;
        if (m_pos < m_input.size() && m_input[m_pos] == '-') ++m_pos;
        while (m_pos < m_input.size() && std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) ++m_pos;
        if (m_pos < m_input.size() && m_input[m_pos] == '.') {
            ++m_pos;
            while (m_pos < m_input.size() && std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) ++m_pos;
        }
        if (m_pos < m_input.size() && (m_input[m_pos] == 'e' || m_input[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_input.size() && (m_input[m_pos] == '+' || m_input[m_pos] == '-')) ++m_pos;
            while (m_pos < m_input.size() && std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) ++m_pos;
        }
        if (start == m_pos) return false;
        const std::string token = m_input.substr(start, m_pos - start);
        char* end = nullptr;
        out.number = std::strtod(token.c_str(), &end);
        if (!end || *end != '\0') { Fail("Invalid number"); return false; }
        out.type = Value::Type::Number;
        return true;
    }

    bool ParseArray(Value& out) {
        if (!Consume('[')) return false;
        out.type = Value::Type::Array;
        out.array.clear();
        SkipWhitespace();
        if (Consume(']')) return true;
        while (true) {
            Value item;
            if (!ParseValue(item)) return false;
            out.array.push_back(std::move(item));
            if (Consume(']')) return true;
            if (!Consume(',')) { Fail("Expected comma in array"); return false; }
        }
    }

    bool ParseObject(Value& out) {
        if (!Consume('{')) return false;
        out.type = Value::Type::Object;
        out.object.clear();
        SkipWhitespace();
        if (Consume('}')) return true;
        while (true) {
            std::string key;
            if (!ParseString(key)) { Fail("Expected object key"); return false; }
            if (!Consume(':')) { Fail("Expected colon after object key"); return false; }
            Value value;
            if (!ParseValue(value)) return false;
            out.object[key] = std::move(value);
            if (Consume('}')) return true;
            if (!Consume(',')) { Fail("Expected comma in object"); return false; }
        }
    }

    bool ParseValue(Value& out) {
        SkipWhitespace();
        if (m_pos >= m_input.size()) { Fail("Unexpected end of JSON"); return false; }
        const char c = m_input[m_pos];
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (c == '"') { out.type = Value::Type::String; return ParseString(out.string); }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return ParseNumber(out);
        if (m_input.compare(m_pos, 4, "true") == 0) { m_pos += 4; out.type = Value::Type::Boolean; out.boolean = true; return true; }
        if (m_input.compare(m_pos, 5, "false") == 0) { m_pos += 5; out.type = Value::Type::Boolean; out.boolean = false; return true; }
        if (m_input.compare(m_pos, 4, "null") == 0) { m_pos += 4; out.type = Value::Type::Null; return true; }
        Fail("Unexpected token");
        return false;
    }
};

} // namespace crjson
