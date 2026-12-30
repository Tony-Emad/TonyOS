#pragma once

// System speaker output. The setting is persistent; the HAL owns the actual
// I2S channel and remains silent when the selected board has no speaker path.
namespace audio {

void start();
bool available();
bool enabled();
void set_enabled(bool on);
void test();

} // namespace audio
