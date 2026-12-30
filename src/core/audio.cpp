#include "core/audio.h"

#include "core/settings.h"
#include "hal/hal.h"

namespace audio {

bool available() { return hal::audio_available(); }

bool enabled() { return available() && settings::get_int(settings::key::sound, 0) != 0; }

void start() { hal::audio_set_enabled(enabled()); }

void set_enabled(bool on) {
    settings::set_int(settings::key::sound, on ? 1 : 0);
    hal::audio_set_enabled(on && available());
    if (on) test();
}

void test() {
    if (enabled()) hal::audio_tone(880, 180);
}

} // namespace audio
