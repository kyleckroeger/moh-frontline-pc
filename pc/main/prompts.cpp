#include "prompts.hpp"

#include "bindings.hpp"
#include "boot_count.hpp"
#include "keycaps.hpp"
#include "page_prompts.hpp"
#include "pad_devices.hpp"
#include "pad_glyphs.hpp"
#include "pad_play.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>
#include <dolphin/gx.h>
#include <pc/input.h>
#include <pc/prompts.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pc {
namespace {

// The prompt sprites: the GameCube's buttons as the menus' and the pause screen's libraries name them (in the
// shell the A button is X_button.gsh, B Tri_button, X Cir_button, Y Squ_button: names from another console).
enum Kind {
  kA,
  kB,
  kX,
  kY,
  kPad,  // the whole control pad: "browse"
  kPadUp,
  kPadRight,
  kPadDown,
  kPadLeft,
  kPadHighlight,  // a lit arm laid over the pad
  kL,
  kR,
  kKinds,
  kControllerScreen = 100,  // not a prompt: a picture only the controller layout screens show
  kJournal,                 // a journal page, its A and B buttons painted in (page_prompts.hpp)
  kLayoutPage,              // a controller layout picture with its buttons' jobs (page_prompts.hpp)
};

struct SpriteName {
  const char* name;
  int kind;
};
constexpr SpriteName kSpriteNames[] = {
    {"X_button", kA},          {"Tri_button", kB},           {"Cir_button", kX},          {"Squ_button", kY},
    {"DPad_blank", kPad},      {"DPad_Up", kPadUp},          {"DPad_Right", kPadRight},   {"DPad_Down", kPadDown},
    {"DPad_Left", kPadLeft},   {"DPad_UpHL", kPadHighlight}, {"DPad_RightHL", kPadHighlight},
    {"DPad_DownHL", kPadHighlight}, {"DPad_LeftHL", kPadHighlight},
    {"L1_button", kL},         {"L2_button", kL},            {"R1_button", kR},           {"R2_button", kR},
    // The controller layout screens' pictures (Controller_Main.SCR, ControllerConfigs.SCR, CustomController.SCR).
    {"Control_master", kControllerScreen},       {"Config_Choice_master", kControllerScreen},
    {"ConfigCustom_master", kControllerScreen},  {"Config_Choice_CM", kControllerScreen},
    {"Config_Choice_MS", kControllerScreen},
};

// The menu action each button stands for (bindings.cpp's [menu]).
const char* menuAction(int kind) {
  switch (kind) {
  case kA:
    return "accept";
  case kB:
    return "back";
  case kX:
    return "x";
  case kY:
    return "y";
  case kL:
    return "l";
  case kR:
    return "r";
  default:
    return nullptr;
  }
}

std::atomic<PromptStyle> g_style{PromptStyle::Automatic};
std::atomic_bool g_hints{true};
std::atomic<uint64_t> g_controllerScreenMs{0};
std::atomic<uint64_t> g_layoutPageMs{0};  // a layout picture shown as the keyboard and mouse card

std::unordered_map<const void*, int> g_sprites;  // game thread

// A prompt's picture as a GX texture, kept for good once made: GX reads the data when the frame is drawn, later.
struct Texture {
  std::vector<uint8_t> data;  // GX_TF_RGBA8 tiles, all mip levels
  GXTexObj obj{};
  int boot = bootCount();  // the program it was made for: its id means nothing to another (boot_count.hpp)
};

// Hands a prompt's picture to GX, if it was made for this program. One made before an in-place restart would carry
// a texture id that now names one of the new program's textures: it is refused, and the log says so once, so a
// mistake shows as a log line and the game's own picture, not a wrong one.
bool bindTexture(Texture* texture) {
  if (texture->boot != bootCount()) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      std::fprintf(stderr, "prompts: a picture made before restart %d was handed to GX in restart %d; not used\n",
                   texture->boot, bootCount());
    }
    return false;
  }
  GXLoadTexObj(&texture->obj, GX_TEXMAP0);
  return true;
}
std::vector<std::unique_ptr<Texture>> g_madeTextures;
std::array<Texture*, kKinds> g_textures{};
unsigned g_texturesVersion = 0;

std::unordered_map<std::string, std::string> g_texts;  // text -> what shows instead ("" for no change)
unsigned g_textsVersion = 0;
std::unordered_map<std::string, std::string> g_runs;  // a queued run's bytes -> the run to draw instead
float g_align = 0.0f;  // game thread: pcPromptSetAlign

// Whether the controller prompts are the port's drawings of the controller's buttons (an Xbox, PlayStation or
// Nintendo pad in use), not the game's GameCube pictures.
bool padPrompts() { return !keyboardPrompts() && padFamily() != PadFamily::GameCube; }

// What the prompts show depends on the bindings and the device (and the controller's kind).
unsigned version() {
  return ((bindingsVersion() * 3u + static_cast<unsigned>(keyboardLayout())) * 2u + (keyboardPrompts() ? 1u : 0u)) *
             4099u +
         padDevicesVersion() * 2u + (padModern() ? 1u : 0u);
}

