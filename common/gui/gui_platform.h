#pragma once
// Internal: what pixel_gui.cpp needs from the operating system. Implemented in gui_win32.cpp / gui_x11.cpp.
#include <string>

namespace gui {
namespace platform {
bool readSettings(std::string& text);          // whole settings.ini; false if there is none
bool writeSettings(const std::string& text);   // creates the folder, replaces the file atomically
unsigned millis();                             // monotonic
} // namespace platform
} // namespace gui
