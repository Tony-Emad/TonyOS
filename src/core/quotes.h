#pragma once
// Quotes and words of the day (no drawing). Works offline: a built-in list,
// or TonyOS/quotes.txt and TonyOS/words.txt on the SD card when present
// (one per line: "text — author" / "word — meaning"; lines starting with #
// are skipped). The same quote and word all day, picked from the date.

#include <string>
#include <vector>

namespace quotes {

struct Item {
    std::string text;    // the quote, or the word
    std::string author;  // the author, or the word's meaning ("" when unknown)
    std::string line() const;  // "text — author": the favourites key
};

constexpr const char* QUOTES_FILE = "TonyOS/quotes.txt";
constexpr const char* WORDS_FILE = "TonyOS/words.txt";

void reload();  // reads the SD card files again (cheap: call when a screen opens)
const std::vector<Item>& all();    // quotes
const std::vector<Item>& words();  // motivation words
bool from_sd();        // the quotes came from QUOTES_FILE
bool words_from_sd();  // the words came from WORDS_FILE

int today();       // index of today's quote
int word_today();  // index of today's word

// Favourites (quotes and words), saved in settings
bool fav(const Item& item);
void set_fav(const Item& item, bool on);
std::vector<std::string> favs();  // "text — author" lines, newest first
void clear();                     // forget the favourites

bool on_lock();  // show today's quote on the lock screen (default on)
void set_on_lock(bool on);

} // namespace quotes