// Inputs that stand for a controller button in the pictures' callbacks (pages::InputPicture): past every key, mouse
// button and wheel.
constexpr int kPadInput = kInputWheelDown + 1000;

// A key's label on a keycap: short, in capitals as the menus' legends are.
std::string capLabel(int input) {
  switch (input) {
  case SDL_SCANCODE_RETURN:
  case SDL_SCANCODE_KP_ENTER:
    return "ENTER";
  case SDL_SCANCODE_ESCAPE:
    return "ESC";
  case SDL_SCANCODE_BACKSPACE:
    return "BKSP";
  case SDL_SCANCODE_SPACE:
    return "SPACE";
  case SDL_SCANCODE_TAB:
    return "TAB";
  case SDL_SCANCODE_LCTRL:
  case SDL_SCANCODE_RCTRL:
    return "CTRL";
  case SDL_SCANCODE_LSHIFT:
  case SDL_SCANCODE_RSHIFT:
    return "SHIFT";
  case SDL_SCANCODE_LALT:
  case SDL_SCANCODE_RALT:
    return "ALT";
  case SDL_SCANCODE_CAPSLOCK:
    return "CAPS";
  case SDL_SCANCODE_DELETE:
    return "DEL";
  case SDL_SCANCODE_INSERT:
    return "INS";
  case SDL_SCANCODE_PAGEUP:
    return "PGUP";
  case SDL_SCANCODE_PAGEDOWN:
    return "PGDN";
  default:
    break;
  }
  std::string name = inputName(input);
  if (name.rfind("Keypad ", 0) == 0) {
    name = "NUM" + name.substr(7);
  }
  for (char& c : name) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return name;
}

int arrowOf(int input) {
  switch (input) {
  case SDL_SCANCODE_UP:
    return keycaps::kUp;
  case SDL_SCANCODE_RIGHT:
    return keycaps::kRight;
  case SDL_SCANCODE_DOWN:
    return keycaps::kDown;
  case SDL_SCANCODE_LEFT:
    return keycaps::kLeft;
  default:
    return keycaps::kNoArrow;
  }
}

// The first input bound to a menu action, or kNoInput.
int firstInput(const char* action, bool play) {
  const int index = findBinding(action, play);
  if (index < 0) {
    return kNoInput;
  }
  const std::vector<int> inputs = boundInputs(index);
  return inputs.empty() ? kNoInput : inputs.front();
}

keycaps::Face faceFor(int input, bool lit) {
  keycaps::Face face;
  face.lit = lit;
  face.arrow = arrowOf(input);
  if (face.arrow == keycaps::kNoArrow) {
    face.label = input == kNoInput ? "-" : capLabel(input);
  }
  return face;
}

// A key's or the mouse's picture at a size.
keycaps::Image inputPicture(int input, int width, int height) {
  if (input >= kPadInput) {
    return padglyphs::draw(padFamily(), static_cast<padglyphs::Glyph>(input - kPadInput), width, height);
  }
  if (input >= kInputMouse1 && input < kInputWheelUp) {
    return keycaps::drawMouse(input - kInputMouse1 + 1, width, height);
  }
  if (input == kInputWheelUp || input == kInputWheelDown) {
    return keycaps::drawMouse(input == kInputWheelUp ? 6 : 7, width, height);
  }
  return keycaps::drawKey(faceFor(input, false), width, height);
}

// Keys with long names get wider caps where there is room.
bool wideCap(int input) {
  return input != kNoInput && input < kInputMouse1 && arrowOf(input) == keycaps::kNoArrow && capLabel(input).size() > 3;
}

// The controller's picture for a prompt sprite: its button in the GameCube button's place (Aurora's: A south, B east,
// X west, Y north, L and R the triggers), the D-pad for the control pad.
keycaps::Image padPictureFor(int kind, int width) {
  using namespace padglyphs;
  switch (kind) {
  case kA:
    return draw(padFamily(), kSouth, width, 128);
  case kB:
    return draw(padFamily(), kEast, width, 128);
  case kX:
    return draw(padFamily(), kWest, width, 128);
  case kY:
    return draw(padFamily(), kNorth, width, 128);
  case kL:
    return draw(padFamily(), kLeftTrigger, width, 128);
  case kR:
    return draw(padFamily(), kRightTrigger, width, 128);
  default:
    break;
  }
  const int lit = kind == kPadUp ? keycaps::kUp : kind == kPadRight ? keycaps::kRight : kind == kPadDown ? keycaps::kDown
                  : kind == kPadLeft ? keycaps::kLeft : keycaps::kNoArrow;
  return draw(padFamily(), kDPad, width, 128, lit);
}

