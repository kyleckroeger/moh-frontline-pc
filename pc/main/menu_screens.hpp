// The menu screens the mouse knows: descriptions from the screens' scripts (tools/menu_screens.py writes them to
// menu_screens.inc; its comment says how to read one). menu_mouse.cpp lets the mouse point at a described screen's
// items only; other screens take clicks, the right button and the wheel.
#pragma once

#include <cstdint>

namespace pc {

// Where an item is pointed at, from what the screen draws (menu_mouse.cpp).
enum : uint8_t {
  kMenuAreaDraws = 0,  // what the control and those below it draw
  kMenuAreaTexts = 1,  // the texts they draw
  kMenuAreaDesk = 2,   // a desk object: the control's highlight picture, drawn or not, in its shape
  kMenuAreaExtra = 3,  // the port's own item, by its text (the pause screen's SETTINGS)
  kMenuAreaKey = 4,    // a key of the name screens' typewriter (name_entry.cpp's key caps)
  kMenuAreaLine = 5,   // a text the control itself draws, by its words (a message box's YES and NO)
  kMenuAreaRows = 6,   // row `value` of a scrolling list: the value-th text from the top that controls `control` to
                       // `last` draw (the memory card's files: the controls draw the files round, not the rows)
  kMenuAreaTextRow = 7,  // the texts the control draws, reaching right to x = `last` (the game's 640 by 448): a row
                         // whose boxes are in the screen's backdrop (the Bonus screen's ON and OFF)
};

// A condition on the screen's script variables.
enum : uint8_t {
  kMenuIs = 0,       // the word at `offset` in the control's variables is `value`
  kMenuIsNot = 1,    // it isn't
  kMenuEnabled = 2,  // the control takes events
};

struct MenuCond {
  uint8_t kind;
  uint16_t control;
  uint16_t offset;
  int32_t value;
};

// The pad event `event` sent until the word at `offset` in the control's variables is `value`.
struct MenuStep {
  uint8_t event;
  uint16_t control;
  uint16_t offset;
  int32_t value;
};

struct MenuItemDesc {
  int32_t value;      // the selection's value when it is selected
  uint8_t area;       // kMenuArea*
  uint16_t control;   // the control drawing it, or the typewriter's key
  uint16_t last;      // kMenuAreaRows: the last of the list's controls; kMenuAreaTextRow: the row's right end
  const char* extra;  // kMenuAreaExtra, kMenuAreaLine: the item's text
  const char* name;
};

// A list: its selection is the word at `offset` in control `control`'s variables; pad event `prev` makes it smaller
// and `next` larger (both 0: the typewriter's keys, moved as name_entry.cpp knows).
struct MenuGroupDesc {
  const char* name;
  uint16_t control;
  uint16_t offset;
  uint8_t prev, next;
  const MenuCond* show;  // all hold: its items can be pointed at
  uint8_t showCount;
  const MenuCond* focus;  // all hold: the pad moves it (none: whenever shown)
  uint8_t focusCount;
  const MenuStep* enter;  // the steps that give it the pad
  uint8_t enterCount;
  const MenuItemDesc* items;
  uint8_t itemCount;
  // A list of rows that scrolls (the memory card's files): the row the selection is on, as the word at
  // `cursorOffset` in control `cursorControl`'s variables (0xffff: none). The items' values are rows: an item is
  // selected when the cursor is on its row, and pointing at it moves the selection by the rows between.
  uint16_t cursorControl;
  uint16_t cursorOffset;
};

struct MenuScreenDesc {
  const char* file;  // the screen file's name, as the game loads it
  const char* about;
  const MenuGroupDesc* groups;
  uint8_t groupCount;
};

// The description of screen file `file` (its name without folders, any case), or null.
const MenuScreenDesc* findMenuScreen(const char* file);
// All of them, for tests.
const MenuScreenDesc* menuScreens(int* count);

}  // namespace pc
