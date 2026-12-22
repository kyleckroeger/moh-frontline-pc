// "Loading..." on the port's own black screens (loading_text.cpp).
//
// Some screens are the port's, not the game's: the black from a level's end (VI turned black) through the in-place
// restart to the new program's first picture (quit to the menu goes the same way), and the picture held while the
// new game's controller pick is gone past (screen_skip.hpp). Nothing moves on them, so once one has lasted a quarter of
// a second, the window shows black with "Loading..." in its bottom right corner (the held picture gives way to it too:
// the game is drawing the next screen into the frame by then): in white, in the game's own font (the pause screen's and
// the after-mission menu's, PauseScreenFont.gfn, the same file as shell.viv's SaveContReplay.gfn), at the size the
// menus draw it, in the 640x448 picture's place so it sits where the menus' text does in widescreen too. Its dots come
// one at a time.
//
// The font is read from the disc at start-up (shell.viv, through the game's disc access) and kept by the port: the
// game's own copy may be gone while the program starts again.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pc {

// After the disc is open. False (with a line in the log saying why) if the font can't be read: the screens stay
// plain black then.
bool loadLoadingFont();

// One of the game's fonts (a .gfn), as the port draws it: its glyphs and kerning, and the glyph picture in white with
// the font's coverage as alpha.
struct GameFont {
  struct Glyph {
    int width = 0, height = 0, u = 0, v = 0;  // in the picture
    int advance = 0, xOffset = 0, yOffset = 0;
    bool kerns = false;
  };
  std::vector<Glyph> glyphs;  // by character code (missing: width 0, advance 0)
  std::vector<bool> present;
  struct Kern {
    int first, next, amount;
  };
  std::vector<Kern> kerns;
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
};

// A .gfn file's bytes as the game's font code reads them (FontFile.h): false if it isn't one the port reads (its
// picture 4-bit or 8-bit indexed with an intensity-alpha palette, as the game's text fonts are).
bool parseGameFont(const uint8_t* file, size_t size, GameFont* out);

// Where each glyph of `text` goes, in the font's units from the pen at (0, 0), as FONT_drawtexta places them.
struct PlacedGlyph {
  int code;
  float x, y;
};
std::vector<PlacedGlyph> layoutText(const GameFont& font, const std::string& text, float* width);

// The text on the screen now: "Loading" with one to three dots, by how long the screen has lasted.
std::string loadingText(double seconds);

// Each frame the game hands over (main.cpp's onFrame): whether the port shows black or holds a picture now instead
// of the game's frame. True if the text is due (the screen has lasted long enough).
bool loadingTextDue(bool hidden);

// Draws black over the whole window and the text on it into the frame being made, with Dear ImGui.
void drawLoadingText();

// The same text drawn in software on a picture of the game's shape (RGBA, any size), for tests and dumps.
void drawLoadingTextOn(uint8_t* rgba, int width, int height, const std::string& text);

// --dump-frames: also write the first frame the text shows on, and then every --dump-every, as loading_FRAME.ppm:
// black with the text, at 1280x720, drawn in software from the same font and places.
void initLoadingTextDump(const std::string& directory, int every);
void dumpLoadingText(int frame);

}  // namespace pc