// The keyboard or mouse picture for a prompt sprite (or the controller's, while one is in use).
keycaps::Image pictureFor(int kind) {
  const int width = kind == kL || kind == kR ? 176 : 128;
  if (kind != kPadHighlight && padPrompts()) {
    return padPictureFor(kind, width);
  }
  if (kind == kPadHighlight) {
    keycaps::Image none;  // the cluster has no arm to light: nothing
    none.width = none.height = 8;
    none.rgba.assign(8 * 8 * 4, 0);
    return none;
  }
  if (kind >= kPad && kind <= kPadLeft) {
    static const char* const kDirections[4] = {"up", "left", "down", "right"};
    const int lit = kind == kPadUp ? 0 : kind == kPadLeft ? 1 : kind == kPadDown ? 2 : kind == kPadRight ? 3 : -1;
    keycaps::Face faces[4];
    for (int i = 0; i < 4; ++i) {
      faces[i] = faceFor(firstInput(kDirections[i], false), i == lit);
    }
    return keycaps::drawCluster(faces, width, 128);
  }
  return inputPicture(firstInput(menuAction(kind), false), width, 128);
}

// GX_TF_RGBA8: 4x4 tiles of 64 bytes, the 16 AR pairs then the 16 GB pairs.
void appendTiles(const keycaps::Image& image, std::vector<uint8_t>& out) {
  for (int ty = 0; ty < image.height; ty += 4) {
    for (int tx = 0; tx < image.width; tx += 4) {
      uint8_t ar[32], gb[32];
      for (int i = 0; i < 16; ++i) {
        const int x = std::min(tx + i % 4, image.width - 1);
        const int y = std::min(ty + i / 4, image.height - 1);
        const uint8_t* p = &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
        ar[i * 2] = p[3];
        ar[i * 2 + 1] = p[0];
        gb[i * 2] = p[1];
        gb[i * 2 + 1] = p[2];
      }
      out.insert(out.end(), ar, ar + 32);
      out.insert(out.end(), gb, gb + 32);
    }
  }
}

// Half the size, averaged with alpha weighting.
keycaps::Image halve(const keycaps::Image& in) {
  keycaps::Image out;
  out.width = in.width / 2;
  out.height = in.height / 2;
  out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      float sum[4]{};
      for (int k = 0; k < 4; ++k) {
        const uint8_t* p = &in.rgba[(static_cast<size_t>(y * 2 + k / 2) * in.width + x * 2 + k % 2) * 4];
        const float a = p[3] / 255.0f;
        for (int c = 0; c < 3; ++c) {
          sum[c] += p[c] * a;
        }
        sum[3] += a;
      }
      uint8_t* o = &out.rgba[(static_cast<size_t>(y) * out.width + x) * 4];
      for (int c = 0; c < 3; ++c) {
        o[c] = static_cast<uint8_t>(sum[3] > 0 ? std::min(255.0f, sum[c] / sum[3] + 0.5f) : 0);
      }
      o[3] = static_cast<uint8_t>(std::min(255.0f, sum[3] / 4 * 255 + 0.5f));
    }
  }
  return out;
}

std::unique_ptr<Texture> textureOf(keycaps::Image image) {
  auto texture = std::make_unique<Texture>();
  // Square power-of-two pictures get mipmaps, so they stay smooth drawn small; the others are drawn near their size.
  const bool mips = image.width == image.height && image.width >= 32 && (image.width & (image.width - 1)) == 0;
  const int width = image.width;
  const int height = image.height;
  int levels = 1;
  appendTiles(image, texture->data);
  while (mips && image.width > 16) {
    image = halve(image);
    appendTiles(image, texture->data);
    ++levels;
  }
  GXInitTexObj(&texture->obj, texture->data.data(), static_cast<u16>(width), static_cast<u16>(height), GX_TF_RGBA8,
               GX_CLAMP, GX_CLAMP, mips ? GX_TRUE : GX_FALSE);
  GXInitTexObjLOD(&texture->obj, mips ? GX_LIN_MIP_LIN : GX_LINEAR, GX_LINEAR, 0.0f, static_cast<float>(levels - 1),
                  0.0f, GX_FALSE, GX_FALSE, GX_ANISO_1);
  return texture;
}

Texture* makeTexture(int kind) {
  g_madeTextures.push_back(textureOf(pictureFor(kind)));
  return g_madeTextures.back().get();
}

// --- Whole pictures with prompts painted in (page_prompts.hpp). ---

struct ShapeFile {
  const uint8_t* data = nullptr;
  size_t size = 0;
};
std::unordered_map<const void*, ShapeFile> g_files;  // game thread: the journal pages' and layouts' files

struct PageTexture {
  unsigned version = 0;
  std::unique_ptr<Texture> texture;  // null: the picture couldn't be made, so the game's shows
};
std::unordered_map<const void*, PageTexture> g_pages;
// Pictures no longer used, kept a while: GX reads a texture when the frame is drawn, after the sprite may be gone.
std::vector<std::pair<uint64_t, std::unique_ptr<Texture>>> g_retired;

