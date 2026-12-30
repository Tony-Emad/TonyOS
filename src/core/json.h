#pragma once
// Just enough JSON for the web API and the Bluetooth remote: read one flat
// object ({"title": "Hi", "value": 40, "on": true}) and write escaped strings.

#include <map>
#include <string>

namespace json {

// Values come back as text: strings unescaped, numbers / true / false / null as written.
// Nested objects and arrays are skipped. False if the text isn't an object.
bool parse(const std::string& text, std::map<std::string, std::string>& out);

std::string quote(const std::string& s);  // "\"escaped\""

} // namespace json
