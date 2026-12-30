#pragma once
// Reusable widgets so every app looks the same (TonyOS Velocity design, see ui/theme.h).

#include "lvgl.h"

#include <functional>
#include <string>

namespace ui {

constexpr int STATUS_H = 32;
constexpr int HEADER_H = 56;

// Attach a C++ lambda to an LVGL event (freed with the object)
void on_event(lv_obj_t* obj, lv_event_code_t code, std::function<void(lv_event_t*)> fn);
void on_click(lv_obj_t* obj, std::function<void()> fn);
// Two taps within 350 ms right on `obj` (not on a button inside it)
void on_double_tap(lv_obj_t* obj, std::function<void()> fn);

// Basic building blocks
lv_obj_t* box(lv_obj_t* parent);  // style-less container
lv_obj_t* label(lv_obj_t* parent, const char* text, lv_color_t color, const lv_font_t* font);
// Circular tonal tile with an icon in the middle
lv_obj_t* icon_tile(lv_obj_t* parent, const char* icon, int size, lv_color_t bg, lv_color_t fg,
                    const lv_font_t* font);
// Frosted glass: a see-through tint with a light edge (theme glass colors)
void glass(lv_obj_t* obj, int radius);
std::string upper(std::string text);  // ASCII capitals, for spaced labels

// Animate a style property with ease-out; opacity and translate are cheap to redraw
void anim_translate_y(lv_obj_t* obj, int32_t from, int32_t to, uint32_t ms,
                      lv_anim_completed_cb_t done = nullptr);
void anim_translate_x(lv_obj_t* obj, int32_t from, int32_t to, uint32_t ms,
                      lv_anim_completed_cb_t done = nullptr);
void anim_fade(lv_obj_t* obj, lv_opa_t from, lv_opa_t to, uint32_t ms, uint32_t delay = 0);

// Gradient wallpaper with soft accent shapes (home + lock screen)
void wallpaper(lv_obj_t* scr);
void release_wallpaper();  // free the baked gradients (low memory, not on screen)
// The notification shade's background: a dithered three-color gradient picture
const lv_image_dsc_t* shade_background(lv_color_t top, lv_color_t mid, lv_color_t bottom);
// The notification shade's and PIN screen's background: a deep tint of the
// wallpaper in dark mode, a light one in light mode. `flat` gets its middle color.
const lv_image_dsc_t* overlay_background(lv_color_t* flat = nullptr);

// Rounded group of rows with an optional caption above it
lv_obj_t* card(lv_obj_t* parent, const char* title = nullptr);
// For a pressable row in a card: its card clips to the rounded corners only
// while the row is pressed (clipping redraws the whole card through an extra
// layer, which made scrolling long settings lists stutter)
void clip_card_while_pressed(lv_obj_t* row);

// Rows inside a card. `color` != 0 draws the icon on a small colored square (settings style).
lv_obj_t* row(lv_obj_t* card, const char* icon, const char* title, const char* summary = nullptr,
              uint32_t color = 0);
lv_obj_t* row_nav(lv_obj_t* card, const char* icon, const char* title, std::function<void()> fn,
                  const char* summary = nullptr, uint32_t color = 0);
// Returns the value label
lv_obj_t* row_value(lv_obj_t* card, const char* icon, const char* title, const char* value);
lv_obj_t* row_switch(lv_obj_t* card, const char* icon, const char* title, bool on,
                     std::function<void(bool)> fn, const char* summary = nullptr);
lv_obj_t* row_dropdown(lv_obj_t* card, const char* icon, const char* title, const char* options,
                       int selected, std::function<void(int)> fn);
lv_obj_t* slider(lv_obj_t* card, int min, int max, int value, std::function<void(int)> fn);

// Material 3 styled widgets on any parent
void style_switch(lv_obj_t* sw);
// Thick pill slider with an icon inside (quick settings brightness)
lv_obj_t* pill_slider(lv_obj_t* parent, const char* icon, int min, int max, int value,
                      std::function<void(int)> fn);

lv_obj_t* button(lv_obj_t* parent, const char* text, lv_color_t color, std::function<void()> fn);
// Button hierarchy: one filled `button` per screen for the main action,
// `tonal_button` for secondary actions, `danger` for destructive ones (red tint)
lv_obj_t* tonal_button(lv_obj_t* parent, const char* text, std::function<void()> fn, bool danger = false);
lv_obj_t* text_button(lv_obj_t* parent, const char* text, std::function<void()> fn);
constexpr uint32_t DANGER = 0xFF5A5F;  // destructive actions, errors

// Centered empty state: icon, title, hint (and the page's action below it)
lv_obj_t* empty_state(lv_obj_t* parent, const char* icon, const char* title, const char* hint);
// Warning / error notice card: tinted icon + text, for problems (not hero info)
lv_obj_t* notice(lv_obj_t* parent, const char* icon, const char* title, const char* text, uint32_t color);

// Full-page "not built yet" placeholder
void coming_soon(lv_obj_t* content, const char* icon, const char* phase, const char* text);

// Text field and an on-screen keyboard that types into it. `full` adds
// capitals, digits and symbols (passwords); otherwise lowercase letters only.
// `enter` runs when the search / done key is pressed.
lv_obj_t* text_field(lv_obj_t* parent, const char* placeholder);
lv_obj_t* keyboard(lv_obj_t* parent, lv_obj_t* field, std::function<void()> enter, bool full = false);
// Includes a bottom strip that keeps the home bar pill clear of the keys
constexpr int KEYBOARD_H = 236;
constexpr int KEYBOARD_SAFE_BOTTOM = 26;

// Modal OK/Cancel dialog
void confirm(const char* title, const char* text, std::function<void()> on_yes);

// Modal hour / minute roller dialog. `remove` adds a Delete button.
void time_picker(const char* title, int hour, int minute, std::function<void(int, int)> save,
                 std::function<void()> remove = nullptr);

} // namespace ui