void retire(std::unique_ptr<Texture> texture) {
  const uint64_t now = SDL_GetTicks();
  std::erase_if(g_retired, [now](const auto& entry) { return now - entry.first > 3000; });
  if (texture) {
    g_retired.emplace_back(now, std::move(texture));
  }
}

// The keyboard and mouse card's rows: the jobs the layout pictures name, with the keys bound to them.
std::vector<pages::CardRow> cardRows() {
  const auto key = [](const char* action) {
    const int input = firstInput(action, true);
    const bool wide = wideCap(input);
    return inputPicture(input, wide ? pages::kCardKeyWidth : pages::kCardKeyHeight, pages::kCardKeyHeight);
  };
  std::vector<pages::CardRow> rows;
  keycaps::Face move[4];
  const char* const kMove[4] = {"forward", "strafe_left", "back", "strafe_right"};
  for (int i = 0; i < 4; ++i) {
    move[i] = faceFor(firstInput(kMove[i], true), false);
  }
  rows.push_back({keycaps::drawCluster(move, pages::kCardKeyHeight * 3 / 2, pages::kCardKeyHeight), "MOVE/STRAFE"});
  rows.push_back({keycaps::drawMouse(0, pages::kCardKeyHeight, pages::kCardKeyHeight), "LOOK/TURN"});
  static const struct {
    const char* action;
    const char* label;
  } kRows[] = {
      {"fire", "FIRE"},           {"aim", "AIM"},
      {"jump", "JUMP"},           {"crouch", "CROUCH"},
      {"use", "ACTION"},          {"reload", "RELOAD"},
      {"melee", "MELEE ATTACK"},
      {"next_weapon", "NEXT WEAPON"}, {"previous_weapon", "PREV. WEAPON"},
      {"zoom_in", "SNIPER ZOOM (Aim mode)"}, {"center_view", "CENTER VIEW"},
      {"hint", "CALL HQ"},        {"pause", "PAUSE"},
  };
  for (const auto& row : kRows) {
    if (std::string_view{row.action} == "zoom_in" && firstInput("zoom_in", true) == kInputWheelUp &&
        firstInput("zoom_out", true) == kInputWheelDown) {
      rows.push_back({keycaps::drawMouse(3, pages::kCardKeyHeight, pages::kCardKeyHeight), row.label});
      continue;
    }
    rows.push_back({key(row.action), row.label});
  }
  return rows;
}

// The keyboard layout card's title and the line under it (the lean setting, and where to change it).
std::string cardHeading() {
  const int layout = keyboardLayout();
  return layout == PC_LAYOUT_NO_LEAN ? "KEYBOARD: NO LEAN" : "KEYBOARD: CLASSIC";
}

std::string cardFooter() {
  const int layout = keyboardLayout();
  const char* lean =
      layout == PC_LAYOUT_NO_LEAN ? "Aiming, you walk; no lean." : "Aim and strafe to lean round corners.";
  return std::string{lean} + " Lean and keys: Settings (F1), Controls.";
}

// --- The controller's card: a GameCube layout's jobs on the controller in use. ---

// The game's five layouts (Config_1 to Config_5: MOH Sharpshooter, Classic MOH, Easy Melee, Easy Reload, Classic
// MOH Plus), as ConfigGC.cpp's CopyDefaultConfig sets them and SetupButtonsForGame adds the control pad's left
// (CENTER VIEW) and right (CALL HQ); sniper zoom is the pad's up and down while aiming. The jobs are named as the
// layout pictures name them.
struct PadRow {
  int glyph;  // padglyphs::Glyph
  int lit;    // the D-pad's arm, or keycaps::kNoArrow
  const char* label;
};
std::vector<PadRow> padLayout(int layout) {
  using namespace padglyphs;
  constexpr int no = keycaps::kNoArrow;
  const bool classic = layout == 2;
  std::vector<PadRow> rows;
  rows.push_back({kLeftStick, no, classic || layout == 5 ? "MOVE/TURN" : "MOVE/STRAFE"});
  rows.push_back({kRightStick, no, classic ? "LOOK" : layout == 5 ? "LOOK/STRAFE" : "LOOK/TURN"});
  if (classic) {
    rows.push_back({kSouth, no, "FIRE"});
    rows.push_back({kRightShoulder, no, "AIM/LOOK"});
    rows.push_back({kLeftTrigger, no, "STRAFE LEFT"});
    rows.push_back({kRightTrigger, no, "STRAFE RIGHT"});
    rows.push_back({kNorth, no, "JUMP"});
    rows.push_back({kWest, no, "MELEE ATTACK"});
    rows.push_back({kEast, no, "RELOAD/ACTION"});
    rows.push_back({kDPad, keycaps::kUp, "NEXT WEAPON (Aim: zoom)"});
    rows.push_back({kDPad, keycaps::kDown, "CROUCH (Aim: zoom)"});
  } else {
    rows.push_back({kRightTrigger, no, "FIRE"});
    rows.push_back({kLeftTrigger, no, "AIM"});
    rows.push_back({kNorth, no, "JUMP"});
    rows.push_back({kWest, no, "CROUCH"});
    rows.push_back({kSouth, no, layout == 3 ? "MELEE ATTACK" : layout == 4 ? "RELOAD" : "ACTION"});
    rows.push_back({kEast, no, layout == 3 || layout == 4 ? "ACTION" : "MELEE ATTACK"});
    rows.push_back({kRightShoulder, no, layout == 4 ? "MELEE ATTACK" : "RELOAD"});
    rows.push_back({kDPad, keycaps::kDown, "NEXT WEAPON (Aim: zoom)"});
    rows.push_back({kDPad, keycaps::kUp, "PREV. WEAPON (Aim: zoom)"});
  }
  rows.push_back({kDPad, keycaps::kLeft, "CENTER VIEW"});
  rows.push_back({kDPad, keycaps::kRight, "CALL HQ"});
  rows.push_back({kStart, no, "PAUSE"});
  rows.push_back({kBack, no, "SETTINGS"});
  return rows;
}

