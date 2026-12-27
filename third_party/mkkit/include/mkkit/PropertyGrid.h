#pragma once

// Rows of a property grid that edits several objects at once: a value that differs says so, an edit gives all of them the new value (of a
// vector only the component that was touched), and a button brings back the default. Values are text, as scene files and tables have them.
//   mkkit::Property p{.key = "mass", .label = "Mass", .type = mkkit::PropertyType::Float, .values = {"1", "2.5"}, .standard = "1"};
//   if (mkkit::propertyRow(p, iconFont)) ... // p.values[i] is the new text of object i
#include <optional>
#include <string>
#include <vector>

namespace mkkit {

enum class PropertyType { Text, Bool, Int, UInt, Float, Seconds, Vec3, Color, Enum, ReadOnly };

struct Property {
    std::string key;                      // tells the rows apart
    std::string label, tooltip;
    PropertyType type = PropertyType::Text;
    std::vector<std::string> choices;     // Enum
    std::vector<std::string> values;      // one per object
    std::optional<std::string> standard;  // the default; none: no button for it
    float speed = 0.0f;                   // of a drag (Float, Seconds, Vec3); 0: by the size of the value
    float trailing = 0.0f;                // width the app needs behind the row for a button of its own
};

bool propertyMixed(const Property& p);    // the objects have different values
bool propertyStandard(const Property& p); // all of them have the default (also when there is none to compare with)

// Draws the row; the last object's value is what a drag starts from. True: values changed
bool propertyRow(Property& p, bool iconFont);

// Number text as the row writes it: the shortest one that reads back the same
std::string propertyNumber(float v);

} // namespace mkkit
