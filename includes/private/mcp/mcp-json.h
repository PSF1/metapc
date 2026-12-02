/* MetaPC - a small JSON value for the MCP server (parse and serialise, nothing more). */
#ifndef _MCP_JSON_H_
#define _MCP_JSON_H_

#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

class Json {
public:
        enum Type { NUL, BOOL, NUMBER, STRING, ARRAY, OBJECT };

        Json() : type(NUL), b(false), num(0) {}
        Json(bool v) : type(BOOL), b(v), num(0) {}
        Json(int v) : type(NUMBER), b(false), num(v) {}
        Json(int64_t v) : type(NUMBER), b(false), num((double)v) {}
        Json(uint32_t v) : type(NUMBER), b(false), num(v) {}
        Json(double v) : type(NUMBER), b(false), num(v) {}
        Json(const char *v) : type(STRING), b(false), num(0), str(v) {}
        Json(const std::string &v) : type(STRING), b(false), num(0), str(v) {}

        static Json array() {
                Json j;
                j.type = ARRAY;
                return j;
        }
        static Json object() {
                Json j;
                j.type = OBJECT;
                return j;
        }

        /* Parses text; false (and an error message) if it is not valid JSON. */
        static bool parse(const std::string &text, Json &out, std::string *error = NULL);
        std::string dump() const;

        Type get_type() const { return type; }
        bool is_null() const { return type == NUL; }
        bool is_bool() const { return type == BOOL; }
        bool is_number() const { return type == NUMBER; }
        bool is_string() const { return type == STRING; }
        bool is_array() const { return type == ARRAY; }
        bool is_object() const { return type == OBJECT; }

        bool as_bool(bool def = false) const { return type == BOOL ? b : def; }
        double as_number(double def = 0) const { return type == NUMBER ? num : def; }
        int64_t as_int(int64_t def = 0) const { return type == NUMBER ? (int64_t)num : def; }
        const std::string &as_string() const { return str; }

        /* Arrays. */
        size_t size() const { return type == ARRAY ? items.size() : type == OBJECT ? members.size() : 0; }
        const Json &operator[](size_t i) const;
        Json &push(const Json &v);

        /* Objects. */
        bool has(const char *key) const;
        const Json &operator[](const char *key) const; /* a null value if missing */
        Json &set(const char *key, const Json &v);
        const std::vector<std::pair<std::string, Json>> &object_members() const { return members; }

private:
        Type type;
        bool b;
        double num;
        std::string str;
        std::vector<Json> items;
        std::vector<std::pair<std::string, Json>> members;

        void dump_to(std::string &out) const;
};

void json_escape_to(std::string &out, const std::string &s);

#endif /* _MCP_JSON_H_ */