std::vector<pages::CardRow> padCardRows(int layout) {
  std::vector<pages::CardRow> rows;
  for (const PadRow& row : padLayout(layout)) {
    const auto glyph = static_cast<padglyphs::Glyph>(row.glyph);
    const int width = padglyphs::wide(glyph) ? pages::kCardKeyHeight * 3 / 2 : pages::kCardKeyHeight;
    rows.push_back({padglyphs::draw(padFamily(), glyph, width, pages::kCardKeyHeight, row.lit), row.label});
  }
  return rows;
}

std::string padCardHeading() {
  switch (padFamily()) {
  case PadFamily::PlayStation:
    return "PLAYSTATION CONTROLLER";
  case PadFamily::Nintendo:
    return "NINTENDO CONTROLLER";
  default:
    return "XBOX CONTROLLER";
  }
}

std::string padCardFooter() {
  if (padModern()) {
    return "Choosing a layout here replaces the Modern one. Settings (F1), Controls, brings it back.";
  }
  const std::string back =
      padFamily() == PadFamily::Nintendo ? std::string("The - button") : padglyphs::name(padFamily(), padglyphs::kBack);
  return "The game's layout on your controller. " + back + " opens the settings.";
}

// The layout number in a picture's name: Config_3 -> 3 (1 if there's none).
int layoutNumber(std::string_view base) {
  return base.size() == 8 && base[7] >= '1' && base[7] <= '5' ? base[7] - '0' : 1;
}

// A journal page or layout picture, as the prompts are now; false if it can't be made.
bool drawPage(bool journal, int layout, const keycaps::Image& page, keycaps::Image* out) {
  const bool pad = padPrompts();
  if (journal) {
    return pad ? pages::journalPage(page, kPadInput + padglyphs::kSouth,
                                    kPadInput + padglyphs::kEast, inputPicture,
                                    wideCap, out)
               : pages::journalPage(page, firstInput("accept", false), firstInput("back", false), inputPicture,
                                    wideCap, out);
  }
  return pad ? pages::layoutPage(page, padCardRows(layout), padCardHeading(), padCardFooter(), out)
             : pages::layoutPage(page, cardRows(), cardHeading(), cardFooter(), out);
}

std::unordered_map<const void*, int> g_layoutNumbers;  // game thread: the layout pictures' numbers

// The picture for a journal page or layout, as the prompts are now; null if it can't be made.
std::unique_ptr<Texture> makePage(int kind, int layout, const ShapeFile& file) {
  keycaps::Image page;
  if (file.data == nullptr || !pages::decodeShape(file.data, file.size, &page)) {
    return nullptr;
  }
  keycaps::Image out;
  return drawPage(kind == kJournal, layout, page, &out) ? textureOf(std::move(out)) : nullptr;
}

// "data\MOHFL_exports\X_button.gsh" -> "X_button".
std::string_view baseName(const char* path) {
  std::string_view name{path};
  const size_t slash = name.find_last_of("\\/");
  if (slash != std::string_view::npos) {
    name.remove_prefix(slash + 1);
  }
  const size_t dot = name.rfind('.');
  if (dot != std::string_view::npos) {
    name = name.substr(0, dot);
  }
  return name;
}

void replaceAll(std::string& text, std::string_view from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
}

// The hints' "Press ACTION" and the like with the names `label` gives for the player's actions, and the zoom hint with
// `zoom` for the control pad.
std::string namePlayActions(std::string out, const std::function<std::string(const char*)>& label,
                            const std::function<std::string()>& zoom);

