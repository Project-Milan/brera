// The string table label text is translated through when it is measured and drawn. The host
// implements it over its own table.
#pragma once
#include <string>

namespace brera {

class Localizer {
public:
    virtual ~Localizer() = default;

    // The text for `key`, or `key` itself when the table has none: text that is already final
    // passes through unchanged.
    virtual std::string get(const std::string& key) const = 0;
};

} // namespace brera
