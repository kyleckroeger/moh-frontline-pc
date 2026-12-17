// Calls between PC SDK modules.
#pragma once

namespace pc::si {
void retrace();  // si/si.cpp: a retrace happened; poll the controllers after it
}