// The text with GameCube buttons named as the keys bound to the same actions.
std::string substitute(const std::string& text) {
  if (text.find("Press") == std::string::npos && text.find("press") == std::string::npos &&
      text.find("Button") == std::string::npos && text.find("Control Pad") == std::string::npos) {
    return {};
  }
  const auto label = [](const char* action, bool play) {
    const int input = firstInput(action, play);
    return input == kNoInput ? std::string("(no key)") : inputLabel(input);
  };
  std::string out = namePlayActions(
      text, [&](const char* action) { return label(action, true); },
      [&] {
        const int in = firstInput("zoom_in", true), outKey = firstInput("zoom_out", true);
        return in == kInputWheelUp && outKey == kInputWheelDown
                   ? std::string("the Mouse Wheel")
                   : label("zoom_in", true) + " and " + label("zoom_out", true);
      });
  // The memory card messages: the menus' A and B.
  const std::string accept = label("accept", false);
  const std::string back = label("back", false);
  replaceAll(out, "the A Button", accept);
  replaceAll(out, "the B Button", back);
  if (out.rfind("A Button ", 0) == 0) {
    out.replace(0, 9, accept + " ");
  } else if (out.rfind("B Button ", 0) == 0) {
    out.replace(0, 9, back + " ");
  } else if (out.rfind("Button ", 0) == 0) {
    out.erase(0, 7);  // the line before ended "press the A" (below)
  }
  for (const auto& [ending, key] : {std::pair{std::string_view{"press the A"}, accept}, {"press the B", back}}) {
    if (out.size() >= ending.size() && out.compare(out.size() - ending.size(), ending.size(), ending) == 0) {
      out.replace(out.size() - ending.size(), ending.size(), "press " + key);
    }
  }
  // "... or press the" with "A Button to continue" on the next line (the memory card messages): the key's name
  // follows, so not "press the Enter".
  for (const std::string_view ending : {"press the", "Press the"}) {
    if (out.size() > ending.size() && out.compare(out.size() - ending.size(), ending.size(), ending) == 0 &&
        out[out.size() - ending.size() - 1] == ' ') {
      out.erase(out.size() - 4);
    }
  }
  return out == text ? std::string() : out;
}

std::string namePlayActions(std::string out, const std::function<std::string(const char*)>& label,
                            const std::function<std::string()>& zoom) {
  // In-game hints name the controller layouts' actions (the shell's text 725-737) and START.
  static const struct {
    const char* word;
    const char* action;
  } kWords[] = {
      {"NEXT WEAPON", "next_weapon"}, {"PREV. WEAPON", "previous_weapon"}, {"CENTER VIEW", "center_view"},
      {"ACTION", "use"},   {"START", "pause"},   {"CROUCH", "crouch"}, {"JUMP", "jump"},
      {"FIRE", "fire"},    {"RELOAD", "reload"}, {"MELEE", "melee"},
  };
  for (const auto& word : kWords) {
    const std::string from = std::string("Press ") + word.word;
    for (size_t at = out.find(from); at != std::string::npos; at = out.find(from, at + 1)) {
      const size_t end = at + from.size();
      if (end == out.size() || out[end] == ' ' || out[end] == '.' || out[end] == ',') {
        out.replace(at, from.size(), "Press " + label(word.action));
      }
    }
  }
  replaceAll(out, "Press +Control Pad Right", "Press " + label("hint"));
  // Looking through a sniper scope: "Use +Control Pad to Zoom" (up and down on the pad).
  if (out.find("Use +Control Pad to Zoom") != std::string::npos) {
    replaceAll(out, "Use +Control Pad to Zoom", "Use " + zoom() + " to Zoom");
  }
  return out;
}

// The text with the GameCube's buttons named as the controller's (Aurora puts them by position: the GameCube's A is
// the bottom face button, which a Nintendo pad calls B). The jobs' names (ACTION, FIRE) stay.
std::string padSubstitute(const std::string& text) {
  if (text.find("Button") == std::string::npos && text.find("Control Pad") == std::string::npos &&
      text.find("START") == std::string::npos && text.find("press the") == std::string::npos &&
      !(padModern() && text.find("Press") != std::string::npos)) {
    return {};
  }
  using namespace padglyphs;
  const PadFamily family = padFamily();
  std::string out = text;
  if (padModern()) {  // the jobs are the buttons bound to them
    const auto label = [](const char* action) {
      const std::vector<int> inputs = boundPadInputs(findBinding(action, true));
      return inputs.empty() ? std::string("(no button)") : padInputLabel(inputs.front());
    };
    out = namePlayActions(out, label, [&] { return label("zoom_in") + " and " + label("zoom_out"); });
  }
  const Glyph accept = kSouth, back = kEast;
  // Through markers, so Nintendo's A and B can trade places.
  replaceAll(out, "A Button", "\x01");
  replaceAll(out, "B Button", "\x02");
  replaceAll(out, "\x01", name(family, accept) + " Button");
  replaceAll(out, "\x02", name(family, back) + " Button");
  replaceAll(out, "+Control Pad", "D-pad");
  replaceAll(out, "Control Pad", "D-pad");
  std::string start = name(family, kStart);
  for (char& c : start) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  replaceAll(out, "Press START", "Press " + start);
  // "... press the A" with "Button to continue" on the next line (the memory card messages).
  for (const auto& [ending, glyph] : {std::pair{std::string_view{"press the A"}, accept}, {"press the B", back}}) {
    if (out.size() >= ending.size() && out.compare(out.size() - ending.size(), ending.size(), ending) == 0) {
      out.replace(out.size() - ending.size(), ending.size(), "press the " + name(family, glyph));
    }
  }
  return out == text ? std::string() : out;
}

void refresh() {
  const unsigned now = version();
  if (g_textsVersion != now) {
    g_texts.clear();
    g_runs.clear();
    g_textsVersion = now;
  }
}

}  // namespace

bool parsePromptStyle(const std::string& text, PromptStyle* style) {
  if (text == "auto" || text == "automatic") {
    *style = PromptStyle::Automatic;
  } else if (text == "keyboard") {
    *style = PromptStyle::Keyboard;
  } else if (text == "gamecube" || text == "controller") {
    *style = PromptStyle::GameCube;
  } else {
    return false;
  }
  return true;
}

const char* promptStyleName(PromptStyle style) {
  switch (style) {
  case PromptStyle::Keyboard:
    return "keyboard";
  case PromptStyle::GameCube:
    return "gamecube";
  default:
    return "auto";
  }
}

void initPrompts(PromptStyle style) { g_style = style; }

// After an in-place restart every GX texture object the prompts made is stale: aurora_reboot_gx starts the texture
// object ids again and clears Aurora's texture caches, so an old object's id now names one of the new program's
// textures (a prompt then shows bark, or a key covers a menu picture). Every picture is dropped and made again, with
// new ids, the next time a sprite asks; the sprites, their files and the texts are the old program's too.
void rebootPrompts() {
  g_sprites.clear();
  g_files.clear();
  g_layoutNumbers.clear();
  g_pages.clear();
  g_retired.clear();
  g_textures.fill(nullptr);
  g_madeTextures.clear();
  g_texturesVersion = ~0u;  // the next lookup starts again, whatever version() says
  g_texts.clear();
  g_runs.clear();
  g_align = 0.0f;
  g_controllerScreenMs = 0;
  g_layoutPageMs = 0;
}

void setPromptStyle(PromptStyle style) { g_style = style; }

void setPromptHints(bool on) { g_hints = on; }

PromptStyle promptStyle() { return g_style.load(); }

bool keyboardPrompts() {
  switch (g_style.load()) {
  case PromptStyle::Keyboard:
    return true;
  case PromptStyle::GameCube:
    return false;
  default:
    return !padInUse();
  }
}

bool controllerScreenShown() {
  const uint64_t at = g_controllerScreenMs.load();
  const uint64_t card = g_layoutPageMs.load();
  const uint64_t now = SDL_GetTicks();
  // A layout shown as the keyboard and mouse card says where the keys are itself.
  return at != 0 && now - at < 300 && !(card != 0 && now - card < 300);
}

void writePromptPictures(const std::string& dir) {
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  if (error) {
    std::fprintf(stderr, "can't make %s: %s\n", dir.c_str(), error.message().c_str());
    return;
  }
  static const char* const kNames[kKinds] = {"a",     "b",      "x",    "y",         "pad", "pad_up",
                                             "pad_right", "pad_down", "pad_left", "pad_lit_arm", "l", "r"};
  for (int kind = 0; kind < kKinds; ++kind) {
    const std::vector<uint8_t> png = keycaps::encodePng(pictureFor(kind));
    std::ofstream file(std::filesystem::path(dir) / (std::string("prompt_") + kNames[kind] + ".png"),
                       std::ios::binary);
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  }
}

std::string promptTextFor(const std::string& text) {
  return keyboardPrompts() ? substitute(text) : padPrompts() ? padSubstitute(text) : std::string();
}

bool writePagePicture(const std::string& shapeFile, const std::string& png) {
  std::ifstream in(shapeFile, std::ios::binary);
  const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::string base{baseName(shapeFile.c_str())};
  const bool journal = !base.empty() && (base[0] == 'J' || base[0] == 'j');
  keycaps::Image page, out;
  if (!pages::decodeShape(data.data(), data.size(), &page)) {
    return false;
  }
  if (!drawPage(journal, layoutNumber(base), page, &out)) {
    return false;
  }
  const std::vector<uint8_t> bytes = keycaps::encodePng(out);
  std::ofstream file(png, std::ios::binary);
  file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(file);
}

}  // namespace pc

using namespace pc;

extern "C" void pcPromptSprite(const void* sprite, const char* name) {
  if (sprite == nullptr || name == nullptr) {
    return;
  }
  const std::string_view base = baseName(name);
  for (const SpriteName& entry : kSpriteNames) {
    if (base == entry.name) {
      g_sprites[sprite] = entry.kind;
      return;
    }
  }
  // The journal's pages: J1_1_pg1 to J5_4_pg3.
  if (base.size() == 8 && base[0] == 'J' && std::isdigit(static_cast<unsigned char>(base[1])) && base[2] == '_' &&
      std::isdigit(static_cast<unsigned char>(base[3])) && base.substr(4, 3) == "_pg" &&
      std::isdigit(static_cast<unsigned char>(base[7]))) {
    g_sprites[sprite] = kJournal;
    return;
  }
  // The controller layouts with their buttons' jobs in the picture: Config_1 to Config_5 (Config_6 is the custom
  // layouts', whose jobs the screen writes over it).
  if (base.size() == 8 && base.rfind("Config_", 0) == 0 && base[7] >= '1' && base[7] <= '5') {
    g_sprites[sprite] = kLayoutPage;
    g_layoutNumbers[sprite] = layoutNumber(base);
    return;
  }
  // The controller layout pictures: Config_6 (and its headers), Contr_1 to Contr_6d.
  if ((base.rfind("Config_", 0) == 0 && base.size() > 7 && std::isdigit(static_cast<unsigned char>(base[7]))) ||
      (base.rfind("Contr_", 0) == 0 && base.size() > 6 && std::isdigit(static_cast<unsigned char>(base[6])))) {
    g_sprites[sprite] = kControllerScreen;
    return;
  }
  g_sprites.erase(sprite);  // a new sprite where a prompt was
}

extern "C" void pcPromptSpriteFile(const void* sprite, const void* file, int size) {
  const auto found = g_sprites.find(sprite);
  if (found == g_sprites.end() || (found->second != kJournal && found->second != kLayoutPage)) {
    return;
  }
  g_files[sprite] = {static_cast<const uint8_t*>(file), static_cast<size_t>(std::max(size, 0))};
}

extern "C" void pcPromptSpriteGone(const void* sprite) {
  g_sprites.erase(sprite);
  g_files.erase(sprite);
  g_layoutNumbers.erase(sprite);
  const auto page = g_pages.find(sprite);
  if (page != g_pages.end()) {
    retire(std::move(page->second.texture));
    g_pages.erase(page);
  }
}

extern "C" void pcPromptSpriteLoad(const void* sprite) {
  if (g_sprites.empty()) {
    return;
  }
  const auto found = g_sprites.find(sprite);
  if (found == g_sprites.end()) {
    return;
  }
  if (found->second == kControllerScreen) {
    g_controllerScreenMs = std::max<uint64_t>(1, SDL_GetTicks());
    return;
  }
  if (!keyboardPrompts() && !padPrompts()) {
    return;
  }
  const unsigned now = version();
  if (found->second == kJournal || found->second == kLayoutPage) {
    PageTexture& page = g_pages[sprite];
    if (page.version != now) {
      retire(std::move(page.texture));
      const auto file = g_files.find(sprite);
      const auto number = g_layoutNumbers.find(sprite);
      page.texture = file == g_files.end() ? nullptr
                                           : makePage(found->second, number == g_layoutNumbers.end() ? 1 : number->second,
                                                      file->second);
      page.version = now;
    }
    if (page.texture) {
      if (found->second == kLayoutPage) {
        g_layoutPageMs = std::max<uint64_t>(1, SDL_GetTicks());
      }
      bindTexture(page.texture.get());
    }
    return;
  }
  if (g_texturesVersion != now) {
    g_textures.fill(nullptr);
    g_texturesVersion = now;
  }
  Texture*& texture = g_textures[found->second];
  if (texture == nullptr) {
    texture = makeTexture(found->second);
  }
  bindTexture(texture);
}

extern "C" int pcPromptHidden(const char* text) {
  if (g_hints.load() || text == nullptr) {
    return 0;
  }
  const std::string marked = namePlayActions(text, [](const char*) { return std::string("\x01"); },
                                             [] { return std::string("\x01"); });
  return marked != text ? 1 : 0;
}

extern "C" void pcPromptSetAlign(float align) { g_align = align; }

extern "C" float pcPromptAlign(void) { return g_align; }

extern "C" const char* pcPromptText(const char* text) {
  const bool pad = text != nullptr && padPrompts();
  if (text == nullptr || (!keyboardPrompts() && !pad)) {
    return nullptr;
  }
  refresh();
  auto found = g_texts.find(text);
  if (found == g_texts.end()) {
    if (g_texts.size() > 1024) {
      g_texts.clear();
    }
    found = g_texts.emplace(text, pad ? padSubstitute(text) : substitute(text)).first;
  }
  return found->second.empty() ? nullptr : found->second.c_str();
}

extern "C" void pcPromptRun(const void* run, unsigned size, const void* alt, unsigned altSize) {
  if (g_runs.size() > 512) {
    g_runs.clear();  // runs no longer drawn; those still drawn come back next frame
  }
  g_runs[std::string(static_cast<const char*>(run), size)] = std::string(static_cast<const char*>(alt), altSize);
}

extern "C" const void* pcPromptRunFor(const void* run, unsigned size) {
  if (g_runs.empty() || (!keyboardPrompts() && !padPrompts())) {
    return nullptr;
  }
  const auto found = g_runs.find(std::string(static_cast<const char*>(run), size));
  return found == g_runs.end() ? nullptr : found->second.data();
}
